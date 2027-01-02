"""The shell's part: open a page in the host that scripts/web-pc.py built, press keys and keep every picture.

    python3 clip.py DIR/clip.mp4                    # a film whose pictures carry their number
    ffmpeg -i DIR/clip.mp4 -c copy -movflags frag_keyframe+empty_moov+default_base_moof DIR/frag.mp4
    sudo python3 server.py DIR CERT KEY             # https://film.test, with page.html and cases.html in DIR
    WORK=... OUT=out python3 drive.py browser 'https://film.test/page.html?hog=1500' '[[3,[2]],[0.5,[2]],[0.5,[5]],[11,null]]'
    python3 look.py out --list --gaps               # which pictures of the film came, and when

A step is [seconds after the last one, what the shell sends]: [2] is the key Down, [5] is OK, text is a
command as in link.h, and null ends it. Needs what web-pc.py needs, film.test in /etc/hosts for this computer, and
the certificate among the trusted ones. WebKit's sandbox doesn't start in a chroot, so give a Debian in a folder a
root of its own (pivot_root). ZOOM=75 draws the page as small as the tool youtube does on the phone. FILM=off shows films as WebKit does it alone. cases.html?case= has plain, cover, fill,
letter, controls, poster, frame, shadow, two, gone, black, over, which has buttons and shades over the film, words with
subtitles, player, which has a line of its own over the film, caption, with subtitles as YouTube's, and mse, which feeds it in pieces as YouTube does. jump.html also jumps. The
commands dfilm, dsubtitles and dwindow make the film full screen, turn subtitles on or off, and leave again.

To watch it, make a pipe, run this beside it and pass the pipe as VIEW:
    mkfifo live; gst-launch-1.0 filesrc location=live do-timestamp=true ! rawvideoparse format=rgb16 width=240 height=320 \\
        ! videoconvert ! videoscale method=nearest-neighbour ! video/x-raw,width=480,height=640 ! autovideosink sync=false
"""
import json, os, socket, subprocess, sys, time
W = 240
OUT = os.environ["OUT"]
def main(tool, url, steps):
    """steps: list of (seconds after the last, bytes or text to send, or None)"""
    a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    b.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 20)
    web = os.environ["WORK"] + "/web-pc"
    env = {k: os.environ[k] for k in os.environ if k in ("PATH", "LANG", "https_proxy", "http_proxy", "no_proxy") or k.startswith("GST_")}
    for name, folder in (("HOME", "run"), ("XDG_RUNTIME_DIR", "run"), ("STATE_DIRECTORY", "state"), ("CACHE_DIRECTORY", "cache")):
        os.makedirs(f"{web}/{folder}", mode=0o700, exist_ok=True)
        env[name] = f"{web}/{folder}"
    if os.environ.get("FILM") != "off": env["GST_PLUGIN_PATH_1_0"] = web + "/plugins"
    host = subprocess.Popen([web + "/host"], stdin=b, env=env)
    b.close()
    a.send(tool.encode())
    start = time.monotonic()
    a.settimeout(0.02)
    frames, texts, picture = [], [], bytearray()
    steps = list(steps)
    ready, due = False, None
    page = open(OUT + "/frames.bin", "wb")
    view = open(os.environ["VIEW"], "wb", buffering=0) if os.environ.get("VIEW") else None
    while True:
        try:
            data = a.recv(1 << 18)
            if not data: break
            now = time.monotonic() - start
            if data[0] == 0:                # a part of a picture: struct web_part in link.h
                top = int.from_bytes(data[2:4], "little") * W * 2
                picture[top:] = data[4:]
                if not data[1]: continue
                data = bytes(picture)
                frames.append((now, len(data)))
                page.write(data)
                if view:
                    try: view.write(data.ljust(W * 320 * 2, b"\0"))
                    except BrokenPipeError: view = None     # somebody closed the window
            else:
                text = data.decode("utf-8", "replace")
                texts.append((now, text))
                if text == "r":
                    a.send(b"v240x292"); a.send(b"z" + os.environ.get("ZOOM", "100").encode()); a.send(("o" + url).encode()); ready = True; due = now + steps[0][0]
                if text[0] == "f": a.send({"0": b"v240x292", "1": b"v240x320", "2": b"v320x240"}[text[1]])
        except TimeoutError: pass
        except ConnectionError: break
        if ready and time.monotonic() - start >= due:
            what = steps.pop(0)[1]
            if what is None: break
            texts.append((time.monotonic() - start, "SENT " + repr(what)))
            a.send(what if isinstance(what, bytes) else what.encode())
            due = time.monotonic() - start + steps[0][0]
    a.close()
    try: host.wait(5)
    except subprocess.TimeoutExpired: host.kill()
    json.dump({"frames": frames, "texts": texts}, open(OUT + "/log.json", "w"))
    print("host", host.returncode, "frames", len(frames))
tool, url, steps = sys.argv[1], sys.argv[2], json.loads(sys.argv[3])
main(tool, url, [(t, bytes(w) if isinstance(w, list) else w) for t, w in steps])
