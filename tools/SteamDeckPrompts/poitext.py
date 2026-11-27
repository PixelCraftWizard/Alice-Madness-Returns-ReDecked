"""Steam Deck label for the HUD's green "look at this" (point of interest) hint: LT -> L2.

The Xbox POI icon (HUD sprite icon_xbox_poi) is an eye picture plus static text "LT" (DefineText 162) set in an
embedded two-glyph subset of the Requiem font (DefineFont3 142: L and T only). There is no "2" to point at, so the
font's T is replaced by the "2" outline taken from the HUD's full Mrs Eaves font (DefineFont3 76), scaled to Requiem's
cap height. Glyph order and the text stay as they are. Only for the Steam Deck prompt set: swfpatch.py calls this
while writing HUD.HUD.bin into mods/SteamDeckPrompts, which MadnessPatch loads only with UsePS3ControllerIcons = 3.
"""
import struct

FONT, TEXT, DONOR = 142, 162, 76

class R:  # bit reader
    def __init__(s, d, p): s.d, s.p = d, p * 8
    def u(s, n):
        v = 0
        for _ in range(n): v = v << 1 | (s.d[s.p >> 3] >> (7 - (s.p & 7)) & 1); s.p += 1
        return v
    def s(s, n):
        v = s.u(n); return v - (1 << n) if n and v >> (n - 1) else v
    def align(s): s.p = (s.p + 7) & ~7

class W:  # bit writer
    def __init__(s): s.b = bytearray(); s.n = 0
    def u(s, n, v):
        for i in range(n - 1, -1, -1):
            if s.n % 8 == 0: s.b.append(0)
            s.b[-1] |= (v >> i & 1) << (7 - s.n % 8); s.n += 1
    def s(s, n, v): s.u(n, v & ((1 << n) - 1))
    def align(s): s.n = (s.n + 7) & ~7
    def bytes(s): return bytes(s.b)

def nb(*vs): return max([1] + [v.bit_length() + 1 if v >= 0 else (~v).bit_length() + 1 for v in vs])

def read_rect(r):
    n = r.u(5); v = [r.s(n) for _ in range(4)]; r.align(); return v

def write_rect(w, v):
    n = nb(*v); w.u(5, n); [w.s(n, x) for x in v]; w.align()

def swf_tags(d, start):
    p = start
    while p + 2 <= len(d):
        h = struct.unpack_from('<H', d, p)[0]; t, l = h >> 6, h & 63; hl = 2
        if l == 63: l = struct.unpack_from('<I', d, p + 2)[0]; hl = 6
        yield t, p, hl, l; p += hl + l
        if t == 0: return

def tag(t, body): return struct.pack('<HI', t << 6 | 63, len(body)) + body

# ---- DefineFont3 -----------------------------------------------------------------------------------------------
def parse_font(b):
    fid, fl, lang, nl = struct.unpack_from('<HBBB', b, 0); name = b[5:5 + nl]; q = 5 + nl
    n = struct.unpack_from('<H', b, q)[0]; q += 2; base = q
    wide = fl & 8; sz = 4 if wide else 2; fmt = '<I' if wide else '<H'
    offs = [struct.unpack_from(fmt, b, q + sz * i)[0] for i in range(n)]
    cto = struct.unpack_from(fmt, b, q + sz * n)[0]
    ends = offs[1:] + [cto]
    shapes = [b[base + offs[i]:base + ends[i]] for i in range(n)]
    q = base + cto; codes = [struct.unpack_from('<H', b, q + 2 * i)[0] for i in range(n)]; q += 2 * n
    f = dict(id=fid, flags=fl, lang=lang, name=name, shapes=shapes, codes=codes, layout=None)
    if fl & 0x80:
        asc, desc, lead = struct.unpack_from('<hhh', b, q); q += 6
        adv = [struct.unpack_from('<h', b, q + 2 * i)[0] for i in range(n)]; q += 2 * n
        r = R(b, q); bounds = [read_rect(r) for _ in range(n)]; q = r.p >> 3
        kc = struct.unpack_from('<H', b, q)[0]; q += 2
        kern = b[q:q + 6 * kc]; q += len(kern)  # DefineFont3 codes are always 16-bit
        f['layout'] = dict(asc=asc, desc=desc, lead=lead, adv=adv, bounds=bounds, kc=kc, kern=kern)
    f['tail'] = b[q:]  # Scaleform extra data after the font (kept as is; glyph order is never changed)
    return f

