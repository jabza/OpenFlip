#!/usr/bin/env python3
"""Stands in for Spotify's own player in tests/spotify/spotify.py: the same command
line, files, exit codes and messages, but no sound. Lines in its folder's file
"remote" stand for what reaches the real one from Spotify.
"""
import base64
import hashlib
import json
import os
from pathlib import Path
import select
import signal
import socket
import sys
import time

MADE = 0  # The test puts a time here.
args = sys.argv[1:]
value = lambda name: args[args.index(name) + 1]
if args == ["--version"]:
    print(f"soloist 2.1.1.31 build {MADE} (20270101) (gf827bc67b2) (linux/arm)")
    sys.exit()
home = Path(value("-D"))
if args[0] == "setup-api-key":
    (home / "key").write_text(sys.stdin.readline().strip())
    print("API key saved.")
    sys.exit()
assert args[args.index("-n") + 1] == "OpenFlip" and value("-w") == "127.0.0.1:0" and os.environ["LD_LIBRARY_PATH"]
if time.time() > MADE + 90 * 86400:
    sys.exit(10)
if (home / "key").read_text() != "right-key-123":
    sys.exit(1)
(home / "log").open("a").write("start\n")

KINDS = {"track": "My Song", "episode": "My Episode", "album": "My Album", "playlist": "My List"}
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
server = socket.create_server(("127.0.0.1", 0))
(home / "ws.port").write_text(f"{server.getsockname()[1]}\n")
remote = home / "remote"
remote.touch()
read = remote.stat().st_size
client, buffer = None, b""
songs, at, context = [], 0, None
status, position, since = "idle", 0, time.time()
shuffle, repeat, active = False, {"context": False, "track": False}, False
logged_in, slow = (home / "user").exists(), False


def entity(uri):
    kind = uri.split(":")[1]
    number = uri.split(":")[2]
    facts = {"identity": {"name": f"{KINDS[kind]} {number}"}}
    if kind in ("track", "episode"):
        facts.update(playback={"duration_ms": 60000}, creators=[{"entity": {"uri": f"spotify:artist:{who}", "decorations": {"identity": {"name": who}}}} for who in ("Ann", "Bj\u00f6rn")],
                     visual_identity={"cover": [{"url": f"{os.environ['COVERS']}small{number}", "size": "small"}, {"url": f"{os.environ['COVERS']}{number}", "size": "default"}]},
                     parent={"entity": {"uri": f"spotify:album:of{number}", "decorations": {"identity": {"name": f"Album of {number}"}}}})
    return {"uri": uri, "entity_type": kind, "decorations": facts}


def send(message):
    data = json.dumps(message, ensure_ascii=len(json.dumps(message)) % 2 == 0).encode()
    if client:
        # In two parts, as it may come.
        half = len(data) // 2
        for kind, part in ((0x01, data[:half]), (0x89, b"hi"), (0x80, data[half:])):
            size = bytes([len(part)]) if len(part) < 126 else b"\x7e" + len(part).to_bytes(2, "big")
            client.sendall(bytes([kind]) + size + part)


def where():
    now = position + (time.time() - since) * 1000 if status == "playing" else position
    return {"position_ms": int(now), "timestamp_ms": int(time.time() * 1000) + 5_000_000, "speed": 1.0 if status == "playing" else 0.0}


def tell():
    send({"type": "playback_state", "status": status, "item": entity(songs[at]) if songs else None, "context": entity(context) if context else None, "position": where(), "volume": 100,
          "is_active": active, "options": {"shuffle": shuffle, "repeat": "track" if repeat["track"] else "context" if repeat["context"] else "off"},
          "available_actions": {name: {} for name, on in (("pause", status == "playing"), ("seek", songs), ("skip_next", at + 1 < len(songs)), ("skip_prev", songs)) if on}})
    send({"type": "queue_changed", "previous": [], "upcoming": [{"uid": uri, "source": "context", "item": entity(uri)} for uri in songs[at + 1:at + 11]]})


