"""Send pictures from the shell's code to the PC's over a PTY. No phone needed."""
from contextlib import redirect_stdout
import importlib.util
from io import StringIO
import os
from pathlib import Path
import pty
import select
import struct
import subprocess
import tempfile
import tty
import zlib

root = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("sender", root / "scripts/send-web-runtime.py")
sender = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sender)

PHONE = r"""
#include "screen-copy.h"
#include <poll.h>
#include <stdlib.h>
#include <time.h>
static struct screen_copy copy;
static uint16_t pixels[COPY_HEIGHT * COPY_WIDTH];
static int64_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
// Each line on stdin is a picture's seed and the screen's state. Then one request.
int main(int argc, char **argv)
{
    (void)argc;
    int fd = atoi(argv[1]), seed, rows, state;
    while (scanf("%d %d %d", &seed, &rows, &state) == 3) {
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < COPY_WIDTH; x++) pixels[y * COPY_WIDTH + x] = (uint16_t)(seed * 7919 + y * 251 + x * 3);
        char line[48] = "";
        ssize_t n = read(fd, line, 47);
        if (n <= 0) return 1;
        line[n - 1] = 0;
        bool asked = screen_copy_ask(&copy, line, pixels, state, ms());
        int writes = 0;
        while (screen_copy_step(&copy, fd, ms())) { ++writes; poll(NULL, 0, 1); }
        printf("%d %d %d %d\n", asked, copy.rows, copy.broken, writes);
        fflush(stdout);
    }
}
"""


def picture(seed, rows, below):
    new = [struct.pack("<240H", *((seed * 7919 + y * 251 + x * 3) & 0xffff for x in range(240))) for y in range(rows)]
    return new + below[rows:]


class Port:
    in_waiting = 0

    def __init__(self, fd):
        self.fd = fd

    def read(self, size):
        return os.read(self.fd, size) if select.select([self.fd], [], [], .05)[0] else b""

    def write(self, data):
        return os.write(self.fd, data)


with tempfile.TemporaryDirectory(prefix="openflip-screen-") as scratch:
    temp = Path(scratch)
    subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-Os", "-Wall", "-Wextra", "-Werror",
                    "-I", root / "native/probe", "-x", "c", "-", "-o", temp / "phone"],
                   check=True, text=True, input=PHONE)
    computer, phone = pty.openpty()
    tty.setraw(phone)
    child = subprocess.Popen([temp / "phone", str(phone)], pass_fds=[phone], text=True,
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    port = Port(computer)
    screen = sender.Screen(temp / "pictures")
    screen.ask(port, 1e12)
    assert not select.select([phone], [], [], .05)[0]       # silent until the session reports
    assert not screen.take(b"OPENFLIP_BROWSER 0 0 0 -1 -")
    black = [bytes(480)] * 320

    def ask(seed, rows, state, want, count, lose=None):
        child.stdin.write(f"{seed} {rows} {state}\n")
        child.stdin.flush()
        screen.next = 0
        screen.ask(port, 1e12)
        pending, done = b"", False
        while not done:
            part = port.read(512)
            pending += part
            assert part, "the phone went silent"
            while b"\n" in pending:
                row, _, pending = pending.partition(b"\n")
                if lose and row.startswith(b"OPENFLIP_ROW %d " % lose): continue
                assert screen.take(row)
                done = row.startswith(b"OPENFLIP_SCREEN ")
        assert child.stdout.readline().split()[:3] == ["1", str(count), "0"]
        if not lose:
            assert screen.rows == want and not screen.whole
        return want

    with redirect_stdout(StringIO()) as out:
        now = ask(1, 320, 0, picture(1, 320, black), 320)   # the first one is whole
        now = ask(2, 30, 0, picture(2, 30, now), 30)        # then only what changed
        ask(2, 30, 0, now, 0)
        ask(3, 10, 1, now, 0)                               # a dark screen has nothing new
        lost = picture(4, 50, now)
        ask(4, 50, 2, lost, 50, lose=20)
        assert screen.whole                                 # a lost row is noticed
        ask(4, 50, 2, lost, 320)
    names = [line.split()[1] for line in out.getvalue().splitlines()]
    assert names == ["lit", "lit", "dark", "cover"], names
    child.stdin.close()
    assert child.wait(5) == 0
    for path in (temp / "pictures").iterdir():
        data = path.read_bytes()
        assert data.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II", data[16:24]) == (240, 320)
        body = zlib.decompress(data[41:41 + struct.unpack(">I", data[33:37])[0]])
        assert len(body) == 320 * 721
print("OPENFLIP_SCREEN_COPY_OK")
