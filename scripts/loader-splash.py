"""Generate the OpenFlip panel code inside a fresh, pinned lk2nd build tree."""
import hashlib
import itertools
from pathlib import Path
import struct
import sys


def patched_source(path, sha):
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != sha:
        raise SystemExit('Unexpected board patch source: ' + path.name)
    return raw.decode('utf-8')


def generate(src, frame):
    panel = src / 'lk2nd/device/2nd/spi-display.c'
    menu = src / 'lk2nd/device/menu/menu.c'
    spi = patched_source(panel, '523c298d9f96e652d7c7a603728ef50f14e0e7d9ab1513ce05fbfaeb5c564dce')
    ui = patched_source(menu, 'c4c0867489f623fbf085fe821e05dd8fa64f274c0f5ab83a0c51046f414ea8e5')
    pixels = struct.unpack('<76800H', frame.read_bytes())
    # Each pixel run uses two bytes. Index the small greyscale palette so the
    # densely shaded ASCII glyphs still fit the loader's 32 KiB artwork budget.
    palette = {}
    runs = []
    for color, group in itertools.groupby(pixels):
        index = palette.setdefault(color, len(palette))
        count = sum(1 for _ in group)
        while count:
            length = min(255, count)
            runs.append((length, index))
            count -= length
    size = 2 * (len(runs) + len(palette))
    if len(palette) > 256 or len(palette) < 2 or size > 32768:
        raise SystemExit('Unexpected splash frame complexity')
    colors = list(palette)
    if tuple(colors[i] for n, i in runs for _ in range(n)) != pixels:
        raise SystemExit('Splash encoding mismatch')
    encoded = ''.join(f'  {{{n}, {i}}},\n' for n, i in runs)
    start = spi.index('/**\n * Bananarchy boot splash')
    end = spi.index('/**\n * spi_display_setup()', start)
    renderer = """/* OpenFlip ASCII splash, generated from the native RGB565 frame. */
static const uint16_t openflip_colors[] = {
""" + ", ".join(map(str, colors)) + """
};
static const struct { uint8_t length, index; } openflip_runs[] = {
""" + encoded + """};

static void paint_boot_banner(struct fbcon_config *fb)
{
  if (!fb || !fb->base || fb->width != 240 || fb->height != 320 ||
      fb->stride != 240 || fb->bpp != 16)
    return;
  uint16_t *out = fb->base;
  for (unsigned i = 0; i < sizeof(openflip_runs)/sizeof(*openflip_runs); ++i)
    for (unsigned n = openflip_runs[i].length; n; --n)
      *out++ = openflip_colors[openflip_runs[i].index];
}

"""
    panel.write_text(spi[:start] + renderer + spi[end:])
    # Keep Fastboot running on its own thread. A key opens the interactive
    # menu without executing the currently selected action.
    anchor = 'y = incr * 2;\n\n\tfbcon_clear();'
    if ui.count(anchor) != 1:
        raise SystemExit('Unexpected Fastboot menu layout')
    ui = ui.replace(anchor, '''fbcon_puts("USB FASTBOOT   /   KEY FOR MENU", SILVER, 18, true);
    fbcon_flush();
    wait_key();

    ''' + anchor).replace('true, xstr(BOARD));', 'true, "OpenFlip");')
    menu.write_text(ui.replace('branded Bananarchy splash', 'OpenFlip splash'))
    print(f'OpenFlip splash: {size} bytes encoded, 153600 bytes decoded')


if __name__ == '__main__':
    generate(Path(sys.argv[1]), Path(sys.argv[2]))
