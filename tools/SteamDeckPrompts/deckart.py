"""Steam Deck style button prompts for Alice: Madness Returns, made from the game's own Xbox 360 art.

A/B/X/Y keep the game's colours. LB/RB/LT/RT become L1/R1/L2/R2 using the lettering from the game's PS3 art.
Back becomes the Deck's View button (two overlapping squares) and Start its Menu button (three bars), drawn on
the darkened Back pill; Menu goes into the PS3 START texture because the movies draw Start by mirroring Back
(swfpatch.py repoints those shapes). Output: MadnessPatch loose-file mod (.bin per export) plus preview PNGs.

usage: python3 deckart.py <AliceGame.u decompressed (unupk2.py)> <out mods folder> <preview dir>
       python3 swfpatch.py <AliceGame.u decompressed> <out mods folder>
"""
import sys, os, struct
from collections import deque
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tex import Pkg, load, dxt, png

DECK = (60, 62, 68)
LIGHT = (236, 234, 228)

# Xbox Back art; the movies draw Start by mirroring it, so Start is repointed (see swfpatch.py) to the PS3 START
# texture, which nothing shows while the Xbox frames are in use. Back -> Deck View glyph, START -> Deck Menu glyph.
VIEW = {'HUD': ['I3E'], 'uiShare': ['I5D', 'IE8']}
MENU = {'HUD': ('I3B', 'I3E'), 'uiShare': ('I6B', 'I5D')}  # target <- pill taken from
MENU_OFFSET = 6  # logical px of clear margin above/left of the Menu pill, so clamped edge texels stay transparent
SWAP = {'HUD': {'I30': 'I2D', 'I29': 'I26', 'I37': 'I34', 'I22': 'I1F'},
        'uiShare': {'I45': 'I3C', 'I48': 'I39', 'I63': 'I42', 'I66': 'I3F',
                    'I7F': 'I7C', 'I78': 'I75', 'I86': 'I83', 'I71': 'I6E'}}

def lum(p): return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]

class Img:
    def __init__(s, w, h, px): s.w, s.h = w, h; s.p = [tuple(px[i:i + 4]) for i in range(0, len(px), 4)]
    def at(s, x, y): return s.p[y * s.w + x]

