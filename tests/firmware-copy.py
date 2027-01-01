"""Exercise the backup sender on a PTY and tiny synthetic partitions only."""
import csv
import os
from pathlib import Path
from select import select
import subprocess
import tempfile
import termios
import time
import zlib

repo = Path(__file__).resolve().parents[1]
order = [2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 17, 21, 22, 24, 25, 27, 28, 29, 32, 30]
token = "0123456789abcdef" * 2
request = b"OF2 " + token.encode()

# Prevent access to real device nodes. Keep the production read-only flags,
# descriptor checks, serial protocol, timeout handling and transfer loop.
shim = r"""
#include "firmware-copy.c"
#include <assert.h>

int __wrap_open(const char *path, int flags, ...) {
    assert((flags & O_NOFOLLOW) && (flags & O_CLOEXEC));
    if (!strcmp(path, "/dev/ttyGS0")) {
        assert((flags & O_NONBLOCK) && (flags & O_NOCTTY));
        assert(!fcntl(0, F_SETFL, O_NONBLOCK));
        return dup(0);
    }
    assert((flags & O_ACCMODE) == O_RDONLY);
    if (!strncmp(path, "/dev/", 5)) assert(flags & O_DIRECT);
    else assert(!strncmp(path, "/sys/block/", 11));
    return openat(AT_FDCWD, path + 1, flags & ~O_DIRECT);
}
int __real_fstat(int, struct stat *);
int __wrap_fstat(int fd, struct stat *st) {
    if (__real_fstat(fd, st)) return -1;
    st->st_mode = S_IFBLK;
    st->st_rdev = makedev(259, 4);
    return 0;
}
int __wrap_ioctl(int fd, unsigned long op, uint64_t *bytes) {
    struct stat st;
    assert(op == BLKGETSIZE64 && !__real_fstat(fd, &st));
    *bytes = st.st_size;
    return 0;
}
static bool short_read;
ssize_t __real_read(int, void *, size_t);
ssize_t __wrap_read(int fd, void *data, size_t size) {
    return __real_read(fd, data, short_read && size == 65536 ? size - 512 : size);
}
ssize_t __real_write(int, const void *, size_t);
ssize_t __wrap_write(int fd, const void *data, size_t size) {
    static unsigned calls;
    if (++calls % 11 == 0) { errno = EAGAIN; return -1; }
    return __real_write(fd, data, size > 251 ? 251 : size);
}
int main(int argc, char **argv) {
    short_read = argc == 2 && !strcmp(argv[1], "short-read");
    assert(!allowed("mmcblk0p33") && !allowed("mmcblk1/..") && !allowed("mmcblk0boot0"));
    return send_firmware("mmcblk0");
}
"""


def check(mode):
    master, slave = os.openpty()
    child = subprocess.Popen([root / "sender", mode], cwd=root, stdin=slave,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def expect(data):
        offset = 0
        while offset < len(data):
            assert select([master], [], [], 2)[0], "Sender stalled"
            block = os.read(master, min(4079, len(data) - offset))
            assert block and block == data[offset:offset + len(block)], "Bad framing or bytes"
            offset += len(block)

    def receive():
        expect(b"OF2 READY\n")
        time.sleep(.05)  # force backpressure before draining the PTY
        for attempt in (1, 2):
            for index in order:
                path = root / f"dev/mmcblk0p{index}"
                data = path.read_bytes()
                expect(f"OF2 {attempt} {index} {len(data)}\n".encode())
                for offset in range(0, len(data), 65536):
                    chunk = data[offset:offset+65536]
                    expect(zlib.crc32(chunk).to_bytes(4, "little"))
                    expect(chunk)
                    if index == 2 or index == 30:
                        assert not select([master], [], [], .025)[0], "Sender skipped ACK"
                    if mode == "bad-chunk":
                        os.write(master, b"!")
                        return
                    os.write(master, b"+")
                if attempt == 1 and index == 2:
                    # Pass two must open a fresh descriptor and read again.
                    path.unlink()
                    path.write_bytes(data[::-1])
        expect(b"OF2 DONE\n")
        os.write(master, b"!" if mode == "ok" else b"?")

    try:
        deadline = time.monotonic() + 2
        while termios.tcgetattr(slave)[3] & (termios.ICANON | termios.ECHO):
            assert child.poll() is None and time.monotonic() < deadline
            time.sleep(.005)
        os.write(master, request[:-1])
        assert not select([master], [], [], .025)[0], "Echo or premature response"
        os.write(master, b"0" if mode == "invalid" else request[-1:])
        if mode in ("ok", "bad-ack", "bad-chunk"):
            receive()
        assert child.communicate(timeout=2) == (b"", b"")
        assert child.returncode == (0 if mode == "ok" else 1)
        # On a partition error the sender can flush a pending READY before
        # the receiver sees it. A short read may also have sent the header
        # but must abort before writing the CRC or any payload bytes.
        if mode in ("bad-label", "short-partition", "short-read") and select([master], [], [], .025)[0]:
            allowed = b"OF2 READY\n" + (b"OF2 1 2 66560\n" if mode == "short-read" else b"")
            assert allowed.startswith(os.read(master, 512))
        assert not select([master], [], [], .025)[0], "Unexpected output"
    finally:
        if child.poll() is None:
            child.kill()
            child.wait()
        os.close(master)
        os.close(slave)


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    (root / "dev").mkdir()
    with (repo / "board/nokia-beatles/ta-1168-22.01.17.02.csv").open() as stream:
        entries = list(csv.DictReader(stream))
    with (root / "storage-map.h").open("w") as header:
        print("static const unsigned long long capacity = 7634944ULL;", file=header)
        print("static const struct partition expected[] = {", file=header)
        for entry in entries:
            index, name = int(entry["index"]), entry["name"]
            sectors = 130 if index == 2 else 2
            print(f'{{"{name}", {entry["start"]}, {sectors}}},', file=header)
            if index not in order:
                continue
            node = f"mmcblk0p{index}"
            part = root / "sys/block/mmcblk0" / node
            part.mkdir(parents=True)
            (part / "uevent").write_text(f"MAJOR=259\nMINOR=4\nDEVNAME={node}\n"
                                        f"DEVTYPE=partition\nPARTN={index}\nPARTNAME={name}\n")
            (root / "dev" / node).write_bytes(bytes(range(256)) * (sectors * 2))
        print("};", file=header)
    (root / "copy-token.h").write_text(f'#define COPY_TOKEN "{token}"\n')
    (root / "test.c").write_text(shim)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os", "-I.",
                    "-I" + str(repo / "native/probe"), "test.c", "-o", "sender",
                    "-Wl,--wrap=open,--wrap=fstat,--wrap=ioctl,--wrap=read,--wrap=write"], cwd=root, check=True)
    check("invalid")
    check("ok")
    check("bad-ack")
    check("bad-chunk")
    check("short-read")
    event = root / "sys/block/mmcblk0/mmcblk0p2/uevent"
    correct = event.read_text()
    event.write_text(correct.replace("tunning", "userdata"))
    check("bad-label")
    event.write_text(correct)
    (root / "dev/mmcblk0p2").write_bytes(bytes(512))
    check("short-partition")
print("OPENFLIP_FIRMWARE_SENDER_OK")
