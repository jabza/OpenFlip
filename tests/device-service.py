"""The device service against a made-up /sys on a private bus, driven through
the real client. Nothing on this computer's own /sys or system bus is used.

    python3 -B tests/device-service.py

Needs gcc, libsystemd-dev and dbus-daemon. Time runs 60 times faster inside
the service. The memory card and policy tests also need root."""
import ctypes as c
import grp
import os
from pathlib import Path
import pwd
import re
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "native/device"
WARN = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-O1", "-I", SOURCE]
CHECK = ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
HURRY = 60
SPEAKER, EARPIECE, HEADSET = 0, 1, 2
WRONG_PASSWORD, ONLINE = 5, 4


class State(c.Structure):
    _fields_ = [("connected", c.c_bool)] + [(name, c.c_int) for name in (
        "battery charging full battery_low battery_critical battery_deci_c "
        "brightness keypad_light torch").split()] + [
        ("volume", c.c_int * 3)] + [(name, c.c_int) for name in (
            "route headset bluetooth_audio mic_mute call_audio").split()] + [
        ("radio", c.c_int * 5)] + [(name, c.c_int) for name in (
            "wifi bluetooth cellular hotspot").split()] + [
        ("wifi_name", c.c_char * 33)] + [(name, c.c_int) for name in (
            "wifi_signal card card_free_mb card_mb data_free_mb data_mb "
            "wake_reason battery_empty vpn").split()] + [
        ("vpn_name", c.c_char * 33)] + [(name, c.c_int) for name in "location charge_stop location_lookup".split()]


class Wifi(c.Structure):
    _fields_ = [("name", c.c_char * 33), ("signal", c.c_int), ("secured", c.c_bool),
                ("saved", c.c_bool), ("joined", c.c_bool)]


class Bluetooth(c.Structure):
    _fields_ = [("address", c.c_char * 18), ("name", c.c_char * 33), ("paired", c.c_bool),
                ("connected", c.c_bool), ("audio", c.c_bool)]


class Vpn(c.Structure):
    _fields_ = [("name", c.c_char * 33), ("on", c.c_bool)]


class Position(c.Structure):
    _fields_ = [(name, c.c_double) for name in "latitude longitude accuracy".split()] + [
        ("time", c.c_int64)]


class Pollfd(c.Structure):
    _fields_ = [("fd", c.c_int), ("events", c.c_short), ("revents", c.c_short)]


def setUpModule():
    global BUILD, API, EXE
    temp = tempfile.TemporaryDirectory(prefix="openflip-device-build-")
    unittest.addModuleCleanup(temp.cleanup)
    BUILD = Path(temp.name)
    EXE = BUILD / "openflip-device"
    daemon = [SOURCE / f"{name}.c" for name in "main state battery lights power storage vpn location gps nearby load netlink cli".split()]
    subprocess.run(["gcc", *WARN, *CHECK, f'-DNETWORK_DIR="{BUILD}/network"', f'-DLOCATION_DIR="{BUILD}/location"',
                    *daemon, ROOT / "native/spotify/json.c", ROOT / "tests/device-stubs.c",
                    "-Wl,--wrap=attr_write,--wrap=ioctl", "-lsystemd", "-lm", "-o", EXE], check=True)
    for name, extra in ("client", ["-lsystemd"]), ("client-stub", []):
        subprocess.run(["gcc", *WARN, *CHECK, SOURCE / f"{name}.c", ROOT / "tests/device-client.c",
                        *extra, "-o", BUILD / name], check=True)
    subprocess.run(["gcc", *WARN, "-fPIC", "-shared", SOURCE / "client.c",
                    "-lsystemd", "-o", BUILD / "client.so"], check=True)
    API = c.CDLL(str(BUILD / "client.so"))
    API.device_open.restype = c.c_void_p
    for name in "update poll close brightness keypad_light torch vibrate volume call_audio mic_mute radio " \
                "wake_at power_off restart factory_reset wifi_scan wifi_list wifi_join wifi_forget hotspot " \
                "bluetooth_scan bluetooth_list bluetooth_pair bluetooth_connect inhibit hotspot_read vpn_list vpn_add " \
                "vpn_switch vpn_forget location position".split():
        function = getattr(API, "device_" + name)
        function.restype = {"wifi_list": c.c_size_t, "vpn_list": c.c_size_t, "bluetooth_list": c.c_size_t, "poll": c.c_int,
                            "inhibit": c.c_int, "close": None}.get(name, c.c_bool)
    API.device_wake_at.argtypes = [c.c_void_p, c.c_int64]


