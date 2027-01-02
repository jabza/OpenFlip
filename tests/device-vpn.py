"""WireGuard tunnels of the device service, offline: systemd-networkd, resolved
and ModemManager are made up as in device-radio.py, and so is the kernel's
netlink. Checks the files that networkd would get and who is asked what.

    python3.12 -B tests/device-vpn.py

Says nothing about a real tunnel: no kernel with WireGuard takes part."""
import base64
import importlib.util
import os
from pathlib import Path
import shutil
import socket
import struct
import threading
import time
import unittest

import dbus

spec = importlib.util.spec_from_file_location("radio", Path(__file__).with_name("device-radio.py"))
radio = importlib.util.module_from_spec(spec)
spec.loader.exec_module(radio)
from_radio, until, rest = radio.Radios, radio.until, radio.rest
OFF, STARTING, JOINING, ONLINE, FAILED = radio.OFF, radio.STARTING, radio.JOINING, radio.ONLINE, radio.FAILED
RESOLVE = "org.freedesktop.resolve1"
KEYS = [base64.b64encode(bytes([i]) * 32).decode() for i in range(1, 5)]
PRIVATE, SHARED, SERVER, OTHER = KEYS
CONFIG = f"""# from the provider
[Interface]
PrivateKey = {PRIVATE}
Address = 10.8.0.2/24, fd00:8::2/64
DNS = 10.8.0.1, home.example

[Peer]
PublicKey={SERVER}
PresharedKey={SHARED}
AllowedIPs = 0.0.0.0/0, ::/0
Endpoint = vpn.example.org:51820
PersistentKeepalive = 25
"""
WRAP = """
#include <linux/netlink.h>
#include <stdio.h>
#include <net/if.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
unsigned __real_if_nametoindex(const char *);
unsigned __wrap_if_nametoindex(const char *name)
{
    char link[256];
    snprintf(link, sizeof link, "%s.link", getenv("FAKE_NETLINK"));
    return strcmp(name, "vpn0") ? __real_if_nametoindex(name) : access(link, F_OK) ? 0 : 9;
}
int __real_socket(int, int, int);
int __wrap_socket(int domain, int type, int protocol)
{
    if (domain != AF_NETLINK || (protocol != NETLINK_GENERIC && protocol != NETLINK_ROUTE))
        return __real_socket(domain, type, protocol);
    struct sockaddr_un to = {.sun_family = AF_UNIX};
    snprintf(to.sun_path, sizeof to.sun_path, "%s", getenv("FAKE_NETLINK"));
    int fd = __real_socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    return connect(fd, (struct sockaddr *)&to, sizeof to) ? -1 : fd;
}
"""


def setUpModule():
    temp = radio.tempfile.TemporaryDirectory(prefix="openflip-vpn-")
    unittest.addModuleCleanup(temp.cleanup)
    (Path(temp.name) / "wrap.c").write_text(WRAP)
    radio.EXTRA = [Path(temp.name) / "wrap.c", "-Wl,--wrap=socket,--wrap=if_nametoindex"]
    radio.setUpModule()


def attribute(kind, data):
    return struct.pack("HH", 4 + len(data), kind) + data + bytes(-len(data) % 4)


def attributes(data):
    found = []
    while len(data) >= 4:
        size, kind = struct.unpack_from("HH", data)
        found.append((kind & 0x3fff, data[4:size]))
        data = data[size + 3 & ~3:]
    return found