def build_font(f):
    n = len(f['shapes']); wide = 1  # always wide offsets: lengths may grow
    out = bytearray(struct.pack('<HBBB', f['id'], f['flags'] | 8, f['lang'], len(f['name'])) + f['name'])
    out += struct.pack('<H', n)
    off = 4 * (n + 1); offs = []
    for s in f['shapes']: offs.append(off); off += len(s)
    out += b''.join(struct.pack('<I', o) for o in offs) + struct.pack('<I', off)
    out += b''.join(f['shapes']) + b''.join(struct.pack('<H', c) for c in f['codes'])
    L = f['layout']
    if L:
        out += struct.pack('<hhh', L['asc'], L['desc'], L['lead']) + b''.join(struct.pack('<h', a) for a in L['adv'])
        w = W(); [write_rect(w, r) for r in L['bounds']]; out += w.bytes()
        assert L['kc'] == 0, 'kerning pairs would need re-indexing'
        out += struct.pack('<H', 0)
    return bytes(out) + f['tail']

# ---- glyph SHAPE (no styles: 1-bit fill, 0-bit line) ------------------------------------------------------------
def read_glyph(b):
    """-> list of records: ('move', x, y) / ('line', dx, dy) / ('curve', cx, cy, ax, ay); start (fill0/fill1) flags kept."""
    r = R(b, 0); fb, lb = r.u(4), r.u(4); recs = []
    while True:
        if r.u(1) == 0:  # style change / end
            fl = r.u(5)
            if fl == 0: break
            rec = ['style', None, None, None, None]
            if fl & 1: n = r.u(5); rec[1] = (r.s(n), r.s(n))
            if fl & 2: rec[2] = r.u(fb)
            if fl & 4: rec[3] = r.u(fb)
            if fl & 8: rec[4] = r.u(lb)
            assert not fl & 16, 'new styles in a glyph'
            recs.append(rec)
        elif r.u(1):  # straight
            n = r.u(4) + 2
            if r.u(1): recs.append(['line', r.s(n), r.s(n)])
            elif r.u(1): recs.append(['line', 0, r.s(n)])
            else: recs.append(['line', r.s(n), 0])
        else:
            n = r.u(4) + 2; recs.append(['curve', r.s(n), r.s(n), r.s(n), r.s(n)])
    return fb, lb, recs

def write_glyph(fb, lb, recs):
    w = W(); w.u(4, fb); w.u(4, lb)
    for rec in recs:
        if rec[0] == 'style':
            fl = (1 if rec[1] else 0) | (2 if rec[2] is not None else 0) | (4 if rec[3] is not None else 0) | (8 if rec[4] is not None else 0)
            w.u(1, 0); w.u(5, fl)
            if rec[1]: n = nb(*rec[1]); w.u(5, n); w.s(n, rec[1][0]); w.s(n, rec[1][1])
            if rec[2] is not None: w.u(fb, rec[2])
            if rec[3] is not None: w.u(fb, rec[3])
            if rec[4] is not None: w.u(lb, rec[4])
        elif rec[0] == 'line':
            dx, dy = rec[1], rec[2]; n = max(2, nb(dx, dy)); w.u(1, 1); w.u(1, 1); w.u(4, n - 2)
            w.u(1, 1); w.s(n, dx); w.s(n, dy)
        else:
            n = max(2, nb(*rec[1:])); w.u(1, 1); w.u(1, 0); w.u(4, n - 2); [w.s(n, v) for v in rec[1:]]
    w.u(1, 0); w.u(5, 0); w.align()
    return w.bytes()

def glyph_box(recs):
    xs, ys = [], []; x = y = 0
    for rec in recs:
        if rec[0] == 'style':
            if rec[1]: x, y = rec[1]; xs.append(x); ys.append(y)
        elif rec[0] == 'line': x += rec[1]; y += rec[2]; xs.append(x); ys.append(y)
        else:
            xs.append(x + rec[1]); ys.append(y + rec[2]); x += rec[1] + rec[3]; y += rec[2] + rec[4]; xs.append(x); ys.append(y)
    return [min(xs), max(xs), min(ys), max(ys)]

def scale_glyph(recs, k):
    """Scales absolute positions, so rounding never accumulates (deltas are re-derived from scaled points)."""
    out = []; x = y = 0; X = Y = 0
    for rec in recs:
        if rec[0] == 'style':
            rec = list(rec)
            if rec[1]: x, y = rec[1]; X, Y = round(x * k), round(y * k); rec[1] = (X, Y)
            out.append(rec)
        elif rec[0] == 'line':
            x += rec[1]; y += rec[2]; nx, ny = round(x * k), round(y * k); out.append(['line', nx - X, ny - Y]); X, Y = nx, ny
        else:
            cx, cy = x + rec[1], y + rec[2]; x, y = cx + rec[3], cy + rec[4]
            ncx, ncy, nx, ny = round(cx * k), round(cy * k), round(x * k), round(y * k)
            out.append(['curve', ncx - X, ncy - Y, nx - ncx, ny - ncy]); X, Y = nx, ny
    return out

