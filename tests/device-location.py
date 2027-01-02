"""Location in the device service, offline: a made-up GeoClue, a made-up
satellite receiver in a made-up modem, and a `curl` that writes down what it
would have sent. The places, routers and masts below are made up too.

    python3.12 -B tests/device-location.py
    sudo GEOCLUE=/usr/libexec/geoclue GEOCLUE_ETC=/etc/geoclue python3.12 -B tests/device-location.py Real

The second one is for GeoClue 2.8 with the options of package/geoclue. It runs
on a bus of its own with the phone's settings, which takes the rights to mount.
Neither says anything about the phone's receiver."""
import contextlib
import importlib.util
import json
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import time
import unittest

import dbus
import dbus.service
from gi.repository import GLib

spec = importlib.util.spec_from_file_location("radio", Path(__file__).with_name("device-radio.py"))
radio = importlib.util.module_from_spec(spec)
spec.loader.exec_module(radio)
from_radio, until, rest, MM = radio.Radios, radio.until, radio.rest, radio.MM
OFF, STARTING, ONLINE, FAILED = radio.OFF, radio.STARTING, radio.ONLINE, radio.FAILED
GC, GC_PATH = "org.freedesktop.GeoClue2", "/org/freedesktop/GeoClue2"
CURL = """#!/bin/sh
printf '%s\\n' "$*" >> "$FAKE/calls"
case "$*" in
    *--data-binary*) cat >> "$FAKE/questions"; echo >> "$FAKE/questions"; cat "$FAKE/answer" ;;
    *'--url https:'*) exit 35 ;;
    *) cat "$FAKE/forecast" ;;
esac
"""
EVENTS, START, STOP, PLACE, SKY, ORBITS, SOURCES, SET_TIME, SET_PLACE, MODE, OLD_ORBITS = (
    0x21, 0x22, 0x23, 0x24, 0x25, 0x35, 0x36, 0x38, 0x39, 0x4A, 0xA7)
METRE = 1 / 111195          # in degrees of latitude


def setUpModule():
    radio.EXTRA = [Path(__file__).with_name("qrtr-bench.c"), "-U_FORTIFY_SOURCE",      # whose calls have other names
                   "-Wl,--wrap=socket,--wrap=sendto,--wrap=recvfrom,--wrap=getsockname"]
    radio.setUpModule()


class Receiver:
    """The modem's QMI service for places, and the kernel's list of services."""

    def __init__(self, path):
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.socket.bind(str(path))
        self.socket.setblocking(False)
        self.asked, self.peer, self.orbits = [], None, {}
        self.there, self.refuse, self.old, self.mute = True, False, False, False
        url = b"http://xtra.example/file.bin"
        self.part, self.servers = 900, bytes([1, len(url)]) + url
        GLib.io_add_watch(self.socket.fileno(), GLib.PRIORITY_DEFAULT, GLib.IO_IN, self.heard)

    def send(self, node, port, data):
        with contextlib.suppress(ConnectionRefusedError):       # it hung up
            self.socket.sendto(struct.pack("<HxxII", 42, node, port) + data, self.peer)

    def offer(self, command=4):
        self.send(1, 0xfffffffe, struct.pack("<5I", command, 0x10, 2, 0, 77))

    def message(self, kind, number, **fields):
        body = b"".join(struct.pack("<BH", int(name[1:], 16), len(value)) + value for name, value in fields.items())
        self.send(0, 77, struct.pack("<BHHH", kind, 1, number, len(body)) + body)

    def heard(self, *_):
        data, self.peer = self.socket.recvfrom(65536)
        family, node, port = struct.unpack_from("<HxxII", data)
        assert family == 42
        data = data[12:]
        if port == 0xfffffffe:
            assert struct.unpack_from("<II", data) == (10, 0x10)
            if self.there:
                self.offer()
            return True
        assert (node, port) == (0, 77)
        kind, _, number, size = struct.unpack_from("<BHHH", data)
        assert kind == 0 and size == len(data) - 7
        fields, at = {}, 7
        while at < len(data):
            name, size = struct.unpack_from("<BH", data, at)
            fields[name] = data[at + 3:at + 3 + size]
            at += 3 + size
        self.asked.append((number, fields))
        if self.mute:
            return True
        bad = self.refuse and number == START or self.old and number == ORBITS
        self.message(2, number, _02=struct.pack("<HH", bad, 71 if bad else 0))
        if number in (ORBITS, OLD_ORBITS) and not bad:
            total, parts, part = (int.from_bytes(fields[i], "little") for i in (1, 2, 3))
            assert int.from_bytes(fields[4][:2], "little") == len(fields[4]) - 2
            self.orbits = {**(self.orbits if part > 1 else {}), part: fields[4][2:]}
            assert part < parts or len(b"".join(self.orbits.values())) == total
            self.message(4, number, _01=struct.pack("<I", 0))
        if number == SOURCES:
            self.message(4, number, _10=struct.pack("<II", 200000, self.part), _11=self.servers)
        return True

    def place(self, latitude, longitude, metres, status=0, how=1, speed=0, percent=68):
        self.message(4, PLACE, _01=struct.pack("<I", status), _10=struct.pack("<d", latitude),
                     _11=struct.pack("<d", longitude), _12=struct.pack("<f", metres), _16=bytes([percent]),
                     _18=struct.pack("<f", speed), _23=struct.pack("<I", how))

    def sky(self, *loud):
        """Satellites, each with how loud it is, or None for one that isn't heard"""
        self.message(4, SKY, _01=b"\0", _10=bytes([len(loud)]) + b"".join(
            struct.pack("<IIHBIBfff", 0xff if dB else 0x7f, 1, i, 1, 2, 0, 45, 90, dB or 99) for i, dB in enumerate(loud)))

    def runs(self):
        last = [number for number, _ in self.asked if number in (START, STOP)]
        return bool(last) and last[-1] == START


