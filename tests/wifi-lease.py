"""Compile the RAM lease hook with a mock socket, ioctl recorder and private resolver."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "native/probe/wifi-lease.c"
MOCK = r"""
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int fakefd = -1;
static int fail(const char *name) {
    return getenv("FAIL") && !strcmp(getenv("FAIL"), name);
}
int __wrap_socket(int domain, int type, int protocol) {
    assert(domain == AF_INET && type == (SOCK_DGRAM | SOCK_CLOEXEC) && !protocol);
    if (fail("socket")) return -1;
    fakefd = dup(STDOUT_FILENO);
    return fakefd;
}
static struct in_addr addr(struct sockaddr a) {
    struct sockaddr_in v;
    memcpy(&v, &a, sizeof v);
    assert(v.sin_family == AF_INET && !v.sin_port);
    return v.sin_addr;
}
int __wrap_ioctl(int fd, unsigned long op, ...) {
    assert(fd == fakefd);
    va_list args;
    va_start(args, op);
    const char *event;
    struct in_addr value;
    if (op == SIOCADDRT || op == SIOCDELRT) {
        struct rtentry *rt = va_arg(args, struct rtentry *);
        assert(!strcmp(rt->rt_dev,"wlan0") && !addr(rt->rt_dst).s_addr &&
               !addr(rt->rt_genmask).s_addr && !rt->rt_metric);
        assert(rt->rt_flags == (RTF_UP | (op == SIOCADDRT ? RTF_GATEWAY : 0)));
        event = op == SIOCADDRT ? "via" : "del";
        value = addr(rt->rt_gateway);
    } else {
        struct ifreq *req = va_arg(args, struct ifreq *);
        assert(!strcmp(req->ifr_name,"wlan0"));
        assert(op == SIOCSIFADDR || op == SIOCSIFNETMASK);
        event = op == SIOCSIFADDR ? "ip" : "mask";
        value = addr(req->ifr_addr);
    }
    va_end(args);
    printf("%s %s\n", event, inet_ntoa(value));
    if (fail(event)) { errno = EPERM; return -1; }
    if (op == SIOCDELRT && !getenv("EXISTS")) { errno = ESRCH; return -1; }
    return 0;
}
int __wrap_mkostemp(char *path, int flags) {
    assert(!strcmp(path,"/etc/resolv.conf.XXXXXX") && flags == O_CLOEXEC);
    if (fail("mkostemp")) return -1;
    strcpy(path, "resolver.XXXXXX");
    return mkstemp(path);
}
int __wrap_rename(const char *from, const char *to) {
    assert(!strncmp(from, "resolver.",9) && !strcmp(to,"/etc/resolv.conf"));
    if (fail("rename")) return -1;
    return renameat(AT_FDCWD, from, AT_FDCWD, "resolv.conf");
}
int __wrap_unlink(const char *file) {
    assert(!strncmp(file,"resolver.",9));
    return unlinkat(AT_FDCWD,file,0);
}
"""
VALID = dict(interface="wlan0", ip="192.168.2.25", subnet="255.255.255.0",
             router="192.168.2.1", dns="192.168.2.1 1.1.1.1")
DEL = "del 0.0.0.0\n"
CLEAR = "ip 0.0.0.0\n"
BOUND = DEL + "ip 192.168.2.25\nmask 255.255.255.0\nvia 192.168.2.1\n"


class Lease(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="wifi-lease-")
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        mock = cls.root / "mock.c"
        mock.write_text(MOCK)
        cls.exe = cls.root / "lease"
        calls = ["socket", "ioctl", "mkostemp", "rename", "unlink"]
        subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        SOURCE, mock, *(f"-Wl,--wrap={call}" for call in calls),
                        "-o", cls.exe], check=True)

    def setUp(self):
        self.dir = Path(self.enterContext(tempfile.TemporaryDirectory(dir=self.root)))
        self.resolver = self.dir / "resolv.conf"
        self.resolver.write_text("old\n")

    def hook(self, *events, expected=0, **attrs):
        env = {k: v for k, v in {**VALID, **attrs}.items() if v is not None}
        proc = subprocess.run([self.exe, *events], cwd=self.dir, env=env, text=True,
                              capture_output=True, timeout=3)
        self.assertEqual((proc.returncode, proc.stderr), (expected, ""))
        self.assertFalse(list(self.dir.glob("resolver.*")))
        return proc.stdout

    def test_bound_and_renew(self):
        # DHCP-supplied search lists, routes and vendor strings must be ignored.
        before = self.resolver.stat().st_ino
        self.assertEqual(self.hook("bound", domain="bad\nsearch test", staticroutes="0/0",
                                   router="192.168.2.1 192.168.2.2"), BOUND)
        self.assertNotEqual(self.resolver.stat().st_ino, before)
        self.assertEqual(self.resolver.stat().st_mode & 0o777, 0o644)
        self.assertEqual(self.resolver.read_text(), "nameserver 192.168.2.1\nnameserver 1.1.1.1\n")
        self.assertEqual(self.hook("renew", EXISTS="1", router="192.168.2.9",
                                   dns="10.0.0.1 10.0.0.2 10.0.0.3"), BOUND[:-2] + "9\n")
        self.assertEqual(self.resolver.read_text(), "".join(f"nameserver 10.0.0.{i}\n" for i in (1, 2, 3)))

    def test_non_octet_network(self):
        self.assertEqual(self.hook("bound", ip="192.168.2.130", router="192.168.2.129",
                                   subnet="255.255.255.252", dns="1.1.1.1"),
                         DEL + "ip 192.168.2.130\nmask 255.255.255.252\nvia 192.168.2.129\n")

    def test_deconfig(self):
        self.assertEqual(self.hook("deconfig", ip=None, dns=None, router=None, subnet=None), DEL + CLEAR)
        self.assertEqual(self.resolver.read_bytes(), b"")
        self.assertEqual(self.hook("deconfig", EXISTS="1"), DEL + CLEAR)

    def test_replaces_symlink(self):
        previous = self.dir / "previous"
        self.resolver.rename(previous)
        self.resolver.symlink_to(previous)
        self.assertEqual(self.hook("bound"), BOUND)
        self.assertFalse(self.resolver.is_symlink())
        self.assertEqual(previous.read_text(), "old\n")

    def test_bad_events(self):
        for event in [(), ("bound", "extra"), ("nak",), ("",), ("leasefail",)]:
            self.assertEqual(self.hook(*event, expected=1), "")
        self.assertEqual(self.resolver.read_text(), "old\n")

    def test_validation_precedes_network_changes(self):
        bad = [None, "", "0.0.0.0", "127.0.0.1", "169.254.0.1", "239.1.2.3",
               "255.255.255.255", "1.2.3.4\n", "1.2.03.4", "2130706433", "1.2.3.256",
               "192.168.2.0", "192.168.2.255", "::1", "1.1.1.1;garbage", "1"*1024]
        for key, values in {
            "interface": [None, "", "eth0", "wlan1", "wlan0:1"],
            "subnet": [None, "0.0.0.0", "255.255.0.128", "255.255.255.254", "255.255.255.255", "24"],
            "ip": bad + ["192.168.3.2", "192.168.2.1"],
            "router": bad + ["192.168.1.1", "192.168.2.25", "192.168.2.1 192.168.4.2"],
            "dns": bad + ["192.168.2.25", "1.1.1.1  2.2.2.2", "1.1.1.1\nsearch x", "1.1.1.1 "*4],
        }.items():
            for value in values:
                with self.subTest(key=key, value=value):
                    self.assertEqual(self.hook("renew", expected=1, **{key: value}), "")
                    self.assertEqual(self.resolver.read_text(), "old\n")

    def test_failed_ioctls_and_resolver(self):
        for op in ("socket", "del", "ip", "mask", "via", "mkostemp", "rename"):
            with self.subTest(op=op):
                self.resolver.write_text("old\n")
                events = self.hook("bound", FAIL=op, expected=1)
                if op != "socket":
                    self.assertTrue(events.endswith(DEL + CLEAR))
                expected = "old\n" if op in ("socket", "mkostemp", "rename") else ""
                self.assertEqual(self.resolver.read_text(), expected)


if __name__ == "__main__":
    unittest.main()