class Client:
    def __init__(self):
        self.c = c.c_void_p(API.device_open())
        self.s = State(False, *[-1] * 9, (-1,) * 3, *[-1] * 5, (-1,) * 5, *[-1] * 4, b"", *[-1] * 9, b"", -1)
        self.updates = 0

    def spin(self, predicate=None, seconds=5.0):
        """Run like the shell's loop until predicate(state), or for some time."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if API.device_update(self.c, c.byref(self.s)):
                self.updates += 1
            if predicate and predicate(self.s):
                return True
            peer = Pollfd()
            ms = API.device_poll(self.c, c.byref(peer), 20)
            poller = select.poll()
            if peer.fd >= 0:
                poller.register(peer.fd, peer.events)
            poller.poll(ms)
        return False

    def __getattr__(self, name):
        return lambda *args: getattr(API, "device_" + name)(self.c, *args)


class DeviceTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="openflip-device-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.address = "unix:path=" + str(self.root / "bus")
        bus = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address",
                                "--address=" + self.address], stdout=subprocess.PIPE,
                               stderr=subprocess.DEVNULL)
        self.addCleanup(lambda: (bus.kill(), bus.wait(), bus.stdout.close()))
        self.assertTrue(bus.stdout.readline())
        os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = self.address
        self.log_file = self.root / "log"
        self.process = None
        self.env, self.prefix, self.fds = {}, [], ()
        supplies = "class/power_supply/"
        self.battery, self.cable = supplies + "pm8916-bms-vm/", supplies + "pm8916-lbc-chgr/"
        for path, value in {
            self.battery + "type": "Battery", self.battery + "status": "Discharging",
            self.battery + "capacity": 60, self.battery + "voltage_now": 3900000,
            self.battery + "capacity_level": "Normal",
            self.cable + "type": "USB", self.cable + "online": 0,
            supplies + "headset/type": "Battery", supplies + "headset/scope": "Device",
            supplies + "headset/capacity": 3,
            "class/backlight/backlight/brightness": 10, "class/backlight/backlight/max_brightness": 14,
            "class/backlight/backlight/bl_power": 0,
            "class/leds/white:kbd_backlight/brightness": 0, "class/leds/white:kbd_backlight/max_brightness": 1,
            "class/leds/white:torch/brightness": 1, "class/leds/white:torch/max_brightness": 1,
            "class/input/event1/device/capabilities/ff": "0", "class/input/event1/device/name": "gpio-keys",
            "class/input/event2/device/capabilities/ff": "107030000 0", "class/input/event2/device/name": "pad",
            "class/input/event3/device/capabilities/ff": "1 0 0",
            "class/input/event3/device/name": "pm8xxx_vib_ffmemless",
            "class/rtc/rtc0/wakealarm": "", "class/udc/ci_hdrc.0/state": "not attached",
            "class/udc/ci_hdrc.0/function": "openflip",
            "bus/mmc/devices/mmc0:0001/type": "MMC",
            "power/state": "freeze mem", "power/wakeup_count": 7, "power/pm_wakeup_irq": 57,
            "kernel/irq/57/actions": "gpio-keys",
        }.items():
            self.put(path, value)
        (self.root / "dev/input").mkdir(parents=True)
        (self.root / "dev/input/event3").touch()

    def put(self, path, value):
        file = self.root / "sys" / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(f"{value}\n")

    def get(self, path):
        return (self.root / "sys" / path).read_text().strip()

    def start(self, hurry=HURRY):
        log = open(self.log_file, "ab")
        self.process = subprocess.Popen(
            [*self.prefix, EXE, "daemon", "--sysfs", self.root / "sys", "--dev", self.root / "dev",
             "--state", self.root / "state", "--uevents", self.root / "uevents", "--hurry", str(hurry)],
            stdout=log, stderr=log, env=dict(os.environ, **self.env), pass_fds=self.fds)
        log.close()
        self.addCleanup(self.stop)
        client = Client()
        self.addCleanup(lambda: API.device_close(client.c))
        self.assertTrue(client.spin(lambda s: s.connected), self.log())
        return client

    def stop(self, signal=15):
        if self.process and self.process.poll() is None:
            self.process.send_signal(signal)
            try:
                code = self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
                self.fail("the service hangs: " + self.log())
            self.assertEqual(code, 0 if signal == 15 else -signal, self.log())
        if self.process:
            self.assertNotIn("Sanitizer", self.log())
            self.assertNotIn("runtime error", self.log())

    def log(self):
        return self.log_file.read_text()

    def uevent(self, subsystem, action="change"):
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
            s.sendto(f"{action}@/x\0ACTION={action}\0SUBSYSTEM={subsystem}\0".encode(),
                     str(self.root / "uevents"))

    def until(self, client, predicate, seconds=5.0):
        self.assertTrue(client.spin(predicate, seconds), self.log())

    def logged(self, client, text, times=1, seconds=5.0):
        self.until(client, lambda s: self.log().count(text) >= times, seconds)

    def cli(self, *args, **kw):
        return subprocess.run([EXE, *args], text=True, capture_output=True, timeout=10, **kw)

    def status(self):
        text = self.cli("status").stdout
        return dict(line.split(" ", 1) for line in text.splitlines())


class Battery(DeviceTest):
    def level(self, percent, **more):
        self.put(self.battery + "capacity", percent)
        for name, value in more.items():
            self.put(self.battery + name, value)
        self.uevent("power_supply")

    def test_falls_to_power_off(self):
        phone = self.start()
        s = phone.s
        self.assertEqual((s.battery, s.charging, s.full, s.battery_low, s.battery_critical, s.battery_empty),
                         (60, 0, 0, 0, 0, 0))
        self.assertEqual(s.battery_deci_c, -1)
        for percent in range(56, 15, -4):
            self.level(percent)
            self.until(phone, lambda s: s.battery == percent)
        self.assertEqual(s.battery_low, 0)
        self.level(15)
        self.until(phone, lambda s: s.battery_low == 1)
        self.level(17)      # not yet: it takes 18 to be out of it
        self.until(phone, lambda s: s.battery == 17)
        self.assertEqual(s.battery_low, 1)
        self.level(18)
        self.until(phone, lambda s: s.battery_low == 0)
        for percent in (14, 10, 5):
            self.level(percent)
            self.until(phone, lambda s: s.battery == percent)
        self.until(phone, lambda s: s.battery_low == 1 and s.battery_critical == 1)
        # A cable ends both warnings at once.
        self.put(self.battery + "status", "Charging")
        self.put(self.cable + "online", 1)
        self.uevent("power_supply")
        self.until(phone, lambda s: s.charging == 1 and s.battery_low == 0 and s.battery_critical == 0)
        self.put(self.battery + "status", "Discharging")
        self.put(self.cable + "online", 0)
        began = time.monotonic()
        self.level(2)
        self.until(phone, lambda s: s.battery == 2 and s.battery_critical == 1)
        self.assertEqual(s.battery_empty, 0)
        self.until(phone, lambda s: s.battery_empty == 1)
        self.assertGreaterEqual(time.monotonic() - began, 60 / HURRY)
        self.assertNotIn("systemd:", self.log())
        self.logged(phone, "systemd: poweroff.target replace-irreversibly")
        self.assertGreaterEqual(time.monotonic() - began, 90 / HURRY)

    def test_too_hot_to_charge(self):
        self.put(self.battery + "health", "Overheat")
        self.put(self.battery + "temp", 612)
        phone = self.start()
        self.until(phone, lambda s: s.battery_deci_c == 612 and s.charge_stop == 0)     # no cable, no charging
        for health, temp, stop in (("Overheat", 612, 2), ("Warm", 470, 0), ("Good", 250, 0), ("Cold", -40, 1)):
            self.put(self.battery + "health", health)
            self.put(self.battery + "temp", temp)
            self.put(self.battery + "status", "Not charging" if stop else "Charging")
            self.put(self.cable + "online", 1)
            self.uevent("power_supply")
            self.until(phone, lambda s: (s.battery_deci_c, s.charge_stop, s.charging) == (temp, stop, int(not stop)))

    def test_cable_calls_it_off(self):
        self.put(self.battery + "capacity", 1)
        phone = self.start()
        self.until(phone, lambda s: s.battery_empty == 1)
        self.put(self.battery + "status", "Charging")
        self.put(self.cable + "online", 1)
        self.uevent("power_supply")
        self.until(phone, lambda s: s.battery_empty == 0)
        phone.spin(seconds=2)
        self.assertNotIn("systemd:", self.log())

    def test_single_bad_reading(self):
        phone = self.start()
        self.level(1)
        phone.spin(seconds=0.3)
        self.level(59)
        self.until(phone, lambda s: s.battery == 59)
        self.assertEqual(phone.s.battery_low, 0)
        self.assertNotIn("empty", self.log())
        # The same odd value for a minute is the truth.
        self.level(20)
        self.assertFalse(phone.spin(lambda s: s.battery == 20, 0.5))
        self.until(phone, lambda s: s.battery == 20)

    def test_voltage_floor(self):
        self.put(self.battery + "capacity", 40)
        phone = self.start()
        for microvolts in 3250000, 3240000, 3600000:    # a dip under load
            self.level(40, voltage_now=microvolts)
            phone.spin(seconds=0.15)
        phone.spin(seconds=2)
        self.assertEqual(phone.s.battery_empty, 0)
        self.assertNotIn("empty", self.log())
        self.level(40, voltage_now=3250000)
        phone.spin(seconds=0.3)
        self.level(40, voltage_now="")          # no answer while the load changes
        self.logged(phone, "systemd: poweroff.target")

    def test_a_call_outlasts_two_percent(self):
        self.put(self.battery + "capacity", 2)
        phone = self.start()
        phone.call_audio(EARPIECE)
        self.until(phone, lambda s: s.call_audio == 1)
        phone.spin(seconds=2.5)
        self.assertEqual(phone.s.battery_empty, 0)
        phone.call_audio(-1)
        self.logged(phone, "systemd: poweroff.target")

    def test_nothing_there(self):
        for path in (self.root / "sys/class").iterdir():
            subprocess.run(["rm", "-r", path], check=True)
        phone = self.start()
        s = phone.s
        self.assertEqual((s.battery, s.charging, s.full, s.battery_low, s.battery_empty), (-1,) * 5)
        self.assertEqual((s.brightness, s.keypad_light, s.torch), (-1,) * 3)
        self.assertEqual(self.status()["awake_for"], "screen")
        self.assertIn("No such device", self.cli("set", "torch", "on").stderr)
        # A driver that comes later is picked up.
        self.put("class/leds/white:torch/brightness", 0)
        self.uevent("leds", "add")
        self.until(phone, lambda s: s.torch == 0)


class Lights(DeviceTest):
    def test_brightness_is_clamped_and_kept(self):
        phone = self.start()
        self.assertEqual(phone.s.brightness, 10)
        for asked, got in (99, 14), (-5, 1), (6, 6):
            phone.brightness(asked)
            self.until(phone, lambda s: s.brightness == got)
            self.assertEqual(self.get("class/backlight/backlight/brightness"), str(got))
        phone.keypad_light(True)
        self.until(phone, lambda s: s.keypad_light == 1)
        phone.torch(True)
        self.until(phone, lambda s: s.torch == 1)
        self.assertEqual(self.get("class/leds/white:torch/brightness"), "1")
        self.stop()
        self.assertEqual(self.get("class/leds/white:torch/brightness"), "0")
        self.assertEqual((self.root / "state").stat().st_mode & 0o777, 0o700)
        self.assertEqual((self.root / "state/settings").stat().st_mode & 0o777, 0o600)
        self.put("class/backlight/backlight/brightness", 12)
        self.put("class/leds/white:torch/brightness", 1)    # left on by a crash
        # The same client sees the service go and come back.
        self.until(phone, lambda s: not s.connected and s.brightness == -1)
        self.start()
        self.until(phone, lambda s: s.connected and s.brightness == 6 and s.keypad_light == 1)
        self.assertEqual(phone.s.torch, 0)
        self.assertEqual(self.get("class/leds/white:torch/brightness"), "0")
        self.assertEqual(self.get("class/backlight/backlight/brightness"), "6")

    def test_killed_right_after_a_change(self):
        phone = self.start()
        phone.brightness(4)
        self.until(phone, lambda s: s.brightness == 4)
        phone.spin(seconds=0.3)
        self.stop(9)
        self.start()
        self.until(phone, lambda s: s.connected and s.brightness == 4)

    def test_keypad_follows_the_screen(self):
        keypad = "class/leds/white:kbd_backlight/brightness"
        phone = self.start()
        phone.keypad_light(True)
        self.until(phone, lambda s: self.get(keypad) == "1")
        self.put("class/backlight/backlight/bl_power", 4)
        self.until(phone, lambda s: self.get(keypad) == "0")
        self.assertEqual(phone.s.keypad_light, 1)
        self.put("class/backlight/backlight/bl_power", 0)
        self.until(phone, lambda s: self.get(keypad) == "1")

    def test_processor_is_quick_while_the_screen_is_lit(self):
        policy = "devices/system/cpu/cpufreq/policy0/"
        self.put(policy + "cpuinfo_min_freq", 99999)
        self.put(policy + "scaling_min_freq", 99999)
        phone = self.start()
        self.until(phone, lambda s: self.get(policy + "scaling_min_freq") == "990000")
        self.put("class/backlight/backlight/bl_power", 4)
        self.until(phone, lambda s: self.get(policy + "scaling_min_freq") == "99999")
        self.put("class/backlight/backlight/bl_power", 0)
        self.until(phone, lambda s: self.get(policy + "scaling_min_freq") == "990000")

    def events(self):
        data = (self.root / "dev/input/event3").read_bytes()
        size = struct.calcsize("llHHi")
        return [struct.unpack("llHHi", data[i:i + size])[2:] for i in range(0, len(data), size)]

    def test_vibrator(self):
        phone = self.start(hurry=1)
        phone.vibrate(40, 60, 3)
        phone.spin(seconds=0.15)
        self.assertEqual(self.status()["awake_for"], "screen")
        self.until(phone, lambda s: len(self.events()) == 3)
        self.assertEqual(self.events(), [(0x15, 3, 1)] * 3)
        self.assertIn("rumble 40 ms, strength 65535", self.log())
        phone.spin(seconds=0.2)
        self.assertEqual(len(self.events()), 3)
        (self.root / "dev/input/event3").write_bytes(b"")
        phone.vibrate(50, 50, 100)
        self.until(phone, lambda s: len(self.events()) >= 2)
        phone.vibrate(0, 0, 0)
        phone.spin(seconds=0.1)
        count = len(self.events())
        phone.spin(seconds=0.3)
        self.assertEqual(len(self.events()), count)
        # Whatever is asked for, 30 seconds is the end of it.
        phone.vibrate(4000000000, 4000000000, 4000000000)
        self.logged(phone, "rumble 30000 ms")
        phone.vibrate(1, 0, 4000000000)
        self.logged(phone, "rumble 30000 ms", 2)
        fds = lambda: [os.readlink(f) for f in Path(f"/proc/{self.process.pid}/fd").iterdir()]
        self.assertTrue(any("event3" in f for f in fds()))
        phone.vibrate(0, 0, 0)
        self.until(phone, lambda s: not any("event3" in f for f in fds()))

    def test_vibrator_limit(self):
        phone = self.start()
        phone.vibrate(1000, 1000, 1000)
        phone.spin(seconds=1.5)
        self.assertEqual(len(self.events()), 15)


class Sleep(DeviceTest):
    def dark(self):
        self.put("class/backlight/backlight/bl_power", 4)

    def test_sleeps_only_when_allowed(self):
        phone = self.start()
        phone.spin(seconds=0.7)
        self.assertEqual(self.status()["awake_for"], "screen")
        fd = phone.inhibit(b"music: a/b\n")
        self.assertGreaterEqual(fd, 0)
        self.dark()
        phone.spin(seconds=0.7)
        self.assertEqual(self.status()["awake_for"], "held: music_ a_b_")
        self.assertNotIn("kernel: sleep", self.log())
        os.close(fd)
        self.logged(phone, "slept 0 s, woken by irq 57 gpio-keys")
        self.assertEqual(self.status()["wake_source"], "irq 57 gpio-keys")
        for member, value, off in ("call_audio", EARPIECE, -1), ("torch", True, False):
            getattr(phone, member)(value)
            self.until(phone, lambda s: getattr(s, member) == 1)
            phone.spin(seconds=0.2)
            count = self.log().count("kernel: sleep")
            phone.spin(seconds=0.5)
            self.assertEqual(self.log().count("kernel: sleep"), count, member)
            getattr(phone, member)(off)
            self.logged(phone, "kernel: sleep", count + 1)
        # A cable to a computer, but not one to a wall plug.
        self.put(self.cable + "online", 1)
        self.put("class/udc/ci_hdrc.0/state", "configured")
        self.uevent("power_supply")
        phone.spin(seconds=0.3)
        self.assertEqual(self.status()["awake_for"], "USB data")
        count = self.log().count("kernel: sleep")
        phone.spin(seconds=0.5)
        self.assertEqual(self.log().count("kernel: sleep"), count)
        self.put("class/udc/ci_hdrc.0/state", "not attached")
        self.logged(phone, "kernel: sleep", count + 1)
        # The phone's side goes, the cable stays, and so does the old state.
        self.put("class/udc/ci_hdrc.0/state", "configured")
        self.uevent("power_supply")
        phone.spin(seconds=0.3)
        self.assertEqual(self.status()["awake_for"], "USB data")
        count = self.log().count("kernel: sleep")
        self.put("class/udc/ci_hdrc.0/function", "")
        self.uevent("udc")
        self.logged(phone, "kernel: sleep", count + 1)

    def test_lid_keeps_keypad_from_waking(self):
        """Closed, by either of its two switches, the keypad is left out. Open
        again, or with a switch nobody can read, it wakes the phone."""
        wakeup = "bus/platform/drivers/matrix-keypad/keypad/power/wakeup"
        self.put(wakeup, "enabled")
        self.put("bus/platform/drivers/matrix-keypad/uevent", "")
        self.put("class/input/event1/device/capabilities/sw", "401")
        lid = self.root / "dev/input/event1"
        lid.write_text("400")
        self.dark()
        phone = self.start()
        for switches, expected in ("400", "disabled"), ("0", "enabled"), ("1", "disabled"), (None, "enabled"):
            lid.write_text(switches) if switches else lid.unlink()
            sleeps = self.log().count("kernel: sleep") + 2
            self.logged(phone, "kernel: sleep", sleeps)
            self.assertEqual(self.get(wakeup), expected, switches)

    def test_owner_crash_releases(self):
        phone = self.start()
        holder = subprocess.Popen([EXE, "inhibit", "crash"], stdout=subprocess.PIPE)
        holder.stdout.readline()
        self.dark()
        phone.spin(seconds=0.7)
        self.assertNotIn("kernel: sleep", self.log())
        holder.kill()
        holder.wait()
        holder.stdout.close()
        self.logged(phone, "kernel: sleep")

    def test_wake_event_during_grace(self):
        phone = self.start(hurry=5)         # 0.6 seconds of grace
        self.dark()
        fd = phone.inhibit(b"test")
        os.close(fd)
        phone.spin(seconds=0.25)
        self.put("power/wakeup_count", 8)   # the modem rings
        self.logged(phone, "kernel: wakeup_count 7, now 8")
        self.assertNotIn("kernel: sleep", self.log())
        self.logged(phone, "kernel: wakeup_count 8, now 8")
        self.logged(phone, "kernel: sleep")

    def test_a_packet_from_wifi_keeps_it_awake_for_less(self):
        phone = self.start(hurry=5)         # 0.6 seconds of grace, and 0.2
        self.put("kernel/irq/145/actions", "wcn36xx_rx")
        self.dark()
        os.close(phone.inhibit(b"test"))
        def sleeps():
            self.logged(phone, "kernel: sleep", self.log().count("kernel: sleep") + 2)
            before = self.log().count("kernel: sleep")
            phone.spin(seconds=2)
            return self.log().count("kernel: sleep") - before
        self.assertLessEqual(sleeps(), 4)
        self.put("power/pm_wakeup_irq", 145)
        self.assertGreaterEqual(sleeps(), 6)
        # A call that comes in meanwhile gets all of the time again.
        self.put("power/wakeup_count", 999)
        self.logged(phone, "now 999")
        began, count = time.monotonic(), self.log().count("kernel: sleep")
        self.logged(phone, "kernel: sleep", count + 1)
        self.assertGreater(time.monotonic() - began, 0.4)

    def test_busy_wakeup_source_does_not_block(self):
        phone = self.start(hurry=10)
        fd = phone.inhibit(b"test")
        file = self.root / "sys/power/wakeup_count"
        file.unlink()
        os.mkfifo(file)                     # reading it blocks, as the kernel's does
        self.dark()
        os.close(fd)
        for level in range(1, 9):
            began = time.monotonic()
            phone.brightness(level)
            self.until(phone, lambda s: s.brightness == level)
            self.assertLess(time.monotonic() - began, 0.3)
            phone.spin(seconds=0.1)
        self.assertNotIn("kernel: sleep", self.log())
        file.unlink()
        self.put("power/wakeup_count", 9)
        self.logged(phone, "kernel: sleep", seconds=10)

    def test_refused_sleep_backs_off(self):
        self.put("power/refuse", 1)
        self.dark()
        phone = self.start()
        phone.spin(seconds=3)
        tries = self.log().count("sleep: Device or resource busy")
        self.assertGreaterEqual(tries, 4)
        self.assertLessEqual(tries, 9)
        self.assertEqual(phone.s.connected, True)

    def alarm(self):
        """Seconds to the wake time, as the kernel has it. Clock 8 is the one
        that wakes the phone. A computer without a clock chip only has clock 0,
        and the service then refuses to sleep while a wake time is set."""
        for info in Path(f"/proc/{self.process.pid}/fdinfo").iterdir():
            text = info.read_text()
            if re.search(r"clockid: [08]\n", text) and (left := re.search(r"it_value: \((\d+), (\d+)\)", text)):
                return int(left[1]) + int(left[2]) / 1e9
        return None

    def test_wake_times(self):
        shell, phone = self.start(), Client()
        self.addCleanup(lambda: API.device_close(phone.c))
        now = int(time.time())
        phone.wake_at(now + 3600)           # before it has connected
        self.until(phone, lambda s: s.connected)
        self.until(phone, lambda s: abs((self.alarm() or 0) - 3600) < 5)
        shell.wake_at(now + 600)
        self.until(shell, lambda s: abs(self.alarm() - 600) < 5)
        shell.wake_at(now + 7200)           # one for each caller: replaces the 600
        self.until(shell, lambda s: abs(self.alarm() - 3600) < 5)
        phone.wake_at(now - 50)             # the past clears it
        self.until(phone, lambda s: abs(self.alarm() - 7200) < 5)
        shell.wake_at(0)
        self.until(shell, lambda s: not self.alarm())
        self.assertEqual(self.cli("wake-at", "+2").returncode, 0)
        self.logged(shell, "wake time reached")
        # A restarted service hears the time again from its client.
        shell.wake_at(now + 900)
        self.until(shell, lambda s: self.alarm())
        self.stop()
        self.start()
        self.until(shell, lambda s: s.connected and abs((self.alarm() or 0) - 900) < 10)

    def test_battery_is_looked_at_in_sleep(self):
        """More often the less there is. The alarm's clock runs on in sleep."""
        def look():
            for info in Path(f"/proc/{self.process.pid}/fdinfo").iterdir():
                text = info.read_text()
                if re.search(r"clockid: [79]\n", text) and (left := re.search(r"it_value: \((\d+), (\d+)\)", text)):
                    return (int(left[1]) + int(left[2]) / 1e9) * HURRY
            return None
        self.dark()
        for percent, minutes in (90, 180), (30, 90), (17, 30), (12, 30), (4, 10):
            with self.subTest(percent):
                self.put(self.battery + "capacity", percent)
                phone = self.start()
                self.until(phone, lambda s: abs((look() or 0) / 60 - minutes) < 3)
                self.stop()
        self.put(self.battery + "capacity", 9)
        phone = self.start()
        self.until(phone, lambda s: look())
        self.put(self.battery + "voltage_now", 3250000)     # empty, and a second look has to say so too
        self.uevent("power_supply")
        self.until(phone, lambda s: (look() or 999) < 180)

    def test_no_clock_to_wake_by(self):
        (self.root / "sys/class/rtc/rtc0/wakealarm").unlink()
        self.dark()
        phone = self.start()
        phone.wake_at(int(time.time()) + 600)
        phone.spin(seconds=0.5)
        self.assertEqual(self.status()["awake_for"], "wake time")
        phone.wake_at(0)
        self.logged(phone, "kernel: sleep")

    def test_inhibitors_survive_a_restart(self):
        """Plays systemd's descriptor store."""
        store = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.addCleanup(store.close)
        store.bind(str(self.root / "notify"))
        store.settimeout(5)
        self.env = {"NOTIFY_SOCKET": str(self.root / "notify")}
        phone = self.start()
        held = phone.inhibit(b"call")
        text, fds, _, _ = socket.recv_fds(store, 1000, 4)
        self.assertEqual((text, len(fds)), (b"FDSTORE=1\nFDNAME=call", 1))
        self.dark()
        self.stop(9)
        self.env = {"LISTEN_FDS": "1", "LISTEN_FDNAMES": "call"}
        self.fds = tuple(fds)
        self.prefix = ["sh", "-c", f'exec 3<&{fds[0]}; LISTEN_PID=$$ exec "$@"', "sh"]
        self.start()
        os.close(fds[0])
        self.until(phone, lambda s: s.connected)
        phone.spin(seconds=0.5)
        self.assertEqual(self.status()["awake_for"], "held: call")
        os.close(held)
        self.logged(phone, "kernel: sleep")


