# OpenFlip

**A tool phone. Useful, not distracting.**

OpenFlip is an open-source Linux operating system for the 2019 Nokia 2720 Flip. It replaces KaiOS with a fast native interface, a current kernel and a real browser engine, so a good piece of old hardware can be a good phone again.

![Four OpenFlip screens: the Matrix home screen, the Tools list in One Bit, the Minimal home screen with its signs for a missed call and a message, and the cover display with the newest notice](docs/images/screens.png)

> [!WARNING]
> OpenFlip is in development and there is no release to install yet. It can't make calls. Don't flash test builds, and keep another phone for anything that matters.

## Philosophy

- **A phone first.** Calls, texts and alarms are native. They never wait for a web page, and they keep working if the browser crashes.
- **Useful, not distracting.** Open the flip, do the thing, close it. No feeds, no app store, nothing competing for your attention.
- **Enough for modern life.** Uber, maps, train tickets and other essentials run from their own websites. [Messages](docs/messages.md) has texts, Signal and Telegram in one place.
- **Made for keys.** Everything works with the keypad and one hand. A pointer is only there for the rare web page that wants something dragged.
- **Old hardware, current software.** Two 1.1 GHz cores and 512 MB of memory are plenty when nothing is wasted.
- **Yours.** Read it, change it, fix it, keep it running.

## Status

The goal is [version 1.0.0](docs/roadmap.md): one release, good enough to be a daily phone. Development happens on the international model, TA-1168. Test builds run from memory and leave the phone's storage alone.

| | |
|---|---|
| **Works on the phone** | Both screens, keypad, lid, USB, Wi-Fi, opening a live website |
| **In progress** | Calls, texts, mobile data, sound, camera, starting without a PC, signed updates |
| **Not tested** | Other 2720 Flip models, GPS, Bluetooth, dual SIM |

## Try it

The simulator runs the phone's own screens in a desktop browser. You don't need a phone.

```sh
git clone https://github.com/jabza/OpenFlip
cd OpenFlip
pip install ziglang
python scripts/simulator.py
```

Open [localhost:2720](http://127.0.0.1:2720). Use the arrow keys and Enter to move around, F to close the flip and I for an incoming call.

To build the system and boot it in an emulator, follow [Development and testing](docs/development.md). To run it on a prepared TA-1168, follow the [RAM-boot quick start](docs/ram-boot.md).

## How it works

| Part | Built with | Runs |
|---|---|---|
| System | Linux 6.18 LTS, systemd, Buildroot | Always |
| Home, Tools and phone screens | C and [LVGL](https://lvgl.io) | Whenever the phone is awake |
| Browser and web apps | [Our fork of WPE WebKit](https://github.com/jabza/webkit-wpe-arm32) for 32-bit ARM | Only while you use them |

The [architecture guide](docs/architecture.md) explains how the parts fit together.

| Folder | Contents |
|---|---|
| [`native/`](native) | The interface, phone service and browser host |
| [`simulator/`](simulator) | The desktop simulator |
| [`board/`](board), [`configs/`](configs) | Drivers, kernel settings and Buildroot configuration |
| [`webkit/`](webkit) | Browser engine version and build settings |
| [`scripts/`](scripts), [`tests/`](tests) | Build tools and tests |
| [`docs/`](docs/README.md) | Guides, design notes and hardware findings |

## Contributing

Help is welcome, especially from anyone with a 2720 Flip, another model number or a carrier we haven't tried. Start with [CONTRIBUTING.md](CONTRIBUTING.md).

## Thanks

[Bananarchy](https://code.luxferre.top/luxferre/bananarchy) and [msm8916-mainline](https://github.com/msm8916-mainline) did much of the groundwork for Linux on this phone. The Matrix rain comes from [OpenX6X00](https://github.com/Guru-RF/OpenX6X00).

## License

OpenFlip is licensed under [GPL-3.0](LICENSE). Kernel code is GPL-2.0, and fonts and other third-party parts keep [their own licenses](THIRD-PARTY.md).

OpenFlip is an independent project. It isn't connected with Nokia, HMD or KaiOS Technologies.