class GeoClue(radio.Object):
    """Gives out what the test tells it, and keeps to GeoClue's rules."""

    def __init__(self, bus):
        super().__init__(bus, GC_PATH + "/Manager")
        self.bus, self.clients, self.number, self.agents, self.refuse = bus, {}, 0, [], False

    @dbus.service.method(GC + ".Manager", "s", "", sender_keyword="who")
    def AddAgent(self, name, who=None):
        self.agents.append(str(name))

    @dbus.service.method(GC + ".Manager", "", "o")
    def CreateClient(self):
        assert self.agents, "without one GeoClue never answers"
        if self.refuse:
            raise dbus.DBusException("no", name=GC + ".Error")
        self.number += 1
        client = self.clients[self.number] = Client(self.bus, f"{GC_PATH}/Client/{self.number}")
        return dbus.ObjectPath(client._object_path)

    @dbus.service.method(GC + ".Manager", "o", "")
    def DeleteClient(self, path):
        number = int(path.rsplit("/", 1)[1])
        self.clients.pop(number).remove_from_connection()

    def running(self):
        return [c for c in self.clients.values() if c.started]

    def place(self, latitude, longitude, accuracy, said="WiFi", age=0):
        for client in self.running():
            client.place(latitude, longitude, accuracy, said, age)


class Client(radio.Object):
    def __init__(self, bus, path):
        super().__init__(bus, path)
        self.bus, self.started, self.number, self.set = bus, False, 0, {}

    @dbus.service.method(radio.PROPS, "ssv", "")
    def Set(self, interface, name, value):
        self.set[str(name)] = value

    @dbus.service.method(GC + ".Client", "", "")
    def Start(self):
        assert self.set == {"DesktopId": "openflip-device", "RequestedAccuracyLevel": 8}
        self.started = True

    @dbus.service.signal(GC + ".Client", "oo")
    def LocationUpdated(self, before, now):
        pass

    def place(self, latitude, longitude, accuracy, said, age):
        self.number += 1
        place = radio.Object(self.bus, f"{self._object_path}/Location/{self.number}")
        place.values[GC + ".Location"] = {
            "Latitude": float(latitude), "Longitude": float(longitude), "Accuracy": float(accuracy), "Description": said,
            "Speed": -1.0, "Timestamp": dbus.Struct((dbus.UInt64(time.time() - age), dbus.UInt64(0)))}
        self.LocationUpdated("/", place._object_path)


