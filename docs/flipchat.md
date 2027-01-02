# FlipChat

[OpenFlip](../README.md) · [Files of the shell](phone-platform.md) · [Image](image.md) · [Battery life and sleep](power.md)

FlipChat in Tools is a linked device of the owner's account, as FlipChat on a computer is. Its screens are the phone's own, and a small service behind them talks to FlipChat. There is no web page and no browser.

**Nothing here has run on a phone or with an account.** What was tested, and where, is [below](#what-is-tested).

![The chats, a photo in a chat, the photo on the whole screen, and the same in the other two themes](images/flipchat.png)

## Before you link an account

- **FlipChat allows no other clients.** Its terms say so, and it may block an account that uses one. Nobody outside FlipChat can say how likely that is. The tool says this before it links.
- **You still need the phone that has FlipChat now.** It stays the main one. FlipChat signs linked devices out when that phone hasn't been online for two weeks.
- The phone calls itself OpenFlip in the list of linked devices. It doesn't pretend to be one of FlipChat's own programs.
- An account that asks for a passkey to link can't be linked. Remove the passkey on the other phone first. The tool says how.

## Link it

Open FlipChat and press OK. The code on the screen is for *Linked devices* in FlipChat on the other phone. If that phone can't scan, press the right softkey and type the number of the account. The screen then shows eight letters to type there.

Recent chats arrive in the next few minutes. Older ones stay on the other phone.

## Use it

| Key | In the list | In a chat | On a picture |
| --- | --- | --- | --- |
| Centre | Open | What the chosen message is for: reply, view, play, vote, open | Closer, up to 4 times, then whole again. A film stops and goes on |
| Up, Down | Choose | Go through the messages. Below the last is the field to write in | Closer up, they move it |
| Left, Right | Back, and open | Left goes back | Closer up, they move it. In a film, 10 seconds |
| Left softkey | | A reaction, or a voice message from the field | |
| Right softkey | Write to somebody new | Options of the message, or of the chat from the field | Save, or turn a film |
| Digits | Find a name or a number | Begin to write | |
| Call | Call, over the phone's own network | The same | |

| | |
| --- | --- |
| Works | Texts, emoji, replies, reactions, edits, deletes, forwards, stars, drafts, polls, places, contacts, mentions, groups, photos with a caption, stickers, voice messages, music, videos, documents, search by number, archive, pin, mute, block, disappearing messages |
| Only shown | A call says who rings. The other phone has to answer it. What may be seen once can only be seen there |
| Not yet | Starting a group, sending videos, documents and stickers, status, channels, communities |

Videos are decoded by [the phone's video chip](video-decoder.md), and only play where it works. Pictures open in [Gallery and PDF](media.md), and Save keeps them there.

## When messages arrive

No message reaches a phone that sleeps: [Wi-Fi ends in standby](connectivity.md), and mobile data doesn't wake it. So there is a choice under Settings in the list of chats.

| Look for messages | |
| --- | --- |
| Every 15 minutes | The phone wakes, looks for up to 45 seconds and sleeps again. It is also online while a screen is lit, and for 5 minutes after you wrote or somebody wrote to you, so a talk goes on without gaps. This is how it starts |
| Always | At once, as on other phones. The phone can't sleep while it's online, which costs much more battery |
| Only while it's open | Nothing arrives by itself |

Calls and texts of the phone itself always arrive at once. What this costs in hours of battery has to be measured on a phone.

Pictures load by themselves on Wi-Fi only, and can also do so always or never. Videos, music and documents load when they are opened.

## How it's built

```
screens, native/tools/flipchat*.c
   │  flipchat.h: what the screens know and ask for
link.c ── /run/openflip-flipchat.sock ── openflip-flipchat ── FlipChat
   └─────── reads ─── chats.db ─── writes ──┘        └── sound card, video chip
```

- [`native/flipchat/service`](../native/flipchat/service) is a program in Rust around [whatsapp-rust](https://github.com/oxidezap/whatsapp-rust), which speaks the protocol and encrypts. It is 11 MB, and waits with a few MB of memory. FlipChat's web page [took more than this phone has](browser-memory.md).
- The service alone writes the chats. The shell reads them from the same file, so a list opens without asking, also while offline.
- The shell never reads a stranger's file. The service makes pictures small and hands over pixels, and [`openflip-media`](media.md#why-its-a-program-of-its-own) shows what is opened in Gallery or PDF. A damaged file costs the service, which starts again, and not the phone's screens.
- [openflip-flipchat.service](../board/nokia-beatles/units/openflip-flipchat.service) runs as `offlipchat`, which owns nothing but `/var/lib/openflip-flipchat`. It is limited to 128 MB. Only root can call it. It ends by itself while the phone isn't linked.
- The keys to the account are in `session.db`, readable by the service only. Unlinking signs out and deletes everything. A [factory reset](boot.md) deletes it too, but the other phone goes on listing this one until you take it off.
- The journal gets no names, numbers or texts.
- The video chip's driver starts with the first video, through [openflip-flipchat-film.path](../board/nokia-beatles/units/openflip-flipchat-film.path).

Other tools open a chat with `app_show("flipchat", number)`.

## Build it

```bash
make flipchat WORK=$WORK       # for the phone. handset-root.py does it for an image
make shots KEYS='tool=flipchat =chats down down ok =chat'
```

[flipchat-build.sh](../scripts/flipchat-build.sh) needs [rustup](https://rustup.rs). It fetches one version of Rust and the libraries named in [Cargo.lock](../native/flipchat/service/Cargo.lock) with their digests, and then builds offline. Opus, ALSA and SQLite come from the phone's own packages.

FlipChat changes its protocol now and then and turns old versions away. The tool then says that it needs an update, and the library has to be raised in `Cargo.toml`.

`make shots`, the simulator and the self-test use [made-up chats](../native/flipchat/fake.c). `wa=unlinked`, `wa=offline`, `wa=text` and others change them.

## What is tested

| | |
| --- | --- |
| The service | `cargo test` on a PC: chats, groups, history, media, polls, receipts and sleep against a made-up FlipChat |
| Voice messages, pictures and films | Real files through the real code, on a PC. The video chip is a [made-up one](../tests/flipchat-film.c) |
| Service and screens together | [tests/flipchat-link.c](../tests/flipchat-link.c) on a PC with memory checks, and with the phone's build in an emulated Cortex-A7 |
| The real FlipChat | It answered and gave a code to link with. Nobody scanned it, so no message went through |
| Screens | Every page by its keys, in all languages. In all themes by eye |
| The units | `systemd-analyze` finds no fault in them |
| An image, the phone, an account, battery, memory on the phone | **Not yet** |

```bash
cd native/flipchat/service && cargo test
# The folder /tmp/wa must not exist.
cc -std=c11 -g -fsanitize=address,undefined -Inative -DWA_FOLDER='"/tmp/wa"' -DWA_SOCKET='"/tmp/wa.sock"' \
   -DWA_LINKS='"/tmp/wa-open"' tests/flipchat-link.c native/flipchat/link.c native/phone/records.c \
   native/phone/match.c -lsqlite3 -o flipchat-link
./flipchat-link native/flipchat/service/target/debug/openflip-flipchat photo.jpg
cc -std=c11 -g -fsanitize=address,undefined tests/flipchat-film.c -o flipchat-film && ./flipchat-film
```

On the phone, try this in order, with the owner's consent and an account they can do without at first: link by number, receive and send a text, a photo, a voice message and a video, close the phone for half an hour and see what arrives, then compare a night with and without it.