class Rest(DeviceTest):
    def test_c_clients(self):
        self.start()
        for name, mark in ("client", "OPENFLIP_DEVICE_CLIENT_OK"), ("client-stub", "OPENFLIP_DEVICE_STUB_OK"):
            out = subprocess.run([BUILD / name, "stub" if "stub" in name else "live"],
                                 text=True, capture_output=True, timeout=20)
            self.assertEqual((out.returncode, out.stdout.strip()), (0, mark), out.stderr)

    def test_lists(self):
        phone = self.start()
        out = (Wifi * 8)()
        self.assertEqual(phone.wifi_list(out, 8), 0)
        phone.spin(seconds=0.2)
        before = phone.updates
        phone.wifi_list(out, 8)
        phone.wifi_scan()
        self.until(phone, lambda s: phone.wifi_list(out, 8) == 1)
        self.assertGreater(phone.updates, before)
        phone.wifi_scan()
        self.until(phone, lambda s: phone.wifi_list(out, 8) == 2)
        self.assertEqual((out[1].name.decode(), out[1].signal, out[1].secured, out[1].saved, out[1].joined),
                         ("Café, upstairs", 79, True, False, False))
        peers = (Bluetooth * 4)()
        phone.bluetooth_list(peers, 4)
        self.until(phone, lambda s: phone.bluetooth_list(peers, 4) == 1)
        self.assertEqual(peers[0].address, b"00:11:22:33:44:55")
        self.assertEqual(peers[0].name.decode(), "A headset with a name of more th")
        self.assertEqual((peers[0].paired, peers[0].connected, peers[0].audio), (True, False, True))

    def test_passwords_stay_private(self):
        phone = self.start()
        phone.wifi_join(b"Home", b"short")
        self.until(phone, lambda s: s.wifi == WRONG_PASSWORD)
        out = self.cli("wifi", "join", "Home", input="correct horse\n")
        self.assertEqual(out.stdout, "ok\n")
        self.until(phone, lambda s: s.wifi == ONLINE and s.wifi_name == b"Home")
        self.assertIn("wifi: password of 13", self.log())
        self.assertEqual(self.cli("hotspot", "My\\phone", input="a\\b secret\n").returncode, 0)
        phone.spin(seconds=0.3)
        self.assertNotIn("horse", self.log())
        self.assertNotIn("secret", self.log() + self.cli("status").stdout)
        self.assertIn("hotspot_password a\\\\b secret", (self.root / "state/settings").read_text())

    def test_command_line(self):
        phone = self.start()
        for args in ("set volume media 30", "set mic-mute on", "set radio flight on", "route headset",
                     "set keypad-light on", "bluetooth connect 00:11:22:33:44:55", "vibrate 100", "set brightness 9"):
            out = self.cli(*args.split())
            self.assertEqual((out.returncode, out.stdout), (0, "ok\n"), (args, out.stderr))
        self.until(phone, lambda s: s.volume[0] == 30 and s.mic_mute == 1 and s.radio[3] == 1 and
                   s.route == HEADSET and s.bluetooth_audio == 1 and s.brightness == 9)
        status = self.status()
        self.assertEqual((status["brightness"], status["route"], status["battery"]), ("9", "headset", "60"))
        for args, code in ("route kitchen", 1), ("set radio fm on", 1), ("set brightness high", 2), ("", 2), \
                          ("bluetooth pair 00:11", 1), ("bluetooth pair 00:11:22:33:44:55", 1), ("factory-reset", 2):
            out = self.cli(*args.split())
            self.assertEqual((out.returncode, out.stdout), (code, ""), args)
            self.assertTrue(out.stderr)
        watch = subprocess.Popen([EXE, "watch"], stdout=subprocess.PIPE, text=True)
        while watch.stdout.readline().strip() != "brightness 9":
            pass
        phone.spin(seconds=0.2)
        phone.brightness(2)
        phone.spin(seconds=0.2)
        watch.terminate()
        self.assertIn("Changed\nbrightness 2\n", watch.communicate()[0])

    def test_turning_off(self):
        phone = self.start()
        phone.restart()
        self.logged(phone, "systemd: reboot.target")
        self.assertEqual(self.status()["awake_for"], "turning off")
        self.assertFalse((self.root / "factory-reset").exists())
        self.stop()
        self.start()
        self.until(phone, lambda s: s.connected)
        phone.factory_reset()
        self.logged(phone, "systemd: reboot.target", 2)
        self.assertEqual((self.root / "factory-reset").read_text(), "1\n")

    def test_failed_reset_leaves_no_marker(self):
        self.env = {"NO_SYSTEMD": "1"}
        phone = self.start()
        phone.factory_reset()
        self.logged(phone, "systemd refused")
        self.assertFalse((self.root / "factory-reset").exists())
        self.assertEqual(self.status()["awake_for"], "screen")

    def test_idle(self):
        """No work of its own between two ticks, and no signal when nothing changed."""
        phone = self.start(hurry=1)
        phone.spin(seconds=2)               # the first brightness is written down
        switches = lambda: int(re.search(r"^voluntary_ctxt_switches:\s+(\d+)", Path(
            f"/proc/{self.process.pid}/status").read_text(), re.M)[1])
        before, updates = switches(), phone.updates
        phone.spin(seconds=5)
        self.assertEqual((switches(), phone.updates), (before, updates))

    def test_memory_card(self):
        if os.geteuid():
            self.skipTest("needs root")
        # A mount table of its own, so nothing is mounted on this computer.
        self.prefix = ["unshare", "-m", "--propagation", "private", "sh", "-c",
                       'mount -t tmpfs none /media && mkdir /media/card && exec "$@"', "sh"]
        phone = self.start()
        enter = ["nsenter", "-m", "-t", str(self.process.pid)]
        self.assertEqual((phone.s.card, phone.s.card_mb), (0, -1))
        self.assertGreater(phone.s.data_mb, 0)
        self.put("bus/mmc/devices/mmc1:aaaa/type", "SD")
        self.uevent("mmc", "add")
        self.until(phone, lambda s: s.card == 1)
        self.assertEqual(phone.s.card_mb, -1)
        subprocess.run([*enter, "mount", "-t", "tmpfs", "-o", "size=8m", "none", "/media/card"], check=True)
        self.until(phone, lambda s: s.card_mb == 8 and s.card_free_mb == 8, 0.4)
        (self.root / "sys/bus/mmc/devices/mmc1:aaaa/type").unlink()
        subprocess.run([*enter, "umount", "-l", "/media/card"], check=True)
        self.uevent("mmc", "remove")
        self.until(phone, lambda s: s.card == 0 and s.card_mb == -1)