class Location(from_radio):
    def setUp(self):
        super().setUp()
        self.fake = self.dir / "fake"
        self.fake.mkdir()
        (self.fake / "curl").write_text(CURL)
        (self.fake / "curl").chmod(0o755)
        (self.fake / "forecast").write_bytes(b"orbits" * 1000)
        (self.fake / "answer").write_text('{"error":{"code":404}}')
        before = dict(os.environ)
        self.addCleanup(lambda: (os.environ.clear(), os.environ.update(before)))
        os.environ.update(PATH=f"{self.fake}:{before['PATH']}", FAKE=str(self.fake), QRTR=str(self.dir / "qrtr"))
        self.modem = Receiver(self.dir / "qrtr")
        self.news = []
        for name in (radio.BUILD / "location").glob("*"):
            name.unlink()

    def begin(self, online=False):
        self.geoclue = GeoClue(self.connection(GC))
        self.online() if online else self.start()
        self.bus.add_signal_receiver(lambda: self.news.append(1), "PositionChanged", radio.DEVICE)

    def want(self, on, bus=None):
        (bus or self.bus).get_object(radio.DEVICE, radio.DEVICE_PATH, introspect=False).Location(
            on, signature="b", dbus_interface=radio.DEVICE)

    def position(self):
        answer = []
        self.bus.call_async(radio.DEVICE, radio.DEVICE_PATH, radio.DEVICE, "Position", "", (),
                            lambda *values: answer.extend(values), lambda error: self.fail(error), timeout=5)
        until(lambda: answer, "Position")
        valid, latitude, longitude, accuracy, self.when = answer
        return (float(latitude), float(longitude), float(accuracy)) if valid else None

    def read(self, name):
        try:
            return (self.fake / name).read_text()
        except FileNotFoundError:
            return ""

    def online(self):
        """Wi-Fi with a way to the internet."""
        self.wifi({b"Home": (None, "[ESS]", -50)})
        self.call("WifiJoin", "Home", "", signature="ss")
        self.network.address("routable")
        self.reaches("wifi", ONLINE)


