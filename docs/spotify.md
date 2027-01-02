# Spotify

[OpenFlip](../README.md) · [Sound](handset-audio.md) · [Mail and calendars](mail.md) · [Interface](interface-design.md)

Spotify in Tools searches, shows what you keep there, and plays it. The sound comes from [Spotify Soloist](https://developer.spotify.com/personal/documentation/soloist), Spotify's own player for devices without a screen. Everything else is ours. It needs Spotify Premium and a connection.

**It plays on a phone.** The first song was on 2 January 2027, with the phone open and closed. What was tested, and where, is [below](#what-is-tested).

![Spotify's first page with the song that plays, a search, the song with its cover, playlists, what can be done with a song, the line on Home, and the code of the setup](images/spotify.png)

## Set it up

Once, in about ten minutes. Have a computer or another phone in the same Wi-Fi.

1. On the phone: Tools, Spotify, Start. It shows an address as a picture to scan, and a code.
2. Open the address on the other device. A page there leads through the rest, and the phone shows how far you are. The page is in English only.
3. **Player key.** Spotify makes one for your account on its page for developers. It's only yours, so don't pass it on.
4. **Client ID.** On the same site, make an app entry with the redirect address that our page shows. This is what lets the phone search.
5. **Permission.** Spotify asks whether your app may see your library. The browser then goes to `127.0.0.1`, which is your own computer. Nothing is there, and that's right: Spotify's answer is in the address itself. Copy the whole address into our page, and the phone has it.
6. **Choose this phone.** Play something in Spotify on the other device, tap its sign for devices and choose OpenFlip.

Spotify wants step 5 again every six months, and the phone says so. Account, Disconnect deletes the keys, the sign-in and the player from the phone.

## Use it

| Screen | Left | Centre | Right |
| --- | --- | --- | --- |
| First page | Back | Open | Account |
| A list | Back | Open or play | Play, play next, add, remove |
| Now playing | Back | Pause | Up next, shuffle, repeat, album, artist |

- In Now playing, left and right go to another song. In a podcast they go 15 seconds. Held, they go through a song or a podcast faster and faster, any length in about 15 seconds. 0 to 9 jump to that tenth of it, in a song too. The volume has its own keys on the side.
- Music goes on with the phone closed or locked, and in other tools. Home shows what plays. The volume keys work with the phone closed. A tap of the [side button](interface-design.md#keys-mean-the-same-everywhere) or a headset's button pauses and plays. It takes turns with [the sound of Files](media.md#use-it): what began last is heard.
- A call, an alarm or the timer pauses the music, and it goes on afterwards. So does the tone of a message. Spotify doesn't allow other sound over its music.
- If the music moves to another device, the phone says so. Play here brings it back.

**Limits**

- Nothing can be downloaded to the phone. Spotify's player has no way to do that.
- Spotify shows the songs of your own playlists only. Those of others play, but stay closed.
- A search gives ten of a kind at a time.
- Your own playlists can't be removed here, since that would delete them.
- No [music over Bluetooth](handset-audio.md#what-is-missing) yet.

## The first song on a phone

What a person has to try, in one go and in this order. About half an hour. It needs an
installed phone. A [test system in RAM](boot.md#a-test-system-in-ram) ends after ten minutes
unless somebody [gives it more](../board/nokia-beatles/handset/rootfs-test/usr/libexec/openflip/battery-test.sh), and forgets the setup.

**At hand:** the phone, charged, and with [sound](handset-audio.md#checks) and Wi-Fi that work.
A computer in the same Wi-Fi, with Spotify signed in to an account with **Premium**. Headphones with a 3.5 mm plug.

**First, on the computer.** Make the [player key](https://developer.spotify.com/dashboard/soloist)
and the [app entry](https://developer.spotify.com/dashboard/create) of steps 3 and 4 above, and leave both pages open.
For the app entry any name will do, and the redirect address is `http://127.0.0.1:8888/openflip`. Press Add after it. If Spotify asks which API, it's Web API.

| | Do this | It passes if |
| --- | --- | --- |
| 1 | Tools, Spotify, Start, and open the address on the computer | The page asks for the player key, and the phone shows four steps |
| 2 | Put in the key, the client ID and the address after the permission | Each step gets its tick on the phone |
| 3 | Play something in Spotify on the computer and choose OpenFlip there | The song comes out of the phone, and the phone shows its name and cover |
| 4 | Liked songs, any song. Then right, left, pause, volume | Each does what it says within about a second |
| 5 | Close the phone for two minutes | The music goes on without gaps, and the volume keys work |
| 6 | Clock: a timer of one minute, during a song | The music stops, the timer rings, and after a key the music goes on |
| 7 | Plug the headphones in, and press their button if they have one | The sound moves there, and the button pauses |
| 8 | Search for a song and play it. Then a playlist of somebody else | Both play |
| 9 | Play for 15 minutes with the phone closed, and compare the battery before and after | There's no target yet. Write both numbers down |
| 10 | Restart the phone, open Spotify, play | No setup again |

If something fails, keep what the phone and the page say, word for word, and the step. Never send the keys, the
client ID or the address from step 2 to anybody.

## How it works

`openflip-spotify` talks to Spotify and looks after the player. The shell only shows what the service tells it.

| | |
| --- | --- |
| Start and end | Opening the tool starts it over D-Bus. The player runs while the tool is open or music plays, and five minutes after a pause. Half a minute later the service ends too. Unused, it costs nothing |
| Who it is | A user of its own, `openflip-spotify`, which can write to nothing but its folder, and may use the network, the sound, and the request to keep the phone awake. Only root may talk to it |
| The player | Fetched from Spotify at the setup, 13 MB, and 29 MB unpacked. [Its terms](https://developer.spotify.com/terms) don't let us pass it on, so **no image, release or repository may contain it**, and no key either |
| Renewal | A build stops working 90 days after it was made. The service gets a new one after 60, in Wi-Fi |
| Asleep | It keeps the phone awake while music plays |
| What it keeps | `/var/lib/openflip-spotify`: the client ID and the sign-in in `account`, which only the service can read, the player with its own data, and the last 30 covers. Lists are in memory while the tool is open |

**Playing.** The player has a WebSocket on the phone itself. A song, an album or a playlist starts there. A place inside a list goes through Spotify's web interface, which is where search, lists and adding come from too.

**Sound.** The player knows only PulseAudio, which the phone doesn't have. Our [`libpulse.so.0`](../native/spotify/pulse.c) has the 48 functions that it asks for, and hands the sound to ALSA like any other program's. It turns 44.1 kHz into the phone's 48 kHz, with errors at least 86 dB below the music. It's in a folder where only this player looks.

**The setup page** is a small web server in the phone's Wi-Fi. It's there only while the phone shows the setup. Every address has the six digits that the phone shows. Five wrong ones make new digits, and after thirty the page is gone.

### What to know about it

- The setup page isn't encrypted, so somebody who listens in the same Wi-Fi can read the keys. Use your own. Without the phone, the address from step 5 is worth nothing.
- The player finds Spotify's apps by announcing the phone in the Wi-Fi while it runs.
- Its WebSocket has no password. Its number changes each time, and the phone's other programs don't know it.
- When the player crashes, it can send a report to Spotify.
- The player wakes the processor about 100 times a second even in silence. That's why it doesn't stay.

| File in `native/spotify` | What it does |
| --- | --- |
| `spotify.h` | What the screens call. `link.c` implements it for the phone, `fake.c` for the PC and the simulator |
| `service.c`, `bus.h` | Main loop, D-Bus, covers, and when what runs |
| `build.c` | Fetches, unpacks and renews the player |
| `player.c` | Starts the player and talks to it |
| `web.c`, `library.c` | Sign-in, lists and search |
| `setup.c` | The setup page |
| `net.c`, `json.c` | HTTPS with libcurl, and reading the answers |
| `pulse.c`, `pulse-abi.h`, `resample.c` | The player's sound library |

The screens are [spotify.c](../native/tools/spotify.c) and [spotify-setup.c](../native/tools/spotify-setup.c).

## What is tested

| | |
| --- | --- |
| Setup, wrong keys and codes, lists, search, playing, queue, adding, lost connection, no Premium, a player that crashes or is too old, signing in again, disconnecting | On a PC against a made-up Spotify and a made-up player, with memory checks. The same for the phone's processor in `qemu-arm` |
| The sound library | On a PC without a card: every function, the pitch, pausing, a card that goes away |
| Screens | In all languages and both text sizes, and pressed through in the self-test of `make pc`. There also: calls, alarms, message tones, the headset's button and the lid |
| The phone's system in QEMU, with **Spotify's real player** | The service starts as its own user, fetches and unpacks the player and starts it with a made-up key. The player opens its WebSocket, announces itself and ends with the setup. 36 MB for both while it waits, 3 MB for the service alone |
| The whole image in QEMU, with the browser | `tests/handset-image.py` passes: the service starts as its own user, may keep the phone awake and nothing else, other users are refused, and a program runs from its folder. It adds 56 KB to the image. The memory that is free after the start stays the same within 1 MB |
| **A phone**, with a test system in RAM of `395f6ba`, and nobody signed in | The setup's address and code show whole, a computer in the same Wi-Fi gets the page, the phone sees that, and after Back the address is gone. The service alone takes 8 MB, shared libraries included. Spotify's player arrived in 9.6 seconds and was unpacked in 1.4, and it runs on this processor: it told its version. The sound library played a tone for 15 seconds without a gap, with 7 % of one core, the microphone heard it, and a second program's tone beside it |
| **The same phone with a real account**, on 2 January 2027, with a test system in RAM of `df1b976` | The owner did the setup and sent a song to the phone from another one. Music with the phone closed, a timer during a song, headphones, and search with playing what it found all worked. In 14 minutes of use, on the cable: |
| | The service and the player took 15 to 18 % of one processor core while music played, closed or open, 1 % in a pause, and for a moment up to 138 % at a new song or a search, 31 % on average. They took 75 to 128 MB, and 55 to 119 MB stayed free |
| | With Browser open beside the music, 49 MB stayed free and 173 MB were swapped out, and the sound went on. There was no gap in the sound's log, and no complaint from the kernel. Its memory checks were on, which cost some of all this |
| The battery while music plays, and the setup after a restart | **Not yet.** [What to try](#the-first-song-on-a-phone) |
| A tap of the side button, and Left and Right held | In the self-test of `make pc`, and in the simulator. Not on a phone yet |

```bash
sudo apt install dbus-daemon libasound2-dev libcurl4-openssl-dev libpulse-dev libssl-dev libsystemd-dev
make spotify-test
```
