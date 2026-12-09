#!/usr/bin/env python3
"""QRX OS One 64: the window themes QRX, WIN and MAC for C:Decoration.

All three are drawn here, pixel by pixel, from the colours of QRXDesktop's looks
(no images from elsewhere). They share one set of border sizes, and those are the
sizes of the built-in Intuition decorator (title bar 15, left/right/bottom 4,
right border with gadgets 14): switching the look at run time - patched
ChangeDecoration(), see aros-qrx/aros-5b5fd4c-qrx-intuition-decor-switch.patch -
keeps every open window's geometry, and the fourth look, AMI, is bare Intuition
(Decoration BUILTIN).

    make-themes.py OUTDIR      writes OUTDIR/QRX, OUTDIR/WIN, OUTDIR/MAC

Directory and file names are spelled the way Decoration asks for them
("System/Close/Default"), so they are found on case-sensitive host directories too.
"""
import os
import struct
import sys
import zlib

BAR_H = 15        # window title bar: WBorTop 6 + 8 pixel font + 1, as Intuition's own
SBAR_H = 15       # screen title bar
GAD_W = 15        # close, depth and zoom gadget width
BORDER = 4        # left, right and bottom border without gadgets
RBORDER_GADS = 14  # right border with scroller/size gadgets
BBORDER_GADS = 10  # bottom border with scroller/size gadgets


def png(path, w, h, px):
    """px: list of rows, each a list of (r, g, b) tuples."""
    raw = b''.join(b'\0' + bytes(c for p in row for c in p) for row in px)
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def canvas(w, h, c):
    return [[c] * w for _ in range(h)]


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def vgrad(px, x0, y0, w, h, top, bottom):
    for y in range(h):
        c = mix(top, bottom, y / max(1, h - 1))
        for x in range(w):
            px[y0 + y][x0 + x] = c


def rect(px, x0, y0, x1, y1, c):
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            if 0 <= y < len(px) and 0 <= x < len(px[0]):
                px[y][x] = c


def frame(px, x0, y0, x1, y1, c):
    rect(px, x0, y0, x1, y0, c)
    rect(px, x0, y1, x1, y1, c)
    rect(px, x0, y0, x0, y1, c)
    rect(px, x1, y0, x1, y1, c)


def dot(px, x, y, c):
    if 0 <= y < len(px) and 0 <= x < len(px[0]):
        px[y][x] = c


def line(px, x0, y0, x1, y1, c):
    n = max(abs(x1 - x0), abs(y1 - y0), 1)
    for i in range(n + 1):
        dot(px, round(x0 + (x1 - x0) * i / n), round(y0 + (y1 - y0) * i / n), c)


def circle(px, cx, cy, r, c, ring=None):
    for y in range(-r, r + 1):
        for x in range(-r, r + 1):
            d = x * x + y * y
            if d <= r * r + r * 0.6:
                dot(px, cx + x, cy + y, c)
            if ring and r * r - r * 1.4 <= d <= r * r + r * 0.6:
                dot(px, cx + x, cy + y, ring)


# ---- the looks: colours from QRXDesktop's palettes (set_look_palette) ------------------

LOOKS = {
    'QRX': dict(
        bar=((26, 64, 118), (14, 38, 74)), bar_i=((52, 62, 76), (38, 46, 58)),
        accent=(55, 174, 211), edge=(74, 102, 126), edge_i=(60, 68, 80),
        fill=(34, 54, 76), fill_i=(44, 50, 60), light=(174, 211, 232), dark=(2, 7, 14),
        text=0x00ebf6ff, text_i=0x0097aec2, glyph=(234, 245, 255), glyph_i=(151, 174, 194), close_hi=(55, 174, 211),
        knob=(74, 120, 160), track=(18, 34, 52), menu=(24, 40, 60), menu_hl=0x9937aed3,
        close_right=True, style='qrx'),
    'WIN': dict(
        bar=((255, 255, 255), (255, 255, 255)), bar_i=((243, 243, 243), (243, 243, 243)),
        accent=(0, 120, 215), edge=(0, 120, 215), edge_i=(170, 170, 170),
        fill=(240, 240, 240), fill_i=(240, 240, 240), light=(255, 255, 255), dark=(48, 48, 48),
        text=0x00202020, text_i=0x00999999, glyph=(32, 32, 32), glyph_i=(150, 150, 150), close_hi=(232, 17, 35),
        knob=(192, 192, 192), track=(240, 240, 240), menu=(242, 242, 242), menu_hl=0x990078d7,
        close_right=True, style='win'),
    'MAC': dict(
        bar=((238, 238, 240), (214, 214, 218)), bar_i=((240, 240, 242), (232, 232, 234)),
        accent=(58, 145, 255), edge=(130, 130, 136), edge_i=(176, 176, 180),
        fill=(225, 225, 228), fill_i=(236, 236, 238), light=(250, 250, 252), dark=(82, 84, 92),
        text=0x001e1e22, text_i=0x009a9a9e, glyph=(60, 60, 66), glyph_i=(176, 176, 180), close_hi=(255, 95, 87),
        knob=(150, 178, 222), track=(230, 230, 233), menu=(240, 240, 242), menu_hl=0x993a91ff,
        close_right=False, gadgets_left=True, style='mac'),
}


