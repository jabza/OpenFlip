"""The phone service and the shell's side of phone.h against a simulated ModemManager.

Runs on the PC on a private bus: /usr/bin/python3.12 -B tests/phone-modem.py [NAME...]
Needs cc, libsystemd-dev, libsqlite3-dev, dbus-daemon and Python's dbus and gi. As
root, the service gets its own user as on the phone and the bus policy is tested too.
Nothing here touches the host's system bus or a radio.
"""
import ctypes as c
import os
from pathlib import Path
import pwd
import shutil
import signal
import sqlite3
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET

import dbus
import dbus.lowlevel as wire
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

REPO = Path(__file__).resolve().parents[1]
SERVICE = [REPO / f"native/phone/{name}.c" for name in
           ("status", "calls", "texts", "store", "data", "device", "records", "match", "provider")]
LINK = [REPO / f"native/phone/{name}.c" for name in ("link", "records", "match")]
# Settings are the shell's. Its clock only pretends here.
SHELL = [REPO / f"native/{name}.c" for name in ("cellular", "settings", "files", "platform-fake")]
PHONE, PHONE_PATH = "org.openflip.Phone1", "/org/openflip/Phone1"
DEVICE, DEVICE_PATH = "org.openflip.Device1", "/org/openflip/Device1"
MM, ROOT = "org.freedesktop.ModemManager1", "/org/freedesktop/ModemManager1"
MODEM, CELL = MM + ".Modem", MM + ".Modem.Modem3gpp"
VOICE, MESSAGING = MODEM + ".Voice", MODEM + ".Messaging"
PROPS = "org.freedesktop.DBus.Properties"
# The bus only knows accounts that exist. These two stand in for openflip-phone and
# for any other account on the phone.
SERVICE_UID = pwd.getpwnam("nobody").pw_uid if os.getuid() == 0 else os.getuid()
OTHER_UID = pwd.getpwnam("daemon").pw_uid
CFLAGS = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-fsanitize=address,undefined",
          "-fno-sanitize-recover=undefined"]
DBusGMainLoop(set_as_default=True)
context = GLib.MainContext.default()

# phone.h
ABSENT, DISABLED, TRANSITION, LOCKED, ENABLED, FAILED = range(6)
SIM_ABSENT, SIM_LOCKED, SIM_READY, SIM_BLOCKED = range(4)
DATA_OFF, DATA_CONNECTING, DATA_ON, DATA_FAILED = range(4)
DIALLING, ALERTING, INCOMING, WAITING, ACTIVE, HELD, ENDED = range(7)
NORMAL, BUSY, REFUSED, NO_SERVICE, ERROR = range(5)
OUT, IN, MISSED, DECLINED = range(4)
RECEIVED, SENDING, SENT, DELIVERED, NOT_SENT = range(5)
SMS_ARRIVED, CALL_MISSED, SMS_NOT_SENT = range(3)


WAIT = 2500  # ms until the first new attempt to connect
PROVIDERS = """<?xml version="1.0"?>
<serviceproviders format="2.0"><country code="xx"><provider><name>One &amp; only</name>
<gsm>
	<network-id mcc="001" mnc="02"/>
	<apn value="other.example">
		<usage type="internet"/>
	</apn>
</gsm></provider><provider><gsm>
	<network-id mcc="001" mnc="01"/>
	<network-id mcc="001" mnc="03"/>
	<apn value="mms.example">
		<usage type="mms"/>
	</apn>
	<apn value="one.example">
		<plan type="postpaid"/>
		<usage type="internet"/>
		<username>guest</username>
		<password>a&amp;b</password>
	</apn>
	<apn value="two.example">
		<usage type="internet"/>
	</apn>
</gsm></provider></country></serviceproviders>
"""


class Struct(c.Structure):
    def __getattribute__(self, name):
        value = super().__getattribute__(name)
        return value.decode() if isinstance(value, bytes) else value


class Status(Struct):
    _fields_ = [("known", c.c_bool), ("radio", c.c_bool), ("modem", c.c_int), ("sim", c.c_int),
                ("registration", c.c_int), ("signal", c.c_int), ("tries", c.c_int), ("data", c.c_int),
                ("country", c.c_int), ("operator_name", c.c_char * 32)]


class Apn(Struct):
    _fields_ = [("name", c.c_char * 101), ("user", c.c_char * 65), ("password", c.c_char * 65),
                ("roaming", c.c_bool)]


class Time(Struct):
    _fields_ = [("wall", c.c_int64), ("age", c.c_int64), ("offset", c.c_int)]


class Call(Struct):
    _fields_ = [("id", c.c_uint), ("state", c.c_int), ("end", c.c_int), ("since", c.c_int64),
                ("number", c.c_char * 32), ("name", c.c_char * 64)]


class Audio(Struct):
    _fields_ = [("route", c.c_int), ("muted", c.c_bool)]


class Contact(Struct):
    _fields_ = [("id", c.c_int64), ("name", c.c_char * 64), ("number", c.c_char * 32)]


class Conversation(Struct):
    _fields_ = [("number", c.c_char * 32), ("name", c.c_char * 64), ("text", c.c_char * 80),
                ("when", c.c_int64), ("unread", c.c_int), ("draft", c.c_bool), ("mine", c.c_bool),
                ("failed", c.c_bool)]


class Sms(Struct):
    _fields_ = [("id", c.c_int64), ("when", c.c_int64), ("state", c.c_int), ("text", c.c_char * 1600)]


class Record(Struct):
    _fields_ = [("id", c.c_int64), ("when", c.c_int64), ("kind", c.c_int), ("seconds", c.c_int),
                ("seen", c.c_bool), ("number", c.c_char * 32), ("name", c.c_char * 64)]


class Event(Struct):
    _fields_ = [("kind", c.c_int), ("number", c.c_char * 32), ("name", c.c_char * 64), ("text", c.c_char * 80)]


class Pollfd(c.Structure):
    _fields_ = [("fd", c.c_int), ("events", c.c_short), ("revents", c.c_short)]


class Refusal(Exception):
    """What a simulated method answers instead of a result."""


def u(value): return dbus.UInt32(value)
def i(value): return dbus.Int32(value)
def b(value): return dbus.Boolean(value)
def o(value): return dbus.ObjectPath(value)


class Peer:
    """A name on the bus whose methods are the functions called on_NAME."""
    def __init__(self, address, name):
        self.bus = dbus.bus.BusConnection(address)
        self.bus.set_exit_on_disconnect(False)
        self.log = []           # Every command in order, with its arguments.
        self.errors = []        # Calls this peer doesn't know. There should be none.
        self.hold = set()       # Commands that wait for release() before they happen.
        self.fail = {}          # Command: name of the error it gives.
        self.waiting = []
        self.bus.add_message_filter(self.receive)
        self.bus.request_name(name)

    def receive(self, _, message):
        if message.get_type() != wire.MESSAGE_TYPE_METHOD_CALL:
            return wire.HANDLER_RESULT_NOT_YET_HANDLED
        member = message.get_member()
        args = message.get_args_list()
        reading = message.get_interface() in (PROPS, "org.freedesktop.DBus.Introspectable")
        if not reading:
            self.log.append((member, *(dict(a) if isinstance(a, dict) else a for a in args)))
        if member in self.hold:
            self.waiting.append(message)
        else:
            self.carry_out(message)
        return wire.HANDLER_RESULT_HANDLED

    def carry_out(self, message):
        member, args = message.get_member(), message.get_args_list()
        handler = getattr(self, "on_" + member, None)
        try:
            if not handler:
                self.errors.append((message.get_path(), member, args))
                raise Refusal("org.freedesktop.DBus.Error.UnknownMethod")
            if member in self.fail:
                getattr(self, "before_failed_" + member, lambda path: None)(message.get_path())
                raise Refusal(self.fail[member])
            result = handler(message.get_path(), *args)
            reply = wire.MethodReturnMessage(message)
            if result:
                reply.append(*result[1:], signature=result[0])
        except Refusal as refusal:
            reply = wire.ErrorMessage(message, str(refusal), "")
        if not message.get_no_reply():
            self.bus.send_message(reply)

    def release(self, member):
        self.hold.discard(member)
        for message in [m for m in self.waiting if m.get_member() == member]:
            self.waiting.remove(message)
            self.carry_out(message)

    def emit(self, path, interface, member, signature, *args):
        message = wire.SignalMessage(path, interface, member)
        message.append(*args, signature=signature)
        self.bus.send_message(message)

    def count(self, member): return sum(entry[0] == member for entry in self.log)

    def close(self):
        assert not self.errors, self.errors
        self.bus.close()


