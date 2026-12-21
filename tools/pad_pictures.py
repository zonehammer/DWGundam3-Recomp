#!/usr/bin/env python3
"""The controls screens' big picture: a PlayStation controller, a keyboard and mouse
(our own drawings; the Xbox set keeps the game's). make_prompt_icons.py calls this.

Everything is drawn in the space of the title menu's picture (512 x 512, the game's
controller at 84-427 x 152-357), then cut to each texture.
"""
import math
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

BOLD = 'C:/Windows/Fonts/arialbd.ttf'
S = 8
# The two textures: hash, picture size, the part of the 512 space it shows, glassy?
# The in-game one is squeezed sideways (the screen stretches it back).
TEXTURES = {'039088C3B332D4AE': (1024, (46.8, 122.1, 461.0, 395.3), True),    # C_PAD, in the PDA (256)
            '95DFF2013C52A04D': (1024, (0, 0, 512, 512), False)}              # ID500_360_PAD, title menu (512)
PS = {'A': (124, 168, 232), 'B': (238, 98, 104), 'X': (226, 140, 200), 'Y': (64, 200, 160)}

def curve(pts, n=14):
    """A smooth closed line through pts."""
    out, m = [], len(pts)
    for i in range(m):
        a, b, c, d = (pts[(i + j) % m] for j in (-1, 0, 1, 2))
        for s in range(n):
            t = s / n
            out.append(tuple(0.5 * (2 * b[k] + (c[k] - a[k]) * t + (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k]) * t * t
                                    + (3 * b[k] - a[k] - 3 * c[k] + d[k]) * t ** 3) for k in (0, 1)))
    return out
def line(pts, n=14):   # the same, open
    return curve([pts[0]] + pts + [pts[-1]], n)[n:(len(pts)) * n + 1]
def both(half):   # half: (distance from the middle, y), from the top middle round to the bottom
    return [(256 + x, y) for x, y in half] + [(256 - x, y) for x, y in reversed(half) if x]
def rrect(x0, y0, x1, y1, r, n=6):
    out = []
    for cx, cy, a in ((x1 - r, y0 + r, -90), (x1 - r, y1 - r, 0), (x0 + r, y1 - r, 90), (x0 + r, y0 + r, 180)):
        out += [(cx + r * math.cos(math.radians(a + 90 * i / n)), cy + r * math.sin(math.radians(a + 90 * i / n))) for i in range(n + 1)]
    return out
def oval(cx, cy, rx, ry=None, n=48):
    return [(cx + rx * math.cos(2 * math.pi * i / n), cy + (ry or rx) * math.sin(2 * math.pi * i / n)) for i in range(n)]

class Art:
    def __init__(self, glass):
        self.glass = glass
        self.im = Image.new('RGBA', (512 * S, 512 * S), (0, 0, 0, 0))
        self.line = (186, 244, 234, 225) if glass else (62, 68, 70, 255)
    def mask(self, pts):
        m = Image.new('L', self.im.size, 0); ImageDraw.Draw(m).polygon([(x * S, y * S) for x, y in pts], fill=255); return m
    def body(self, pts, mid, reach):
        """The see-through shell: thin in the middle, solid towards its ends."""
        m = self.mask(pts)
        if self.glass:
            y, x = np.mgrid[0:512, 0:512].astype(np.float32)
            t = np.clip(np.hypot((x - mid[0]) / reach[0], (y - mid[1]) / reach[1]), 0, 1) ** 1.6
            px = np.dstack([96 - 16 * t, 158 + 72 * t, 156 + 74 * t, 255 * (0.42 + 0.5 * t)])
            fill = Image.fromarray(px.clip(0, 255).astype(np.uint8), 'RGBA').resize(self.im.size, Image.BILINEAR)
        else:
            fill = Image.new('RGBA', self.im.size, (212, 220, 220, 104))
        fill.putalpha(ImageChops.multiply(fill.split()[3], m)); self.im.alpha_composite(fill)
        self.stroke(pts, 1.1)
    def stroke(self, pts, w, closed=True, col=None):
        l = Image.new('RGBA', self.im.size, (0, 0, 0, 0)); q = [(x * S, y * S) for x, y in pts]
        if closed: q += q[:2]
        ImageDraw.Draw(l).line(q, fill=col or self.line, width=max(1, int(w * S)), joint='curve'); self.im.alpha_composite(l)
    def part(self, pts, top=None, bottom=None, rim=0.9):
        """A solid button: dark, lighter at the bottom or as given."""
        top = top or ((14, 34, 40) if self.glass else (44, 44, 46)); bottom = bottom or ((56, 84, 92) if self.glass else (98, 98, 100))
        ys = [p[1] for p in pts]; y0, y1 = min(ys), max(ys)
        y = np.clip((np.arange(512 * S) / S - y0) / max(0.1, y1 - y0), 0, 1)[:, None]
        col = (np.array(top) * (1 - y) + np.array(bottom) * y).astype(np.uint8)
        strip = Image.fromarray(np.dstack([col.reshape(-1, 1, 3), np.full((512 * S, 1, 1), 255, np.uint8)]), 'RGBA')
        box = [int(min(p[0] for p in pts) * S) - 2, int(y0 * S) - 2, int(max(p[0] for p in pts) * S) + 3, int(y1 * S) + 3]
        fill = strip.resize(self.im.size, Image.NEAREST).crop(box)
        m = Image.new('L', fill.size, 0); ImageDraw.Draw(m).polygon([(a * S - box[0], b * S - box[1]) for a, b in pts], fill=255)
        fill.putalpha(m); self.im.alpha_composite(fill, (box[0], box[1]))
        if rim: ImageDraw.Draw(self.im).line([(a * S, b * S) for a, b in pts + pts[:2]], joint='curve', width=int(rim * S),
                                             fill=(116, 134, 132, 255) if self.glass else (34, 34, 36, 255))
    def text(self, s, cx, cy, size, fill=(232, 244, 242, 255)):
        d = ImageDraw.Draw(self.im); d.text((cx * S, cy * S), s, font=ImageFont.truetype(BOLD, int(size * S)), fill=fill, anchor='mm')
    def out(self, box, size):
        im = self.im
        if self.glass:   # the soft shadow under it
            a = ImageChops.offset(im.split()[3], 4 * S, 6 * S).resize((1024, 1024), Image.BILINEAR).filter(ImageFilter.GaussianBlur(8)).resize(im.size, Image.BILINEAR)
            sh = Image.new('RGBA', im.size, (0, 14, 16, 0))
            sh.putalpha(ImageChops.multiply(a.point(lambda v: int(v * 0.6)), im.split()[3].point(lambda v: 255 - v)))
            sh.alpha_composite(im); im = sh
        return im.resize((size, size), Image.LANCZOS, tuple(v * S for v in box))