def bar_bg(px, x0, w, L, active, y0=0, h=BAR_H):
    top, bottom = L['bar'] if active else L['bar_i']
    vgrad(px, x0, y0, w, h, top, bottom)
    if L['style'] == 'qrx' and active:
        rect(px, x0, y0, x0 + w - 1, y0, L['accent'])
    if L['style'] == 'mac':
        # Platinum-like pinstripes
        for y in range(y0 + 4, y0 + h - 3, 2):
            for x in range(x0, x0 + w):
                px[y][x] = mix(px[y][x], (150, 150, 156) if active else (205, 205, 208), 0.45)
    rect(px, x0, y0 + h - 1, x0 + w - 1, y0 + h - 1, L['edge'] if active else L['edge_i'])


def titlebar(L):
    w = 300
    px = canvas(w, BAR_H * 2, (0, 0, 0))
    bar_bg(px, 0, w, L, True, 0)
    bar_bg(px, 0, w, L, False, BAR_H)
    return w, BAR_H * 2, px


def glyph(px, kind, ox, L, col, sel):
    cx, cy = ox + GAD_W // 2, BAR_H // 2
    s = L['style']
    if s == 'mac':
        colours = {'close': (255, 95, 87), 'zoom': (40, 200, 64), 'depth': (254, 188, 46),
                   'iconify': (254, 188, 46)}
        c = colours.get(kind, (200, 200, 205))
        if col == 2:
            c = (205, 205, 208)
        if sel:
            c = mix(c, (0, 0, 0), 0.25)
        circle(px, cx, cy, 5, c, mix(c, (0, 0, 0), 0.3))
        return
    g = L['glyph'] if col != 2 else L['glyph_i']
    if sel:
        if s == 'win' and kind == 'close':
            rect(px, ox, 0, ox + GAD_W - 1, BAR_H - 2, L['close_hi'])
            g = (255, 255, 255)
        else:
            rect(px, ox + 1, 1, ox + GAD_W - 2, BAR_H - 3, mix(L['accent'], (0, 0, 0), 0.2))
            g = (255, 255, 255)
    if kind == 'close':
        line(px, cx - 3, cy - 3, cx + 3, cy + 3, g)
        line(px, cx - 3, cy + 3, cx + 3, cy - 3, g)
        if s == 'qrx':
            line(px, cx - 3, cy - 2, cx + 2, cy + 3, g)
            line(px, cx - 2, cy + 3, cx + 3, cy - 2, g)
    elif kind == 'zoom':
        frame(px, cx - 3, cy - 3, cx + 3, cy + 3, g)
        rect(px, cx - 3, cy - 2, cx + 3, cy - 2, g)
    elif kind == 'depth':
        frame(px, cx - 4, cy - 3, cx + 1, cy + 1, g)
        rect(px, cx - 1, cy - 1, cx + 3, cy + 3, g)
        frame(px, cx - 1, cy - 1, cx + 3, cy + 3, g)
    elif kind == 'iconify':
        rect(px, cx - 3, cy + 2, cx + 3, cy + 2, g)
    else:
        frame(px, cx - 2, cy - 2, cx + 2, cy + 2, g)


def title_gadget(L, kind):
    """3 columns: normal, selected, inactive window (NoInactiveSelected = Yes)."""
    px = canvas(GAD_W * 3, BAR_H, (0, 0, 0))
    for col in range(3):
        bar_bg(px, col * GAD_W, GAD_W, L, col != 2, 0)
        glyph(px, kind, col * GAD_W, L, col, col == 1)
    return GAD_W * 3, BAR_H, px


