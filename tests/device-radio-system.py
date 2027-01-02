"""The radio part of the handset system, offline: the helper script against
made-up tools and a made-up /sys, the units, what runs at boot, which
partitions are named where, and who may talk to the modem on D-Bus.

    python3.12 -B tests/device-radio-system.py

Needs systemd-analyze, dbus-daemon and the Python D-Bus binding. Says nothing about the phone's radios."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
OVERLAY = ROOT / "board/nokia-beatles/handset/rootfs"
SCRIPT = OVERLAY / "usr/libexec/openflip/radio.sh"
UNITS = OVERLAY / "usr/lib/systemd/system"
NV = "WCNSS_qcom_wlan_nv.bin"
# What the qmicli of libqmi 1.38.0 prints, with one empty and one filled slot.
CARD = """[qrtr://0] Successfully got card status
Provisioning applications:
\tPrimary GW:   %s
\tPrimary 1X:   session doesn't exist
\tSecondary GW: session doesn't exist
\tSecondary 1X: session doesn't exist
Slot [1]:
\tCard state: 'error: no-atr-received (3)'
\tUPIN state: 'not-initialized'
\t\tUPIN retries: '0'
\t\tUPUK retries: '0'
Slot [2]:
\tCard state: 'present'
\tUPIN state: 'not-initialized'
\t\tUPIN retries: '0'
\t\tUPUK retries: '0'
\tApplication [1]:
\t\tApplication type:  'isim (5)'
\t\tApplication state: 'detected'
\t\tApplication ID:
\t\t\tA0:00:00:00:87:10:04:FF
\t\tPersonalization state: 'unknown'
\tApplication [2]:
\t\tApplication type:  'usim (2)'
\t\tApplication state: 'detected'
\t\tApplication ID:
\t\t\tA0:00:00:00:87:10:02:FF
\t\tPersonalization state: 'unknown'
\t\tPIN1 state: 'enabled-not-verified'
"""
QMICLI = """#!/bin/sh
echo "qmicli $*" >> "$LOG"
[ ! -e "$SIDE/mute" ] || exit 1
case "$*" in
    *--uim-get-card-status) cat "$SIDE/card" ;;
    *--uim-change-provisioning*) sed "s/GW:   session doesn't exist/GW:   slot '2', application '2'/" \
        "$SIDE/card" > "$SIDE/card.new"; mv "$SIDE/card.new" "$SIDE/card" ;;
    *--dpm-open-port*) mkdir -p "$OPENFLIP_SYS/class/net/wwan0" ;;
    *--dms-get-operating-mode) printf "[qrtr://0] Operating mode retrieved:\\n\\tMode: '$(cat "$SIDE/mode")'\\n\\tHW restricted: 'no'\\n" ;;
    *--dms-set-operating-mode=*) [ ! -e "$SIDE/loud" ] || exit 1
        [ ! -s "$SIDE/slow" ] || { sed -i 1d "$SIDE/slow"; exit 0; }
        printf %s "${*##*=}" > "$SIDE/mode" ;;
