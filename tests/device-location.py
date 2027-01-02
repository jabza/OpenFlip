"""Location in the device service, offline: a made-up ModemManager with a GPS
receiver, and a `curl` that writes down what it would have sent. The places
below are made up too.

    python3.12 -B tests/device-location.py

Says nothing about the phone's receiver."""
import importlib.util
import os
from pathlib import Path
import unittest

import dbus

spec = importlib.util.spec_from_file_location("radio", Path(__file__).with_name("device-radio.py"))
radio = importlib.util.module_from_spec(spec)
spec.loader.exec_module(radio)
from_radio, until, rest, MM = radio.Radios, radio.until, radio.rest, radio.MM
OFF, STARTING, ONLINE, FAILED = radio.OFF, radio.STARTING, radio.ONLINE, radio.FAILED
GPS = MM + ".Modem.Location"
RAW, NMEA = 2, 4
CURL = """#!/bin/sh
for last; do :; done
printf '%s\\n' "$*" >> "$FAKE/calls"
case "$*" in
    *'--url https:'*) exit 35 ;;
    *) cat "$FAKE/forecast" ;;
esac
"""


setUpModule = radio.setUpModule


class Receiver(radio.Modem):
    def __init__(self, bus, **values):
        super().__init__(bus, **values)
        self.values[GPS] = {"AssistanceDataServers": dbus.Array(["http://xtra.example/file.bin"], "s")}
        self.setups, self.place, self.clock, self.injected, self.refuse = [], None, 0, [], False

    @dbus.service.method(GPS, "ub", "")
    def Setup(self, sources, signals):
        assert not signals
        self.setups.append(int(sources))
        if self.refuse and sources:
            raise dbus.DBusException("no", name=MM + ".Error.Core.Unsupported")

    @dbus.service.method(GPS, "", "a{uv}")
    def GetLocation(self):
        found = {}
        if self.place:
            found[dbus.UInt32(RAW)] = dbus.Dictionary({
                "utc-time": f"{self.clock:06}.00", "latitude": self.place[0], "longitude": self.place[1]}, "sv")
            found[dbus.UInt32(NMEA)] = ("$GPGSV,1,1,00*79\r\n$GPGGA,120000.00,1015.0,N,02030.0,W,1,08,1.2,0,M,0,M,,*47\r\n")
        return dbus.Dictionary(found, signature="uv")

    @dbus.service.method(GPS, "ay", "", byte_arrays=True)
    def InjectAssistanceData(self, data):
        self.injected.append(bytes(data))

    def fix(self, *place):
        self.place, self.clock = place, self.clock + 1


