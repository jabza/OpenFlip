"""Compile the shared OpenFlip mark, palette and rain artwork for LVGL."""
import json
from pathlib import Path

source = Path("simulator/brand.js").read_text(encoding="ascii")


def constant(name):
    return json.loads(source.split(f"const OPENFLIP_{name} = ", 1)[1].split(";", 1)[0])


print("#define OPENFLIP_VERSION " + json.dumps(constant("VERSION")))
rows = constant("LOGO")
width = max(map(len, rows))
stroke = len(rows[0])
bar = rows[-1].index("_")
if not (0 < len(rows) <= 16 and len(rows) % 2 == 0 and
        stroke >= 2 and len(rows) // 2 + stroke <= bar < width <= 24):
    raise ValueError("Invalid status mark geometry")
print(f"#define LOGO_WIDTH {width}")
print(f"#define LOGO_STROKE {stroke}")
print(f"#define LOGO_BAR {bar}")
print("static const char *const logo_rows[] = {")
for row in rows:
    print("    " + json.dumps(row) + ",")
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
