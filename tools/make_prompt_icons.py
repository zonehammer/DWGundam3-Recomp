"""Draws the button prompts into assets/hd_textures/<xbox|playstation|keyboard>/.

Dynasty Warriors: Gundam 3 shows its buttons with small textures (flash/common/Icon_360 for the
menus, PDA_btn_360 for the HUD and the lobby, sq_btn_360 for My Page, id719_360 for
the tutorial boards), plus "hold Y" labels and the
coloured buttons to mash. The runtime (prompts.cpp) replaces them by a hash of
their pixels with the pictures drawn here at 4x, in the game's own flat grey
style. Only the project's own drawings are written - no game art.

    python tools/make_prompt_icons.py [preview.png]
"""
import os, re, sys
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'assets', 'hd_textures')
BOLD = 'C:/Windows/Fonts/arialbd.ttf'
X = 4    # the pictures are this many times the game's size
SS = 4   # supersampling

# ---- The game's icons ----
# name: hash, texture size, size on screen (the texture is stretched to it), then
# what is drawn, in the icon's own pixels: (what, centre x, centre y[, size]).
def face(b): return [(b, 25, 32, 31)]
def trig(b, x, y=32): return (b, x, y, 38)
K = 0.72
ICONS = {
    'RD':   ('0C078BD7867F3AD4', 64, 64, 50, 64, face('A')),
    'RR':   ('F126883FD46D36B9', 64, 64, 50, 64, face('B')),
    'RL':   ('14CBC268A5130BFF', 64, 64, 50, 64, face('X')),
    'RU':   ('CED098F4EEEF7B6F', 64, 64, 50, 64, face('Y')),
    'LB':   ('4067B34CA004BD4A', 64, 64, 62, 64, [('LB', 31, 32, 18)]),
    'RB':   ('1B52FC85FD17E603', 64, 64, 62, 64, [('RB', 31, 32, 18)]),
    'LT':   ('FECBCB224984BC27', 64, 64, 44, 64, [trig('LT', 22)]),
    'RT':   ('CAC1923C240989EF', 64, 64, 44, 64, [trig('RT', 22)]),
    'LBRB': ('164E61EF9026BEE7', 128, 64, 128, 64, [('plus', 14, 32), ('LB', 45, 32, 18), ('slash', 72, 32, 36), ('RB', 99, 32, 18)]),
    'LTRT': ('B5F959C8C9B3EEA4', 128, 64, 86, 64, [trig('LT', 22), ('slash', 42, 32, 36), trig('RT', 63)]),
    'PLRR': ('DEC5E2A4FEC3A623', 128, 64, 128, 64, [trig('LT', 37), ('slash', 57, 32, 36), trig('RT', 77), ('plus', 98, 32)]),
    'PLT':  ('A53D621BB621EC38', 64, 64, 56, 64, [('plus', 13, 32), trig('LT', 35)]),
    'PLTR': ('7DE6D0B8A0530FDF', 64, 64, 56, 64, [trig('LT', 21), ('plus', 42, 32)]),
    'PRT':  ('81F8EE31A9A7DDF3', 64, 64, 56, 64, [('plus', 13, 32), trig('RT', 35)]),
    'PRTR': ('5CACC573944521E9', 64, 64, 56, 64, [trig('RT', 21), ('plus', 42, 32)]),
    'LS':   ('2B644F17A67618D9', 64, 64, 50, 64, [('LS', 25, 32, 31)]),
    'RS':   ('A27D344F08918B17', 64, 64, 50, 64, [('RS', 25, 32, 31)]),
    'LSD':  ('F1B71C925E2827D2', 64, 64, 50, 64, [('L3', 25, 32, 31), ('press', 25, 16)]),
    'RSD':  ('86C3B1DA953148C0', 64, 64, 50, 64, [('R3', 25, 32, 31), ('press', 25, 16)]),
    'LSDL': ('F3D0E4BC2DD1D679', 64, 64, 60, 64, [('L3', 35, 32, 31), ('press_left', 23, 16)]),
    'RSDL': ('649105A9035CCF22', 64, 64, 60, 64, [('R3', 25, 32, 31), ('press_right', 37, 16)]),
    'CR':   ('416E8BEB26BA7300', 64, 64, 46, 64, [('PAD', 23, 32, 27)]),
    'LU':   ('0AE4C8AD4B3CA3C6', 64, 64, 46, 64, [('PAD', 23, 32, 27), ('up', 23, 13)]),
    'LD':   ('1012F683AA8CA9CA', 64, 64, 46, 64, [('PAD', 23, 32, 27), ('down', 23, 51)]),
    'LL':   ('FCD3775BC6A8CB7C', 64, 64, 56, 64, [('PAD', 33, 32, 27), ('left', 13, 32)]),
    'LR':   ('5C6171D848EE290C', 64, 64, 56, 64, [('PAD', 23, 32, 27), ('right', 43, 32)]),
    'LLR':  ('9D1222CDF50FC39A', 128, 64, 66, 64, [('PAD', 33, 32, 27), ('left', 13, 32), ('right', 53, 32)]),
    'PCRL': ('8FB5B398C448BFAD', 64, 64, 56, 64, [('plus', 13, 32), ('PAD', 34, 32, 27)]),
    'PCRR': ('B8C408D0715E9B89', 64, 64, 56, 64, [('PAD', 20, 32, 27), ('plus', 41, 32)]),
    'ST':   ('9E0DE008508F6771', 64, 64, 64, 64, [('START', 32, 32, 30)]),
    'SL':   ('7A6FF4CFD64561C5', 64, 64, 60, 64, [('BACK', 30, 32, 30)]),
    'PSTR': ('04AD902ABD0FA7F0', 128, 64, 80, 64, [('START', 33, 32, 30), ('plus', 64, 32)]),
    'PST':  ('06F8FA4D70A123F7', 64, 32, 80, 64, [('START', 35, 32, 44), ('plus', 71, 41)]),
    'sA':   ('C2937C90656F80FC', 32, 32, 32, 28, [('A', 16, 14, 23)]),
    'sB':   ('CDB8B8C351174148', 32, 32, 32, 28, [('B', 16, 14, 23)]),
    'sX':   ('C4C7D0E8F9D924D6', 32, 32, 32, 28, [('X', 16, 14, 23)]),
    'sY':   ('064A0AAA19F3F7E1', 32, 32, 32, 28, [('Y', 16, 14, 23)]),
    'sLB':  ('FA02F990FE709F3F', 64, 32, 44, 28, [('LB', 22, 14, 16)]),
    'sRB':  ('D1A4CFCCD02293D6', 64, 32, 44, 28, [('RB', 22, 14, 16)]),
    'sLT':  ('20E5DEE3A3A25E01', 32, 32, 32, 28, [('LT', 16, 14, 27)]),
    'sRT':  ('0FCA001B07EA2EDA', 32, 32, 32, 28, [('RT', 16, 14, 27)]),
    'sLS':  ('E38F56C9413F33A3', 32, 32, 32, 28, [('LS', 16, 14, 23)]),
    'sRS':  ('4037C268F83BD3A5', 32, 32, 32, 28, [('RS', 16, 14, 23)]),
    # PDA_btn_360: a smaller set; the last number is the size of its arrows and plus.
    'xA':   ('9DA7C5E400853EF9', 32, 64, 32, 64, [('A', 16, 32, 22)], K),
    'xB':   ('BBB384A20DE064EE', 32, 64, 32, 64, [('B', 16, 32, 22)], K),
    'xX':   ('6A65EBC7569923D3', 32, 64, 32, 64, [('X', 16, 32, 22)], K),
    'xY':   ('1C13836E80DF402F', 32, 64, 32, 64, [('Y', 16, 32, 22)], K),
    'xLB':  ('3BB8F9160FE90939', 32, 64, 44, 64, [('LB', 22, 32, 14)], K),
    'xRB':  ('2BAE6981E7387E3D', 32, 64, 44, 64, [('RB', 22, 32, 14)], K),
    'xLT':  ('48553421381D2C6B', 32, 64, 32, 64, [('LT', 16, 32, 28)], K),
    'xRT':  ('0F89A548D7AFA7E7', 32, 64, 32, 64, [('RT', 16, 32, 28)], K),
    'xLBRB': ('A28E9358F4EF5B82', 128, 64, 104, 64, [('plus', 11, 32), ('LB', 36, 32, 14), ('slash', 59, 32, 27), ('RB', 82, 32, 14)], K),
    'xPLRL': ('E6E6C09A9818D5DB', 64, 64, 72, 64, [('plus', 9, 32), ('LT', 23, 32, 28), ('slash', 39, 32, 27), ('RT', 56, 32, 28)], K),
    'xPLRR': ('F908D484B380F71D', 64, 64, 72, 64, [('LT', 15, 32, 28), ('slash', 32, 32, 27), ('RT', 48, 32, 28), ('plus', 63, 32)], K),
    'xPLT': ('7863A4798F52C40E', 32, 64, 44, 64, [('plus', 11, 32), ('LT', 28, 32, 28)], K),
    'xPLTR': ('9C1E0EB59D2F2BA3', 32, 64, 44, 64, [('LT', 16, 32, 28), ('plus', 33, 32)], K),
    'xPRT': ('663030BA47B674AB', 32, 64, 44, 64, [('plus', 9, 32), ('RT', 28, 32, 28)], K),
    'xPRTR': ('784BBDE43AA9B959', 32, 64, 44, 64, [('RT', 16, 32, 28), ('plus', 35, 32)], K),
    'xLS':  ('5A25CA7E2FD17418', 32, 64, 32, 64, [('LS', 16, 32, 22)], K),
    'xRS':  ('06273A54D9306593', 32, 64, 32, 64, [('RS', 16, 32, 22)], K),
    'xLSD': ('D36A0D4A941BDB1B', 32, 64, 32, 64, [('L3', 16, 32, 22), ('press', 16, 20)], K),
    'xRSD': ('626E4DDA678FEEC6', 32, 64, 32, 64, [('R3', 16, 32, 22), ('press', 16, 20)], K),
    'xLSDL': ('D16D61C870925B93', 32, 64, 40, 64, [('L3', 24, 32, 22), ('press_left', 15, 20)], K),
    'xRSDL': ('5008F128B242C2BD', 32, 64, 40, 64, [('R3', 16, 32, 22), ('press_right', 25, 20)], K),
    'xCR':  ('4A7309DC92A05E6C', 32, 64, 32, 64, [('PAD', 16, 32, 22)], K),
    'xLU':  ('B185460CDF377DEE', 32, 64, 32, 64, [('PAD', 16, 32, 22), ('up', 16, 17)], K),
    'xLD':  ('4159C54B3B29CF47', 32, 64, 32, 64, [('PAD', 16, 32, 22), ('down', 16, 47)], K),
    'xLL':  ('E06352B7D67B85F0', 32, 64, 40, 64, [('PAD', 24, 32, 22), ('left', 8, 32)], K),
    'xLR':  ('BABCD69223EECF0B', 32, 64, 40, 64, [('PAD', 16, 32, 22), ('right', 32, 32)], K),
    'xLLR': ('60F3A4525372D396', 64, 64, 48, 64, [('PAD', 24, 32, 22), ('left', 8, 32), ('right', 40, 32)], K),
    'xPCRL': ('66F9E07A29EDA757', 64, 64, 46, 64, [('plus', 10, 32), ('PAD', 30, 32, 22)], K),
    'xPCRR': ('AA94CA954572065A', 64, 64, 46, 64, [('PAD', 16, 32, 22), ('plus', 36, 32)], K),
    'xST':  ('9125887A9387531A', 64, 64, 48, 64, [('START', 24, 32, 22)], K),
    'xBC':  ('53FBDBCE1EF12162', 32, 64, 42, 64, [('BACK', 21, 32, 22)], K),
    'xPST': ('81FA24BFD7CD6145', 64, 64, 64, 64, [('plus', 11, 32), ('START', 39, 32, 22)], K),
    'xPSTR': ('63969BC24FC6E055', 64, 64, 64, 64, [('START', 25, 32, 22), ('plus', 53, 32)], K),
    # Beside the equipment on the HUD (id751).
    'WPLTENG': ('6D08A792C71FBCCD', 128, 64, 128, 64, [('Y', 20, 32, 28), ('plus', 48, 32), ('LT', 78, 32, 37)], 1.4),
    # The tutorial boards (id719_360).
    'bA':   ('F75CB9ED09D1A53D', 64, 32, 48, 32, [('A', 24, 16, 28)]),
    'bB':   ('6D94C518C7E5DCFE', 64, 32, 48, 32, [('B', 24, 16, 28)]),
    'bX':   ('ED7854CBE309CFBC', 64, 32, 48, 32, [('X', 24, 16, 28)]),
    'bY':   ('3662D3208A2825FD', 64, 32, 48, 32, [('Y', 24, 16, 28)]),
    'bBACK': ('9BDDD0FC2670B6B2', 64, 32, 48, 32, [('BACK', 24, 17, 28)]),
    'bSTART': ('E94DF6354CA1E54A', 64, 32, 56, 32, [('START', 28, 17, 28)]),
    'bLT':  ('DDAE48B8CDACADCD', 64, 64, 48, 40, [('LT', 24, 20, 37)]),
    'bRT':  ('59B15DEAF0A9DECF', 64, 64, 48, 40, [('RT', 24, 20, 37)]),
}   # (C_PD_GD, the guide button, stays as it is)

