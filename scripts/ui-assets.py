"""Generate the fonts and icons in native/ui from pinned open sources.

    npm install --prefix DIR lv_font_conv@1.5.3 lucide-static@1.98.0 \\
        pixelarticons@2.4.2 simple-icons-font@16.42.0 @fontsource/inter@6.0.3
    pip install fonttools brotli
    python3 scripts/ui-assets.py DIR terminus-font-4.49.1.tar.gz

The generated files are committed, so only a change of glyphs needs this.
Licences: native/ui/LICENSES.md.
"""
import hashlib
import json
import re
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "native/ui"
TERMINUS = "d961c1b781627bf417f9b340693d64fc219e0113ad3a3af1a3424c7aa373ef79"

# name: (pixelarticons, lucide, "si:" and a Simple Icons code point, or "=" and letters)
ICONS = {
    "phone": ("phone", "phone"),
    "call_in": ("=call_in", "phone-incoming"),
    "call_out": ("phone-outgoing", "phone-outgoing"),
    "call_missed": ("=call_missed", "phone-missed"),
    "messages": ("message-text", "message-square"),
    "contacts": ("users", "users"),
    "person": ("user", "contact"),
    "recents": ("clock", "history"),
    "voicemail": ("radio", "voicemail"),
    "bell": ("bell", "bell"),
    "bell_off": ("bell-off", "volume-x"),
    "alarm": ("alarm-clock", "alarm-clock"),
    "timer": ("hourglass", "hourglass"),
    "stopwatch": ("watch", "timer"),
    "calculator": ("calculator", "calculator"),
    "calendar": ("calendar-text", "calendar"),
    "notes": ("notebook", "notebook-pen"),
    "camera": ("camera", "camera"),
    "gallery": ("image", "image"),
    "qr": ("qr-code", "qr-code"),
    "torch": ("lightbulb", "flashlight"),
    "browser": ("globe", "globe"),
    "web": ("link", "bookmark"),
    "uber": ("car", "car"),
    "wikipedia": ("book-open", "book-open"),
    "youtube": ("youtube", "si:0xf75e"),
    "spotify": ("music", "si:0xf50c"),
    "map": ("map", "map"),
    "settings": ("sliders", "settings"),
    "wifi": ("wifi", "wifi"),
    "bluetooth": ("=bluetooth", "bluetooth"),
    "signal": ("signal", "signal"),
    "sim": ("card", "card-sim"),
    "flight": ("=plane", "plane"),
    "data": ("sort-vertical", "arrow-up-down"),
    "volume": ("volume-2", "volume-2"),
    "mute": ("volume-x", "volume-x"),
    "vibrate": ("vibrate", "vibrate"),
    "brightness": ("sun", "sun"),
    "theme": ("colors-swatch", "palette"),
    "text": ("a-arrow-up", "a-large-small"),
    "clock": ("clock", "clock"),
    "cover": ("smartphone", "smartphone"),
    "moon": ("moon", "moon"),
    "lock": ("lock", "lock"),
    "key": ("key", "key-round"),
    "hidden": ("eye-off", "eye-off"),
    "battery": ("battery-medium", "battery-medium"),
    "charging": ("zap", "zap"),
    "storage": ("save", "hard-drive"),
    "update": ("download", "download"),
    "info": ("circle-info", "info"),
    "power": ("power", "power"),
    "restart": ("reload", "rotate-cw"),
    "check": ("check", "check"),
    "close": ("close", "x"),
    "more": ("chevron-right", "chevron-right"),
    "warning": ("warning-diamond", "triangle-alert"),
    "mic": ("mic", "mic"),
    "mic_off": ("mic-off", "mic-off"),
    "star": ("star", "star"),
    "search": ("search", "search"),
    "add": ("plus", "plus"),
    "delete": ("trash", "trash-2"),
    "edit": ("pencil", "pencil"),
    "send": ("mail-right", "send"),
    "keyboard": ("keyboard", "keyboard"),
    "shield": ("shield", "shield"),
    "usb": ("usb", "usb"),
    "headset": ("headphone", "headphones"),
    "grid": ("grid-3x3", "layout-grid"),
    "list": ("list-box", "list"),
    "shortcut": ("gamepad", "zap"),
    "language": ("languages", "languages"),
    "play": ("play", "play"),
    "pause": ("pause", "pause"),
    "food": ("=food", "utensils"),
    "bookmark": ("bookmark", "bookmark"),
    "zoom": ("zoom-in", "zoom-in"),
    "shuffle": ("shuffle", "shuffle"),
    "link": ("link", "link"),
    "home": ("home", "house"),
    "train": ("=train", "train-front"),
    "bank": ("=bank", "landmark"),
    "ticket": ("=ticket", "ticket"),
    "card": ("credit-card", "credit-card"),
    "mail": ("mail", "mail"),
    "attachment": ("attachment", "paperclip"),
    "video": ("video", "video"),
    "video_off": ("=video_off", "video-off"),
    "on_signal": ("=on_signal", "si:0xf4a7"),
    "on_telegram": ("=on_telegram", "si:0xf5aa"),
    "on_sms": ("=on_sms", "=SMS"),
    "assistant": ("sparkles", "sparkles"),
    "files": ("folder", "folder"),
    "music": ("music", "music"),
    "film": ("clapperboard", "clapperboard"),
    "pin": ("map-pin", "map-pin"),     # Where this phone is, and nothing else
}
BASE = 0xE000
# Hand-drawn on the same 12 x 12 cells where the set has no match.
PLANE = [".....##.....", ".....##.....", ".....##.....", "....####....", "..########..", "############",
         "###..##..###", ".....##.....", ".....##.....", "....####....", "...######...", "...#.##.#..."]
