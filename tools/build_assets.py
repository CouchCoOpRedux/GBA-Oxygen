#!/usr/bin/env python3
"""
Asset builder for Oxygen.

Turns the cartridge shell, label scans and the menu chrome into GBA-ready data
(tiles, maps and 15-bit palettes) and writes source/assets.c + source/assets.h.
This is also the first draft of what the companion app will do for each game.

Layout it produces
  BG palette   0       backdrop (navy)
               1..7    center cart shell ramp     (per game)
               8..215  center cart label colors   (per game, <=208)
               224..   bank 14: background dots + cart shadow
               240..   bank 15: menu chrome (tab bar, button bar)
  OBJ palette  0       transparent
               1+62k .. 62+62k   cart slot k (k = 0..3), one half-size cart each
"""
import sys, os
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from shellramp import ramp

SHELL = np.load(os.path.join(HERE, 'shell_idx.npy'))          # 125x200 shell palette indices 0..7
CW, CH = 200, 125
LW, LH, LX, LY = 156, 81, 22, 28                                # label slot on the shell
TX0, TX1, CAP_Y = 18, 182, 16                                   # title window on the shell
F  = ImageFont.truetype(os.path.join(HERE, 'Silkscreen-Regular.ttf'), 8)
FB = ImageFont.truetype(os.path.join(HERE, 'Silkscreen-Bold.ttf'), 8)

GAMES = []   # the kernel carries no label art: labels come from .lbl files on the SD card
LABEL_COLORS = 208
HALF_COLORS = 62
ACCENT = '#A8CCF5'   # Ice

# ---------------------------------------------------------------- helpers
def c15(c):
    return tuple(((v >> 3) << 3) | (v >> 5) for v in c[:3])
def hx(h):
    return c15(tuple(int(h[i:i + 2], 16) for i in (1, 3, 5)))
def bgr555(c):
    r, g, b = c[:3]
    return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10)
CORNERS = [(0,0),(1,0),(0,1),(LW-1,0),(LW-2,0),(LW-1,1),(0,LH-1),(1,LH-1),(0,LH-2),(LW-1,LH-1),(LW-2,LH-1),(LW-1,LH-2)]

def label_rgb(path):
    """Scan of any size -> 156x81 RGB, cover-fit, lightly sharpened, 15-bit."""
    im = Image.open(path).convert('RGB')
    s = max(LW / im.width, LH / im.height)
    w, h = round(im.width * s), round(im.height * s)
    im = im.resize((w, h), Image.LANCZOS)
    l, t = (w - LW) // 2, (h - LH) // 2
    im = im.crop((l, t, l + LW, t + LH))
    if w > LW * 2 or h > LH * 2 or True:
        im = im.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=2))
    return im.point(lambda v: ((v >> 3) << 3) | (v >> 5))

def title_mask(title):
    t = title.upper()
    w = int(F.getlength(t)) + 1
    m = Image.new('L', (w + 1, 6))
    d = ImageDraw.Draw(m); d.fontmode = '1'
    d.text((0, -4), t, font=F, fill=255)
    return np.array(m) > 0   # 6 rows: 5 cap rows + spare

def title_strip(title):
    """Title as shell palette indices: 6 = lit letter, 2 = shadow, 0 = none. 6 rows tall."""
    mk = title_mask(title)
    h, w = mk.shape
    out = np.zeros((h + 1, w + 1), np.uint8)
    ys, xs = np.nonzero(mk)
    out[ys + 1, xs + 1] = 2
    out[ys, xs] = 6
    return out

def stamp(idx_img, strip, scroll=0):
    """Stamp a title strip onto a 125x200 index image (shell indices), clipped to the window."""
    room = TX1 - TX0
    w = strip.shape[1]
    x0 = TX0 + (room - w) // 2 if w <= room else TX0 - scroll
    for yy in range(strip.shape[0]):
        for xx in range(w):
            v = strip[yy, xx]
            X, Y = x0 + xx, CAP_Y + yy
            if v and TX0 <= X <= TX1 and idx_img[Y, X]:
                idx_img[Y, X] = v