class Kernel(threading.Thread):
    """Generic netlink's directory, WireGuard's own family, "delete this link"
    and the routing rules."""

    def __init__(self, path):
        super().__init__(daemon=True)
        self.handshake, self.calls, self.looks, self.rules = 0, [], 0, set()
        self.file = Path(f"{path}.link")
        self.link = True
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.socket.bind(str(path))
        self.socket.listen()
        self.start()

    @property
    def link(self):
        return self.file.exists()

    @link.setter
    def link(self, there):
        self.file.touch() if there else self.file.unlink(missing_ok=True)

    def run(self):
        while True:
            try:
                peer, _ = self.socket.accept()
            except OSError:
                return
            with peer:
                request = peer.recv(65536)
                for answer in self.answer(request):
                    peer.send(answer)

    def answer(self, request):
        kind = struct.unpack_from("H", request, 4)[0]

        def message(kind, body):
            return struct.pack("IHHII", 16 + len(body), kind, 0, 0, 0) + body

        def error(number):
            return message(2, struct.pack("i", -number) + request[:16])
        if kind in (32, 33):                                # RTM_NEWRULE, RTM_DELRULE
            family, _, _, _, table, _, _, action, flags = struct.unpack_from("8BI", request, 16)
            given = dict(attributes(request[28:]))
            priority = struct.unpack("I", given[6])[0]
            if kind == 33:
                there = [r for r in self.rules if r[:2] == (family, priority)]
                self.rules -= set(there[:1])
                return [error(0 if there else 2)]
            assert given[21] == b"\x02", "or systemd-networkd takes it away"
            new = (family, priority, {1: f"table {table}", 7: "unreachable"}[action],
                   "not the tunnel's" if flags == 2 and given[10] == struct.pack("I", 51820) else "",
                   "neighbours" if given.get(14) == bytes(4) else given.get(17, b"\0")[:-1].decode())
            if new in self.rules:
                return [error(17)]
            self.rules.add(new)
            return [error(0)]
        if kind == 17:                                      # RTM_DELLINK
            self.calls.append(("delete", attributes(request[32:])[0][1]))
            return [error(0)]
        body = attributes(request[20:])
        if kind == 16:                                      # the directory
            assert body == [(2, b"wireguard\0")], body
            return [message(16, bytes([1, 2, 0, 0]) + attribute(2, b"wireguard\0") + attribute(1, struct.pack("H", 40))),
                    error(0)]
        assert body[0] == (2, b"vpn0\0"), body
        if not self.link:
            return [error(19)]
        if request[16] == 0:                                # WG_CMD_GET_DEVICE
            self.looks += 1
            quiet = attribute(1, b"k" * 32) + attribute(6, struct.pack("qq", 0, 0))
            heard = attribute(1, b"s" * 32) + attribute(6, struct.pack("qq", self.handshake, 5))
            peers = attribute(8 | 0x8000, attribute(0x8000, quiet) + attribute(0x8001, heard))
            first = message(40, bytes([0, 1, 0, 0]) + attribute(3, b"p" * 32) + peers)
            return [first + message(40, bytes([0, 1, 0, 0]) + b"\x02\0\x08\x80"), message(3, bytes(4))]
        peers = dict(body)[8]
        self.calls.append(("endpoint", dict(attributes(attributes(peers)[0][1]))))
        return [error(0)]


class Resolver(radio.Object):
    def __init__(self, bus):
        super().__init__(bus, "/org/freedesktop/resolve1")
        self.calls, self.address = [], [198, 51, 100, 7]

    @dbus.service.method(RESOLVE + ".Manager", "isit", "a(iiay)st")
    def ResolveHostname(self, interface, name, family, flags):
        self.calls.append(str(name))
        if not self.address:
            raise dbus.DBusException("no", name=RESOLVE + ".NoNameServers")
        return (dbus.Array([(interface, 2, dbus.ByteArray(bytes(self.address)))], "(iiay)"), name, dbus.UInt64(0))