CALL = ["####........", "#..#........", "#..#........", "#..#........", "#.##........", "#.#.........",
        ".#.#........", ".#..#.......", "..#..##.###.", "...#...##..#", "....##.....#", "......######"]
CALL_IN = ["...#", "#.#.", "##..", "###."]
CALL_MISSED = ["#..#", ".##.", ".##.", "#..#"]
BLUETOOTH = ["............", ".....##.....", ".....#.#....", ".....#..#...", "..#..#..#...", "...#.#.#....",
             "....##......", "....##......", "...#.#.#....", "..#..#..#...", ".....#..#...", ".....#.#...."]
FOOD = [".#.#.#...##.", ".#.#.#..###.", ".#.#.#..###.", ".#.#.#..###.", ".#####..###.", "..###...###.",
        "...#....###.", "...#.....#..", "...#.....#..", "...#.....#..", "...#.....#..", "...#.....#.."]
TRAIN = ["..########..", ".#........#.", ".#.######.#.", ".#.#....#.#.", ".#.#....#.#.", ".#.######.#.",
         ".#........#.", ".#.#....#.#.", ".#........#.", "..########..", "...#....#...", "..#......#.."]
BANK = [".....##.....", "...##..##...", ".##......##.", "############", "............", ".##..##..##.",
        ".##..##..##.", ".##..##..##.", ".##..##..##.", "............", "############", "############"]
TICKET = ["............", "............", "############", "#......#...#", "#..........#", ".#.....#..#.",
          ".#........#.", "#......#...#", "#..........#", "############", "............", "............"]
VIDEO_OFF = ["#...........", ".#..........", "..#####.....", "#..#...#...#", "#...#..#.###", "#....#.##..#",
             "#.....##...#", "#......#...#", "#......##.##", ".######..#.#", "..........#.", "...........#"]
ON_SIGNAL = ["....####....", "..##....##..", ".#........#.", ".#........#.", "#..........#", "#..........#",
             "#..........#", "#..........#", ".#........#.", ".#........#.", "#.##....##..", "###.####...."]