@unittest.skipIf(os.geteuid(), "needs root to become somebody else")
class Policy(DeviceTest):
    """The installed policy, with host groups in place of the phone's."""

    def setUp(self):
        super().setUp()
        for path in BUILD, self.root:
            path.chmod(0o755)
        self.address = "unix:path=" + str(self.root / "system-bus")
        os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = self.address
        tree = ET.fromstring(f"""<busconfig><type>system</type><auth>EXTERNAL</auth>
            <listen>{self.address}</listen></busconfig>""")
        for source in Path("/usr/share/dbus-1/system.conf"), SOURCE / "org.openflip.Device1.conf":
            for rule in ET.parse(source).findall("policy"):
                if rule.get("group") == "openflip":
                    rule.set("group", "games")
                if rule.get("user") == "openflip-phone":
                    rule.set("user", "games")
                tree.append(rule)
        ET.ElementTree(tree).write(self.root / "bus.conf")
        bus = subprocess.Popen(["dbus-daemon", "--nofork", "--print-address", "--config-file",
                                self.root / "bus.conf"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.addCleanup(lambda: (bus.kill(), bus.wait(), bus.stdout.close()))
        self.assertTrue(bus.stdout.readline())

    def allowed(self, group, command, user=65534):
        user = ["setpriv", f"--reuid={user}", "--regid=65534",
                *([f"--groups={grp.getgrnam(group).gr_gid}"] if group else ["--clear-groups"])]
        out = subprocess.run([*user, EXE, *command.split()], text=True, capture_output=True,
                             input="", timeout=10)
        if out.returncode:
            self.assertRegex(out.stderr, "Rejected send message")
        return not out.returncode

    def test_who_may_do_what(self):
        self.env = {"NO_SYSTEMD": "1"}
        phone = self.start()
        everyday = ["set brightness 7", "set torch off", "vibrate 20", "set mic-mute off", "call-audio off",
                    "wake-at off"]
        sound = ["status", "set volume media 20", "route speaker"]
        private = ["set radio wifi off", "wifi scan", "wifi list", "wifi join Home", "wifi forget Home",
                   "hotspot Phone", "hotspot", "vpn list", "vpn add x", "bluetooth list", "bluetooth scan on", "power-off", "restart",
                   "factory-reset --yes"]
        for group, yes in (None, []), ("audio", sound), ("games", sound + everyday):
            for command in sound + everyday + private:
                self.assertEqual(self.allowed(group, command), command in yes, (group, command))
        self.assertFalse((self.root / "factory-reset").exists())
        # The phone service alone may also switch radios, nothing else of root's.
        for command in private:
            self.assertEqual(self.allowed("games", command, pwd.getpwnam("games").pw_uid),
                             command.startswith("set radio"), command)
        for command in private[:-1]:
            if command == "vpn add x":      # allowed, but that is no configuration
                continue
            self.assertEqual(self.cli(*command.split(), input="").returncode, 0, command)
        self.assertTrue(phone.s.connected)


if __name__ == "__main__":
    unittest.main(verbosity=2)
