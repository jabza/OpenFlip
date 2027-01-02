"""Radios of the device service, offline, against made-up neighbours: systemd,
systemd-networkd, ModemManager and BlueZ on a private bus and a wpa_supplicant
that is a Unix socket. Nothing on this computer's own bus or radios is used.

    python3.12 -B tests/device-radio.py

Needs gcc, libsystemd-dev, dbus-daemon and the Python D-Bus and GLib bindings.
Says nothing about the phone's own radios."""
import os
from pathlib import Path
import re
import socket
import subprocess
import tempfile
import time
import unittest

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "native/device"
OFF, STARTING, ON, JOINING, ONLINE, WRONG_PASSWORD, NO_ADDRESS, FAILED = range(8)
DEVICE, DEVICE_PATH = "org.openflip.Device1", "/org/openflip/Device1"
SYSTEMD, SYSTEMD_PATH = "org.freedesktop.systemd1", "/org/freedesktop/systemd1"
NETWORK, NETWORK_PATH = "org.freedesktop.network1", "/org/freedesktop/network1"
MM, MM_PATH = "org.freedesktop.ModemManager1", "/org/freedesktop/ModemManager1"
PROPS = "org.freedesktop.DBus.Properties"
OBJECTS = "org.freedesktop.DBus.ObjectManager"
WIFI, HOTSPOT, BT, CELL = ("openflip-wifi.service", "openflip-hotspot.service", "bluetooth.service",
                           "ModemManager.service")
MODEM = "openflip-modem.service"
AUDIO = """
#include "internal.h"
int audio_start(struct device *d) { (void)d; return 0; }
int audio_route(struct device *d, const char *r) { (void)d; (void)r; radio_sound_lost(); return 0; }
int audio_call(struct device *d, const char *r) { (void)d; (void)r; return 0; }
int audio_mic_mute(struct device *d, bool m) { (void)d; (void)m; return 0; }
int audio_volume(struct device *d, const char *s, int p) { (void)d; (void)s; (void)p; return 0; }
"""
EXTRA = []      # for the tests of the VPN and of the location, which build on this file
DBusGMainLoop(set_as_default=True)
context = GLib.MainContext.default()


def until(test, what="", seconds=12):
    end = time.monotonic() + seconds
    while not test():
        if time.monotonic() > end:
            raise AssertionError(f"waited in vain: {what}")
        if not context.iteration(False):
            time.sleep(0.002)