ON_TELEGRAM = ["..........##", ".......#####", "....######.#", ".#######..##", "######...##.", "..###...###.",
               "...#..#####.", "...#.#####..", "...###.###..", "...##...##..", "...#....#...", "............"]
ON_SMS = ["............", "............", "###.#..#.###", "#...####.#..", "#...####.#..", "###.#..#.###",
          "..#.#..#...#", "..#.#..#...#", "###.#..#.###", "............", "............", "............"]
# ASCII, Latin-1, Latin Extended-A, punctuation, currency and arrows.
TEXT = [(0x20, 0x7E), (0xA0, 0x17F), (0x2013, 0x2014), (0x2018, 0x201A), (0x201C, 0x201E), (0x2020, 0x2022),
        (0x2026, 0x2026), (0x20AC, 0x20AC), (0x2190, 0x2193), (0x2212, 0x2212)]


def pixel_icon(path):
    """Pixelarticons are unions of axis-aligned boxes on a 24 x 24 grid."""
    svg = path.read_text()
    grid = [[0] * 24 for _ in range(24)]
    for d in re.findall(r' d="([^"]+)"', svg):
        tokens = re.findall(r"[a-zA-Z]|-?\d*\.?\d+", d)
        x = y = sx = sy = 0
        pts, polys, cmd, i = [], [], None, 0
        while i < len(tokens):
            if tokens[i].isalpha():
                cmd = tokens[i]
                i += 1
            if cmd in "zZ":
                polys.append(pts)
                pts, x, y = [], sx, sy
                continue
            if cmd in "mM":
                dx, dy = float(tokens[i]), float(tokens[i + 1])
                i += 2
                x, y = (x + dx, y + dy) if cmd == "m" else (dx, dy)
                sx, sy, pts = x, y, [(x, y)]
                cmd = "l" if cmd == "m" else "L"
                continue
            if cmd in "hH":
                x = float(tokens[i]) + (x if cmd == "h" else 0)
                i += 1
            elif cmd in "vV":
                y = float(tokens[i]) + (y if cmd == "v" else 0)
                i += 1
            elif cmd in "lL":
                dx, dy = float(tokens[i]), float(tokens[i + 1])
                i += 2
                x, y = (x + dx, y + dy) if cmd == "l" else (dx, dy)
            else:
                raise ValueError(f"{path.name}: {cmd}")
            pts.append((x, y))
        for row in range(24):
            for col in range(24):
                winding = 0
                for p in polys:
                    for (x0, y0), (x1, y1) in zip(p, p[1:] + p[:1]):
                        if x0 == x1 and x0 > col + .5 and min(y0, y1) <= row < max(y0, y1):
                            winding += 1 if y1 > y0 else -1
                if winding:
                    grid[row][col] = 1
    return grid


def drawn(name):
    whole = {"bluetooth": BLUETOOTH, "plane": PLANE, "food": FOOD, "train": TRAIN, "bank": BANK, "ticket": TICKET,
             "video_off": VIDEO_OFF, "on_signal": ON_SIGNAL, "on_telegram": ON_TELEGRAM, "on_sms": ON_SMS}
    if name in whole:
        return whole[name]
    sign = {"call_in": CALL_IN, "call_missed": CALL_MISSED}[name]
    return [row[:7] + sign[y - 1] + row[11:] if 1 <= y <= 4 else row for y, row in enumerate(CALL)]


def resize(grid, size):
    """Scale a 24-unit grid. 12, 24, 36 and 48 keep every two-unit block square."""
    ys = [y for y in range(24) if any(grid[y])]
    xs = [x for x in range(24) if any(r[x] for r in grid)]
    oy, ox = ys[0] % 2, xs[0] % 2
    out = [[0] * size for _ in range(size)]
    for y in range(size):
        for x in range(size):
            sy, sx = y * 24 // size + oy, x * 24 // size + ox
            if sy < 24 and sx < 24:
                out[y][x] = grid[sy][sx]
    return out