def stick(a, cx, cy, r):
    a.stroke(oval(cx, cy, r * 1.32), 0.9)
    a.part(oval(cx, cy - r * 0.12, r * 0.98))
    a.part(oval(cx, cy + r * 0.1, r * 0.8), (30, 52, 60) if a.glass else (58, 58, 60))
    for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
        a.part(oval(cx + dx * r * 0.52, cy + r * 0.1 + dy * r * 0.52, r * 0.085), (236, 246, 244), (236, 246, 244), 0)

def playstation(glass):
    a = Art(glass)
    for s in (-1, 1):   # L2 / R2 behind, L1 / R1 over the edge
        x = 256 + s * 112
        a.part(rrect(x - 17, 146, x + 17, 172, 8))
    a.body(curve(both([(0, 174), (40, 174), (70, 172), (92, 167), (116, 166), (136, 173), (148, 194), (158, 226), (166, 262),
                       (171, 300), (170, 332), (160, 352), (143, 354), (128, 341), (115, 320), (100, 305), (76, 301), (40, 301), (0, 301)])),
           (256, 238), (172, 112))
    for s in (-1, 1):
        x = 256 + s * 112
        a.part(curve([(x - 28, 175), (x - 26, 168), (x, 163.5), (x + 26, 168), (x + 28, 175), (x, 171.5)]))
        # the line where the two shells meet, down to the grip
        a.stroke(line([(256 + s * q[0], q[1]) for q in ((66, 174), (70, 200), (78, 232), (92, 262), (106, 290), (117, 321))]), 0.9, False)
        a.part(rrect(256 + s * 79 - 3.2, 182, 256 + s * 79 + 3.2, 196, 3.2), rim=0.6)          # create, options
        a.stroke(oval(256 + s * 117, 218, 36), 0.9)
    a.body(rrect(256 - 62, 178, 256 + 62, 232, 8), (256, 205), (90, 60))                       # touchpad
    for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):                                          # D-pad
        a.part([(139 + 25 * (u * dx - v * dy), 218 + 25 * (u * dy + v * dx)) for u, v in ((0.14, 0), (0.42, 0.3), (0.98, 0.3), (0.98, -0.3), (0.42, -0.3))])
    for b, dx, dy in (('Y', 0, -1), ('A', 0, 1), ('X', -1, 0), ('B', 1, 0)):
        cx, cy = 373 + dx * 20.5, 218 + dy * 20.5
        a.part(oval(cx, cy, 10))
        c, r = PS[b] + (255,), 5.2
        if b == 'A': a.stroke([(cx - r * .8, cy - r * .8), (cx + r * .8, cy + r * .8)], 1.6, False, c); a.stroke([(cx - r * .8, cy + r * .8), (cx + r * .8, cy - r * .8)], 1.6, False, c)
        elif b == 'B': a.stroke(oval(cx, cy, r), 1.6, True, c)
        elif b == 'X': a.stroke([(cx - r * .85, cy - r * .85), (cx + r * .85, cy - r * .85), (cx + r * .85, cy + r * .85), (cx - r * .85, cy + r * .85)], 1.6, True, c)
        else: a.stroke([(cx, cy - r * 1.1), (cx + r * 1.05, cy + r * .75), (cx - r * 1.05, cy + r * .75)], 1.6, True, c)
    for s in (-1, 1): stick(a, 256 + s * 55, 268, 24)
    a.part(oval(256, 262, 7.5, 6)); a.part(rrect(249, 277, 263, 281, 2), rim=0.5)              # home, mute
    return a

