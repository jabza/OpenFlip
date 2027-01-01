"""The lights of native/hue/bluez.c against a simulated BlueZ with simulated bulbs.

Runs on the PC on a private bus: /usr/bin/python3.12 -B tests/hue-lights.py [NAME...]
Needs what tests/phone-modem.py needs, and takes its simulated bus from there.
Nothing here touches Bluetooth. How a real bulb answers is only known from other
people's notes, see docs/hue.md.
"""
import ctypes as c
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

import dbus

REPO = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("phone_modem", REPO / "tests/phone-modem.py")
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)
b, o, Refusal = bench.b, bench.o, bench.Refusal

SOURCES = [REPO / "native/hue/bluez.c", REPO / "native/platform-fake.c"]
ADAPTER = "/org/bluez/hci0"
ONE, TWO, NEW = "C0:00:00:00:00:01", "C0:00:00:00:00:02", "C0:00:00:00:00:03"
POWER, BRIGHTNESS, WARMTH, COLOUR = (f"932c32bd-000{n}-47a2-835a-a8d455b859dd" for n in (2, 3, 4, 5))
NAME = "97fe6561-0003-4f62-86e9-b71ee2da3d22"
HUE_ID, AUDIO = "0000fe0f-0000-1000-8000-00805f9b34fb", "0000110b-0000-1000-8000-00805f9b34fb"

# hue.h
STARTING, READY, OFF, ABSENT = range(4)
CONNECTING, CONNECTED, AWAY, UNPAIRED = range(4)
IDLE, ADDING, ADDED, REFUSED, FAILED = range(5)


class Colour(c.Structure):
    _fields_ = [("x", c.c_int), ("y", c.c_int)]


class Light(bench.Struct):
    _fields_ = [("id", c.c_int), ("name", c.c_char * 48), ("state", c.c_int), ("dims", c.c_bool), ("warms", c.c_bool),
                ("colours", c.c_bool), ("on", c.c_bool), ("brightness", c.c_int), ("warmth", c.c_int), ("colour", Colour)]


def device(address): return f"{ADAPTER}/dev_{address.replace(':', '_')}"
def raw(*values): return dbus.Array([dbus.Byte(v) for v in values], signature="y")
def props(values): return dbus.Dictionary(values, signature="sv")


