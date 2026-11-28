"""Steam Deck drawing for the Controls page (Steam Deck prompts mod), in the style of the game's Xbox 360 sketch.

The page shows configuration_I3E (a black-ink sketch of a 360 pad, 504x474 logical px in a 512x512 DXT5) inside
sprite 78 of the configuration movie, with shape 61 (black "LT/LB/RT/RB/A/B/X/Y" letters drawn on the pad) and shape
65 (white callout lines + dots running to the action labels) on top. The labels stay where they are; this script
redraws the pad as a Steam Deck, inks the L2/L1/R2/R1 and A/B/X/Y lettering into the texture, empties shape 61 and
rebuilds shape 65 so every callout runs to the matching Deck control.

usage: python3 deckpad.py <AliceGame.u decompressed (unupk2.py)> <out mods folder> <preview dir>
Needs rsvg-convert (librsvg) to rasterise the drawing.
"""
import sys, os, math, random, struct, subprocess, zlib, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tex import Pkg, load
from upkparse import Pkg as _P  # noqa: F401  (same class, kept for clarity)
from deckart import write_tex

LW, LH = 504.0, 474.0  # logical size of the image in the movie

# ---- layout (logical px) -------------------------------------------------------------------------------------------
# Every position below is in mm on the front face, measured from Valve's Steam Deck reference drawing
# (gitlab.steamos.cloud/SteamHardware/SteamDeck, steamdeck_2d_20220202.pdf, sheet 1; CC BY-NC-SA 4.0), whose front view
# is drawn upside down. Origin = the body's top-left corner; the body is 298.75 x 117.75 mm and symmetric about x = 149.375.
BW, BH = 298.75, 117.75
# Stylised like the game's own sketch: as wide as the page allows (the labels sit at its edges), a touch taller than
# true (14%), round controls a little chunky.
SX, SY = 1.66, 1.90   # px per mm across / down
S = 1.70              # px per mm for round things (sticks, buttons, d-pad) and corner radii
X0, Y0 = (LW - BW * SX) / 2, 156.0
def P(mx, my): return (X0 + mx * SX, Y0 + my * SY)
def MX(mx): return BW - mx  # mirror to the right half

def catmull(pts, closed=True, n=10):
    out = []; m = len(pts)
    rng = range(m) if closed else range(m - 1)
    for i in rng:
        p0 = pts[(i - 1) % m] if closed or i > 0 else pts[0]
        p1 = pts[i]; p2 = pts[(i + 1) % m]
        p3 = pts[(i + 2) % m] if closed or i + 2 < m else pts[-1]
        for k in range(n):
            t = k / n; t2, t3 = t * t, t * t * t
            out.append(tuple(0.5 * ((2 * p1[j]) + (-p0[j] + p2[j]) * t + (2 * p0[j] - 5 * p1[j] + 4 * p2[j] - p3[j]) * t2
                                    + (-p0[j] + 3 * p1[j] - 3 * p2[j] + p3[j]) * t3) for j in (0, 1)))
    if not closed: out.append(pts[-1])
    return out

def rrect(x0, y0, x1, y1, r, n=8):
    pts = []
    for cx, cy, a0 in ((x1 - r, y0 + r, -90), (x1 - r, y1 - r, 0), (x0 + r, y1 - r, 90), (x0 + r, y0 + r, 180)):
        for k in range(n + 1):
            a = math.radians(a0 + 90 * k / n); pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts

def circle(cx, cy, r, n=48, a0=0.0):
    return [(cx + r * math.cos(a0 + 2 * math.pi * k / n), cy + r * math.sin(a0 + 2 * math.pi * k / n)) for k in range(n)]

def shift(pts, dx, dy): return [(x + dx, y + dy) for x, y in pts]
def mirror(pts): return [(LW - x, y) for x, y in pts]
def mm(pts): return [P(*q) for q in pts]
def mmr(pts): return [P(MX(x), y) for x, y in pts]

# Silhouette, left half from the top centre down to the bottom centre (traced from the drawing every 2 mm). The top and
# sides are straight; the bottom corners sweep in wide. Nothing hangs below the bottom edge: the grips are on the back.
_LEFT = [(149.375, 0.0), (60, 0.0), (24, 0.1), (21.75, 0.25), (16, 0.9), (12, 2.25), (8.5, 4.25), (6.25, 6.25), (4.5, 8.25),
         (3.25, 10.25), (2.25, 12.25), (1.25, 14.25), (0.5, 16.25), (0.15, 19), (0.0, 24), (0.0, 72), (0.25, 77),
         (0.5, 81), (0.85, 85), (1.25, 88.5), (1.75, 91.5), (2.5, 94.5), (3.5, 97.5), (4.5, 100), (6.0, 103.5),
         (7.6, 106.2), (9.6, 108.8), (12.0, 111.0), (15.0, 113.0), (19.0, 114.9), (24.25, 116.3), (30, 117.1),
         (37.5, 117.5), (45, 117.75), (149.375, 117.75)]
BODY = mm(_LEFT[1:-1]) + [P(MX(x), y) for x, y in reversed(_LEFT[1:-1])]