ROWS = (('Esc:1.3', ' :0.3', *('F%d' % i for i in range(1, 13)), 'Del:1.4'),
        ('`', *'1234567890-=', 'Bksp:2'),
        ('Tab:1.5', *'QWERTYUIOP[]', '\\:1.5'),
        ('Caps:1.8', *"ASDFGHJKL;'", 'Enter:2.2'),
        ('Shift:2.3', *'ZXCVBNM,./', 'Shift:1.7', '\u2191'),
        ('Ctrl:1.4', 'Alt:1.4', 'Space:6.8', 'Alt:1.3', 'Ctrl:1.1', '\u2190', '\u2193', '\u2192'))

def keyboard(glass):
    a = Art(glass)
    x0, y0, x1, y1 = 78, 192, 356, 312
    a.stroke(line([(400, 204), (398, 188), (384, 173), (352, 166), (312, 169), (290, 178), (284, 192)]), 2.2, False,
             (150, 214, 208, 255) if glass else (70, 72, 74, 255))                             # the mouse's lead
    a.body(rrect(x0, y0, x1, y1, 9), (217, 252), (170, 80))
    a.stroke(rrect(x0 + 5, y0 + 5, x1 - 5, y1 - 5, 5), 0.7)
    u, kh = (x1 - x0 - 16) / 15, (y1 - y0 - 16) / 6
    for r, row in enumerate(ROWS):
        x, y = x0 + 8, y0 + 8 + r * kh
        for k in row:
            name, _, w = k.partition(':'); w = float(w or 1) * u
            if name != ' ':
                a.part(rrect(x + 0.9, y + 0.9, x + w - 0.9, y + kh - 0.9, 2.4), rim=0.6)
                if name != 'Space':
                    a.text(name, x + w / 2, y + kh / 2 + 0.2, 9.5 if len(name) == 1 else 6.4 if len(name) < 4 else 6)
            x += w
    cx, top, w, h = 400, 202, 29, 104                                                          # the mouse
    shell = curve([(cx, top), (cx + w * .62, top + 5), (cx + w * .95, top + 26), (cx + w, top + 56), (cx + w * .86, top + 86), (cx + w * .45, top + h - 2),
                   (cx, top + h), (cx - w * .45, top + h - 2), (cx - w * .86, top + 86), (cx - w, top + 56), (cx - w * .95, top + 26), (cx - w * .62, top + 5)])
    a.body(shell, (cx, top + 50), (34, 62))
    for s in (-1, 1):
        a.part(curve([(cx + s * 2, top + 4), (cx + s * w * .58, top + 8), (cx + s * w * .88, top + 28), (cx + s * w * .9, top + 42), (cx + s * 2, top + 46), (cx + s * 2, top + 25)]))
    a.part(rrect(cx - 4, top + 12, cx + 4, top + 33, 4), (150, 176, 176), (206, 224, 222))
    for i in (0, 1): a.part(rrect(cx - w - 1.5, top + 48 + i * 13, cx - w + 3.5, top + 59 + i * 13, 2.2), rim=0.6)
    return a

def build(save):
    out = {}
    for name, draw in (('playstation', playstation), ('keyboard', keyboard)):
        for h, (size, box, glass) in TEXTURES.items():
            im = draw(glass).out(box, size); out[name[:2] + h[:3]] = im
            save(im, name, ('' if name == 'playstation' else 'picture_') + h + '.png')
    return out

if __name__ == '__main__':   # a look at them, as they are on screen
    import sys
    ims = build(lambda *a: None); sheet = Image.new('RGB', (1660, 1660), (58, 130, 128))
    for i, im in enumerate(ims.values()):
        q = im.resize((828, 546), Image.LANCZOS) if i % 2 == 0 else im.crop((94, 244, 922, 790))
        sheet.paste(q, (i % 2 * 830, i // 2 * 560), q)
    q = [im.resize((311, 205), Image.LANCZOS) for im in list(ims.values())[::2]]
    for i, im in enumerate(q): sheet.paste(im, (40 + 400 * i, 1220), im)
    sheet.save(sys.argv[1])
