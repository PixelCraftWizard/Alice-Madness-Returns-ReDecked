"""ReDecked wordmark in the title screen's own font (the game's $TitleFont = Arno Pro, embedded in its font library).

Reads the DefineFont3 glyph outlines from the user's own AliceGame/CookedPC/GFx/AliceFonts.upk (nothing from the font
is shipped), lays out a word with the font's advances and kerning, and writes an SVG; rsvg-convert turns it into a PNG.

usage: python3 wordmark.py <AliceFonts.upk> <out.png> [--text ReDecked] [--bold] [--height 160] [--color #RRGGBB]
       [--shadow #RRGGBB | --no-shadow] [--size 512x128]
--size pads the word into an exact canvas (the mod needs power-of-two textures; it tints a white, shadowless one).
"""
import argparse, os, struct, subprocess, sys, tempfile

class Bits:
    def __init__(s, b, p): s.b, s.p = b, p * 8
    def u(s, n):
        v = 0
        for _ in range(n):
            v = (v << 1) | ((s.b[s.p >> 3] >> (7 - (s.p & 7))) & 1); s.p += 1
        return v
    def s_(s, n):
        v = s.u(n)
        return v - (1 << n) if n and v & (1 << (n - 1)) else v
    def align(s): s.p = (s.p + 7) & ~7
    def byte(s): return s.p >> 3

def fonts(d):
    out, i = [], 0
    while True:
        i = d.find(b'Arno Pro', i)
        if i < 0: return out
        nl = d[i - 1]
        h = struct.unpack_from('<H', d, i - 11)[0]
        if h >> 6 == 75 and (h & 63) == 63:
            out.append((i - 5, d[i - 3], d[i:i + nl - 1].decode()))
        i += 1

def parse(d, body):
    fl = d[body + 2]; nl = d[body + 4]; p = body + 5 + nl
    n = struct.unpack_from('<H', d, p)[0]; p += 2
    wide = fl & 0x08
    offs = struct.unpack_from('<%d%s' % (n + 1, 'I' if wide else 'H'), d, p)
    tbl = p; p += (n + 1) * (4 if wide else 2)
    glyphs = []
    for g in range(n):
        glyphs.append(shape(d, tbl + offs[g], tbl + offs[g + 1] if g + 1 < n else tbl + offs[n]))
    p = tbl + offs[n]
    codes = struct.unpack_from('<%dH' % n, d, p) if fl & 0x04 else tuple(d[p:p + n]); p += n * (2 if fl & 0x04 else 1)
    adv, kern = [0] * n, {}
    if fl & 0x80:
        asc, desc, lead = struct.unpack_from('<hhh', d, p); p += 6
        adv = list(struct.unpack_from('<%dh' % n, d, p)); p += 2 * n
        br = Bits(d, p)
        for _ in range(n):
            nb = br.u(5); [br.s_(nb) for _ in range(4)]; br.align()
        p = br.byte()
        kc = struct.unpack_from('<H', d, p)[0]; p += 2
        for _ in range(kc):
            if fl & 0x04: a, b = struct.unpack_from('<HH', d, p); p += 4
            else: a, b = d[p], d[p + 1]; p += 2
            kern[(a, b)] = struct.unpack_from('<h', d, p)[0]; p += 2
    else:
        asc = desc = 0
    return dict(glyphs=glyphs, codes=codes, adv=adv, kern=kern, asc=asc, desc=desc)

def shape(d, p, end):
    b = Bits(d, p); nf, nl = b.u(4), b.u(4)
    x = y = 0; path = []
    while True:
        if b.u(1) == 0:
            f = b.u(5)
            if f == 0: break
            if f & 1:
                n = b.u(5); x, y = b.s_(n), b.s_(n); path.append('M%d %d' % (x, y))
            if f & 2: b.u(nf)
            if f & 4: b.u(nf)
            if f & 8: b.u(nl)
            if f & 16: raise ValueError('new styles in a glyph')
        elif b.u(1):
            n = b.u(4) + 2
            if b.u(1): x += b.s_(n); y += b.s_(n)
            elif b.u(1): y += b.s_(n)
            else: x += b.s_(n)
            path.append('L%d %d' % (x, y))
        else:
            n = b.u(4) + 2
            cx, cy = x + b.s_(n), y + b.s_(n); x, y = cx + b.s_(n), cy + b.s_(n)
            path.append('Q%d %d %d %d' % (cx, cy, x, y))
    return ' '.join(path)

def main():
    a = argparse.ArgumentParser()
    a.add_argument('upk'); a.add_argument('out')
    a.add_argument('--text', default='ReDecked'); a.add_argument('--bold', action='store_true')
    a.add_argument('--height', type=int, default=160); a.add_argument('--color', default='#f4e8d2')
    a.add_argument('--shadow', default='#000000'); a.add_argument('--svg-only', action='store_true')
    a.add_argument('--no-shadow', action='store_true'); a.add_argument('--size', default='')
    o = a.parse_args()
    d = open(o.upk, 'rb').read()
    want = 0x85 if o.bold else 0x84
    cands = [(b, fl, nm) for b, fl, nm in fonts(d) if nm == 'Arno Pro' and fl == want]
    if not cands: sys.exit('Arno Pro not found in ' + o.upk)
    F = max((parse(d, b) for b, _, _ in cands), key=lambda f: len(f['glyphs']))
    idx = {c: i for i, c in enumerate(F['codes'])}
    x, parts = 0, []
    prev = None
    for ch in o.text:
        c = ord(ch)
        if c not in idx: sys.exit('glyph %r missing' % ch)
        if prev is not None: x += F['kern'].get((prev, c), 0)
        parts.append('<path transform="translate(%d 0)" d="%s"/>' % (x, F['glyphs'][idx[c]]))
        x += F['adv'][idx[c]]; prev = c
    asc, desc = F['asc'] or 20480 * 0.8, F['desc'] or 20480 * 0.25
    pad = int(asc * 0.12)
    W, H = x + 2 * pad, int(asc + desc) + 2 * pad
    sh = int(asc * 0.035)
    g = ''.join(parts)
    X0, Y0 = -pad, -int(asc) - pad
    size = None
    if o.size:
        sw, shh = (int(v) for v in o.size.lower().split('x'))
        size = (sw, shh)
        # grow the box to the canvas aspect, word centred
        if W * shh > H * sw: nh = W * shh // sw; Y0 -= (nh - H) // 2; H = nh
        else: nw = H * sw // shh; X0 -= (nw - W) // 2; W = nw
    shadow = '' if o.no_shadow else '<g fill="%s" fill-opacity="0.55" transform="translate(%d %d)">%s</g>' % (o.shadow, sh, sh, g)
    svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="%d %d %d %d">%s<g fill="%s">%s</g></svg>'
           % (X0, Y0, W, H, shadow, o.color, g))
    if o.svg_only:
        open(o.out, 'w').write(svg); return
    with tempfile.NamedTemporaryFile('w', suffix='.svg', delete=False) as t:
        t.write(svg)
    try:
        dims = ['-w', str(size[0]), '-h', str(size[1])] if size else ['-h', str(o.height)]
        subprocess.run(['rsvg-convert'] + dims + ['-o', o.out, t.name], check=True)
    finally:
        os.unlink(t.name)
    print('ok %s: %r in Arno Pro%s, %d glyph font' % (o.out, o.text, ' Bold' if o.bold else '', len(F['glyphs'])))

if __name__ == '__main__':
    main()
