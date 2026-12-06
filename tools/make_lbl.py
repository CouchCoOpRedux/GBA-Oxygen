#!/usr/bin/env python3
"""
Turn label scans into .lbl files for Oxygen.

    python3 make_lbl.py SCAN [SCAN ...] -o OUTPUT_FOLDER
    python3 make_lbl.py "GBA labels/" -o "SD/OxygenUI/labels"

Each scan (PNG, JPG, any size) becomes "<same name>.lbl": cropped to fill the
156x81 label slot, lightly sharpened, cut to 208 colors.
Name the scans like your ROMs ("Mario Kart Super Circuit (U) [!].png" for
"Mario Kart Super Circuit (U) [!].gba"); the menu also matches names that
differ only in tags like (U), [!] or (V1.1).

Or name the labels by game code, which the menu prefers over names:

    python3 make_lbl.py SCANS/ -o SD/OxygenUI/labels --roms "SD/GBA ROMS"

finds each scan's ROM (same name) and calls the label "AXVE-1.lbl": the game
code and version from the ROM header, so it only goes on that exact region and
revision. Add --any-version for "AXVE.lbl", for every revision of that code.
A label next to the ROM ("<rom name>.lbl") still beats both, for romhacks.

.lbl format: "AIRL", u16 width 156, u16 height 81, u16 colors (<= 208), u16 0,
the colors as BGR555 (u16 each), then 156x81 bytes: 1..colors, 0 for the
four rounded corners. Little-endian.

Needs Pillow (pip install pillow).
"""
import os, struct, sys
from PIL import Image, ImageFilter

LW, LH, COLORS = 156, 81, 208
CORNERS = [(0, 0), (1, 0), (0, 1), (LW - 1, 0), (LW - 2, 0), (LW - 1, 1),
           (0, LH - 1), (1, LH - 1), (0, LH - 2), (LW - 1, LH - 1), (LW - 2, LH - 1), (LW - 1, LH - 2)]


def label_rgb(path):
    im = Image.open(path).convert('RGB')
    s = max(LW / im.width, LH / im.height)
    w, h = max(LW, round(im.width * s)), max(LH, round(im.height * s))
    im = im.resize((w, h), Image.LANCZOS)
    l, t = (w - LW) // 2, (h - LH) // 2
    im = im.crop((l, t, l + LW, t + LH))
    im = im.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=2))
    return im.point(lambda v: ((v >> 3) << 3) | (v >> 5))   # what the GBA can show


def make(path, out_dir, name=None):
    q = label_rgb(path).quantize(colors=COLORS, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    px = bytearray(b + 1 for b in q.tobytes())
    used = max(px)
    pal = q.getpalette()[:used * 3]
    for x, y in CORNERS:
        px[y * LW + x] = 0
    data = bytearray(b'AIRL') + struct.pack('<4H', LW, LH, used, 0)
    for i in range(used):
        r, g, b = pal[i * 3:i * 3 + 3]
        data += struct.pack('<H', (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10))
    data += px
    name = name or os.path.splitext(os.path.basename(path))[0] + '.lbl'
    with open(os.path.join(out_dir, name), 'wb') as f:
        f.write(data)
    return name


def code_name(rom, any_version):
    """'AXVE-1.lbl' from the ROM header: game code at 0xAC, version byte at 0xBC"""
    with open(rom, 'rb') as f:
        h = f.read(0xC0)
    code = h[0xAC:0xB0].decode('latin-1')
    if len(h) < 0xC0 or not all(c.isalnum() for c in code):
        return None
    return f'{code}.lbl' if any_version else f'{code}-{h[0xBC]}.lbl'


def main(argv):
    any_version = '--any-version' in argv
    argv = [a for a in argv if a != '--any-version']
    roms = {}
    if '--roms' in argv:
        k = argv.index('--roms')
        d = argv[k + 1]
        argv = argv[:k] + argv[k + 2:]
        for f in os.listdir(d):
            if f.lower().endswith('.gba'):
                roms[os.path.splitext(f)[0].lower()] = os.path.join(d, f)
    if '-o' not in argv or argv.index('-o') == len(argv) - 1:
        sys.exit(__doc__)
    i = argv.index('-o')
    out_dir, inputs = argv[i + 1], argv[:i] + argv[i + 2:]
    os.makedirs(out_dir, exist_ok=True)
    files = []
    for p in inputs:
        if os.path.isdir(p):
            files += [os.path.join(p, f) for f in sorted(os.listdir(p))
                      if f.lower().endswith(('.png', '.jpg', '.jpeg', '.webp', '.bmp'))]
        else:
            files.append(p)
    for n, p in enumerate(files, 1):
        try:
            name = None
            if roms:
                rom = roms.get(os.path.splitext(os.path.basename(p))[0].lower())
                name = code_name(rom, any_version) if rom else None
                if not name:
                    print(f'{n}/{len(files)} no ROM with a game code for {p}: named after the scan')
            print(f'{n}/{len(files)} {make(p, out_dir, name)}')
        except Exception as e:
            print(f'{n}/{len(files)} skipped {p}: {e}')


if __name__ == '__main__':
    main(sys.argv[1:])
