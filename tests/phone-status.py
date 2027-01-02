"""Status reading, its exact questions and the bus policy on private Linux buses.

Without the ARM Buildroot tree in WORK it only runs what a PC can: no ARM
self-test and no staged image. No host system bus or radio either way."""
from contextlib import contextmanager
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET

import dbus
import dbus.lowlevel as wire
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

repo = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WORK", Path.home() / ".cache/openflip"))
phone = "org.openflip.Phone1"
path = "/org/openflip/Phone1"
mm = "org.freedesktop.ModemManager1"
root = "/org/freedesktop/ModemManager1"
modem = mm + ".Modem"
cell = modem + ".Modem3gpp"
props = "org.freedesktop.DBus.Properties"
sim = root + "/SIM/3"
voice, messaging = modem + ".Voice", modem + ".Messaging"
no_service = (False, -1, -1, -1, -1)
sources = runpy.run_path(str(repo / "tests/phone-modem.py"))["SERVICE"]
DBusGMainLoop(set_as_default=True)
context = GLib.MainContext.default()


class Fake:
    """Only allow discovery and these property reads. Nothing here is a command."""
    def __init__(self, address, number):
        self.bus = dbus.bus.BusConnection(address)
        self.number = number
        self.node = root + "/Modem/" + number
        self.present = True
        self.hold = False
        self.calls = []
        self.errors = []
        self.values = {
            (modem, "State"): dbus.Int32(8),
            (modem, "Sim"): dbus.ObjectPath(sim),
            (modem, "UnlockRequired"): dbus.UInt32(1),
            (cell, "RegistrationState"): dbus.UInt32(5),
            (modem, "SignalQuality"): dbus.Struct((dbus.UInt32(78), dbus.Boolean(True))),
            (cell, "OperatorName"): dbus.String("Tele Demo"),
            (cell, "OperatorCode"): dbus.String("23415"),
            # Already silent, or the service would see to that. Its radio is off.
            (modem, "PowerState"): dbus.UInt32(2),
            (mm + ".Sim", "EmergencyNumbers"): dbus.Array([], signature="s"),
            (voice, "Calls"): dbus.Array([], signature="o"),
            (messaging, "Messages"): dbus.Array([], signature="o"),
            (modem, "UnlockRetries"): dbus.Dictionary({}, signature="uu"),
        }
        self.bus.add_message_filter(self.respond)
        self.bus.request_name(mm)

    def respond(self, connection, message):
        if message.get_type() != wire.MESSAGE_TYPE_METHOD_CALL:
            return wire.HANDLER_RESULT_NOT_YET_HANDLED
        call = (message.get_path(), message.get_interface(), message.get_member())
        self.calls.append((call, tuple(message.get_args_list())))
        response = wire.MethodReturnMessage(message)
        if call == (root + "/Modem", "org.freedesktop.DBus.Introspectable", "Introspect"):
            child = f"<node name='{self.number}'/>" if self.present else ""
            response.append(f"<node>{child}</node>", signature="s")
        elif (call[1:] == (props, "Get") and tuple(message.get_args_list()) in self.values and
              call[0] == (sim if message.get_args_list()[0] == mm + ".Sim" else self.node)):
            if self.hold:
                return wire.HANDLER_RESULT_HANDLED
            response.append(self.values[tuple(message.get_args_list())], signature="v")
        else:
            self.errors.append(call)
            response = wire.ErrorMessage(message, "org.freedesktop.DBus.Error.UnknownMethod", "")
        connection.send_message(response)
        return wire.HANDLER_RESULT_HANDLED

    def change(self, interface=modem):
        signal = wire.SignalMessage(self.node, props, "PropertiesChanged")
        signal.append(interface, {}, ["State" if interface == modem else "RegistrationState"],
                      signature="sa{sv}as")
        self.bus.send_message(signal)

    def topology(self, present):
        self.present = present
        signal = wire.SignalMessage(root, "org.freedesktop.DBus.ObjectManager",
                                    "InterfacesAdded" if present else "InterfacesRemoved")
        if present:
            signal.append(self.node, {modem: {}}, signature="oa{sa{sv}}")
        else:
            signal.append(self.node, [modem], signature="oas")
        self.bus.send_message(signal)


