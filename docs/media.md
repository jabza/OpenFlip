# Files

[OpenFlip](../README.md) · [Files of the shell](phone-platform.md) · [Image](image.md) · [Interface](interface-design.md)

Files in Tools shows what is on the phone and on the memory card, newest first, and plays its sound and video. Pictures and videos lie three in a row, and everything else has a line with its name. Mail opens attachments with it, Browser opens what it downloads, and any other tool can do the same.

What was tested, and where, is [below](#what-is-tested).

![Files with pictures and documents in one list, a letter as a PDF, a table, an archive, a picture, and Files in the other two themes](images/media.png)

![A video on its page and enlarged, a song, the sounds on the phone, what plays on Home, and the player in the other two themes](images/playing.png)

## Use it

| Key | The list |
| --- | --- |
| Centre, arrows | Open, and move. Between pictures Left and Right go through the row, and else they are Back and Open as in any list |
| Left softkey | Show: All files, Pictures, Videos, Audio, Documents or Archives |
| Right softkey | Options: Send by mail, and Delete, which asks first |

| Key | A picture | Anything with pages |
| --- | --- | --- |
| Centre | Closer, up to 4 times or 16 in a large photo, then whole again | Closer, up to 4 times, then whole again. In a book, a letter or a presentation the letters get larger instead |
| Left, Right | The picture before or after. Closer up, they move it | The page before or after. In a table they move it |
| Up, Down | Show the bars. Closer up, they move it | Scroll, and on to the next page |
| # and * | Closer and back | The same |
| Left softkey | Turn | The page's text in the phone's own letters, and back. So does Back |
| Right softkey | Options, or Save for another tool's file | The same |
| Digits | | Go to that page |

Both get the whole screen. The bars over a picture go after three seconds, and any key but Back brings them again. A document has none, and only the number of a new page shows in the corner for a moment. The left or right softkey brings the bars there. A softkey that isn't on the screen only shows itself. A document opens where it was left the last time.

| Key | A sound | A video |
| --- | --- | --- |
| Centre | Pause, and go on | The same |
| Left, Right | The song before or after in its folder, by name. Left goes to the beginning first. In one alone or longer than 10 minutes, 10 seconds back or on | 10 seconds back or on |
| Left, Right, held | Through it faster and faster, any length in about 15 seconds | The same |
| Digits | 0 to 90 % of it | The same |
| Left softkey | Back | Enlarge, and back to the page. So does Back |
| Right softkey | Options, or Save for another tool's file | The same |

Enlarged, a wide video lies across the screen, with the phone's keys to the right of whoever holds it. An upright one stays upright. The time shows for a moment after each key, and for as long as it's paused. When a video is over, its page is at the beginning again.

Sound goes on with Files left and the phone closed, and the next song of the folder follows. Home and the front screen show it, a tap of the side button or a headset's button pauses it, and the volume keys work with the phone closed. Opening Files goes back to what plays. A call, an alarm or a message's tone pauses it until that's over. Spotify and Files take turns: the one that began last is heard. A video stops when its page is left, and waits while the phone is closed. An attachment's sound stops with its page too. If the phone can't play sound, a video goes on without it, and a song pauses after half a minute so that the phone can sleep.

An archive shows its files as a list. One of them opens like any other, also an archive in an archive, and Save keeps it. Closing the archive removes what was taken out.

## What it opens

A file is recognised by what is in it. Its name only helps where that says nothing, as in a plain text.

| | |
| --- | --- |
| Pictures | JPEG, HEIC, PNG, GIF, WebP, BMP, TIFF, JPEG 2000, PSD and PNM, also turned ones of a camera. GIF and WebP show their first picture only |
| Video | MP4, MOV, 3GP, MKV, WebM, AVI, WMV and MPEG, with H.264, HEVC, VP8, VP9, MPEG-1, 2 and 4, H.263, WMV 7 and 8 or Motion JPEG inside. No subtitles, and one sound track |
| Sound | MP3, AAC and ALAC (M4A), Opus, Vorbis, FLAC, WAV, AIFF, CAF, WMA, AMR and AC-3, with title, artist and cover. No lists of songs |
| As on paper | PDF, XPS, SVG and comics as CBZ. With a password too. Forms and notes are shown as they are and can't be filled in. No links |
| Laid out for the screen | Word, PowerPoint, OpenDocument text and presentations, RTF, EPUB, MOBI, FB2, web pages and Markdown. With headings, lists, tables and pictures, and without columns, drawings, headers and footers. A web page shows no pictures from elsewhere |
| Tables | Excel, OpenDocument and CSV. Every sheet is a page, with numbers and dates as the file wants them. Formulas show the value that was saved. No charts |
| Text | Anything that is text, in UTF-8, UTF-16 or the older letters of the phone's language. Contacts (VCF) and events (ICS) show what they say |
| Archives | ZIP, TAR, TAR.GZ and GZ |
| Old Office files | DOC, XLS and PPT since Office 97, with the words, tables and simple looks. A PPT shows its words only |
| Not shown | AVIF and AV1, WMV 9, anything with copy protection, RAR, 7-Zip, Office files with a password, and letters that the fonts lack, such as Chinese, Japanese, Korean and Arabic |
| Too large | Pictures above 32 MB or 30,000 pixels a side, other files above 32 MB that have to be read as a whole, and whatever needs more than 96 MB while it's drawn |

## Where the files are

In `Pictures`, `Videos`, `Music` and `Documents` in the shell's folder, `/var/lib/openflip/shell`. Saving puts a copy there under a free name, such as `photo 2.jpg`. It stops before the phone has less than 32 MB left.

On a card, mounted at `/media/card`, Files looks five folders deep for up to 4,000 files that it can open. It leaves out hidden folders and those that systems keep for themselves. The phone [mounts a card](device-service.md#lights-memory-card-off) with FAT or exFAT by itself.

What comes out of an archive lies in the hidden folder `.opened` beside them, and only as long as the archive is open.

## For other tools

[media.h](../native/media.h) is all that a tool needs. It makes no Linux calls, so the tool also builds for the PC and the simulator.

```c
app_show("files", path);                            // Opens any file
media_kind(name, mime);                             // What it probably is. MEDIA_NONE: likely nothing it knows
media_pick(chosen);                                 // Choose a picture in Files
media_pick_file(chosen);                            // Or any file
```

`struct media_part` with `code` set asks for the code on a page instead of the page, and with `lines` for its words, each line with its place. [Tickets](web-tool-host.md#the-ticket) uses both. `app_show("files", "PATH\nPAGE")` opens a file on a page.

The path has to stay readable for the shell while the file is open. Back returns to the tool. Files offers Save unless the file is already in one of the folders above. If it doesn't know the kind it says so and still can save it. Sound and video play in the same way, and [play.h](../native/media/play.h) tells what does. A service that has no access to the shell's folder should be given an open file, not a path. The other way round, `media_adopt(file, name)` takes a copy of a file that another program opened, as Browser does with [what it downloads](web-tool-host.md#files-from-a-website).

## Codes

A train ticket has an Aztec code about 4 cm wide, with up to 100 small squares a side. A page as wide as this screen leaves one or two pixels for a square, and no gate reads that. So `openflip-media` looks for the code on the page ([code.c](../native/media/code.c)), draws that part again much larger, and reads which squares are dark. It sends back only these. The shell draws each with the same whole number of pixels, with white around it.

It finds Aztec and QR codes on the first four pages of a file, and then wherever you turn to. It doesn't know what a code says.

What a ticket says comes from the words on the same page. The program sends each line with where it is and how high its letters are, in thousandths of the page's width. [ticket.c](../native/tools/ticket.c) in the shell knows an eTicket's layout and picks out the stations, times, seat and the rest. It takes them as plain text with a limit for each.

## Why it's a program of its own

Files from strangers go through code that reads many formats, and mistakes there are common. So the shell never reads one. `openflip-media` does. Inside it are [MuPDF](https://mupdf.com), [libwebp](https://chromium.googlesource.com/webm/libwebp), [FFmpeg](https://ffmpeg.org) for sound, video and HEIC, and [our own readers](../native/media) for Office, OpenDocument, RTF, CSV, contacts and TAR. Those turn a file into a simple web page, and MuPDF lays it out.

1. systemd starts it when the shell connects to `/run/openflip-media.sock`. Only root can.
2. It gives up everything but the connection: a [seccomp](../native/media/host.c) filter lets it read, write, wait and use memory. It can't open a file, use the network or start a program. It may start threads, as video needs both processors.
3. The shell sends open files, and shared memory for three screens. It gets pixels back in that memory, or text, and checks their size. What comes out of an archive is written to an empty file that the shell opened for it, up to the room that is left. It shows nothing else of what the program says.
4. It ends when the viewer closes, and after five seconds in the dark. A question that takes more than 30 seconds, or 10 for a small picture, ends it too. The shell starts another and says that the file can't be shown.
5. What plays has a second process of its own, so that other files can be looked at meanwhile. The shell asks it for sound and pictures a little ahead, and [lets them be heard](../native/media/sound.c) and seen itself. The sound heard is the clock, and pictures that come too late are left out. After ten minutes of pause the process ends, and it goes on from there.
6. A video's process comes from a socket of its own, `/run/openflip-film.sock`, and may use [the phone's video decoder](video-decoder.md). It opens that one before it gives up the rest, and then the filter lets it ask this device for the 14 things that [chip.c](../native/media/chip.c) needs. Pictures, documents and songs never get near it.

The decoder takes videos with H.264 in the usual colours, and VP8, up to 1080p. FFmpeg still reads the file and makes the pictures small. Everything else is the processor's work, and so is the rest of a video if the decoder refuses it, fails or gives nothing for three seconds. It goes on at the same picture then.

So a damaged or hostile file costs one page that says so, and calls, alarms and keys go on. [openflip-media@.service](../board/nokia-beatles/units/openflip-media@.service) limits each to 160 MB and runs it as `ofmedia`, which owns nothing. [openflip-film@.service](../board/nokia-beatles/units/openflip-film@.service) does the same for a video, and adds the group of the decoder.

WebKit could show some of it, PDF files with its PDF.js. Our build leaves that out. A page there [needs around 100 MB or more](browser-memory.md), and an image without web tools has no WebKit at all. A 12-megapixel photo took this program 43 MB on a PC.

## Build it

```bash
make media WORK=$WORK          # for the phone. handset-root.py does it for an image
make shots MEDIA=1 STATE_DIRECTORY=folder KEYS='tool=files =list ok =picture'
```

[media-build.sh](../scripts/media-build.sh) fetches the three libraries at pinned versions, checks them and leaves out what isn't needed: JavaScript, colour profiles for print, barcodes, text recognition, and every kind of sound or video that isn't named above. The program is 13 MB, 7 of them for sound and video, with the fonts and character tables that a PDF may take for granted. Documents without fonts of their own are drawn with these. `make shots MEDIA=1` uses it and the real files in `folder/Pictures` and the others. Without `MEDIA=1`, [fake.c](../native/media/fake.c) makes some up, as in the simulator.

## What is tested

| | |
| --- | --- |
| Every kind of file, turning, zoom, pages, text and passwords | On a PC, in the confined program and in one with memory checks. The ARM build in an emulator too |
| Damaged files | 16,000 changed copies of files of every kind, without a memory error. Earlier rounds had found two mistakes, both mended |
| Codes | On a PC: 13 made-up tickets, Aztec and QR. Every code was found, and another program (zxing) read the same out of what the screen shows. No real ticket and no gate yet |
| Files that ask for gigabytes, or never end | Refused, or stopped by the shell. The program never took more than 99 MB |
| The filter | On an ARM kernel in QEMU: the program opens one file of every kind, and the kernel reports it as confined. It can ask the video decoder for what it needs, and not for anything else |
| Lists, saving, deleting, a program that dies or hangs | The shell's side of the link, on a PC and on that ARM kernel |
| Started through its socket | On a PC with systemd's own test tool. `systemd-analyze` finds no fault in the units |
| Screens | In all themes and languages, also with large text. The phone's build draws them in an emulator |
| A phone image | In QEMU, with Mail's unmerged work in it and without the browser: `tests/handset-image.py` passes. The self-check below is fine on four starts, 127 to 145 ms, and the socket listens |
| The phone | In a RAM image on 2 January 2027, by keys over the cable, when Files was still two tools for pictures and PDF files. Both tools, a 12-megapixel photo, turning, zoom, a letter and its text, a wrong and a right password, and a picture that was open while the screen went dark. Nothing failed |
| Files as one tool | In a RAM image on the same day, also by keys: the list and its kinds, a Word document and its larger letters, zoom in a photo, going to a page of a 120-page PDF, an archive and a file in it, Options, the question before deleting, and Send by mail. The first page of each file was there within 0.1 s, the program took 7.1 MB at most and was gone 12 seconds after leaving. Nothing failed |
| Every kind of sound and video, HEIC, places in them, turning, the order of songs, a pause, a call, a missing loudspeaker | On a PC like the other files. The ARM build in an emulator |
| Damaged sound, video and HEIC files | 51,000 changed copies on a PC with memory checks in all of the code, FFmpeg's too, without a memory error |
| Memory for sound and video | On a PC, in the confined program: 7 MB for an MP3 file, 27 MB for a 720p video with H.264, 52 MB for a large HEIC photo |
| The phone's video decoder | `chip.c` in QEMU with the phone's kernel, against Linux's own test decoder: every picture right at 360p and 720p, through 12 jumps and two changes of size. On a PC [another decoder in its place](../tests/chip-fake.c) gives the same pictures as the processor, and the processor takes over after a failure at the start, in between and at a jump, and when nothing comes. The filter lets the program ask that device for these things, and nothing else |
| The same with the phone's decoder itself, and how large a video it can keep up with | **Not yet** |
| Sound, video and HEIC on the phone | **Not yet** |
| A memory card on the phone | **Not yet** |

On the phone, from pictures of the screen about every 0.45 s:

| | |
| --- | --- |
| The small pictures of four files | There at 0.5 s |
| A 12-megapixel photo, a letter, a page's text, turning | There in the first picture, at 0.1 s |
| Going closer and moving in that photo | Begins at 0.1 s, done at 0.6 to 1.0 s |
| Memory of `openflip-media` at the third step | 8.4 MB at most |
| After leaving the picture for two seconds | The program is gone |
| Self-check | 69 and 18 ms to start and draw, 2 ms to draw again |

```bash
python3 -B tests/media.py $WORK                     # --rounds 9000 for many damaged files
openflip-media --self-test [FILE...]                # on the phone
```

The self-check starts a confined copy, has it draw a small page and read its text, and says how long that took. With files it also says for each what it became, how long its first page took and how much memory the program has used at most, and of sound and video how many pictures a second it gets, whether the phone's decoder or the processor made them, and how much faster than it plays the sound is read. A video plays evenly if that is above its own pictures a second. The phone's decoder only takes part once its driver is there, which the first video in Files or `systemctl start openflip-web-video` sees to.
