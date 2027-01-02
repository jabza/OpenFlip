# OpenFlip documentation

New here? Read the [README](../README.md), then the [architecture guide](architecture.md).

## Start here

- [Architecture](architecture.md): what runs when, and how calls interrupt the browser
- [Roadmap to 1.0.0](roadmap.md): what has to work, and how we test it
- [Development and testing](development.md): set up, build, emulate and test
- [Simulator and emulator kits](testing-kit.md): controls and things to try
- [Interface design](interface-design.md): the grid, the keys and the themes every screen follows
- [Compared with KaiOS](kaios-comparison.md): what changes for the owner

## On the phone

- [RAM-boot quick start](ram-boot.md): run a build on a prepared TA-1168 without touching its storage
- [First boot](handset-boot.md): identifying, backing up and booting the phone
- [The phone's image](image.md): what goes in, and how to build and test it
- [The start of the phone](boot.md): the system, the owner's data and a factory reset
- [Preservation](preservation.md): what must stay on the phone, and the private backup
- [Wi-Fi and first run](wifi-handset-trial.md)
- [Web apps on the phone](web-handset-trial.md)

## Phone hardware

- [What works](hardware.md): every part of the phone, and how far it is tested
- [Device service](device-service.md): battery, lights, sound, radios, VPN, location and sleep for the other programs
- [Battery life and sleep](power.md), [battery gauge](battery-gauge.md)
- [Cover display driver](cover-driver.md)
- [Radio bring-up](radio-bringup.md) and [radio kernel](radio-kernel.md)
- [Sound](handset-audio.md)
- [Wi-Fi and modem packages](connectivity.md)
- [Video decoder](video-decoder.md)
- [Adreno 304 graphics](../board/nokia-beatles/gpu/README.md)
- [One kernel for emulator and phone](kernel-parity.md)
- [Speed](speed.md): what we set and how to measure it on the phone
- [Measurements under stock software](handset-tests.md)
- [What Bananarchy teaches us](bananarchy.md)

## Phone service, browser and web apps

- [Phone service](phone-service.md)
- [Calls, tools and lights on the phone](phone-first-run.md): what to try there, and what counts as a pass
- [Files, clock and sounds of the shell](phone-platform.md): where its files are and how to erase them
- [Browser platform](wpe-platform.md) and [engine build](../webkit/README.md)
- [Mail and calendars](mail.md): signing in, what it can do, and how it works
- [Files](media.md): pictures, sound, video, documents, tables and archives, and how other tools open them
- [Messages](messages.md): texts, Signal and Telegram in one tool, with calls, and how it works
- [Spotify](spotify.md): setting it up, what it can do, and how it works
- [Lights](hue.md): Philips Hue over Bluetooth, simulated so far
- [Web app host](web-tool-host.md)
- [Browser memory](browser-memory.md)
- [Sandbox kernel settings](web-kernel.md)
- [Checking the web runtime](web-runtime.md)
- [Network test](web-net-test.md)
- [Early ARM compiler results](ox62-feedback.md)
- [QR reader](../native/qr/README.md)

## Updates

- [Signed updates](updates.md)
- [Making a release and the first installation](releases.md)
- [Slots and boot records](slot-store.md)
