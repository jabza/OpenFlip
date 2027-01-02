# Messages

[OpenFlip](../README.md) · [Files of the shell](phone-platform.md) · [Image](image.md) · [Battery life and sleep](power.md)

Messages holds all that people write to you: texts of the phone network, Signal and Telegram, in one list with one way to write. The phone is a full Signal phone and a full Telegram client by itself. There is no web page and no browser behind it, and nothing to set up elsewhere.

**Nothing here has run on a phone or with a real account.** What was tested, and where, is [below](#what-is-tested).

![The chats, a chat with a voice message, a group, the search for a GIF, a photo, the ways to write to somebody, and a video call](images/messages.png)

## Join

Texts work at once. The first start offers the other two, and Settings in the list of chats has them later. Each asks for your number.

| | |
| --- | --- |
| Signal | It may first want to know that you're a person. A puzzle opens in the Browser and leads back. Then a code comes as a text, which fills itself in, or a voice reads it to you. Who had set a PIN in Signal is asked for it. **Signal is on one phone at a time:** the one that had this number is signed out, and its chats stay behind there |
| Telegram | **The code comes in Telegram itself, so you need to be signed in on another phone or computer this one time.** Telegram [sends no texts](https://www.github.com/LonamiWebs/Telethon/issues/3835) for programs that aren't its own, and a new account can only be made with its own app. Afterwards the other one can go. Your chats and groups come along |

- This isn't a program of Signal or of Telegram. Telegram invites others to write their own. Signal neither forbids nor supports it, and may turn a program away. It then says that it needs an update.
- Sign out is in the same place. With Signal the chats on this phone are gone for good.

## Use it

| Key | In the list | In a chat | On a picture or film |
| --- | --- | --- | --- |
| Centre | Open | What the chosen message is for: reply, view, play, load, vote, open, call back | Closer, up to 4 times, then whole again. A film stops and goes on |
| Up, Down | Choose | Go through the messages. Below the last is the field to write in | Closer up, they move it |
| Left, Right | Back, and open | Left goes back | Closer up, they move it. In a film, 10 seconds. Held, through it faster and faster |
| Left softkey | | A reaction, or a voice message from the field | |
| Right softkey | Write to somebody new, or start a group | Options of the message, or of the chat from the field | Save, or turn a film |
| Digits | Find a name or a number | Begin to write | |
| Call | Call, the way you write to them | The same | |

The small sign at the right of a chat says where it is: SMS, Signal or Telegram. Somebody who can be reached in several ways has a chat for each, and *Write another way* changes between them. [Contacts](../native/tools/contacts.c) calls and writes to people on all three, and its list of calls shows all three.

| | |
| --- | --- |
| Works on Signal and Telegram | Texts, emoji, replies, reactions, edits, deletes, forwards, stars, drafts, polls, places, contacts, mentions, groups, photos and films from the camera or the Gallery, GIFs, stickers, voice messages, music, documents that come in, disappearing messages, things to see once, archive, pin, mute, block, voice and video calls |
| Works with texts | Writing and reading, also long ones and to several people, with what the network says about them. Groups and pictures (MMS) don't |
| Not yet | Calls with several people, sending documents and stickers, stories, usernames |
| Won't come from before | Signal keeps no messages on its servers, so the chats start empty. Contacts that only Signal knew don't come back with the PIN |

GIFs are searched with Telegram's help, as Signal's own search needs a key of theirs. So that needs a Telegram account, also to send one on Signal.

A link opens in the [Browser](web-tool-host.md), and a place in Maps. Save keeps pictures and films in [Files](media.md).

## Calls

Signal and Telegram ring like the phone network does, on the same screen and with the same keys. A video call starts with your camera off, whoever calls. The right softkey turns it on. The sound goes to the ear, the loudspeaker or a headset, with the [volume of calls](handset-audio.md). A call of the phone network goes first: it ends the other one when you answer.

Two phones connect directly if they can. Somebody on Signal to whom you never wrote is connected through a relay, so they don't learn your address on the internet. On Telegram your settings there decide.

## When messages arrive

At once, also while the phone sleeps. The connections stay open, and the phone wakes for what comes. This needs Wi-Fi or mobile data, and no service of Google or anybody else. Settings in the list of chats has two other choices.

| New messages come | |
| --- | --- |
| At once | This is how it starts. To keep the connections, the phone wakes for a moment every 85 seconds for Signal, whose server hangs up after 90 quiet ones, and every 4 minutes if there is only Telegram |
| Every 15 minutes | The phone wakes, looks for up to 45 seconds and sleeps again. It is also online while a screen is lit, and for 5 minutes after you wrote or somebody wrote to you. A call only rings then |
| Only while it's open | Nothing arrives by itself |

Calls and texts of the phone network always arrive at once. What the first choice costs in hours of battery has to be measured on a phone. So does [waking by Wi-Fi and by mobile data](power.md).

Pictures load by themselves on Wi-Fi only, and can also do so always or never. Films, music and documents load when they are opened.

## How it's built

```
screens, native/tools/messages*.c
   │  talk.h: what the screens know and ask for
talk.c ─── texts, from openflip-phone
   │  net.h
link.c ── /run/openflip-talk.sock ── openflip-talk ──┬── Signal
   └─────── reads ─── chats.db ─── writes ──┘        ├── openflip-telegram ── Telegram
                                                     └── openflip-calls, while there is a call
```

- [`openflip-talk`](../native/talk/service) is a program in Rust. It has Signal in it, with [libsignal](https://github.com/signalapp/libsignal), Signal's own library, and [libsignal-service-rs](https://github.com/whisperfish/libsignal-service-rs) of Whisperfish. It alone writes the chats. The shell reads them from the same file, so a list opens without asking, also while offline.
- [`openflip-telegram`](../native/talk/telegram) is [TDLib](https://github.com/tdlib/td), Telegram's own library, and a few lines around it. It only runs when there is an account.
- [`openflip-calls`](../native/talk/calls) lives as long as a call. It holds [RingRTC](https://github.com/signalapp/ringrtc) for Signal and [tgcalls](https://github.com/TelegramMessenger/tgcalls) for Telegram on one copy of WebRTC, and gets no keys but those of the call.
- The shell never reads a stranger's file. The service makes pictures small and hands over pixels, and [`openflip-media`](media.md#why-its-a-program-of-its-own) shows what is opened in Files. A damaged file costs the service, which starts again, and not the phone's screens.
- [openflip-talk.service](../board/nokia-beatles/units/openflip-talk.service) runs as `openflip-talk`, which owns nothing but `/var/lib/openflip-talk`. All of it together is limited to 224 MB. Only root can call it. It ends by itself while there is no account.
- The keys to the accounts are in files that only the service can read. Signing out deletes them and the chats. So does a [factory reset](boot.md), but Telegram goes on listing this phone until you take it off.
- The journal gets no names, numbers or texts.
- The video chip's driver starts with the first film, through [openflip-talk-film.path](../board/nokia-beatles/units/openflip-talk-film.path). Calls decode their pictures without it, in 240 x 320 at most.

Other tools open a chat with `app_show("messages", number)`.

## Build it

```bash
make talk WORK=$WORK        # for the phone. handset-root.py does it for an image
make shots KEYS='tool=messages =chats down down ok =chat'
```

| Script | |
| --- | --- |
| [talk-build.sh](../scripts/talk-build.sh) | `openflip-talk`. It needs [rustup](https://rustup.rs), fetches one version of Rust and the libraries named in [Cargo.lock](../native/talk/service/Cargo.lock) with their digests, and then builds offline. Opus, ALSA, x264 and SQLite come from the phone's own packages |
| [telegram-build.sh](../scripts/telegram-build.sh) | `openflip-telegram`, with [one patch](../native/talk/telegram/tdlib.patch), so that it lets a sleeping phone be quiet for longer |
| [webrtc-build.sh](../scripts/webrtc-build.sh) | What `openflip-calls` stands on. Its source takes 9 GB. `handset-root.py --calls` puts the program in, and without it there are chats but no calls |

Telegram wants to know whose program this is. `TELEGRAM_API_ID` and `TELEGRAM_API_HASH` in the environment of the build are from [my.telegram.org](https://my.telegram.org). They aren't in this repository. Without them Messages has texts and Signal, and says that this version can't use Telegram. `OPENFLIP_TELEGRAM_TEST=1` in the environment of the service needs none, and takes Telegram's test servers.

Signal changes its protocol now and then and turns old versions away. The tool then says that it needs an update, and the library has to be raised in `Cargo.toml`.

`make shots`, the simulator and the self-test use [made-up chats](../native/talk/fake.c). [`talk=`](development.md) changes them.

## What is tested

| | |
| --- | --- |
| The service | `make talk-test` on a PC: accounts, chats, groups, files, polls, receipts, calls and sleep against made-up networks. Then the shell's end of it with the real service |
| Signal | [tests/talk-signal.py](../tests/talk-signal.py), on a PC, and with the phone's build in an emulated Cortex-A7: joining, a PIN, the puzzle, texts, files, groups, strangers, calls and signing out, against the [server that Signal's developers test with](https://www.npmjs.com/package/@signalapp/mock-server) |
| Telegram | That TDLib answers as we expect it to, from its own description. What it says was played to the service, and **no account has signed in** |
| Calls | [tests/talk-calls.py](../tests/talk-calls.py), on a PC, and with the phone's build in the emulator: two of them call each other over both engines, with sound, pictures and a relay. Nobody has called a real Signal or Telegram phone |
| Voice messages, pictures, films and the camera | Real files through the real code, on a PC. The [video chip](../tests/talk-film.c) and the camera are made up |
| Screens | Every page by its keys, in all languages. In all themes by eye |
| An image | The system with everything here was built on GitHub, without the browser: 60 MB. Its programs start in the emulator |
| The phone, an account, battery, memory and calls on the phone | **Not yet** |

```bash
make talk-test
cc -std=c11 -g -fsanitize=address,undefined tests/talk-film.c -o talk-film && ./talk-film

# Signal's test server. It is a program of others, so keep it in a folder of its own.
mkdir mock && npm install --prefix mock @signalapp/mock-server@30.0.0
python3 tests/talk-signal.py native/talk/service/target/debug/openflip-talk mock

# Calls. The first line takes an hour and 30 GB.
bash scripts/webrtc-build.sh $WORK --fetch && bash scripts/webrtc-build.sh $WORK x64
mkdir -p $WORK/calls/debug/obj && ln -s $WORK/webrtc/x64/libwebrtc.a $WORK/calls/debug/obj/
(cd native/talk/calls && OUTPUT_DIR=$WORK/calls cargo build)
python3 tests/talk-calls.py native/talk/calls/target/debug/openflip-calls
```

On the phone, try this in order, with the owner's consent: join, receive and send a text, a photo, a voice message and a film, call somebody and be called, close the phone for half an hour and see what arrives and when, then compare a night with and without it.
