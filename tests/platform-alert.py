"""The phone's sounds, vibration, torch and wake time: native/platform-alert.c.

Runs on the PC on a private bus with a simulated system service, and a simulated
sound card or ALSA's own library writing to a file: /usr/bin/python3.12 -B
tests/platform-alert.py [NAME...]. Needs cc, libasound2-dev, libsystemd-dev,
dbus-daemon and Python's dbus and gi. Nothing here makes a sound or touches the host's bus.
"""
import ctypes as c
import os
from pathlib import Path
import runpy
import signal
import subprocess
import sys
import tempfile
import time
import traceback

REPO = Path(__file__).resolve().parents[1]
phone = runpy.run_path(str(REPO / "tests/phone-modem.py"))
DEVICE, CFLAGS, context = phone["DEVICE"], phone["CFLAGS"], phone["context"]
SOURCES = [REPO / f"native/{name}.c" for name in ("platform-alert", "platform", "files", "settings", "tones")]
MESSAGE, TIMER, ALARM, RING, WAITING = range(1, 6)
FINE, BUSY, DEAD, STUCK, SLOW = range(5)
RATE = 48000
BUZZ = {MESSAGE: (150, 100, 2), TIMER: (300, 300, 15), ALARM: (600, 400, 10), RING: (800, 1200, 5),
        WAITING: (200, 1800, 5)}


def now(): return int(time.monotonic() * 1000)


class Device(phone["Device"]):
    """The system service, with the methods that the shell uses."""
    def on_AudioRoute(self, path, route): assert route in ("speaker", "off")
    def on_Vibrate(self, path, on, off, repeats): pass
    def on_Torch(self, path, on): pass
    def on_WakeAt(self, path, seconds): pass


class World:
    def __init__(self, temp, lib, address):
        self.temp, self.lib, self.address, self.device = temp, lib, address, None

    def start(self):
        self.device = Device(self.address)

    def set(self, **values):
        for name, value in values.items():
            self.lib.setting_set(self.lib.setting_find(name.encode()), value)

    def play(self, alert): self.lib.alert_play(alert)
    def stop(self): self.lib.alert_stop()
    def card(self, name, kind=c.c_int): return kind.in_dll(self.lib, "card_" + name)
    def heard(self): return self.card("heard").value
    def samples(self, start=0): return list((c.c_int16 * self.heard()).in_dll(self.lib, "card_samples")[start:])

    def until(self, condition, seconds=3):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            while context.iteration(False):
                pass
            if condition():
                return
            time.sleep(.001)
        raise AssertionError("Nothing happened in time")

    def quiet(self, seconds):
        end = time.monotonic() + seconds
        self.until(lambda: time.monotonic() > end, seconds + 1)

    def silent(self):
        """Everything is given back: the card, the speaker, the motor and standby."""
        self.until(lambda: not self.lib.card_open())
        self.until(lambda: self.device.last("AudioRoute") in (None, ("off",)) and not self.device.awake())
        last = self.device.last("Vibrate")
        assert last is None or last[2] == 0 or last == BUZZ[MESSAGE], last

    def expected(self, alert, tone, volume, frames, start=0):
        kind = {MESSAGE: 1, RING: 0}.get(alert, 2)
        out = (c.c_int16 * frames)()
        self.lib.tone_render(kind, tone, out, frames, RATE, c.c_int64(start))
        for i in range(frames):
            age = (start + i) * 1000 // RATE
            rise = .25 + .75 * age / 3000 if alert == RING and age < 3000 else 1
            out[i] = int(out[i] * volume / 100 * rise)
        return list(out)


def same(got, wanted):
    assert len(got) == len(wanted) and max(map(abs, wanted)) > 50, (len(got), len(wanted))
    worst = max(abs(a - b) for a, b in zip(got, wanted))
    assert worst <= 1, worst