def bitmap_font(name, glyphs, height, base, note, behind=None):
    """One-bit LVGL font from {code: (advance, rows)} with rows of 0/1 lists.
    A sign that it lacks comes from the font behind it."""
    data, desc, maps = [], ["    {0},"], []
    codes = sorted(glyphs)
    groups = []
    for c in codes:
        if groups and groups[-1][1] == c - 1:
            groups[-1][1] = c
        else:
            groups.append([c, c])
    for a, b in groups:
        maps.append(f"    {{.range_start = {a}, .range_length = {b-a+1}, .glyph_id_start = {len(desc)}, "
                    ".type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},")
        for c in range(a, b + 1):
            adv, rows = glyphs[c]
            # Trim empty edges. This halves the tables of the larger sizes.
            ys = [i for i, r in enumerate(rows) if any(r)]
            if ys:
                xs = [x for x in range(len(rows[0])) if any(r[x] for r in rows)]
                x0, x1, y0, y1 = xs[0], xs[-1] + 1, ys[0], ys[-1] + 1
            else:
                x0 = x1 = y0 = y1 = 0
            desc.append(f"    {{.bitmap_index = {len(data)}, .adv_w = {adv*16}, .box_w = {x1-x0}, .box_h = {y1-y0}, "
                        f".ofs_x = {x0}, .ofs_y = {height-base-y1}}},")
            bits = "".join("1" if v else "0" for r in rows[y0:y1] for v in r[x0:x1])
            bits += "0" * (-len(bits) % 8)
            data += [int(bits[i:i+8], 2) for i in range(0, len(bits), 8)]
    lines = "\n".join("    " + ",".join(map(str, data[i:i+24])) + "," for i in range(0, len(data), 24))
    nl = "\n"
    return f"""/* {note}
 * Generated by scripts/ui-assets.py. */
#include <lvgl.h>

static const uint8_t bitmap[] = {{
{lines}
}};
static const lv_font_fmt_txt_glyph_dsc_t glyphs[] = {{
{nl.join(desc)}
}};
static const lv_font_fmt_txt_cmap_t maps[] = {{
{nl.join(maps)}
}};
static const lv_font_fmt_txt_dsc_t data = {{
    .glyph_bitmap = bitmap, .glyph_dsc = glyphs, .cmaps = maps, .cmap_num = {len(groups)}, .bpp = 1
}};
{f"LV_FONT_DECLARE({behind}){nl}" if behind else ""}const lv_font_t {name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {height}, .base_line = {base}, .dsc = &data{f", .fallback = &{behind}" if behind else ""}
}};
"""


def terminus(source, scale=1, only=None):
    glyphs = {}
    wanted = only or {c for a, b in TEXT for c in range(a, b + 1)}
    for block in source.split("STARTCHAR ")[1:]:
        code = int(re.search(r"ENCODING (-?\d+)", block)[1])
        if code not in wanted:
            continue
        w, h, _, low = map(int, re.search(r"BBX (\d+) (\d+) (-?\d+) (-?\d+)", block).groups())
        rows = []
        for line in block.partition("\nBITMAP\n")[2].splitlines()[:h]:
            bits = [int(b) for b in f"{int(line, 16):0{len(line)*4}b}"[:w]]
            rows += [[b for b in bits for _ in range(scale)]] * scale
        glyphs[code] = (w * scale, rows)
    return glyphs, h * scale, -low * scale


