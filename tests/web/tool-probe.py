"""Offline Linux seqpacket peer for the keypad probe. No WPE or system socket."""
from pathlib import Path
import select
import socket
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[2]
initial = b"\x82\x10" * (240 * 320)
answer = b"\x08\x04" * (240 * 320)


def check(listener, probe, case):
    with subprocess.Popen([probe, listener.getsockname()], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as child:
        peer, _ = listener.accept()
        with peer:
            peer.settimeout(3)
            assert peer.recv(33) == b"offline"
            if case == "success":
                peer.send(bytes(len(initial)))  # pre-resize paint
                assert not select.select([peer], [], [], .05)[0]
                peer.send(initial)
                for key in (2, 5, 14, 22, 2, 5):  # Down, OK, 1, 9, Down, OK in individual packets
                    assert peer.recv(2) == bytes([key])
                    peer.send(initial)  # e.g. caret repaint
                mixed = bytearray(answer)
                mixed[2 * (280 * 240 + 20)] = 0
                peer.send(mixed)
                assert not select.select([peer], [], [], .05)[0]
                peer.send(answer)
            elif case == "early-answer":
                peer.send(initial)
                assert peer.recv(2) == b"\x02"
                peer.send(answer)
            elif case == "frame":
                peer.send(initial + b"x")
            elif case == "initial-timeout":
                peer.send(bytes(len(initial)))
            else:
                raise AssertionError(case)
            out, err = child.communicate(timeout=5)
            if case == "success":
                assert (child.returncode, out, err) == (0, b"OPENFLIP_WEB_TOOL_OK\n", b"")
            else:
                assert (child.returncode, out, err) == (
                    1, b"", f"OPENFLIP_WEB_TOOL_FAIL {case}\n".encode())


with tempfile.TemporaryDirectory(prefix="openflip-tool-probe-") as tmp:
    target = Path(tmp) / "probe"
    subprocess.run(["cc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
                    "-DOPENFLIP_TOOL_PROBE_TIMEOUT_MS=3000", repo / "native/web/tool-probe.c",
                    "-o", target], check=True)
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as listener:
        listener.settimeout(3)
        listener.bind(str(Path(tmp) / "test.sock"))
        listener.listen()
        for case in ("success", "early-answer", "frame", "initial-timeout"):
            check(listener, target, case)
    missing = subprocess.run([target, Path(tmp) / "missing.sock"], capture_output=True, timeout=3)
    assert missing.returncode == 1 and not missing.stdout
print("OPENFLIP_TOOL_PROBE_TEST_OK")
