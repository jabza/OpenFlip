# OpenFlip local testing kits

**Simulation only. Never flash these files to a phone.** The two kits run independently on a PC. Keep them private. They have no handset drivers validated on a Nokia 2720 Flip and provide no real calls or emergency service.

Extract the entire ZIP to a new folder. In Linux or WSL, run `sha256sum -c SHA256SUMS` from that folder to check the contents. These checksums detect accidental corruption. They do not authenticate a release.

## OpenFlip-simulator.zip

Open `index.html` in a desktop browser. If local storage is restricted, run `python -m http.server 2720 --bind 127.0.0.1` from the extracted folder and visit [the local simulator](http://127.0.0.1:2720).

1. Press Enter to open Tools. Move down to Messages. Press F to close the lid, I to simulate a call, F to open, A to answer and Esc to end. Check that Messages remains selected.
2. Press Esc to reach Home. Q opens Tools and E opens Camera. Inside either screen, the left softkey (Q) goes back and the right softkey (E) performs the action shown on the right. No photo is saved.
3. Press Up from Home and select Matrix for code rain, One Bit for the stippled e-ink look or Minimal for quiet monochrome. Check that controls stay in the same place across all three.
4. With no call active, click the top-left OpenFlip icon to replay the solid Prompt splash on the main screen. Press F to close the flip, then click the icon again to check the cover. If the cover is asleep, wake it with a volume key. Press F to reopen.
5. In Tools, open Browser and type an address. While editing, Alt+Q goes back and Alt+E selects Go, so Q and E remain available for typing. Backspace deletes one character. OK previews the destination. **Open site** opens the real website in your desktop browser. The simulator has no embedded WPE engine.
6. In Browser or Wikipedia search, tap the simulated phone's 2 key twice for **b**, then hold it for half a second to add **2**. The PC number pad works the same way with Num Lock on. The keyboard's top number row types digits directly. Use the phone's # key to change mode.

On Matrix Home, check that the date sits between Tools and Camera. Watch a single stroke of a digit as a bright green tip crosses it. The stroke should flare briefly, fade through lighter and darker greens and return to ordinary rain for the last quarter of the pass. The upper-left edge should catch more light than the lower-right edge. Look for occasional letter changes and a one-pixel shimmer as characters fade. Neither should restart the highlight.

On both screens, the colon dots should linger through the final quarter of each trail, then disappear in the gaps. Even the brightest passing tip should leave the row between the dots completely black. The first flash should keep its original green. Watch for a subtle shift towards a more saturated green as the clock characters dim.

Each column advances at a steady pace of 70–118 ms per row. The spacing between tips varies from 13 to 32 rows. Some trails run into the next head and others leave up to six black rows. Each tip has one of four brightness levels and two progressively dimmer characters behind it. Follow a tip through a digit. Its green should stay the same while the edge of the character lights up briefly.

Watch the bottom edge of the digits. After seven column advances, a connected strip of two or three letters can flare for two frames, drop out and start another streak. Only one strip can detach at a time. Each vacated position fades to black in four frames and stays dark until the next head arrives. Add `?rain=fall` to the simulator URL to compare the mode where all letters move and no extra streaks form.

Press F on Matrix Home. Only rain and the time should appear on the 240 × 240 cover, with rain reaching the top and bottom rows. The animation should stop when the cover goes dark six seconds after the first frame. Press a volume key while lit to reset the timer. Wake it with either volume key and reopen the lid to check that the status bar, date and softkeys return. Reduced motion keeps both screens still.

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