def exercise(command, address):
    env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address)
    process = subprocess.Popen(command, env=env)
    client = dbus.bus.BusConnection(address)
    changes = []
    client.add_signal_receiver(lambda *args: changes.append(args), "StatusChanged", phone, path=path)

    def status():
        values = client.call_blocking(phone, path, phone, "GetStatus", "", [], timeout=.7)
        assert isinstance(values[0], dbus.Boolean) and len(values) == 5
        assert all(isinstance(i, dbus.Int32) for i in values[1:])
        return tuple(values)

    def until(condition):
        end = time.monotonic() + 4
        while time.monotonic() < end:
            assert process.poll() is None, "Phone service exited"
            while context.pending():
                context.iteration(False)
            if condition():
                return
            time.sleep(.01)
        raise AssertionError("No matching status before deadline")

    try:
        until(lambda: client.name_has_owner(phone))
        assert status() == no_service
        fake = Fake(address, "7")
        ready = (True, 4, 2, 5, 78)
        until(lambda: status() == ready and ready in changes)
        until(lambda: len(fake.calls) >= len(fake.values))
        assert fake.calls == [
            ((root + "/Modem", "org.freedesktop.DBus.Introspectable", "Introspect"), ()),
            *[((sim if key[0] == mm + ".Sim" else fake.node, props, "Get"), key)
              for key in fake.values if key[1] != "UnlockRetries"],
        ], fake.calls
        fake.values[cell, "RegistrationState"] = dbus.UInt32(4)
        fake.values[modem, "SignalQuality"] = dbus.Struct((dbus.UInt32(82), dbus.Boolean(False)))
        fake.change(cell)
        until(lambda: status() == (True, 4, 2, -1, -1))
        fake.values[modem, "State"] = dbus.Int32(2)
        fake.values[modem, "UnlockRequired"] = dbus.UInt32(2)
        fake.change()
        until(lambda: status() == (True, 3, 1, -1, -1))
        fake.topology(False)
        until(lambda: status() == (True, 0, -1, -1, -1))
        fake.topology(True)
        until(lambda: status() == (True, 3, 1, -1, -1))
        # A slow owner must neither block UI queries nor survive a restart.
        count = len(fake.calls)
        fake.hold = True
        fake.change()
        until(lambda: len(fake.calls) >= count + 2)
        assert status() == (True, 3, 1, -1, -1)
        until(lambda: status() == (True, -1, -1, -1, -1))
        fake.hold = False
        fake.values[modem, "State"] = dbus.Int32(3)
        fake.values[modem, "Sim"] = dbus.ObjectPath("/")
        fake.change()
        until(lambda: status() == (True, 1, 0, -1, -1))
        fake.hold = True
        count = len(fake.calls)
        fake.change()
        until(lambda: len(fake.calls) >= count + 2)
        assert not fake.errors
        fake.bus.close()
        until(lambda: status() == no_service)
        fake = Fake(address, "42")
        until(lambda: status() == ready)
        assert not fake.errors
        fake.bus.close()
        until(lambda: status() == no_service)
    finally:
        client.close()
        process.terminate()
        process.wait(timeout=3)