esac
"""


class Script(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = top = Path(folder.name)
        self.sys, self.factory, self.side = top / "sys", top / "factory", top / "side"
        self.log, self.wifi = top / "log", top / "wifi"
        self.rproc = self.sys / "bus/platform/devices/4080000.remoteproc/remoteproc/remoteproc1"
        for path in (self.rproc, self.sys / "module/firmware_class/parameters", self.sys / "class/net/wlan0",
                     self.factory / "modem/image", self.factory / "persist", self.side, top / "bin",
                     top / "proc/sys/net/ipv4"):
            path.mkdir(parents=True)
        (self.rproc / "state").write_text("offline\n")
        (self.sys / "class/net/wlan0/address").write_text("00:00:00:00:00:00\n")
        (self.sys / "class/net/wlan0/phy80211").mkdir()
        (self.sys / "class/net/wlan0/phy80211/name").write_text("phy3\n")
        (self.side / "card").write_text(CARD % "session doesn't exist")
        (self.side / "mode").write_text("online")
        self.log.write_text("")
        self.tool("qmicli", QMICLI)
        for name in ("modprobe", "ip", "iw", "nft"):
            self.tool(name, f'#!/bin/sh\necho "{name} $*" >> "$LOG"\n')
        self.tool("sleep", "#!/bin/sh\n")

    def tool(self, name, text):
        path = self.top / "bin" / name
        path.write_text(text)
        path.chmod(0o755)

    def run_step(self, step, good=True):
        env = {"PATH": f"{self.top}/bin:/usr/bin:/bin", "LOG": str(self.log), "SIDE": str(self.side),
               "OPENFLIP_SYS": str(self.sys), "OPENFLIP_FACTORY": str(self.factory),
               "OPENFLIP_FIRMWARE": str(self.top / "fw"), "OPENFLIP_WIFI": str(self.wifi),
               "OPENFLIP_ETC": str(OVERLAY / "etc"), "OPENFLIP_PROC": str(self.top / "proc"),
               "OPENFLIP_TRIES": "2", "OPENFLIP_WARM": str(self.top / "warm"),
               "OPENFLIP_RMTFS": str(self.top / "rmtfs"), "RUNTIME_DIRECTORY": str(self.top / "run")}
        done = subprocess.run(["sh", SCRIPT, step], env=env, capture_output=True, text=True, timeout=20)
        self.assertEqual(done.returncode == 0, good, done.stderr)
        return done.stdout + done.stderr

    def lines(self, start=""):
        return [line for line in self.log.read_text().splitlines() if line.startswith(start)]

    def test_firmware_is_only_what_the_processors_ask_for(self):
        image = self.factory / "modem/image"
        for name in ("modem.mdt", "modem.b00", "mba.mbn", "wcnss.mdt", "wcnss.b01", "keymaster.mdt", "cmnlib.b00"):
            (image / name).write_text(name)
        nested = self.factory / "persist/wlan/prima"
        nested.mkdir(parents=True)
        (nested / NV).write_text("calibration")
        (self.factory / "persist" / NV).write_text("")      # an empty one does not count
        self.run_step("firmware")
        links = self.top / "fw"
        self.assertEqual((self.sys / "module/firmware_class/parameters/path").read_text(), str(links))
        self.assertEqual(sorted(p.name for p in links.iterdir()),
                         ["mba.mbn", "modem.b00", "modem.mdt", "wcnss.b01", "wcnss.mdt", "wlan"])
        self.assertEqual((links / "wlan/prima" / NV).read_text(), "calibration")
        shutil.rmtree(image)
        self.run_step("firmware", good=False)

    def test_the_factorys_copy_stays_as_it_is(self):
        real, served = self.top / "rmtfs", self.top / "run"
        real.mkdir()
        served.mkdir()
        names = ("modemst1", "modemst2", "fsg", "fsc", "tunning")
        for name in names:
            (real / name).write_text(name)
        for _ in range(2):                                  # again after the service restarted
            self.run_step("modem-storage")
            self.assertEqual(sorted(p.name for p in served.iterdir()), sorted(names))
            self.assertEqual((served / "tunning").read_text(), "tunning")
            for name in names:
                (served / name).write_text("the modem's")
        self.assertEqual([(real / name).read_text() for name in names], ["the modem's"] * 4 + ["tunning"])
        (real / "tunning").unlink()
        self.run_step("modem-storage", good=False)

    def test_modem_starts_silent_and_stops(self):
        self.run_step("modem-start")
        self.assertEqual((self.rproc / "state").read_text(), "start\n")
        self.assertEqual(self.lines(), ["modprobe qcom_q6v5_mss", "qmicli --silent -d qrtr://0 --dms-get-operating-mode",
                                        "qmicli --silent -d qrtr://0 --dms-set-operating-mode=low-power"])
        (self.rproc / "state").write_text("running\n")
        self.run_step("modem-stop")
        self.assertEqual((self.rproc / "state").read_text(), "stop\n")
        (self.rproc / "state").write_text("crashed\n")
        self.run_step("modem-stop")
        self.assertEqual((self.rproc / "state").read_text(), "crashed\n")

    def test_program_that_holds_the_sound_of_a_stopped_modem(self):
        """The kernel starts a crashed modem again once the last program let go."""
        held = subprocess.Popen(["sleep", "60"])
        other = subprocess.Popen(["sleep", "60"])
        self.addCleanup(other.wait)
        self.addCleanup(other.kill)
        self.addCleanup(held.kill)
        self.tool("sleep", "#!/bin/sh\nexec /bin/sleep 0.05\n")
        self.tool("ls", f"""#!/bin/sh