def convert(npm, name, size, bpp, fonts, behind=None):
    """Run lv_font_conv. Each font is (path, [range, ...])."""
    target = OUT / f"{name}.c"
    args = [str(npm / "lv_font_conv/lv_font_conv.js"), "--size", str(size), "--bpp", str(bpp), "--format", "lvgl",
            "--no-compress", "--no-prefilter", "--lv-include", "lvgl.h", "-o", str(target)]
    if behind:
        args += ["--lv-fallback", behind]
    for path, ranges in fonts:
        args += ["--font", str(path), "-r", ",".join(ranges)]
    subprocess.run(["node", *args], check=True)
    text = target.read_text(encoding="utf-8")
    # Drop the file's own build path and the unused fallback for LVGL 8.
    text = re.sub(r"/\*{79}.*?\*{78}/", f"/* {name}. Generated by scripts/ui-assets.py. See LICENSES.md. */", text, count=1, flags=re.S)
    target.write_text(text, encoding="utf-8", newline="\n")


def plain(path):
    """Drop the ligature table. lv_font_conv can't parse Lucide's."""
    from fontTools.ttLib import TTFont
    font = TTFont(path)
    if "GSUB" in font:
        del font["GSUB"]
    target = Path(tempfile.mkdtemp()) / (path.stem + ".ttf")
    font.flavor = None
    font.save(target)
    return target


def lettered(path, signs):
    """A font with one glyph for each word, as wide as its square. Letters this small are
    easier to read a little taller than they were drawn."""
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.boundsPen import BoundsPen
    from fontTools.pens.transformPen import TransformPen
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.ttLib import TTFont
    font = TTFont(path)
    glyphs, names, em, tall = font.getGlyphSet(), font.getBestCmap(), 1024, 1.3
    drawn = {".notdef": TTGlyphPen(None).glyph()}
    for code, word in signs.items():
        bounds, x, parts = BoundsPen(glyphs), 0, []
        for c in word:
            parts.append((glyphs[names[ord(c)]], x))
            x += glyphs[names[ord(c)]].width
            parts[-1][0].draw(TransformPen(bounds, (1, 0, 0, 1, parts[-1][1], 0)))
        left, low, right, high = bounds.bounds
        scale, pen = em / (right - left), TTGlyphPen(None)
        for glyph, at in parts:
            glyph.draw(TransformPen(pen, (scale, 0, 0, scale * tall, (at - left) * scale, em / 2 - (low + high) / 2 * scale * tall)))
        drawn[f"sign{code:x}"] = pen.glyph()
    made = FontBuilder(em, isTTF=True)
    made.setupGlyphOrder(list(drawn))
    made.setupCharacterMap({code: f"sign{code:x}" for code in signs})
    made.setupGlyf(drawn)
    made.setupHorizontalMetrics({name: (em, 0) for name in drawn})
    made.setupHorizontalHeader(ascent=em, descent=0)
    made.setupOS2(sTypoAscender=em, sTypoDescender=0, usWinAscent=em, usWinDescent=0)
    made.setupNameTable({"familyName": "Signs"})
    made.setupPost()
    target = Path(tempfile.mkdtemp()) / "signs.ttf"
    made.save(target)
    return target