class Places(Location):
    def test_runs_only_while_wanted(self):
        self.begin()
        rest(0.3)
        self.assertEqual((self.geoclue.number, self.modem.asked, self.state("location")), (0, [], OFF))
        guest = dbus.bus.BusConnection(self.address)
        self.want(True)
        self.want(True, guest)
        self.reaches("location", STARTING)
        until(lambda: self.geoclue.running() and self.modem.runs())
        self.assertIsNone(self.position())
        self.geoclue.place(10.1234567, 20.5, 40)
        self.reaches("location", ONLINE)
        self.assertEqual(self.position(), (10.1234567, 20.5, 40.0))
        self.assertTrue(self.news)
        # It is long ago: the service looks again instead of showing it as new.
        self.reaches("location", STARTING)
        self.assertEqual(self.position(), (10.1234567, 20.5, 40.0))
        self.want(False)
        self.assertIsNone(self.position())
        rest(0.3)
        self.assertTrue(self.geoclue.running() and self.modem.runs())
        guest.close()       # vanishes without a word
        until(lambda: not self.geoclue.clients and not self.modem.runs(), "all is off")
        self.reaches("location", OFF)
        place = self.dir / "location"
        self.assertEqual(place.stat().st_mode & 0o777, 0o600)
        self.assertRegex(place.read_text(), r"^10\.1235 20\.5000 40 \d+\n$")
        # The last place is there at once after a restart, to those who ask for it.
        self.end()
        self.start()
        self.assertIsNone(self.position())
        self.want(True)
        self.assertEqual(self.position(), (10.1235, 20.5, 40.0))
        self.call("LocationForget")
        self.assertIsNone(self.position())
        self.assertFalse(place.exists())
        self.assertNotRegex(self.said(), r"10\.1|20\.5")

    def test_satellites_say_how_sharp_it_is(self):
        self.begin()
        self.want(True)
        until(lambda: self.geoclue.running() and self.modem.runs())
        gps = socket.socket(socket.AF_UNIX)
        self.addCleanup(gps.close)
        gps.connect(str(radio.BUILD / "location/gps"))
        rest(0.1)
        self.modem.place(1, 1, 10, status=2)            # failed
        self.modem.place(1, 1, 10, how=2)               # only repeats what it was told
        self.modem.place(1, 1, 4000)                    # no fix yet
        self.modem.place(-10.5, 20.25, 7)
        rest(0.1)
        text = gps.recv(4096, socket.MSG_DONTWAIT).decode()
        self.assertRegex(text, r"^\$GPGGA,\d{6}\.00,1030\.00000,S,02015\.00000,E,1,04,5\.0,,M,,M,,\*[0-9A-F]{2}\r\n$")
        total = 0
        for c in text[1:text.index("*")]:
            total ^= ord(c)
        self.assertEqual(int(text[text.index("*") + 1:-2], 16), total)
        self.geoclue.place(-10.5, 20.25, 3, "GPS GGA")
        self.reaches("location", ONLINE)
        self.assertEqual(self.position(), (-10.5, 20.25, 7.0))
        # What it has now helps it after a pause.
        self.want(False)
        until(lambda: not self.modem.runs())
        self.modem.asked.clear()
        self.want(True)
        until(self.modem.runs)
        hint = dict(self.modem.asked)[SET_PLACE]
        self.assertEqual(struct.unpack("<d", hint[0x10])[0], -10.5)
        self.assertLess(struct.unpack("<f", hint[0x12])[0], 1000)
        self.assertEqual(dict(self.modem.asked)[MODE], {1: struct.pack("<I", 4)})

    def test_journal_says_how_well_it_hears(self):
        self.begin()
        for loud, place in (((21, None, 18.5), False), ((30, 41.6, 25), True)):
            self.want(True)
            until(self.modem.runs)
            self.modem.sky(12)
            self.modem.sky(*loud)
            self.modem.sky()
            if place:
                self.modem.place(10.1234567, 20.5, 5)
                until(lambda: " a place from satellites" in self.said())
                self.modem.place(10.1234567, 20.5, 5)
            rest(0.2)
            self.want(False)
            until(lambda: not self.modem.runs())
        self.assertRegex(self.said(), r"no place from satellites after \d+ s, 2 heard, the best at 21 dB\n")
        self.assertRegex(self.said(), r" a place from satellites after \d+ s, 3 heard, the best at 42 dB\n")
        self.assertEqual(self.said().count("from satellites"), 2)
        self.assertNotRegex(self.said(), r"10\.1|20\.5")

    def test_journal_says_why_it_hears_nothing(self):
        self.begin()
        for trouble in "there is no receiver", "it did not answer", "it refused, error 71", "no place .* status 6":
            self.modem.there = trouble != "there is no receiver"
            self.modem.mute, self.modem.refuse = "answer" in trouble, "refused" in trouble
            self.modem.asked.clear()
            self.want(True)
            if self.modem.there:
                until(self.modem.runs)
            if "status" in trouble:
                self.modem.place(0, 0, 0, status=6)     # the phone is offline
            rest(0.3)
            self.want(False)
            until(lambda: re.search(f"location: (nothing from satellites after \\d+ s, )?{trouble}\n", self.said()), trouble)
        self.assertEqual(self.said().count("from satellites"), 4)

    def test_out_of_date_place_gives_way(self):
        """GeoClue would hold on to the sharp place from before the front door."""
        self.begin()
        self.want(True)
        until(self.geoclue.running)
        first = self.geoclue.running()[0]
        self.geoclue.place(10, 20, 5)
        self.reaches("location", ONLINE)
        until(lambda: self.geoclue.running() and first not in self.geoclue.running(), "asks anew")
        self.geoclue.place(10.0001, 20, 60)
        until(lambda: self.position() == (10.0001, 20, 60))
        # The same mast for minutes is still the place. One of an hour ago isn't.
        self.geoclue.place(10.01, 20, 1000, age=300)
        until(lambda: self.position() == (10.01, 20, 1000))
        self.assertLess(time.time() - self.when, 5)
        self.geoclue.place(11, 20, 1000, age=3600)
        rest(0.2)
        self.assertEqual(self.position(), (10.01, 20, 1000))

    def test_geoclue_gets_its_time(self):
        """A look at the Wi-Fi around takes a while, and begins anew for each who asks."""
        self.begin()
        self.want(True)
        until(self.geoclue.running)
        rest(35 / self.hurry)
        self.assertEqual(self.geoclue.number, 1)
        self.geoclue.place(10, 20, 60)
        self.reaches("location", ONLINE)
        rest(35 / self.hurry)
        self.assertEqual(self.geoclue.number, 1)
        until(lambda: self.geoclue.number == 2, "but not for ever")
        # Once the satellites are quiet there's no reason to wait as long.
        until(self.geoclue.running)
        self.geoclue.place(10, 20, 3, "GPS GGA")
        began = time.monotonic()
        until(lambda: self.geoclue.number == 3)
        self.assertLess((time.monotonic() - began) * self.hurry, 35)

    def test_dark_phone_and_end_of_service(self):
        light = self.dir / "sys/class/backlight/backlight"
        light.mkdir(parents=True)
        for name, value in (("max_brightness", "255"), ("brightness", "100"), ("bl_power", "0")):
            (light / name).write_text(value + "\n")
        (self.dir / "sys/power").mkdir()
        for name, value in (("state", "mem\n"), ("wakeup_count", "1\n")):
            (self.dir / "sys/power" / name).write_text(value)
        self.begin()
        self.want(True)
        until(lambda: self.geoclue.running() and self.modem.runs())
        (light / "brightness").write_text("0\n")
        until(lambda: not self.geoclue.clients and not self.modem.runs(), f"off in the dark, awake for {self.state('awake_for')}")
        (light / "brightness").write_text("100\n")
        until(lambda: self.geoclue.running() and self.modem.runs(), "on again")
        self.end()
        until(lambda: not self.geoclue.clients and not self.modem.runs(), "off with the service")

    def test_what_is_missing(self):
        self.modem.refuse = True
        self.begin()
        self.geoclue.refuse = True
        self.want(True)
        self.reaches("location", FAILED)
        self.geoclue.refuse = False
        self.geoclue.agents.clear()     # a new one knows nobody
        until(self.geoclue.running)
        self.reaches("location", FAILED)    # no radio and no receiver: there is nothing it could find
        self.modem.refuse = False
        until(self.modem.runs)
        self.reaches("location", STARTING)
        # Each of them may also go away and come back.
        self.modem.offer(command=5)
        self.reaches("location", FAILED)
        self.modem.offer()
        self.reaches("location", STARTING)
        self.geoclue.clients.clear()
        self.geoclue.bus.release_name(GC)
        rest(0.1)
        self.geoclue.bus.request_name(GC)
        until(self.geoclue.running, "asks the new one")
        self.assertNotIn("10.", self.said())

    def test_forecast(self):
        self.modem.old = True
        self.begin(online=True)
        self.want(True)
        until(lambda: b"".join(self.modem.orbits.values()) == b"orbits" * 1000, "the forecast", 20)
        self.assertEqual(len(self.modem.orbits), 7)     # parts of the size that it named
        calls = self.read("calls").splitlines()
        self.assertEqual(len(calls), 2)     # https first, it fails, then as the modem names it
        self.assertTrue(calls[0].endswith("--url https://xtra.example/file.bin"), calls)
        self.assertTrue(calls[1].endswith("--url http://xtra.example/file.bin"), calls)
        self.want(False)
        until(lambda: not self.modem.runs())
        self.modem.orbits = {}
        self.want(True)
        until(lambda: b"".join(self.modem.orbits.values()) == b"orbits" * 1000, "the kept one")
        self.assertEqual(len(self.read("calls").splitlines()), 2)

    def test_forecast_with_odd_answers(self):
        """Parts so small that a long forecast has more than can be counted, and a list of servers that
        fills the whole message and ends in a length with nothing behind it."""
        self.modem.part = 3
        rest = 4096 - 7 - 11 - 3 - len(self.modem.servers) - 1
        more = [bytes([200]) + b"x" * 200] * (rest // 201) + [bytes([rest % 201 - 1]) + b"x" * (rest % 201 - 1)]
        self.modem.servers = bytes([255]) + self.modem.servers[1:] + b"".join(more) + bytes([200])
        self.begin(online=True)
        self.want(True)
        until(lambda: b"".join(self.modem.orbits.values()) == b"orbits" * 1000, "the forecast", 20)
        self.assertEqual(len(self.modem.orbits), 6)     # our own size


class Nearby(Location):
    def setUp(self):
        super().setUp()
        self.geoclue = GeoClue(self.connection(GC))

    def url(self, what="url"):
        return re.search(rf"^{what}=(.*)$", (radio.BUILD / "location/geoclue.conf").read_text(), re.M)[1]

    def post(self, url, question):
        """Without waiting, since this also has to play the bus."""
        code = ("import sys, urllib.request as u, urllib.error as e\n"
                "try: r = u.build_opener(u.ProxyHandler({})).open(u.Request(sys.argv[1], sys.stdin.buffer.read(), "
                "{'Content-Type': 'application/json'}), timeout=10)\n"
                "except e.HTTPError as x: r = x\n"
                "print(r.status, r.read().decode())")
        p = subprocess.Popen(["/usr/bin/python3", "-c", code, url], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        p.stdin.write(question if isinstance(question, str) else json.dumps(question))
        p.stdin.close()
        until(lambda: p.poll() is not None, "an answer")
        status, text = p.stdout.read().split(" ", 1)
        p.stdout.close()
        return int(status), json.loads(text)

    def where(self, *routers, masts=()):
        status, found = self.post(self.url(), self.around(routers, masts))
        self.assertEqual(status, 200)
        if "error" in found:
            return None
        return found["location"]["lat"], found["location"]["lng"], found["accuracy"]

    @staticmethod
    def around(routers, masts=()):
        return {"wifiAccessPoints": [{"macAddress": f"00:00:5e:00:53:{r:02x}", "signalStrength": -50 - i, "ssid": "Secret"}
                                     for i, r in enumerate(routers)],
                "cellTowers": [{"radioType": "lte", "cellId": m, "mobileCountryCode": 1, "mobileNetworkCode": 1,
                                "locationAreaCode": 7} for m in masts]}

    def visit(self, latitude, longitude, routers, masts=(), metres=5, speed=0):
        self.modem.place(latitude, longitude, metres, speed=speed)
        rest(0.05)
        position = {"latitude": latitude, "longitude": longitude, "accuracy": 3}
        self.assertEqual(self.post(self.url("submission-url"), {"items": [
            {"timestamp": 1, "position": position, **self.around(routers, masts)}]}), (200, {}))

    def another_day(self, days=1, online=False):
        """Days don't hurry, so what the phone knows gets older instead."""
        self.want(False)
        until(lambda: not self.modem.runs())
        self.end()
        path = self.dir / "nearby"
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        data = path.read_bytes()
        records = [list(r) for r in struct.iter_unpack("<QiiHHBBBB", data[8:])]
        for r in records:
            r[4] -= days
        path.write_bytes(data[:8] + b"".join(struct.pack("<QiiHHBBBB", *r) for r in records))
        self.online() if online else self.start()
        self.want(True)
        until(self.modem.runs)
        return records

    def test_learns_on_two_days(self):
        self.start()
        self.assertEqual((radio.BUILD / "location/geoclue.conf").stat().st_mode & 0o007, 0)
        self.want(True)
        until(self.modem.runs)
        self.visit(10, 20, (1, 2, 3), masts=(5,))
        self.assertIsNone(self.where(1, 2, 3))
        self.assertEqual(self.where(1, 2, 3, masts=(5,))[2], 1010)   # a mast is good at once, for a rough place
        before = self.url()
        self.another_day()
        self.assertEqual(self.url(), before, "GeoClue read it once")
        self.visit(10 + 30 * METRE, 20, (1, 2, 3))
        latitude, longitude, accuracy = self.where(1, 2, 3)
        self.assertTrue(0 < latitude - 10 < 30 * METRE and longitude == 20 and 25 <= accuracy <= 50, (latitude, accuracy))
        self.assertIsNone(self.where(1), "one alone is too little")
        self.assertIsNone(self.where(1, 9), "and another one that is unknown")
        self.assertEqual(self.where(1, 2, 9, 10, 11)[1], 20)
        self.assertEqual(self.read("calls"), "")
        # Too far, too fast or too rough to learn from.
        self.visit(10, 20, (6, 7), speed=20)
        self.visit(10, 20, (6, 7), metres=90)
        self.assertEqual(len(self.another_day(200)), 4)
        self.assertIsNone(self.where(1, 2, 3), "too long ago")
        self.call("LocationForget")
        self.assertFalse((self.dir / "nearby").exists())
        self.assertIsNone(self.where(1, 2, 3, masts=(5,)))
        self.assertNotIn("10.", self.said())

    def test_router_that_moves(self):
        self.start()
        self.want(True)
        until(self.modem.runs)
        self.visit(10, 20, (1, 2, 3))
        self.another_day()
        self.visit(10, 20, (1, 2, 3))
        self.visit(10.1, 20, (1, 4))        # number 1 is on a bus
        self.assertEqual(self.where(1, 2, 3)[0], 10)
        self.another_day()
        self.visit(10.1, 20, (1, 4))
        self.assertIsNone(self.where(1, 4), "only the other one counts")

    def test_online_only_if_needed_and_allowed(self):
        self.online()
        self.want(True)
        until(self.modem.runs)
        (self.fake / "answer").write_text('{"location":{"lat":10.5,"lng":20.5},"accuracy":40.0}')
        self.assertEqual(self.where(1, 2, 3, masts=(5,)), (10.5, 20.5, 40))
        question = json.loads(self.read("questions"))
        self.assertEqual(question, {
            "considerIp": False,
            "wifiAccessPoints": [{"macAddress": f"00:00:5e:00:53:0{i}", "signalStrength": -49 - i} for i in (1, 2, 3)],
            "cellTowers": [{"radioType": "lte", "mobileCountryCode": 1, "mobileNetworkCode": 1, "locationAreaCode": 7, "cellId": 5}]})
        self.assertRegex(self.read("calls"), "--proto =https .*--url https://api.beacondb.net/v1/geolocate\n$")
        self.assertNotIn("00:00:5e", self.read("calls"))
        self.assertIsNone(self.where(1, 2, 3), "not twice in a row")
        rest(0.5)
        # A guess from the internet address is no place. One from the mast alone is a rough one.
        (self.fake / "answer").write_text('{"location":{"lat":1,"lng":1},"accuracy":25000,"fallback":"ipf"}')
        self.assertIsNone(self.where(1, 2, 3))
        rest(0.5)
        # A second day, and the phone knows by itself.
        (self.fake / "answer").write_text('{"location":{"lat":10.5,"lng":20.5},"accuracy":40.0}')
        self.another_day(online=True)
        self.assertEqual(self.where(1, 2, 3), (10.5, 20.5, 40))
        count = len(self.read("questions").splitlines())
        rest(0.5)
        self.assertEqual(self.where(1, 2, 3), (10.5, 20.5, 40))
        self.assertEqual(len(self.read("questions").splitlines()), count)
        # Switched off, and it stays off.
        self.assertEqual(self.state("location_lookup"), 1)
        self.call("LocationLookup", False, signature="b")
        self.end()
        self.online()
        self.want(True)
        self.assertEqual(self.state("location_lookup"), 0)
        self.assertIsNone(self.where(7, 8))
        self.assertEqual(len(self.read("questions").splitlines()), count)

    def test_strangers(self):
        self.start()
        url = self.url()
        port = int(re.search(r":(\d+)/", url)[1])
        # Nobody looks for the place, so nobody gets in. It keeps its number for the next time.
        for _ in range(2):
            with self.assertRaises(ConnectionRefusedError):
                socket.create_connection(("127.0.0.1", port))
            self.want(True)
            self.assertEqual(self.post(url, {})[0], 200)
            self.want(False)
        self.want(True)
        self.assertRegex(url, r"^http://127\.0\.0\.1:\d+/[0-9a-f]{32}/v1/geolocate$")
        self.assertEqual(self.post(re.sub("/[0-9a-f]{32}/", "/" + "0" * 32 + "/", url), {})[0], 404)
        self.assertEqual(self.post(url, "{")[0], 404)
        self.assertEqual(self.post(url, {})[1]["error"]["code"], 404)
        talkers = [socket.create_connection(("127.0.0.1", port)) for _ in range(6)]
        for t in talkers[:4]:
            t.sendall(b"POST / HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n")
        rest(0.3)
        self.assertEqual(talkers[5].recv(1), b"")       # one too many
        until(lambda: self.leaves(talkers[0]), "too slow")
        for t in talkers:
            t.close()
        self.assertEqual(self.post(url, {})[0], 200)

    def leaves(self, s):
        try:
            return s.recv(1, socket.MSG_DONTWAIT) == b""
        except BlockingIOError:
            return False


class Bss(radio.Object):
    def __init__(self, bus, number, signal):
        super().__init__(bus, f"/fi/w1/wpa_supplicant1/Interfaces/0/BSSs/{number}")
        self.values["fi.w1.wpa_supplicant1.BSS"] = {
            "SSID": dbus.Array(b"Secret", "y"), "BSSID": dbus.Array([0, 0, 0x5E, 0, 0x53, number], "y"),
            "Signal": dbus.Int16(signal), "Frequency": dbus.UInt16(2412), "Age": dbus.UInt32(1)}


class Air(radio.Object):
    """wpa_supplicant on the bus, with one interface."""
    interface = "fi.w1.wpa_supplicant1.Interface"

    def __init__(self, bus, routers):
        super().__init__(bus, "/fi/w1/wpa_supplicant1/Interfaces/0")
        self.list = [Bss(bus, number, -50 - number) for number in routers]
        self.values[self.interface] = {"Ifname": "wlan0", "Driver": "nl80211", "State": "completed",
                                       "BSSs": dbus.Array([b._object_path for b in self.list], "o")}
        self.root = radio.Object(bus, "/fi/w1/wpa_supplicant1")
        self.root.values["fi.w1.wpa_supplicant1"] = {"Interfaces": dbus.Array([self._object_path], "o")}
        self.scans = []

    @dbus.service.method(interface, "a{sv}", "")
    def Scan(self, how):
        self.scans.append(str(how["Type"]))
        GLib.timeout_add(100, lambda: self.ScanDone(True))

    @dbus.service.signal(interface, "b")
    def ScanDone(self, good):
        pass


@unittest.skipUnless(os.environ.get("GEOCLUE"), "GEOCLUE names no program")
class Real(Location):
    hurry = 4       # GeoClue doesn't hurry

    def setUp(self):
        super().setUp()
        rootfs = radio.ROOT / "board/nokia-beatles/handset/rootfs"
        unit = (rootfs / "usr/lib/systemd/system/geoclue.service.d/openflip.conf").read_text()
        env = dict(pair.split("=", 1) for pair in re.search("^Environment=(.*)$", unit, re.M)[1].split())
        self.geoclue = None
        self.air = Air(self.connection("fi.w1.wpa_supplicant1"), (1, 2, 3))
        self.command = ["unshare", "-m", "sh", "-ec", """
            mkdir -p /run/openflip-location; mount --bind "$1" /run/openflip-location; mount --bind "$2" "$3"; exec "$4" """,
            "sh", str(radio.BUILD / "location"), str(rootfs / "etc/geoclue"), os.environ.get("GEOCLUE_ETC", "/etc/geoclue"),
            os.environ["GEOCLUE"]]
        self.env = dict(os.environ, **env, DBUS_SYSTEM_BUS_ADDRESS=self.address, G_MESSAGES_DEBUG="Geoclue")
        self.addCleanup(lambda: self.geoclue and self.stop(self.geoclue))

    def run_geoclue(self):
        with open(self.dir / "geoclue", "w") as log:
            self.geoclue = subprocess.Popen(self.command, env=self.env, stdout=log, stderr=log)
        until(lambda: self.bus.name_has_owner(GC), "GeoClue")

    def said(self):
        log = self.dir / "geoclue"
        return super().said() + "".join(log.read_text().splitlines(True)[-40:] if log.exists() else [])

    def place_within(self, seconds, test):
        begin = time.monotonic()
        try:
            until(lambda: (self.position() or [0, 0, 0])[0] and test(self.position()), "a place", seconds)
        except AssertionError:
            self.fail(self.said())
        return time.monotonic() - begin

    def test_all_sources(self):
        (self.fake / "answer").write_text('{"location":{"lat":10.5,"lng":20.5},"accuracy":40.0}')
        self.online()
        self.run_geoclue()
        self.want(True)
        print(f"{self.place_within(10, lambda p: p == (10.5, 20.5, 40)):.1f} s by Wi-Fi", end=" ", flush=True)
        self.assertEqual(set(self.air.scans), {"passive"})
        sky = GLib.timeout_add(200, lambda: self.modem.place(10.5002, 20.5, 6) or True)
        print(f"{self.place_within(5, lambda p: p == (10.5002, 20.5, 6)):.1f} s more for satellites", end=" ", flush=True)
        until(lambda: self.air.scans[1:], "another scan", 15)
        rest(2)
        GLib.source_remove(sky)     # through the front door
        print(f"{self.place_within(50, lambda p: p == (10.5, 20.5, 40)):.1f} s to Wi-Fi again", end=" ", flush=True)
        self.want(False)
        until(lambda: not self.modem.runs())
        self.end()
        records = list(struct.iter_unpack("<QiiHHBBBB", (self.dir / "nearby").read_bytes()[8:]))
        self.assertEqual([(r[0] & 255, r[8]) for r in sorted(records)], [(1, 1), (2, 1), (3, 1)], "learned by satellite")

    def test_without_a_network(self):
        self.start()
        self.run_geoclue()
        self.want(True)
        until(lambda: self.air.scans and self.modem.runs(), "a scan")
        rest(2)
        self.assertIsNone(self.position())
        self.modem.place(-10.5, -20.5, 30)
        self.place_within(5, lambda p: p == (-10.5, -20.5, 30))
        self.assertEqual(self.read("calls"), "")


for name in dir(from_radio):
    if name.startswith("test_"):
        for case in Location, Places, Nearby, Real:
            setattr(case, name, None)
del from_radio, Location

if __name__ == "__main__":
    unittest.main(verbosity=2)
