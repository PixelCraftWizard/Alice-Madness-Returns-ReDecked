"""Makes the menus follow a prompt change at once, while they are open.

Every button icon in the movies is a small sprite holding an Xbox and a PS3 (sometimes a PC) picture. Its first frame
shows the one for _root.platform_name and never looks again, so an open menu kept the icon set it was built with.
This adds an onEnterFrame to each of those sprites that redoes the same choice whenever _root.platform_name changes
(AliceMod writes platform_name / platform_id into every open movie when the setting changes).

The Controls page (configuration movie, sprite 78 = the Xbox pad picture) gets both callout drawings: the game's
(shape 61 letters + shape 65 lines) and the Steam Deck one (deckpad.py's shape 65), each in its own sprite, shown by
_root.rdDeck (written by AliceMod). The pad bitmap itself is switched on the GPU (livepack.py). Sprite 78 also swaps
to the PS3 pad picture and back when platform_id changes while the page is open.

Input: the decompressed AliceGame.u and the folder swfpatch.py / deckpad.py wrote. Rewrites, in that folder,
AliceGameUI/GFxMovieInfo/{HUD.HUD,uiShare.uiShare,weapons.weapons,configuration.configuration}.bin

usage: python3 livemovies.py <AliceGame.u decompressed> <deckart/swfpatch/deckpad output>
"""
import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from upkparse import Pkg

# ---- SWF tags --------------------------------------------------------------------------------------------------------
def parse(d, p, end):
    out = []
    while p + 2 <= end:
        h = struct.unpack_from('<H', d, p)[0]; t, l = h >> 6, h & 63; p += 2
        long = l == 63
        if long: l = struct.unpack_from('<I', d, p)[0]; p += 4
        body = bytes(d[p:p + l]); p += l
        if t == 39:
            out.append([39, body[:4], parse(body, 4, len(body)), long])
        else:
            out.append([t, body, long])
        if t == 0: break
    return out

def tag(t, body, long=False):
    if len(body) < 63 and not long: return struct.pack('<H', t << 6 | len(body)) + body
    return struct.pack('<HI', t << 6 | 63, len(body)) + body

def ser(tags):
    out = bytearray()
    for x in tags:
        out += tag(39, x[1] + ser(x[2]), x[3] if len(x) > 3 else False) if x[0] == 39 else tag(x[0], x[1], x[2] if len(x) > 2 else False)
    return bytes(out)

def place_info(body):
    """PlaceObject2: (flags, depth, character or None)."""
    fl = body[0]
    return fl, struct.unpack_from('<H', body, 1)[0], struct.unpack_from('<H', body, 3)[0] if fl & 2 else None

def kids(sprite):
    """Names of the PlaceObject2 tags in a sprite's first frame -> character, from a reliable walk."""
    names = {}
    for x in sprite[2]:
        if x[0] == 1: break
        if x[0] == 26:
            b = x[1]; fl = b[0]
            if not fl & 32 or not fl & 2: continue
            q = 5
            q = skip_matrix(b, q) if fl & 4 else q
            q = skip_cx(b, q) if fl & 8 else q
            q += 2 if fl & 16 else 0
            e = b.index(b'\0', q); names[b[q:e].decode('latin1')] = struct.unpack_from('<H', b, 3)[0]
    return names

class Bits:
    def __init__(s, d, p): s.d, s.p = d, p * 8
    def u(s, n):
        v = 0
        for _ in range(n): v = (v << 1) | ((s.d[s.p >> 3] >> (7 - (s.p & 7))) & 1); s.p += 1
        return v
    def end(s): return (s.p + 7) >> 3

def skip_matrix(b, q):
    r = Bits(b, q)
    if r.u(1): n = r.u(5); r.u(2 * n)
    if r.u(1): n = r.u(5); r.u(2 * n)
    n = r.u(5); r.u(2 * n)
    return r.end()

