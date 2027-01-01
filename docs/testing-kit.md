# OpenFlip local testing kits

**Simulation only. Never flash these files to a phone.** The two kits run independently on a PC. Keep them private. They have no handset drivers validated on a Nokia 2720 Flip and provide no real calls or emergency service.

Extract the entire ZIP to a new folder. In Linux or WSL, run `sha256sum -c SHA256SUMS` from that folder to check the contents. These checksums detect accidental corruption. They do not authenticate a release.

## OpenFlip-simulator.zip

Open `index.html` in a desktop browser. If local storage is restricted, run `python -m http.server 2720 --bind 127.0.0.1` from the extracted folder and visit [the local simulator](http://127.0.0.1:2720).

1. Press Enter to open Tools. Move down to Messages. Press F to close the lid, I to simulate a call, F to open, A to answer and Esc to end. Check that Messages remains selected.
2. Press Esc to reach Home. Use E for Camera and Backspace to return. No photo is saved.
3. Press Up from Home and select Matrix for code rain, One Bit for the stippled e-ink look or Minimal for quiet monochrome. Check that controls stay in the same place across all three.
4. With no call active, click the top-left OpenFlip icon to replay the ASCII splash on the main screen. Press F to close the flip, then click the icon again to check the cover. If the cover is asleep, wake it with a volume key. Press F to reopen.
5. In Tools, open Browser and type an address. OK previews the destination. **Open site** opens the real website in your desktop browser. The simulator has no embedded WPE engine.

On Matrix Home, check that the date sits between Tools and Camera. Letters print in place and occasionally change. A bright green head should stay visible as it travels through the time. Look for a brief pulse around each clock character it hits. The character should dim immediately to a softer green, then darken with each step of that column. Empty cells must stay black.

Columns advance independently every 74–126 ms. Each head keeps one of four brightness levels for its trip down the screen. Look for occasional changes in the middle of a visible trail while most letters stay still.

Watch the bottom edge of the digits. After seven column advances, a connected strip of two or three letters can flare for two frames, drop out and start another streak. Only one strip can detach at a time. Each vacated position fades to black in four frames and stays dark until the next head arrives. Add `?rain=fall` to the simulator URL to compare the mode where all letters move and no extra streaks form.

Press F on Matrix Home. Only rain and the time should appear on the 240 × 240 cover, with rain reaching the top and bottom rows. The animation should stop when the cover goes dark after eight seconds. Wake it with either volume key and reopen the lid to check that the status bar, date and softkeys return. Reduced motion keeps both screens still.

Font licences are included in the `fonts/` folder. Reset clears simulator bookmarks and theme preferences.

## OpenFlip-armv7-qemu.zip

Use Linux or WSL with Bash, GNU coreutils and `qemu-system-arm`. In the extracted folder run these commands as a regular user.

```sh
bash scripts/qemu.sh "$PWD" early
bash scripts/qemu.sh "$PWD" systemd
```

The first boot should report `OPENFLIP_EARLY_OK`. The second should report `OPENFLIP_LVGL_OK` and `OPENFLIP_SMOKE_OK`. Each test ends with a power-down and leaves a serial log in the extracted folder. The native display test runs in memory. It has no interactive window.

## Rebuild from the checkout

Run `python scripts/package-sim.py` for the browser kit. To include the separate ARM kit, run the early and smoke tests in Linux first, then `python3 scripts/package-sim.py --work "$HOME/.cache/openflip"`. The script writes ZIP files under `out/` and checks that each guest log passed and is at least as recent as its images.