class Location(from_radio):
    def setUp(self):
        super().setUp()
        self.fake = self.dir / "fake"
        self.fake.mkdir()
        (self.fake / "curl").write_text(CURL)
        (self.fake / "curl").chmod(0o755)
        (self.fake / "forecast").write_bytes(b"orbits" * 1000)
        before = dict(os.environ)
        self.addCleanup(lambda: (os.environ.clear(), os.environ.update(before)))
        os.environ.update(PATH=f"{self.fake}:{before['PATH']}", FAKE=str(self.fake))

    def receiver(self, state=3):
        self.modem = Receiver(self.connection(MM), state=state)
        self.manager = radio.Manager(self.modem.bus, radio.MM_PATH, [self.modem])
        self.start()
        self.call("SetRadio", "cellular", True, signature="sb")
        until(lambda: self.modem.setups == [0], "whatever an earlier service left on is off")
        self.news = []
        self.bus.add_signal_receiver(lambda: self.news.append(1), "PositionChanged", radio.DEVICE)

    def want(self, on, bus=None):
        (bus or self.bus).get_object(radio.DEVICE, radio.DEVICE_PATH, introspect=False).Location(
            on, signature="b", dbus_interface=radio.DEVICE)

    def position(self):
        answer = []
        self.bus.call_async(radio.DEVICE, radio.DEVICE_PATH, radio.DEVICE, "Position", "", (),
                            lambda *values: answer.extend(values), lambda error: self.fail(error), timeout=5)
        until(lambda: answer, "Position")
        valid, latitude, longitude, accuracy, when = answer
        return (float(latitude), float(longitude), float(accuracy)) if valid else None

    def calls(self):
        try:
            return (self.fake / "calls").read_text()
        except FileNotFoundError:
            return ""

    def test_receiver_runs_only_while_wanted(self):
        self.receiver()     # not registered, not even enabled: satellites need neither
        rest(0.3)
        self.assertEqual((self.modem.setups, self.state("location")), ([0], OFF))
        guest = dbus.bus.BusConnection(self.address)
        self.want(True)
        self.want(True, guest)
        self.reaches("location", STARTING)
        until(lambda: self.modem.setups == [0, RAW | NMEA])
        self.assertIsNone(self.position())
        self.modem.fix(10.123456, 20.5)
        self.reaches("location", ONLINE)
        self.assertEqual(self.position(), (10.123456, 20.5, 6.0))
        self.assertTrue(self.news)
        rest(0.3)
        count = len(self.news)
        rest(0.5)
        self.assertEqual(len(self.news), count, "the same fix is no news")
        # It is long ago: the service looks again instead of showing it as new.
        self.reaches("location", STARTING)
        self.want(False)
        self.assertIsNone(self.position())
        rest(0.3)
        self.assertEqual(self.modem.setups[-1], RAW | NMEA)
        guest.close()       # vanishes without a word
        until(lambda: self.modem.setups[-1] == 0, "the receiver is off")
        self.reaches("location", OFF)
        place = self.dir / "location"
        self.assertEqual(place.stat().st_mode & 0o777, 0o600)
        self.assertRegex(place.read_text(), r"^10\.12346 20\.50000 6 \d+\n$")
        self.assertEqual(self.calls(), "")
        # The last place is there at once after a restart, to those who ask for it.
        self.end()
        self.start()
        self.assertIsNone(self.position())
        self.want(True)
        self.assertEqual(self.position(), (10.12346, 20.5, 6.0))
        self.assertNotRegex(self.said(), r"10\.1|20\.5")

    def test_dark_phone_and_end_of_service(self):
        light = self.dir / "sys/class/backlight/backlight"
        light.mkdir(parents=True)
        for name, value in (("max_brightness", "255"), ("brightness", "100"), ("bl_power", "0")):
            (light / name).write_text(value + "\n")
        (self.dir / "sys/power").mkdir()
        for name, value in (("state", "mem\n"), ("wakeup_count", "1\n")):
            (self.dir / "sys/power" / name).write_text(value)
        self.receiver()
        self.want(True)
        until(lambda: self.modem.setups[-1] == RAW | NMEA)
        (light / "brightness").write_text("0\n")
        until(lambda: self.modem.setups[-1] == 0, f"off in the dark, awake for {self.state('awake_for')}")
        (light / "brightness").write_text("100\n")
        until(lambda: self.modem.setups[-1] == RAW | NMEA, "on again")
        self.end()
        until(lambda: self.modem.setups[-1] == 0, "off with the service")

    def test_receiver_that_is_missing(self):
        self.receiver()
        self.modem.refuse = True
        self.want(True)
        self.reaches("location", FAILED)
        self.modem.refuse = False
        self.reaches("location", STARTING)
        self.call("SetRadio", "flight", True, signature="sb")
        self.reaches("location", FAILED)

    def test_forecast(self):
        self.receiver(state=8)
        self.modem.connect()
        self.want(True)
        until(lambda: self.modem.injected, "the forecast", 20)
        self.assertEqual(self.modem.injected[0], b"orbits" * 1000)
        calls = self.calls().splitlines()
        self.assertEqual(len(calls), 2)     # https first, it fails, then as the modem names it
        self.assertTrue(calls[0].endswith("--url https://xtra.example/file.bin"), calls)
        self.assertTrue(calls[1].endswith("--url http://xtra.example/file.bin"), calls)
        self.want(False)
        until(lambda: self.modem.setups[-1] == 0)
        self.want(True)
        until(lambda: len(self.modem.injected) == 2, "the kept one")
        self.assertEqual(len(self.calls().splitlines()), 2)


for name in dir(from_radio):
    if name.startswith("test_"):
        setattr(Location, name, None)
del from_radio

if __name__ == "__main__":
    unittest.main(verbosity=2)