class Modem(Peer):
    """ModemManager 1.24 with one QMI modem, as far as the service can tell."""
    def __init__(self, address, *, number=0, network=1, state=3, power=3, sim=True, lock=1, tries=3,
                 emergency=(), calls=(), texts=()):
        self.node = f"{ROOT}/Modem/{number}"
        self.card = f"{ROOT}/SIM/0"
        self.present = True
        self.network = network  # The registration it gets once it's enabled.
        self.pin, self.puk, self.tries = "1234", "12345678", tries
        self.next_call = self.next_text = 0
        up = state >= 7
        self.values = {
            self.node: {
                MODEM: {"State": i(state), "Sim": o(self.card if sim else "/"), "UnlockRequired": u(lock),
                        "SignalQuality": dbus.Struct((u(70), b(True))), "PowerState": u(power),
                        "UnlockRetries": dbus.Dictionary({u(2): u(tries), u(4): u(10)}, signature="uu")},
                CELL: {"RegistrationState": u(network if up else 0), "OperatorName": "Tele Demo" if up else "",
                       "OperatorCode": "23415" if up else ""},
                VOICE: {"Calls": dbus.Array([], signature="o")},
                MESSAGING: {"Messages": dbus.Array([], signature="o")}},
            self.card: {MM + ".Sim": {"EmergencyNumbers": dbus.Array(emergency, signature="s"),
                                      "OperatorIdentifier": "00101"}}}
        for call in calls:
            self.add_call(*call, quiet=True)
        for text in texts:
            self.add_text(*text, quiet=True)
        super().__init__(address, MM)

    # Reading

    def on_Introspect(self, path):
        assert path == ROOT + "/Modem", path
        child = f"<node name='{self.node.rsplit('/', 1)[1]}'/>" if self.present else ""
        return "s", f"<node>{child}</node>"

    def entry(self, path, interface):
        if path not in self.values or (path == self.node and not self.present):
            raise Refusal("org.freedesktop.DBus.Error.UnknownObject")
        return self.values[path][interface]

    def on_Get(self, path, interface, name): return "v", self.entry(path, interface)[name]
    def on_GetAll(self, path, interface): return "a{sv}", dbus.Dictionary(self.entry(path, interface), signature="sv")

    def change(self, path, interface, **values):
        self.values[path][interface].update(values)
        self.emit(path, PROPS, "PropertiesChanged", "sa{sv}as", interface,
                  dbus.Dictionary(values, signature="sv"), dbus.Array([], signature="s"))

    def state(self, state):
        up = state >= 7
        self.change(self.node, CELL, RegistrationState=u(self.network if up else 0),
                    OperatorName="Tele Demo" if up else "", OperatorCode="23415" if up else "")
        self.change(self.node, MODEM, State=i(state))

    def register(self, network):
        self.network = network
        self.change(self.node, CELL, RegistrationState=u(network))

    def topology(self, present):
        self.present = present
        manager = "org.freedesktop.DBus.ObjectManager"
        if present:
            self.emit(ROOT, manager, "InterfacesAdded", "oa{sa{sv}}", self.node,
                      dbus.Dictionary({MODEM: dbus.Dictionary({}, signature="sv")}, signature="sa{sv}"))
        else:
            self.emit(ROOT, manager, "InterfacesRemoved", "oas", self.node, [MODEM])

    # Modem and SIM

    def on_Enable(self, path, on):
        assert on and self.values[self.node][MODEM]["State"] == 3
        self.values[self.node][MODEM]["PowerState"] = u(3)
        self.state(8 if self.network in (1, 5) else 7)

    def on_SetPowerState(self, path, power):
        self.change(self.node, MODEM, PowerState=u(power))
        if power == 2 and self.values[self.node][MODEM]["State"] > 3:
            self.state(3)

    def left(self, lock, tries):
        self.change(self.node, MODEM, UnlockRetries=dbus.Dictionary({u(lock): u(tries)}, signature="uu"))

    def on_SendPin(self, path, pin):
        assert path == self.card and self.values[self.node][MODEM]["UnlockRequired"] == 2
        if pin == self.pin:
            self.change(self.node, MODEM, UnlockRequired=u(1))
            self.state(3)
            return
        self.tries -= 1
        self.left(2, self.tries)
        if not self.tries:
            self.change(self.node, MODEM, UnlockRequired=u(4))
            self.left(4, 10)
        raise Refusal(MM + ".Error.MobileEquipment.IncorrectPassword")

    def on_SendPuk(self, path, puk, pin):
        assert path == self.card and self.values[self.node][MODEM]["UnlockRequired"] == 4
        if puk != self.puk:
            self.left(4, 9)
            raise Refusal(MM + ".Error.MobileEquipment.IncorrectPassword")
        self.pin = pin
        self.change(self.node, MODEM, UnlockRequired=u(1))
        self.state(3)

    # Calls

    def add_call(self, state, direction, number, *, quiet=False):
        self.next_call += 1
        path = f"{ROOT}/Call/{self.next_call}"
        self.values[path] = {MM + ".Call": {"State": i(state), "StateReason": i(0), "Direction": i(direction),
                                            "Number": number}}
        calls = self.values[self.node][VOICE]["Calls"]
        calls.append(o(path))
        if not quiet:
            self.emit(self.node, VOICE, "CallAdded", "o", path)
        return path

    def ring(self, number="07700900123", waiting=False): return self.add_call(6 if waiting else 3, 1, number)

    def call(self, path, state, reason=0):
        call = self.values[path][MM + ".Call"]
        old, call["State"], call["StateReason"] = call["State"], i(state), i(reason)
        self.emit(path, MM + ".Call", "StateChanged", "iiu", old, state, reason)

    def calls(self): return {p: int(v[MM + ".Call"]["State"]) for p, v in self.values.items() if "/Call/" in p}

    def on_CreateCall(self, path, properties): return "o", self.add_call(0, 2, properties["number"])

    def on_DeleteCall(self, path, call):
        self.values[self.node][VOICE]["Calls"].remove(call)
        del self.values[call]

    def on_Start(self, path): self.call(path, 1, 1)
    def before_failed_Start(self, path): self.call(path, 7, 6)
    def on_Accept(self, path): self.call(path, 4, 3)
    def on_Hangup(self, path): self.call(path, 7, 4)
    def on_SendDtmf(self, path, tone): assert self.calls()[path] == 4

    def on_HoldAndAccept(self, path):
        for call, state in self.calls().items():
            if state in (4, 5, 6):
                self.call(call, 5 if state == 4 else 4)

    # Texts

    def add_text(self, number, text, stamp="2027-01-01T12:00:00+00", *, state=3, kind=1, reference=0,
                 delivery=0, quiet=False):
        path = f"{ROOT}/SMS/{self.next_text}"
        self.next_text += 1
        self.values[path] = {MM + ".Sms": {
            "State": u(state), "PduType": u(kind), "Number": number, "Text": text, "Timestamp": stamp,
            "MessageReference": u(reference), "DeliveryState": u(delivery)}}
        self.values[self.node][MESSAGING]["Messages"].append(o(path))
        if not quiet:
            self.emit(self.node, MESSAGING, "Added", "ob", path, True)
        return path

    def texts(self): return [p for p in self.values if "/SMS/" in p]

    def on_Create(self, path, properties):
        text = self.add_text(properties["number"], properties["text"], "", state=0, kind=2)
        return "o", text

    def on_Delete(self, path, text):
        self.values[self.node][MESSAGING]["Messages"].remove(text)
        del self.values[text]

    def on_Send(self, path): self.change(path, MM + ".Sms", State=u(5), MessageReference=u(40 + self.next_text))

    # Data and time

    def on_Connect(self, path, properties):
        bearer = f"{ROOT}/Bearer/{self.count('Connect')}"
        self.values[bearer] = {MM + ".Bearer": {
            "Interface": "rmnet0", "Connected": b(True), "Ip4Config": dbus.Dictionary({
                "method": u(2), "address": "10.1.2.3", "prefix": u(30), "gateway": "10.1.2.1",
                "dns1": "10.9.9.9", "dns2": "10.9.9.8", "mtu": u(1430)}, signature="sv")}}
        return "o", bearer

    def on_Disconnect(self, path, bearer): assert bearer == "/"
    def on_GetNetworkTime(self, path): return "s", "2027-01-01T10:30:00+05:30"


class Device(Peer):
    """The system service. Counts who holds off standby."""
    def __init__(self, address):
        self.pipes = []
        super().__init__(address, DEVICE)

    def on_Radio(self, path, name, on): assert name == "cellular" or (name, on) == ("flight", False)
    def on_CallAudio(self, path, route): pass
    def on_MicMute(self, path, on): pass

    def on_Inhibit(self, path, why):
        ours, theirs = os.pipe2(os.O_CLOEXEC | os.O_NONBLOCK)
        self.pipes.append(ours)
        fd = dbus.types.UnixFd(theirs)
        os.close(theirs)
        return "h", fd

    def awake(self):
        """Is the other end of any pipe still open?"""
        held = 0
        for fd in self.pipes:
            try:
                os.read(fd, 1)
            except BlockingIOError:
                held += 1
        return held

    def heard(self, member): return [entry[1:] for entry in self.log if entry[0] == member]
    def last(self, member): return (self.heard(member) or [None])[-1]

    def changed(self, **values):
        self.emit(DEVICE_PATH, DEVICE, "Changed", "a{sv}", dbus.Dictionary(
            {name: i(value) for name, value in values.items()}, signature="sv"))