# The HUD's "hold Y" labels (256 wide ones are squeezed on screen): the texture's
# width, then the Y disc's left and right edge. Its rows are 18-46.
HOLD = {'98EF90BAE7B17C70': (128, 14, 42), '2536D6D8074C6366': (128, 14, 42), '3922480A18F9C405': (128, 14, 42),
        'EAD7C54655690BBC': (256, 190, 241), '6A3D33EF2A1198A3': (256, 183, 220), '411CCA610E84623F': (256, 24, 70)}
# The buttons to mash: the colour says which, so only right for an Xbox controller.
MASH = {'X': ('94F8E027C972116F', '2FC614D6653F302F', 'CAB4CA5549236B8F'),
        'B': ('B16B919FEA380F97', '487FEAA21666AE70', 'E2AF3F2547E63724'),
        'A': ('F74ADBBB371006FE', 'CF989FFA29487471', '6ADA1F0EE06F8C11'),
        'Y': ('C7D6D5B5FD7235B0', '6C9254A0DB200481', 'EA9BEEEDEB45C3F0')}
LSTICK = '927D91176DF325DC'   # the HUD's "LS" (64x32), over a stick to swing left and right

# ---- Drawing ----
GREY, LINE, WHITE = (98, 98, 98, 255), (14, 14, 14, 255), (255, 255, 255, 255)
XBOX = {'A': (66, 154, 60, 255), 'B': (162, 56, 56, 255), 'X': (58, 92, 180, 255), 'Y': (178, 170, 48, 255)}
PS = {'A': (124, 168, 232, 255), 'B': (238, 98, 104, 255), 'X': (226, 140, 200, 255), 'Y': (64, 200, 160, 255)}

