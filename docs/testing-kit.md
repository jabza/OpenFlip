# OpenFlip local testing kits

**Simulation only. Never flash these files to a phone.** The two kits run independently on a PC. Keep them private. They have no handset drivers validated on a Nokia 2720 Flip and provide no real calls or emergency service.

Extract the entire ZIP to a new folder. In Linux or WSL, run `sha256sum -c SHA256SUMS` from that folder to check the contents. These checksums detect accidental corruption. They do not authenticate a release.

## OpenFlip-simulator.zip

Open `index.html` in a desktop browser. It runs the phone's own screens and needs no server or network. [Development](development.md#interactive-simulator) lists the keys and things to try.

1. Press Enter for Tools and move down a few rows. Press F to close the phone, I for a call, F to open it, A to answer and Esc to end. The same row is still selected.
2. Under Theme, try all three. Nothing moves to another place and every row stays readable.
3. In Settings, Lock, set a PIN. Press F twice, enter a wrong PIN and then the right one.
4. Press F on Home with the Matrix theme. The rain reaches every edge of the outside display. It goes dark after six seconds, and a volume key lights it again.
5. Reload the page. The theme and the PIN are still there. **Erase** removes them.

The licences are in `licences/`.

## OpenFlip-armv7-qemu.zip

Use Linux or WSL with Bash, GNU coreutils and `qemu-system-arm`. In the extracted folder run these commands as a regular user.

```sh
bash scripts/qemu.sh "$PWD" early
bash scripts/qemu.sh "$PWD" systemd
```

The first boot should report `OPENFLIP_EARLY_OK`. The second should report `OPENFLIP_LVGL_OK` and `OPENFLIP_SMOKE_OK`. Each test ends with a power-down and leaves a serial log in the extracted folder. The native display test runs in memory. It has no interactive window.

## Rebuild from the checkout

Run `python scripts/package-sim.py` for the browser kit. To include the separate ARM kit, run the early and smoke tests in Linux first, then `python3 scripts/package-sim.py --work "$HOME/.cache/openflip"`. The script writes ZIP files under `out/` and checks that each guest log passed and is at least as recent as its images.