# ---------------------------------------------------------------- per-game data
def build_game(key, title, shell_hex, installed):
    path = os.path.join(ROOT, 'art', 'labels', key + '.png')
    lab = label_rgb(path)
    # center cart: label quantized to 208 colors, mapped to BG indices 8..215
    q = lab.quantize(colors=LABEL_COLORS, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    lpal = q.getpalette()[:LABEL_COLORS * 3]
    lidx = np.array(q, np.uint8)
    full = SHELL.copy().astype(np.uint8)                 # shell ramp indices 1..7 already
    lab_area = full[LY:LY + LH, LX:LX + LW]
    corner = np.zeros((LH, LW), bool)
    for (x, y) in CORNERS: corner[y, x] = True
    lab_area[~corner] = lidx[~corner] + 8
    shell_pal = [c15(c) for c in ramp(shell_hex)]        # index 0..7 (0 unused)
    bg_pal = [(0, 0, 0)] * 216
    for i in range(1, 8): bg_pal[i] = shell_pal[i]
    for i in range(min(LABEL_COLORS, len(lpal) // 3)):
        bg_pal[8 + i] = c15(tuple(lpal[i * 3:i * 3 + 3]))
    # 8bpp tiles, 25 x 16 tiles (200 x 128), row-major
    canvas = np.zeros((128, 200), np.uint8); canvas[:CH] = full
    tiles = bytearray()
    for ty in range(16):
        for tx in range(25):
            tiles += canvas[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8].tobytes()
    strip = title_strip(title)
    # half-size cart for sprites (title stamped), RGBA -> 62 colors
    rgba = np.zeros((CH, CW, 4), np.uint8)
    stamped = full.copy(); stamp(stamped, strip)
    for i in range(1, 216):
        m = stamped == i
        if m.any(): rgba[m] = bg_pal[i] + (255,)
    im = Image.fromarray(rgba, 'RGBA').resize((100, 63), Image.LANCZOS)
    a = np.array(im)
    opaque = a[..., 3] >= 128
    rgb = Image.fromarray(a[..., :3], 'RGB')
    hq = rgb.quantize(colors=HALF_COLORS, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    hidx = np.array(hq, np.uint8) + 1
    hidx[~opaque] = 0
    hpal = hq.getpalette()[:HALF_COLORS * 3]
    half_pal = [c15(tuple(hpal[i * 3:i * 3 + 3])) if i * 3 + 2 < len(hpal) else (0, 0, 0) for i in range(HALF_COLORS)]
    half = np.zeros((64, 128), np.uint8); half[:63, 14:114] = hidx
    # four copies, one per OBJ palette slot; 1D sprite order: left 64x64 then right 64x64
    slots = []
    for k in range(4):
        hk = half.copy(); hk[hk > 0] += 62 * k
        data = bytearray()
        for sx in (0, 64):
            for ty in range(8):
                for tx in range(8):
                    data += hk[ty * 8:ty * 8 + 8, sx + tx * 8:sx + tx * 8 + 8].tobytes()
        slots.append(bytes(data))
    return dict(key=key, title=title, installed=installed, tiles=bytes(tiles),
                bg_pal=[bgr555(c) for c in bg_pal[1:216]], half_pal=[bgr555(c) for c in half_pal],
                slots=slots, strip=strip, band=full[CAP_Y:CAP_Y + 8, :].copy(),
                plain=full, pal_rgb=bg_pal)

# ---------------------------------------------------------------- blank label template
# Games without a label scan (homebrew, anything not scraped) get a printed-looking blank
# label drawn by the ROM with the game's name. Here: the grey shell with an empty label,
# at all three sizes. The label colors are filled in per game at runtime:
#   center cart  BG indices 8..11      half-size  indices 58..61     thumb  indices 251..254
BLANK_SHELL = '#5E6168'
BLANK_NAVY = hx('#1E2246')
HALF_LABEL = (25, 14, 78, 40)      # x, y, w, h inside the 128x64 half sprite pair
THUMB_LABEL = (7, 9, 50, 26)       # inside the 64x40 thumb

def build_blank():
    full = SHELL.copy().astype(np.uint8)
    lab_area = full[LY:LY + LH, LX:LX + LW]
    corner = np.zeros((LH, LW), bool)
    for (x, y) in CORNERS: corner[y, x] = True
    lab_area[~corner] = 8
    shell_pal = [c15(c) for c in ramp(BLANK_SHELL)]
    pal_rgb = [(0, 0, 0)] * 216
    for i in range(1, 8): pal_rgb[i] = shell_pal[i]
    pal_rgb[8] = BLANK_NAVY
    canvas = np.zeros((128, 200), np.uint8); canvas[:CH] = full
    tiles = bytearray()
    for ty in range(16):
        for tx in range(25):
            tiles += canvas[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8].tobytes()
    # half size, shell only: 14 colors (1..14), 15..61 left for the label (47)
    rgba = np.zeros((CH, CW, 4), np.uint8)
    for i in range(1, 9):
        m = full == i
        if m.any(): rgba[m] = pal_rgb[i] + (255,)
    im = Image.fromarray(rgba, 'RGBA').resize((100, 63), Image.LANCZOS)
    a = np.array(im); opaque = a[..., 3] >= 128
    hq = Image.fromarray(a[..., :3], 'RGB').quantize(colors=14, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    hidx = np.array(hq, np.uint8) + 1; hidx[~opaque] = 0
    hp = hq.getpalette()
    half_pal = [bgr555(c15(tuple(hp[i * 3:i * 3 + 3]))) if i < 14 and i * 3 + 2 < len(hp) else 0 for i in range(HALF_COLORS)]
    half = np.zeros((64, 128), np.uint8); half[:63, 14:114] = hidx
    slots = []
    for k in range(4):
        hk = half.copy(); hk[hk > 0] += 62 * k
        data = bytearray()
        for sx in (0, 64):
            for ty in range(8):
                for tx in range(8):
                    data += hk[ty * 8:ty * 8 + 8, sx + tx * 8:sx + tx * 8 + 8].tobytes()
        slots.append(bytes(data))
    # thumb, shell only: 40 colors (1..40), 41..254 for the label
    im = Image.fromarray(rgba, 'RGBA').resize((64, 40), Image.LANCZOS)
    a = np.array(im); opaque = a[..., 3] >= 140
    q = Image.fromarray(a[..., :3], 'RGB').quantize(colors=40, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    idx = np.array(q, np.uint8) + 1; idx[~opaque] = 0
    qp = q.getpalette()
    tpal = [bgr555(c15(tuple(qp[i * 3:i * 3 + 3]))) if i < 40 and i * 3 + 2 < len(qp) else 0 for i in range(255)]
    tc = np.zeros((64, 64), np.uint8); tc[:40] = idx
    thumb = bytearray()
    for ty in range(8):
        for tx in range(8):
            thumb += tc[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8].tobytes()
    return dict(tiles=bytes(tiles), bg_pal=[bgr555(c) for c in pal_rgb[1:216]], half_pal=half_pal,
                slots=slots, band=full[CAP_Y:CAP_Y + 8, :].copy(), thumb=bytes(thumb), thumb_pal=tpal,
                shell15=bgr555(hx(BLANK_SHELL)))

# ---------------------------------------------------------------- cart shell colors
# The template cart is grey. Another shell color is a palette swap: each grey in the
# template is replaced by the color at the same lightness offset (the same rule as
# shellramp.ramp), looked up by the grey's lightness in a 64-step table per color.
SHELLS = [  # name, color.  0..11 can be picked in the Library; 12.. come from the game code table
    ('Grey', '#5E6168'), ('Black', '#2A2B30'), ('White', '#C9CBD1'), ('Red', '#C8323C'),
    ('Blue', '#3558B8'), ('Green', '#2E8F57'), ('Lime', '#8CC63F'), ('Purple', '#6A4BA8'),
    ('Orange', '#E8782E'), ('Yellow', '#E8C33A'), ('Pink', '#E77BA8'), ('Teal', '#2AA3A0'),
    ('Ruby', '#C0303A'), ('Sapphire', '#3355B5'), ('Emerald', '#2FA36B'), ('Fire Red', '#E0553A'),
    ('Leaf Green', '#6FBE4A'),
]
SHELL_PICKABLE = 12
SHELL_CODES = [('AXV', 12), ('AXP', 13), ('BPE', 14), ('BPR', 15), ('BPG', 16)]   # Pokemon Ruby, Sapphire, Emerald, FireRed, LeafGreen

def shell_ramps():
    import colorsys
    def hls(hexc):
        r, g, b = [int(hexc[i:i + 2], 16) / 255 for i in (1, 3, 5)]
        return colorsys.rgb_to_hls(r, g, b)
    _, l0, _ = hls(SHELLS[0][1])
    out = []
    for name, hexc in SHELLS:
        h, l, sat = hls(hexc)
        row = []
        for b in range(64):
            L = max(0, min(1, l + (b / 63 - l0)))
            r, g, bb = colorsys.hls_to_rgb(h, L, sat)
            row.append(bgr555((int(r * 255), int(g * 255), int(bb * 255))))
        out.append(row)
    return out

# ---------------------------------------------------------------- menu chrome
BG = hx('#1E2246'); BAR = hx('#161937'); LINE = hx('#2E3266'); INK = hx('#FFF4DC')
MUTED = hx('#B9B4D9'); ACC = hx(ACCENT); GREYB = hx('#A4A6B0')
# Text on accent chips is always navy, even when the theme's background is light. It gets its
# own palette entry, so it is drawn with a color key that differs from BG by one unit.
NAVY = (BG[0], BG[1], BG[2] ^ 1)
CORAL = hx('#FF8C7A'); TEAL = hx('#7FDCE3')
CORNER_W = 32                                               # date / clock tiles: 4 tiles each side
GREEN = hx('#7FD98C'); RED = hx('#F0646E')                  # EN / DIS badges
THEME_BARS = ['#7FDCE3', '#B9B4D9', '#8FD6A0', '#FF9E8A']   # storage-bar colors for plain grey carts

def chip(d, x, y, txt, bg, fg, font=F, padx=2, r=2):
    w = int(d.textlength(txt, font=font)); d.rounded_rectangle([x, y, x + w + padx * 2 - 1, y + 9], r, fill=bg)
    d.text((x + padx, y - 2), txt, font=font, fill=fg); return x + w + padx * 2

TAB_GAP = 1
def draw_tabbar(d, active, title=None):
    """Tab bar. The corners stay free: the ROM draws the date (left) and clock (right) there.
    With title set, a plain centered heading replaces the tabs (sub-screens like Cheats)."""
    d.rectangle([0, 0, 239, 13], fill=BAR); d.line([0, 13, 239, 13], fill=LINE)
    if title:
        w = int(FB.getlength(title)); d.text(((240 - w) // 2, 0), title, font=FB, fill=INK); return
    def tabs(x, draw=True):
        x0 = x
        x = (chip(d, x, 2, 'L', LINE, MUTED) if draw else x + int(F.getlength('L')) + 4) + TAB_GAP
        for name in ('Installed', 'Library', 'Browser'):
            if name == active: x = (chip(d, x, 2, name, ACC, NAVY, FB, 3, 4) if draw else x + int(FB.getlength(name)) + 6) + TAB_GAP
            else:
                if draw: d.text((x + 2, 0), name, font=F, fill=MUTED)
                x += int(F.getlength(name)) + 4 + TAB_GAP
        x = (chip(d, x, 2, 'R', LINE, MUTED) if draw else x + int(F.getlength('R')) + 4)
        return x - x0
    w = tabs(0, False)
    assert w <= 240 - 2 * CORNER_W, w
    tabs((240 - w) // 2)

def draw_buttonbar(d, b_word, sel_word, a_word):
    d.rectangle([0, 146, 239, 159], fill=BAR); d.line([0, 146, 239, 146], fill=LINE)
    def button(x, key, txt):
        kw = int(FB.getlength(key)) + 4
        chip(d, x, 149, key, GREYB, NAVY, FB, 2, 3); d.text((x + kw + 3, 147), txt, font=F, fill=INK)
    def bw(key, txt): return int(FB.getlength(key)) + 4 + 3 + int(F.getlength(txt))
    button(4, 'B', b_word)
    if sel_word: button((240 - bw('Sel', sel_word)) // 2, 'Sel', sel_word)
    button(236 - bw('A', a_word), 'A', a_word)

def build_ui():
    def layer(play_word, sel_word='More'):
        im = Image.new('RGBA', (240, 160), (0, 0, 0, 0)); d = ImageDraw.Draw(im); d.fontmode = '1'
        draw_tabbar(d, 'Library')
        draw_buttonbar(d, 'Back', sel_word, play_word)
        return im
    ui = [layer(p, 'Options') for p in ('Play', 'Install')]
    # background: dots + soft shadow under the center cart
    dot = c15(tuple(round(b * 0.93 + i * 0.07) for b, i in zip(BG, INK)))
    shadow = c15(tuple(round(v * 0.65) for v in BG))
    bgim = Image.new('RGBA', (240, 160), (0, 0, 0, 0)); px = bgim.load()
    for y in range(1, 160, 4):
        for x in range(1, 240, 4): px[x, y] = dot + (255,)
    ImageDraw.Draw(bgim).ellipse([40, 134, 200, 140], fill=shadow + (255,))
    return BG, ui, bgim

# ---------------------------------------------------------------- Installed tab (mode 4 bitmap)
# Base colors live at 0..127; color i dimmed under an overlay lives at 128 + i,
# so the ROM dims the whole screen by OR-ing 0x80 into every pixel.
INST_NAMES = ['BG', 'DOT', 'BAR', 'LINE', 'INK', 'MUTED', 'ACC', 'GREYB', 'CORAL', 'TEAL', 'HATCH', 'GREEN', 'RED', 'NAVY']
INST_GAME_BASE = 16          # game g: bar color 16 + 2g, its shade 17 + 2g
PANEL = (155, 17, 235, 120)  # details panel box
def mix(a, b, t): return c15(tuple(round(x * (1 - t) + y * t) for x, y in zip(a, b)))

def game_bar_colors():
    out, k = [], 0
    for key, title, shell, inst, blocks in GAMES:
        if shell.upper() == '#5E6168': out.append(hx(THEME_BARS[k % len(THEME_BARS)])); k += 1
        else: out.append(hx(shell))
    return out

def build_installed():
    dot = c15(tuple(round(b * 0.93 + i * 0.07) for b, i in zip(BG, INK)))
    base = [BG, dot, BAR, LINE, INK, MUTED, ACC, GREYB, CORAL, TEAL, mix(BAR, MUTED, 0.18), GREEN, RED, NAVY]
    base += [(0, 0, 0)] * (INST_GAME_BASE - len(base))
    for c in game_bar_colors(): base += [c, mix(c, (0, 0, 0), 0.28)]
    assert len(base) <= 128
    base += [(0, 0, 0)] * (128 - len(base))
    pal = base + [mix(c, (10, 12, 30), 0.62) for c in base]
    lut = {}
    for i, c in enumerate(base):
        lut.setdefault(c, i)
    im = Image.new('RGB', (240, 160), BG); d = ImageDraw.Draw(im); d.fontmode = '1'
    px = im.load()
    for y in range(1, 160, 4):
        for x in range(1, 240, 4): px[x, y] = dot
    draw_tabbar(d, 'Installed')
    draw_buttonbar(d, 'Back', 'Options', 'Play')
    x0, y0, x1, y1 = PANEL
    d.rounded_rectangle([x0, y0, x1, y1], 4, fill=BAR, outline=LINE)
    for i, lab in enumerate(['Size', 'Save', 'Reset', 'Cheat', 'Game code']):
        d.text((x0 + 4, 63 + 9 * i - 2), lab, font=F, fill=MUTED)
    d.text((4, 123 - 2), 'Flash · 120 MB', font=F, fill=MUTED)
    def index(img):
        p2 = img.load(); a = np.zeros((160, 240), np.uint8)
        for y in range(160):
            for x in range(240): a[y, x] = lut[p2[x, y]]
        return a
    # cheat screen: same dots, a heading instead of tabs, its own buttons
    ch = Image.new('RGB', (240, 160), BG); dc = ImageDraw.Draw(ch); dc.fontmode = '1'
    pc = ch.load()
    for y in range(1, 160, 4):
        for x in range(1, 240, 4): pc[x, y] = dot
    draw_tabbar(dc, None, 'Cheats')
    draw_buttonbar(dc, 'Back', '', 'Change')
    # Browser: tab bar with Browser active, an empty button bar (the ROM draws the buttons)
    def dotted():
        img = Image.new('RGB', (240, 160), BG); dd = ImageDraw.Draw(img); dd.fontmode = '1'
        pp = img.load()
        for y in range(1, 160, 4):
            for x in range(1, 240, 4): pp[x, y] = dot
        return img, dd
    br, db = dotted()
    draw_tabbar(db, 'Browser')
    db.rectangle([0, 146, 239, 159], fill=BAR); db.line([0, 146, 239, 146], fill=LINE)
    # plain: an empty title bar and button bar (Settings, Keyboard, Writing to NOR)
    pl, dp = dotted()
    dp.rectangle([0, 0, 239, 13], fill=BAR); dp.line([0, 13, 239, 13], fill=LINE)
    dp.rectangle([0, 146, 239, 159], fill=BAR); dp.line([0, 146, 239, 146], fill=LINE)
    return index(im), index(ch), index(br), index(pl), [bgr555(c) for c in pal]

def build_font(font):
    chars = [chr(c) for c in range(32, 127)] + ['·']
    adv, rows = [], []
    for ch in chars:
        m = Image.new('L', (12, 10)); d = ImageDraw.Draw(m); d.fontmode = '1'
        d.text((0, -2), ch, font=font, fill=255)
        a = np.array(m) > 0
        assert not a[:, 11].any(), ch
        adv.append(int(font.getlength(ch)))
        for y in range(10): rows.append(int(sum(1 << x for x in range(12) if a[y, x])))
    return adv, rows

def build_thumb(g):
    """64x40 cart for the details panel: one 64x64 8bpp sprite, up to 255 colors."""
    rgba = np.zeros((CH, CW, 4), np.uint8)
    for i in range(1, 216):
        m = g['plain'] == i
        if m.any(): rgba[m] = g['pal_rgb'][i] + (255,)
    im = Image.fromarray(rgba, 'RGBA').resize((64, 40), Image.LANCZOS)
    a = np.array(im); opaque = a[..., 3] >= 140
    q = Image.fromarray(a[..., :3], 'RGB').quantize(colors=255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    idx = np.array(q, np.uint8) + 1; idx[~opaque] = 0
    qp = q.getpalette()
    pal = [bgr555(c15(tuple(qp[i * 3:i * 3 + 3]))) if i * 3 + 2 < len(qp) else 0 for i in range(255)]
    canvas = np.zeros((64, 64), np.uint8); canvas[:40] = idx
    data = bytearray()
    for ty in range(8):
        for tx in range(8):
            data += canvas[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8].tobytes()
    return bytes(data), pal

def to_4bpp_layer(images, bank, extra=()):
    """Convert RGBA images (240x160) to a shared, de-duplicated 4bpp tile set + one map per image.
    extra: colors the ROM draws with itself, added to the palette bank."""
    colors = []
    for im in images:
        for c in im.get_flattened_data() if hasattr(im, 'get_flattened_data') else im.getdata():
            if c[3] and c[:3] not in colors: colors.append(c[:3])
    for c in extra:
        if c not in colors: colors.append(c)
    assert len(colors) <= 15, len(colors)
    lut = {c: i + 1 for i, c in enumerate(colors)}
    tileset = [bytes(32)]; seen = {bytes(32): 0}; maps = []
    for im in images:
        a = np.zeros((160, 240), np.uint8); px = im.load()
        for y in range(160):
            for x in range(240):
                c = px[x, y]
                if c[3]: a[y, x] = lut[c[:3]]
        m = []
        for ty in range(20):
            for tx in range(32):
                if tx >= 30: m.append(0); continue
                t = a[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8]
                b = bytes(((t[:, 0::2] & 15) | ((t[:, 1::2] & 15) << 4)).astype(np.uint8).tobytes())
                if b not in seen: seen[b] = len(tileset); tileset.append(b)
                m.append(seen[b] | (bank << 12))
        maps.append(m)
    return b''.join(tileset), maps, [bgr555(c) for c in colors], lut

# ---------------------------------------------------------------- C output
def c_bytes(name, data, kind='u8'):
    if kind == 'u8':
        body = ','.join(str(b) for b in data)
        return f'const u8 {name}[{len(data)}] __attribute__((aligned(4))) = {{{body}}};\n'
    body = ','.join(f'0x{v:04X}' for v in data)
    return f'const u16 {name}[{len(data)}] __attribute__((aligned(4))) = {{{body}}};\n'

def main():
    games = [dict(build_game(*g[:4]), blocks=g[4]) for g in GAMES]
    k = 0
    for g, spec in zip(games, GAMES):
        grey = spec[2].upper() == '#5E6168'
        g['shell15'] = 0 if grey else bgr555(hx(spec[2]))
        g['slot'] = k % len(THEME_BARS) if grey else -1
        k += grey
    backdrop, ui, bgim = build_ui()
    ui_tiles, ui_maps, ui_pal, ui_lut = to_4bpp_layer(ui, 15, extra=[CORAL, GREEN, RED])
    uic = {n: ui_lut[c] for n, c in (('BAR', BAR), ('LINE', LINE), ('INK', INK), ('MUTED', MUTED), ('ACC', ACC),
                                      ('NAVY', NAVY), ('GREYB', GREYB), ('CORAL', CORAL), ('GREEN', GREEN), ('RED', RED))}
    bg_tiles, bg_maps, bg_pal, bg_lut = to_4bpp_layer([bgim], 14)
    src = ['#include "assets.h"\n']
    src.append(f'const u16 backdrop_color = 0x{bgr555(backdrop):04X};\n')
    src.append(c_bytes('ui_tiles', ui_tiles)); src.append(c_bytes('ui_pal', ui_pal, 'u16'))
    src.append('const u16 ui_maps[%d][640] __attribute__((aligned(4))) = {\n' % len(ui_maps))
    for m in ui_maps: src.append('{' + ','.join(f'0x{v:04X}' for v in m) + '},\n')
    src.append('};\n')
    src.append(c_bytes('bg_tiles', bg_tiles)); src.append(c_bytes('bg_pal', bg_pal, 'u16')); src.append(c_bytes('bg_map', bg_maps[0], 'u16'))
    inst_bg, cheat_bg, browser_bg, plain_bg, inst_pal = build_installed()
    src.append(c_bytes('browser_bg', browser_bg.tobytes())); src.append(c_bytes('plain_bg', plain_bg.tobytes()))
    src.append(c_bytes('inst_bg', inst_bg.tobytes())); src.append(c_bytes('inst_pal', inst_pal, 'u16'))
    src.append(c_bytes('cheat_bg', cheat_bg.tobytes()))
    for nm, fnt in (('font', F), ('font_bold', FB)):
        adv, rows = build_font(fnt)
        src.append(c_bytes(f'{nm}_adv', adv)); src.append(c_bytes(f'{nm}_rows', rows, 'u16'))
    for g in games:
        k = g['key']
        td, tp = build_thumb(g)
        src.append(c_bytes(f'{k}_thumb', td)); src.append(c_bytes(f'{k}_thumbpal', tp, 'u16'))
    for g in games:
        k = g['key']
        src.append(c_bytes(f'{k}_tiles', g['tiles']))
        src.append(c_bytes(f'{k}_bgpal', g['bg_pal'], 'u16'))
        src.append(c_bytes(f'{k}_halfpal', g['half_pal'], 'u16'))
        for s in range(4): src.append(c_bytes(f'{k}_half{s}', g['slots'][s]))
        st = g['strip']
        src.append(c_bytes(f'{k}_strip', st.tobytes()))
        src.append(c_bytes(f'{k}_band', g['band'].tobytes()))
    b = build_blank()
    src.append(c_bytes('blank_tiles', b['tiles'])); src.append(c_bytes('blank_bgpal', b['bg_pal'], 'u16'))
    src.append(c_bytes('blank_halfpal', b['half_pal'], 'u16'))
    for k in range(4): src.append(c_bytes(f'blank_half{k}', b['slots'][k]))
    src.append(c_bytes('blank_band', b['band'].tobytes()))
    src.append(c_bytes('blank_thumb', b['thumb'])); src.append(c_bytes('blank_thumbpal', b['thumb_pal'], 'u16'))
    src.append(f'const u16 blank_shell = {b["shell15"]};\n')
    ramps = shell_ramps()
    src.append('const u16 shell_ramps[SHELL_COUNT][64] = {\n' + ',\n'.join('{' + ','.join(map(str, r)) + '}' for r in ramps) + '};\n')
    src.append('const u16 shell_base[SHELL_COUNT] = {' + ','.join(str(bgr555(hx(c))) for _, c in SHELLS) + '};\n')
    src.append('const char *const shell_names[SHELL_COUNT] = {' + ','.join('"%s"' % n for n, _ in SHELLS) + '};\n')
    src.append('const char shell_codes[%d][4] = {' % len(SHELL_CODES) + ','.join('{\'%s\',\'%s\',\'%s\',%d}' % (c[0], c[1], c[2], i) for c, i in SHELL_CODES) + '};\n')
    src.append('const Game art_games[ART_COUNT + 1] = {\n')
    for g in games:
        k = g['key']; st = g['strip']
        title = g['title'].replace('\\', '\\\\').replace('"', '\\"')
        src.append(f'  {{"{title}", {1 if g["installed"] else 0}, {k}_tiles, {k}_bgpal, {k}_halfpal, '
                   f'{{{k}_half0,{k}_half1,{k}_half2,{k}_half3}}, {k}_strip, {st.shape[1]}, {st.shape[0]}, {k}_band, '
                   f'{k}_thumb, {k}_thumbpal, {g["blocks"]}, {g["shell15"]}, {g["slot"]}}},\n')
    src.append('};\n')
    hdr = f'''#ifndef ASSETS_H
#define ASSETS_H
#include <gba_types.h>
#define ART_COUNT {len(games)}      /* games with label art; blank-label games follow (common.h) */
#define CART_TILES 400            /* 25 x 16 tiles, 8bpp */
#define CART_PAL_COUNT 215         /* BG palette 1..215 */
#define HALF_PAL_COUNT {HALF_COLORS}
#define HALF_BYTES 8192            /* two 64x64 8bpp sprites */
#define TITLE_X0 {TX0}
#define TITLE_X1 {TX1}
#define TITLE_Y {CAP_Y}
typedef struct {{
  const char *title;
  int installed;
  const u8 *tiles;             /* CART_TILES * 64 bytes */
  const u16 *bg_pal;           /* CART_PAL_COUNT colors for BG palette 1..215 */
  const u16 *half_pal;         /* HALF_PAL_COUNT colors for an OBJ slot */
  const u8 *half[4];           /* half-size cart, pre-offset for OBJ palette slot 0..3 */
  const u8 *strip;             /* title strip: 6=lit, 2=shadow, 0=none */
  int strip_w, strip_h;
  const u8 *band;              /* original 8 shell rows under the title (200 wide) */
  const u8 *thumb;             /* 64x64 8bpp sprite, cart in rows 0..39 (Installed panel) */
  const u16 *thumb_pal;        /* 255 colors for OBJ palette 1..255 */
  int blocks;                  /* ROM size in 128 KB flash blocks */
  u16 shell;                   /* shell color for the storage bar (BGR555), when it has one */
  int theme_slot;              /* -1: colored shell; else which theme bar color a grey cart takes */
}} Game;
extern const Game art_games[ART_COUNT + 1];
/* blank label template (blank.c fills in the label per game) */
extern const u8 blank_tiles[CART_TILES * 64];
extern const u16 blank_bgpal[CART_PAL_COUNT];
extern const u16 blank_halfpal[HALF_PAL_COUNT];
extern const u8 blank_half0[HALF_BYTES], blank_half1[HALF_BYTES], blank_half2[HALF_BYTES], blank_half3[HALF_BYTES];
extern const u8 blank_band[8 * 200];
extern const u8 blank_thumb[4096];
extern const u16 blank_thumbpal[255];
extern const u16 blank_shell;
/* shell colors: 0 grey (the template), 1..SHELL_PICKABLE-1 can be picked, then the game-code ones */
#define SHELL_COUNT {len(SHELLS)}
#define SHELL_PICKABLE {SHELL_PICKABLE}
#define SHELL_CODE_COUNT {len(SHELL_CODES)}
extern const u16 shell_ramps[SHELL_COUNT][64];
extern const u16 shell_base[SHELL_COUNT];
extern const char *const shell_names[SHELL_COUNT];
extern const char shell_codes[SHELL_CODE_COUNT][4];   /* 3 letters of the game code, then the shell */
#define LABEL_X {LX}
#define LABEL_Y {LY}
#define LABEL_W {LW}
#define LABEL_H {LH}
#define HALF_LABEL_X {HALF_LABEL[0]}
#define HALF_LABEL_Y {HALF_LABEL[1]}
#define HALF_LABEL_W {HALF_LABEL[2]}
#define HALF_LABEL_H {HALF_LABEL[3]}
#define THUMB_LABEL_X {THUMB_LABEL[0]}
#define THUMB_LABEL_Y {THUMB_LABEL[1]}
#define THUMB_LABEL_W {THUMB_LABEL[2]}
#define THUMB_LABEL_H {THUMB_LABEL[3]}
#define CART_LABEL_BASE 8      /* center cart: label colors 8..215 */
#define HALF_LABEL_BASE 15     /* half size: label colors 15..61 */
#define HALF_LABEL_COLORS 47
#define THUMB_LABEL_BASE 41    /* thumb: label colors 41..254 */
extern const u16 backdrop_color;
extern const u8 ui_tiles[{len(ui_tiles)}];
extern const u16 ui_pal[{len(ui_pal)}];
extern const u16 ui_maps[{len(ui_maps)}][640];   /* [installed ? 0 : 1] */
#define UI_TILE_COUNT {len(ui_tiles) // 32}
#define UI_BANK 15
{chr(10).join(f'#define UIC_{n} {v}' for n, v in uic.items())}
#define CORNER_W {CORNER_W}
extern const u8 bg_tiles[{len(bg_tiles)}];
extern const u16 bg_pal[{len(bg_pal)}];
#define BGC_DOT 1      /* bank 14: dots come first (row 1), then the cart shadow */
#define BGC_SHADOW 2
extern const u16 bg_map[640];
/* Installed tab: mode 4 background (240x160 indices) and its 256-color palette */
{chr(10).join(f'#define C_{n} {i}' for i, n in enumerate(INST_NAMES))}
#define C_GAME_BAR(g)   ({INST_GAME_BASE} + 2 * (g))
#define C_GAME_SHADE(g) ({INST_GAME_BASE + 1} + 2 * (g))
#define C_DIM 0x80
#define PANEL_X0 {PANEL[0]}
#define PANEL_Y0 {PANEL[1]}
#define PANEL_X1 {PANEL[2]}
#define PANEL_Y1 {PANEL[3]}
extern const u8 inst_bg[240 * 160];
extern const u8 cheat_bg[240 * 160];   /* cheat screen, same palette */
extern const u8 browser_bg[240 * 160]; /* Browser tab: tabs, empty button bar */
extern const u8 plain_bg[240 * 160];   /* empty title bar and button bar */
extern const u16 inst_pal[256];
/* Silkscreen 8px: chars 32..126, then 127 = middle dot. 10 rows per glyph, bit x = pixel x;
   draw at y and the capitals land on rows y+2..y+6 */
extern const u8 font_adv[96];
extern const u16 font_rows[960];
extern const u8 font_bold_adv[96];
extern const u16 font_bold_rows[960];
#endif
'''
    open(os.path.join(ROOT, 'source', 'assets.c'), 'w').write(''.join(src))
    open(os.path.join(ROOT, 'source', 'assets.h'), 'w').write(hdr)
    print('games', len(games), 'ui tiles', len(ui_tiles) // 32, 'bg tiles', len(bg_tiles) // 32,
          'ui colors', len(ui_pal))

if __name__ == '__main__':
    main()
