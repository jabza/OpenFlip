"""The saved network on its way from the PC to the join helper, over a PTY. No phone needed."""
from contextlib import redirect_stdout
import importlib.util
from io import StringIO
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import threading
import tty

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "scripts"))
import saved_wifi
spec = importlib.util.spec_from_file_location("sender", root / "scripts/send-web-runtime.py")
sender = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sender)
END = b"OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n"


class Port:
    in_waiting = 0

    def __init__(self, fd):
        self.fd = fd

    def read(self, size):
        return os.read(self.fd, size) if select.select([self.fd], [], [], .05)[0] else b""

    def write(self, data):
        return os.write(self.fd, data)


with tempfile.TemporaryDirectory(prefix="openflip-saved-") as scratch:
    phone = Path(scratch) / "phone"
    subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-Os", "-Wall", "-Wextra", "-Werror", "-I", root / "native/probe",
                    "-x", "c", "-", "-o", phone], check=True, text=True, input=r"""
#include "saved-wifi.h"
#include <stdlib.h>
int main(int argc, char **argv)
{
    (void)argc;
    char line[SAVED_WIFI_LINE];
    size_t n = saved_wifi_ask(atoi(argv[1]), line);
    return n ? write(1, line, n) != (ssize_t)n : 0;
}
""")

    def ask(saved=None, answer=None):
        """What the phone hands on, and what the PC prints meanwhile."""
        computer, port = pty.openpty()
        tty.setraw(port)
        child = subprocess.Popen([phone, str(port)], pass_fds=[port], stdout=subprocess.PIPE)
        if answer is None:
            log = StringIO()
            def finish():
                child.wait(5)
                os.write(port, END)
            threading.Thread(target=finish).start()
            with redirect_stdout(log):
                sender.watch(Port(computer), wifi=True, saved=saved)
            assert log.getvalue() == END.decode()
        else:
            assert os.read(computer, 64) == b"OPENFLIP_WIFI_SAVED\n"
            os.write(computer, answer)
        got = child.communicate(timeout=5)[0]
        os.close(computer)
        os.close(port)
        assert child.returncode == 0
        return got

    for name, password in (("x", "8letters"), ("Café", "correct #horse"), ("n" * 32, "p" * 63)):
        line = saved_wifi.record(name, password)
        assert ask(saved=line) == line
    assert ask() == b""                                     # the PC has none
    for wrong in (b"", b"OPENFLIP_JOIN 78", b"OPENFLIP_UTC 1798824249\n", b"x" * 400):
        assert ask(answer=wrong) == b""
print("OPENFLIP_SAVED_WIFI_OK")
