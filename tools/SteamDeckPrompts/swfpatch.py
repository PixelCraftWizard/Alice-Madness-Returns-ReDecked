"""Gives the Xbox Start prompt its own texture in the HUD and uiShare movies; PS3 look-at hint L1 -> L2.

The movies draw Start as a mirror of the Back texture, so Back and Start can't carry different Steam Deck glyphs
(View vs Menu). This repoints every mirrored/rotated Back shape at the PS3 START texture of the same movie (unused
while the Xbox frames are shown; deckart.py paints the Menu button there) and rewrites its bitmap matrix in place,
keeping every bit-field width, so no lengths change. These movies are loaded with every icon set: the PS3 START
texture holds the PS3 START, the Xbox Start (mirrored Back) or the Steam Deck Menu pill, rewritten live on the GPU by
AliceMod for the set in use (livepack.py builds the pixels).

The PS3 look-at (point of interest) hint, HUD sprite icon_ps3_poi, is an edit text "<b>L1</b>": on a PC the look
button is the left trigger, L2 on a PlayStation pad. Same length, so nothing moves. The Steam Deck set shows this
hint too (AliceMod points _root.hintIconNameArr.xbox.POIICON at icon_ps3_poi), so the Deck says L2 and Xbox keeps LT.
Output: GFxMovieInfo .bin exports for the loose-file loader.

usage: python3 swfpatch.py <AliceGame.u decompressed (unupk2.py)> <out mods folder>
"""
import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from upkparse import Pkg
from deckart import MENU_OFFSET as M

# movie: {shape id: (old bitmap, new bitmap, (scale x, scale y) in twips per image px, (tx, ty) in px)}
# Menu pill sits in the START texture's logical [M..M+53]x[M..M+42], as the Back pill sits at [0..53]x[0..42] in its image.
S = 11.2 / 17.9  # uiShare_IE8 is a smaller copy of the pill: glyph size there vs in uiShare_I5D (deckart.py output)
PATCH = {
    'HUD': {166: ('HUD_I3E', 'HUD_I3B', (20, 20), (-M, -21 - M)),   # icon_xbox_start
            63: ('HUD_I3E', 'HUD_I3B', (20, 20), (-M, -M))},     # 180-degree copy (right-pointing)
    'uiShare': {105: ('uiShare_I5D', 'uiShare_I6B', (20, 20), (-M, -21 - M)),  # icon_xbox_start
                # 180-degree copy of IE8: put the Menu pill centre (26.9, 21.0) where IE8's pill centre lands
                240: ('uiShare_IE8', 'uiShare_I6B', (20 * S, 20 * S),
                      (53 - 31.5 * 19.984 / 20 - S * (26.9 + M), 42 - 32.0 * 19.984 / 20 - S * (21.0 + M)))},
}

class Bits:
    def __init__(s, d, p): s.d = d; s.p = p * 8
    def u(s, n):
        v = 0
        for _ in range(n): v = (v << 1) | ((s.d[s.p >> 3] >> (7 - (s.p & 7))) & 1); s.p += 1
        return v
    def sg(s, n):
        v = s.u(n); return v - (1 << n) if n and v >> (n - 1) else v
    def put(s, n, v):
        assert -(1 << (n - 1)) <= v < (1 << (n - 1)), ('value does not fit', n, v)
        v &= (1 << n) - 1
        for k in range(n - 1, -1, -1):
            byte, bit = s.p >> 3, 7 - (s.p & 7)
            s.d[byte] = (s.d[byte] & ~(1 << bit)) | (((v >> k) & 1) << bit); s.p += 1
    def align(s): s.p = (s.p + 7) // 8 * 8

def rect(b): n = b.u(5); [b.sg(n) for _ in range(4)]; b.align()

def tags(d, start):
    nb = d[start + 8] >> 3; p = start + 8 + (5 + 4 * nb + 7) // 8 + 4
    while True:
        h = struct.unpack_from('<H', d, p)[0]; p += 2; t, l = h >> 6, h & 63
        if l == 63: l = struct.unpack_from('<I', d, p)[0]; p += 4
        yield t, p, l; p += l
        if t == 0: return

def patch_movie(blob, swf, shapes):
    imgs = {}
    for t, p, l in tags(blob, swf):
        if t == 1009:
            cid = struct.unpack_from('<I', blob, p)[0]; nl = blob[p + 10]; q = p + 11 + nl; fl = blob[q]
            imgs[blob[q + 1:q + 1 + fl].decode().rsplit('.', 1)[0]] = cid
    done = set()
    for t, p, l in tags(blob, swf):
        if t not in (2, 22, 32): continue
        sid = struct.unpack_from('<H', blob, p)[0]
        if sid not in shapes: continue
        old, new, (sx, sy), (tx, ty) = shapes[sid]
        b = Bits(blob, p + 2); rect(b)
        n = b.u(8)
        if n == 0xff: n = b.u(16)
        for _ in range(n):
            ft = b.u(8)
            if ft == 0: b.u(24 if t < 32 else 32); continue
            assert ft in (0x40, 0x41, 0x42, 0x43), ('fill type', sid, ft)
            q = b.p >> 3; bid = struct.unpack_from('<H', blob, q)[0]; b.p += 16
            if bid != imgs[old]:  # some other bitmap fill: skip its matrix
                if b.u(1): k = b.u(5); b.u(2 * k)
                if b.u(1): k = b.u(5); b.u(2 * k)
                k = b.u(5); b.u(2 * k); b.align(); continue
            struct.pack_into('<H', blob, q, imgs[new])
            assert b.u(1) == 1, 'no scale'; ns = b.u(5); b.put(ns, round(sx * 65536)); b.put(ns, round(sy * 65536))
            assert b.u(1) == 0, 'rotation'
            nt = b.u(5); b.put(nt, round(tx * 20)); b.put(nt, round(ty * 20)); b.align()
            done.add(sid); print('  shape', sid, old, '->', new, 'scale', (sx / 20, sy / 20), 'move', (tx, ty))
            break
    assert done == set(shapes), ('shapes not found', set(shapes) - done)

def main():
    pkg, mods = sys.argv[1:3]
    P = Pkg(open(pkg, 'rb').read())
    os.makedirs(os.path.join(mods, 'AliceGameUI', 'GFxMovieInfo'), exist_ok=True)
    for i, e in enumerate(P.exports):
        if P.clsname(e) != 'GFxMovieInfo' or e['name'] not in PATCH: continue
        assert P.path(i + 1) == f'AliceGameUI.{e["name"]}.{e["name"]}'
        blob = bytearray(P.d[e['off']:e['off'] + e['size']])
        swf = blob.find(b'GFX'); n = struct.unpack_from('<I', blob, swf + 4)[0]
        assert swf > 0 and struct.unpack_from('<I', blob, swf - 4)[0] == n <= len(blob) - swf  # RawData array
        print(e['name'], 'swf at +%d' % swf)
        patch_movie(blob, swf, PATCH[e['name']])
        assert len(blob) == e['size']
        if e['name'] == 'HUD':  # PS3 look-at hint: L1 -> L2
            old = b'<b>L1</b></font></p>'
            assert blob.count(old) == 1, 'PS3 look-at label'
            blob = blob.replace(old, b'<b>L2</b></font></p>')
        open(os.path.join(mods, 'AliceGameUI', 'GFxMovieInfo', f'{e["name"]}.{e["name"]}.bin'), 'wb').write(blob)

if __name__ == '__main__':
    main()