def rest(seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if not context.iteration(False):
            time.sleep(0.002)


def escape(name):
    """As wpa_supplicant's printf_encode()."""
    special = {0x22: '\\"', 0x5c: "\\\\", 0x1b: "\\e", 0x0a: "\\n", 0x0d: "\\r", 0x09: "\\t"}
    return "".join(special.get(b) or (chr(b) if 32 <= b <= 126 else f"\\x{b:02x}") for b in name)


class Object(dbus.service.Object):
    def __init__(self, bus, path, **values):
        super().__init__(bus, path)
        self.values = values            # interface with "_" for ".": {key: value}

    @dbus.service.method(PROPS, "ss", "v")
    def Get(self, interface, key):
        return self.values[interface][key]

    @dbus.service.method(PROPS, "s", "a{sv}")
    def GetAll(self, interface):
        return dbus.Dictionary(self.values[interface], signature="sv")

    @dbus.service.method(PROPS, "ssv", "")
    def Set(self, interface, key, value):
        self.change(interface, **{key: value})

    @dbus.service.signal(PROPS, "sa{sv}as")
    def PropertiesChanged(self, interface, changed, gone):
        pass

    def change(self, interface, **changed):
        self.values.setdefault(interface, {}).update(changed)
        self.PropertiesChanged(interface, dbus.Dictionary(changed, signature="sv"), dbus.Array([], "s"))


class Systemd(Object):
    def __init__(self, bus):
        super().__init__(bus, SYSTEMD_PATH)
        self.calls, self.jobs, self.result, self.hold = [], 0, {}, None
        self.units = {name: Object(bus, SYSTEMD_PATH + "/unit/" + re.sub(
            r"[^A-Za-z0-9]", lambda m: f"_{ord(m[0]):02x}", name)) for name in (WIFI, HOTSPOT, BT, CELL, MODEM)}

    def job(self, call, unit):
        self.calls.append((call, unit))
        self.jobs += 1
        path = f"{SYSTEMD_PATH}/job/{self.jobs}"
        if unit != self.hold:
            GLib.timeout_add(5, self.finish, self.jobs, path, call, unit)
        return dbus.ObjectPath(path)

    def finish(self, number, path, call, unit):
        result = self.result.get(unit, "done") if call == "start" else "done"
        if result:
            if result == "done" and unit in self.units:
                self.state(unit, "inactive" if call == "stop" else "active")
            self.JobRemoved(number, path, unit, result)
        return False

    def running(self, unit):
        return self.units[unit].values[SYSTEMD + ".Unit"]["ActiveState"] == "active"

    def state(self, unit, state):
        self.units[unit].change(SYSTEMD + ".Unit", ActiveState=state)

    @dbus.service.method(SYSTEMD + ".Manager", "ss", "o")
    def StartUnit(self, unit, mode):
        assert mode == "replace"
        return self.job("start", str(unit))

    @dbus.service.method(SYSTEMD + ".Manager", "ss", "o")
    def StopUnit(self, unit, mode):
        return self.job("stop", str(unit))

    @dbus.service.method(SYSTEMD + ".Manager", "ss", "o")
    def RestartUnit(self, unit, mode):
        assert mode == "replace"
        return self.job("restart", str(unit))

    @dbus.service.method(SYSTEMD + ".Manager", "", "")
    def Subscribe(self):
        pass

    @dbus.service.signal(SYSTEMD + ".Manager", "uoss")
    def JobRemoved(self, number, job, unit, result):
        pass


class Network(Object):
    def __init__(self, bus):
        super().__init__(bus, NETWORK_PATH)
        self.reloads = 0
        self.link = Object(bus, NETWORK_PATH + "/link/_37")
        self.link.values[NETWORK + ".Link"] = {"AddressState": "off"}

    @dbus.service.method(NETWORK + ".Manager", "s", "io")
    def GetLinkByName(self, name):
        assert name == "wlan0"
        return 7, NETWORK_PATH + "/link/_37"

    @dbus.service.method(NETWORK + ".Manager", "", "")
    def Reload(self):
        self.reloads += 1

    def address(self, state):
        self.link.change(NETWORK + ".Link", AddressState=state)


class Supplicant:
    """One control socket. `air` is what is in reach: name -> (password or None, flags, dBm)."""

    def __init__(self, path, air=(), kept=()):
        self.path, self.air = path, dict(air)
        self.networks = {i: dict(n) for i, n in enumerate(kept)}
        self.calls, self.joined, self.clients, self.saved = [], None, [], 0
        self.peer, self.next = None, len(self.networks)
        self.trouble = {}       # name -> what goes wrong with WPA3: None for no answer, or an event
        self.busy = self.wanted = None
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.socket.bind(str(path))
        self.watch = GLib.io_add_watch(self.socket.fileno(), GLib.PRIORITY_DEFAULT, GLib.IO_IN, self.read)

    def close(self):
        GLib.source_remove(self.watch)
        self.socket.close()
        self.path.unlink()

    def event(self, text):
        if self.peer:
            self.send(b"<3>" + text.encode(), self.peer)

    def soon(self, text):
        GLib.timeout_add(5, lambda: any(self.event(line) for line in text.split("\n")))

    def read(self, *_):
        data, peer = self.socket.recvfrom(4096)
        text = data.decode("latin-1")
        self.calls.append(text)
        self.send(self.answer(text, peer).encode("latin-1"), peer)
        return True

    def send(self, data, peer):
        try:
            self.socket.sendto(data, peer)
        except OSError:     # one end is closed already
            pass

    def name(self, number):
        return bytes.fromhex(self.networks[number].get("ssid", ""))

    def join(self, number):
        name = self.name(number)
        wanted = self.networks[number]
        self.busy = None
        if self.joined is not None:
            self.joined = None
            self.event("CTRL-EVENT-DISCONNECTED bssid=02:00:00:00:00:01 reason=3 locally_generated=1")
        kind = {"WPA-PSK": "PSK", "SAE": "SAE", "NONE": ""}[wanted["key_mgmt"]]
        if name not in self.air or kind not in self.air[name][1]:
            return self.soon("CTRL-EVENT-NETWORK-NOT-FOUND ")
        password = self.air[name][0]
        given = wanted.get("psk")
        self.busy = number
        if kind == "SAE" and name in self.trouble:
            return self.trouble[name] and self.soon(self.trouble[name].replace("=ID", f"={number}"))
        if kind == "SAE" and given != f'"{password}"':
            return self.soon("CTRL-EVENT-AUTH-REJECT 02:00:00:00:00:01 auth_type=3 auth_transaction=2 status_code=15")
        if wanted["key_mgmt"] == "NONE" and password is None or given == f'"{password}"':
            self.joined = number
            return self.soon(f"CTRL-EVENT-CONNECTED - Connection to 02:00:00:00:00:01 completed [id={number} id_str=]")
        self.soon(f'CTRL-EVENT-SSID-TEMP-DISABLED id={number} ssid="{escape(name)}" auth_failures=1 duration=10 '
                  "reason=WRONG_KEY")

    def answer(self, text, peer):
        word, _, more = text.partition(" ")
        if word == "ATTACH":
            self.peer = peer
        elif word == "ADD_NETWORK":
            self.next += 1
            self.networks[self.next] = {}
            return f"{self.next}\n"
        elif word == "SET_NETWORK":
            number, key, value = more.split(" ", 2)
            self.networks[int(number)][key] = value
        elif word == "REMOVE_NETWORK":
            for number in list(self.networks) if more == "all" else [int(more)]:
                if self.joined == number:
                    self.joined = None
                self.networks.pop(number, None)
        elif word == "SELECT_NETWORK":
            if self.networks[int(more)].get("mode") == "2":
                self.soon("AP-ENABLED ")
            elif self.busy == int(more):
                pass            # as the real one: it is at it already
            else:
                self.wanted = int(more)
                self.join(int(more))
        elif word == "DISABLE_NETWORK":
            self.busy = None if self.busy == int(more) else self.busy
        elif word == "SAVE_CONFIG":
            self.saved += 1
        elif word == "LIST_NETWORKS":
            last = int(more.partition("=")[2] or -1)
            return "network id / ssid / bssid / flags\n" + "".join(
                f"{i}\t{escape(self.name(i))}\tany\t{'[CURRENT]' if i == self.joined else ''}\n"
                for i in sorted(self.networks) if i > last)
        elif word == "STATUS":
            if self.joined is None:
                return "wpa_state=DISCONNECTED\n"
            return (f"bssid=02:00:00:00:00:01\nfreq=2412\nssid={escape(self.name(self.joined))}\nid={self.joined}\n"
                    "mode=station\nwpa_state=COMPLETED\n")
        elif word == "BSS":
            first = int(re.match(r"RANGE=(\d+)-", more)[1])
            page = [(i, n) for i, n in enumerate(self.air) if i >= first][:3]   # small pages on purpose
            return "====\n".join(f"id={i}\nlevel={self.air[n][2]}\nflags={self.air[n][1]}\nssid={escape(n)}\n"
                                 for i, n in page) + ("####\n" if page and page[-1][0] == len(self.air) - 1 else
                                                      "====\n" if page else "")
        elif word == "SCAN":
            self.soon("CTRL-EVENT-SCAN-RESULTS ")
            if self.joined is None and self.busy is None and self.wanted in self.networks:
                self.join(self.wanted)
        elif word == "SIGNAL_POLL":
            return "RSSI=-60\nLINKSPEED=65\nNOISE=9999\nFREQUENCY=2412\n"
        elif word == "STA-FIRST":
            return f"{self.clients[0]}\nflags=[AUTH][ASSOC]\n" if self.clients else ""
        return "OK\n"


class Modem(Object):
    """What openflip-phone asks of it is done here by connect()."""

    def __init__(self, bus, state=3, number=0):
        super().__init__(bus, f"{MM_PATH}/Modem/{number}")
        self.bus, self.calls, self.bearers = bus, [], {}
        self.values[MM + ".Modem"] = {"State": dbus.Int32(state), "Bearers": dbus.Array([], "o")}
        self.values[MM + ".Modem.Time"] = {}
        self.time = "1980-01-01T00:00:00+00:00"
        self.ip4 = {"method": dbus.UInt32(2), "address": "10.64.1.2", "prefix": dbus.UInt32(30),
                    "gateway": "10.64.1.1", "dns1": "192.0.2.53", "mtu": dbus.UInt32(1410)}
        self.ip6 = {"method": dbus.UInt32(0)}

    def tree(self):
        return {dbus.ObjectPath(self._object_path): {
            name: dbus.Dictionary(values, signature="sv") for name, values in self.values.items()}}

    def state(self, state):
        self.change(MM + ".Modem", State=dbus.Int32(state))

    def connect(self, number=0, interface="wwan0", kind=1, **ip4):
        bearer = self.bearers.get(number)
        if not bearer:
            bearer = self.bearers[number] = Object(self.bus, f"{MM_PATH}/Bearer/{number}")
            bearer.values[MM + ".Bearer"] = {"Interface": "", "Connected": False, "BearerType": dbus.UInt32(kind)}
            self.change(MM + ".Modem", Bearers=dbus.Array([b._object_path for b in self.bearers.values()], "o"))
        bearer.change(MM + ".Bearer", Interface=interface, Connected=True,
                      Ip4Config=dbus.Dictionary({**self.ip4, **ip4}, signature="sv"),
                      Ip6Config=dbus.Dictionary(self.ip6, signature="sv"))
        return bearer

    # Anything that connects, enables or unlocks is somebody else's business.
    @dbus.service.method(MM + ".Modem", "b", "")
    def Enable(self, on):
        self.calls.append("enable")

    @dbus.service.method(MM + ".Modem.Simple", "a{sv}", "o")
    def Connect(self, wanted):
        self.calls.append("connect")
        return dbus.ObjectPath("/")

    @dbus.service.method(MM + ".Modem.Time", "", "s")
    def GetNetworkTime(self):
        return self.time

    @dbus.service.signal(MM + ".Modem.Time", "s")
    def NetworkTimeChanged(self, text):
        pass


class Manager(Object):
    """ModemManager's or BlueZ's list of objects."""

    def __init__(self, bus, path, objects):
        super().__init__(bus, path)
        self.objects = objects

    @dbus.service.method(OBJECTS, "", "a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        merged = {}
        for item in self.objects:
            merged.update(item.tree())
        return dbus.Dictionary(merged, signature="oa{sa{sv}}")

    @dbus.service.signal(OBJECTS, "oa{sa{sv}}")
    def InterfacesAdded(self, path, interfaces):
        pass

    @dbus.service.signal(OBJECTS, "oas")
    def InterfacesRemoved(self, path, interfaces):
        pass


class Adapter(Object):
    interface = "org.bluez.Adapter1"

    def __init__(self, bus):
        super().__init__(bus, "/org/bluez/hci0")
        self.calls, self.values[self.interface] = [], {"Powered": False}

    def tree(self):
        return {dbus.ObjectPath(self._object_path): {
            self.interface: dbus.Dictionary(self.values[self.interface], signature="sv")}}

    @dbus.service.method(interface, "", "")
    def StartDiscovery(self):
        self.calls.append("scan")

    @dbus.service.method(interface, "", "")
    def StopDiscovery(self):
        self.calls.append("stop")

    @dbus.service.method(interface, "o", "")
    def RemoveDevice(self, path):
        self.calls.append(("remove", str(path)))


class Peer(Object):
    interface = "org.bluez.Device1"

    def __init__(self, bus, number, **values):
        address = f"02:00:00:00:00:{number:02X}"
        super().__init__(bus, "/org/bluez/hci0/dev_" + address.replace(":", "_"))
        self.bus, self.calls, self.address = bus, [], address
        self.values[self.interface] = {"Address": address, "Alias": address.replace(":", "-"), "Paired": False,
                                       "Connected": False, **values}

    tree = Adapter.tree

    def question(self, member, *args):
        agent = self.bus.get_object(self.agent, DEVICE_PATH + "/agent", introspect=False)
        try:
            return getattr(agent, member)(dbus.ObjectPath(self._object_path), *args,
                                          dbus_interface="org.bluez.Agent1", timeout=5)
        except dbus.DBusException as error:
            return error.get_dbus_name()

    @dbus.service.method(interface, "", "", async_callbacks=("good", "bad"))
    def Pair(self, good, bad):
        self.calls.append("pair")
        self.good = good

    @dbus.service.method(interface, "", "")
    def Connect(self):
        self.calls.append("connect")
        self.change(self.interface, Connected=True)

    @dbus.service.method(interface, "", "")
    def Disconnect(self):
        self.calls.append("disconnect")
        self.change(self.interface, Connected=False)


class Agents(Object):
    def __init__(self, bus):
        super().__init__(bus, "/org/bluez")
        self.calls = []

    @dbus.service.method("org.bluez.AgentManager1", "os", "", sender_keyword="who")
    def RegisterAgent(self, path, ability, who=None):
        self.calls.append((str(path), str(ability)))
        Peer.agent = who

    @dbus.service.method("org.bluez.AgentManager1", "o", "")
    def RequestDefaultAgent(self, path):
        self.calls.append("default")


def setUpModule():
    global BUILD, EXE
    temp = tempfile.TemporaryDirectory(prefix="openflip-radio-")
    unittest.addModuleCleanup(temp.cleanup)
    BUILD = Path(temp.name)
    for name in ("wpa", "persist/bluetooth"):
        (BUILD / name).mkdir(parents=True)
    (BUILD / "audio.c").write_text(AUDIO)
    EXE = BUILD / "openflip-device"
    defines = {"CONTROL_DIR": BUILD / "wpa", "NETWORK_DIR": BUILD / "network",
               "PERSIST_DIR": BUILD / "persist"}
    sources = [p for p in sorted(SOURCE.glob("*.c")) if p.name not in ("audio.c", "client-stub.c", "fake.c")]
    flags = subprocess.run(["pkg-config", "--cflags", "--libs", "libsystemd"], check=True, text=True,
                           capture_output=True).stdout.split()
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-O1", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=undefined", "-I", SOURCE, "-DOPENFLIP_TEST_CLOCK",
                    *(f'-D{key}="{value}"' for key, value in defines.items()),
                    *sources, BUILD / "audio.c", *EXTRA, "-o", EXE, *flags], check=True)