class Pic:
    """A canvas w x h in the game's pixels."""
    def __init__(self, w, h):
        self.k = X * SS
        self.im = Image.new('RGBA', (int(w * self.k), int(h * self.k)), (0, 0, 0, 0))
        self.d = ImageDraw.Draw(self.im)
    def p(self, *v): return [a * self.k for a in v]
    def text(self, s, cx, cy, size, fill=WHITE, edge=0.09, font=BOLD, width=None):
        f = ImageFont.truetype(font, int(size * self.k))
        st = int(size * edge * self.k)
        bb = self.d.textbbox((0, 0), s, font=f)
        if width and bb[2] - bb[0] > width * self.k:
            return self.text(s, cx, cy, size * width * self.k / (bb[2] - bb[0]), fill, edge, font)
        x, y = cx * self.k - (bb[0] + bb[2]) / 2, cy * self.k - (bb[1] + bb[3]) / 2
        if st: self.d.text((x, y), s, font=f, fill=LINE, stroke_width=st, stroke_fill=LINE)
        self.d.text((x, y), s, font=f, fill=fill)
    def disc(self, cx, cy, size, fill):
        r, t = size / 2, size * 0.055
        self.d.ellipse(self.p(cx - r, cy - r, cx + r, cy + r), fill=LINE)
        self.d.ellipse(self.p(cx - r + t, cy - r + t, cx + r - t, cy + r - t), fill=fill)
    def poly(self, pts, fill=WHITE, t=1.1):
        q = [(x * self.k, y * self.k) for x, y in pts]
        self.d.line(q + q[:2], fill=LINE, width=int(2 * t * self.k), joint='curve')
        self.d.polygon(q, fill=fill)
    def out(self, shadow=True):
        im = self.im
        if shadow:   # the soft dark edge the game's icons have
            a = im.split()[3].filter(ImageFilter.GaussianBlur(0.9 * self.k)).point(lambda v: min(255, int(v * 0.8)))
            base = Image.new('RGBA', im.size, (0, 0, 0, 0)); base.putalpha(a)
            base.alpha_composite(im); im = base
        return im.resize((im.width // SS, im.height // SS), Image.LANCZOS)

def symbol(c, b, cx, cy, s, fill):
    """PlayStation's cross, circle, square or triangle, s across."""
    k, r, w = c.k, s / 2, s * 0.2
    W = int(w * k)
    if b == 'A':
        q = r * 0.86
        for sy in (-1, 1):
            c.d.line(c.p(cx - q, cy - sy * q, cx + q, cy + sy * q), fill=fill, width=W)
        for ex in (-q, q):
            for ey in (-q, q):
                c.d.ellipse(c.p(cx + ex - w / 2, cy + ey - w / 2, cx + ex + w / 2, cy + ey + w / 2), fill=fill)
    elif b == 'B':
        c.d.ellipse(c.p(cx - r, cy - r, cx + r, cy + r), outline=fill, width=W)
    elif b == 'X':
        q = r * 0.88
        c.d.rounded_rectangle(c.p(cx - q, cy - q, cx + q, cy + q), radius=w * 0.3 * k, outline=fill, width=W)
    else:
        t = r * 1.12
        q = [(cx * k, (cy - t * 0.95) * k), ((cx + t * 0.98) * k, (cy + t * 0.72) * k), ((cx - t * 0.98) * k, (cy + t * 0.72) * k)]
        c.d.line(q + q[:2], fill=fill, width=W, joint='curve')

def shoulder(c, b, label, cx, cy, h):   # LB / RB: one end round
    w, r, t, s = h * 2.3, h / 2, h * 0.075, 1 if b == 'LB' else -1
    for i, col in ((0, LINE), (t, GREY)):
        x0, x1, y0, y1 = cx - w / 2 + i, cx + w / 2 - i, cy - r + i, cy + r - i
        rr = (y1 - y0) / 2
        mid = (x0 + rr * 1.3, x1) if s > 0 else (x0, x1 - rr * 1.3)
        c.d.rectangle(c.p(mid[0], y0, mid[1], y1), fill=col)
        e = (x0, y0, x0 + rr * 2.6, y1) if s > 0 else (x1 - rr * 2.6, y0, x1, y1)
        c.d.ellipse(c.p(*e), fill=col)
    c.text(label, cx + s * h * 0.12, cy, h * 0.86, width=w * 0.66)

def trigger(c, label, cx, cy, h):
    w, t = h * 0.54, h * 0.03
    c.d.rounded_rectangle(c.p(cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2), radius=w * 0.26 * c.k, fill=LINE)
    c.d.rounded_rectangle(c.p(cx - w / 2 + t, cy - h / 2 + t, cx + w / 2 - t, cy + h / 2 - t), radius=w * 0.22 * c.k, fill=GREY)
    c.text(label, cx, cy, h * 0.44, width=h * 0.66)

def dpad(c, cx, cy, s, ps):
    c.disc(cx, cy, s, GREY)
    r = s / 2 * 0.87
    if not ps:   # the 360's: white hollows between the arms
        k = c.k
        m = Image.new('L', c.im.size, 0); d = ImageDraw.Draw(m)
        d.ellipse(c.p(cx - r, cy - r, cx + r, cy + r), fill=255)
        a = s * 0.17
        d.rectangle(c.p(cx - a, cy - r, cx + a, cy + r), fill=0); d.rectangle(c.p(cx - r, cy - a, cx + r, cy + a), fill=0)
        e = m.filter(ImageFilter.MinFilter(int(s * 0.03 * k) | 1))
        c.im.paste(LINE, (0, 0), m); c.im.paste(WHITE, (0, 0), e)
        return
    for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):   # four separate pads
        q = []
        for u, v in ((0.1, 0), (0.32, 0.24), (0.84, 0.24), (0.84, -0.24), (0.32, -0.24)):
            q.append((cx + r * (u * dx - v * dy), cy + r * (u * dy + v * dx)))
        c.poly(q, WHITE, s * 0.015)

def small(c, what, cx, cy, k=1.0):
    """The game's plus, slash and arrows, k times their size."""
    class At:   # scaled about cx, cy; the line round it stays readable
        poly = staticmethod(lambda q: Pic.poly(c, [(cx + (x - cx) * k, cy + (y - cy) * k) for x, y in q], WHITE, 1.1 * max(k, 0.85)))
    draw_small(At, what, cx, cy)

def draw_small(c, what, cx, cy):
    if what == 'plus':
        a, b = 4.6, 0.95
        c.poly([(cx - b, cy - a), (cx + b, cy - a), (cx + b, cy - b), (cx + a, cy - b), (cx + a, cy + b), (cx + b, cy + b),
                (cx + b, cy + a), (cx - b, cy + a), (cx - b, cy + b), (cx - a, cy + b), (cx - a, cy - b), (cx - b, cy - b)])
    elif what in ('up', 'down', 'left', 'right'):
        a, dx, dy = 3.1, *{'up': (0, -1), 'down': (0, 1), 'left': (-1, 0), 'right': (1, 0)}[what]
        c.poly([(cx + dx * a, cy + dy * a), (cx - dx * a * 0.8 - dy * a * 1.3, cy - dy * a * 0.8 + dx * a * 1.3),
                (cx - dx * a * 0.8 + dy * a * 1.3, cy - dy * a * 0.8 - dx * a * 1.3)])
    elif what == 'press':   # push the stick in
        c.poly([(cx - 2, cy - 7), (cx + 2, cy - 7), (cx + 2, cy + 1), (cx + 6, cy + 1), (cx, cy + 8), (cx - 6, cy + 1), (cx - 2, cy + 1)])
    else:   # push it in, then left / right (24 wide, 16 high)
        s = -1 if what == 'press_left' else 1
        q = [(-12, -8), (-8, -8), (-8, 2), (4, 2), (4, -2), (12, 4), (4, 10), (4, 6), (-12, 6)]
        c.poly([(cx + s * x, cy + y - 1) for x, y in q])

def slash(c, cx, cy, h):
    s = h * 0.13
    c.poly([(cx + s - 1, cy - h / 2), (cx + s + 1, cy - h / 2), (cx - s + 1, cy + h / 2), (cx - s - 1, cy + h / 2)])

def button(c, b, cx, cy, s, ps):
    if b in XBOX:
        if ps:
            c.disc(cx, cy, s, (52, 52, 54, 255)); symbol(c, b, cx, cy - (s * 0.03 if b == 'Y' else 0), s * 0.5, PS[b])
        else:
            c.disc(cx, cy, s, XBOX[b]); c.text(b, cx, cy, s * 0.72)
    elif b in ('LB', 'RB'):
        shoulder(c, b, b[0] + '1' if ps else b, cx, cy, s)
    elif b in ('LT', 'RT'):
        trigger(c, b[0] + '2' if ps else b, cx, cy, s)
    elif b in ('LS', 'RS', 'L3', 'R3'):
        c.disc(cx, cy, s, GREY)
        c.text((b if b[1] == '3' else b[0]) if ps else b[0] + 'S', cx, cy, s * (0.62 if ps and b[1] == 'S' else 0.52))
    elif b == 'PAD':
        dpad(c, cx, cy, s, ps)
    else:   # START, BACK: the word over its button (s = the height of both)
        word = {'START': 'OPTIONS', 'BACK': 'CREATE'}[b] if ps else b
        c.text(word, cx, cy - s * 0.31, s * 0.4, width=s * 1.62)
        y, w, h = cy + s * 0.18, s * 0.87, s * 0.62
        for t, col in ((0, LINE), (s * 0.05, GREY)):
            c.d.ellipse(c.p(cx - w / 2 + t, y - h / 2 + t, cx + w / 2 - t, y + h / 2 - t), fill=col)
        g = s * 0.17
        if not ps:
            q = g if b == 'START' else -g
            c.poly([(cx - q * 0.8, y - g), (cx + q, y), (cx - q * 0.8, y + g)], WHITE, s * 0.02)
        elif b == 'START':   # three lines
            for i in (-1, 0, 1):
                c.d.rounded_rectangle(c.p(cx - g * 1.1, y + i * g * 0.72 - g * 0.16, cx + g * 1.1, y + i * g * 0.72 + g * 0.16),
                                      radius=g * 0.16 * c.k, fill=WHITE)
        else:                # three rays
            for a, e in ((-1, -0.75), (0, -1), (1, -0.75)):
                c.d.line(c.p(cx + a * g * 0.5, y + g * 0.7, cx + a * g * 1.25, y + e * g), fill=WHITE, width=int(g * 0.34 * c.k))

def draw_icon(entry, ps):
    _, tw, th, w, h, items, *k = entry
    c = Pic(w, h)
    for it in items:
        if it[0] == 'slash': slash(c, *it[1:])
        elif len(it) == 3: small(c, *it, *k)
    for it in items:
        if len(it) == 4 and it[0] != 'slash': button(c, *it, ps)
    for it in items:   # over the stick
        if it[0].startswith('press'): small(c, *it, *k)
    return c.out().resize((tw * X, th * X), Image.LANCZOS)

def cleared(w, h, box):
    """An overlay w x h (game pixels): only `box` is replaced (alpha 1 = cleared)."""
    im = Image.new('RGBA', (w * X, h * X), (0, 0, 0, 0))
    im.paste((0, 0, 0, 1), [v * X for v in box])
    return im
def put(im, pic, x, y):
    px = pic.copy(); a = px.split()[3].point(lambda v: 2 if v == 1 else v); px.putalpha(a)
    im.paste(px, (int(x * X), int(y * X)), a.point(lambda v: 255 if v else 0))

def mash_badge(b):   # the button itself, on the cap
    c = Pic(44, 44); button(c, b, 22, 22, 38, True); return c.out()

def save(im, *path):
    os.makedirs(os.path.dirname(os.path.join(OUT, *path)), exist_ok=True)
    im.save(os.path.join(OUT, *path), optimize=True)

def build_pad(name, ps):
    sheet = {}
    for k, e in ICONS.items():
        im = draw_icon(e, ps); save(im, name, e[0] + '.png'); sheet[k] = im.resize((e[3] * X, e[4] * X), Image.LANCZOS)
    if ps:
        for h, (w, x0, x1) in HOLD.items():
            im = cleared(w, 64, (x0 - 2, 16, x1 + 2, 48))
            c = Pic(32, 32); button(c, 'Y', 16, 16, 28, True)
            wide = (x1 - x0) / 28
            put(im, c.out().resize((round(128 * wide), 128), Image.LANCZOS), (x0 + x1) / 2 - 16 * wide, 16)
            save(im, name, 'overlay_' + h + '.png'); sheet['hold' + h[:3]] = im
        for b, hs in MASH.items():
            for h in hs:
                im = Image.new('RGBA', (512, 512), (0, 0, 0, 0)); put(im, mash_badge(b), *MASH_AT); save(im, name, 'overlay_' + h + '.png')
            sheet['mash' + b] = im
        im = cleared(64, 32, (16, 4, 50, 27)); c = Pic(34, 23); c.text('L', 17, 11.5, 21)
        put(im, c.out(), 16, 4); save(im, name, 'overlay_' + LSTICK + '.png'); sheet['lstick'] = im
    return sheet
MASH_AT = (42, 70)

# ---- Keyboard / mouse: a picture of each key, and where each goes (layout.txt) ----
KEY_TEXT = {'SPACE': 'Space', 'ENTER': 'Enter', 'ESC': 'Esc', 'BACKSPACE': 'Bksp', 'TAB': 'Tab', 'LSHIFT': 'Shift',
            'RSHIFT': 'Shift', 'LCTRL': 'Ctrl', 'RCTRL': 'Ctrl', 'LALT': 'Alt', 'RALT': 'Alt', 'CAPSLOCK': 'Caps',
            'UP': '\u2191', 'DOWN': '\u2193', 'LEFT': '\u2190', 'RIGHT': '\u2192', 'INSERT': 'Ins', 'DELETE': 'Del',
            'HOME': 'Home', 'END': 'End', 'PAGEUP': 'PgUp', 'PAGEDOWN': 'PgDn', 'MINUS': '-', 'EQUALS': '=', 'LBRACKET': '[',
            'RBRACKET': ']', 'SEMICOLON': ';', 'APOSTROPHE': "'", 'COMMA': ',', 'PERIOD': '.', 'SLASH': '/',
            'BACKSLASH': '\\', 'GRAVE': '`'}

def key_names():
    text = open(os.path.join(ROOT, 'runtime', 'src', 'keybinds.h'), encoding='utf-8').read()
    block = text[text.index('kKeys[] = {'):]
    return re.findall(r'\{ "([A-Z0-9]+)",', block[:block.index('};')])

def draw_key(label, h=32):
    arrow = len(label) == 1 and ord(label) > 0x2000
    w = h if len(label) == 1 else max(h, h * (0.5 + 0.27 * len(label)))
    c = Pic(w + 3, h + 3); o = 1.5
    for t, col in ((0, LINE), (h * 0.055, (60, 60, 62, 255))):
        c.d.rounded_rectangle(c.p(o + t, o + t, o + w - t, o + h - t), radius=h * 0.18 * c.k, fill=col)
    c.d.rounded_rectangle(c.p(o + h * 0.1, o + h * 0.08, o + w - h * 0.1, o + h * 0.84), radius=h * 0.14 * c.k, fill=(104, 104, 106, 255))
    if arrow:
        dx, dy = {'\u2191': (0, -1), '\u2193': (0, 1), '\u2190': (-1, 0), '\u2192': (1, 0)}[label]
        cx, cy, u = o + w / 2, o + h * 0.46, h * 0.27
        c.poly([(cx + u * (a * dx - b * dy), cy + u * (a * dy + b * dx)) for a, b in
                ((1, 0), (0, 0.95), (0, 0.36), (-1, 0.36), (-1, -0.36), (0, -0.36), (0, -0.95))])
    else:
        c.text(label, o + w / 2, o + h * 0.46, h * (0.62 if len(label) == 1 else 0.46), width=w * 0.82)
    return c.out()

def draw_mouse(b, h=32):   # 0 left, 1 right, 2 middle, 3 back, 4 forward, None: moving it
    w = h * 0.72; side = h * 0.3 if b is None else 0
    c = Pic(w + 3 + side * 2, h + 3); o, ox = 1.5, 1.5 + side
    r, t, lit = w * 0.46, h * 0.055, (44, 190, 190, 255)
    c.d.rounded_rectangle(c.p(ox, o, ox + w, o + h), radius=r * c.k, fill=LINE)
    body = Image.new('L', c.im.size, 0)
    ImageDraw.Draw(body).rounded_rectangle(c.p(ox + t, o + t, ox + w - t, o + h - t), radius=(r - t) * c.k, fill=255)
    c.im.paste(GREY, (0, 0), body)
    split = o + h * 0.44
    if b in (0, 1):
        half = Image.new('L', c.im.size, 0)
        ImageDraw.Draw(half).rectangle(c.p(*((ox, o) if b == 0 else (ox + w / 2, o)), *((ox + w / 2, split) if b == 0 else (ox + w, split))), fill=255)
        c.im.paste(lit, (0, 0), ImageChops.multiply(body, half))
    lw = int(h * 0.045 * c.k)
    c.d.line(c.p(ox + t, split, ox + w - t, split), fill=LINE, width=lw); c.d.line(c.p(ox + w / 2, o + t, ox + w / 2, split), fill=LINE, width=lw)
    q = w * 0.1
    c.d.rounded_rectangle(c.p(ox + w / 2 - q, o + h * 0.13, ox + w / 2 + q, o + h * 0.34), radius=q * c.k, fill=lit if b == 2 else WHITE)
    if b in (3, 4): c.text('4' if b == 3 else '5', ox + w / 2, o + h * 0.68, h * 0.4, lit)
    if b is None:
        small(c, 'left', side * 0.45, o + h / 2); small(c, 'right', 3 + w + side * 1.55, o + h / 2)
    return c.out()

def build_keyboard():
    pics = {'key_' + n: draw_key(KEY_TEXT.get(n, n)) for n in key_names()}
    pics.update({f'mouse_{b}': draw_mouse(b) for b in range(5)}); pics['mouse_move'] = draw_mouse(None)
    # Not bound to anything: the Xbox button.
    def pad(b, w, h, s):
        c = Pic(w, h); button(c, b, w / 2, h / 2, s, False); return c.out()
    for b, pid in (('A', 'A'), ('B', 'B'), ('X', 'X'), ('Y', 'Y'), ('L3', 'LTHUMB'), ('R3', 'RTHUMB'), ('RS', 'LOOK')):
        pics['pad_' + pid] = pad(b, 35, 35, 32)
    for b in ('LB', 'RB'): pics['pad_' + b] = pad(b, 45, 22, 18)
    for b in ('LT', 'RT'): pics['pad_' + b] = pad(b, 30, 42, 38)
    for b in ('START', 'BACK'): pics['pad_' + b] = pad(b, 56, 36, 32)
    for d in ('UP', 'DOWN', 'LEFT', 'RIGHT'):
        pics['pad_DPAD_' + d] = pics['pad_NAV_' + d] = pics['pad_MOVE_' + d] = draw_key(KEY_TEXT[d])
    for n, w, h in (('plus', 14, 14), ('press', 16, 20), ('press_left', 30, 24), ('press_right', 30, 24)):
        c = Pic(w, h); small(c, n, w / 2, h / 2); pics[n] = c.out()
    c = Pic(14, 40); slash(c, 7, 20, 36); pics['slash'] = c.out()
    for k, im in pics.items(): save(im, 'keyboard', k + '.png')

    L = ['# icon HASH w h 0 outw outh: drawn at w x h, then squeezed into the texture (outw x outh).',
         '# overlay HASH w h margin: drawn over the game\'s texture.',
         '# rect BUTTON (or @picture) x y w h: the key bound to it, on a cleared place (=BUTTON: not cleared); clear x y w h.',
         '# picture HASH: picture_HASH.png as it is (the keyboard and mouse on the controls screens).',
         '# A seventh number on a rect: the picture is made that much wider (percent).']
    cross = {'UP': (0, -1), 'DOWN': (0, 1), 'LEFT': (-1, 0), 'RIGHT': (1, 0)}
    def rect(n, cx, cy, w, h): L.append('rect %s %d %d %d %d' % (n, round((cx - w / 2) * X), round((cy - h / 2) * X), round(w * X), round(h * X)))
    def keys4(kind, cx, cy, k):   # an inverted T, as the keys are on a keyboard
        rect(kind + '_UP', cx, cy - k / 2, k, k)
        for d, i in (('LEFT', -1), ('DOWN', 0), ('RIGHT', 1)): rect(f'{kind}_{d}', cx + i * k, cy + k / 2, k, k)
    for name, (h, tw, th, w, hh, items, *k) in ICONS.items():
        k = min(k[0], 1) if k else 1
        L.append(f'icon {h} {w * X} {hh * X} 0 {tw * X} {th * X}')
        arrows = [i for i in items if i[0].upper() in cross]
        slashed = any(i[0] == 'slash' for i in items)
        for i in items:
            b, cx, cy = i[:3]
            if b == 'PAD':
                if not arrows: keys4('NAV', cx, cy, 14 * k)   # the D-pad's keys, never a mouse button
                elif len(arrows) == 1: rect('DPAD_' + arrows[0][0].upper(), w / 2, cy, 30 * k, 30 * k)
                else: rect('DPAD_LEFT', cx - 14 * k, cy, 25 * k, 25 * k); rect('DPAD_RIGHT', cx + 14 * k, cy, 25 * k, 25 * k)
            elif b == 'slash': rect('@slash', cx, cy, 14 * k, 40 * k)
            elif b == 'plus': rect('@plus', cx, cy, 14 * k, 14 * k)
            elif b == 'LS': keys4('MOVE', cx, cy, w * 0.31)
            elif b == 'RS': rect('LOOK', cx, cy, w * 0.96, i[3] * 1.1)
            elif b in ('L3', 'R3'): rect(b[0] + 'THUMB', cx, cy + 3 * k, 2 * min(cx, w - cx) - 4 * k, 30 * k)
            elif b.startswith('press'):
                if b != 'press': rect('@' + b, cx, cy, 30 * k, 24 * k)
            elif len(i) == 4:
                wide = {'LB': 2.35, 'RB': 2.35}.get(b)
                bw = i[3] * wide if wide else 2 * min(cx, w - cx) - 2
                if b in ('LT', 'RT'): bw = (30 if not slashed else 25) * k
                if b == 'START' and len(items) > 1: bw = 46 * (k if k == 1 else 0.85)
                rect(b, cx, cy, bw, min(34 * k, hh - 2) if not (b in ('LB', 'RB') and slashed) else 28 * k)
    for h, (w, x0, x1) in HOLD.items():
        L.append(f'overlay {h} {w * X} {64 * X} 0'); L.append('clear %d %d %d %d' % ((x0 - 2) * X, 16 * X, (x1 - x0 + 4) * X, 32 * X))
        rect('=Y', (x0 + x1) / 2, 32, x1 - x0 + 2, 30); L[-1] += ' %d' % round((x1 - x0) / 28 * 100)
    for b, hs in MASH.items():
        for h in hs:
            L.append(f'overlay {h} 512 512 0'); rect('=' + b, MASH_AT[0] + 22, MASH_AT[1] + 22, 64, 40)
    L.append(f'overlay {LSTICK} {64 * X} {32 * X} 0'); L.append('clear %d %d %d %d' % (16 * X, 4 * X, 34 * X, 23 * X))
    rect('=MOVE_LEFT', 20, 16, 23, 23); rect('=MOVE_RIGHT', 45, 16, 23, 23)
    import pad_pictures
    for h in pad_pictures.TEXTURES: L.append('picture ' + h)
    open(os.path.join(OUT, 'keyboard', 'layout.txt'), 'w', newline='\n').write('\n'.join(L) + '\n')
    return pics

def preview(sets, path):
    W, cw, ch = 12, 130, 130
    rows = sum((len(s) + W - 1) // W for s in sets)
    im = Image.new('RGB', (W * cw, rows * ch), (70, 74, 78)); d = ImageDraw.Draw(im); y = 0
    for s in sets:
        for i, (k, p) in enumerate(s.items()):
            q = p.copy(); q.thumbnail((cw - 10, ch - 22), Image.LANCZOS)
            im.paste(q, (i % W * cw + 5, y + i // W * ch + 3), q); d.text((i % W * cw + 4, y + i // W * ch + ch - 14), k, fill=(255, 230, 120))
        y += (len(s) + W - 1) // W * ch
    im.save(path)

if __name__ == '__main__':
    sets = [build_pad('xbox', False), build_pad('playstation', True), build_keyboard()]
    import pad_pictures
    sets.append(pad_pictures.build(save))   # the controls screens' big picture
    if len(sys.argv) > 1: preview(sets, sys.argv[1])