class BlueZ(bench.Peer):
    """One adapter and the bulbs around it. Each works once it's paired and connected."""
    def __init__(self, address, *, powered=True):
        self.objects = {ADAPTER: {"org.bluez.Adapter1": {"Powered": b(powered)}}}
        self.bulbs, self.writes, self.away, self.listening, self.sender = {}, {}, set(), set(), None
        super().__init__(address, "org.bluez")

    def receive(self, bus, message):
        self.sender = message.get_sender()
        return super().receive(bus, message)

    def bulb(self, address, name="Hue lamp", *, paired=True, near=True, **values):
        """Values are on, level, mired and xy. What is left out it can't do."""
        codes = {"on": POWER, "level": BRIGHTNESS, "mired": WARMTH, "xy": COLOUR, "called": NAME}
        self.bulbs[address] = {codes[k]: raw(*v) for k, v in values.items()}
        known = {"Name": name, "Paired": b(paired), "Connected": b(False), "ServicesResolved": b(False),
                 "ServiceData": dbus.Dictionary({HUE_ID: raw(2, 16, 14, 190, 2)}, signature="sv")}
        if near:
            self.appear(device(address), "org.bluez.Device1", known)

    def appear(self, path, interface, values):
        self.objects[path] = {interface: values}
        self.emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", "oa{sa{sv}}", path,
                  dbus.Dictionary({interface: props(values)}, signature="sa{sv}"))

    def vanish(self, path):
        for each in [p for p in self.objects if p == path or p.startswith(path + "/")]:
            interfaces = list(self.objects.pop(each))
            self.emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved", "oas", each, interfaces)

    def change(self, path, interface, **values):
        self.objects[path][interface].update(values)
        self.emit(path, bench.PROPS, "PropertiesChanged", "sa{sv}as", interface, props(values),
                  dbus.Array([], signature="s"))

    def link(self, path, up):
        self.change(path, "org.bluez.Device1", Connected=b(up))
        if not up:
            self.listening = {p for p in self.listening if not p.startswith(path)}
            self.change(path, "org.bluez.Device1", ServicesResolved=b(False))
            return
        address = path.rsplit("dev_")[1].replace("_", ":")
        for n, uuid in enumerate(self.bulbs[address]):
            self.appear(f"{path}/service0010/char{n:04x}", "org.bluez.GattCharacteristic1", {"UUID": uuid})
        self.change(path, "org.bluez.Device1", ServicesResolved=b(True))

    def value(self, path):
        address = path.split("dev_")[1].split("/")[0].replace("_", ":")
        assert self.objects[device(address)]["org.bluez.Device1"]["Connected"], path
        return self.bulbs[address], self.objects[path]["org.bluez.GattCharacteristic1"]["UUID"]

    def set(self, address, uuid, *data):
        """Somebody else changes it, such as the Hue app."""
        self.bulbs[address][uuid] = raw(*data)
        for path in self.listening:
            bulb, which = self.value(path)
            if bulb is self.bulbs[address] and which == uuid:
                self.emit(path, bench.PROPS, "PropertiesChanged", "sa{sv}as", "org.bluez.GattCharacteristic1",
                          props({"Value": raw(*data)}), dbus.Array([], signature="s"))

    def written(self, uuid, address=ONE):
        """What was written there, oldest first."""
        return self.writes.get((address, uuid), [])

    # Methods

    def on_GetManagedObjects(self, path):
        return "a{oa{sa{sv}}}", dbus.Dictionary({o(p): dbus.Dictionary({i: props(v) for i, v in x.items()},
                                                 signature="sa{sv}") for p, x in self.objects.items()}, signature="oa{sa{sv}}")

    def on_SetDiscoveryFilter(self, path, rules): assert rules["Transport"] == "le"

    def on_StartDiscovery(self, path):
        for each, interfaces in self.objects.items():
            if "org.bluez.Device1" in interfaces:
                self.change(each, "org.bluez.Device1", RSSI=dbus.Int16(-60))

    def on_StopDiscovery(self, path): pass
    def on_RegisterAgent(self, path, agent, can): assert can == "NoInputNoOutput"
    def on_UnregisterAgent(self, path, agent): pass

    def on_Connect(self, path):
        if path in self.away:
            raise Refusal("org.bluez.Error.Failed")
        self.link(path, True)

    def on_Disconnect(self, path):
        if self.objects[path]["org.bluez.Device1"]["Connected"]:
            self.link(path, False)

    def on_Pair(self, path):
        self.change(path, "org.bluez.Device1", Paired=b(True))
        self.link(path, True)

    def on_RemoveDevice(self, path, which): self.vanish(which)

    def on_ReadValue(self, path, options):
        bulb, uuid = self.value(path)
        return "ay", bulb[uuid]

    def on_WriteValue(self, path, data, options):
        assert options == {"type": "request"}
        bulb, uuid = self.value(path)
        bulb[uuid] = raw(*data)
        address = next(a for a, x in self.bulbs.items() if x is bulb)
        self.writes.setdefault((address, uuid), []).append(tuple(int(x) for x in data))

    def on_StartNotify(self, path): self.listening.add(path)