def test_ring(w):
    """Starts and stops at once, in the right order, and gets louder."""
    w.start()
    w.set(ring_volume=60, ring_tone=3)
    begun = now()
    w.play(RING)
    w.until(lambda: w.card("first_at", c.c_int64).value)
    assert w.card("first_at", c.c_int64).value - begun < 50
    w.until(lambda: len(w.device.log) == 3 and w.device.awake() == 1)
    assert w.device.log == [("AudioRoute", "speaker"), ("Inhibit", "alert"), ("Vibrate", *BUZZ[RING])], w.device.log
    w.quiet(4)
    stopped = now()
    w.stop()
    assert now() - stopped < 5
    w.until(lambda: not w.lib.card_open())
    assert w.card("quiet_at", c.c_int64).value - stopped < 50
    w.silent()
    assert w.device.log[3:] == [("Vibrate", 0, 0, 0), ("AudioRoute", "off")], w.device.log
    count = w.heard()
    assert abs(count - 4 * RATE) < RATE // 5, count
    same(w.samples(), w.expected(RING, 3, 60, count))
    w.quiet(.3)
    assert w.heard() == count and w.card("opened").value == 1


def test_repeats(w):
    """An alarm goes on after its first round, and so does the vibration."""
    w.start()
    w.set(alarm_volume=40, alarm_tone=1, profile=2, vibrate=1)
    w.play(ALARM)
    w.quiet(11)
    w.stop()
    w.silent()
    assert w.lib.tone_ms(2, 1) < 8000 and w.device.heard("Vibrate") == [BUZZ[ALARM]] * 2 + [(0, 0, 0)]
    same(w.samples(), w.expected(ALARM, 1, 40, w.heard()))


def test_message(w):
    """Once, to its last sample. The same one can come again."""
    w.start()
    w.set(ring_volume=100, message_tone=1)
    frames = w.lib.tone_ms(1, 1) * RATE // 1000
    for turn in (1, 2):
        w.play(MESSAGE)
        w.until(lambda: w.heard() == turn * frames)
        w.silent()
        same(w.samples((turn - 1) * frames), w.expected(MESSAGE, 1, 100, frames))
        assert w.device.heard("Vibrate") == [BUZZ[MESSAGE]] * turn
    w.quiet(.3)
    assert w.heard() == 2 * frames and w.card("opened").value == 2


def test_profiles(w):
    """What sounds and what shakes, for each choice in Settings."""
    w.start()
    for profile in range(3):
        for vibrate in (0, 1):
            for alert in (MESSAGE, TIMER, ALARM, RING):
                w.set(profile=profile, vibrate=vibrate)
                w.device.log.clear()
                opened = w.card("opened").value
                w.play(alert)
                w.quiet(.1)
                always = alert in (TIMER, ALARM)
                sounds, shakes = w.card("opened").value > opened, w.device.count("Vibrate") > 0
                assert sounds == (always or profile == 0), (profile, vibrate, alert)
                assert shakes == (profile == 1 or (sounds and vibrate == 1)), (profile, vibrate, alert)
                assert w.device.count("Inhibit") == (sounds or shakes) and w.device.count("AudioRoute") == sounds
                w.stop()
                w.silent()
    # A second call only ever shakes the phone.
    for profile in range(3):
        w.set(profile=profile, vibrate=0)
        w.device.log.clear()
        opened = w.card("opened").value
        w.play(WAITING)
        w.quiet(.1)
        assert w.device.heard("Vibrate") == [BUZZ[WAITING]] * (profile != 2) and w.card("opened").value == opened
        w.stop()
        w.silent()
    # Silent by volume, in the sound profile
    w.set(profile=0, vibrate=0, ring_volume=0)
    w.device.log.clear()
    w.play(RING)
    w.quiet(.1)
    assert not w.device.log and not w.lib.card_open()