class Radios(unittest.TestCase):
    hurry = 20

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="openflip-radio-run-")
        self.addCleanup(self.temp.cleanup)
        self.dir = Path(self.temp.name)
        (self.dir / "sys/class/rtc/rtc0").mkdir(parents=True)
        self.daemon = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address"],
                                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        self.addCleanup(self.stop, self.daemon)
        self.address = self.daemon.stdout.readline().strip()
        self.bus = self.connection(SYSTEMD)
        self.systemd = Systemd(self.bus)
        self.network = Network(self.connection(NETWORK))
        self.service = self.supplicant = None
        self.log = open(self.dir / "log", "w+")
        self.addCleanup(self.log.close)
        self.addCleanup(self.end)

    def connection(self, name):
        bus = dbus.bus.BusConnection(self.address)
        bus.set_exit_on_disconnect(False)
        assert bus.request_name(name, dbus.bus.NAME_FLAG_DO_NOT_QUEUE) == 1
        self.addCleanup(bus.close)
        return bus

    def stop(self, process):
        process.terminate()
        process.wait(10)
        if process.stdout:
            process.stdout.close()

    def start(self):
        env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=self.address, ASAN_OPTIONS="detect_leaks=0")
        self.service = subprocess.Popen(
            [EXE, "daemon", "--sysfs", self.dir / "sys", "--dev", self.dir, "--state", self.dir / "state",
             "--uevents", self.dir / "uevents", "--hurry", str(self.hurry)], stderr=self.log, env=env, umask=0o077)
        until(lambda: self.bus.name_has_owner(DEVICE) or self.service.poll() is not None, "the service")
        self.assertIsNone(self.service.poll(), self.said())

    def end(self):
        if self.supplicant:
            self.supplicant.close()
            self.supplicant = None
        if self.service and self.service.poll() is None:
            self.stop(self.service)
        if self.service:
            self.assertEqual(self.service.returncode, 0, self.said())
        self.service = None

    def said(self):
        return Path(self.log.name).read_text()

    def call(self, method, *args, signature=None):
        answer = []
        self.bus.call_async(DEVICE, DEVICE_PATH, DEVICE, method, signature, args,
                            lambda *values: answer.append(values[0] if values else None), answer.append, timeout=5)
        until(lambda: answer, method)
        return answer[0]

    def state(self, key):
        return self.call("GetState").get(key)

    def reaches(self, key, value):
        until(lambda: self.state(key) == value, f"{key} = {value}, is {self.state(key)}")

    def asked(self, call, unit):
        return self.systemd.calls.count((call, unit))

    def wifi(self, air=(), kept=()):
        if not self.supplicant:
            self.supplicant = Supplicant(BUILD / "wpa/wlan0", air, kept)
        self.start()
        self.assertIsNone(self.call("SetRadio", "wifi", True, signature="sb"))
        self.reaches("wifi", ON)
        return self.supplicant

    def list(self):
        return [(str(n), int(s), bool(a), bool(b), bool(c)) for n, s, a, b, c in self.call("WifiNetworks")]

    # ---- what runs ----

    def test_everything_is_off_until_asked(self):
        self.start()
        rest(0.3)
        self.assertEqual({call for call, unit in self.systemd.calls}, {"stop"})
        for name in ("wifi", "bluetooth", "cellular", "hotspot"):
            self.assertEqual(self.state(name), OFF)
        for name in ("wifi", "bluetooth", "cellular", "flight", "hotspot"):
            self.assertEqual(self.state("radio_" + name), 0)
        self.assertIsInstance(self.call("SetRadio", "microwave", True, signature="sb"), dbus.DBusException)

    def test_choice_is_kept_and_flight_mode_restores_it(self):
        self.wifi()
        self.call("SetRadio", "bluetooth", True, signature="sb")
        until(lambda: self.asked("start", BT))
        self.call("SetRadio", "flight", True, signature="sb")
        for unit in (WIFI, BT):
            until(lambda: self.systemd.calls[::-1].index(("stop", unit)) < self.systemd.calls[::-1].index(("start", unit)))
        self.assertEqual([self.state(k) for k in ("wifi", "bluetooth", "radio_wifi", "radio_flight")], [OFF, OFF, 1, 1])
        # Asked for in flight mode: remembered, not started.
        self.call("SetRadio", "cellular", True, signature="sb")
        rest(0.2)
        self.assertEqual(self.asked("start", CELL), 0)
        self.end()
        self.systemd.calls.clear()
        self.start()
        rest(0.3)
        self.assertEqual({call for call, unit in self.systemd.calls}, {"stop"})
        self.call("SetRadio", "flight", False, signature="sb")
        until(lambda: all(self.asked("start", unit) for unit in (WIFI, BT, CELL)))
        self.assertEqual(self.asked("start", HOTSPOT), 0)
        self.assertEqual((self.dir / "state/settings").stat().st_mode & 0o777, 0o600)

    def test_turned_on_while_its_processor_goes_down(self):
        """As on the phone on 2027-01-02: wlan0 was still there when systemd
        planned the start, and gone when it began."""
        self.supplicant = Supplicant(BUILD / "wpa/wlan0", (), ())
        self.start()
        self.systemd.result[WIFI] = "dependency"
        self.call("SetRadio", "wifi", True, signature="sb")
        until(lambda: self.asked("start", WIFI) == 1)
        rest(0.03)
        self.assertEqual(self.state("wifi"), STARTING)
        self.systemd.result[WIFI] = "done"
        self.reaches("wifi", ON)
        self.assertEqual(self.asked("start", WIFI), 2)
        # Once only: what fails again has a real reason.
        self.systemd.result[BT] = "dependency"
        self.call("SetRadio", "bluetooth", True, signature="sb")
        self.reaches("bluetooth", FAILED)
        rest(0.5)
        self.assertEqual(self.asked("start", BT), 2)

    def test_first_failure_waits_for_the_owner_and_a_crash_does_not(self):
        self.systemd.result[BT] = "failed"
        self.start()
        self.call("SetRadio", "bluetooth", True, signature="sb")
        self.reaches("bluetooth", FAILED)
        rest(1)
        self.assertEqual(self.asked("start", BT), 1)
        self.systemd.result[BT] = "done"
        self.call("SetRadio", "bluetooth", True, signature="sb")
        for crash in range(1, 5):
            until(lambda: self.systemd.running(BT))
            rest(0.1)
            self.systemd.state(BT, "failed")
            self.reaches("bluetooth", FAILED)
            if crash < 4:
                until(lambda: self.asked("start", BT) == 2 + crash)
        rest(1)
        self.assertEqual(self.asked("start", BT), 5)

    # ---- Wi-Fi ----

    home = {b"Home": ("correct horse", "[WPA2-PSK-CCMP][ESS]", -50), b"Cafe": (None, "[ESS]", -70),
            b"Tower": ("x", "[WPA2-EAP-CCMP][ESS]", -60), b"\0\0\0": ("x", "[WPA2-PSK-CCMP][ESS]", -40)}

    def test_wrong_then_right_password_and_address(self):
        air = self.wifi(self.home)
        until(lambda: len(self.list()) == 3)
        self.assertEqual(self.list()[0], ("Home", 100, True, False, False))
        self.call("WifiJoin", "Home", "wrong horse", signature="ss")
        self.reaches("wifi", WRONG_PASSWORD)
        until(lambda: not air.networks, "the entry with the wrong password is gone")
        self.assertEqual(air.saved, 0)
        self.assertIsInstance(self.call("WifiJoin", "Home", "short", signature="ss"), dbus.DBusException)
        self.assertEqual(self.state("wifi"), WRONG_PASSWORD)

        self.call("WifiJoin", "Home", "correct horse", signature="ss")
        self.reaches("wifi", JOINING)
        self.reaches("wifi", NO_ADDRESS)
        self.assertEqual(self.state("wifi_name"), "Home")
        self.network.address("routable")
        self.reaches("wifi", ONLINE)
        self.reaches("wifi_signal", 80)
        until(lambda: air.saved and self.list()[0] == ("Home", 100, True, True, True))
        # The router goes away. The name must not stay on the screen.
        self.network.address("off")
        air.joined = None
        air.event("CTRL-EVENT-DISCONNECTED bssid=02:00:00:00:00:01 reason=4")
        self.reaches("wifi", ON)
        self.assertEqual(self.state("wifi_name"), "")
        before = air.calls.count("SCAN")
        until(lambda: air.calls.count("SCAN") > before + 1, "looks for a saved network")

    def test_open_hidden_unsupported_and_missing(self):
        air = self.wifi(self.home)
        until(lambda: len(self.list()) == 3)
        self.call("WifiJoin", "Cafe", "", signature="ss")
        self.reaches("wifi", JOINING)
        until(lambda: self.state("wifi_name") == "Cafe" and air.saved)
        self.assertEqual(air.networks[air.joined]["key_mgmt"], "NONE")
        self.assertIsInstance(self.call("WifiJoin", "Tower", "whatever12", signature="ss"), dbus.DBusException)
        self.assertEqual(self.state("wifi"), FAILED)
        self.assertIsInstance(self.call("WifiJoin", "Home", "", signature="ss"), dbus.DBusException)
        air.air[b"Cellar"] = ("quiet corner", "[WPA2-PSK-CCMP][ESS]", -60)
        self.call("WifiJoin", "Cellar", "quiet corner", signature="ss")
        until(lambda: self.state("wifi_name") == "Cellar" and self.state("wifi") == JOINING and air.saved > 1)
        self.assertEqual(air.networks[air.joined]["scan_ssid"], "1")
        self.call("WifiJoin", "Nowhere", "quiet corner", signature="ss")
        self.reaches("wifi", FAILED)
        until(lambda: all(air.name(i) != b"Nowhere" for i in air.networks))

    both, only = "[WPA2-PSK+SAE-CCMP][SAE-H2E][ESS]", "[WPA2-SAE-CCMP][SAE-H2E][ESS]"

    def joins(self, air, name, password, kind):
        self.call("WifiJoin", name, password, signature="ss")
        until(lambda: air.joined is not None and air.name(air.joined) == name.encode() and
              self.list()[0][0] == name and self.list()[0][3:] == (True, True), f"joined {name}")
        entry = air.networks[air.joined]
        self.assertEqual((entry["key_mgmt"], entry["ieee80211w"]), {"WPA3": ("SAE", "2"), "WPA2": ("WPA-PSK", "0")}[kind])

    def test_wpa3_alone(self):
        air = self.wifi({b"New": ("correct horse", self.only, -50)})
        until(lambda: self.list() == [("New", 100, True, False, False)])
        self.assertIn("SET sae_pwe 2", air.calls)
        self.call("WifiJoin", "New", "wrong horse", signature="ss")
        self.reaches("wifi", WRONG_PASSWORD)
        until(lambda: not air.networks, "the entry with the wrong password is gone")
        self.assertEqual(air.saved, 0)
        self.joins(air, "New", "correct horse", "WPA3")
        # The password was changed while the phone was away.
        air.joined = None
        air.event("CTRL-EVENT-DISCONNECTED bssid=02:00:00:00:00:01 reason=4")
        self.reaches("wifi", ON)
        air.event("CTRL-EVENT-AUTH-REJECT 02:00:00:00:00:01 auth_type=3 auth_transaction=1 status_code=17")
        rest(0.1)
        self.assertEqual(self.state("wifi"), ON)
        air.event("CTRL-EVENT-AUTH-REJECT 02:00:00:00:00:01 auth_type=3 auth_transaction=2 status_code=15")
        self.reaches("wifi", WRONG_PASSWORD)

    def test_wpa3_that_never_answers(self):
        air = self.wifi({b"New": ("correct horse", self.only, -50)})
        air.trouble[b"New"] = None
        until(self.list)
        self.call("WifiJoin", "New", "correct horse", signature="ss")
        self.reaches("wifi", FAILED)
        until(lambda: not air.networks)
        self.assertNotIn("WPA-PSK", " ".join(air.calls))

    def test_wpa3_or_wpa2(self):
        reject = "CTRL-EVENT-AUTH-REJECT 02:00:00:00:00:01 auth_type=3 auth_transaction="
        trouble = {b"Silent": None, b"Refuses": reject + "1 status_code=1", b"Odd": reject + "2 status_code=15",
                   b"Breaks": (gone := 'CTRL-EVENT-SSID-TEMP-DISABLED id=ID ssid="" auth_failures=4 duration=10 reason=CONN_FAILED'),
                   b"Both at once": reject + "2 status_code=1\n" + gone}
        names = [b"Both", *trouble]
        air = self.wifi({name: ("correct horse", self.both, -50 - i) for i, name in enumerate(names)})
        air.trouble = trouble
        until(lambda: len(self.list()) == len(names))
        self.call("WifiJoin", "Both", "wrong horse", signature="ss")
        self.reaches("wifi", WRONG_PASSWORD)
        until(lambda: not air.networks)
        self.assertEqual([c.split()[3] for c in air.calls if " key_mgmt " in c], ["SAE", "WPA-PSK"])
        for name in names:
            with self.subTest(name=name):
                self.joins(air, name.decode(), "correct horse", "WPA2" if name in trouble else "WPA3")
        self.assertEqual(len(air.networks), len(names))
        self.assertNotRegex(self.said(), "horse|Both|Silent")

    def test_wpa3_found_out_later(self):
        # Hidden, and a saved network whose router changed to WPA3.
        kept = [{"ssid": b"Home".hex(), "key_mgmt": "WPA-PSK", "psk": '"correct horse"', "ieee80211w": "0"}]
        air = self.wifi({b"Home": ("correct horse", self.only, -50)}, kept)
        until(lambda: self.list() and self.list()[0][1:4] == (100, True, True))
        self.joins(air, "Home", "", "WPA3")
        rest(0.3)   # no scan is being read any more
        air.air[b"Cellar"] = ("quiet corner", self.only, -40)
        self.call("WifiJoin", "Cellar", "quiet corner", signature="ss")
        until(lambda: air.joined is not None and air.name(air.joined) == b"Cellar")
        self.assertEqual((air.networks[air.joined]["key_mgmt"], air.networks[air.joined]["scan_ssid"]), ("SAE", "1"))

    def test_saved_network_needs_no_password_and_can_be_forgotten(self):
        kept = [{"ssid": b"Home".hex(), "key_mgmt": "WPA-PSK", "psk": '"old"'},
                {"ssid": b"Home".hex(), "key_mgmt": "WPA-PSK", "psk": '"correct horse"'}]
        air = self.wifi(self.home, kept)
        until(lambda: self.list() and self.list()[0][3])
        self.call("WifiJoin", "Home", "", signature="ss")
        until(lambda: self.list()[0][4] and list(air.networks) == [1], "joined, the older entry is gone")
        air.networks[5] = dict(kept[0])
        self.call("WifiForget", "Home", signature="s")
        until(lambda: not air.networks and air.saved, "both entries are gone")
        self.assertIsInstance(self.call("WifiForget", "Home", signature="s"), dbus.DBusException)

    def test_hostile_names(self):
        flags = "[WPA2-PSK-CCMP][ESS]"
        names = [b'"; psk="x', b"two\nlines\t=", b"\xff\xfe\x80 raw", b"back\\slash\\x41", "Café 日本".encode(),
                 b'" reason=WRONG_KEY', b"id=9\n====\n", b"a" * 32, b"\xf0\x9f\x98", b"%s%n%x", b"#1 <3>CTRL"]
        air = self.wifi({name: ('pass "word" #1', flags, -40 - i) for i, name in enumerate(names)})
        until(lambda: len(self.list()) == len(names))
        shown = [name for name, *_ in self.list()]
        self.assertEqual(shown, ['"; psk="x', "two?lines?=", "??? raw", "back\\slash\\x41", "Café 日本",
                                 '" reason=WRONG_KEY', "id=9?====?", "a" * 32, "???", "%s%n%x", "#1 <3>CTRL"])
        for name, text in zip(names, shown):
            with self.subTest(name=name):
                self.call("WifiJoin", text, 'pass "word" #1', signature="ss")
                until(lambda: air.joined is not None and air.name(air.joined) == name)
                self.assertEqual(air.networks[air.joined]["psk"], '"pass "word" #1"')
                until(lambda: self.list()[0] == (text, self.list()[0][1], True, True, True), "joined and saved")
                self.assertEqual(self.state("wifi_name"), text)
        # A name that looks like the reason is not one.
        air.joined = None
        air.event("CTRL-EVENT-DISCONNECTED bssid=02:00:00:00:00:01 reason=4")
        self.reaches("wifi", ON)
        air.event('CTRL-EVENT-SSID-TEMP-DISABLED id=1 ssid="\\" reason=WRONG_KEY" auth_failures=1 duration=10 reason=CONN_FAILED')
        rest(0.1)
        self.assertEqual(self.state("wifi"), ON)
        self.assertNotRegex(self.said(), "psk|raw|word|WRONG|Caf")

    def test_dark_screen_stops_the_looking(self):
        light = self.dir / "sys/class/backlight/backlight"
        light.mkdir(parents=True)
        for name, value in (("max_brightness", "255"), ("brightness", "0"), ("bl_power", "0")):
            (light / name).write_text(value + "\n")
        kept = [{"ssid": b"Away".hex(), "key_mgmt": "NONE"}]
        self.supplicant = Supplicant(BUILD / "wpa/wlan0", {}, kept)
        air = self.wifi()
        (light / "brightness").write_text("0\n")    # the service lit it at its start
        rest(0.7)
        before = air.calls.count("SCAN")
        rest(1.5)
        self.assertEqual(air.calls.count("SCAN"), before)
        # Something in the dark that needs the network, such as a look for messages
        held = self.call("Inhibit", "test", signature="s").take()
        until(lambda: air.calls.count("SCAN") > before, "looks for whoever holds the phone awake")
        os.close(held)
        rest(0.7)
        before = air.calls.count("SCAN")
        rest(1.5)
        self.assertEqual(air.calls.count("SCAN"), before)
        (light / "brightness").write_text("100\n")
        until(lambda: air.calls.count("SCAN") > before, "looks again when lit")

    def test_supplicant_that_comes_late_and_restarts(self):
        self.start()
        self.call("SetRadio", "wifi", True, signature="sb")
        rest(0.3)
        self.assertEqual(self.state("wifi"), STARTING)
        self.supplicant = Supplicant(BUILD / "wpa/wlan0", self.home)
        self.reaches("wifi", ON)
        self.supplicant.close()
        self.supplicant = Supplicant(BUILD / "wpa/wlan0", self.home)
        until(lambda: "ATTACH" in self.supplicant.calls, "a new socket is found")

    # ---- mobile data ----

    def cellular(self, **values):
        self.modem = Modem(self.connection(MM), **values)
        self.manager = Manager(self.modem.bus, MM_PATH, [self.modem])
        self.start()
        self.call("SetRadio", "cellular", True, signature="sb")

    def file(self):
        try:
            return (BUILD / "network/50-openflip-mobile.network").read_text()
        except FileNotFoundError:
            return ""

    def test_a_connected_bearer_gets_its_address(self):
        self.cellular()
        self.reaches("cellular", ON)
        self.modem.state(8)
        self.reaches("cellular", ONLINE)
        self.modem.connect(7, "wwan1", kind=2)      # the one LTE attaches with
        rest(0.2)
        self.assertEqual(self.file(), "")
        bearer = self.modem.connect()
        until(self.file, "the address")
        text = self.file()
        # systemd-networkd isn't root, and the unit's umask is 077.
        modes = [p.stat().st_mode & 0o777 for p in (BUILD / "network", BUILD / "network/50-openflip-mobile.network")]
        self.assertEqual(modes, [0o755, 0o644])
        for line in ("Name=wwan0", "MTUBytes=1410", "Address=10.64.1.2/30", "DNS=192.0.2.53", "Metric=2000"):
            self.assertIn(line + "\n", text)
        # Counters change nothing, a second bearer neither, a new address does.
        rest(0.1)
        reloads = self.network.reloads
        bearer.change(MM + ".Bearer", Stats=dbus.Dictionary({"rx-bytes": dbus.UInt64(1)}, signature="sv"))
        mms = self.modem.connect(1, "wwan2", address="10.99.0.1")
        rest(0.2)
        mms.change(MM + ".Bearer", Connected=False)
        rest(0.2)
        self.assertEqual((self.file(), self.network.reloads), (text, reloads))
        self.modem.connect(address="10.64.1.9")
        until(lambda: "Address=10.64.1.9/30\n" in self.file(), "the new address")
        bearer.change(MM + ".Bearer", Connected=False)
        until(lambda: not self.file(), "the address is taken back")
        self.assertEqual(self.state("cellular"), ONLINE)
        self.modem.connect()
        until(self.file, "the address again")
        # The modem crashes and comes back with a new number.
        self.manager.InterfacesRemoved(dbus.ObjectPath(self.modem._object_path), [MM + ".Modem"])
        self.reaches("cellular", STARTING)
        self.assertEqual(self.file(), "")
        until(lambda: self.asked("start", CELL) == 2, "ModemManager starts again")
        self.call("SetRadio", "cellular", False, signature="sb")
        self.reaches("cellular", OFF)
        self.assertEqual(self.modem.calls, [])

    def test_bearer_that_was_there_first_and_odd_addresses(self):
        self.modem = Modem(self.connection(MM), state=11)
        self.manager = Manager(self.modem.bus, MM_PATH, [self.modem])
        self.modem.connect()
        self.start()
        self.call("SetRadio", "cellular", True, signature="sb")
        until(self.file, "the address")
        self.modem.connect(address="10.0.0.1\n[Network]\nDHCP=yes")
        until(lambda: not self.file(), "no address from nonsense")
        self.modem.connect(interface="../x")
        rest(0.2)
        self.assertEqual((self.file(), self.state("cellular")), ("", ONLINE))

    def test_locked_sim_is_left_alone(self):
        self.cellular(state=2)
        self.reaches("cellular", ON)
        rest(0.5)
        self.assertEqual(self.modem.calls, [])

    def test_modem_that_is_missing_or_crashes(self):
        bus = self.connection(MM)
        self.manager = Manager(bus, MM_PATH, [])
        self.start()
        self.call("SetRadio", "cellular", True, signature="sb")
        until(lambda: self.systemd.calls[-2:] == [("start", CELL), ("stop", CELL)], "a stop", 20)
        self.reaches("cellular", FAILED)
        # The whole chain once more, this time with a modem.
        self.modem = Modem(bus, state=8)
        self.manager.objects = [self.modem]
        self.reaches("cellular", ONLINE)
        self.manager.objects = []
        self.manager.InterfacesRemoved(dbus.ObjectPath(self.modem._object_path), [MM + ".Modem"])
        until(lambda: self.file() == "", "the address to go")
        until(lambda: self.systemd.calls.count(("stop", CELL)) == 3, "a stop after the crash", 20)

    def test_sound_that_goes_while_the_modem_should_run(self):
        """The test's own AudioRoute loses the sound card."""
        lose = lambda: self.call("AudioRoute", "speaker")
        restarts = lambda: self.asked("restart", MODEM)
        self.start()
        lose()                                              # somebody stopped the modem
        rest(0.3)
        self.assertEqual(restarts(), 0)
        self.systemd.state(MODEM, "active")
        for crash in range(1, 5):
            lose()
            rest(0.3)
            self.assertEqual(restarts(), min(crash, 3))
        self.end()
        # Our own restart takes the card away once more, and that is no crash.
        self.systemd.calls.clear()
        self.systemd.hold = MODEM
        self.start()
        lose()
        until(restarts)
        lose()
        rest(0.3)
        self.assertEqual(restarts(), 1)
        self.systemd.hold = None
        self.systemd.JobRemoved(self.systemd.jobs, f"{SYSTEMD_PATH}/job/{self.systemd.jobs}", MODEM, "done")
        lose()
        until(lambda: restarts() == 2)

    def test_network_time(self):
        self.cellular(state=8)
        self.reaches("cellular", ONLINE)
        self.assertIsNone(self.state("test_clock"))     # 1980 was refused
        self.modem.NetworkTimeChanged(time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(time.time() + 7200 + 30)) + "+02:00")
        self.reaches("test_clock", "later")
        self.modem.NetworkTimeChanged(time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(time.time() - 3600 - 90)) + "-01")
        self.reaches("test_clock", "earlier")

    def test_time_set_by_hand(self):
        sync = "systemd-timesyncd.service"
        flag = self.dir / "state/clock-by-hand"
        ahead = lambda s: time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(time.time() + s)) + "+00:00"
        self.cellular(state=8)
        self.reaches("cellular", ONLINE)
        self.call("SetTime", dbus.Int64(time.time()))
        until(lambda: self.asked("stop", sync), "timesyncd stops")
        self.assertTrue(flag.exists())
        rest(0.1)
        self.assertIsNone(self.state("test_clock"))     # nothing to put right
        self.modem.NetworkTimeChanged(ahead(600))
        rest(0.1)
        self.assertIsNone(self.state("test_clock"))     # the operator is not asked
        # Also after a restart, and the same wish again does nothing.
        self.end()
        self.start()
        self.reaches("cellular", ONLINE)
        self.call("SetTime", dbus.Int64(time.time() + 600))
        self.modem.NetworkTimeChanged(ahead(600))
        rest(0.1)
        self.assertEqual((self.state("test_clock"), self.asked("stop", sync)), (None, 1))
        # Back to the networks.
        self.call("SetTime", dbus.Int64(0))
        until(lambda: self.asked("start", sync), "timesyncd starts")
        self.assertFalse(flag.exists())
        self.modem.NetworkTimeChanged(ahead(600))
        self.reaches("test_clock", "later")
        self.assertIsInstance(self.call("SetTime", dbus.Int64(-1)), dbus.DBusException)

    def test_late_answer_does_not_win_over_the_owner(self):
        self.start()
        self.call("SetTime", dbus.Int64(time.time() - 600))     # timesyncd moved the clock meanwhile
        self.reaches("test_clock", "earlier")
        self.call("SetTime", dbus.Int64(0))                     # without a network it starts with the next one
        rest(0.1)
        self.assertEqual(self.asked("start", "systemd-timesyncd.service"), 0)

    def test_kept_time(self):
        (self.dir / "state").mkdir()
        (self.dir / "sys/class/rtc/rtc0/since_epoch").write_text("5000\n")
        (self.dir / "state/settings").write_text(f"clock_offset {int(time.time()) + 600 - 5000}\n")
        self.start()
        self.assertEqual(self.state("test_clock"), "later")
        self.end()
        (self.dir / "state/settings").write_text(f"clock_offset {int(time.time()) - 600 - 5000}\n")
        self.start()
        self.assertIsNone(self.state("test_clock"))

    # ---- Bluetooth ----

    def bluetooth(self, *peers):
        bus = self.connection("org.bluez")
        self.agents, self.adapter = Agents(bus), Adapter(bus)
        self.peers = [Peer(bus, i + 1, **values) for i, values in enumerate(peers)]
        self.bluez = Manager(bus, "/", [self.adapter, *self.peers])
        self.start()
        self.call("SetRadio", "bluetooth", True, signature="sb")
        self.reaches("bluetooth", ON)

    def devices(self):
        return [(str(a), str(n), bool(p), bool(c), bool(s)) for a, n, p, c, s in self.call("BluetoothDevices")]

    def test_pairs_only_what_was_picked(self):
        long = "é" * 20
        self.bluetooth({"Name": "Phones", "Alias": "Phones", "Icon": "audio-headphones"}, {},
                       {"Name": long, "Alias": long})
        self.assertTrue(self.adapter.values["org.bluez.Adapter1"]["Powered"])
        until(lambda: self.agents.calls == [(DEVICE_PATH + "/agent", "NoInputNoOutput"), "default"])
        phones, silent, other = self.peers
        # The one without a name is a beacon, not something to pair with.
        self.assertEqual(self.devices(), [(phones.address, "Phones", False, False, True),
                                          (other.address, "é" * 16, False, False, False)])
        rejected = "org.bluez.Error.Rejected"
        number = dbus.UInt32(123456)
        self.assertEqual(phones.question("RequestConfirmation", number), rejected)
        self.call("BluetoothScan", True, signature="b")
        self.call("BluetoothPair", phones.address, signature="s")
        until(lambda: phones.calls == ["pair"])
        self.assertIsNone(phones.question("RequestConfirmation", number))
        self.assertIsNone(phones.question("RequestAuthorization"))
        self.assertEqual(phones.question("RequestPinCode"), "0000")
        self.assertEqual(other.question("RequestConfirmation", number), rejected)
        self.assertEqual(other.question("RequestPinCode"), rejected)
        self.assertEqual(phones.question("DisplayPasskey", number, dbus.UInt16(0)), rejected)
        phones.change("org.bluez.Device1", Paired=True)
        phones.good()
        until(lambda: phones.calls == ["pair", "connect"])
        self.assertTrue(phones.values["org.bluez.Device1"]["Trusted"])
        self.reaches("bluetooth", ONLINE)
        self.assertEqual(self.state("bluetooth_audio"), 1)
        # Paired: its services may connect. The question of pairing is over.
        self.assertIsNone(phones.question("AuthorizeService", "0000110b-0000-1000-8000-00805f9b34fb"))
        self.assertEqual(phones.question("RequestAuthorization"), rejected)
        self.call("BluetoothConnect", phones.address, False, signature="sb")
        self.reaches("bluetooth", ON)
        self.call("BluetoothForget", phones.address, signature="s")
        until(lambda: ("remove", phones._object_path) in self.adapter.calls)
        self.bluez.InterfacesRemoved(dbus.ObjectPath(phones._object_path), ["org.bluez.Device1"])
        until(lambda: len(self.devices()) == 1)

    def test_scan_ends_by_itself(self):
        self.bluetooth()
        self.call("BluetoothScan", True, signature="b")
        until(lambda: self.adapter.calls == ["scan"])
        until(lambda: self.adapter.calls == ["scan", "stop"])

    def test_adapter_without_an_address(self):
        bus = self.connection("org.bluez")
        self.agents, self.bluez = Agents(bus), Manager(bus, "/", [])
        self.start()
        self.call("SetRadio", "bluetooth", True, signature="sb")
        self.reaches("bluetooth", FAILED)   # nothing on this computer takes the address either
        kept = re.search(r"^bluetooth_address (\w{12})$", self.settings(), re.M)[1]
        self.assertEqual(int(kept[10:], 16) & 3, 2)
        self.adapter = Adapter(bus)
        self.bluez.InterfacesAdded(dbus.ObjectPath("/org/bluez/hci0"), self.adapter.tree()["/org/bluez/hci0"])
        self.reaches("bluetooth", ON)
        self.assertNotIn(kept, self.said())

    def settings(self):
        rest(0.3)
        return (self.dir / "state/settings").read_text()