class Recorder(Peer):
    """In place of the phone service, to see all that the shell asks of it."""
    def __init__(self, address, *, radio, data):
        self.radio, self.data = radio, data
        super().__init__(address, PHONE)

    def on_GetStatus(self, path): return "biiii", True, ENABLED, SIM_READY, 1, 70
    def on_GetDetail(self, path): return "bbiissi", self.radio, False, -1, self.data, "Tele Demo", " 112 ", 234
    def on_GetCalls(self, path): return "a(uiixs)ib", dbus.Array([], signature="(uiixs)"), 0, False
    def on_GetTime(self, path): return "xi", 1798779600000, 330


class World:
    """A private bus with the service, the shell's link and both simulated peers on it."""
    def __init__(self, temp, lib):
        self.temp, self.lib, self.state = temp, lib, temp / "state"
        shutil.rmtree(self.state, ignore_errors=True)
        self.state.mkdir(mode=0o750)
        if os.getuid() == 0:
            os.chown(self.state, SERVICE_UID, SERVICE_UID)
        self.address = f"unix:path={temp}/bus"
        self.daemon = subprocess.Popen(["dbus-daemon", "--nofork", f"--config-file={temp}/bus.conf",
                                        "--print-address=1"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        assert self.daemon.stdout.readline().decode().startswith(self.address)
        os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = self.address
        self.client = dbus.bus.BusConnection(self.address)
        self.modem = self.device = self.service = None
        self.events = []
        self.follow = False     # Whether the shell's Settings run too.
        self.changes = 0        # How often the screens would have drawn.
        lib.phone_open()

    def close(self):
        self.lib.phone_close()
        for peer in (self.modem, self.device):
            if peer:
                peer.close()
        self.client.close()
        self.daemon.terminate()
        self.daemon.wait()
        self.daemon.stdout.close()
        # Without a bus the service ends. It gives another number if it leaked.
        assert not self.service or self.service.wait(timeout=10) == 1

    def start(self, *, wait=True):
        drop = ["setpriv", f"--reuid={SERVICE_UID}", f"--regid={SERVICE_UID}", "--clear-groups",
                "--inh-caps=-all", "--bounding-set=-all", "--no-new-privs"] if os.getuid() == 0 else []
        self.service = subprocess.Popen([*drop, self.temp / "openflip-phone"],
                                        env=dict(os.environ, STATE_DIRECTORY=str(self.state), ASAN_OPTIONS="exitcode=99"))
        if wait:
            self.until(lambda: self.status().known)

    def stop(self, how=signal.SIGTERM):
        if self.service:
            assert self.service.poll() is None, "The phone service ended by itself"
            self.service.send_signal(how)
            self.service.wait()
        self.service = None

    def setting(self, **values):
        """What the owner chose before, as if the service had saved it."""
        self.start()
        for name, value in values.items():
            self.ask(name.capitalize(), "b", value)
        self.stop()
        if self.device:
            self.device.log.clear()

    def begin(self, *, radio=True, **modem):
        """A phone that's on, with a modem that has found its network."""
        self.device = Device(self.address)
        if radio:
            self.setting(radio=True)
        self.modem = Modem(self.address, **modem)
        self.start()
        if radio and modem.get("lock", 1) == 1 and modem.get("sim", True):
            self.until(lambda: self.status().registration > 0)
            self.quiet()

    def pump(self):
        while context.iteration(False):
            pass
        self.changes += self.lib.phone_update(int(time.monotonic() * 1000))
        if self.follow:
            self.lib.cellular_tick(int(time.monotonic() * 1000))
        event = Event()
        while self.lib.phone_event(c.byref(event)):
            self.events.append((event.kind, event.number, event.name, event.text))

    def until(self, condition, seconds=5):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            assert not self.service or self.service.poll() is None, "The phone service ended by itself"
            self.pump()
            if condition():
                return
            peer = Pollfd()
            wait = self.lib.phone_wait(c.byref(peer), 5, int(time.monotonic() * 1000))
            time.sleep(min(wait, 5) / 1000)
        raise AssertionError("Nothing happened in time")

    def quiet(self, seconds=.15):
        """Time in which something wrong could happen."""
        end = time.monotonic() + seconds
        self.until(lambda: time.monotonic() > end)

    def describe(self):
        status = self.status()
        return str(({n: getattr(status, n) for n, _ in Status._fields_}, self.calls(), self.history(),
                    self.events, self.modem and (self.modem.log, self.modem.calls(), self.modem.texts()),
                    self.device and self.device.log))

    def ask(self, member, signature="", *args):
        return self.client.call_blocking(PHONE, PHONE_PATH, PHONE, member, signature, args, timeout=3)

    def refused(self, name, member, signature="", *args):
        try:
            self.ask(member, signature, *args)
        except dbus.DBusException as error:
            assert error.get_dbus_name().endswith(name), error
        else:
            raise AssertionError(f"{member}{args} was accepted")

    def status(self):
        status = Status()
        self.lib.phone_status(c.byref(status))
        return status

    def calls(self):
        calls = (Call * 2)()
        return [(x.state, x.end, x.number, x.name) for x in calls[:self.lib.phone_calls(calls)]]

    def first(self):
        calls = (Call * 2)(Call(state=-1))
        self.lib.phone_calls(calls)
        return calls[0]

    # The first or latest of each, also while there's none yet.
    def call(self): return (self.calls() or [(None,) * 4])[0]
    def record(self): return (self.history() or [None])[0]
    def event(self): return (self.events or [(None, None, None, "")])[-1]

    def history(self):
        records = (Record * 20)()
        return [(x.kind, x.number, x.seconds) for x in records[:self.lib.phone_records(0, records, 20)]]

    def texts(self, number):
        texts = []
        for back in range(self.lib.phone_sms_count(number.encode())):
            text = Sms()
            assert self.lib.phone_sms(number.encode(), back, c.byref(text))
            texts.append((text.state, text.text))
        return texts

    def conversations(self):
        found = (Conversation * 20)()
        return list(found[:self.lib.phone_conversations(0, found, 20)])

    def dial(self, number="0123456"):
        """Dials and waits until the modem does too. Returns its call."""
        before = self.modem.count("Start")
        assert self.lib.phone_dial(number.encode())
        self.until(lambda: self.modem.count("Start") > before)
        self.until(lambda: self.calls() and self.calls()[0][0] == DIALLING)
        return list(self.modem.calls())[-1]


def test_silent_until_asked(w):
    """A new phone has its radio off: the modem is silenced and nothing can be sent."""
    w.device = Device(w.address)
    w.modem = Modem(w.address, state=8)
    w.start()
    w.until(lambda: w.status().modem == DISABLED)
    w.until(lambda: ("cellular", False) in w.device.heard("Radio"))
    assert not w.status().radio and w.modem.log == [("SetPowerState", 2)]
    assert not w.lib.phone_dial(b"0123456") and not w.lib.phone_sms_send(b"0123456", b"Hello")
    w.refused("RadioOff", "Dial", "s", "0123456")
    w.refused("RadioOff", "SendText", "ss", "0123456", "Hello")
    w.refused("InvalidArgs", "Dial", "s", "*100#")
    w.quiet()
    assert w.modem.log == [("SetPowerState", 2)] and not w.history() and not w.conversations()


def test_radio(w):
    """Starts the modem's processor, enables the modem once, and undoes both."""
    w.device = Device(w.address)
    w.start()
    w.lib.phone_radio(True)
    w.until(lambda: w.status().radio and w.device.last("Radio") == ("cellular", True))
    w.modem = Modem(w.address, power=2)
    w.until(lambda: w.status().registration == 1 and w.status().operator_name == "Tele Demo")
    assert w.status().country == 234
    w.quiet()
    assert w.modem.log == [("Enable", True), ("GetNetworkTime",)] and w.status().signal == 70
    w.stop()
    w.start()
    w.until(lambda: w.status().registration == 1)
    assert w.status().radio and w.modem.count("Enable") == 1
    call = w.dial()
    w.modem.call(call, 4)
    w.modem.hold.add("SetPowerState")
    w.lib.phone_radio(False)
    w.until(lambda: w.modem.waiting)
    w.quiet()
    assert w.device.last("Radio") == ("cellular", True), "The modem couldn't say goodbye"
    w.modem.release("SetPowerState")
    w.until(lambda: w.device.last("Radio") == ("cellular", False))
    assert w.modem.count("Hangup") == w.modem.count("SetPowerState") == 1
    w.until(lambda: w.history() == [(OUT, "0123456", 0)] and w.status().modem == DISABLED)
    # A modem that refuses isn't asked again and again.
    w.modem.fail["Enable"] = MM + ".Error.Core.Failed"
    w.lib.phone_radio(True)
    w.until(lambda: w.modem.count("Enable") == 2)
    w.modem.change(w.modem.node, MODEM, SignalQuality=dbus.Struct((u(1), b(False))))
    w.quiet()
    assert w.modem.count("Enable") == 2


def test_outgoing(w):
    w.begin()
    w.lib.phone_contact_save(c.byref(Contact(0, "Zoë".encode(), b"+44 7700 900123")))
    w.until(lambda: w.lib.phone_contact_count(b"963") == 1)
    w.modem.hold.add("Start")
    assert w.lib.phone_dial(b"07700 900-123")
    w.until(lambda: w.calls() == [(DIALLING, NORMAL, "07700900123", "Zoë")] and w.modem.waiting)
    assert ("CreateCall", {"number": "07700900123"}) in w.modem.log
    w.until(lambda: w.device.last("CallAudio") == ("earpiece",) and w.device.awake() == 1)
    w.refused("Busy", "Dial", "s", "0999")
    w.modem.release("Start")
    call = list(w.modem.calls())[0]
    w.modem.call(call, 2)
    w.until(lambda: w.first().state == ALERTING)
    w.modem.call(call, 4)
    w.until(lambda: w.first().state == ACTIVE and abs(time.monotonic() * 1000 - w.first().since) < 500)
    w.modem.hold.add("SendDtmf")
    for key in b"1*#":
        w.lib.phone_tone(c.c_char(key))
    w.quiet()
    assert w.modem.count("SendDtmf") == 1, "ModemManager would lose the second tone"
    w.modem.release("SendDtmf")
    w.until(lambda: w.modem.count("SendDtmf") == 3)
    assert [x for x in w.modem.log if x[0] == "SendDtmf"] == [("SendDtmf", k) for k in "1*#"]
    w.lib.phone_mute(True)
    w.lib.phone_speaker(True)
    w.until(lambda: w.lib.phone_audio().muted and w.lib.phone_audio().route == 1)
    assert not w.history()
    w.quiet(1.1)
    w.lib.phone_hang_up(w.first().id)
    w.until(lambda: w.calls() == [(ENDED, NORMAL, "07700900123", "Zoë")])
    w.until(lambda: w.history() == [(OUT, "07700900123", 1)] and not w.modem.calls())
    w.until(lambda: not w.device.awake())
    assert w.device.heard("CallAudio") == [("off",), ("earpiece",), ("speaker",), ("off",)]
    assert w.device.heard("MicMute")[-2:] == [(True,), (False,)]
    assert w.lib.phone_audio().route == 0 and not w.lib.phone_audio().muted
    w.until(lambda: not w.calls(), 2.5)
    assert w.lib.phone_missed() == 0 and not w.events


def test_sound_lost(w):
    """The modem's processor restarts during a call, and the device loses the sound."""
    w.begin()
    call = w.dial()
    w.modem.call(call, 4)
    w.until(lambda: w.device.last("CallAudio") == ("earpiece",))
    w.device.changed(call_audio=1, volume_call=60)
    w.device.changed(headset=1)
    w.quiet()
    assert w.device.heard("CallAudio") == [("off",), ("earpiece",)]
    w.device.changed(call_audio=-1)
    w.until(lambda: w.device.heard("CallAudio")[2:] == [("earpiece",)])
    # A device that keeps failing isn't asked without end.
    for _ in range(20):
        w.device.changed(call_audio=0)
        w.quiet(.01)
    w.quiet()
    assert 3 < w.device.count("CallAudio") <= 10
    w.modem.call(call, 7)
    w.until(lambda: w.device.last("CallAudio") == ("off",))
    heard = w.device.count("CallAudio")
    w.device.changed(call_audio=0)
    w.quiet()
    assert w.device.count("CallAudio") == heard


def test_ends(w):
    """Why a call didn't work, as far as ModemManager says it."""
    w.begin()
    for alerting, reason, end in ((False, 5, BUSY), (True, 5, REFUSED), (True, 6, ERROR), (True, 0, NORMAL)):
        call = w.dial()
        if alerting:
            w.modem.call(call, 2)
        w.modem.call(call, 7, reason)
        w.until(lambda: w.call()[:2] == (ENDED, end))
        w.until(lambda: not w.calls(), 3)
    w.modem.fail["Start"] = MM + ".Error.Core.Failed"
    assert w.lib.phone_dial(b"0123456")
    w.until(lambda: w.call()[:2] == (ENDED, ERROR))
    w.modem.register(2)
    w.until(lambda: w.status().registration == 2 and not w.calls(), 3)
    assert w.lib.phone_dial(b"0123456")
    w.until(lambda: w.call()[:2] == (ENDED, NO_SERVICE))
    w.until(lambda: len(w.history()) == 6 and not w.modem.calls())


def test_hang_up_early(w):
    """The modem has no number for the call yet. Hanging up waits for it."""
    w.begin()
    w.modem.hold |= {"CreateCall", "Start"}
    assert w.lib.phone_dial(b"0123456")
    w.until(lambda: w.modem.waiting)
    w.lib.phone_hang_up(0)
    w.quiet()
    w.modem.release("CreateCall")
    w.until(lambda: w.history() and not w.modem.calls())
    assert not w.modem.count("Start")
    assert w.lib.phone_dial(b"0123457")
    w.until(lambda: w.modem.waiting)
    w.lib.phone_hang_up(0)
    w.quiet()
    assert not w.modem.count("Hangup")
    w.modem.release("Start")
    w.until(lambda: len(w.history()) == 2 and not w.modem.calls())
    assert w.modem.count("Hangup") == 1
    # One that the service has only just heard of.
    w.modem.hold.add("GetAll")
    w.modem.ring()
    w.until(lambda: w.modem.waiting)
    w.lib.phone_hang_up(0)
    w.quiet()
    w.modem.release("GetAll")
    w.until(lambda: w.record() == (DECLINED, "07700900123", 0) and not w.modem.calls())


def test_incoming(w):
    w.begin()
    w.lib.phone_contact_save(c.byref(Contact(0, b"Ann", b"07700900123")))
    call = w.modem.ring("+447700900123")
    w.until(lambda: w.calls() == [(INCOMING, NORMAL, "+447700900123", "Ann")] and w.device.awake())
    w.modem.call(call, 7)
    w.until(lambda: w.history() == [(MISSED, "+447700900123", 0)] and w.lib.phone_missed() == 1)
    w.until(lambda: w.events == [(CALL_MISSED, "+447700900123", "Ann", "")] and not w.device.awake())
    assert w.device.heard("CallAudio") == [("off",)]
    w.lib.phone_records_seen(c.c_int64(0))
    w.until(lambda: w.lib.phone_missed() == 0)
    # Declined. The network didn't say who it was.
    w.modem.ring("")
    w.until(lambda: w.call()[0] == INCOMING)
    w.lib.phone_hang_up(w.first().id)
    w.until(lambda: w.record() == (DECLINED, "", 0))
    assert w.modem.count("Hangup") == 1 and len(w.events) == 1
    # Answered, and ended by the other side.
    call = w.modem.ring()
    w.until(lambda: w.call()[0] == INCOMING)
    w.lib.phone_answer(w.first().id)
    w.until(lambda: w.call()[0] == ACTIVE and w.device.last("CallAudio") == ("earpiece",))
    w.modem.call(call, 7)
    w.until(lambda: w.record() == (IN, "07700900123", 0) and not w.modem.calls())
    assert w.modem.count("Accept") == 1 and w.lib.phone_record_count() == 3


def test_two_calls(w):
    w.begin()
    first = w.modem.ring("0111")
    w.until(lambda: w.calls())
    w.lib.phone_answer(w.first().id)
    w.until(lambda: w.first().state == ACTIVE)
    second = w.modem.ring("0222", waiting=True)
    w.until(lambda: w.calls() == [(WAITING, 0, "0222", ""), (ACTIVE, 0, "0111", "")])
    # A third one is turned away but not forgotten.
    w.modem.ring("0333", waiting=True)
    w.until(lambda: w.history() == [(MISSED, "0333", 0)] and w.event()[:2] == (CALL_MISSED, "0333"))
    assert len(w.calls()) == 2 and w.modem.count("Hangup") == 1
    w.lib.phone_answer(w.first().id)
    w.until(lambda: w.calls() == [(ACTIVE, 0, "0222", ""), (HELD, 0, "0111", "")])
    w.lib.phone_swap()
    w.until(lambda: w.calls() == [(ACTIVE, 0, "0111", ""), (HELD, 0, "0222", "")])
    w.modem.call(second, 7)
    w.until(lambda: w.calls() == [(ACTIVE, 0, "0111", ""), (ENDED, 0, "0222", "")])
    # A second call of one's own puts the first on hold.
    w.until(lambda: len(w.calls()) == 1, 3)
    assert w.lib.phone_dial(b"0444")
    w.until(lambda: w.calls() == [(DIALLING, 0, "0444", ""), (HELD, 0, "0111", "")])
    assert w.modem.calls()[first] == 5
    w.lib.phone_hang_up(0)
    w.until(lambda: len(w.history()) == 4 and not w.modem.calls())


def test_modem_vanishes(w):
    w.begin()
    call = w.dial()
    w.modem.call(call, 4)
    w.until(lambda: w.first().state == ACTIVE)
    w.modem.topology(False)
    w.until(lambda: w.calls() == [(ENDED, ERROR, "0123456", "")] and w.status().modem == ABSENT)
    w.until(lambda: w.history() == [(OUT, "0123456", 0)] and not w.device.awake())
    # The same with all of ModemManager, while a phone rings and a text leaves.
    w.modem.values.pop(call)
    w.modem.values[w.modem.node][VOICE]["Calls"].clear()
    w.modem.topology(True)
    w.until(lambda: w.status().registration == 1)
    w.modem.ring("0111")
    w.modem.hold.add("Send")
    assert w.lib.phone_sms_send(b"0222", b"On my way")
    w.until(lambda: w.modem.waiting and w.call()[0] == INCOMING)
    w.modem.close()
    w.modem = None
    w.until(lambda: w.status().modem == -1 and w.record() == (MISSED, "0111", 0))
    w.until(lambda: w.texts("0222") == [(NOT_SENT, "On my way")] and not w.device.awake())
    assert sorted(w.events) == [(CALL_MISSED, "0111", "", ""), (SMS_NOT_SENT, "0222", "", "On my way")]


def test_restart_in_call(w):
    """A crash of the service ends neither the call nor its record."""
    w.begin()
    call = w.dial()
    w.modem.call(call, 4)
    w.until(lambda: w.first().state == ACTIVE)
    since = w.first().since
    w.quiet(1)
    w.stop(signal.SIGKILL)
    w.until(lambda: not w.status().known and not w.calls() and not w.device.awake())
    w.start()
    w.until(lambda: w.calls() == [(ACTIVE, 0, "0123456", "")] and w.device.awake() == 1)
    assert w.first().since == since and not w.history() and w.modem.calls() == {call: 4}
    w.lib.phone_hang_up(w.first().id)
    w.until(lambda: w.history() == [(OUT, "0123456", 1)])
    # One rings when the service starts, and one that it knew is gone.
    w.modem.ring("0111")
    w.until(lambda: w.call()[0] == INCOMING)
    w.stop(signal.SIGKILL)
    w.modem.on_DeleteCall(w.modem.node, list(w.modem.calls())[0])
    w.modem.ring("0222")
    w.start()
    w.until(lambda: w.calls() == [(INCOMING, 0, "0222", "")])
    w.until(lambda: w.history() == [(MISSED, "0111", 0), (OUT, "0123456", 1)] and w.lib.phone_missed() == 1)
    assert w.modem.count("Start") == 1
    # Two calls, of which the newer one ends unseen.
    w.lib.phone_answer(w.first().id)
    w.until(lambda: w.first().state == ACTIVE)
    w.modem.ring("0333", waiting=True)
    w.until(lambda: w.first().state == WAITING)
    w.stop(signal.SIGKILL)
    w.modem.on_DeleteCall(w.modem.node, list(w.modem.calls())[1])
    w.start()
    w.until(lambda: w.calls() == [(ACTIVE, 0, "0222", "")] and w.record() == (MISSED, "0333", 0))


def test_emergency_off(w):
    """Radio off and everything asleep. 112 turns it on, and it stays on."""
    w.device = Device(w.address)
    w.start()
    assert w.lib.phone_emergency(b"999") and not w.lib.phone_emergency(b"9999")
    assert w.lib.phone_dial(b"112")
    w.until(lambda: w.device.last("Radio") == ("cellular", True) and w.call()[0] == DIALLING)
    # In flight mode the device would only remember the second request.
    assert w.device.heard("Radio")[-2:] == [("flight", False), ("cellular", True)]
    w.quiet()
    w.modem = Modem(w.address, power=2)
    w.until(lambda: w.modem.calls())
    w.until(lambda: list(w.modem.calls().values()) == [1])
    assert w.modem.log[:3] == [("Enable", True), ("GetNetworkTime",), ("CreateCall", {"number": "112"})] or \
        w.modem.log[:2] == [("Enable", True), ("CreateCall", {"number": "112"})], w.modem.log
    assert w.status().radio


def test_emergency_locked(w):
    """A locked SIM. No PIN is spent and the modem isn't enabled, which would fail."""
    w.begin(state=2, lock=2)
    w.until(lambda: w.status().sim == SIM_LOCKED)
    assert w.lib.phone_dial(b"911")
    w.until(lambda: list(w.modem.calls().values()) == [1])
    assert w.modem.log == [("CreateCall", {"number": "911"}), ("Start",)], w.modem.log
    w.modem.call(list(w.modem.calls())[0], 7)
    w.until(lambda: w.history() == [(OUT, "911", 0)])
    # ModemManager would turn 999 down here. 112 reaches the same people.
    assert w.lib.phone_dial(b"999")
    w.until(lambda: w.modem.log[-2:] == [("CreateCall", {"number": "112"}), ("Start",)])
    w.until(lambda: w.call()[2] == "999")


def test_emergency_no_sim(w):
    w.device = Device(w.address)
    w.modem = Modem(w.address, state=-1, power=2, sim=False)
    w.start()
    w.until(lambda: w.status().sim == SIM_ABSENT and w.status().modem == FAILED)
    assert not w.modem.log and not w.lib.phone_dial(b"0123456")
    assert w.lib.phone_dial(b"999")
    w.until(lambda: list(w.modem.calls().values()) == [1])
    assert w.modem.log == [("SetPowerState", 3), ("CreateCall", {"number": "999"}), ("Start",)], w.modem.log


def test_emergency_list(w):
    """The SIM names more numbers. The first dial ends the call that's in the way."""
    w.begin(emergency=["110", "*99#", "x"])
    w.until(lambda: w.lib.phone_emergency(b"110"))
    assert not w.lib.phone_emergency(b"*99#")
    call = w.dial()
    w.modem.call(call, 4)
    w.until(lambda: w.first().state == ACTIVE)
    w.modem.register(2)
    w.until(lambda: w.status().registration == 2)
    assert w.lib.phone_dial(b"110")
    w.until(lambda: w.modem.count("Start") == 2)
    assert w.modem.log[-4:] == [("Hangup",), ("DeleteCall", call), ("CreateCall", {"number": "110"}), ("Start",)], w.modem.log


def test_emergency_deadline(w):
    """A modem that never gets ready. After 15 seconds the truth is told."""
    w.begin(state=1, lock=0)
    w.until(lambda: w.status().modem == TRANSITION)
    w.modem.fail["CreateCall"] = "org.freedesktop.DBus.Error.UnknownMethod"
    assert w.lib.phone_dial(b"112")
    w.quiet(1)
    assert w.call()[0] == DIALLING and not w.modem.count("CreateCall")
    w.until(lambda: w.call()[:2] == (ENDED, NO_SERVICE), 17)
    assert w.modem.count("CreateCall") == 1


def test_receive(w):
    w.begin(texts=[("0111", "Came while the phone was off", "2026-12-31T23:00:00Z")])
    w.lib.phone_contact_save(c.byref(Contact(0, b"Ann", b"0222")))
    w.until(lambda: w.texts("0111") == [(RECEIVED, "Came while the phone was off")] and not w.modem.texts())
    assert w.events == [(SMS_ARRIVED, "0111", "", "Came while the phone was off")]
    # ModemManager shows a long text before it has every part.
    path = w.modem.add_text("0222", "", "", state=2)
    w.quiet()
    assert not w.texts("0222") and path in w.modem.texts()
    long = "Grüße " * 60
    w.modem.change(path, MM + ".Sms", State=u(3), Text=long, Timestamp="2027-01-01T10:00:00+01")
    w.until(lambda: w.texts("0222") == [(RECEIVED, long)] and not w.modem.texts())
    assert w.event()[:3] == (SMS_ARRIVED, "0222", "Ann") and long.startswith(w.event()[3])
    talk, other = w.conversations()
    assert (talk.name, talk.unread, talk.when, other.number) == ("Ann", 1, 1798794000000, "0111"), talk.when
    # The same one again, as after a power cut between saving and deleting.
    w.modem.add_text("0222", long, "2027-01-01T10:00:00+01")
    w.until(lambda: w.modem.count("Delete") == 3 and not w.modem.texts())
    assert len(w.texts("0222")) == 1 and len(w.events) == 2
    w.lib.phone_conversation_read(b"0222")
    w.until(lambda: w.lib.phone_unread() == 1)
    w.quiet()
    before = w.changes
    w.lib.phone_conversation_read(b"0222")
    w.quiet()
    assert w.changes == before, "A screen that asks while it draws would never stop"
    w.until(lambda: not w.device.awake())
    # One becomes whole while a later one is being read.
    path = w.modem.add_text("0222", "", state=2)
    w.modem.hold.add("Delete")
    w.modem.add_text("0222", "Later")
    w.until(lambda: w.modem.waiting)
    w.modem.change(path, MM + ".Sms", State=u(3), Text="Earlier")
    w.quiet()
    w.modem.release("Delete")
    w.until(lambda: [t for _, t in w.texts("0222")[:2]] == ["Earlier", "Later"] and not w.modem.texts())
    # What's saved on the SIM from another phone stays as it is.
    w.modem.add_text("0333", "An old draft", state=1, kind=2)
    w.quiet()
    assert len(w.modem.texts()) == 1 and w.modem.count("Delete") == 5


def test_receive_while_down(w):
    """Killed at any moment, each text is saved once and only then deleted."""
    w.begin()
    texts = [f"Text {n}" for n in range(60)]
    left = list(texts)
    for delay in range(12):
        for text in [left.pop(0) for _ in range(5)]:
            w.modem.add_text("0111", text)
        w.pump()
        time.sleep(delay * .002)
        w.stop(signal.SIGKILL)
        assert len(w.texts("0111")) + len(w.modem.texts()) >= len(texts) - len(left)
        w.start(wait=False)
    w.until(lambda: not w.modem.texts(), 10)
    w.until(lambda: sorted(t for _, t in w.texts("0111")) == sorted(texts))


def test_receive_unsaved(w):
    """While nothing can be saved a text stays on the modem."""
    w.begin()
    lock = sqlite3.connect(w.state / "records.db", isolation_level=None)
    lock.execute("BEGIN EXCLUSIVE")
    w.modem.add_text("0111", "Patience")
    w.quiet(2.5)
    assert len(w.modem.texts()) == 1 and not w.modem.count("Delete") and not w.events
    lock.execute("ROLLBACK")
    lock.close()
    w.modem.add_text("0111", "Again", "2027-01-01T12:00:01+00")
    w.until(lambda: w.texts("0111") == [(RECEIVED, "Again"), (RECEIVED, "Patience")] and not w.modem.texts())


def test_send(w):
    w.begin()
    w.modem.hold.add("Send")
    assert w.lib.phone_sms_send(b"0111", "Żółw".encode()) and w.lib.phone_sms_send(b"0 222", b"Second")
    w.until(lambda: w.texts("0111") == [(SENDING, "Żółw")] and w.texts("0222") == [(SENDING, "Second")])
    w.until(lambda: w.modem.waiting and w.device.awake())
    assert w.modem.count("Create") == w.modem.count("Send") == 1
    assert w.modem.log[-2][1] == {"number": "0111", "text": "Żółw", "delivery-report-request": True}
    w.modem.release("Send")
    w.until(lambda: w.texts("0111")[0][0] == w.texts("0222")[0][0] == SENT and not w.modem.texts())
    assert w.modem.count("Send") == 2
    # Reports name the number in full and the modem's reference.
    w.modem.add_text("0222", "", kind=3, reference=42, delivery=0x30)
    w.modem.add_text("0111", "", kind=3, reference=41, delivery=0)
    w.until(lambda: w.texts("0111")[0][0] == DELIVERED and not w.modem.texts())
    assert w.texts("0222")[0][0] == SENT and not w.events
    w.modem.add_text("0222", "", kind=3, reference=42, delivery=0x46)
    w.until(lambda: w.texts("0222")[0][0] == NOT_SENT and w.events == [(SMS_NOT_SENT, "0222", "", "")])
    # A failure is tried again only when the owner asks.
    w.modem.fail["Send"] = MM + ".Error.Core.Failed"
    assert w.lib.phone_sms_send(b"0333", b"Third")
    w.until(lambda: w.event() == (SMS_NOT_SENT, "0333", "", "Third") and w.texts("0333")[0][0] == NOT_SENT)
    w.quiet()
    assert w.modem.count("Send") == 3 and w.conversations()[0].failed
    w.modem.fail.clear()
    text = Sms()
    assert w.lib.phone_sms(b"0333", 0, c.byref(text))
    w.lib.phone_sms_retry(text.id)
    w.until(lambda: w.texts("0333") == [(SENT, "Third")] and w.modem.count("Send") == 4)
    w.refused("InvalidArgs", "RetryText", "x", text.id)
    w.until(lambda: not w.device.awake() and not w.modem.texts())


def test_send_interrupted(w):
    """Nobody knows if it left. It isn't sent twice behind the owner's back."""
    w.begin()
    w.modem.hold.add("Send")
    assert w.lib.phone_sms_send(b"0111", b"Once")
    w.until(lambda: w.modem.waiting)
    w.stop(signal.SIGKILL)
    w.start()
    w.until(lambda: w.texts("0111") == [(NOT_SENT, "Once")])
    w.quiet()
    assert w.modem.count("Send") == 1
    # More than fit in the queue. None is lost without a word.
    for n in range(12):
        assert w.lib.phone_sms_send(b"0222", b"%d" % n)
    w.until(lambda: len(w.events) == 4)
    assert w.events == [(SMS_NOT_SENT, "0222", "", str(n)) for n in range(8, 12)]


def test_pin(w):
    w.begin(state=2, lock=2)
    w.until(lambda: (w.status().sim, w.status().tries) == (SIM_LOCKED, 3))
    for bad in ("", "123", "12a4", "123456789"):
        w.refused("InvalidArgs", "Unlock", "s", bad)
    w.refused("Busy", "Unblock", "ss", "12345678", "1234")
    w.modem.hold.add("SendPin")
    w.lib.phone_unlock(b"0000")
    w.until(lambda: w.modem.waiting)
    w.refused("Busy", "Unlock", "s", "0000")
    w.modem.release("SendPin")
    w.until(lambda: w.status().tries == 2)
    w.stop()
    w.start()
    w.modem.change(w.modem.node, MODEM, SignalQuality=dbus.Struct((u(1), b(False))))
    w.quiet(.5)
    assert w.modem.log == [("SendPin", "0000")], w.modem.log
    w.lib.phone_unlock(b"1234")
    w.until(lambda: w.status().sim == SIM_READY and w.status().registration == 1 and w.status().tries == -1)
    assert w.modem.log[:3] == [("SendPin", "0000"), ("SendPin", "1234"), ("Enable", True)], w.modem.log
    w.refused("Busy", "Unlock", "s", "1234")


def test_puk(w):
    w.begin(state=2, lock=2, tries=1)
    w.until(lambda: w.status().tries == 1)
    w.lib.phone_unlock(b"0000")
    w.until(lambda: (w.status().sim, w.status().tries) == (SIM_BLOCKED, 10))
    w.refused("Busy", "Unlock", "s", "1234")
    w.refused("InvalidArgs", "Unblock", "ss", "1234567", "1234")
    w.lib.phone_unblock(b"87654321", b"4321")
    w.until(lambda: w.status().tries == 9)
    w.quiet()
    w.lib.phone_unblock(b"12345678", b"4321")
    w.until(lambda: w.status().sim == SIM_READY and w.status().registration == 1)
    codes = [entry for entry in w.modem.log if entry[0].startswith("SendP")]
    assert codes == [("SendPin", "0000"), ("SendPuk", "87654321", "4321"), ("SendPuk", "12345678", "4321")]


def test_data(w):
    w.begin()
    assert w.status().data == DATA_OFF
    w.lib.phone_apn_save(c.byref(Apn(b"internet.demo", b"me", b"", False)))
    w.lib.phone_data(True)
    w.until(lambda: w.status().data == DATA_ON)
    assert ("Connect", {"apn": "internet.demo", "user": "me", "ip-type": 1, "allow-roaming": False}) in w.modem.log
    found = Apn()
    w.lib.phone_apn(c.byref(found))
    assert (found.name, found.user, found.password, found.roaming) == ("internet.demo", "me", "", False)
    # A short-lived link isn't made again until something changes.
    bearer = f"{ROOT}/Bearer/1"
    w.modem.change(bearer, MM + ".Bearer", Connected=b(False))
    w.until(lambda: w.status().data == DATA_FAILED)
    w.quiet()
    assert w.modem.count("Connect") == 1
    w.modem.register(2)
    w.until(lambda: w.status().data == DATA_CONNECTING)
    w.modem.register(1)
    w.until(lambda: w.status().data == DATA_ON and w.modem.count("Connect") == 2)
    w.stop()
    w.start()
    w.until(lambda: w.status().data == DATA_ON)
    # Abroad it takes the owner's word.
    w.modem.fail["Connect"] = MM + ".Error.Core.Unauthorized"
    w.modem.register(5)
    w.until(lambda: w.status().registration == 5)
    w.lib.phone_data(False)
    w.until(lambda: w.status().data == DATA_OFF and w.modem.count("Disconnect") == 1)
    tried = w.modem.count("Connect")
    w.lib.phone_data(True)
    w.until(lambda: w.status().data == DATA_FAILED)
    w.quiet()
    assert w.modem.count("Connect") == tried
    w.modem.fail.clear()
    found.roaming = True
    w.lib.phone_apn_save(c.byref(found))
    w.until(lambda: w.status().data == DATA_ON and w.modem.count("Connect") == tried + 1)
    w.lib.phone_radio(False)
    w.until(lambda: w.status().data == DATA_CONNECTING)


def test_data_listed(w):
    """Without a name from the owner, those of the SIM's operator, then none, then a pause."""
    w.begin()
    tried = lambda: [(e[1].get("apn"), e[1].get("user"), e[1].get("password")) for e in w.modem.log if e[0] == "Connect"]
    every = [("one.example", "guest", "a&b"), ("two.example", None, None), (None, None, None)]
    w.modem.fail["Connect"] = MM + ".Error.Core.Failed"
    w.lib.phone_data(True)
    w.until(lambda: w.status().data == DATA_FAILED)
    begun = time.monotonic()
    w.quiet()
    assert tried() == every, tried()
    w.until(lambda: len(tried()) == 6)
    assert tried() == 2 * every and time.monotonic() - begun > WAIT / 1000 * .9
    # The second name works, and is the first one from then on.
    del w.modem.fail["Connect"]
    connect = w.modem.on_Connect

    def picky(path, properties):
        if properties.get("apn") != "two.example":
            raise Refusal(MM + ".Error.Core.Failed")
        return connect(path, properties)
    w.modem.on_Connect = picky
    w.lib.phone_data(False)
    w.lib.phone_data(True)
    w.until(lambda: w.status().data == DATA_ON)
    assert tried()[6:] == every[:2]
    w.modem.change(f"{ROOT}/Bearer/8", MM + ".Bearer", Connected=b(False))
    w.modem.register(2)
    w.until(lambda: w.status().data == DATA_CONNECTING)
    w.modem.register(1)
    w.until(lambda: w.status().data == DATA_ON)
    assert tried()[8:] == every[1:2]


def test_time(w):
    w.begin()
    w.until(lambda: w.ask("GetTime")[1] == 330)
    now = w.ask("GetTime")[0]
    assert 0 <= now - 1798779600000 < 5000, now
    w.modem.emit(w.modem.node, MODEM + ".Time", "NetworkTimeChanged", "s", "2027-06-01T00:00:00-08")
    w.until(lambda: w.ask("GetTime")[1] == -480)
    assert w.modem.count("GetNetworkTime") == 1
    # The shell hears of it, also when it starts later, and goes on counting.
    told = Time()
    w.until(lambda: w.lib.phone_time(c.byref(told)) and told.offset == -480)
    assert 0 <= told.wall - 1811836800000 < 5000 and told.age < 5000, (told.wall, told.age)
    before = told.wall
    w.quiet(.2)
    assert w.lib.phone_time(c.byref(told)) and told.wall - before >= 200 <= told.age
    w.stop()
    w.until(lambda: not w.lib.phone_time(c.byref(told)))


def test_settings_start(w):
    """Starting the shell sends no command, whatever state the service is in."""
    for radio, data in ((False, DATA_OFF), (True, DATA_ON), (False, DATA_ON), (True, DATA_FAILED)):
        recorder = Recorder(w.address, radio=radio, data=data)
        w.until(lambda: w.status().known and w.status().radio == radio and w.status().data == data)
        w.quiet()
        assert recorder.log == [("GetStatus",), ("GetDetail",), ("GetCalls",), ("GetTime",)], recorder.log
        recorder.close()
        w.until(lambda: not w.status().known)
    # Without the service a change can't be sent, and isn't made up for later.
    w.lib.phone_radio(False)
    w.quiet()
    recorder = Recorder(w.address, radio=True, data=DATA_OFF)
    w.until(lambda: w.status().known)
    w.quiet()
    assert len(recorder.log) == 4
    recorder.close()


def test_settings(w):
    """What Settings changes reaches the modem, and the service keeps it."""
    found = Apn()
    state = lambda: (w.status().radio, w.status().data != DATA_OFF, w.lib.phone_apn(c.byref(found)) and found.roaming)
    w.begin(radio=False)
    w.lib.phone_apn_save(c.byref(Apn(b"internet.demo", b"me", b"", False)))
    w.quiet()
    assert state() == (False, False, False) and not w.modem.count("Enable")
    w.lib.phone_radio(True)
    w.until(lambda: w.status().registration == 1)
    w.lib.phone_data(True)
    w.until(lambda: w.status().data == DATA_ON)
    found.roaming = True
    w.lib.phone_apn_save(c.byref(found))
    w.until(lambda: state() == (True, True, True))
    assert (found.name, found.user) == ("internet.demo", "me")
    w.lib.phone_radio(False)
    w.until(lambda: not w.status().radio)
    w.quiet()
    assert w.lib.phone_dial(b"112")
    w.until(lambda: state() == (True, True, True))
    # The service starts again. Nothing is said twice.
    w.stop()
    w.start()
    w.until(lambda: w.status().registration == 1)
    before = list(w.modem.log)
    w.quiet()
    assert w.modem.log == before and state() == (True, True, True)


def test_settings_clock(w):
    """The network's time sets the clock once, if the owner wants that."""
    w.lib.settings_listen(None)
    w.lib.settings_load()
    w.follow = True
    w.begin()
    offset = c.c_int64.in_dll(w.lib, "fake_wall_offset")
    wall = lambda: int(time.monotonic() * 1000) + offset.value
    w.until(lambda: offset.value)
    assert 0 <= wall() - 1798779600000 < 5000, wall()
    before = offset.value
    w.quiet(.3)
    assert offset.value == before
    w.modem.emit(w.modem.node, MODEM + ".Time", "NetworkTimeChanged", "s", "2027-06-01T00:00:00-08")
    w.until(lambda: 0 <= wall() - 1811836800000 < 5000)


def test_people(w):
    """Everything here works without a modem."""
    w.start()
    for name, number in (("Émile", "+33612345678"), ("alex", "07700900123"), ("Zoë", "0555"), ("Bo", "0666")):
        w.lib.phone_contact_save(c.byref(Contact(0, name.encode(), number.encode())))
    w.until(lambda: w.lib.phone_contact_count(None) == 4)
    people = (Contact * 9)()
    assert [x.name for x in people[:w.lib.phone_contacts(None, 0, people, 9)]] == ["alex", "Bo", "Émile", "Zoë"]
    assert w.lib.phone_contacts(b"36453", 0, people, 9) == 1 and people[0].name == "Émile"
    one = people[0]
    one.name = b"Emil"
    w.lib.phone_contact_save(c.byref(one))
    found = Contact()
    w.until(lambda: w.lib.phone_contact(one.id, c.byref(found)) and found.name == "Emil")
    name = c.create_string_buffer(64)
    assert w.lib.phone_name(b"0612345678", name) and name.value == b"Emil"
    w.refused("InvalidArgs", "SaveContact", "xss", 0, "", "0111")
    w.refused("InvalidArgs", "SaveContact", "xss", 0, "x" * 64, "0111")
    w.lib.phone_contact_delete(one.id)
    w.until(lambda: w.lib.phone_contact_count(None) == 3)
    w.lib.phone_draft_save(b"0555", "Bis später".encode())
    w.until(lambda: w.conversations() and w.conversations()[0].name == "Zoë" and w.conversations()[0].draft)
    draft = c.create_string_buffer(1600)
    w.lib.phone_draft(b"0555", draft)
    assert draft.value.decode() == "Bis später"
    w.lib.phone_draft_save(b"0555", b"")
    w.until(lambda: not w.conversations())
    # Half a character can't be sent over the bus and must not break the link.
    w.lib.phone_draft_save(b"0555", b"caf\xc3")
    w.quiet()
    assert w.status().known and not w.conversations()
    w.stop()
    w.until(lambda: not w.status().known)
    assert w.lib.phone_contact_count(None) == 3, "The shell reads without the service"
    w.start()


def test_damage(w):
    """A damaged file is set aside, at the start or later. The phone goes on."""
    w.begin()
    w.lib.phone_contact_save(c.byref(Contact(0, b"Ann", b"0111")))
    w.until(lambda: w.lib.phone_contact_count(None) == 1)
    w.stop()
    file = w.state / "records.db"
    file.write_bytes(b"This is not a database. " * 400)
    w.start()
    assert file.with_name("records.db.damaged1").exists() and not w.status().radio
    w.until(lambda: w.lib.phone_contact_count(None) == 0)
    w.lib.phone_radio(True)
    for n in range(30):
        w.ask("SaveContact", "xss", 0, f"Contact {n}", str(5000 + n))
    w.until(lambda: w.lib.phone_contact_count(None) == 30)
    with file.open("r+b") as raw:
        raw.write(b"\xff" * file.stat().st_size)
    w.refused("NotSaved", "SaveContact", "xss", 0, "Bo", "0222")
    w.ask("SaveContact", "xss", 0, "Bo", "0222")
    w.until(lambda: w.lib.phone_contact_count(None) == 1)
    assert file.with_name("records.db.damaged2").exists()
    w.stop()
    w.start()
    assert w.status().radio


def test_reader_rights(w):
    """Root without capabilities reads the file through its group and can't write it."""
    w.start()
    w.ask("SaveContact", "xss", 0, "Ann", "0111")
    file = w.state / "records.db"
    for path in w.state.iterdir():
        assert path.stat().st_mode & 0o777 == 0o640, path
    script = ("import sqlite3, sys\n"
              "db = sqlite3.connect('file:%s?mode=' + sys.argv[1], uri=True)\n"
              "if sys.argv[1] == 'rw': db.execute('DELETE FROM contacts'); db.commit()\n"
              "print(db.execute('SELECT name FROM contacts').fetchall())" % file)

    def attempt(mode, *identity):
        command = ["setpriv", *identity, "--inh-caps=-all", "--bounding-set=-all", "--no-new-privs",
                   sys.executable, "-c", script, mode]
        return subprocess.run(command, capture_output=True, text=True).stdout.strip()

    for folder in list(w.temp.parents)[:-2] + [w.temp]:
        assert folder.stat().st_mode & 0o5 == 0o5 or folder == Path("/"), folder
    assert attempt("ro", f"--groups={SERVICE_UID}") == "[('Ann',)]"
    assert attempt("rw", f"--groups={SERVICE_UID}") == ""
    assert attempt("ro", "--clear-groups") == ""
    assert attempt("ro", f"--reuid={OTHER_UID}", f"--regid={OTHER_UID}", "--clear-groups") == ""
    w.ask("SaveContact", "xss", 0, "Bo", "0222")


STRANGER = """
import dbus, sys
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
DBusGMainLoop(set_as_default=True)
bus = dbus.bus.BusConnection(sys.argv[1])
bus.add_signal_receiver(lambda *args: print('heard', flush=True), dbus_interface='org.openflip.Phone1')
bus.add_signal_receiver(lambda *args: print('heard', flush=True), dbus_interface='org.freedesktop.DBus.Properties')
for name, path, interface, member, signature, args in [
        ('org.openflip.Phone1', '/org/openflip/Phone1', 'org.openflip.Phone1', 'Dial', 's', ['112']),
        ('org.openflip.Phone1', '/org/openflip/Phone1', 'org.openflip.Phone1', 'GetCalls', '', []),
        ('org.openflip.Phone1', '/org/openflip/Phone1', 'org.openflip.Phone1', 'GetStatus', '', []),
        ('org.freedesktop.ModemManager1', '/org/freedesktop/ModemManager1/Modem/0',
         'org.freedesktop.DBus.Properties', 'Get', 'ss', ['org.freedesktop.ModemManager1.Modem', 'State'])]:
    try:
        bus.call_blocking(name, path, interface, member, signature, args)
        print(member, 'accepted', flush=True)
    except dbus.DBusException as error:
        print(member, error.get_dbus_name().rsplit('.', 1)[1], flush=True)
print('ready', flush=True)
GLib.timeout_add(int(sys.argv[2]), lambda: sys.exit(0))
GLib.MainLoop().run()
"""


def stranger(w, milliseconds):
    return subprocess.Popen(["setpriv", f"--reuid={OTHER_UID}", f"--regid={OTHER_UID}", "--clear-groups", sys.executable, "-c",
                             STRANGER, w.address, str(milliseconds)], stdout=subprocess.PIPE, text=True)


def test_strangers(w):
    """Another account can neither ask nor listen."""
    w.begin()
    process = stranger(w, 1500)
    w.until(lambda: len(os.listdir(f"/proc/{process.pid}/task")) > 0)
    w.quiet(.9)
    w.modem.add_text("0111", "Private")
    w.until(lambda: w.events and not w.modem.texts())
    output = process.communicate(timeout=5)[0].split("\n")[:-1]
    assert output == ["Dial AccessDenied", "GetCalls AccessDenied", "GetStatus AccessDenied",
                      "Get AccessDenied", "ready"], output
    assert not w.calls()


def test_strangers_open_bus(w):
    """Even with no policy at all the service only obeys root."""
    w.begin()
    process = stranger(w, 50)
    w.until(lambda: process.poll() is not None)
    output = process.stdout.read().split("\n")
    assert output[:2] == ["Dial AccessDenied", "GetCalls AccessDenied"], output
    assert output[2] == "GetStatus accepted" and not w.calls()


def test_no_device(w):
    """Without the system service calls and texts still work."""
    w.start()
    w.lib.phone_radio(True)
    w.modem = Modem(w.address)
    w.until(lambda: w.status().registration == 1)
    call = w.dial()
    w.modem.call(call, 4)
    w.modem.add_text("0111", "Hello")
    w.until(lambda: w.texts("0111") and w.first().state == ACTIVE)
    # It starts late and learns what it has to know.
    w.device = Device(w.address)
    w.until(lambda: w.device.heard("CallAudio") == [("earpiece",)] and w.device.awake() == 1)
    assert not w.device.heard("Radio")
    w.lib.phone_hang_up(0)
    w.until(lambda: w.device.last("CallAudio") == ("off",) and not w.device.awake())


def test_alone(w):
    """No modem, no device, nowhere to save. The service stays up, as an update is judged by that."""
    shutil.rmtree(w.state)
    w.start()
    w.until(lambda: w.status().modem == -1 and w.ask("GetStatus")[0] == False)
    w.lib.phone_radio(True)
    w.lib.phone_data(True)
    w.quiet(1)
    assert w.service.poll() is None and not w.calls()


def test_idle(w):
    """With nothing to do both sides sleep. Without a bus the shell looks every five seconds."""
    w.begin()
    now = lambda: int(time.monotonic() * 1000)
    peer = Pollfd()
    assert w.lib.phone_wait(c.byref(peer), -1, now()) == -1 and peer.fd >= 0
    assert w.lib.phone_wait(c.byref(peer), 70, now()) == 70
    status = Path(f"/proc/{w.service.pid}/status")
    before = status.read_text().split("ctxt_switches:")[1:]
    w.quiet(.5)
    assert status.read_text().split("ctxt_switches:")[1:] == before, "The service woke up"
    service, w.service = w.service, None
    w.daemon.terminate()
    w.until(lambda: not w.status().known)
    assert service.wait(5) == 1
    assert 4000 < w.lib.phone_wait(c.byref(peer), -1, now()) <= 5000 and peer.fd < 0


# Tests in which somebody else owns the service's name or asks it things.
OPEN_BUS = ("strangers_open_bus", "settings_start")


def configure(temp, *, policy=True):
    """Only policy elements reach the private daemon. No host paths or services."""
    tree = ET.fromstring(f"""<busconfig><type>system</type><auth>EXTERNAL</auth>
        <listen>unix:path={temp}/bus</listen></busconfig>""")
    if policy:
        for source in ("/usr/share/dbus-1/system.conf", REPO / "native/phone/org.openflip.Phone1.conf"):
            for rule in ET.parse(source).findall("policy"):
                if rule.get("user") == "openflip-phone":
                    rule.set("user", str(SERVICE_UID))
                elif rule.get("user") == "root":
                    rule.set("user", str(os.getuid()))
                tree.append(rule)
        peers = ET.SubElement(tree, "policy", user=str(os.getuid()))
        for name in (MM, DEVICE):
            ET.SubElement(peers, "allow", own=name)
    else:
        everyone = ET.SubElement(tree, "policy", context="default")
        for rule in ({"user": "*"}, {"own": "*"}, {"send_destination": "*"}, {"receive_sender": "*"}):
            ET.SubElement(everyone, "allow", rule)
    ET.ElementTree(tree).write(temp / "bus.conf")


def build(temp):
    (temp / "providers.xml").write_text(PROVIDERS)
    subprocess.run(["cc", *CFLAGS, *SERVICE, f'-DPHONE_PROVIDERS="{temp}/providers.xml"', f"-DPHONE_DATA_WAIT={WAIT}", "-lsystemd", "-lsqlite3", "-o", temp / "openflip-phone"], check=True)
    subprocess.run([temp / "openflip-phone", "--self-test"], check=True)
    # A busy bus must never hold up the keys.
    subprocess.run(["cc", *CFLAGS, REPO / "tests/handset-poll.c", "-o", temp / "handset-poll"], check=True)
    subprocess.run([temp / "handset-poll"], check=True, timeout=5)
    so = temp / "link.so"
    subprocess.run(["cc", *CFLAGS, "-fPIC", "-shared", f'-DPHONE_RECORDS="{temp}/state/records.db"',
                    *LINK, *SHELL, "-lsystemd", "-lsqlite3", "-o", so], check=True)
    lib = c.CDLL(str(so))
    lib.phone_audio.restype = Audio
    for name in ("phone_apn", "phone_time", "phone_dial", "phone_emergency", "phone_contact", "phone_name", "phone_sms", "phone_sms_send",
                 "phone_event", "phone_update"):
        getattr(lib, name).restype = c.c_bool
    for name in ("phone_radio", "phone_data", "phone_mute", "phone_speaker"):
        getattr(lib, name).argtypes = [c.c_bool]
    for name in ("phone_contact_delete", "phone_sms_retry", "phone_sms_delete", "phone_record_delete", "phone_update", "cellular_tick"):
        getattr(lib, name).argtypes = [c.c_int64]
    lib.phone_contact.argtypes = [c.c_int64, c.c_void_p]
    lib.phone_wait.argtypes = [c.c_void_p, c.c_int, c.c_int64]
    return lib


def main():
    # The link is loaded into this process, so the sanitizer has to come first.
    if "libasan" not in os.environ.get("LD_PRELOAD", ""):
        asan = subprocess.check_output(["cc", "-print-file-name=libasan.so"], text=True).strip()
        os.execve(sys.executable, [sys.executable, "-B", *sys.argv],
                  dict(os.environ, LD_PRELOAD=asan, ASAN_OPTIONS="detect_leaks=0"))
    del os.environ["LD_PRELOAD"]
    tests = {name[5:]: value for name, value in globals().items() if name.startswith("test_")}
    if os.getuid():
        for name in ("reader_rights", "strangers", "strangers_open_bus"):
            del tests[name]
            print(f"Skipped {name}. It needs root.")
    with tempfile.TemporaryDirectory(prefix="openflip-phone-") as scratch:
        temp = Path(scratch)
        temp.chmod(0o755)
        lib = build(temp)
        for name in sys.argv[1:] or tests:
            configure(temp, policy=name not in OPEN_BUS)
            world = World(temp, lib)
            begun = time.monotonic()
            try:
                tests[name](world)
            except BaseException:
                print(f"{name} failed\n{world.describe()}", flush=True)
                raise
            finally:
                world.close()
            print(f"{name} ok, {time.monotonic() - begun:.1f} s", flush=True)
    print("OPENFLIP_PHONE_MODEM_OK")


if __name__ == "__main__":
    main()
