"""ReDecked title nameplate: a Steam Deck silhouette in Deck black with a thin silver rim, a stick ring in each grip,
small thorn points on the grips' outer edges (after the title logo's barbed serifs, kept away from its centre knife),
and "ReDecked" in the title screen's own font (Arno Pro Bold, read from the player's AliceFonts.upk) in silver.

usage: python3 deckplate.py <AliceFonts.upk> <out.png> [--preview-bg <image> --preview-out <png>]
Writes a 1024x256 RGBA PNG (the plate centred in it), the size the mod's TitleMark.cpp expects.
"""
import os, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wordmark as wm

# Plate geometry in a 1000 x 180 box (the grips are the full height, the body between them a little lower)
W, H = 1000, 180
R = 90            # grip radius
BT, BB = 20, 160  # body top / bottom

def outline(inset=0.0):
    r = R - inset
    t, b = BT + inset, BB - inset
    lx, rx = R, W - R
    import math
    # where the body edge meets the grip circle
    dy = (H / 2) - t
    dx = math.sqrt(max(r * r - dy * dy, 0.0))
    return ('M{a:.1f} {t:.1f} L{c:.1f} {t:.1f} A{r:.1f} {r:.1f} 0 1 1 {c:.1f} {b:.1f} L{a:.1f} {b:.1f} '
            'A{r:.1f} {r:.1f} 0 1 1 {a:.1f} {t:.1f} Z').format(a=lx + dx, c=rx - dx, t=t, b=b, r=r)

def thorns():
    # three small points on each grip's outer edge: straight out, and up/down at 40 degrees
    import math
    out = []
    for side, cx in ((-1, R), (1, W - R)):
        for ang, length in ((0, 38), (38, 30), (-38, 30)):
            a = math.radians(ang)
            ux, uy = side * math.cos(a), -math.sin(a)
            px, py = -uy, ux  # perpendicular
            bx, by = cx + ux * (R - 6), H / 2 + uy * (R - 6)
            half = 11 if ang == 0 else 8
            tip = (cx + ux * (R + length), H / 2 + uy * (R + length))
            out.append('M{:.1f} {:.1f} L{:.1f} {:.1f} L{:.1f} {:.1f} Z'.format(
                bx + px * half, by + py * half, tip[0], tip[1], bx - px * half, by - py * half))
    return ' '.join(out)

def ring(cx):
    cy = H / 2
    return ('<circle cx="{0}" cy="{1}" r="30" fill="none" stroke="url(#silver)" stroke-width="5"/>'
            '<circle cx="{0}" cy="{1}" r="19" fill="#111113" stroke="#3a3a3e" stroke-width="2"/>'
            '<path d="M{0} {2} L{3} {1} L{0} {4} L{5} {1} Z" fill="url(#silver)" opacity="0.85"/>').format(
        cx, cy, cy - 9, cx + 4, cy + 9, cx - 4)

def word_paths(upk):
    d = open(upk, 'rb').read()
    cands = [(b, fl, nm) for b, fl, nm in wm.fonts(d) if nm == 'Arno Pro' and fl == 0x85]
    F = max((wm.parse(d, b) for b, _, _ in cands), key=lambda f: len(f['glyphs']))
    idx = {c: i for i, c in enumerate(F['codes'])}
    x, prev, parts = 0, None, []
    for ch in 'ReDecked':
        c = ord(ch)
        if prev is not None: x += F['kern'].get((prev, c), 0)
        parts.append('<path transform="translate(%d 0)" d="%s"/>' % (x, F['glyphs'][idx[c]]))
        x += F['adv'][idx[c]]; prev = c
    return ''.join(parts), x, F['asc'] or 16000

def svg(upk):
    paths, adv, asc = word_paths(upk)
    # the word: cap height ~ 0.7 asc; fit it to ~92 px tall between the rings
    cap = asc * 0.72
    s = 92.0 / cap
    tw = adv * s
    tx, ty = (W - tw) / 2, H / 2 + cap * s / 2 - 2
    word = '<g transform="translate({:.2f} {:.2f}) scale({:.5f})">{}</g>'.format(tx, ty, s, paths)
    pad = 40
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="{vx} {vy} {vw} {vh}">'
            '<defs>'
            '<linearGradient id="silver" x1="0" y1="0" x2="0" y2="1">'
            '<stop offset="0" stop-color="#f6f4f0"/><stop offset="0.45" stop-color="#cfccc6"/>'
            '<stop offset="0.55" stop-color="#a9a6a0"/><stop offset="1" stop-color="#e6e3de"/></linearGradient>'
            '<linearGradient id="body" x1="0" y1="0" x2="0" y2="1">'
            '<stop offset="0" stop-color="#151517"/><stop offset="1" stop-color="#060607"/></linearGradient>'
            '<filter id="soft" x="-20%" y="-40%" width="140%" height="180%"><feGaussianBlur stdDeviation="6"/></filter>'
            '</defs>'
            # drop shadow under everything
            '<g opacity="0.65" filter="url(#soft)" transform="translate(0 6)"><path d="{o}" fill="#000"/><path d="{th}" fill="#000"/></g>'
            # thorns (silver) behind the body
            '<path d="{th}" fill="url(#silver)" stroke="#2b2b2e" stroke-width="2"/>'
            # body: Deck black, silver rim, dark inner line
            '<path d="{o}" fill="url(#body)" stroke="url(#silver)" stroke-width="7"/>'
            '<path d="{i}" fill="none" stroke="#2e2e32" stroke-width="2.5"/>'
            '{r1}{r2}'
            # the word: shadow, dark edge, silver face
            '<g fill="#000" opacity="0.8" transform="translate(2 4)">{w}</g>'
            '<g fill="url(#silver)" stroke="#1a1a1c" stroke-width="{sw:.0f}" paint-order="stroke">{w}</g>'
            '</svg>').format(vx=-pad, vy=-(W + 2 * pad) / 4 / 2 + H / 2, vw=W + 2 * pad, vh=(W + 2 * pad) / 4,
                             o=outline(), i=outline(12), th=thorns(), r1=ring(R), r2=ring(W - R),
                             w=word, sw=2.5 / s)

def main():
    upk, out = sys.argv[1], sys.argv[2]
    with tempfile.NamedTemporaryFile('w', suffix='.svg', delete=False) as t:
        t.write(svg(upk))
    try:
        subprocess.run(['rsvg-convert', '-w', '1024', '-h', '256', '-o', out, t.name], check=True)
    finally:
        os.unlink(t.name)
    print('ok', out)

if __name__ == '__main__':
    main()
