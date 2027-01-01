"""Compile the simulator's ASCII artwork into compact RGB565 glyphs for LVGL."""
import json
from pathlib import Path

source = Path("simulator/brand.js").read_text(encoding="ascii")


def constant(name):
    return json.loads(source.split(f"const OPENFLIP_{name} = ", 1)[1].split(";", 1)[0])


def rgb565(level):
    n = min(255, int(level + 0.5))
    return ((n >> 3) << 11) | ((n >> 2) << 5) | (n >> 3)


glyphs = constant("GLYPHS")
print("#define OPENFLIP_VERSION " + json.dumps(constant("VERSION")))
for name, max_width, max_height in (("LOGO", 24, 16), ("SPLASH", 60, 51)):
    rows = constant(name)
    width = max(map(len, rows))
    if not (0 < len(rows) <= max_height and 0 < width <= max_width):
        raise ValueError(f"{name} exceeds the display bounds")
    if set("".join(rows)) - set(glyphs) - {" "}:
        raise ValueError(f"Unknown glyph in {name}")
    print(f"#define {name}_WIDTH {width}")
    print(f"static const char *const {name.lower()}_rows[] = {{")
    for row in rows:
        print("    " + json.dumps(row) + ",")
    print("};")

print("static const struct { uint16_t ink, paper; uint8_t bits[5]; } glyphs[128] = {")
for char, (shade, *bits) in glyphs.items():
    if len(bits) != 5 or not all(0 <= b < 8 for b in bits):
        raise ValueError(f"Bad bitmap for {char}")
    print(f"    [{ord(char)}] = {{ {rgb565(shade * 1.18)}, {rgb565(shade * .48)}, "
          f"{{{', '.join(map(str, bits))}}} }},")
print("};")

# Only the compact OpenFlip glyphs go on the phone.
matrix = constant("MATRIX")
gaps = matrix["gaps"]
if not gaps or not all(type(n) is int and 0 <= n <= 255 for n in gaps):
    raise ValueError("Invalid rain gap")
print("static const uint8_t rain_gaps[] = {" + ",".join(map(str, gaps)) + "};")
for name in ("marks", "digits"):
    print(f"static const uint8_t rain_{name}[][7] = {{")
    for row in matrix[name]:
        if len(row) != 7 or not all(0 <= n < 32 for n in row):
            raise ValueError("Invalid rain bitmap")
        print("    {" + ",".join(map(str, row)) + "},")
    print("};")
# Mirror the simulator atlas. A clock hit reuses the incoming tip colour.
colors = matrix["tips"] + matrix["trail"] + matrix["tips"] + matrix["fade"]
palette = []
for color in colors:
    red, green, blue = bytes.fromhex(color)
    palette.append((red >> 3) << 11 | (green >> 2) << 5 | (blue >> 3))
print("static const uint16_t rain_ink[] = {" + ",".join(map(str, palette)) + "};")

# Bake the digit lighting into RGB565. The phone only selects a colour.
print("static const uint16_t rain_shades[][sizeof(rain_ink)/sizeof(rain_ink[0])] = {")
for factors in matrix['light']:
    shades = []
    for color in colors:
        r, g, b = [min(255, (v * factor + 50) // 100)
                   for v, factor in zip(bytes.fromhex(color), factors)]
        shades.append((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3))
    print("    {" + ",".join(map(str, shades)) + "},")
print("};")