def border_gadget(L, kind, w, h):
    px = canvas(w * 3, h, L['fill'])
    for col in range(3):
        ox = col * w
        bg = L['fill'] if col != 2 else L['fill_i']
        if col == 1:
            bg = mix(L['accent'], L['fill'], 0.5)
        rect(px, ox, 0, ox + w - 1, h - 1, bg)
        g = L['glyph'] if col != 2 else L['glyph_i']
        if L['style'] in ('qrx',) and col != 2:
            g = L['light']
        cx, cy = ox + w // 2, h // 2
        if kind == 'up':
            for i in range(3):
                rect(px, cx - i, cy - 1 + i, cx + i, cy - 1 + i, g)
        elif kind == 'down':
            for i in range(3):
                rect(px, cx - i, cy + 1 - i, cx + i, cy + 1 - i, g)
        elif kind == 'left':
            for i in range(3):
                rect(px, cx - 1 + i, cy - i, cx - 1 + i, cy + i, g)
        elif kind == 'right':
            for i in range(3):
                rect(px, cx + 1 - i, cy - i, cx + 1 - i, cy + i, g)
        elif kind == 'size':
            for i in range(0, 7, 3):
                line(px, ox + w - 3 - i, h - 2, ox + w - 2, h - 3 - i, g)
        frame(px, ox, 0, ox + w - 1, h - 1, L['edge'] if col != 2 else L['edge_i'])
    return w * 3, h, px


def scroller(L, vertical, knob):
    """Container: 2 subimages (active, inactive); knob: 3 (normal, selected, inactive).
    Each 10 x 6 (vertical) or 6 x 10 (horizontal); the config tiles 2 pixel slices."""
    n = 3 if knob else 2
    cw, ch = (10, 6) if vertical else (6, 10)
    w, h = (cw * n, ch) if vertical else (cw, ch * n)
    px = canvas(w, h, L['track'])
    for i in range(n):
        ox, oy = (i * cw, 0) if vertical else (0, i * ch)
        if knob:
            c = L['knob'] if i == 0 else (L['accent'] if i == 1 else L['edge_i'])
            rect(px, ox, oy, ox + cw - 1, oy + ch - 1, c)
            if vertical:
                rect(px, ox, oy, ox, oy + ch - 1, mix(c, (255, 255, 255), 0.3))
                rect(px, ox + cw - 1, oy, ox + cw - 1, oy + ch - 1, mix(c, (0, 0, 0), 0.3))
            else:
                rect(px, ox, oy, ox + cw - 1, oy, mix(c, (255, 255, 255), 0.3))
                rect(px, ox, oy + ch - 1, ox + cw - 1, oy + ch - 1, mix(c, (0, 0, 0), 0.3))
        else:
            c = L['track'] if i == 0 else mix(L['track'], L['fill_i'], 0.5)
            rect(px, ox, oy, ox + cw - 1, oy + ch - 1, c)
    return w, h, px


def solid(w, h, c):
    return w, h, canvas(w, h, c)


def screen_titlebar(L):
    px = canvas(200, SBAR_H, (0, 0, 0))
    bar_bg(px, 0, 200, L, True, 0, SBAR_H)
    return 200, SBAR_H, px


def screen_depth(L):
    w = 23
    px = canvas(w * 2, SBAR_H, (0, 0, 0))
    for col in range(2):
        bar_bg(px, col * w, w, L, True, 0, SBAR_H)
        g = L['glyph'] if col == 0 else L['accent']
        cx, cy = col * w + w // 2, SBAR_H // 2
        frame(px, cx - 5, cy - 4, cx + 1, cy + 1, g)
        rect(px, cx - 2, cy - 1, cx + 4, cy + 4, L['bar'][0])
        frame(px, cx - 2, cy - 1, cx + 4, cy + 4, g)
    return w * 2, SBAR_H, px


def menu_images(L):
    bg = L['menu']
    fg = mix(L['glyph'], bg, 0.0) if L['style'] != 'qrx' else (234, 245, 255)
    out = {}
    out['Menu/Background/Default'] = solid(71, 71, bg)
    w, h, px = solid(15, 12, bg)
    line(px, 3, 6, 6, 9, fg); line(px, 6, 9, 12, 2, fg); line(px, 4, 6, 6, 8, fg)
    out['Menu/Checkmark/Default'] = (w, h, px)
    w, h, px = solid(13, 12, bg)
    for i in range(4):
        rect(px, 5 + i, 2 + i, 5 + i, 9 - i, fg)
    out['Menu/SubMenu/Default'] = (w, h, px)
    w, h, px = solid(20, 17, bg)
    frame(px, 4, 3, 15, 13, fg)
    line(px, 7, 11, 10, 5, fg); line(px, 10, 5, 13, 11, fg); rect(px, 8, 9, 12, 9, fg)
    out['Menu/AmigaKey/Default'] = (w, h, px)
    return out


