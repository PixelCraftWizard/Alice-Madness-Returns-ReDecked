"""No wait on the title screen: "Press Start" works the moment the title appears.

The title menu (GFxMovieInfo AliceGameUI.titlePlayerMenu, in Maps/AliceEntry.umap) plays a 168-frame intro in sprite 70
at 30 fps; only its frame 149 shows "Press Start" and calls TitleOnStartShown, which is what lets Start through. That
is ~5 s of the title fading in with the pad ignored. This adds one DoAction to the sprite's first frame:
gotoAndPlay(frame 149), so the title opens already formed with Press Start live. Nothing else in the movie changes.

usage: python3 titleskip.py <AliceEntry.umap decompressed (unupk2.py)> <out mods folder>
Writes <out>/AliceGameUI/GFxMovieInfo/titlePlayerMenu.titlePlayerMenu.bin (MadnessPatch's loose export loader).
"""
import os, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'SteamDeckPrompts'))
from upkparse import Pkg
from deckpad import swf_tags, tag, movie_blob

SPRITE, TARGET = 70, 149

def patch(swf):
    assert swf[:3] == b'GFX', swf[:3]
    start = 8 + (5 + 4 * (swf[8] >> 3) + 7) // 8 + 4
    out = bytearray(swf[:start]); done = False
    for t, p, hl, l in swf_tags(swf, start):
        body = swf[p + hl:p + hl + l]
        if t == 39 and struct.unpack_from('<H', body)[0] == SPRITE:
            sid, frames = struct.unpack_from('<HH', body)
            assert frames == 168, ('title sprite changed', frames)
            # check the target frame still holds the Press Start action
            q, fr, ok = 4, 0, False
            for st, sp, shl, sl in swf_tags(body, 4):
                if st == 1: fr += 1
                if st == 12 and fr == TARGET and b'TitleOnStartShown' in body[sp + shl:sp + shl + sl]: ok = True
            assert ok, 'TitleOnStartShown not at frame %d' % TARGET
            act = bytes([0x81]) + struct.pack('<HH', 2, TARGET) + bytes([0x06, 0x00])  # GotoFrame(149); Play; End
            body = body[:4] + tag(12, act) + body[4:]
            out += tag(39, body); done = True
        else:
            out += swf[p:p + hl + l]
    assert done, 'sprite %d not found' % SPRITE
    struct.pack_into('<I', out, 4, len(out))
    return bytes(out)

def main():
    pkg, mods = sys.argv[1:3]
    P = Pkg(open(pkg, 'rb').read())
    old, _ = movie_blob(P, 'titlePlayerMenu', b'')
    new = patch(old)
    _, blob = movie_blob(P, 'titlePlayerMenu', new)
    d = os.path.join(mods, 'AliceGameUI', 'GFxMovieInfo'); os.makedirs(d, exist_ok=True)
    open(os.path.join(d, 'titlePlayerMenu.titlePlayerMenu.bin'), 'wb').write(blob)
    print('ok titlePlayerMenu: Press Start live at once (sprite %d -> frame %d), swf %d -> %d bytes' % (SPRITE, TARGET, len(old), len(new)))

if __name__ == '__main__':
    main()
