# Mail and calendars

[OpenFlip](../README.md) · [Phone service](phone-service.md) · [Files](media.md) · [Interface](interface-design.md)

Mail in Tools reads, answers and sends mail. Calendar shows and changes the same account's events beside the phone's own. Google works with both, and any other provider with mail alone. Outlook is prepared but [needs something first](#outlook).

**Nobody has used it with a real account yet.** What was tested, and where, is [below](#what-is-tested).

![The inbox, a mail with three files, a new mail before it is sent, the folders, an invitation, a month with synced events, and one of them](images/mail.png)

## Sign in to Google

Google lets other mail programs in with an *app password*, which needs 2-Step Verification on the account.

1. On another device, open `myaccount.google.com/apppasswords` and make one. Mail shows the address as a picture to scan.
2. On the phone: Tools, Mail, Add, Google. Type the address. `@gmail.com` can be left out.
3. Type the 16 letters. Spaces don't matter.

Google shows the password once, and it can be taken back there at any time without changing the account's own. An account that belongs to a school or a company may not allow them.

## Use it

| Screen | Left | Centre | Right |
| --- | --- | --- | --- |
| A folder | Folders, Accounts and Check now | Open | New |
| A mail | Archive, or Back outside the inbox | Open the file or the invitation, else Reply | Forward, Links, Spam, Delete and more |
| Writing | Back keeps it in Drafts | Change, or Send on the last row | Delete |

- Every file opens in [Files](media.md), which can save it, also one of a kind that it doesn't know. A new mail can take any file of the phone along.
- New mail shows a notice. Accounts has the choice of no notice or one with a sound, and how often the phone looks: every 30 minutes unless changed.
- A mail is shown as text. Pictures inside it aren't fetched, so the sender doesn't learn that it was read. Links are in the right menu with the site that each one really leads to.
- Accept, Maybe and Decline answer an invitation, and it then is in Calendar.
- Everything can be done without a connection. It reaches the server with the next one.

| In Calendar | |
| --- | --- |
| A new event | Goes to the account's first calendar. The last row of the form chooses another one, or this phone alone |
| An event that repeats | Shows each time. Delete takes only that one away. It can't be changed yet |
| Shown | From 45 days ago to 400 days ahead |
| Reminders | As set in that calendar. They come without a connection, and wake the phone |

**Limits.** One file per mail, up to 24 MB. 4,000 characters in a mail written here, and 64 KB of text in one that is read. Each folder begins with the newest 50 mails, and "Older mails" gets more. Searching, signatures and contacts of the account are missing.

## How it works

`openflip-mail` does everything that needs the network. The shell never connects to anything and never reads what a server sent, only what the service made of it.

| | |
| --- | --- |
| Start and end | The shell's first question starts it over D-Bus. It ends one minute after its last work, so it takes no memory in between |
| Who it is | A user of its own, `openflip-mail`, which can write to nothing but its folder. Only root may talk to it. Of the phone it may use one thing: it keeps it awake while it works |
| What it keeps | SQLite in `/var/lib/openflip-mail/mail.db`, files for a week, and passwords in a folder that only the service can open. The shell reads the database and can't write to it |
| Asleep | It holds the phone awake while it works. The phone doesn't wake up by itself to look for mail |
| Encryption | Always, and with the certificate checked. A server without it isn't used |

Google's mail comes over IMAP and leaves over SMTP. Calendars come over CalDAV. A calendar that hasn't changed costs one short question. For another provider the service asks the provider's own `autoconfig` address for its servers, then Mozilla's list, and then the owner. Mozilla learns the part behind the `@` that way.

What is done on the phone counts at once there and is sent later. If the same event was changed elsewhere meanwhile, the newer state of the server is fetched first and the change made to that.

| File in `native/mail` | What it does |
| --- | --- |
| `mail.h` | What the screens call. `link.c` implements it for the phone, `fake.c` for the PC and the simulator |
| `service.c`, `bus.h` | Main loop, D-Bus, and the thread for the network |
| `store.c` | The database. The shell has it too, to read |
| `sync.c`, `change.c` | What is fetched and sent, and what the owner did |
| `imap.c`, `smtp.c`, `web.c`, `wire.c` | The three protocols over libcurl's encrypted connection |
| `mime.c`, `charsets.h` | Reads and writes the format of a mail |
| `dav.c`, `ics.c` | Calendars over CalDAV, and events and invitations with libical |
| `find.c` | The servers of other providers |

The screens are `mail*.c` in [native/tools](../native/tools), and [mail-news.c](../native/mail-news.c) asks for new mail and posts notices and reminders.

## For other tools

```c
app_show("mail", "to:someone@example.com");   // Write to an address
app_show("mail", "attach:/path/of/a/file");   // Send a file
```

The path has to stay readable for the shell until the mail is written. The service gets an open file and copies it.

## Outlook

Microsoft doesn't take passwords from mail programs any more. The phone has to show a code for its sign-in page, and for that OpenFlip must be registered with Microsoft once. Until then Outlook says that it isn't ready. The screens for the code are there, the service's half isn't written.

## What is tested

| | |
| --- | --- |
| Signing in, folders, reading, files, moving, deleting, sending, drafts, lost connections | On a PC against Dovecot and a small SMTP server, with memory checks |
| Calendars: reading, adding, changing, deleting, reminders, invitations | On a PC against Radicale, with memory checks. With libical 3.0 and 4.0 |
| The service with the shell's side, over a private message bus | On a PC |
| Damaged mails and events | 20,000 and 6,000 changed copies, without a memory error |
| Memory of the service | On a PC: 14 to 21 MB. Sending a file of 24 MB adds only the file's own pages, which can leave the memory at any time, since the mail is made in pieces while it's sent. `SANITIZE= tests/mail/mail.py mails` shows both together |
| Screens | In all languages, and pressed through in the self-test of `make pc` |
| Built for the phone's processor, with the image's own libraries | The mail, calendar and service tests pass in `qemu-arm` |
| The phone's image, started in QEMU | The first question starts the service as its own user, with the right folder. 4 MB without an account. A factory reset erases its folder |
| Google, and any real provider | **Not yet** |
| The phone | **Not yet** |

```bash
sudo apt install dovecot-imapd libcurl4-openssl-dev libical-dev libexpat1-dev libsqlite3-dev libsystemd-dev
pip install radicale
make mail-test                           # or tests/mail/mail.py with mails, calendars or service

# The same for the phone's processor, with the libraries of its image
host=$WORK/handset/rootfs/host
SANITIZE= CC=$host/bin/arm-linux-gcc PKG_CONFIG=$host/bin/pkg-config \
    EMULATOR="qemu-arm -L $host/arm-buildroot-linux-gnueabihf/sysroot" tests/mail/mail.py mails
```