SYSTEM_CONFIG = """/* QRX OS One 64 - {name} look, made by tools/armithlon/themes/make-themes.py */
/* Same border sizes as the built-in Intuition decorator, so the look can change at run time */
CloseRight          = {close_right}
GadgetsLeft         = {gadgets_left}
NoInactiveSelected  = Yes
BaseColors          = 0x00{edge} 0x00{edge_i}
LUTBaseColors       = 0x00{edge} 0x00{edge_i}
WindowTitleColors   = 0x{text:08x} 0x{text_i:08x}
ScreenTitleColors   = 0x{text:08x} 0x{text_i:08x}
RightBorderGads     = {rbg}
BottomBorderGads    = {bbg}
ContainerTop        = 0 2
ContainerVertTile   = 2 2
ContainerBottom     = 4 2
ContainerLeft       = 0 2
ContainerHorTile    = 2 2
ContainerRight      = 4 2
KnobTop             = 0 2
KnobTileTop         = 2 2
KnobVertGripper     = 2 2
KnobTileBottom      = 2 2
KnobBottom          = 4 2
KnobLeft            = 0 2
KnobTileLeft        = 2 2
KnobHorGripper      = 2 2
KnobTileRight       = 2 2
KnobRight           = 4 2
UseGradients        = No
SBarHeight          = {sbar}
LogoOffset          = 0
TitleOffset         = 8
SBarChildPre        = 10 1
SBarChildFill       = 10 1
SBarChildPost       = 10 1
SBarGadPre          = 10 1
SBarGadFill         = 10 1
SBarGadPost         = 10 1
FillTitleBar        = Yes
BarHeight           = {bar}
BarLayout           = Vertical
BarRounded          = No
BarMasking          = No
BarPre              = 0 2
BarPreGadget        = 0 0
BarLGadgetFill      = 1 2
BarJoinGB           = 0 2
BarLFill            = 1 2
BarJoinBT           = 0 0
BarTitleFill        = 1 2
BarJoinTB           = 0 0
BarRFill            = 1 2
BarJoinBG           = 0 0
BarRGadgetFill      = 1 2
BarPostGadget       = 0 0
BarPost             = 295 5
LeftBorder          = {border}
RightBorder         = {border}
BottomBorder        = {border}
"""

MENU_CONFIG = """TileTop = 2
TileRight = 2
TileBottom = 2
TileLeft = 2
InnerTop = 2
InnerRight = 2
InnerBottom = 2
InnerLeft = 2
HighlightTint = 0x{hl:08x}
"""


def hexrgb(c):
    return '%02x%02x%02x' % c


def make(outdir, name, L):
    root = os.path.join(outdir, name)
    images = {
        'System/Titlebar/Default': titlebar(L),
        'System/STitlebar/Default': screen_titlebar(L),
        'System/SDepth/Default': screen_depth(L),
        'System/Close/Default': title_gadget(L, 'close'),
        'System/Depth/Default': title_gadget(L, 'depth'),
        'System/Zoom/Default': title_gadget(L, 'zoom'),
        'System/Iconify/Default': title_gadget(L, 'iconify'),
        'System/Size/Default': border_gadget(L, 'size', RBORDER_GADS, BBORDER_GADS),
        'System/ArrowUp/Default': border_gadget(L, 'up', RBORDER_GADS, 11),
        'System/ArrowDown/Default': border_gadget(L, 'down', RBORDER_GADS, 11),
        'System/ArrowLeft/Default': border_gadget(L, 'left', 16, BBORDER_GADS),
        'System/ArrowRight/Default': border_gadget(L, 'right', 16, BBORDER_GADS),
        'System/Borders/Default': solid(20, 20, L['fill']),
        'System/Borders/Default_Deactivated': solid(20, 20, L['fill_i']),
        'System/Container/Vertical': scroller(L, True, False),
        'System/Container/Horizontal': scroller(L, False, False),
        'System/Knob/Vertical': scroller(L, True, True),
        'System/Knob/Horizontal': scroller(L, False, True),
    }
    images.update(menu_images(L))
    for rel, (w, h, px) in images.items():
        png(os.path.join(root, rel), w, h, px)
    with open(os.path.join(root, 'System', 'Config'), 'w') as f:
        f.write(SYSTEM_CONFIG.format(name=name, close_right='Yes' if L['close_right'] else 'No',
                                     gadgets_left='Yes' if L.get('gadgets_left') else 'No',
                                     edge=hexrgb(L['edge']), edge_i=hexrgb(L['edge_i']), text=L['text'], text_i=L['text_i'],
                                     rbg=RBORDER_GADS, bbg=BBORDER_GADS, sbar=SBAR_H, bar=BAR_H,
                                     border=BORDER))
    with open(os.path.join(root, 'Menu', 'Config'), 'w') as f:
        f.write(MENU_CONFIG.format(hl=L['menu_hl']))


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for name, L in LOOKS.items():
        make(sys.argv[1], name, L)


if __name__ == '__main__':
    main()
