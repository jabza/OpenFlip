"""Exercise the foreground Phone1 client on a private, local-only Unix bus."""
import ctypes as c
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time

import dbus
import dbus.lowlevel as wire
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

repo = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WORK", Path.home() / ".cache/openflip"))
phone, path = "org.openflip.Phone1", "/org/openflip/Phone1"
unknown = (False, False, -1, -1, -1, -1)
offline = (False, -1, -1, -1, -1)
online = (True, 4, 2, 5, 78)
DBusGMainLoop(set_as_default=True)
context = GLib.MainContext.default()


class Snapshot(c.Structure):
    _fields_ = [("known", c.c_bool), ("available", c.c_bool), ("modem", c.c_int),
                ("sim", c.c_int), ("registration", c.c_int), ("signal", c.c_int)]

    def values(self):
        return tuple(getattr(self, field) for field, _ in self._fields_)


class Pollfd(c.Structure):
    _fields_ = [("fd", c.c_int), ("events", c.c_short), ("revents", c.c_short)]


class Service:
    def __init__(self, address):
        self.bus = dbus.bus.BusConnection(address)
        self.bus.set_exit_on_disconnect(False)
        self.calls = []
        self.bus.add_message_filter(self.receive)
        assert self.bus.request_name(phone, dbus.bus.NAME_FLAG_ALLOW_REPLACEMENT |
                                     dbus.bus.NAME_FLAG_REPLACE_EXISTING |
                                     dbus.bus.NAME_FLAG_DO_NOT_QUEUE) == 1

    def receive(self, bus, message):
        if message.get_type() != wire.MESSAGE_TYPE_METHOD_CALL:
            return wire.HANDLER_RESULT_NOT_YET_HANDLED
        self.calls.append(message)
        return wire.HANDLER_RESULT_HANDLED

    def reply(self, values):
        request, = self.calls
        self.calls.clear()
        assert request.get_destination() == self.bus.get_unique_name()
        assert not request.get_auto_start()
        assert (request.get_path(), request.get_interface(), request.get_member(),
                request.get_signature()) == (path, phone, "GetStatus", "")
        response = wire.MethodReturnMessage(request)
        response.append(*values, signature="biiii")
        self.bus.send_message(response)

    def emit(self, values, signature="biiii", destination=None):
        signal = wire.SignalMessage(path, phone, "StatusChanged")
        if destination:
            signal.set_destination(destination)
        signal.append(*values, signature=signature)
        self.bus.send_message(signal)


def exercise(api, address, daemon):
    api.phone_client_open.restype = c.c_void_p
    api.phone_client_close.argtypes = [c.c_void_p]
    api.phone_client_update.argtypes = [c.c_void_p, c.POINTER(Snapshot)]
    api.phone_client_update.restype = c.c_bool
    api.phone_client_poll.argtypes = [c.c_void_p, c.POINTER(Pollfd), c.c_int]
    peer = Pollfd()
    snapshot = Snapshot(*unknown)
    os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = address + "-missing"
    missing = api.phone_client_open()
    assert not api.phone_client_update(missing, snapshot)
    assert 0 < api.phone_client_poll(missing, peer, -1) <= 5000 and peer.fd < 0
    assert api.phone_client_poll(missing, peer, 10) == 10
    api.phone_client_close(missing)

    os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = address
    client = api.phone_client_open()
    changes = []

    def wait(predicate):
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            while context.iteration(False):
                pass
            if api.phone_client_update(client, snapshot):
                changes.append(snapshot.values())
            delay = api.phone_client_poll(client, peer, -1)
            if predicate():
                return
            poller = select.poll()
            if peer.fd >= 0:
                poller.register(peer.fd, peer.events)
            poller.poll(5 if delay < 0 else min(5, delay))
        raise AssertionError((changes, peer.fd, peer.events, delay))

    def expect(value):
        wait(lambda: snapshot.values() == value)
        assert changes == [value], changes
        changes.clear()

    def unchanged():
        until = time.monotonic() + 0.05
        wait(lambda: time.monotonic() >= until)
        assert not changes, changes

    # No owner: sleep on the bus, with no background method polling.
    wait(lambda: api.phone_client_poll(client, peer, -1) == -1)
    assert peer.fd >= 0 and peer.events == select.POLLIN and not changes
    a = Service(address)
    wait(lambda: a.calls)
    b = Service(address)
    wait(lambda: b.calls)
    a.reply(online)  # delayed reply from the old owner
    a.emit(online, destination=b.calls[0].get_sender())
    unchanged()
    b.reply(offline)
    expect((True, *offline))
    b.emit(online)
    expect((True, *online))
    for bad in [(False, 4, 2, 5, 78), (True, 4, 2, 4, 70), (True, 4, 2, 1, 101),
                (True, 3, 2, 1, 78), (True, 4, 3, 1, 78)]:
        b.emit(bad)
        expect(unknown)
        b.emit(online)
        expect((True, *online))
    b.emit((*online, 9), "biiiii")
    expect(unknown)
    b.emit(online)
    expect((True, *online))
    d = Service(address)
    wait(lambda: d.calls)
    expect(unknown)
    d.emit(online)
    expect((True, *online))
    d.reply(offline)  # delayed initial reply from this owner
    unchanged()
    d.emit((True, 4, 2, 1, 0))
    expect((True, True, 4, 2, 1, 0))
    d.bus.close()
    expect(unknown)
    a.bus.close()
    b.bus.close()
    api.phone_client_close(client)
    # Also resolve an owner already running at shell startup. A vanished
    # system bus must clear status even without a NameOwnerChanged signal.
    existing = Service(address)
    client = api.phone_client_open()
    wait(lambda: existing.calls)
    existing.reply(online)
    expect((True, *online))
    daemon.terminate()
    daemon.wait(timeout=2)
    expect(unknown)
    assert 0 < api.phone_client_poll(client, peer, -1) <= 5000 and peer.fd < 0
    api.phone_client_close(client)


with tempfile.TemporaryDirectory(prefix="openflip-phone-client-") as scratch:
    temp = Path(scratch)
    poll_test = temp / "handset-poll"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os",
                    repo / "tests/handset-poll.c", "-o", poll_test], check=True)
    subprocess.run([poll_test], check=True, timeout=5)
    source = repo / "native/phone/client.c"
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Os", "-fPIC", "-shared",
             "-Wl,-z,defs", source]
    subprocess.run([work / "rootfs/host/bin/arm-linux-gcc", *flags, "-lsystemd",
                    "-o", temp / "arm-client.so"], check=True)
    (temp / "systemd").symlink_to(work / "rootfs/staging/usr/include/systemd")
    so = temp / "client.so"
    subprocess.run(["cc", "-I", temp, *flags, "-l:libsystemd.so.0", "-o", so], check=True)
    address = "unix:path=" + str(temp / "bus")
    with subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address",
                           "--address=" + address], stdout=subprocess.PIPE) as daemon:
        try:
            assert daemon.stdout.readline().decode().startswith(address)
            exercise(c.CDLL(str(so)), address, daemon)
        finally:
            if daemon.poll() is None:
                daemon.terminate()
print("OPENFLIP_PHONE_CLIENT_OK")