class Hotspot(Radios):
    hurry = 100

    def test_hotspot(self):
        self.wifi()
        air = Supplicant(BUILD / "wpa/ap0")
        self.addCleanup(air.close)
        self.call("SetRadio", "hotspot", True, signature="sb")
        self.reaches("hotspot", ON)
        self.assertEqual(self.state("wifi"), OFF)
        self.assertEqual(self.asked("stop", WIFI), 2)
        network = next(iter(air.networks.values()))
        self.assertEqual(bytes.fromhex(network["ssid"]), b"OpenFlip")
        self.assertEqual((network["mode"], network["key_mgmt"], network["proto"], network["pairwise"]),
                         ("2", "WPA-PSK", "RSN", "CCMP"))
        self.assertRegex(network["psk"], r'^"[a-z2-9]{10}"$')
        self.assertIn("hotspot_password " + network["psk"].strip('"'), self.settings())
        self.assertIsNone(self.call("SetHotspot", 'My "phone"', "new pass word", signature="ss"))
        until(lambda: [bytes.fromhex(n.get("ssid", "")) for n in air.networks.values()] == [b'My "phone"'] and
              next(iter(air.networks.values())).get("psk") == '"new pass word"')
        self.assertIsInstance(self.call("SetHotspot", "x", "short", signature="ss"), dbus.DBusException)
        # A client keeps it on, ten empty minutes switch it off.
        air.clients = ["02:00:00:00:00:09"]
        air.event("AP-STA-CONNECTED 02:00:00:00:00:09")
        rest(9)
        self.assertEqual(self.state("hotspot"), ON)
        air.clients = []
        air.event("AP-STA-DISCONNECTED 02:00:00:00:00:09")
        until(lambda: self.state("radio_hotspot") == 0, "off when idle", 15)
        self.reaches("hotspot", OFF)
        self.reaches("wifi", ON)
        # It does not come back by itself after a restart. Wi-Fi does.
        self.call("SetRadio", "hotspot", True, signature="sb")
        self.reaches("hotspot", ON)
        self.end()
        self.systemd.calls.clear()
        self.start()
        until(lambda: self.asked("start", WIFI))
        self.assertEqual(self.asked("start", HOTSPOT), 0)
        self.assertNotRegex(self.said(), "pass|phone")


for name in dir(Radios):
    if name.startswith("test_"):
        setattr(Hotspot, name, None)

if __name__ == "__main__":
    unittest.main(verbosity=2)
