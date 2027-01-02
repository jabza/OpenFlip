"""phone-check.sh air goes on air only after the modem said that it holds no SIM
card, and phone-check.sh place never does. python3 -B tests/phone-check-air.py"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

CHECK = Path(__file__).resolve().parents[1] / "board/nokia-beatles/handset/rootfs-test/usr/libexec/openflip/phone-check.sh"
# The modem's answers about its cards come from the file "cards", one line for each question
# and the last one for ever. "-" is no answer.
TOOLS = {
    "qmicli": """
case "$*" in
    *--uim-get-card-status) read -r now < cards; [ "$(wc -l < cards)" = 1 ] || { sed 1d cards > left; mv left cards; }
        [ "$now" != - ] || exit 1
        for state in $now; do printf "Slot [1]:\\n\\tCard state: '$state'\\n"; done ;;
    *--dms-get-operating-mode) printf "\\tMode: '$(tail -n 1 modes 2> /dev/null || echo low-power)'\\n" ;;
    *--nas-get-signal-info) printf "LTE:\\n\\tRSRP: '-95 dBm'\\n" ;;
    *--dms-set-operating-mode=*) echo "${*##*=}" >> modes ;;
esac""",
    # The service for calls puts the modem on air.
    "busctl": """
case "$*" in
    "call org.openflip.Phone1 /org/openflip/Phone1 org.openflip.Phone1 Radio b true") echo online >> modes ;;
    "call org.openflip.Phone1 /org/openflip/Phone1 org.openflip.Phone1 Radio b false") echo low-power >> modes ;;
    *) exit 1 ;;
esac""",
    "systemctl": """
case "$*" in
    "cat openflip-rmtfs") echo "ExecStart=/usr/bin/rmtfs -P -r -o x" ;;
    "stop openflip-modem") echo stopped >> modes ;;
    "show -p ActiveState --value ModemManager") echo inactive ;;
esac""",
    "openflip-device": """
case "$*" in
    "set radio flight "*) ;;
    "set radio cellular "*) echo turned-back >> modes ;;
    location) echo "51.50330 -0.11960 within 25 m, 0 s old"; echo $$ > looks; exec /bin/sleep 20 ;;
    *) echo 'cellular failed'; echo 'wifi online'
       if kill -0 "$(cat looks)" 2> /dev/null; then echo 'location online'; else echo 'location off'; fi ;;
esac""",
    "journalctl": "if [ -e looks ]; then echo 'location: a place from satellites after 41 s, 9 heard, the best at 38 dB'; fi",
    "mmcli": "", "sleep": ""}


class Air(unittest.TestCase):
    def air(self, *cards, may=True, part="air"):
        """(what the modem was told, what the check says)"""
        with tempfile.TemporaryDirectory(prefix="openflip-air-") as folder:
            for name, text in TOOLS.items():
                Path(folder, name).write_text("#!/bin/sh\n" + text + "\n")
                Path(folder, name).chmod(0o755)
            Path(folder, "cards").write_text("\n".join(cards) + "\n")
            if may:
                Path(folder, "openflip-may-transmit").touch()
            text = CHECK.read_text()
            functions = text[text.index("out=/run/"):text.index("sleeps()")]
            script = functions.replace("/run/", folder + "/").replace("sh /usr/libexec/openflip/test-locked.sh", "true") + f"\n{part}_part\n"
            done = subprocess.run(["sh", "-c", script], cwd=folder, capture_output=True, text=True, timeout=60,
                                  env=dict(os.environ, PATH=f"{folder}:{os.environ['PATH']}"))
            modes = Path(folder, "modes")
            return modes.read_text().split() if modes.exists() else [], done.stdout

    def test_without_a_card(self):
        for cards in (["absent"], ["absent absent"], ["-", "-", "-", "absent"]):
            modes, said = self.air(*cards)
            self.assertEqual(modes, ["online", "low-power", "online"], said)
            self.assertIn("PASS masts LTE RSRP -95 dBm", said)
            self.assertIn("PASS satellites a place from satellites after 41 s, 9 heard, the best at 38 dB", said)
            for name in ("on-air", "flight-mode", "flight-mode-stays", "on-air-again"):
                self.assertIn(f"PASS {name} ", said)

    def test_with_a_card_or_without_an_answer(self):
        for cards in (["present"], ["-"], ["error"], ["absent present"], ["absent error"], ["absent unknown"], ["-", "-", "present"]):
            modes, said = self.air(*cards)
            self.assertEqual(modes, ["stopped"], f"{cards}: {said}")
            self.assertIn("FAIL", said)

    def test_place_keeps_the_transmitter_off(self):
        modes, said = self.air("absent", part="place", may=False)
        self.assertEqual(modes, [], said)
        self.assertRegex(said, r"PASS place-nearby online after \S+ s, good to 25 m\n")
        for name in ("place-silent", "satellites", "place-silent-after"):
            self.assertIn(f"PASS {name} ", said)
        self.assertNotIn("51.5", said)
        # With a card it ends before it looks.
        modes, said = self.air("present", part="place")
        self.assertEqual(modes, ["stopped"], said)
        self.assertNotIn("satellites", said)

    def test_without_the_owners_yes(self):
        self.assertEqual(self.air("absent", may=False)[0], [])


if __name__ == "__main__":
    unittest.main()