def test_priority(w):
    w.start()
    w.set(ring_tone=1, alarm_tone=0, ring_volume=100, alarm_volume=100)
    w.play(ALARM)
    w.quiet(.3)
    for alert in (MESSAGE, TIMER):
        w.play(alert)
    w.quiet(.2)
    assert w.card("opened").value == 1
    cut = now()
    w.play(RING)
    w.until(lambda: w.card("opened").value == 2)
    count = w.heard()
    assert now() - cut < 50
    w.play(ALARM)
    w.quiet(.5)
    same(w.samples(count)[:RATE // 4], w.expected(RING, 1, 100, RATE // 4))
    assert w.device.heard("AudioRoute") == [("speaker",)] and w.device.awake() == 1
    assert w.device.heard("Vibrate") == [BUZZ[ALARM], (0, 0, 0), BUZZ[RING]]
    w.play(RING)  # Again means from the start
    w.until(lambda: w.card("opened").value == 3)
    w.stop()
    w.silent()


def test_hurry(w):
    """A key held down in Settings. What counts is the last wish."""
    w.start()
    w.set(vibrate=0)
    for n in range(300):
        w.stop()
        w.play(1 + n % 4)
        if n % 7 == 0:
            time.sleep(.003)
    w.stop()
    w.silent()
    count = w.heard()
    w.quiet(.3)
    assert w.heard() == count
    w.play(MESSAGE)
    w.until(lambda: w.heard() > count)


def test_route(w):
    """The card opens once the speaker is on, or soon if the service doesn't answer."""
    w.start()
    w.device.hold.add("AudioRoute")
    w.play(RING)
    w.quiet(.15)
    assert not w.card("opened").value and w.device.waiting
    w.device.release("AudioRoute")
    w.until(lambda: w.lib.card_open(), .05)
    w.stop()
    w.silent()
    w.device.hold.add("AudioRoute")
    begun = now()
    w.play(RING)
    w.until(lambda: w.lib.card_open())
    assert 290 <= now() - begun < 400
    # Stopped while it waits
    w.stop()
    w.silent()
    w.play(RING)
    w.quiet(.1)
    w.stop()
    w.quiet(.4)
    assert w.card("opened").value == 2
    w.device.fail["AudioRoute"] = "org.openflip.Error.Failed"
    w.device.hold.clear()
    w.play(RING)
    w.until(lambda: w.lib.card_open(), .05)
    w.stop()


def test_busy(w):
    """Without the card it still shakes if it may. It looks again now and then."""
    w.start()
    w.card("state").value = BUSY
    w.play(ALARM)
    w.quiet(3)
    assert w.card("opened").value == 2 and w.device.heard("Vibrate") == [BUZZ[ALARM]]
    w.card("state").value = FINE
    w.until(lambda: w.heard() > RATE // 10)
    w.stop()
    w.silent()
    # A message doesn't come back when it's old.
    w.card("state").value = BUSY
    opened = w.card("opened").value
    w.play(MESSAGE)
    w.quiet(.2)
    assert w.device.last("Vibrate") == BUZZ[MESSAGE] and w.device.awake()
    w.silent()
    w.quiet(2.5)
    assert w.card("opened").value == opened + 1 and w.device.last("Vibrate") == BUZZ[MESSAGE]
    # What is off stays off.
    w.set(vibrate=0)
    w.device.log.clear()
    w.play(MESSAGE)
    w.silent()
    assert not w.device.count("Vibrate")
    w.set(profile=2)
    w.device.log.clear()
    w.play(RING)
    w.quiet(.1)
    assert not w.device.log


def test_breaks(w):
    """A card that dies, hangs or runs dry in the middle."""
    w.start()
    w.set(vibrate=0, alarm_volume=100)
    w.play(ALARM)
    w.quiet(.3)
    w.card("dry").value = 1
    w.until(lambda: not w.card("dry").value)
    w.quiet(.3)
    assert w.card("opened").value == 1 and not w.device.count("Vibrate"), "It goes on"
    w.card("state").value = DEAD
    w.until(lambda: not w.lib.card_open(), .2)
    w.card("state").value = FINE
    w.until(lambda: w.lib.card_open())
    w.quiet(.3)
    w.card("state").value = STUCK
    w.until(lambda: not w.lib.card_open(), 1.5)
    opened = w.card("opened").value
    w.quiet(2.5)
    assert w.card("opened").value == opened + 1 and not w.device.count("Vibrate")
    w.stop()
    w.silent()


def test_never_waits(w):
    """The keys don't notice a card that takes a second or a bus that stands still."""
    w.start()
    w.card("state").value = SLOW
    for action in (lambda: w.play(RING), w.stop, lambda: w.lib.torch_set(True), lambda: w.play(ALARM), w.stop):
        begun = time.monotonic()
        action()
        assert time.monotonic() - begun < .02
        w.quiet(.1)
    w.until(lambda: w.device.heard("Torch") == [(True,)] and not w.lib.card_open())
    w.card("state").value = FINE
    os.kill(w.daemon, signal.SIGSTOP)
    try:
        begun = time.monotonic()
        for _ in range(1000):
            w.lib.torch_set(True)
            w.lib.torch_set(False)
            w.lib.wake_at(c.c_int64(now()))
        w.play(RING)
        assert time.monotonic() - begun < .2
        time.sleep(.5)
        assert w.heard() > RATE // 20, "It rings without the service"
        w.stop()
    finally:
        os.kill(w.daemon, signal.SIGCONT)
    w.until(lambda: w.device.last("Torch") == (False,))
    w.silent()


def test_torch_and_wake(w):
    w.start()
    w.lib.torch_set(True)
    w.lib.wake_at(c.c_int64(1798804800999))
    w.until(lambda: len(w.device.log) == 2)
    assert w.device.log == [("Torch", True), ("WakeAt", 1798804800)], w.device.log
    w.lib.torch_set(True)
    w.quiet(.1)
    w.lib.torch_set(False)
    w.lib.wake_at(c.c_int64(0))
    w.until(lambda: len(w.device.log) == 4)
    assert w.device.log[2:] in ([("Torch", False), ("WakeAt", 0)], [("WakeAt", 0), ("Torch", False)])


def test_service_comes_and_goes(w):
    """Without it there's sound alone. One that starts is told what it has to know."""
    w.lib.torch_set(True)
    w.lib.wake_at(c.c_int64(1798804800000))
    w.play(ALARM)
    w.until(lambda: w.heard() > RATE // 20, .3)
    w.start()
    w.until(lambda: w.device.awake() == 1 and len(w.device.log) == 5)
    assert sorted(w.device.log, key=str) == sorted([
        ("AudioRoute", "speaker"), ("Inhibit", "alert"), ("Torch", True), ("Vibrate", *BUZZ[ALARM]),
        ("WakeAt", 1798804800)], key=str), w.device.log
    w.device.close()
    w.quiet(.1)
    w.stop()
    w.until(lambda: not w.lib.card_open())
    w.start()
    w.quiet(.2)
    assert sorted(w.device.log) == [("Torch", True), ("WakeAt", 1798804800)], w.device.log


def test_no_bus(w):
    os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = "unix:path=/nowhere"
    w.lib.torch_set(True)
    w.play(RING)
    w.until(lambda: w.heard() > RATE // 20, .3)
    w.stop()
    w.until(lambda: not w.lib.card_open())


def test_idle(w):
    """The thread sleeps while there's nothing to do."""
    w.start()
    w.play(MESSAGE)
    w.until(lambda: w.heard() > 100)
    w.silent()
    w.quiet(.2)
    other = [t for t in os.listdir("/proc/self/task") if int(t) != os.getpid()]
    counts = lambda: [Path(f"/proc/self/task/{t}/status").read_text().split("ctxt_switches:")[1:] for t in other]
    before = counts()
    time.sleep(1)
    assert other and counts() == before


def test_alsa(w):
    """ALSA's own library and its configuration, with a file in place of the card."""
    w.start()
    w.set(ring_volume=50, message_tone=4, alarm_tone=2, alarm_volume=30)
    file = w.temp / "heard.raw"
    read = lambda: list(memoryview(file.read_bytes()).cast("h"))
    w.play(MESSAGE)
    frames = w.lib.tone_ms(1, 4) * RATE // 1000
    w.until(lambda: w.device.last("AudioRoute") == ("off",))
    same(read(), w.expected(MESSAGE, 4, 50, frames))
    file.unlink()
    w.play(ALARM)
    w.until(lambda: file.exists() and file.stat().st_size > RATE)
    begun = now()
    w.stop()
    w.until(lambda: w.device.count("AudioRoute") == 4)
    assert now() - begun < 50
    size = file.stat().st_size
    w.quiet(.2)
    assert file.stat().st_size == size
    same(read(), w.expected(ALARM, 2, 30, size // 2))
    # No such device
    (w.temp / "asound.conf").write_text("")
    w.play(ALARM)
    w.until(lambda: w.device.last("Vibrate") == BUZZ[ALARM])


def build(temp, name, *extra):
    so = temp / f"{name}.so"
    subprocess.run(["cc", *CFLAGS, "-fPIC", "-shared", f"-I{REPO / 'native'}", *SOURCES, *extra, "-pthread", "-lm",
                    "-lsystemd", "-o", so], check=True)
    return so


def child(test, temp, so, address, daemon):
    lib = c.CDLL(str(so))
    lib.torch_set.argtypes = [c.c_bool]
    world = World(temp, lib, address)
    world.daemon = daemon
    try:
        test(world)
    except BaseException:
        traceback.print_exc()
        print(world.device and world.device.log, flush=True)
        os._exit(1)
    if world.device:
        assert not world.device.errors, world.device.errors
    os._exit(0)


def main():
    # The code is loaded into this process, so the sanitizer has to come first.
    if "libasan" not in os.environ.get("LD_PRELOAD", ""):
        asan = subprocess.check_output(["cc", "-print-file-name=libasan.so"], text=True).strip()
        os.execve(sys.executable, [sys.executable, "-B", *sys.argv],
                  dict(os.environ, LD_PRELOAD=asan, ASAN_OPTIONS="detect_leaks=0"))
    del os.environ["LD_PRELOAD"]
    os.environ.pop("STATE_DIRECTORY", None)
    tests = {name[5:]: value for name, value in globals().items() if name.startswith("test_")}
    with tempfile.TemporaryDirectory(prefix="openflip-alert-") as scratch:
        temp = Path(scratch)
        card, alsa = build(temp, "card", REPO / "tests/sound-card.c"), build(temp, "alsa", "-lasound")
        phone["configure"](temp, policy=False)
        address = os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = f"unix:path={temp}/bus"
        os.environ["ALSA_CONFIG_PATH"] = str(temp / "asound.conf")
        for name in sys.argv[1:] or tests:
            (temp / "asound.conf").write_text('pcm.ring { type file slave.pcm { type null } format "raw" '
                                              f'file "{temp}/heard.raw" }}\n')
            daemon = subprocess.Popen(["dbus-daemon", "--nofork", f"--config-file={temp}/bus.conf", "--print-address=1"],
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            daemon.stdout.readline()
            begun = time.monotonic()
            pid = os.fork()
            if not pid:
                child(tests[name], temp, alsa if name == "alsa" else card, address, daemon.pid)
            failed = os.waitpid(pid, 0)[1]
            daemon.terminate()
            daemon.wait()
            if failed:
                sys.exit(f"{name} failed")
            print(f"{name} ok, {time.monotonic() - begun:.1f} s", flush=True)
    print("OPENFLIP_PLATFORM_ALERT_OK")


if __name__ == "__main__":
    main()