GLASS = rrect(*P(62.75, 4.2), *P(BW - 62.75, 112.6), 1.5 * S)           # the black front glass
DISPLAY = rrect(*P(69.6, 8.6), *P(BW - 69.6, 108.2), 0.6 * S)          # 7.4" 16:10 picture inside it
DPAD_C = P(17.9, 19.4); DA, DW = 11.7 * S, 5.0 * S                      # arm length from centre, half width
LS_C = P(46.5, 24.5); RS_C = P(MX(46.5), 24.5); HOUSING, RING, CAP, DISH = 14.6 * S, 12.5 * S, 9.4 * S, 6.9 * S
ABXY_C = P(MX(17.9), 19.4); ABXY_D, BTN_R = 8.6 * S, 4.4 * S
FACE = {'Y': (ABXY_C[0], ABXY_C[1] - ABXY_D), 'A': (ABXY_C[0], ABXY_C[1] + ABXY_D),
        'X': (ABXY_C[0] - ABXY_D, ABXY_C[1]), 'B': (ABXY_C[0] + ABXY_D, ABXY_C[1])}
LPAD = rrect(*P(27.1, 41.2), *P(60.5, 74.25), 3.75 * S); RPAD = mirror(LPAD)
VIEW_C, MENU_C = P(34.3, 7.5), P(MX(34.3), 7.5); SMALL_PILL = (9.4 * SX, 3.5 * SY)
STEAM_C, QAM_C = P(51.8, 82.75), P(MX(51.8), 82.75); BIG_PILL = (16.9 * SX, 6.5 * SY)
SPEAKER = mm([(40.9, 91.4), (61.5, 91.4), (61.5, 101.4), (47.0, 101.4)])

def dpad_poly():
    cx, cy = DPAD_C; a, w = DA, DW
    return [(cx - w, cy - a), (cx + w, cy - a), (cx + w, cy - w), (cx + a, cy - w), (cx + a, cy + w), (cx + w, cy + w),
            (cx + w, cy + a), (cx - w, cy + a), (cx - w, cy + w), (cx - a, cy + w), (cx - a, cy - w), (cx - w, cy - w)]

def rounded(poly, r, n=4):
    """Round every corner of a polygon (the D-pad's soft corners)."""
    out = []; m = len(poly)
    for i in range(m):
        a, b, c = poly[i - 1], poly[i], poly[(i + 1) % m]
        u = (a[0] - b[0], a[1] - b[1]); v = (c[0] - b[0], c[1] - b[1])
        lu, lv = math.hypot(*u), math.hypot(*v); k = min(r, lu / 2, lv / 2)
        p0 = (b[0] + u[0] / lu * k, b[1] + u[1] / lu * k); p2 = (b[0] + v[0] / lv * k, b[1] + v[1] / lv * k)
        for j in range(n + 1):
            t = j / n
            out.append(((1 - t) ** 2 * p0[0] + 2 * (1 - t) * t * b[0] + t * t * p2[0],
                        (1 - t) ** 2 * p0[1] + 2 * (1 - t) * t * b[1] + t * t * p2[1]))
    return out

# Shoulders, drawn apart above the pad the way the game's 360 and PS3 sketches show theirs: seen from the top of the
# controller, front edge toward the pad, so the trigger (L2, at the back) sits above the bumper (L1, at the front).
# Outlines traced from the top view in Valve's drawing (sheet 1, row E; the view is drawn rotated 180 degrees there),
# read off a 150 dpi render (5.906 px per mm) whose x = 272 is the Deck's outer end and y grows toward the back.
# L1 is the long slab along the top edge, square at its inner end; L2 the paddle behind it, its face scooped.
_CAD = 5.906
def _top(pts, x_out=272.0): return [((x_out - x) / _CAD, y / _CAD) for x, y in pts]  # v grows toward the back = up the page
_L1_TOP = _top([(30, 27), (130, 27), (230, 27), (252, 32), (264, 43), (268, 58), (263, 71), (170, 90), (122, 99),
                (98, 96), (72, 86), (46, 79), (26, 77), (16, 70), (12, 55), (16, 36)])
_L2_TOP = _top([(104, 113), (264, 80), (270, 96), (268, 128), (259, 158), (241, 179), (212, 191), (172, 197),
                (149, 193), (133, 180), (119, 156), (109, 133)])
_L2_SCOOP = _top([(116, 118), (255, 89), (256, 112), (250, 140), (238, 161), (217, 173), (186, 183), (166, 185),
                  (151, 181), (139, 169), (127, 148)])
SH = 2.45                   # px per mm for the shoulder pieces (about the size of the 360/PS3 ones)
SH_X = 47.0                 # their outer ends line up where the game's callouts stop (~x 50)
def _place(pts, y_mid, ref):
    ys = [v for _, v in ref]; vm = (min(ys) + max(ys)) / 2
    return [(SH_X + u * SH, y_mid - (v - vm) * SH) for u, v in pts]
L2 = catmull(_place(_L2_TOP, 47.0, _L2_TOP), n=6)
L2_FACE = catmull(_place(_L2_SCOOP, 47.0, _L2_TOP), n=6)
L1 = catmull(_place(_L1_TOP, 106.0, _L1_TOP), n=6)
R2, R1, R2_FACE = mirror(L2), mirror(L1), mirror(L2_FACE)
VOLUME = [rrect(*P(64.0, -1.3), *P(70.3, 0.2), 0.6 * S), rrect(*P(74.6, -1.3), *P(81.5, 0.2), 0.6 * S)]