class World:
    def __init__(self, temp, so):
        # A copy of its own, so that nothing is left from the test before.
        mine = temp / f"{time.monotonic_ns()}.so"
        shutil.copy(so, mine)
        self.lib = c.CDLL(str(mine))
        for name in ("hue_update", "hue_scanning", "store_save"):
            getattr(self.lib, name).restype = c.c_bool
        self.lib.hue_update.argtypes = [c.c_int64]
        self.lib.hue_wait.argtypes = [c.c_void_p, c.c_int, c.c_int64]
        self.lib.hue_scan.argtypes = [c.c_bool]
        self.lib.hue_colour.argtypes = [c.c_int, Colour]
        self.skipped = self.slowest = 0
        self.address = f"unix:path={temp}/bus"
        self.daemon = subprocess.Popen(["dbus-daemon", "--nofork", f"--config-file={temp}/bus.conf",
                                        "--print-address=1"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        assert self.daemon.stdout.readline().decode().startswith(self.address)
        os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = self.address
        self.bluez = None
        self.pump()

    def close(self):
        if self.bluez:
            self.bluez.close()
        self.daemon.terminate()
        self.daemon.wait()
        self.daemon.stdout.close()

    def now(self): return int(time.monotonic() * 1000) + self.skipped

    def pump(self):
        while bench.context.iteration(False):
            pass
        begun = time.monotonic()
        self.lib.hue_update(self.now())
        self.slowest = max(self.slowest, time.monotonic() - begun)

    def until(self, condition, seconds=3):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.pump()
            if condition():
                return
            peer = bench.Pollfd()
            time.sleep(max(0, min(self.lib.hue_wait(c.byref(peer), 3, self.now()), 3)) / 1000)
        raise AssertionError("Nothing happened in time")

    def quiet(self, seconds=.1):
        end = time.monotonic() + seconds
        self.until(lambda: time.monotonic() > end)

    def skip(self, ms):
        self.skipped += ms
        self.quiet()

    def save(self, *lights):
        data = b"HUE1" + b"".join(a.encode().ljust(18, b"\0") + n.encode().ljust(48, b"\0") for a, n in lights)
        self.lib.store_save(b"hue", data, len(data))

    def saved(self):
        data = c.create_string_buffer(1000)
        size = self.lib.store_load(b"hue", data, len(data))
        return [(data.raw[n:n+18].split(b"\0")[0].decode(), data.raw[n+18:n+66].split(b"\0")[0].decode())
                for n in range(4, size, 66)]

    def lights(self, ask="hue_lights"):
        all = (Light * 10)()
        return list(all[:getattr(self.lib, ask)(all)])

    def light(self, n=0): return self.lights()[n]
    def found(self): return {x.name: x.id for x in self.lights("hue_found")}

    def waits(self):
        peer = bench.Pollfd()
        return self.lib.hue_wait(c.byref(peer), -1, self.now()), peer.fd

    def begin(self, *names, **bulb):
        """Lights that were added before, with the Tool open and all connected."""
        self.bluez = BlueZ(self.address)
        addresses = [ONE, TWO][:len(names)]
        for address in addresses:
            self.bluez.bulb(address, **bulb)
        self.save(*zip(addresses, names))
        self.lib.hue_open()
        self.until(lambda: all(x.state == CONNECTED for x in self.lights()))


FULL = {"on": (1,), "level": (254,), "mired": (0x6e, 1), "xy": (0xff,) * 4}


def test_closed(w):
    """Nothing happens until the Tool is opened, and nothing stays when it's left."""
    w.bluez = BlueZ(w.address)
    w.bluez.bulb(ONE, **FULL)
    w.save((ONE, "Kitchen"))
    w.quiet()
    assert not w.bluez.log and w.waits() == (-1, -1)
    w.lib.hue_open()
    assert w.light().state == CONNECTING and w.light().name == "Kitchen"
    w.until(lambda: w.light().state == CONNECTED)
    light = w.light()
    assert light.on and light.brightness == 100 and light.warmth == 71 and not light.colour.x
    w.lib.hue_close()
    w.quiet()
    assert w.bluez.count("Disconnect") == 0, "Coming straight back has to be quick"
    w.skip(15000)
    assert w.bluez.count("Disconnect") == 1 and w.waits() == (-1, -1)
    assert not w.bluez.count("StartDiscovery") and not w.bluez.count("Pair")
    # A phone that was closed with the Tool open lets them go as well.
    w.lib.hue_open()
    w.until(lambda: w.light().state == CONNECTED)
    w.skip(301000)
    assert w.bluez.count("Disconnect") == 2 and w.waits() == (-1, -1)


def test_add(w):
    w.bluez = z = BlueZ(w.address)
    z.bulb(NEW, "Hue color lamp", paired=False, called=b"Reading corner", **FULL)
    z.appear(device(TWO), "org.bluez.Device1", {"Name": "Headphones", "UUIDs": dbus.Array([AUDIO], signature="s")})
    w.lib.hue_open()
    w.until(lambda: w.lib.hue_bluetooth() == READY)
    assert not w.lights() and not w.found()
    w.lib.hue_scan(True)
    w.until(lambda: w.found())
    # One that lists the service instead, and came after the search began.
    z.bulb(ONE, "Hue white lamp", paired=False, near=False, on=(1,), level=(1,))
    z.appear(device(ONE), "org.bluez.Device1", {"Name": "Hue white lamp", "RSSI": dbus.Int16(-70),
             "Connected": b(False), "UUIDs": dbus.Array([AUDIO, HUE_ID], signature="s")})
    w.until(lambda: len(w.found()) == 2)
    assert set(w.found()) == {"Hue color lamp", "Hue white lamp"} and w.lib.hue_scanning()
    z.hold.add("Pair")
    w.lib.hue_add(w.found()["Hue color lamp"])
    w.until(lambda: z.waiting)
    assert [x[0] for x in z.log[-4:]] == ["StartDiscovery", "StopDiscovery", "RegisterAgent", "Pair"]
    assert w.lib.hue_adding() == ADDING and not w.lights()
    # BlueZ may ask whether that's all right. It is for this light only.
    answers = []
    for address in (NEW, TWO):
        z.bus.call_async(z.sender, "/org/openflip/hue", "org.bluez.Agent1", "RequestAuthorization", "o",
                         (device(address),), lambda: answers.append(True), lambda error: answers.append(False))
    w.until(lambda: len(answers) == 2)
    assert answers == [True, False]
    z.release("Pair")
    w.until(lambda: w.lib.hue_adding() == ADDED and w.light().state == CONNECTED)
    w.until(lambda: w.saved() == [(NEW, "Reading corner")])
    assert z.count("Connect") == 0 and z.count("StartDiscovery") == z.count("StopDiscovery") == 1
    # A search ends by itself.
    w.lib.hue_scan(True)
    w.quiet()
    assert list(w.found()) == ["Hue white lamp"]
    w.skip(30000)
    assert not w.lib.hue_scanning() and z.count("StopDiscovery") == 2
    # One that is used by another phone, and one that is gone.
    for error, result in (("AuthenticationFailed", REFUSED), ("AuthenticationRejected", REFUSED),
                          ("ConnectionAttemptFailed", FAILED)):
        z.fail["Pair"] = "org.bluez.Error." + error
        w.lib.hue_scan(True)
        w.until(lambda: w.found())
        w.lib.hue_add(w.found()["Hue white lamp"])
        w.until(lambda: w.lib.hue_adding() == result)
    w.quiet()
    assert len(w.lights()) == 1 and z.count("RegisterAgent") == z.count("UnregisterAgent") == 4


def test_switching(w):
    """OK is pressed before the light is there. It switches from what it really is."""
    w.bluez = BlueZ(w.address)
    w.bluez.bulb(ONE, **FULL)
    w.save((ONE, "Kitchen"))
    w.bluez.hold.add("Connect")
    w.lib.hue_open()
    w.lib.hue_toggle(1)
    w.until(lambda: w.bluez.waiting)
    assert w.light().state == CONNECTING
    w.bluez.release("Connect")
    w.until(lambda: w.bluez.written(POWER) == [(0,)])
    w.until(lambda: w.light().state == CONNECTED and not w.light().on)
    w.lib.hue_toggle(1)
    assert w.light().on, "The screen doesn't wait for the light"
    w.until(lambda: w.bluez.written(POWER) == [(0,), (1,)])
    # Others can change it too. It says so.
    w.until(lambda: len(w.bluez.listening) == 4)
    w.bluez.set(ONE, POWER, 0)
    w.bluez.set(ONE, BRIGHTNESS, 128)
    w.until(lambda: not w.light().on and w.light().brightness == 51)


def test_held_key(w):
    """Only the latest brightness is sent, and a slow light holds up no other."""
    w.begin("Kitchen", "Desk", **FULL)
    w.until(lambda: len(w.bluez.listening) == 8)
    w.bluez.hold.add("WriteValue")
    for percent in range(90, 0, -10):
        w.lib.hue_brightness(1, percent)
        w.quiet(.01)
        assert w.light().brightness == percent
    assert len(w.bluez.waiting) == 1
    w.lib.hue_toggle(2)
    w.until(lambda: len(w.bluez.waiting) == 2)
    w.bluez.release("WriteValue")
    w.until(lambda: w.bluez.written(BRIGHTNESS))
    w.quiet()
    assert w.bluez.written(BRIGHTNESS)[-1] == (24,) and len(w.bluez.written(BRIGHTNESS)) <= 2
    assert w.bluez.written(POWER, TWO) == [(0,)] and w.light().brightness == 10


def test_light(w):
    """The bytes for warmth and colour, also for all lights at once."""
    w.begin("Desk", **FULL)
    w.lib.hue_warmth(1, 0)
    w.lib.hue_warmth(1, 100)
    w.until(lambda: w.bluez.written(WARMTH) and w.bluez.written(WARMTH)[-1] == (0xc6, 1))  # 454, lowest byte first
    # The red and the blue corner of such a light, as one reported them itself.
    w.lib.hue_colour(1, Colour(6915, 3083))
    w.until(lambda: w.bluez.written(COLOUR) == [(0x05, 0xb1, 0xec, 0x4e)])
    light = w.light()
    assert (light.colour.x, light.colour.y) == (6915, 3083) and not w.bluez.written(POWER)
    w.until(lambda: len(w.bluez.listening) == 4)
    w.bluez.set(ONE, WARMTH, 0xff, 0xff)
    w.bluez.set(ONE, COLOUR, 0x37, 0x27, 0x2c, 0x0c)
    w.until(lambda: (w.light().colour.x, w.light().colour.y) == (1532, 475))
    w.lib.hue_warmth(1, 50)
    assert not w.light().colour.x and w.light().warmth == 50


def test_all(w):
    """A colour for all lights leaves those alone that have none."""
    w.bluez = BlueZ(w.address)
    w.bluez.bulb(ONE, on=(0,), level=(100,))
    w.bluez.bulb(TWO, on=(0,), level=(100,), mired=(0, 1), xy=(0xff,) * 4)
    w.save((ONE, "Kitchen"), (TWO, "Desk"))
    w.lib.hue_open()
    w.until(lambda: all(x.state == CONNECTED for x in w.lights()))
    assert [(x.dims, x.warms, x.colours) for x in w.lights()] == [(True, False, False), (True, True, True)]
    w.lib.hue_colour(0, Colour(4150, 2290))
    w.until(lambda: w.bluez.written(COLOUR, TWO))
    assert w.bluez.written(POWER, TWO) == [(1,)] and not w.bluez.written(POWER) and not w.light(0).on
    # One is on, so all go off. Then all go on.
    w.lib.hue_toggle(0)
    w.until(lambda: w.bluez.written(POWER, TWO) == [(1,), (0,)])
    w.lib.hue_toggle(0)
    w.until(lambda: w.bluez.written(POWER)[-1:] == w.bluez.written(POWER, TWO)[-1:] == [(1,)])


def test_away(w):
    """One without power is tried again, and isn't switched long after the key."""
    w.bluez = BlueZ(w.address)
    w.bluez.bulb(ONE, **FULL)
    w.bluez.away.add(device(ONE))
    w.save((ONE, "Kitchen"))
    w.lib.hue_open()
    w.lib.hue_toggle(1)
    w.until(lambda: w.light().state == AWAY)
    w.lib.hue_toggle(1)
    w.quiet()
    assert w.bluez.count("Connect") == 1
    wait, _ = w.waits()
    assert 4000 < wait <= 5000
    w.bluez.away.clear()
    w.skip(5000)
    w.until(lambda: w.light().state == CONNECTED)
    w.quiet()
    assert not w.bluez.written(POWER)
    # It loses its power while in use.
    w.bluez.link(device(ONE), False)
    w.until(lambda: w.light().state == CONNECTING)
    w.skip(1000)
    w.until(lambda: w.light().state == CONNECTED)
    # A call that fails starts over.
    w.bluez.fail["WriteValue"] = "org.bluez.Error.Failed"
    w.lib.hue_toggle(1)
    w.until(lambda: w.light().state == AWAY)
    w.bluez.fail.clear()
    w.skip(5000)
    w.until(lambda: w.light().state == CONNECTED and w.light().on)


def test_unpaired(w):
    """A light that no longer knows the phone can be added again."""
    w.bluez = z = BlueZ(w.address)
    z.bulb(ONE, **FULL)
    w.save((ONE, "Kitchen"), (TWO, "Gone"))
    z.fail["ReadValue"] = "org.bluez.Error.NotPermitted"
    w.lib.hue_open()
    w.until(lambda: [x.state for x in w.lights()] == [UNPAIRED, UNPAIRED])
    w.skip(20000)
    assert z.count("Connect") == 1
    z.fail.clear()
    w.lib.hue_scan(True)
    w.until(lambda: ("RemoveDevice", device(ONE)) in z.log)
    z.bulb(ONE, paired=False, **FULL)
    z.change(device(ONE), "org.bluez.Device1", RSSI=dbus.Int16(-50))
    w.until(lambda: w.found() == {"Kitchen": 1})
    w.lib.hue_add(1)
    w.until(lambda: w.light().state == CONNECTED)
    assert len(w.lights()) == 2
    # Forgetting removes the pairing and the name.
    w.lib.hue_rename(1, b"Hall")
    assert w.saved() == [(ONE, "Hall"), (TWO, "Gone")]
    w.lib.hue_forget(1)
    w.until(lambda: z.count("RemoveDevice") == 2)
    assert w.saved() == [(TWO, "Gone")] and [x.name for x in w.lights()] == ["Gone"]


def test_bluetooth(w):
    """Bluetooth is missing, comes, is off and on again, and restarts."""
    w.save((ONE, "Kitchen"))
    w.lib.hue_open()
    w.until(lambda: w.lib.hue_bluetooth() == ABSENT)
    w.bluez = BlueZ(w.address, powered=False)
    w.bluez.bulb(ONE, **FULL)
    w.until(lambda: w.lib.hue_bluetooth() == OFF)
    w.quiet()
    assert not w.bluez.count("Connect")
    w.bluez.change(ADAPTER, "org.bluez.Adapter1", Powered=b(True))
    w.until(lambda: w.light().state == CONNECTED)
    w.bluez.close()
    w.until(lambda: w.lib.hue_bluetooth() == ABSENT)
    w.bluez = BlueZ(w.address)
    w.bluez.bulb(ONE, **FULL)
    w.until(lambda: w.light().state == CONNECTED)
    w.bluez.change(ADAPTER, "org.bluez.Adapter1", Powered=b(False))
    w.until(lambda: w.lib.hue_bluetooth() == OFF)
    w.lib.hue_close()
    w.skip(15000)
    assert w.waits() == (-1, -1)


def test_damaged(w):
    w.lib.store_save(b"hue", b"HUE1\0\0\0", 7)
    w.lib.hue_open()
    assert not w.lights()


def main():
    # The code is loaded into this process, so the sanitizer has to come first.
    if "libasan" not in os.environ.get("LD_PRELOAD", ""):
        asan = subprocess.check_output(["cc", "-print-file-name=libasan.so"], text=True).strip()
        os.execve(sys.executable, [sys.executable, "-B", *sys.argv],
                  dict(os.environ, LD_PRELOAD=asan, ASAN_OPTIONS="detect_leaks=0"))
    del os.environ["LD_PRELOAD"]
    tests = {name[5:]: value for name, value in globals().items() if name.startswith("test_")}
    with tempfile.TemporaryDirectory(prefix="openflip-hue-") as scratch:
        temp = Path(scratch)
        bench.configure(temp, policy=False)
        so = temp / "hue.so"
        subprocess.run(["cc", *bench.CFLAGS, "-fPIC", "-shared", f"-I{REPO}/native", *SOURCES, "-lsystemd", "-o", so], check=True)
        for name in sys.argv[1:] or tests:
            world = World(temp, so)
            try:
                tests[name](world)
                assert world.slowest < .1, "The screens would have to wait"
            except BaseException:
                print(f"{name} failed", [(x.name, x.state, x.on) for x in world.lights()], world.bluez and world.bluez.log,
                      flush=True)
                raise
            finally:
                world.close()
            print(f"{name} ok", flush=True)
    print("OPENFLIP_HUE_OK")


if __name__ == "__main__":
    main()
