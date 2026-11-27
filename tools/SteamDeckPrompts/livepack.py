"""Packs the Steam Deck prompts for live switching: Win32/ReDecked/prompts.pak.

The prompt textures are no longer swapped when the game loads (that tied the icon set to the one active at start).
The game loads its own textures; AliceMod (LivePrompts.cpp) recognises each one on the GPU by a hash of its pixels
as it is uploaded and rewrites the pixels for the icon set in use: Xbox 360, PS3 or Steam Deck, at any time.

Input: the folder deckart.py / swfpatch.py / deckpad.py wrote (loose-loader .bin exports) and the decompressed
AliceGame.u. Output under <Win32>:
  mods/SteamDeckPrompts/AliceGameUI/GFxMovieInfo/{HUD.HUD,uiShare.uiShare}.bin  (always loaded: they only repoint the
      Xbox Start shapes at the PS3 START texture and relabel the PS3 look-at hint L2; the right pixels come from here)
  ReDecked/prompts.pak  (texture variants + the Steam Deck Controls-page movie)

Pack (little endian): b'RDP1', u32 textures, u32 movies
  texture: u8 name length, name, u32 width, u32 height, u32 levels, u32 variants, u8 variant for [xbox, ps3, deck],
           u64 FNV-1a of each original level, then each variant's levels (DXT5, sizes from the dimensions);
           variant 0 is the game's own art
  movie:   u8 name length, name, u32 original RawData length, u64 FNV-1a of it, u32 Steam Deck length, its bytes

usage: python3 livepack.py <AliceGame.u decompressed> <deckart/swfpatch/deckpad output> <Win32 folder>
"""
import sys, os, struct, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from upkparse import Pkg
from tex import load, dxt
import deckart

XBOX, PS3, DECK = 0, 1, 2
# Start shares the PS3 START texture with the repointed Xbox shapes (swfpatch.py): Xbox needs its own Start there
START = {'HUD_I3B': 'HUD_I3E', 'uiShare_I6B': 'uiShare_I5D'}  # target <- the Back pill it mirrors

def fnv(b):
    h = 0xcbf29ce484222325
    for x in b: h = ((h ^ x) * 0x100000001b3) & 0xffffffffffffffff
    return h

def level_size(w, h): return max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * 16