@contextmanager
def private_bus(image, roles, *, mock_phone=False, mock_modem=True):
    """Map selected staged roles to this uid. No host config or activation paths."""
    uid = str(os.getuid())
    settings = image / "usr/share/dbus-1"
    with tempfile.TemporaryDirectory() as scratch:
        address = "unix:path=" + str(Path(scratch) / "bus")
        config = Path(scratch) / "bus.conf"
        tree = ET.fromstring(f"""<busconfig><type>system</type><auth>EXTERNAL</auth>
            <listen>{address}</listen></busconfig>""")
        # Import only policy elements, never standard service directories,
        # host listeners, absolute includes, pidfiles or daemon user settings.
        for source in [settings / "system.conf", *sorted((settings / "system.d").glob("*.conf"))]:
            for rule in ET.parse(source).findall("policy"):
                if "user" in rule.attrib:
                    if rule.attrib["user"] not in roles:
                        continue
                    rule.set("user", uid)
                tree.append(rule)
        # Synthetic peers can own these names in this temporary daemon only.
        fake = ET.SubElement(tree, "policy", user=uid)
        if mock_modem:
            ET.SubElement(fake, "allow", own=mm)
        if mock_phone:
            ET.SubElement(fake, "allow", own=phone)
            ET.SubElement(fake, "allow", send_interface=phone, send_type="signal",
                          send_path=path, send_member="StatusChanged")
        ET.ElementTree(tree).write(config)
        # Expected private-bus policy rejections can be very noisy.
        with tempfile.TemporaryFile(mode="w+") as log:
            daemon = subprocess.Popen(["dbus-daemon", "--nofork", "--config-file=" + str(config),
                                       "--print-address=1"], stdout=subprocess.PIPE, stderr=log, text=True)
            try:
                if not daemon.stdout.readline().startswith(address + ","):
                    log.seek(0)
                    raise AssertionError("Private daemon failed: " + log.read())
                yield address
            finally:
                daemon.terminate()
                daemon.wait(timeout=3)
                daemon.stdout.close()


def denied(function, *args, **kwargs):
    try:
        function(*args, **kwargs)
    except dbus.DBusException as error:
        assert error.get_dbus_name() == "org.freedesktop.DBus.Error.AccessDenied", error
    else:
        raise AssertionError(f"Unexpectedly allowed {args}")