class Vpn(from_radio):
    def setUp(self):
        super().setUp()
        self.kernel = Kernel(self.dir / "netlink")
        self.addCleanup(self.kernel.socket.close)
        os.environ["FAKE_NETLINK"] = str(self.dir / "netlink")
        self.resolver = Resolver(self.connection(RESOLVE))
        self.net = radio.BUILD / "network"
        shutil.rmtree(self.net, ignore_errors=True)

    def files(self):
        return sorted(str(p.relative_to(self.net)) for p in self.net.rglob("*") if p.is_file())

    def text(self, kind):
        return (self.net / f"40-openflip-vpn.{kind}").read_text()

    def add(self, name, config=CONFIG):
        return self.call("VpnAdd", name, config, signature="ss")

    def switch(self, name, on):
        return self.call("VpnSwitch", name, on, signature="sb")

    def tunnels(self):
        return [(str(n), bool(on)) for n, on in self.call("VpnList")]

    def closed(self, through=""):
        rules = {rule for family in (2, 10) for rule in ((family, 103, "table 254", "", "neighbours"),
                                                         (family, 105, "unreachable", "not the tunnel's", ""))}
        if through:
            rules |= {(family, 104, "table 254", "", through) for family in (2, 10)}
        return self.kernel.rules == rules

    def mobile(self):
        self.cellular(state=8)
        self.reaches("cellular", ONLINE)

    def test_full_tunnel_from_switch_to_handshake(self):
        self.mobile()
        self.assertEqual((self.state("vpn"), self.state("vpn_name")), (OFF, ""))
        self.assertIsNone(self.add("Work"))
        self.assertEqual(self.files(), [])
        self.kernel.link = False
        self.assertEqual(self.kernel.rules, set())
        self.assertIsNone(self.switch("Work", True))
        self.assertTrue(self.closed(), self.kernel.rules)
        self.reaches("vpn", STARTING)
        self.assertEqual(self.state("vpn_name"), "Work")
        self.assertEqual(self.tunnels(), [("Work", True)])
        self.assertEqual(self.files(), ["40-openflip-vpn.netdev", "40-openflip-vpn.network",
                                        "50-openflip-wlan0.network.d/vpn.conf"])
        netdev, network = self.text("netdev"), self.text("network")
        self.assertEqual(netdev.split("\n\n"), [
            "[NetDev]\nName=vpn0\nKind=wireguard",
            f"[WireGuard]\nFirewallMark=0xca6c\nRouteTable=51820\nPrivateKey={PRIVATE}",
            f"[WireGuardPeer]\nPublicKey={SERVER}\nPresharedKey={SHARED}\nAllowedIPs=0.0.0.0/0\nAllowedIPs=::/0\n"
            "PersistentKeepalive=25\n"])            # and no name that networkd would ask through the tunnel
        for line in ("Address=10.8.0.2/24", "Address=fd00:8::2/64", "DNS=10.8.0.1", "Domains=home.example", "Domains=~.",
                     "MTUBytes=1420", "FirewallMark=0xca6c\nInvertRule=yes\nTable=51820",
                     "Table=main\nSuppressPrefixLength=0"):
            self.assertIn("\n" + line + "\n", network)
        self.assertNotIn("unreachable", network)
        # Wi-Fi's name server is asked for the tunnel's server and nothing else.
        self.assertEqual((self.net / "50-openflip-wlan0.network.d/vpn.conf").read_text(),
                         "[Network]\nDomains=\nDNSDefaultRoute=no\nDomains=~vpn.example.org\n")
        self.assertFalse((self.net / "40-openflip-vpn.netdev").stat().st_mode & 0o137)
        for folder in (self.net, self.net / "50-openflip-wlan0.network.d"):     # systemd-networkd isn't root
            self.assertEqual(folder.stat().st_mode & 0o777, 0o755)
        self.assertEqual(self.resolver.calls, [])   # nobody to ask yet
        self.modem.connect()
        self.reaches("vpn", JOINING)
        self.assertTrue(self.closed(), self.kernel.rules)
        self.kernel.link = True
        until(lambda: self.closed(through="wwan0"), "the server's name may be asked below the tunnel")
        until(lambda: [c for c in self.kernel.calls if c[0] == "endpoint"], "the server's address")
        peer = self.kernel.calls[-1][1]
        self.assertEqual(peer[1], bytes([3]) * 32)
        self.assertEqual(struct.unpack("I", peer[3])[0] & 4, 4)     # never makes a new peer
        self.assertEqual(peer[4], struct.pack("=HHI8x", 2, socket.htons(51820), int.from_bytes(bytes([198, 51, 100, 7]), "little")))
        self.kernel.handshake = int(time.time()) - 400
        rest(0.7)
        self.assertEqual(self.state("vpn"), JOINING)
        self.kernel.handshake = int(time.time())
        self.reaches("vpn", ONLINE)
        looks = self.kernel.looks
        rest(1.5)
        self.assertEqual(self.kernel.looks, looks, "no more looking after the handshake")
        # Another network: the server is looked up again.
        asked = len(self.resolver.calls)
        self.modem.bearers[0].change(radio.MM + ".Bearer", Connected=False)
        self.reaches("vpn", STARTING)
        self.assertEqual(len(self.files()), 3)
        self.modem.connect()
        self.reaches("vpn", ONLINE)
        self.assertEqual(len(self.resolver.calls), asked + 1)
        self.switch("Work", False)
        self.reaches("vpn", OFF)
        self.assertEqual((self.files(), self.state("vpn_name")), (["50-openflip-mobile.network"], ""))
        self.assertEqual(self.kernel.rules, set())
        self.assertEqual(self.kernel.calls[-1], ("delete", b"vpn0\0"))
        self.assertNotRegex(self.said(), "Work|example|198|" + PRIVATE)

    def test_server_that_never_answers(self):
        self.mobile()
        self.modem.connect()
        self.resolver.address = []
        self.kernel.link = False
        self.add("x")
        self.switch("x", True)
        self.reaches("vpn", FAILED)
        self.assertEqual(len(self.files()), 4)      # the way around it stays closed
        self.assertTrue(self.closed(), self.kernel.rules)
        self.resolver.address, self.kernel.link = [198, 51, 100, 8], True
        self.kernel.handshake = int(time.time())
        self.reaches("vpn", ONLINE)

    def test_kept_over_a_restart_replaced_and_forgotten(self):
        self.start()
        self.add("One")
        self.add("Two", CONFIG.replace("vpn.example.org:51820", "[2001:db8::1]:443").replace(", ::/0", ""))
        self.switch("One", True)
        self.reaches("vpn", STARTING)
        rest(0.2)
        self.assertEqual((self.dir / "vpn/One.conf").stat().st_mode & 0o777, 0o600)
        self.end()
        reloads = self.network.reloads
        self.start()
        rest(0.2)
        self.assertEqual((self.state("vpn_name"), self.state("vpn")), ("One", STARTING))
        self.assertEqual((self.network.reloads, self.kernel.calls), (reloads, []), "the tunnel was not touched")
        self.assertTrue(self.closed(), self.kernel.rules)
        self.switch("Two", True)
        until(lambda: self.files() and "Endpoint=[2001:db8::1]:443\n" in self.text("netdev"), "the other one")
        self.assertEqual(self.kernel.calls, [("delete", b"vpn0\0")])
        # Only IPv4 goes in, so IPv6 must not go past it.
        self.assertIn("[Route]\nDestination=::/0\nType=unreachable\nTable=51820\n", self.text("network"))
        self.switch("One", False)
        self.assertEqual(self.tunnels(), [("One", False), ("Two", True)])
        self.add("Two", CONFIG.replace(SERVER, OTHER))
        until(lambda: self.files() and OTHER in self.text("netdev"), "its new configuration")
        self.call("VpnForget", "Two", signature="s")
        self.reaches("vpn", OFF)
        self.assertEqual((self.files(), self.tunnels()), ([], [("One", False)]))
        self.assertEqual(self.kernel.rules, set())
        # A tunnel for an office alone leaves the rest of the internet open.
        self.add("Office", CONFIG.replace("0.0.0.0/0, ::/0", "10.8.0.0/16"))
        self.switch("Office", True)
        until(lambda: self.files() and not self.kernel.rules, "the way past it")
        self.switch("Office", False)
        self.assertIsInstance(self.switch("Two", True), dbus.DBusException)

    def test_spoiled_tunnel_after_an_office_s(self):
        """What the tunnel before let by must not go for the next one."""
        self.start()
        self.add("Office", CONFIG.replace("0.0.0.0/0, ::/0", "10.8.0.0/16"))
        self.add("All")
        self.switch("Office", True)
        until(lambda: self.files() and not self.kernel.rules, "the way past it")
        (self.dir / "vpn/All.conf").write_text("[Interface]\nnonsense\n")
        self.switch("All", True)
        self.reaches("vpn", FAILED)
        self.assertTrue(self.closed(), self.kernel.rules)

    def test_restart_with_a_spoiled_tunnel(self):
        """A file read halfway is not a tunnel for some addresses."""
        self.start()
        self.add("All")
        self.switch("All", True)
        until(lambda: self.files() and self.closed(), "closed")
        (self.dir / "vpn/All.conf").write_text(CONFIG.replace("AllowedIPs", "Allowed"))
        self.end()
        self.start()
        self.reaches("vpn", FAILED)
        self.assertTrue(self.closed(), self.kernel.rules)

    def test_hostile_configurations_go_nowhere(self):
        self.start()
        swap = CONFIG.replace
        bad = {
            "PostUp": swap("DNS", "PostUp = /bin/sh -c id\nDNS"), "predown": swap("DNS", "predown=x\nDNS"),
            "Table": swap("DNS", "Table = off\nDNS"), "FwMark": swap("DNS", "FwMark = 1\nDNS"),
            "large": CONFIG + "#" * 4096, "peers": CONFIG + f"[Peer]\nPublicKey={OTHER}\n" * 8,
            "short key": swap(PRIVATE, PRIVATE[4:]), "loose bits": swap(PRIVATE, PRIVATE[:42] + "9="),
            "no key": swap(f"PublicKey={SERVER}\n", ""), "key with more": swap(SERVER, SERVER + " [Match]"),
            "return": swap("vpn.example.org", "vpn\r[WireGuard]"), "tab": swap("vpn.example.org", "a\tb"),
            "option": swap("vpn.example.org", "-x"), "no port": swap(":51820", ""), "port": swap(":51820", ":70000"),
            "address": swap("10.8.0.2/24", "10.8.0.2/33"), "address 2": swap("10.8.0.2/24", "10.8.0.300"),
            "mtu": swap("DNS", "MTU=1420 x\nDNS"), "two private": swap("DNS", f"PrivateKey={OTHER}\nDNS"),
            "second interface": CONFIG + "[Interface]\n", "section": CONFIG + "[Route]\nGateway=10.0.0.1\n",
            "empty": "", "peer first": CONFIG[CONFIG.index("[Peer]"):], "allowed": swap("0.0.0.0/0", "0.0.0.0/0;x")}
        for what, config in bad.items():
            with self.subTest(what):
                answer = self.add("bad", config)
                self.assertIsInstance(answer, dbus.DBusException)
                self.assertNotIn(PRIVATE, str(answer))
        self.assertIn("line 5: commands are not allowed", str(self.add("bad", bad["PostUp"])))
        for name in ("", "a/b", "../x", "a\nb", "x" * 33, "a\x7f"):
            self.assertIsInstance(self.add(name), dbus.DBusException, name)
        self.assertFalse((self.dir / "vpn").exists())
        odd = ["..", ".conf", "100%41", "Café [x]", "-n", "a" * 32]
        for name in odd:
            self.assertIsNone(self.add(name), name)
        self.assertEqual(sorted(n for n, _ in self.tunnels()), sorted(odd))
        self.assertEqual(len(list((self.dir / "vpn").iterdir())), len(odd))
        # A file that somebody spoiled later is refused as well.
        (self.dir / "vpn/%2Dn.conf").write_text(bad["PostUp"])
        self.switch("-n", True)
        self.reaches("vpn", FAILED)
        self.assertEqual(self.files(), [])
        self.assertTrue(self.closed(), self.kernel.rules)
        self.assertNotIn(PRIVATE, self.said())


for name in dir(from_radio):
    if name.startswith("test_"):
        setattr(Vpn, name, None)
del from_radio

if __name__ == "__main__":
    unittest.main(verbosity=2)