def main(npm, archive):
    npm = npm / "node_modules"
    if hashlib.sha256(archive.read_bytes()).hexdigest() != TERMINUS:
        sys.exit("Unexpected Terminus archive")
    note = 'OpenFlip Ink, a modified subset of Terminus Font 4.49.1. SIL OFL 1.1, native/ui/LICENSES.md.'
    with tarfile.open(archive) as tar:
        def bdf(name):
            return tar.extractfile(f"terminus-font-4.49.1/{name}.bdf").read().decode("ascii")
        for name, file in (("ui_ink_16", "ter-u16n"), ("ui_ink_16b", "ter-u16b"), ("ui_ink_20", "ter-u20n"),
                           ("ui_ink_20b", "ter-u20b"), ("ui_ink_24b", "ter-u24b")):
            glyphs, height, base = terminus(bdf(file))
            (OUT / f"{name}.c").write_text(bitmap_font(name, glyphs, height, base, note, f"ui_emoji_{min(height, 20)}"), newline="\n")
        glyphs, height, base = terminus(bdf("ter-u32b"), 2, set(range(0x2D, 0x3B)) | {0x20})
        (OUT / "ui_ink_64.c").write_text(bitmap_font("ui_ink_64", glyphs, height, base, note), newline="\n")

    grids = {}
    for i, (name, (pixel, _)) in enumerate(ICONS.items()):
        if pixel[0] == "=":
            grids[BASE + i] = [[int(c == "#") for c in row for _ in "ab"] for row in drawn(pixel[1:]) for _ in "ab"]
        else:
            grids[BASE + i] = pixel_icon(npm / f"pixelarticons/svg/{pixel}.svg")
    for size in (12, 24, 36):
        glyphs = {c: (size, resize(g, size)) for c, g in grids.items()}
        (OUT / f"ui_pixel_{size}.c").write_text(bitmap_font(
            f"ui_pixel_{size}", glyphs, size, 0, "Pixelarticons 2.4.2, MIT. See LICENSES.md."), newline="\n")

    points = json.loads((npm / "lucide-static/font/codepoints.json").read_text())
    line, brand, words = [], [], {}
    for i, (name, (_, smooth)) in enumerate(ICONS.items()):
        if smooth.startswith("si:"):
            brand.append(f"{smooth[3:]}=>{BASE+i:#x}")
        elif smooth[0] == "=":
            words[BASE + i] = smooth[1:]
        else:
            line.append(f"{points[smooth]:#x}=>{BASE+i:#x}")
    icons = [(plain(npm / "lucide-static/font/lucide.ttf"), line), (npm / "simple-icons-font/font/SimpleIcons.ttf", brand),
             (lettered(npm / "@fontsource/inter/files/inter-latin-700-normal.woff2", words), [f"{c:#x}" for c in words])]
    for size in (16, 24, 36):
        convert(npm, f"ui_line_{size}", size, 4, icons)
        # Both sources draw on a square em. Use it as the line box so that
        # an icon lands where its square is, whatever its own extent.
        path = OUT / f"ui_line_{size}.c"
        text = re.sub(r"\.line_height = \d+", f".line_height = {size}", path.read_text(encoding="utf-8"))
        text = re.sub(r"\.base_line = -?\d+", ".base_line = 0", text)
        path.write_text(text, encoding="utf-8", newline="\n")

    def inter(weight, latin=True):
        files = npm / "@fontsource/inter/files"
        base = [(plain(files / f"inter-latin-{weight}-normal.woff2"), [
            "0x20-0x7e", "0xa0-0xff", "0x2013-0x2014", "0x2018-0x201a", "0x201c-0x201e", "0x2022", "0x2026", "0x20ac",
            "0x2212"])]
        return base + [(plain(files / f"inter-latin-ext-{weight}-normal.woff2"), ["0x100-0x17f"])]
    convert(npm, "ui_sans_14", 14, 4, inter(500), "ui_emoji_s16")
    convert(npm, "ui_sans_17", 17, 4, inter(500), "ui_emoji_s20")
    convert(npm, "ui_sans_17b", 17, 4, inter(600), "ui_emoji_s20")
    convert(npm, "ui_sans_21", 21, 4, inter(500), "ui_emoji_s20")
    convert(npm, "ui_sans_21b", 21, 4, inter(600), "ui_emoji_s20")
    convert(npm, "ui_sans_68", 68, 4, [(plain(npm / "@fontsource/inter/files/inter-latin-300-normal.woff2"),
                                         ["0x20", "0x2d-0x3a"])])

    names = ",\n    ".join("UI_ICON_" + n.upper() for n in ICONS)
    (OUT / "icons.h").write_text(f"""/* Generated by scripts/ui-assets.py. Values index both icon fonts. */
#pragma once

enum ui_icon {{
    UI_ICON_NONE = -1,
    {names},
    UI_ICONS
}};
""", newline="\n")


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