def levels_of(blob, w, h):
    """The inline mip chain of a Texture2D export: [(w, h, bytes)], walked the way deckart.write_tex writes it."""
    need = level_size(w, h)
    for k in range(len(blob) - 16):
        fl, cnt, sod, _ = struct.unpack_from('<Iiii', blob, k)
        if cnt == need and sod == need: break
    else: raise Exception('no mip 0')
    out = []
    while True:
        fl, cnt, sod, _ = struct.unpack_from('<Iiii', blob, k)
        assert fl == 0 and cnt == sod == level_size(w, h), (w, h, fl, cnt)
        out.append((w, h, bytes(blob[k + 16:k + 16 + cnt])))
        k += 16 + cnt
        assert struct.unpack_from('<ii', blob, k) == (w, h)
        k += 8
        if w == 1 and h == 1 or k + 24 > len(blob): break
        nfl, ncnt, nsod, _ = struct.unpack_from('<Iiii', blob, k)
        nw, nh = max(w // 2, 1), max(h // 2, 1)
        if nfl != 0 or ncnt != nsod or ncnt != level_size(nw, nh): break
        w, h = nw, nh
    return out

def chain(px, w, h, n):
    """DXT5 mip chain of n levels from RGBA tuples, the way deckart builds it."""
    out = []
    for _ in range(n):
        out.append(deckart.enc_dxt5(px if w >= 4 and h >= 4 else deckart.pad4(px, w, h), max(w, 4), max(h, 4)))
        if w > 1 and h > 1: px, w, h = deckart.mips_down(px, w, h)
        else: w, h = max(w // 2, 1), max(h // 2, 1)
    return out

def xbox_start(P, name, src, sizes, n):
    """The Xbox Start pill for a repointed Start shape: the Back pill mirrored left-right, placed in the PS3 START
    texture the way deckart.py places the Menu pill (MENU_OFFSET logical px of margin)."""
    t = load(P, name); s = load(P, src)
    spx = deckart.Img(s['w'], s['h'], dxt(s['data'], s['w'], s['h'], s['fmt'])).p
    sw, sh = s['w'], s['h']; slg = sizes[src]; lg = sizes[name]; M = deckart.MENU_OFFSET
    out = []
    for ty in range(t['h']):
        for tx in range(t['w']):
            lx, ly = (tx + 0.5) * lg[0] / t['w'] - M, (ty + 0.5) * lg[1] / t['h'] - M
            if not (-0.5 <= lx < slg[0] + 0.5 and -0.5 <= ly < slg[1] + 0.5): out.append((0, 0, 0, 0)); continue
            out.append(deckart.bilinear(spx, sw, sh, (slg[0] - lx) * sw / slg[0] - 0.5, ly * sh / slg[1] - 0.5))
    return chain(out, t['w'], t['h'], n)

def rawdata(blob):
    swf = blob.find(b'GFX'); n = struct.unpack_from('<I', blob, swf - 4)[0]
    assert swf > 0 and n <= len(blob) - swf
    return bytes(blob[swf:swf + n])

def main():
    pkg, built, win32 = sys.argv[1:4]
    P = Pkg(open(pkg, 'rb').read())
    sizes = {}
    for line in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'regions.txt')):
        n, w, h = line.split(); sizes[n] = (int(w), int(h))
    texdir = os.path.join(built, 'AliceGameUI', 'Texture2D')
    entries = []
    for f in sorted(os.listdir(texdir)):
        mv, name = f[:-4].split('.')
        t = load(P, name); assert t['fmt'] == 'PF_DXT5', (name, t['fmt'])
        e = t['e']; orig = levels_of(P.d[e['off']:e['off'] + e['size']], t['w'], t['h'])
        deck = levels_of(open(os.path.join(texdir, f), 'rb').read(), t['w'], t['h'])
        assert [l[:2] for l in deck] == [l[:2] for l in orig], name
        variants = [[l[2] for l in orig], [l[2] for l in deck]]
        use = [0, 0, 1]
        if name in START:
            variants.append(xbox_start(P, name, START[name], sizes, len(orig))); use[XBOX] = 2
        entries.append((name, t['w'], t['h'], orig, variants, use))
        print(name, t['w'], t['h'], 'levels', len(orig), 'variants', len(variants))
    movies = []
    cfg = os.path.join(built, 'AliceGameUI', 'GFxMovieInfo', 'configuration.configuration.bin')
    if os.path.exists(cfg):
        for i, e in enumerate(P.exports):
            if P.clsname(e) == 'GFxMovieInfo' and e['name'] == 'configuration':
                o = rawdata(P.d[e['off']:e['off'] + e['size']]); d = rawdata(open(cfg, 'rb').read())
                movies.append(('configuration', o, d)); print('configuration movie', len(o), '->', len(d))
    out = bytearray(b'RDP1' + struct.pack('<II', len(entries), len(movies)))
    for name, w, h, orig, variants, use in entries:
        nb = name.encode()
        out += struct.pack('<B', len(nb)) + nb + struct.pack('<IIII', w, h, len(orig), len(variants)) + bytes(use)
        out += b''.join(struct.pack('<Q', fnv(l[2])) for l in orig)
        for v in variants: out += b''.join(v)
    for name, o, d in movies:
        nb = name.encode()
        out += struct.pack('<B', len(nb)) + nb + struct.pack('<IQI', len(o), fnv(o), len(d)) + d
    os.makedirs(os.path.join(win32, 'ReDecked'), exist_ok=True)
    open(os.path.join(win32, 'ReDecked', 'prompts.pak'), 'wb').write(out)
    dst = os.path.join(win32, 'mods', 'SteamDeckPrompts')
    shutil.rmtree(dst, ignore_errors=True)
    os.makedirs(os.path.join(dst, 'AliceGameUI', 'GFxMovieInfo'))
    for n in ('HUD.HUD.bin', 'uiShare.uiShare.bin'):
        shutil.copy(os.path.join(built, 'AliceGameUI', 'GFxMovieInfo', n), os.path.join(dst, 'AliceGameUI', 'GFxMovieInfo', n))
    print('prompts.pak', len(out), 'bytes,', len(entries), 'textures,', len(movies), 'movies')

if __name__ == '__main__':
    main()