def skip_cx(b, q):
    r = Bits(b, q); ha, hm, n = r.u(1), r.u(1), r.u(4)
    if hm: r.u(4 * n)
    if ha: r.u(4 * n)
    return r.end()

# ---- AVM1 ------------------------------------------------------------------------------------------------------------
GETVAR, SETMEMBER, GETMEMBER, DEFLOCAL, EQ2, NOT, MUL, SUB, OR = 0x1c, 0x4f, 0x4e, 0x3c, 0x49, 0x12, 0x0c, 0x0b, 0x11
UNDEF = object()

def A(op, arg=b''): return bytes([op]) + (struct.pack('<H', len(arg)) + arg if op >= 0x80 else b'')

def push(*vals):
    a = b''
    for v in vals:
        if v is UNDEF: a += b'\x03'
        elif isinstance(v, bool): a += b'\x05' + bytes([v])
        elif isinstance(v, int): a += b'\x07' + struct.pack('<i', v)
        else: a += b'\x00' + v.encode('latin1') + b'\0'
    return A(0x96, a)

def get(*path):
    """Pushes the value at path: a variable, then members of it."""
    c = push(path[0]) + A(GETVAR)
    for m in path[1:]: c += push(m) + A(GETMEMBER)
    return c

def put(path, value):
    """path[-1] of the object at path[:-1] = value (code that pushes it)."""
    return get(*path[:-1]) + push(path[-1]) + value + A(SETMEMBER)

def if_true(cond, body):  # runs body when cond is false (AVM1 If jumps when true)
    return cond + A(0x9d, struct.pack('<h', len(body))) + body

def unless(cond, body): return if_true(cond, body)

def on_enter_frame(body):
    """this.onEnterFrame = function () { body }"""
    f = A(0x9b, b'\0' + struct.pack('<HH', 0, len(body))) + body
    return push('this') + A(GETVAR) + push('onEnterFrame') + f + A(SETMEMBER)

def eq(a, b): return a + b + A(EQ2)

def icon_handler(names, glow, scale):
    """Shows the child named _root.platform_name (and hides the others) whenever it changes."""
    p = get('p')
    body = b''
    for n in names:
        on = eq(p, push(n))
        body += put(('this', n, '_alpha'), on + push(100) + A(MUL))
        if glow:
            body += put(('this', n, 'btn', '_alpha'), on + push(100) + A(MUL))
            body += put(('this', n, 'glow', '_alpha'), on + push(70) + A(MUL))
    if scale:  # Xbox icons at 80 %, PS3 at 120 % (the sprite's own script)
        s = push(120) + eq(p, push('xbox')) + push(40) + A(MUL) + A(SUB)
        body += put(('this', '_xscale'), s) + put(('this', '_yscale'), s)
    body = put(('this', 'rdP'), p) + body
    code = push('p') + get('_root', 'platform_name') + A(DEFLOCAL)
    code += unless(eq(p, get('this', 'rdP')), body)
    return on_enter_frame(code)

def pad_handler():
    """Sprite 78 (the Xbox pad picture on the Controls page): Deck or game callouts by _root.rdDeck, and the Xbox / PS3
    pad picture by _root.platform_id when it changes while the page is open."""
    d = get('d')
    deck = put(('this', 'rdD'), d) + put(('this', 'rdX1', '_visible'), d + A(NOT)) \
        + put(('this', 'rdX4', '_visible'), d + A(NOT)) + put(('this', 'rdK', '_visible'), d)
    code = push('d') + eq(get('_root', 'rdDeck'), push(True)) + A(DEFLOCAL)
    code += unless(eq(d, get('this', 'rdD')), deck)
    i = get('i')
    swap = put(('this', '_visible'), eq(i, push(2))) + put(('s', '_visible'), eq(i, push(3))) \
        + put(('this', '_alpha'), push(100)) + put(('s', '_alpha'), push(100))
    shown = push('s') + get('this', '_parent', 'controls_ps3') + A(DEFLOCAL) \
        + unless(get('this', '_visible') + get('s', '_visible') + A(OR) + A(NOT), swap)
    console = unless(eq(i, push(2)) + eq(i, push(3)) + A(OR) + A(NOT), shown)
    changed = put(('this', 'rdI'), i) + console
    first = put(('this', 'rdI'), i)
    tail = unless(eq(i, get('this', 'rdI')), changed)
    # the first frame only notes the page's own choice
    code += push('i') + get('_root', 'platform_id') + A(DEFLOCAL)
    code += if_true(eq(get('this', 'rdI'), push(UNDEF)) + A(NOT), first + A(0x99, struct.pack('<h', len(tail)))) + tail
    return on_enter_frame(code)