# ---- DefineText (tag 11) --------------------------------------------------------------------------------------
def retext(b, mapping, advances):
    """Rewrites glyph indices/advances of a single-record DefineText. mapping: old index -> new index."""
    r = R(b, 2); read_rect(r)
    if r.u(1): n = r.u(5); r.u(2 * n)
    if r.u(1): n = r.u(5); r.u(2 * n)
    n = r.u(5); r.u(2 * n); r.align()
    q = r.p >> 3; gb, ab = b[q], b[q + 1]; head = bytearray(b[:q]); q += 2
    out = bytearray(); ngb = 1; nab = ab
    while b[q]:
        fl = b[q]; s = q + 1 + (2 if fl & 8 else 0) + (3 if fl & 4 else 0) + (2 if fl & 1 else 0) + (2 if fl & 2 else 0) + (2 if fl & 8 else 0)
        out += b[q:s]; cnt = b[s]; out.append(cnt)
        rr = R(b, s + 1); gl = [(rr.u(gb), rr.u(ab)) for _ in range(cnt)]; rr.align(); q = rr.p >> 3
        w = W()
        for i, (g, a) in enumerate(gl): w.u(ngb, mapping[g]); w.u(nab, advances.get(i, a))
        out += w.bytes()
    return bytes(head) + bytes([ngb, nab]) + bytes(out) + b'\0'

def text_fonts(b):
    r = R(b, 2); read_rect(r)
    if r.u(1): n = r.u(5); r.u(2 * n)
    if r.u(1): n = r.u(5); r.u(2 * n)
    n = r.u(5); r.u(2 * n); r.align()
    q = r.p >> 3; gb, ab = b[q], b[q + 1]; q += 2; fonts = set()
    while b[q]:
        fl = b[q]
        if fl & 8: fonts.add(struct.unpack_from('<H', b, q + 1)[0])
        s = q + 1 + (2 if fl & 8 else 0) + (3 if fl & 4 else 0) + (2 if fl & 1 else 0) + (2 if fl & 2 else 0) + (2 if fl & 8 else 0)
        q = s + 1 + (b[s] * (gb + ab) + 7) // 8
    return fonts

def relabel(swf):
    start = 8 + (5 + 4 * (swf[8] >> 3) + 7) // 8 + 4
    fonts, texts = {}, {}
    for t, p, hl, l in swf_tags(swf, start):
        body = swf[p + hl:p + hl + l]; cid = struct.unpack_from('<H', body)[0] if l >= 2 else None
        if t == 75 and cid in (FONT, DONOR): fonts[cid] = parse_font(body)
        if t == 11: texts[cid] = body
    req, don = fonts[FONT], fonts[DONOR]
    assert [chr(c) for c in req['codes']] == ['L', 'T'], req['codes']
    # every static text using font 142 must be the POI label, or the swap would show up elsewhere
    users = {cid for cid, b in texts.items() if FONT in text_fonts(b)}
    assert users == {TEXT}, ('font %d also used by texts' % FONT, users)
    L_i, d2 = 0, don['codes'].index(ord('2'))
    Lb = glyph_box(read_glyph(req['shapes'][L_i])[2])
    fb, lb, recs = read_glyph(don['shapes'][d2]); Db = glyph_box(recs)
    k = (Lb[3] - Lb[2]) / (Db[3] - Db[2])  # the 2 as tall as Requiem's L
    scaled = scale_glyph(recs, k); two = write_glyph(fb, lb, scaled)
    ab = [round(v) for v in glyph_box(scaled)]
    # same glyph order (L, then the 2 where T was), so the text's glyph indices stay valid and the text is untouched
    assert req['layout'] is None, 'layout tables would need the new advance/bounds'
    newfont = build_font(dict(req, shapes=[req['shapes'][L_i], two], codes=[ord('L'), ord('2')]))
    out = bytearray(swf[:start]); done = set()
    for t, p, hl, l in swf_tags(swf, start):
        body = swf[p + hl:p + hl + l]; cid = struct.unpack_from('<H', body)[0] if l >= 2 else None
        if t == 75 and cid == FONT: out += tag(75, newfont); done.add('font')
        else: out += swf[p:p + hl + l]
    assert 'font' in done, done
    struct.pack_into('<I', out, 4, len(out))
    print('  poi label: LT -> L2 (Requiem 2 from Mrs Eaves, scale %.3f)' % k)
    return bytes(out)