def move(to, new="playing", ms=0):
    global at, status, position, since
    at, status, position, since = to, new, ms, time.time()
    tell()


def login():
    global logged_in
    logged_in = True
    send({"type": "auth_state", "logged_in": logged_in, "is_active": active, "device_name": "OpenFlip"})


def command(c):
    global songs, context, shuffle, active, status, logged_in, slow
    name = c["command"]
    (home / "log").open("a").write(json.dumps(c) + "\n")
    if name == "play":
        active = True
        if "uri" in c:
            kind = c["uri"].split(":")[1]
            context = c["uri"] if kind in ("album", "playlist") else None
            songs = [f"spotify:track:{kind}{i}" for i in range(20)] if context else [c["uri"]]
            send({"type": "playback_changed", "status": "buffering"})
            move(0)
        else:
            if slow:
                time.sleep(0.2)
                send({"type": "playback_changed", "status": "buffering"})
                time.sleep(0.2)
            move(at, ms=where()["position_ms"])
    elif name == "pause":
        if slow:                    # It says something else first
            send({"type": "position_sync", "position": where()})
            time.sleep(0.25)
        move(at, "paused", where()["position_ms"])
    elif name == "skip_next":
        move(at + 1)
    elif name == "skip_prev":
        move(max(at - 1, 0))
    elif name == "seek":
        if slow:
            send({"type": "position_sync", "position": where()})
            time.sleep(0.25)
        move(at, status, c["position_ms"])
    elif name == "set_shuffle":
        shuffle = c["enabled"]
        tell()
    elif name.startswith("set_repeat_"):
        repeat[name[11:]] = c["enabled"]
        tell()
    elif name == "add_to_queue":
        songs.insert(at + 1, c["uri"])
        tell()
    elif name == "activate":
        active = True
    elif name == "get_state":
        tell()
    # What only Spotify does
    elif name == "slow":
        slow = c["on"]
    elif name == "login":
        (home / "user").touch()
        login()
    elif name == "logout":
        (home / "user").unlink()
        logged_in = False
        send({"type": "auth_state", "logged_in": False, "is_active": False, "device_name": "OpenFlip"})
    elif name == "context":
        active, context, songs = True, c["context"], c["songs"]
        move(c["at"])
    elif name == "elsewhere":
        active, status = False, "paused"
        send({"type": "device_changed", "is_active": False, "device_name": "OpenFlip"})
    elif name == "crash":
        os._exit(1)


def frames():
    global buffer
    while len(buffer) >= 6:
        size, head = buffer[1] & 127, 2
        assert buffer[1] & 128
        if size == 126:
            size, head = int.from_bytes(buffer[2:4], "big"), 4
        if len(buffer) < head + 4 + size:
            return
        mask, body = buffer[head:head + 4], buffer[head + 4:head + 4 + size]
        kind, buffer = buffer[0] & 15, buffer[head + 4 + size:]
        body = bytes(b ^ mask[i & 3] for i, b in enumerate(body))
        if kind == 1:
            message = json.loads(body)
            assert message["type"] == "command"
            command(message)


while True:
    ready, _, _ = select.select([x for x in (server, client) if x], [], [], 0.03)
    if server in ready:
        client, _ = server.accept()
        ask = client.recv(4096).decode()
        key = ask.split("Sec-WebSocket-Key: ")[1].split("\r\n")[0]
        accept = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        client.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n".encode())
        send({"type": "auth_state", "logged_in": logged_in, "is_active": active, "device_name": "OpenFlip"})
    elif client in ready:
        more = client.recv(4096)
        if not more:
            client = None
            continue
        buffer += more
        frames()
    if remote.stat().st_size > read:
        with remote.open() as file:
            file.seek(read)
            lines = file.read()
        read += len(lines)
        for line in lines.splitlines():
            command(json.loads(line))