def init_visible(deck):
    """A wrapper sprite's first frame: shown when its drawing matches _root.rdDeck."""
    v = eq(get('_root', 'rdDeck'), push(True))
    return put(('this', '_visible'), v if deck else v + A(NOT))

# ---- movies ----------------------------------------------------------------------------------------------------------
def sprites(tags):
    for x in tags:
        if x[0] == 39:
            yield x
            yield from sprites(x[2])

def add_code(sprite, code):
    """Appends code to the sprite's first-frame DoAction (adds one when there is none)."""
    for x in sprite[2]:
        if x[0] == 1: break
        if x[0] == 12:
            assert x[1][-1] == 0, 'DoAction end'
            x[1] = x[1][:-1] + code + b'\0'; return
    k = next(i for i, x in enumerate(sprite[2]) if x[0] == 1)
    sprite[2].insert(k, [12, code + b'\0'])

def actions(sprite):
    """All of the sprite's frame scripts (some icons pick their picture on frame 2)."""
    return b''.join(x[1] for x in sprite[2] if x[0] == 12)

def patch_icons(tags):
    n = 0
    for s in sprites(tags):
        k = kids(s)
        if 'xbox' not in k or 'ps3' not in k: continue
        act = actions(s)
        assert b'platform_name' in act or b'platform_id' in act, ('icon without a platform script', s[1])
        names = [x for x in ('xbox', 'ps3', 'pc') if x in k]
        glow = b'glow' in act
        scale = b'_yscale' in act and struct.pack('<i', 120) in act
        add_code(s, icon_handler(names, glow, scale)); n += 1
    return n

DEFS = {2, 6, 7, 10, 11, 14, 20, 21, 22, 32, 33, 34, 35, 36, 37, 39, 46, 48, 60, 75, 83, 84, 87, 90,
        1001, 1003, 1005, 1006, 1007, 1008, 1009}

def max_id(tags):
    """Highest character id defined or imported."""
    m = 0
    for x in tags:
        if x[0] in DEFS: m = max(m, struct.unpack_from('<H', x[1])[0])
        elif x[0] in (57, 71):  # ImportAssets(2): url, [2 reserved], count, (id, name)...
            b = x[1]; q = b.index(b'\0') + 1 + (2 if x[0] == 71 else 0)
            n = struct.unpack_from('<H', b, q)[0]; q += 2
            for _ in range(n):
                m = max(m, struct.unpack_from('<H', b, q)[0]); q = b.index(b'\0', q + 2) + 1
        if x[0] == 39: m = max(m, max_id(x[2]))
    return m