# callouts: (dot centre, path starting at the dot's edge; the last leg is a ray that stops on the target outline).
# The labels stay where the game prints them; only the lines move.
LEFT_X, RIGHT_X = 4.7, 500.1
CALLOUTS = {
    'L2': ((1.6, 48.6), [(LEFT_X, 48.6)], (1, 0), L2),
    'L1': ((1.6, 103.6), [(LEFT_X, 103.6)], (1, 0), L1),
    'LS': ((1.6, 278.7), [(LEFT_X, 278.7), (40.0, 278.7), (40.0, 231.0)], None, circle(*LS_C, HOUSING, 96)),
    'DPAD': ((2.0, 354.5), [(5.0, 355.1), (DPAD_C[0], 355.1)], (0, -1), dpad_poly()),
    'R2': ((503.0, 47.8), [(RIGHT_X, 48.1)], (-1, 0), R2),
    'R1': ((503.0, 103.0), [(RIGHT_X, 102.8)], (-1, 0), R1),
    'Y': ((503.0, 174.4), [(RIGHT_X, 174.1)], (-1, 0), circle(*FACE['Y'], BTN_R, 64)),
    'B': ((503.0, 214.4), [(RIGHT_X, 214.1), (495.5, 214.1), (495.5, FACE['B'][1])], (-1, 0), circle(*FACE['B'], BTN_R, 64)),
    'A': ((503.0, 256.1), [(RIGHT_X, 255.2), (FACE['A'][0], 255.2)], (0, -1), circle(*FACE['A'], BTN_R, 64)),
    'X': ((503.0, 297.4), [(RIGHT_X, 297.1), (FACE['X'][0] + 2.7, 297.1)], (0, -1), circle(*FACE['X'], BTN_R, 64)),
    'RS': ((503.0, 355.4), [(RIGHT_X, 355.1), (390.0, 355.1), (390.0, 245.0)], None, circle(*RS_C, HOUSING, 96)),
}

def ray_hit(p, d, poly):
    best = None
    for i in range(len(poly)):
        a, b = poly[i], poly[(i + 1) % len(poly)]
        ex, ey = b[0] - a[0], b[1] - a[1]
        den = d[0] * ey - d[1] * ex
        if abs(den) < 1e-9: continue
        t = ((a[0] - p[0]) * ey - (a[1] - p[1]) * ex) / den
        u = ((a[0] - p[0]) * d[1] - (a[1] - p[1]) * d[0]) / den
        if t > 0 and 0 <= u <= 1 and (best is None or t < best): best = t
    assert best is not None, ('callout misses its target', p, d)
    return (p[0] + d[0] * best, p[1] + d[1] * best)

def callout_paths():
    out = {}
    for k, (dot, pts, d, poly) in CALLOUTS.items():
        if d is None:  # aim at the target's centre
            cx = sum(x for x, _ in poly) / len(poly); cy = sum(y for _, y in poly) / len(poly)
            vx, vy = cx - pts[-1][0], cy - pts[-1][1]; n = math.hypot(vx, vy); d = (vx / n, vy / n)
        out[k] = (dot, pts + [ray_hit(pts[-1], d, poly)])
    return out

# ---- sketchy ink -----------------------------------------------------------------------------------------------------
R = random.Random(19680)

class Noise:
    def __init__(s, amp):
        s.w = [(R.uniform(0.5, 1.0) * amp / (i + 1), R.uniform(1, 2.2) * (i + 1), R.uniform(0, 6.283)) for i in range(4)]
    def __call__(s, t): return sum(a * math.sin(f * t + p) for a, f, p in s.w)

def resample(pts, closed, step=2.0):
    seq = pts + [pts[0]] if closed else pts
    out = [seq[0]]; carry = 0.0
    for a, b in zip(seq, seq[1:]):
        L = math.dist(a, b); t = step - carry
        while t <= L:
            out.append((a[0] + (b[0] - a[0]) * t / L, a[1] + (b[1] - a[1]) * t / L)); t += step
        carry = L - (t - step)
    if closed: out.pop() if math.dist(out[-1], out[0]) < step * 0.5 else None
    return out

def wobble(pts, closed, amp, scale=0.05):
    pts = resample(pts, closed); n = len(pts); f = Noise(amp); g = Noise(amp * 0.5)
    res = []
    for i, (x, y) in enumerate(pts):
        a, b = pts[(i - 1) % n if closed else max(i - 1, 0)], pts[(i + 1) % n if closed else min(i + 1, n - 1)]
        tx, ty = b[0] - a[0], b[1] - a[1]; L = math.hypot(tx, ty) or 1
        o = f(i * 2.0 * scale) + g(i * 2.0 * scale * 3.1) * 0.4
        res.append((x - ty / L * o, y + tx / L * o))
    return res

def d_of(pts, closed=False):
    s = 'M%.2f %.2f' % pts[0] + ''.join('L%.2f %.2f' % p for p in pts[1:])
    return s + ('Z' if closed else '')

SVG = []
def stroke(pts, w=1.7, op=1.0):
    SVG.append('<path d="%s" fill="none" stroke="#000" stroke-width="%.2f" stroke-opacity="%.2f" '
               'stroke-linecap="round" stroke-linejoin="round"/>' % (d_of(pts), w, op))

