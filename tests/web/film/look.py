"""Reads what drive.py kept: which pictures of the film came, when, and some as PNG.

    look.py OUT --list --gaps      how many a second, how late, and where the film stood still
    look.py OUT --at 4 8.5         the screen at these seconds, as OUT/at4.png
    look.py OUT 3 -1               pictures by their number, twice as large
"""
import json, sys, subprocess
import numpy as np
out = sys.argv[1]
log = json.load(open(out + "/log.json"))
raw = open(out + "/frames.bin", "rb").read()
at, got, k = 0, [], 0
pics = []
for t, size in log["frames"]:
    f = np.frombuffer(raw[at:at + size], "<u2").reshape(-1, 240); at += size
    pics.append((t, f))
def rgb(f):
    return np.stack([(f >> 11 << 3), (f >> 5 & 63) << 2, (f & 31) << 3], -1).astype(np.uint8)
def number(f, y0=0):
    s = 240 / 426; n = 0
    y = y0 + int(50 * s)
    for b in range(10):
        v = rgb(f)[y, int((13 + b * 40 + 20) * s)]
        if v.max() - v.min() > 40: return None
        n = n * 2 + (v[1] > 140)
    return n
if "--list" in sys.argv:
    seen = [(t, number(f)) for t, f in pics]
    film = [(t, n) for t, n in seen if n is not None]
    last, order = None, []
    for t, n in film:
        if n != last: order.append((t, n)); last = n
    order = order[1:] # the first stands still until somebody presses Play
    if len(order) > 2:
        span = order[-1][0] - order[0][0]
        gaps = np.diff([t for t, _ in order])
        print(f"{len(order)} different film pictures in {span:.2f} s = {(len(order)-1)/span:.1f} a second, longest wait {gaps.max()*1000:.0f} ms, back {sum(b[1]<a[1] for a,b in zip(order,order[1:]))}")
        late = [t - n / 30 for t, n in order]
        print("late against the first: %.0f to %.0f ms" % (1000*(min(late)-late[0]), 1000*(max(late)-late[0])))
for t, x in log["texts"]: print("%.2f" % t, repr(x)[:150])
if "--at" in sys.argv:
    for a in sys.argv[sys.argv.index("--at") + 1:]:
        if a.startswith("--"): break
        t, f = [p for p in pics if p[0] <= float(a)][-1]
        g = np.zeros((320, 244, 3), np.uint8) + 128; g[:f.shape[0], :240] = rgb(f)
        open(out + "/x.ppm", "wb").write(b"P6 244 320 255\n" + g.tobytes())
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", out + "/x.ppm", out + f"/at{a}.png"])
    sys.exit()
picks = [int(a) for a in sys.argv[2:] if a.lstrip("-").isdigit()]
for i in picks:
    t, f = pics[i]
    open(out + f"/{i}.ppm", "wb").write(b"P6 240 %d 255\n" % f.shape[0] + rgb(f).tobytes())
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", out + f"/{i}.ppm", "-vf", "scale=iw*2:ih*2:flags=neighbor", out + f"/{i}.png"])
    print("picture", i, "at %.2f" % t)
if "--gaps" in sys.argv:
    print([(round(a[0], 2), round(b[0] - a[0], 2), b[1] - a[1]) for a, b in zip(order, order[1:]) if b[0] - a[0] > 0.08])
