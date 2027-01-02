# Contributing to OpenFlip

Bug reports, test results, fixes and ideas are all welcome. For anything large, open an issue first so we can agree on the approach.

## Good places to start

- **Use the [simulator](README.md#try-it)** and report whatever feels slow, unclear or wrong.
- **Own a 2720 Flip?** Tell us your model number (TA-…), firmware version and carrier. Don't flash anything yet.
- **Know Qualcomm phones?** Calls, sound, standby and the camera need the most help. Start with the [hardware notes](docs/README.md#phone-hardware).

## What fits

OpenFlip is a [tool phone](README.md#philosophy). A change fits if it:

- works with the keypad alone, in every theme
- keeps calls, texts and alarms independent of the browser
- treats websites the same wherever that works, and uses no unofficial clients. The exception is [Messages](docs/messages.md), since Signal has no site and nobody should need a second phone for either network. A site that doesn't fit the phone may get a [small style sheet or a few lines of script](docs/web-tool-host.md#what-a-site-learns-about-the-phone) that hide, widen or choose among what the site itself offers
- costs nothing when it isn't in use

## Making a change

1. Fork the repository and create a branch.
2. Keep the change small, and add a test if behaviour changes.
3. Run `make test` for the simulator. For native code, also run `make frames`. [Development and testing](docs/development.md) covers the setup.
4. If you changed a text on a screen, run `python3 scripts/lang.py` and add the [translations](docs/interface-design.md#languages). A correction to one is welcome too. Edit `lang/*.po` and run the script.
5. In the pull request, say what you tested and where: simulator, emulator or phone. For a visual change, add a screenshot.

Update the docs in the same pull request. Say only what has been tested, and keep emulator results apart from phone results.

## Keep private things out

Everything here is public, including old commits. Never commit or attach:

- IMEI or serial numbers, phone numbers or SIM details
- Wi-Fi names, passwords or unedited logs
- firmware, partition dumps or backups from a phone
- signing keys

## Licensing

Your contribution is licensed under [GPL-3.0](LICENSE), or GPL-2.0 for kernel code. If you bring in someone else's work, check that its license allows it and add it to [THIRD-PARTY.md](THIRD-PARTY.md).