def ink(pts, closed=True, w=1.9, passes=2, amp=0.55):
    """A pen outline: a firm pass and a lighter, slightly off, overshooting second pass (the 360 art's doubled lines)."""
    for k in range(passes):
        q = wobble(pts, closed, amp * (1 + 0.6 * k))
        if closed:
            n = len(q); s0 = R.randrange(n); over = int(n * R.uniform(0.02, 0.06))
            q = [q[(s0 + i) % n] for i in range(n + over)]
            if k: q = q[int(n * R.uniform(0.0, 0.08)):]  # second pass leaves a gap somewhere
        else:
            if k: q = q[R.randrange(0, max(1, len(q) // 12)):len(q) - R.randrange(0, max(1, len(q) // 12))]
        if k: q = shift(q, R.uniform(-0.6, 0.6), R.uniform(-0.6, 0.6))
        stroke(q, w * (1.0 if k == 0 else 0.55), 1.0 if k == 0 else 0.8)

CLIPS = []
def clip(pts):
    cid = 'c%d' % len(CLIPS); CLIPS.append('<clipPath id="%s"><path d="%s"/></clipPath>' % (cid, d_of(pts, True))); return cid
def mask(inside, outside):
    cid = 'm%d' % len(CLIPS)
    CLIPS.append('<mask id="%s" maskUnits="userSpaceOnUse" x="0" y="0" width="%d" height="%d"><path d="%s" fill="#fff"/>'
                 '<path d="%s" fill="#000"/></mask>' % (cid, LW, LH, d_of(inside, True), d_of(outside, True)))
    return cid

def hatch(region, without=None, angle=-50, gap=3.0, w=0.75, op=0.85, cross=False, ragged=0.0):
    """Parallel pen hatching inside `region` (minus `without`), like the shading of the 360 drawing."""
    xs = [p[0] for p in region]; ys = [p[1] for p in region]
    x0, x1, y0, y1 = min(xs) - 4, max(xs) + 4, min(ys) - 4, max(ys) + 4
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2; rad = math.hypot(x1 - x0, y1 - y0) / 2
    attr = ('clip-path="url(#%s)"' % clip(region)) if without is None else ('mask="url(#%s)"' % mask(region, without))
    SVG.append('<g %s>' % attr)
    for ang in ([angle, angle + 90] if cross else [angle]):
        a = math.radians(ang); dx, dy = math.cos(a), math.sin(a); nx, ny = -dy, dx
        o = -rad
        while o <= rad:
            s0 = -rad + R.uniform(0, ragged * rad); s1 = rad - R.uniform(0, ragged * rad)
            p = (cx + nx * o + dx * s0, cy + ny * o + dy * s0); q = (cx + nx * o + dx * s1, cy + ny * o + dy * s1)
            stroke(wobble([p, q], False, 0.25, 0.2), w * R.uniform(0.75, 1.2), op * R.uniform(0.7, 1.0))
            o += gap * R.uniform(0.8, 1.2)
    SVG.append('</g>')

def text(x, y, s, size, weight='bold', family='DejaVu Serif', anchor='middle', spacing=0):
    SVG.append('<text x="%.2f" y="%.2f" font-family="%s" font-weight="%s" font-size="%.2f" text-anchor="%s" '
               'letter-spacing="%.2f" fill="#000">%s</text>' % (x, y, family, weight, size, anchor, spacing, s))

def draw():
    # body: shading along the lower and outer edges, outline, the edge bevel, the seams where the grips meet the face
    cxb = LW / 2
    inner = [(cxb + (x - cxb) * 0.9, y - 3) for x, y in BODY]      # side bands ~25 px wide
    hatch(BODY, without=inner, angle=-55, gap=2.9, w=0.8, op=0.9, ragged=0.08)
    hatch(BODY, without=shift(BODY, 0, -6), angle=-55, gap=3.2, w=0.7, op=0.6)   # a darker lower lip
    ink(BODY, w=3.0, passes=3, amp=0.8)
    bevel = [(24, 1.6), (16, 2.3), (11.5, 3.6), (7.6, 6.2), (4.8, 9.6), (2.9, 13.5), (1.7, 18), (1.3, 24), (1.3, 70),
             (1.7, 82), (2.6, 90)]
    for pts in (mm(bevel), mmr(bevel)): ink(catmull(pts, closed=False, n=6), closed=False, w=0.9, passes=1, amp=0.3)
    seam = [(24, 1.6), (24, 20), (24, 45), (24.4, 66), (25.8, 79), (29, 88), (34, 96), (41, 103.5), (49.5, 109.5),
            (57, 113.2), (62.75, 114.6)]
    wedge = [(13.6, 112.5), (31.6, 93.0)]
    wedge2 = [(17.6, 111.0), (33.6, 95.4)]
    arc = [(17.6, 111.0), (28, 113.4), (42, 114.9), (62.75, 115.6)]
    for side in (mm, mmr):
        ink(catmull(side(seam), closed=False, n=6), closed=False, w=1.3)
        ink(side(wedge), closed=False, w=1.1, passes=1)
        ink(side(wedge2), closed=False, w=0.9, passes=1)
        ink(catmull(side(arc), closed=False, n=6), closed=False, w=0.9, passes=1)
        # the side of the grip, between the seam and the outer edge, in light hatching
        outer = [q for q in _LEFT if q[0] < 24.5 and q[1] < 112.6]
        grip = side(outer + [(13.6, 112.5), (31.6, 93.0)] + list(reversed(seam[:7])))
        hatch(grip, angle=-55 if side is mm else -125, gap=3.2, w=0.55, op=0.35)
    # top frame line and the bottom band under the screen
    ink([P(24, 3.4), P(BW - 24, 3.4)], closed=False, w=0.9, passes=1, amp=0.2)
    ink([P(62.75, 116.1), P(BW - 62.75, 116.1)], closed=False, w=0.9, passes=1, amp=0.2)
    # volume buttons on the top edge
    for v in VOLUME: ink(v, w=1.1, passes=1, amp=0.2)
    # screen: dark glass border (dense hatching), the picture with light hatching broken by a reflection band
    hatch(GLASS, without=DISPLAY, angle=-50, gap=1.8, w=0.8, op=0.9, cross=True)
    ink(GLASS, w=2.4, passes=2, amp=0.6)
    for region, ang in ((mm([(74, 12), (112, 12), (74, 52)]), -50), (mm([(224.75, 104), (186, 104), (224.75, 66)]), -50),
                        (mm([(132, 12), (148, 12), (110, 62), (102, 62)]), -55)):
        hatch(region, angle=ang, gap=3.4, w=0.7, op=0.6, ragged=0.15)
    ink(DISPLAY, w=1.1, passes=1, amp=0.35)
    # trackpads: square, soft corners, a raised rim
    for pad in (LPAD, RPAD):
        hatch(pad, without=shift(pad, -3, -3), angle=-45, gap=2.2, op=0.9)
        ink(pad, w=2.2, amp=0.65)
        xs = [p[0] for p in pad]; ys = [p[1] for p in pad]
        ink(rrect(min(xs) + 2.6, min(ys) + 2.6, max(xs) - 2.6, max(ys) - 2.6, 2.6 * S), w=0.8, passes=1, amp=0.3)
    # sticks: the round well with its rings, the cap with its concave top
    for c in (LS_C, RS_C):
        well = circle(*c, HOUSING, 96)
        hatch(well, without=circle(c[0] - 2.5, c[1] - 3.5, HOUSING, 96), angle=-50, gap=2.0, op=0.85)
        ink(well, w=1.6)
        ink(circle(*c, RING, 96), w=0.9, passes=1, amp=0.3)
        cap = circle(c[0] - 0.5, c[1] - 0.7, CAP, 80)
        hatch(cap, without=circle(c[0] - 2.0, c[1] - 2.6, CAP - 0.5, 80), angle=40, gap=1.9, op=0.8)
        ink(cap, w=2.3, amp=0.6)
        hatch(circle(c[0] - 0.5, c[1] - 0.7, DISH, 64), without=circle(c[0] + 2.5, c[1] + 2.0, DISH, 64), angle=-60, gap=2.3, w=0.7, op=0.7, ragged=0.2)
        ink(circle(c[0] - 0.5, c[1] - 0.7, DISH, 64), w=1.0, passes=1, amp=0.3)
        for k in range(16):  # the textured rim of the cap
            a = 2 * math.pi * k / 16 + R.uniform(-0.1, 0.1); r = (CAP + DISH) / 2
            x, y = c[0] - 0.5 + r * math.cos(a), c[1] - 0.7 + r * math.sin(a)
            SVG.append('<circle cx="%.2f" cy="%.2f" r="%.2f" fill="#000" fill-opacity="0.7"/>' % (x, y, R.uniform(0.4, 0.6)))
    # d-pad: a wide cross with soft corners, arrow notches
    dp = rounded(dpad_poly(), 1.6 * S)
    hatch(dp, without=shift(dp, -2, -2.5), angle=-50, gap=1.9, op=0.9)
    ink(dp, w=2.3, amp=0.6)
    cx, cy = DPAD_C
    for ang in (0, 90, 180, 270):
        a = math.radians(ang); ux, uy = math.cos(a), math.sin(a); vx, vy = -uy, ux; m = DA * 0.62
        tri = [(cx + ux * (m + 2.8), cy + uy * (m + 2.8)), (cx + ux * m + vx * 2.4, cy + uy * m + vy * 2.4),
               (cx + ux * m - vx * 2.4, cy + uy * m - vy * 2.4)]
        SVG.append('<path d="%s" fill="#000" fill-opacity="0.85"/>' % d_of(tri, True))
    # face buttons, lettered
    for k, c in FACE.items():
        b = circle(*c, BTN_R, 64)
        hatch(b, without=circle(c[0] - 1.5, c[1] - 1.8, BTN_R, 64), angle=-50, gap=1.6, op=0.9)
        ink(b, w=2.0)
        text(c[0] + 0.2, c[1] + 3.0, k, 8.2)
    # View / Menu (small pills by the top edge), STEAM / Quick Access (larger pills below the trackpads)
    for c, glyph in ((VIEW_C, 'view'), (MENU_C, 'menu')):
        w, h = SMALL_PILL
        ink(rrect(c[0] - w / 2, c[1] - h / 2, c[0] + w / 2, c[1] + h / 2, h / 2), w=1.3)
    for c, glyph in ((STEAM_C, 'steam'), (QAM_C, 'qam')):
        w, h = BIG_PILL
        pill = rrect(c[0] - w / 2, c[1] - h / 2, c[0] + w / 2, c[1] + h / 2, h / 2)
        hatch(pill, without=shift(pill, -1.5, -2), angle=-50, gap=1.7, op=0.85)
        ink(pill, w=1.8)
    # speaker grilles: three rows of slots in a slanted frame
    for sp, side in ((SPEAKER, 1), (mirror(SPEAKER), -1)):
        ink(sp, w=0.9, passes=1, amp=0.2)
        for row, (y, x0, n) in enumerate(((93.2, 43.0, 4), (96.4, 45.0, 4), (99.6, 47.4, 3))):
            for k in range(n):
                xm = x0 + k * 3.9 + (0.6 if row == 1 else 0) + 1.55
                cx, cy = P(xm if side > 0 else MX(xm), y)
                SVG.append('<ellipse cx="%.2f" cy="%.2f" rx="%.2f" ry="%.2f" fill="#000" fill-opacity="0.8"/>'
                           % (cx, cy, 1.45 * S, 0.65 * S))
    # shoulders apart above the pad: trigger on top, bumper below it (as the 360/PS3 sketches show them)
    for trig, face, bump, side in ((L2, L2_FACE, L1, 1), (R2, R2_FACE, R1, -1)):
        hatch(trig, without=shift(trig, 3 * side, -4), angle=-50 if side > 0 else -130, gap=2.0, op=0.85)
        ink(trig, w=2.2, passes=3)
        hatch(face, without=shift(face, -2 * side, 3), angle=-50 if side > 0 else -130, gap=2.4, w=0.6, op=0.55, ragged=0.1)
        ink(face, w=1.0, passes=1, amp=0.35)
        hatch(bump, without=shift(bump, 2 * side, -3), angle=-50 if side > 0 else -130, gap=1.8, op=0.9)
        ink(bump, w=2.0, passes=2)
    for poly, name in ((L2_FACE, 'L2'), (L1, 'L1'), (R2_FACE, 'R2'), (R1, 'R1')):
        cx = sum(x for x, _ in poly) / len(poly); cy = sum(y for _, y in poly) / len(poly)
        text(cx, cy + 4.0, name, 11.5)

def build_svg():
    SVG.clear(); CLIPS.clear()
    draw()
    return ('<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 %d %d" '
            'preserveAspectRatio="none"><defs>%s</defs>%s</svg>' % (LW, LH, ''.join(CLIPS), ''.join(SVG)))

# ---- PNG in ------------------------------------------------------------------------------------------------------
def read_png(path):
    d = open(path, 'rb').read(); p = 8; idat = b''; w = h = 0
    while p < len(d):
        n, t = struct.unpack_from('>I4s', d, p); c = d[p + 8:p + 8 + n]; p += 12 + n
        if t == b'IHDR':
            w, h, bd, ct, _, _, il = struct.unpack('>IIBBBBB', c); assert (bd, ct, il) == (8, 6, 0), (bd, ct, il)
        elif t == b'IDAT': idat += c
    raw = zlib.decompress(idat); st = w * 4; out = bytearray(); prev = bytearray(st); q = 0
    for _ in range(h):
        f = raw[q]; line = bytearray(raw[q + 1:q + 1 + st]); q += 1 + st
        for i in range(st):
            a = line[i - 4] if i >= 4 else 0; b = prev[i]; c = prev[i - 4] if i >= 4 else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out += line; prev = line
    return w, h, out

# ---- SWF: new shape 65 (callouts), empty shape 61 (Xbox letters) --------------------------------------------------
class W:
    def __init__(s): s.bits = []
    def u(s, n, v): s.bits += [(v >> (n - 1 - i)) & 1 for i in range(n)]
    def sg(s, n, v): assert -(1 << (n - 1)) <= v < (1 << (n - 1)), (n, v); s.u(n, v & ((1 << n) - 1))
    def align(s): s.bits += [0] * (-len(s.bits) % 8)
    def bytes(s):
        s.align(); return bytes(int(''.join(map(str, s.bits[i:i + 8])), 2) for i in range(0, len(s.bits), 8))

def nbits(*vs): return max([1] + [abs(v).bit_length() + 1 for v in vs])

def rect(w, x0, x1, y0, y1):
    n = nbits(x0, x1, y0, y1); w.u(5, n)
    for v in (x0, x1, y0, y1): w.sg(n, v)
    w.align()

def shape_tag(cid, lines, dots, colour=(255, 255, 255), width=30):
    """DefineShape: white 1.5 px lines (line style 1) and filled dots (fill style 1), all in twips."""
    tw = lambda v: int(round(v * 20))
    xs = [p[0] for l in lines for p in l] + [d[0] + r for d, r in dots] + [d[0] - r for d, r in dots]
    ys = [p[1] for l in lines for p in l] + [d[1] + r for d, r in dots] + [d[1] - r for d, r in dots]
    w = W(); rect(w, tw(min(xs) - 1), tw(max(xs) + 1), tw(min(ys) - 1), tw(max(ys) + 1))
    w.u(8, 1); w.u(8, 0); [w.u(8, c) for c in colour]
    w.u(8, 1); w.u(8, width & 0xFF); w.u(8, width >> 8); [w.u(8, c) for c in colour]  # LINESTYLE Width is a little-endian UI16
    w.u(4, 1); w.u(4, 1)
    def move(x, y, fill1, line):
        n = nbits(x, y); w.u(1, 0); w.u(1, 0); w.u(1, 1); w.u(1, 1); w.u(1, 0); w.u(1, 1)  # line, fill1, moveto
        w.u(5, n); w.sg(n, x); w.sg(n, y); w.u(1, fill1); w.u(1, line)  # SWF order: FillStyle0, FillStyle1, LineStyle
    def edge(dx, dy):
        n = max(2, nbits(dx, dy)); w.u(1, 1); w.u(1, 1); w.u(4, n - 2)
        if dx and dy: w.u(1, 1); w.sg(n, dx); w.sg(n, dy)
        else: w.u(1, 0); w.u(1, 1 if dx == 0 else 0); w.sg(n, dy if dx == 0 else dx)
    def curve(cx, cy, ax, ay):
        n = max(2, nbits(cx, cy, ax, ay)); w.u(1, 1); w.u(1, 0); w.u(4, n - 2)
        for v in (cx, cy, ax, ay): w.sg(n, v)
    for l in lines:
        pts = [(tw(x), tw(y)) for x, y in l]
        move(*pts[0], 0, 1)
        for a, b in zip(pts, pts[1:]):
            if a != b: edge(b[0] - a[0], b[1] - a[1])
    for (cx, cy), r in dots:  # clockwise on screen (y down) so the inside is the right-hand fill
        k = 8; pts = []
        for i in range(k + 1):
            a = 2 * math.pi * i / k; pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
        cur = (tw(pts[0][0]), tw(pts[0][1])); move(*cur, 1, 0)
        for i in range(k):
            am = 2 * math.pi * (i + 0.5) / k; rc = r / math.cos(math.pi / k)
            c = (tw(cx + rc * math.cos(am)), tw(cy + rc * math.sin(am))); e = (tw(pts[i + 1][0]), tw(pts[i + 1][1]))
            curve(c[0] - cur[0], c[1] - cur[1], e[0] - c[0], e[1] - c[1]); cur = e
    w.u(1, 0); w.u(5, 0)
    return struct.pack('<H', cid) + w.bytes()

def empty_shape(cid):
    w = W(); rect(w, 0, 0, 0, 0); w.u(8, 0); w.u(8, 0); w.u(4, 0); w.u(4, 0); w.u(1, 0); w.u(5, 0)
    return struct.pack('<H', cid) + w.bytes()

def swf_tags(d, start):
    p = start
    while p + 2 <= len(d):
        h = struct.unpack_from('<H', d, p)[0]; t, l = h >> 6, h & 63; hl = 2
        if l == 63: l = struct.unpack_from('<I', d, p + 2)[0]; hl = 6
        yield t, p, hl, l; p += hl + l
        if t == 0: return

def tag(t, body):
    if len(body) < 63 and t not in (): return struct.pack('<H', t << 6 | len(body)) + body
    return struct.pack('<HI', t << 6 | 63, len(body)) + body

def patch_swf(swf, new):
    start = 8 + (5 + 4 * (swf[8] >> 3) + 7) // 8 + 4
    out = bytearray(swf[:start]); seen = set(); parents = {}
    for t, p, hl, l in swf_tags(swf, start):
        body = swf[p + hl:p + hl + l]
        if t in (2, 22, 32, 83) and struct.unpack_from('<H', body)[0] in new:
            cid = struct.unpack_from('<H', body)[0]
            assert t == 2, ('shape type', cid, t); seen.add(cid); out += tag(2, new[cid])
        else:
            out += swf[p:p + hl + l]
    assert seen == set(new), seen
    struct.pack_into('<I', out, 4, len(out))
    return bytes(out)

def check_use(swf):
    """Shapes 61 and 65 must be used only by sprite 78 (the pad picture) or the rewrite would show elsewhere."""
    start = 8 + (5 + 4 * (swf[8] >> 3) + 7) // 8 + 4
    users = {61: set(), 65: set()}
    for t, p, hl, l in swf_tags(swf, start):
        if t != 39: continue
        b = swf[p + hl:p + hl + l]; sid = struct.unpack_from('<H', b)[0]; q = 4
        while q + 2 <= len(b):
            h = struct.unpack_from('<H', b, q)[0]; st, sl = h >> 6, h & 63; q += 2
            if sl == 63: sl = struct.unpack_from('<I', b, q)[0]; q += 4
            sb = b[q:q + sl]; q += sl
            if st == 26 and sb[0] & 2:
                c = struct.unpack_from('<H', sb, 3)[0]
                if c in users: users[c].add(sid)
            if st == 0: break
    assert users == {61: {78}, 65: {78}}, users

def movie_blob(P, name, newswf):
    for i, e in enumerate(P.exports):
        if P.clsname(e) == 'GFxMovieInfo' and e['name'] == name: break
    b = P.d[e['off']:e['off'] + e['size']]
    ni, _, ti, _, sz, ai = struct.unpack_from('<iiiiii', b, 4)
    assert P.names[ni] == 'RawData' and P.names[ti] == 'ArrayProperty'
    n = struct.unpack_from('<i', b, 28)[0]; assert sz == n + 4 and b[32:35] == b'GFX'
    old = b[32:32 + n]
    return old, b[:4] + struct.pack('<iiiiii', ni, 0, ti, 0, len(newswf) + 4, ai) + struct.pack('<i', len(newswf)) + newswf + b[32 + n:]

def main():
    pkg, mods, prev = sys.argv[1:4]
    P = Pkg(open(pkg, 'rb').read())
    os.makedirs(prev, exist_ok=True)
    for sub in ('Texture2D', 'GFxMovieInfo'): os.makedirs(os.path.join(mods, 'AliceGameUI', sub), exist_ok=True)
    svg = build_svg()
    sp = os.path.join(prev, 'deckpad.svg'); open(sp, 'w').write(svg)
    pp = os.path.join(prev, 'deckpad_raw.png')
    subprocess.run(['rsvg-convert', '-w', '512', '-h', '512', '-o', pp, sp], check=True)
    w, h, px = read_png(pp); assert (w, h) == (512, 512)
    # black ink, coverage in alpha (as the original); unpremultiply is moot for pure black
    out = [(0, 0, 0, px[i + 3]) for i in range(0, len(px), 4)]
    t = load(P, 'configuration_I3E'); assert (t['w'], t['h'], t['fmt']) == (512, 512, 'PF_DXT5')
    print('ok configuration_I3E deck drawing, mips', write_tex(P, t, out, mods, prev, 'configuration_I3E', 'configuration'))
    paths = callout_paths()
    lines = [pts for _, pts in paths.values()]
    dots = [(dot, 3.1) for dot, _ in paths.values()]
    old, _ = movie_blob(P, 'configuration', b'')
    check_use(old)
    newswf = patch_swf(old, {61: empty_shape(61), 65: shape_tag(65, lines, dots)})
    _, blob = movie_blob(P, 'configuration', newswf)
    open(os.path.join(mods, 'AliceGameUI', 'GFxMovieInfo', 'configuration.configuration.bin'), 'wb').write(blob)
    open(os.path.join(prev, 'configuration.swf'), 'wb').write(newswf)
    print('ok configuration movie: shape 65 callouts (%d), shape 61 emptied, swf %d -> %d bytes' % (len(lines), len(old), len(newswf)))
    # page preview: the drawing on paper, white callouts on the dark page, label boxes where the text sits
    pv = ['<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="1100" height="520" '
          'viewBox="-290 -20 1100 520"><rect x="-290" y="-20" width="1100" height="520" fill="#2a2522"/>',
          '<rect x="0" y="0" width="504" height="474" fill="#d9cfbf"/>',
          '<image x="0" y="0" width="504" height="474" preserveAspectRatio="none" xlink:href="%s"/>' % os.path.abspath(
              os.path.join(prev, 'configuration_I3E.png'))]
    names = {'L2': 'Lock On', 'L1': 'Shrink (hold)', 'LS': 'Movement', 'DPAD': 'Toggle range weapon', 'R2': 'Fire range weapon',
             'R1': 'Dodge', 'Y': 'Hobby horse', 'B': 'Clockbomb', 'A': 'Jump', 'X': 'Vorpal blade', 'RS': 'Camera'}
    for k, (dot, pts) in paths.items():
        pv.append('<path d="%s" fill="none" stroke="#fff" stroke-width="1.5"/>' % d_of(pts))
        pv.append('<circle cx="%.1f" cy="%.1f" r="3.1" fill="#fff"/>' % dot)
        left = dot[0] < 250
        pv.append('<text x="%.1f" y="%.1f" fill="#fff" font-family="DejaVu Sans" font-size="15" text-anchor="%s">%s</text>'
                  % (dot[0] - 12 if left else dot[0] + 12, dot[1] + 5, 'end' if left else 'start', names[k]))
    pv.append('</svg>')
    vp = os.path.join(prev, 'page_preview.svg'); open(vp, 'w').write(''.join(pv))
    subprocess.run(['rsvg-convert', '-o', os.path.join(prev, 'page_preview.png'), vp], check=True)

def preview(out):
    """The drawing alone on the page (no game files needed): out/deckpad.svg, out/page_preview.png."""
    os.makedirs(out, exist_ok=True)
    sp = os.path.join(out, 'deckpad.svg'); open(sp, 'w').write(build_svg())
    pp = os.path.join(out, 'deckpad_preview_raw.png')
    subprocess.run(['rsvg-convert', '-w', '504', '-h', '474', '-o', pp, sp], check=True)
    paths = callout_paths()
    pv = ['<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="1100" height="520" '
          'viewBox="-290 -20 1100 520"><rect x="-290" y="-20" width="1100" height="520" fill="#2a2522"/>',
          '<rect x="0" y="0" width="504" height="474" fill="#d9cfbf"/>',
          '<image x="0" y="0" width="504" height="474" xlink:href="%s"/>' % os.path.abspath(pp)]
    names = {'L2': 'Lock On', 'L1': 'Shrink (hold)', 'LS': 'Movement', 'DPAD': 'Toggle range weapon', 'R2': 'Fire range weapon',
             'R1': 'Dodge', 'Y': 'Hobby horse', 'B': 'Clockbomb', 'A': 'Jump', 'X': 'Vorpal blade', 'RS': 'Camera'}
    for k, (dot, pts) in paths.items():
        pv.append('<path d="%s" fill="none" stroke="#fff" stroke-width="1.5"/>' % d_of(pts))
        pv.append('<circle cx="%.1f" cy="%.1f" r="3.1" fill="#fff"/>' % dot)
        left = dot[0] < 250
        pv.append('<text x="%.1f" y="%.1f" fill="#fff" font-family="DejaVu Sans" font-size="15" text-anchor="%s">%s</text>'
                  % (dot[0] - 12 if left else dot[0] + 12, dot[1] + 5, 'end' if left else 'start', names[k]))
    pv.append('</svg>')
    vp = os.path.join(out, 'page_preview.svg'); open(vp, 'w').write(''.join(pv))
    subprocess.run(['rsvg-convert', '-o', os.path.join(out, 'page_preview.png'), vp], check=True)

if __name__ == '__main__':
    if sys.argv[1:2] == ['--preview']: preview(sys.argv[2])
    else: main()