cat <<END
/proc/{other.pid}/fd:
total 0
crw-rw-rw-    1 root     root        1,   3 Jan  1 23:35 0
-rw-r--r--    1 root     root          116, Jan  1 23:35 1

/proc/{held.pid}/fd:
total 0
crw-rw-rw-    1 root     root        1,   3 Jan  1 23:35 0
crw-rw----    1 root     audio     116,  16 Jan  1 23:35 7
crw-rw----    1 root     audio     116,  33 Jan  1 23:35 8
END
""")
        (self.rproc / "state").write_text("crashed\n")
        kernel = threading.Thread(target=lambda: (held.wait(), (self.rproc / "state").write_text("running\n")))
        kernel.start()
        self.assertIn("kept the sound", self.run_step("modem-stop"))
        kernel.join()
        self.assertEqual(held.returncode, -9)
        self.assertIsNone(other.poll())
        self.assertEqual((self.rproc / "state").read_text(), "stop\n")

    def test_modem_that_stays_loud_or_mute_is_an_error(self):
        (self.side / "loud").touch()
        self.assertIn("transmitter", self.run_step("modem-start", good=False))
        (self.side / "mute").touch()
        self.assertIn("answer", self.run_step("modem-start", good=False))
        shutil.rmtree(self.sys / "bus")
        self.assertIn("no modem processor", self.run_step("modem-start", good=False))

    def test_flight_mode_makes_sure_that_the_modem_is_silent(self):
        self.tool("systemctl", '#!/bin/sh\necho "systemctl $*" >> "$LOG"\nexit 1\n')
        asked, told = ("qmicli --silent -d qrtr://0 --dms-" + word for word in ("get-operating-mode", "set-operating-mode=low-power"))
        self.run_step("modem-quiet")                         # its processor is off
        self.assertEqual(self.lines(), [])
        (self.rproc / "state").write_text("running\n")
        self.run_step("modem-quiet")
        self.assertEqual(self.lines(), [asked, told, asked])
        self.log.write_text("")
        self.run_step("modem-quiet")                         # it is silent already
        self.assertEqual(self.lines(), [asked])
        # It takes a while, or doesn't listen the first two times.
        (self.side / "mode").write_text("online")
        (self.side / "slow").write_text("\n\n")
        self.run_step("modem-quiet")
        self.assertEqual((self.side / "mode").read_text(), "low-power")
        self.assertEqual(self.lines("systemctl"), [])
        # It never does, or doesn't answer.
        for fault in ("loud", "mute"):
            (self.side / "mode").write_text("online")
            (self.side / fault).touch()
            self.log.write_text("")
            self.run_step("modem-quiet")
            self.assertEqual(self.lines("systemctl"), ["systemctl --no-block --job-mode=fail restart openflip-modem.service"])

    def test_data_channel_and_card_are_chosen_without_a_pin(self):
        self.run_step("modem-ready")
        chosen = [line for line in self.lines() if "provisioning" in line]
        self.assertEqual(chosen, ["qmicli --silent -d qrtr://0 --uim-change-provisioning-session=slot=2,activate=yes,"
                                  "session-type=primary-gw-provisioning,aid=A0:00:00:00:87:10:02:FF"])
        self.assertEqual(len([line for line in self.lines() if "--dpm-open-port=" in line]), 1)
        self.log.write_text("")
        self.run_step("modem-ready")                         # nothing left to do
        self.assertFalse([line for line in self.lines() if "provisioning" in line or "dpm" in line])
        self.assertNotRegex(SCRIPT.read_text(), r"verify-pin|unblock-pin|set-pin|change-pin")

    def test_no_card_is_no_error(self):
        (self.side / "card").write_text(CARD.split("Slot [2]")[0] % "session doesn't exist")
        self.run_step("modem-ready")
        self.assertFalse([line for line in self.lines() if "provisioning" in line])

    def test_radio_processor_whose_calibration_does_not_end(self):
        load = ["modprobe -a wcnss_ctrl wcn36xx btqcomsmd", "modprobe qcom_wcnss_pil"]
        self.tool("dmesg", '#!/bin/sh\necho "$(cat "$SIDE/dmesg")"\n')
        (self.side / "dmesg").write_text("wcnss_ctrl: expected cold boot completion\n")
        self.run_step("wcnss-start")
        self.assertEqual(self.lines(), load + ["modprobe -r qcom_wcnss_pil", "modprobe qcom_wcnss_pil"])
        self.log.write_text("")
        self.run_step("wcnss-start")                         # the line stays in the log
        self.assertEqual(self.lines(), load)
        (self.top / "warm").unlink()
        (self.side / "dmesg").write_text("wcnss_ctrl: cold boot complete\n")
        self.log.write_text("")
        self.run_step("wcnss-start")
        self.assertEqual(self.lines(), load)
        self.assertTrue((self.top / "warm").exists())
        # No interface at all: the unit that waits for it tells the owner.
        (self.top / "warm").unlink()
        shutil.rmtree(self.sys / "class/net/wlan0")
        self.run_step("wcnss-start")
        self.assertFalse((self.top / "warm").exists())

    def test_wifi_address(self):
        known = self.factory / "persist/wlan_mac.bin"
        known.write_text("Intf0MacAddress=0011AAbb22CC\nIntf1MacAddress=0011AAbb22CD\nEND\n")
        out = self.run_step("wifi-prepare")
        self.assertEqual(self.lines("ip"), ["ip link set dev wlan0 address 00:11:AA:bb:22:CC"])
        self.assertEqual(out, "")
        self.assertEqual(self.lines("iw"), ["iw phy phy3 wowlan enable any"])   # or each sleep leaves the network
        config = self.wifi / "networks.conf"
        self.assertEqual(config.stat().st_mode & 0o777, 0o600)
        self.assertIn("update_config=1", config.read_text())
        config.write_text("kept")
        made_up = []
        for content in ("Intf0MacAddress=000000000000\nEND\n", "Intf0MacAddress=0111AABB22CC\n", "", None):
            if content is None:
                known.unlink()
            else:
                known.write_text(content)
            self.log.write_text("")
            self.run_step("wifi-prepare")
            made_up += self.lines("ip")
        self.assertEqual(len(set(made_up)), 1, "the made-up address changed")
        self.assertRegex(made_up[0], r"^ip link set dev wlan0 address 02(:[0-9a-f]{2}){5}$")
        self.assertEqual(config.read_text(), "kept")
        (self.sys / "class/net/wlan0/address").write_text("02:00:00:00:00:01\n")
        self.log.write_text("")
        self.run_step("wifi-prepare")
        self.assertEqual(self.lines("ip"), [])

    def test_hotspot(self):
        (self.sys / "class/net/wlan0/address").write_text("02:00:00:00:00:01\n")
        self.run_step("hotspot-start")
        forward = self.top / "proc/sys/net/ipv4/ip_forward"
        self.assertEqual(forward.read_text(), "1\n")
        self.assertEqual(self.lines()[:4], [
            "ip link set dev wlan0 down", "iw dev ap0 del",
            "iw dev wlan0 interface add ap0 type __ap addr 02:00:00:00:00:01",
            f"nft -f {OVERLAY}/etc/nftables/openflip-hotspot.nft"])
        self.run_step("hotspot-stop")
        self.assertEqual(forward.read_text(), "0\n")
        self.assertEqual(self.lines()[4:], ["nft delete table inet openflip_hotspot", "iw dev ap0 del"])


class System(unittest.TestCase):
    """The overlay as it lies in the tree."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        shutil.copytree(OVERLAY, self.root, dirs_exist_ok=True, symlinks=True)

    def test_units_are_valid_and_nothing_runs_at_boot(self):
        units = self.root / "usr/lib/systemd/system"
        # The packages' own units, as far as they matter here.
        for name, command in (("ModemManager", "/usr/sbin/ModemManager"), ("bluetooth", "/usr/sbin/bluetoothd"),
                              ("rmtfs", "/usr/bin/rmtfs -r -P -s"), ("wpa_supplicant", "/usr/sbin/wpa_supplicant -u"),
                              ("systemd-networkd", "/usr/bin/rmtfs"), ("systemd-networkd-wait-online", "/usr/bin/rmtfs"),
                              ("systemd-resolved", "/usr/bin/rmtfs"), ("systemd-timesyncd", "/usr/bin/rmtfs")):
            (units / f"{name}.service").write_text(
                f"[Service]\nExecStart={command}\n[Install]\nWantedBy=multi-user.target\n")
        for name in ("sysinit", "basic", "shutdown", "local-fs", "local-fs-pre", "umount", "multi-user"):
            (units / f"{name}.target").write_text("[Unit]\nDefaultDependencies=no\n")
        for name in ("bin/sh", "usr/sbin/ModemManager", "usr/sbin/bluetoothd", "usr/sbin/modprobe",
                     "usr/sbin/wpa_supplicant", "usr/bin/rmtfs"):
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("#!/bin/sh\n")
            path.chmod(0o755)
        ours = ["ModemManager.service", "bluetooth.service", "openflip-firmware.service", "openflip-hotspot.service",
                "openflip-modem.service", "openflip-rmtfs.service", "openflip-wcnss.service", "openflip-wifi.service",
                "run-factory-modem.mount", "run-factory-persist.mount"]
        for unit in ours:
            done = subprocess.run(["systemd-analyze", f"--root={self.root}", "verify", "--man=no",
                                   "--generators=no", unit], capture_output=True, text=True)
            self.assertEqual((done.returncode, done.stdout + done.stderr), (0, ""), unit)
        subprocess.run(["systemctl", f"--root={self.root}", "preset-all"], check=True, capture_output=True)
        enabled = {path.name for path in (self.root / "etc/systemd/system").rglob("*") if path.is_symlink()}
        # The sound DSP is in the modem. So this one starts with the phone, its transmitter off.
        self.assertEqual(enabled & {*ours, "rmtfs.service", "wpa_supplicant.service"}, {"openflip-modem.service"})
        self.assertFalse([name for name in enabled if re.match("systemd-(networkd|resolved|timesyncd)", name)])
        # A network must not start it while the owner sets the clock.
        self.assertIn("\nConditionPathExists=!/var/lib/openflip/device/clock-by-hand\n",
                      (UNITS / "systemd-timesyncd.service.d/openflip.conf").read_text())
        self.assertIn('"%s/clock-by-hand"', (ROOT / "native/device/radio.c").read_text())
        for name in ("rmtfs", "wpa_supplicant"):             # empty means masked
            self.assertEqual((OVERLAY / f"etc/systemd/system/{name}.service").stat().st_size, 0)

    def test_modem_order(self):
        text = {name: (UNITS / f"openflip-{name}.service").read_text() for name in
                ("modem", "rmtfs", "wifi", "hotspot", "wcnss")}
        for key in ("Requires", "After"):                    # so it starts later and stops earlier
            self.assertRegex(text["modem"], rf"(?m)^{key}=.*openflip-rmtfs\.service")
        for name in ("rmtfs", "wcnss"):
            self.assertIn("StopWhenUnneeded=yes", text[name])
        # It carries the sound and stays, but multi-user.target doesn't wait for it.
        self.assertNotIn("StopWhenUnneeded", text["modem"])
        self.assertRegex(text["modem"], r"(?m)^After=.*multi-user\.target$")
        # Nobody else would start it again after a start that failed.
        self.assertIn("Restart=on-failure\n", text["modem"])
        self.assertIn("Conflicts=openflip-hotspot.service", text["wifi"])
        self.assertIn("Conflicts=openflip-wifi.service", text["hotspot"])
        self.assertEqual([name for name in text if "[Install]" in text[name]], ["modem"])

    def test_only_the_modems_own_partitions_can_be_written(self):
        unit = (UNITS / "openflip-rmtfs.service").read_text()
        self.assertEqual(sorted(re.findall(r"^DeviceAllow=(\S+) rw$", unit, re.M)), [
            "/dev/qcom_rmtfs_mem1", "/dev/rmtfs/fsc", "/dev/rmtfs/fsg", "/dev/rmtfs/modemst1", "/dev/rmtfs/modemst2"])
        self.assertIn("DevicePolicy=closed", unit)
        self.assertEqual(re.findall(r"^DeviceAllow=(\S+) r$", unit, re.M), ["/dev/rmtfs/tunning"])
        self.assertRegex(unit, r"(?m)^ExecStart=/usr/bin/rmtfs -P -o /run/openflip-rmtfs$")
        rules = (OVERLAY / "usr/lib/udev/rules.d/61-openflip-radio.rules").read_text()
        named = dict(re.findall(r'ATTRS\{type\}=="MMC", ENV\{ID_PART_ENTRY_NAME\}=="([^"]+)", SYMLINK\+="(\w+)/', rules))
        self.assertEqual(named, {"modem|persist": "factory", "modemst1|modemst2|fsg|fsc|tunning": "rmtfs"})
        self.assertEqual(rules.count("SYMLINK"), 2)
        for name, options in (("modem", "ro,nosuid,nodev,noexec"), ("persist", "ro,noload,nosuid,nodev,noexec")):
            self.assertIn(f"\nOptions={options}", (UNITS / f"run-factory-{name}.mount").read_text())

    @unittest.skipUnless(os.geteuid() == 0, "needs a second user")
    def test_bus_rules(self):
        network = subprocess.run(["id", "-u", "systemd-network"], capture_output=True, text=True).stdout.strip()
        config, address = self.root / "bus.conf", f"unix:path={self.root}/bus"
        packages = self.root / "packages"
        packages.mkdir()
        for name in ("org.freedesktop.ModemManager1", "org.bluez", "org.freedesktop.GeoClue2"):
            (packages / f"{name}.conf").write_text(
                f'<busconfig><policy context="default"><allow send_destination="{name}"/></policy>'
                f'<policy user="root"><allow own="{name}"/></policy></busconfig>')
        shutil.copy(ROOT / "native/device/org.openflip.Device1.conf", packages)
        rules = self.root / "etc/dbus-1/system.d/openflip-radio.conf"
        self.assertIn('user="geoclue"', rules.read_text())
        rules.write_text(rules.read_text().replace('user="geoclue"', 'user="games"'))   # one that this computer has
        config.write_text(f"""<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>system</type><listen>{address}</listen><auth>EXTERNAL</auth>
<policy context="default"><allow user="*"/><deny own="*"/><deny send_type="method_call"/>
<allow send_type="signal"/><allow send_requested_reply="true" send_type="method_return"/>
<allow send_requested_reply="true" send_type="error"/><allow receive_type="method_call"/>
<allow receive_type="method_return"/><allow receive_type="error"/><allow receive_type="signal"/>
<allow send_destination="org.freedesktop.DBus"/></policy>
<includedir>{packages}</includedir><includedir>{self.root}/etc/dbus-1/system.d</includedir></busconfig>""")
        for path in (self.root, self.root / "etc", self.root / "etc/dbus-1"):
            path.chmod(0o755)
        bus = subprocess.Popen(["dbus-daemon", f"--config-file={config}", "--nofork", "--nopidfile"],
                               stderr=subprocess.DEVNULL)
        self.addCleanup(bus.wait)
        self.addCleanup(bus.terminate)
        for _ in range(100):
            if (self.root / "bus").exists():
                break
            time.sleep(0.05)
        env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address)
        def refused(user, name, method, *rest):
            done = subprocess.run(["dbus-send", "--system", "--print-reply=literal", "--reply-timeout=300", f"--dest={name}", "/",
                                   method, *rest], env=env, user=user, group=65534, capture_output=True, text=True)
            return "AccessDenied" in done.stderr
        # Only root reaches the modem, Bluetooth and the place.
        for name in ("org.freedesktop.ModemManager1", "org.bluez", "org.freedesktop.GeoClue2"):
            # It owns the name and never answers.
            owner = subprocess.Popen([sys.executable, "-c", "import dbus, sys, time\n"
                                      "dbus.SystemBus().request_name(sys.argv[1])\nprint(flush=True)\n"
                                      "time.sleep(60)", name], env=env, stdout=subprocess.PIPE)
            self.addCleanup(owner.communicate)
            self.addCleanup(owner.kill)
            self.assertEqual(owner.stdout.readline(), b"\n")
            for user in (0, 65534):
                self.assertEqual(refused(user, name, "org.freedesktop.DBus.Peer.Ping"), user > 0, (name, user))
        # GeoClue learns which mast it is, and no more.
        modem, place = "org.freedesktop.ModemManager1", "org.freedesktop.ModemManager1.Modem.Location"
        for method, no in (("org.freedesktop.DBus.ObjectManager.GetManagedObjects", False), (f"{place}.GetLocation", False),
                           (f"{place}.Setup", False), (f"{place}.SetSuplServer", True), (f"{modem}.Modem.Enable", True),
                           (f"{modem}.Modem.Messaging.List", True), (f"{modem}.Modem.Simple.Connect", True),
                           ("org.freedesktop.DBus.Properties.GetAll", True)):
            self.assertEqual(refused("games", modem, method), no, method)
        # The device service hears from systemd-networkd, which is not root.
        if not network:
            self.skipTest("no user systemd-network")
        device = subprocess.Popen([sys.executable, "-c", "import dbus, dbus.mainloop.glib\n"
                                   "from gi.repository import GLib\n"
                                   "bus = dbus.SystemBus(mainloop=dbus.mainloop.glib.DBusGMainLoop())\n"
                                   "bus.request_name('org.openflip.Device1')\n"
                                   "bus.add_signal_receiver(lambda: print('heard', flush=True), 'Changed', 'a.b')\n"
                                   "bus.get_name_owner('org.openflip.Device1')\nprint('ready', flush=True)\n"
                                   "GLib.timeout_add(5000, lambda: print('silence', flush=True))\n"
                                   "GLib.MainLoop().run()"], env=env, stdout=subprocess.PIPE, text=True)
        self.addCleanup(device.communicate)
        self.addCleanup(device.kill)
        self.assertEqual(device.stdout.readline(), "ready\n")
        subprocess.run(["dbus-send", "--system", "--type=signal", "/", "a.b.Changed"], env=env, check=True,
                       user=int(network))
        self.assertEqual(device.stdout.readline(), "heard\n")


if __name__ == "__main__":
    unittest.main()
