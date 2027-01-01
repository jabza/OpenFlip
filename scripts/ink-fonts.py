"""Build OpenFlip Ink from the original Terminus 4.49.1 bitmap sources.

Download https://distfiles.macports.org/terminus-font/terminus-font-4.49.1.tar.gz
and run python scripts/ink-fonts.py <archive>. No external packages required.
"""
import hashlib
import json
from pathlib import Path
import sys
import tarfile

ROOT = Path(__file__).resolve().parents[1]
FONTS = ROOT / "simulator/fonts"
SOURCE_HASH = "d961c1b781627bf417f9b340693d64fc219e0113ad3a3af1a3424c7aa373ef79"
NOTICE = """/* OpenFlip Ink, a modified subset of Terminus Font 4.49.1.
 * Copyright (C) 2020 Dimitar Toshkov Zhekov. SIL OFL 1.1.
 * Reserved Font Name "Terminus Font". See simulator/fonts/INK-OFL.txt.
 * Generated with scripts/ink-fonts.py. */
"""


def read_font(source, width, height, codepoints):
    rows = {}
    for block in source.split("STARTCHAR ")[1:]:
        header, _, bitmap = block.partition("\nBITMAP\n")
        code = int(header.split("\nENCODING ")[1].splitlines()[0])
        if code not in codepoints:
            continue
        if f"\nBBX {width} {height} 0 -4" not in header:
            raise ValueError(f"Unexpected bounding box for U+{code:04X}")
        # BDF pads the right side of each row out to a byte boundary.
        lines = bitmap.splitlines()[:height]
        rows[chr(code)] = [int(line, 16) >> (-width % 8) for line in lines]
    if set(map(ord, rows)) != set(codepoints):
        raise ValueError("Missing characters")
    return dict(width=width, height=height, rows=rows)


def lvgl(font, scale, groups):
    width = font["width"] * scale
    height = font["height"] * scale
    data = []
    descriptors = ["    {0},"]
    cmaps = []
    for start, count in groups:
        cmaps.append(f"    {{.range_start = {start}, .range_length = {count}, "
                     f".glyph_id_start = {len(descriptors)}, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY}},")
        for code in range(start, start + count):
            # Scale individual pixels for the clocks. LVGL 9 uses packed rows.
            glyph = ""
            for row in font["rows"][chr(code)]:
                bits = f"{row:0{font['width']}b}"
                glyph += "".join(bit * scale for bit in bits) * scale
            if len(glyph) != width * height or len(glyph) % 8:
                raise ValueError("Unexpected bitmap size")
            descriptors.append(f"    {{.bitmap_index = {len(data)}, .adv_w = {width * 16}, "
                               f".box_w = {width}, .box_h = {height}, .ofs_y = {-4 * scale}}},")
            data.extend(int(glyph[i:i+8], 2) for i in range(0, len(glyph), 8))
    bitmap = "\n".join("    " + "".join(f"0x{x:02x}, " for x in data[i:i+16]).rstrip()
                       for i in range(0, len(data), 16))
    return NOTICE + f"""#include <lvgl.h>

static const uint8_t bitmap[] = {{
{bitmap}
}};
static const lv_font_fmt_txt_glyph_dsc_t glyphs[] = {{
{chr(10).join(descriptors)}
}};
static const lv_font_fmt_txt_cmap_t maps[] = {{
{chr(10).join(cmaps)}
}};
static const lv_font_fmt_txt_dsc_t data = {{
    .glyph_bitmap = bitmap, .glyph_dsc = glyphs,
    .cmaps = maps, .cmap_num = {len(groups)}, .bpp = 1
}};
const lv_font_t ink_{height} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {height}, .base_line = {4 * scale},
    .underline_position = -2, .underline_thickness = 1,
    .dsc = &data
}};
"""


def write(path, data):
    path.write_bytes(data.encode("utf-8"))


def main(archive):
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SOURCE_HASH:
        sys.exit("Unexpected source archive hash")
    with tarfile.open(archive) as source:
        def read(name):
            return source.extractfile("terminus-font-4.49.1/" + name).read().decode("ascii")

        body = read_font(read("ter-u16n.bdf"), 8, 16, [*range(32, 127), 183])
        clock = read_font(read("ter-u20b.bdf"), 10, 20, range(48, 59))
        write(FONTS / "INK-OFL.txt", read("OFL.TXT"))
    payload = json.dumps(dict(body=body, clock=clock), separators=(",", ":"))
    write(FONTS / "ink.js", NOTICE + "const OPENFLIP_INK = " + payload + ";\n")
    write(ROOT / "native/ink_16.c", lvgl(body, 1, [(32, 95), (183, 1)]))
    write(ROOT / "native/ink_40.c", lvgl(clock, 2, [(48, 11)]))
    art = (ROOT / "simulator/brand.js").read_text(encoding="ascii")
    digits = json.loads(art.split("const OPENFLIP_CLOCK = ", 1)[1].split(";", 1)[0])
    matrix = lvgl(digits, 2, [(48, 11)]).replace(NOTICE, "/* OpenFlip clock from simulator/brand.js */\n")
    write(ROOT / "native/ink_60.c", matrix)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