def segment(im, band=None):
    w, h = im.w, im.h
    L = [lum(p) for p in im.p]; A = [p[3] for p in im.p]
    reach = [False] * (w * h); q = deque()
    passable = lambda i: A[i] < 128 or L[i] > 110
    for x in range(w):
        for y in (0, h - 1):
            i = y * w + x
            if passable(i) and not reach[i]: reach[i] = True; q.append(i)
    for y in range(h):
        for x in (0, w - 1):
            i = y * w + x
            if passable(i) and not reach[i]: reach[i] = True; q.append(i)
    while q:
        i = q.popleft(); x, y = i % w, i // w
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h:
                j = ny * w + nx
                if not reach[j] and passable(j): reach[j] = True; q.append(j)
    inside = [not reach[i] and A[i] >= 128 for i in range(w * h)]
    dark = lambda i: inside[i] and L[i] < 70
    # distance (in pixels) of every inside pixel from the outside
    dist = [0 if not inside[i] else -1 for i in range(w * h)]
    q = deque(i for i in range(w * h) if not inside[i])
    while q:
        i = q.popleft(); x, y = i % w, i // w
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h:
                j = ny * w + nx
                if dist[j] < 0: dist[j] = dist[i] + 1; q.append(j)
    # ring thickness: the dark band met first when walking in from each side through the middle row and column
    runs = []
    cx, cy = sum(i % w for i in range(w * h) if inside[i]) // max(1, sum(inside)), sum(i // w for i in range(w * h) if inside[i]) // max(1, sum(inside))
    for line in ([cy * w + x for x in range(w)], [cy * w + x for x in reversed(range(w))],
                 [y * w + cx for y in range(h)], [y * w + cx for y in reversed(range(h))]):
        n = 0; started = False
        for i in line:
            if not inside[i]: continue
            if dark(i): n += 1; started = True
            elif started: break
        if n: runs.append(n)
    T = sorted(runs)[len(runs) // 2] if runs else 3
    if band is not None: T = min(T, band)
    ring = [dark(i) and dist[i] <= T + 1 for i in range(w * h)]
    glyph = [dark(i) and not ring[i] for i in range(w * h)]
    return L, inside, ring, glyph

def dilate(m, w, h, r):
    out = m[:]
    for _ in range(r):
        prev = out[:]
        for i in range(w * h):
            if prev[i]: continue
            x, y = i % w, i // w
            if any(0 <= x + dx < w and 0 <= y + dy < h and prev[(y + dy) * w + x + dx]
                   for dx in (-1, 0, 1) for dy in (-1, 0, 1)):
                out[i] = True
    return out

def recolor(im, erase=False):
    w, h = im.w, im.h
    L, inside, ring, glyph = segment(im, band=2 if erase else None)
    fillL = sorted(L[i] for i in range(w * h) if inside[i] and not ring[i] and not glyph[i] and L[i] > 84)
    fillL = fillL[len(fillL) // 2] if fillL else 150
    near = dilate(glyph, w, h, 1)
    out = list(im.p)
    for i in range(w * h):
        if not inside[i]: continue
        p = im.p[i]
        if ring[i]:
            if max(p[:3]) - min(p[:3]) > 30:
                s = max(0.0, min(1.0, L[i] / fillL))
                out[i] = (int(DECK[0] * s), int(DECK[1] * s), int(DECK[2] * s), p[3])
            continue
        if near[i] and not erase:
            t = max(0.0, min(1.0, (fillL - L[i]) / max(1.0, fillL - 25)))
            col = tuple(DECK[k] + (LIGHT[k] - DECK[k]) * t for k in range(3))
        else:
            s = max(0.0, min(1.12, L[i] / fillL))
            if near[i]: s = 1.0
            col = tuple(DECK[k] * s for k in range(3))
        out[i] = (int(col[0]), int(col[1]), int(col[2]), p[3])
    if erase: L0, inside, ring, glyph = segment(im)  # glyph box from the normal ring band
    gb = [i for i in range(w * h) if glyph[i]]
    box = (min(i % w for i in gb), min(i // w for i in gb), max(i % w for i in gb), max(i // w for i in gb)) if gb else None
    ins = [i for i in range(w * h) if inside[i] and not ring[i]]
    ibox = (min(i % w for i in ins), min(i // w for i in ins), max(i % w for i in ins), max(i // w for i in ins))
    return out, box, ibox

def text_alpha(im, region):
    """Light lettering of a PS3 L1/R1/L2/R2 icon as an alpha mask, cropped to its bounding box."""
    rw, rh = region
    L, inside, ring, glyph = segment(im)
    a = {}
    for y in range(rh):
        for x in range(rw):
            i = y * im.w + x
            if not inside[i] or ring[i]: continue
            v = max(0.0, min(1.0, (L[i] - 115) / 85))
            if v > 0: a[(x, y)] = v
    core = [k for k, v in a.items() if v > 0.5]
    x0, y0 = min(k[0] for k in core), min(k[1] for k in core)
    x1, y1 = max(k[0] for k in core), max(k[1] for k in core)
    W, H = x1 - x0 + 3, y1 - y0 + 3
    return W, H, [[a.get((x0 - 1 + x, y0 - 1 + y), 0.0) for x in range(W)] for y in range(H)]

def sample(m, W, H, fx, fy):
    x0, y0 = int(fx), int(fy); tx, ty = fx - x0, fy - y0
    g = lambda x, y: m[y][x] if 0 <= x < W and 0 <= y < H else 0.0
    return (g(x0, y0) * (1 - tx) + g(x0 + 1, y0) * tx) * (1 - ty) + (g(x0, y0 + 1) * (1 - tx) + g(x0 + 1, y0 + 1) * tx) * ty

def paste_text(out, w, box, ibox, src):
    W, H, m = src
    bw, bh = box[2] - box[0] + 1, box[3] - box[1] + 1
    iw = ibox[2] - ibox[0] + 1
    ih = ibox[3] - ibox[1] + 1
    s = min(bh * 1.0 / (H - 2), iw * 0.70 / (W - 2), ih * 0.5 / (H - 2))
    tw, th = W * s, H * s
    cx, cy = (box[0] + box[2]) / 2 + 0.5, (box[1] + box[3]) / 2 + 0.5
    for y in range(int(cy - th / 2) - 1, int(cy + th / 2) + 2):
        for x in range(int(cx - tw / 2) - 1, int(cx + tw / 2) + 2):
            fx = (x + 0.5 - (cx - tw / 2)) / s - 0.5; fy = (y + 0.5 - (cy - th / 2)) / s - 0.5
            a = sample(m, W, H, fx, fy)
            if a <= 0: continue
            i = y * w + x; p = out[i]
            out[i] = tuple(int(p[k] + (LIGHT[k] - p[k]) * a) for k in range(3)) + (p[3],)

# ---- DXT5 encoder --------------------------------------------------------------------------------------------
def to565(c): return (int(c[0]) * 31 // 255) << 11 | (int(c[1]) * 63 // 255) << 5 | (int(c[2]) * 31 // 255)
def from565(v): return ((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31)

def enc_block(blk):
    al = [p[3] for p in blk]
    a0, a1 = max(al), min(al)
    if a0 == a1:
        abytes = bytes((a0, a1)) + b'\0' * 6
    else:
        pal = [a0, a1] + [((6 - i) * a0 + (i + 1) * a1) // 7 for i in range(6)]
        bits = 0
        for k, a in enumerate(al):
            bits |= min(range(8), key=lambda j: abs(pal[j] - a)) << (3 * k)
        abytes = bytes((a0, a1)) + bits.to_bytes(6, 'little')
    # colour: endpoints along the luminance extremes of the visible texels, then a small refine
    vis = [p for p in blk if p[3] > 8] or blk
    lo = min(vis, key=lum); hi = max(vis, key=lum)
    best = None
    for c0, c1 in ((to565(hi), to565(lo)),):
        if c0 < c1: c0, c1 = c1, c0
        e0, e1 = from565(c0), from565(c1)
        pal = [e0, e1, tuple((2 * a + b) // 3 for a, b in zip(e0, e1)), tuple((a + 2 * b) // 3 for a, b in zip(e0, e1))]
        idx = 0; err = 0
        for k, p in enumerate(blk):
            j = min(range(4), key=lambda j: sum((pal[j][t] - p[t]) ** 2 for t in range(3)))
            if c0 == c1: j = 0
            idx |= j << (2 * k); err += sum((pal[j][t] - p[t]) ** 2 for t in range(3))
        best = struct.pack('<HHI', c0, c1, idx)
    return abytes + best

def enc_dxt5(px, w, h):
    out = bytearray()
    for by in range(0, h, 4):
        for bx in range(0, w, 4):
            out += enc_block([px[(by + j // 4) * w + bx + j % 4] for j in range(16)])
    return bytes(out)

# ---- Deck View / Menu glyphs -------------------------------------------------------------------------------------
def rrect_sdf(x, y, cx, cy, hw, hh, r):
    qx, qy = abs(x - cx) - hw + r, abs(y - cy) - hh + r
    return (max(qx, 0) ** 2 + max(qy, 0) ** 2) ** 0.5 + min(max(qx, qy), 0) - r

def view_cov(x, y, cx, cy, g):
    """Two overlapping rounded squares (outlines), the rear one up and to the right."""
    t = max(1.9, g * 0.15); h = g * 0.36; o = g * 0.16
    front = rrect_sdf(x, y, cx - o, cy + o, h, h, g * 0.08)
    back = rrect_sdf(x, y, cx + o, cy - o, h, h, g * 0.08)
    if abs(front) <= t / 2: return True
    return abs(back) <= t / 2 and front > t / 2 + t * 0.55

def menu_cov(x, y, cx, cy, g):
    """Three horizontal bars with round ends."""
    t = max(1.9, g * 0.15); hw = g * 0.46
    for k in (-1, 0, 1):
        by = cy + k * g * 0.33
        dx = max(abs(x - cx) - hw, 0)
        if (dx * dx + (y - by) ** 2) ** 0.5 <= t / 2: return True
    return False

def paint(out, w, h, logical, cov, cx, cy, g, ss=6):
    """Draws a glyph given in logical (SWF) pixels onto a texture that stretches over `logical`."""
    LW, LH = logical
    for ty in range(h):
        for tx in range(w):
            n = 0
            for sy in range(ss):
                for sx in range(ss):
                    lx = (tx + (sx + 0.5) / ss) * LW / w; ly = (ty + (sy + 0.5) / ss) * LH / h
                    n += cov(lx, ly, cx, cy, g)
            if n:
                a = n / (ss * ss); i = ty * w + tx; p = out[i]
                out[i] = tuple(int(p[k] + (LIGHT[k] - p[k]) * a) for k in range(3)) + (p[3],)

def bilinear(px, w, h, fx, fy):
    fx = min(max(fx, 0), w - 1); fy = min(max(fy, 0), h - 1)
    x0, y0 = int(fx), int(fy); x1, y1 = min(x0 + 1, w - 1), min(y0 + 1, h - 1); tx, ty = fx - x0, fy - y0
    c = lambda x, y: px[y * w + x]
    res = []
    for k in range(4):  # premultiplied so transparent texels don't bleed colour
        v = 0
        for (x, y, wt) in ((x0, y0, (1 - tx) * (1 - ty)), (x1, y0, tx * (1 - ty)), (x0, y1, (1 - tx) * ty), (x1, y1, tx * ty)):
            p = c(x, y); v += wt * (p[k] * p[3] / 255 if k < 3 else p[3])
        res.append(v)
    a = res[3]
    return tuple(int(res[k] * 255 / a) if a > 0 else 0 for k in range(3)) + (int(a + 0.5),)

def inner_logical(ibox, tex, logical):
    """Inner pill box in logical px -> (centre x, centre y, glyph size)."""
    sx, sy = logical[0] / tex[0], logical[1] / tex[1]
    x0, y0, x1, y1 = ibox[0] * sx, ibox[1] * sy, (ibox[2] + 1) * sx, (ibox[3] + 1) * sy
    return (x0 + x1) / 2, (y0 + y1) / 2, min(y1 - y0, (x1 - x0) * 0.8) * 0.62

def mips_down(px, w, h):
    out = []
    for y in range(h // 2):
        for x in range(w // 2):
            q = [px[(2 * y + j) * w + 2 * x + i] for j in (0, 1) for i in (0, 1)]
            a = sum(p[3] for p in q)
            out.append(tuple(int(sum(p[k] * p[3] for p in q) / a) if a else 0 for k in range(3)) + (a // 4,))
    return out, w // 2, h // 2

def write_tex(P, t, out, mods, prev, name, mv):
    """Replaces every mip of the export (mip 0 and the inline chain after it) and writes the .bin + a preview."""
    e = t['e']; blob = bytearray(P.d[e['off']:e['off'] + e['size']])
    k = t['dataoff'] - e['off'] - 16
    px, w, h = out, t['w'], t['h']; level = 0
    while True:
        fl, cnt, sod, ood = struct.unpack_from('<Iiii', blob, k)
        data = enc_dxt5(px if w >= 4 and h >= 4 else pad4(px, w, h), max(w, 4), max(h, 4))
        assert fl == 0 and cnt == sod == len(data), (name, level, fl, cnt, len(data))
        blob[k + 16:k + 16 + cnt] = data
        if level == 0: png(os.path.join(prev, name + '.png'), w, h, dxt(data, w, h, 'PF_DXT5'))
        k += 16 + cnt
        assert struct.unpack_from('<ii', blob, k) == (w, h), (name, level)
        k += 8; level += 1
        if w == 1 and h == 1 or k + 24 > len(blob): break
        nfl, ncnt, nsod, _ = struct.unpack_from('<Iiii', blob, k)
        if nfl != 0 or ncnt != nsod or ncnt not in (8, 16) and ncnt != (max(w // 2, 4) // 4) * (max(h // 2, 4) // 4) * 16: break
        px, w, h = mips_down(px, w, h) if w > 1 and h > 1 else (px, w, h)
    open(os.path.join(mods, 'AliceGameUI', 'Texture2D', f'{mv}.{name}.bin'), 'wb').write(blob)
    return level

def pad4(px, w, h):
    return [px[min(y, h - 1) * w + min(x, w - 1)] for y in range(4) for x in range(4)]

def tex_img(P, name):
    t = load(P, name); return t, Img(t['w'], t['h'], dxt(t['data'], t['w'], t['h'], t['fmt']))

# ---- main ------------------------------------------------------------------------------------------------------
def main():
    pkg, mods, prev = sys.argv[1:4]
    P = Pkg(open(pkg, 'rb').read())
    sizes = {}  # visible region of each image inside its power-of-two texture, from the SWF
    for line in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'regions.txt')):
        n, w, h = line.split(); sizes[n] = (int(w), int(h))
    os.makedirs(os.path.join(mods, 'AliceGameUI', 'Texture2D'), exist_ok=True); os.makedirs(prev, exist_ok=True)
    for mv, d in SWAP.items():
        for n, srcn in d.items():
            name = f'{mv}_{n}'; t, im = tex_img(P, name)
            out, box, ibox = recolor(im, erase=True)
            _, sim = tex_img(P, f'{mv}_{srcn}')
            paste_text(out, im.w, box, ibox, text_alpha(sim, sizes[f'{mv}_{srcn}']))
            print('ok', name, '<-', srcn, 'mips', write_tex(P, t, out, mods, prev, name, mv))
    pills = {}
    for mv, ns in VIEW.items():
        for n in ns:
            name = f'{mv}_{n}'; t, im = tex_img(P, name)
            out, box, ibox = recolor(im, erase=True)
            lg = sizes[name]; cx, cy, g = inner_logical(ibox, (t['w'], t['h']), lg)
            pills[name] = (list(out), t['w'], t['h'], lg, (cx, cy, g))
            paint(out, t['w'], t['h'], lg, view_cov, cx, cy, g)
            print('ok', name, 'view', 'glyph %.1f at %.1f,%.1f' % (g, cx, cy), 'mips', write_tex(P, t, out, mods, prev, name, mv))
    for mv, (n, srcn) in MENU.items():
        name = f'{mv}_{n}'; t, _ = tex_img(P, name)
        spx, sw, sh, slg, (cx, cy, g) = pills[f'{mv}_{srcn}']
        lg = sizes[name]; out = []
        for ty in range(t['h']):
            for tx in range(t['w']):
                lx, ly = (tx + 0.5) * lg[0] / t['w'] - MENU_OFFSET, (ty + 0.5) * lg[1] / t['h'] - MENU_OFFSET
                if not (-0.5 <= lx < slg[0] + 0.5 and -0.5 <= ly < slg[1] + 0.5): out.append((0, 0, 0, 0)); continue
                out.append(bilinear(spx, sw, sh, lx * sw / slg[0] - 0.5, ly * sh / slg[1] - 0.5))
        paint(out, t['w'], t['h'], lg, menu_cov, cx + MENU_OFFSET, cy + MENU_OFFSET, g)
        print('ok', name, 'menu <- pill of', srcn, 'mips', write_tex(P, t, out, mods, prev, name, mv))

if __name__ == '__main__':
    main()