def permissions(image, roles):
    # Every connection in a given private daemon has this test runner's UID.
    # Keep the ownership test separate from the mock service's name grant.
    with private_bus(image, roles, mock_modem=False) as address:
        client = dbus.bus.BusConnection(address)
        denied(client.request_name, mm)
        if "openflip-phone" not in roles:
            denied(client.request_name, phone)
        client.close()
    with private_bus(image, roles, mock_phone=True) as address:
        client = dbus.bus.BusConnection(address)
        service = dbus.bus.BusConnection(address)
        service.request_name(phone)
        fake = Fake(address, "7")
        try:
            for destination in (mm, fake.bus.get_unique_name()):
                def reject(node, interface, member, signature="", args=()):
                    denied(client.call_blocking, destination, node, interface, member,
                           signature, args, timeout=.5)

                # A timeout, missing destination or remote UnknownMethod never
                # counts as denial. These calls must stop at the private bus.
                reject(root, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects")
                reject(fake.node, props, "Set")
                reject(fake.node, modem, "FactoryReset")
                reject(fake.node, modem, "Command")
                reject(fake.node, modem + ".Firmware", "Select")
                reject(fake.node, modem + ".Location", "GetLocation")
                reject(fake.node, "org.freedesktop.DBus.Introspectable", "Introspect")
                if "openflip-phone" not in roles:
                    reject(root + "/Modem", "org.freedesktop.DBus.Introspectable", "Introspect")
                    reject(fake.node, props, "Get", "ss", [modem, "State"])
                    reject(fake.node, props, "GetAll", "s", [modem])
                    reject(fake.node, modem, "Enable", "b", [True])
                    reject(sim, mm + ".Sim", "SendPin", "s", ["0000"])
                    reject(fake.node, voice, "CreateCall")
            for destination in (phone, service.get_unique_name()):
                for node, interface, member in ((path, props, "GetAll"),
                                                (path + "/other", phone, "GetStatus"),
                                                (path, None, "GetStatus")):
                    denied(client.call_blocking, destination, node, interface, member, "", [], timeout=.5)
                if "root" not in roles:
                    for member in ("GetStatus", "GetCalls", "Dial", "Radio"):
                        denied(client.call_blocking, destination, path, phone, member, "", [], timeout=.5)
            raw, sanitised = [], []
            client.add_signal_receiver(lambda *args: raw.append(args), "PropertiesChanged", props)
            client.add_signal_receiver(lambda *args: sanitised.append(args), "StatusChanged", phone)
            fake.change()
            event = wire.SignalMessage(path, phone, "StatusChanged")
            event.append(*no_service, signature="biiii")
            service.send_message(event)
            # Round trips on each connection drain the signals before checking.
            fake.bus.list_names()
            service.list_names()
            client.list_names()
            while context.pending():
                context.iteration(False)
            assert bool(raw) == ("openflip-phone" in roles), (raw, roles)
            assert bool(sanitised) == ("root" in roles), (sanitised, roles)
            assert not fake.calls
        finally:
            fake.bus.close()
            service.close()
            client.close()


with tempfile.TemporaryDirectory() as directory:
    temp = Path(directory)
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Os", *sources]
    image = temp / "image"
    arm = work / "rootfs/host/bin/arm-linux-gcc"
    if arm.exists():
        binary = temp / "openflip-phone"
        subprocess.run([arm, *flags, "-lsystemd", "-lsqlite3", "-o", binary], check=True)
        subprocess.run(["qemu-arm", "-cpu", "cortex-a7", "-L", work / "rootfs/staging", binary, "--self-test"],
                       check=True, timeout=4)
        (image / "lib").mkdir(parents=True)
        runpy.run_path(str(repo / "scripts/phone-system.py"))["stage"](work / "rootfs/target", image)
        assert "openflip-phone:!:989:989:" in (image / "etc/passwd").read_text()
        assert "openflip-phone:x:989:" in (image / "etc/group").read_text()
        assert (image / "usr/lib/libsqlite3.so.0").exists()
        units = image / "usr/lib/systemd/system"
        unit = (units / "openflip-phone.service").read_text().splitlines()
        assert "User=openflip-phone" in unit and "Group=openflip-phone" in unit
        assert "StateDirectoryMode=0750" in unit and "UMask=0027" in unit
        assert not list((image / "usr/share/dbus-1/system-services").iterdir())
        assert not list(image.rglob("*ModemManager*"))
    else:
        settings = image / "usr/share/dbus-1"
        (settings / "system.d").mkdir(parents=True)
        shutil.copy("/usr/share/dbus-1/system.conf", settings)
        shutil.copy(repo / "native/phone/org.openflip.Phone1.conf", settings / "system.d")
    shell = (repo / "board/nokia-beatles/units/openflip.service").read_text().splitlines()
    for line in ("SupplementaryGroups=openflip-phone", "StateDirectory=openflip/shell", "StateDirectoryMode=0700",
                 "UMask=0077", "CapabilityBoundingSet=CAP_SYS_TIME", "NoNewPrivileges=yes"):
        assert line in shell, line
    # qemu-user does not emulate SO_PEERGROUPS length negotiation correctly.
    # Exercise the same service source with native Linux D-Bus sockets here.
    native = temp / "host-phone"
    subprocess.run(["cc", *flags, "-lsystemd", "-lsqlite3", "-o", native], check=True)
    os.environ["STATE_DIRECTORY"] = directory
    address = "unix:path=" + str(temp / "bus")
    assert subprocess.run([native], env=dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address),
                          timeout=4).returncode == 1
    for roles in (set(), {"root"}, {"openflip-phone"}):
        permissions(image, roles)
    with private_bus(image, {"root", "openflip-phone"}) as address:
        exercise([native], address)
print("OPENFLIP_PHONE_POLICY_OK")
print("OPENFLIP_PHONE_STATUS_OK" if arm.exists() else "OPENFLIP_PHONE_STATUS_OK, without ARM")