def patch_pad(tags, deck_tags):
    deck65 = next(x for x in deck_tags if x[0] in (2, 22, 32, 83) and struct.unpack_from('<H', x[1])[0] == 65)
    k78 = next(i for i, x in enumerate(tags) if x[0] == 39 and struct.unpack_from('<H', x[1])[0] == 78)
    s78 = tags[k78]
    i61 = next(i for i, x in enumerate(s78[2]) if x[0] == 26 and place_info(x[1])[1:3] == (1, 61))
    i65 = next(i for i, x in enumerate(s78[2]) if x[0] == 26 and place_info(x[1])[1:3] == (4, 65))
    assert all(x[0] != 26 or place_info(x[1])[1] != 3 for x in s78[2]), 'depth 3 is taken'
    p61, p65 = s78[2][i61][1], s78[2][i65][1]
    assert (p61[0] | p65[0]) & 0xE1 == 0, 'placements with names/moves/clip actions'
    base = max_id(tags) + 1; assert base + 3 < 0xFFFF
    SH, X1, X4, K = base, base + 1, base + 2, base + 3
    shape = [deck65[0], struct.pack('<H', SH) + deck65[1][2:]]
    def wrapper(cid, place, deck):
        return [39, struct.pack('<HH', cid, 1), [[12, init_visible(deck) + b'\0'], [26, place], [1, b''], [0, b'']]]
    pk = bytes([p65[0]]) + p65[1:3] + struct.pack('<H', SH) + p65[5:]
    new = [shape, wrapper(X1, p61, False), wrapper(X4, p65, False), wrapper(K, pk, True)]
    def named(depth, cid, name): return [26, bytes([2 | 32]) + struct.pack('<HH', depth, cid) + name + b'\0']
    s78[2][i61] = named(1, X1, b'rdX1')
    s78[2][i65] = named(4, X4, b'rdX4')
    s78[2].insert(i65, named(3, K, b'rdK'))
    add_code(s78, pad_handler())
    tags[k78:k78] = new

def rawdata(blob):
    ni, _, ti, _, sz, ai = struct.unpack_from('<iiiiii', blob, 4)
    n = struct.unpack_from('<i', blob, 28)[0]; assert sz == n + 4 and blob[32:35] == b'GFX'
    return n

def rebuild(blob, fn):
    """Applies fn to the movie's tag list and writes the export back with the new RawData length."""
    n = rawdata(blob); swf = blob[32:32 + n]
    start = 8 + (5 + 4 * (swf[8] >> 3) + 7) // 8 + 4
    tags = parse(swf, start, len(swf))
    what = fn(tags)
    out = bytearray(swf[:start]) + ser(tags)
    struct.pack_into('<I', out, 4, len(out))
    ni, z1, ti, z2, _, ai = struct.unpack_from('<iiiiii', blob, 4)
    return blob[:4] + struct.pack('<iiiiii', ni, z1, ti, z2, len(out) + 4, ai) + struct.pack('<i', len(out)) + bytes(out) + blob[32 + n:], what

def main():
    pkg, built = sys.argv[1:3]
    P = Pkg(open(pkg, 'rb').read())
    gdir = os.path.join(built, 'AliceGameUI', 'GFxMovieInfo')
    orig = {}
    for e in P.exports:
        if P.clsname(e) == 'GFxMovieInfo' and e['name'] in ('HUD', 'uiShare', 'weapons', 'configuration'):
            orig[e['name']] = P.d[e['off']:e['off'] + e['size']]
    assert len(orig) == 4, orig.keys()
    deck_cfg = open(os.path.join(gdir, 'configuration.configuration.bin'), 'rb').read()
    dn = rawdata(deck_cfg); dswf = deck_cfg[32:32 + dn]
    deck_tags = parse(dswf, 8 + (5 + 4 * (dswf[8] >> 3) + 7) // 8 + 4, len(dswf))
    for name in ('HUD', 'uiShare', 'weapons', 'configuration'):
        path = os.path.join(gdir, f'{name}.{name}.bin')
        src = open(path, 'rb').read() if name in ('HUD', 'uiShare') else orig[name]  # HUD/uiShare: swfpatch.py's
        def fn(tags, name=name):
            n = patch_icons(tags)
            if name == 'configuration': patch_pad(tags, deck_tags); return '%d icons, Controls page drawings' % n
            return '%d icons' % n
        blob, what = rebuild(src, fn)
        open(path, 'wb').write(blob)
        print(name, what, len(src), '->', len(blob))

if __name__ == '__main__':
    main()
