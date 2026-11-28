#!/bin/bash
# Alice: Madness Returns ReDecked - installer for the Steam version on Steam Deck / Linux (Proton).
# Installs MadnessPatch + AliceMod (dinput8.dll), its settings and achievement files, builds the Steam Deck button
# prompts from YOUR copy of the game (no game files are shipped), and tells Proton to load the mod.
# Everything it replaces is copied to Binaries/Win32/ReDecked-backup-<date>/ first; uninstall.sh puts it back.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
APPID=19680
EXE_RE='^[A-Z]:\\.*AliceMadnessR[e]turns\.exe$'
say() { printf '\n\033[1;35m==>\033[0m %s\n' "$*"; }
die() { printf '\n\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

# ---- find the game ---------------------------------------------------------------------------------------------------
STEAM=""
for s in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
    [ -f "$s/steamapps/libraryfolders.vdf" ] && { STEAM=$s; break; }
done
[ -n "$STEAM" ] || die "Steam was not found in your home folder."
GAME=""; LIB=""
while IFS= read -r lib; do
    if [ -f "$lib/steamapps/common/Alice Madness Returns/Binaries/Win32/AliceMadnessReturns.exe" ]; then
        LIB=$lib; GAME="$lib/steamapps/common/Alice Madness Returns"; break
    fi
done < <(grep -o '"path"[[:space:]]*"[^"]*"' "$STEAM/steamapps/libraryfolders.vdf" | sed 's/.*"path"[[:space:]]*"//; s/"$//')
[ -n "$GAME" ] || die "Alice: Madness Returns (Steam) is not installed in any Steam library. Install it, then run this again."
WIN32="$GAME/Binaries/Win32"
say "Found the game: $GAME"

if pgrep -f "$EXE_RE" >/dev/null; then die "Alice is running. Quit the game completely, then run this again."; fi
for tool in python3 rsvg-convert; do command -v $tool >/dev/null || die "$tool is missing (it ships with SteamOS)."; done
python3 -c 'import ctypes; ctypes.CDLL("liblzo2.so.2")' 2>/dev/null || die "liblzo2 is missing (it ships with SteamOS)."

# ---- back up -----------------------------------------------------------------------------------------------------
BK="$WIN32/ReDecked-backup-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$BK"
for f in dinput8.dll MadnessPatch.ini; do [ -e "$WIN32/$f" ] && cp -p "$WIN32/$f" "$BK/"; done
[ -d "$WIN32/Achievements" ] && cp -rp "$WIN32/Achievements" "$BK/"
[ -d "$WIN32/mods/SteamDeckPrompts" ] && { mkdir -p "$BK/mods"; cp -rp "$WIN32/mods/SteamDeckPrompts" "$BK/mods/"; }
[ -d "$WIN32/mods/ReDeckedTitle" ] && { mkdir -p "$BK/mods"; cp -rp "$WIN32/mods/ReDeckedTitle" "$BK/mods/"; }
say "Backed up what was there to $(basename "$BK")"

# ---- the mod -----------------------------------------------------------------------------------------------------
cp "$HERE/dinput8.dll" "$WIN32/dinput8.dll"
# Always the ReDecked settings (the tuned Steam Deck setup); an older MadnessPatch.ini is in the backup folder.
cp "$HERE/MadnessPatch.ini" "$WIN32/MadnessPatch.ini"
sed -i 's/^UsePS3ControllerIcons = .*/UsePS3ControllerIcons = 3/' "$WIN32/MadnessPatch.ini"   # Steam Deck prompts
say "Installed the ReDecked settings (Steam Deck button prompts on)"
mkdir -p "$WIN32/Achievements"
cp -r "$HERE/Achievements/." "$WIN32/Achievements/"
say "Installed MadnessPatch + AliceMod and the achievement files"

# ---- Steam Deck button prompts, built from the game's own art ---------------------------------------------------
say "Building the Steam Deck button prompts from your game files (about a minute)..."
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
T="$HERE/tools/SteamDeckPrompts"
python3 -I "$T/unupk2.py" "$GAME/AliceGame/CookedPC/AliceGame.u" "$TMP/AliceGame.u" >/dev/null
OUT="$TMP/SteamDeckPrompts"
python3 -I "$T/deckart.py" "$TMP/AliceGame.u" "$OUT" "$TMP/preview" >/dev/null
python3 -I "$T/swfpatch.py" "$TMP/AliceGame.u" "$OUT" >/dev/null
python3 -I "$T/deckpad.py" "$TMP/AliceGame.u" "$OUT" "$TMP/preview" >/dev/null
python3 -I "$T/livemovies.py" "$TMP/AliceGame.u" "$OUT" >/dev/null
# Live switching: the game keeps its own textures; AliceMod rewrites them on the GPU for the icon set in use, from
# ReDecked/prompts.pak, and the four patched movies follow it while open (livepack.py replaces mods/SteamDeckPrompts).
mkdir -p "$WIN32/mods"
python3 -I "$T/livepack.py" "$TMP/AliceGame.u" "$OUT" "$WIN32" >/dev/null
say "Built the button prompts: $(find "$WIN32/mods/SteamDeckPrompts" -type f | wc -l) movies + ReDecked/prompts.pak (Xbox, PS3 and Steam Deck switch live)"

# ---- ReDecked wordmark in the title screen's own font (Arno Pro), from the game's font library ----------------------
rm -rf "$WIN32/mods/ReDeckedTitle"   # an old title-screen patch, replaced by the mod's fast title
mkdir -p "$WIN32/ReDecked"
python3 -I "$HERE/tools/ReDecked/wordmark.py" "$GAME/AliceGame/CookedPC/GFx/AliceFonts.upk" "$WIN32/ReDecked/wordmark.png" \
    --bold --color '#ffffff' --no-shadow --size 512x128 >/dev/null
say "ReDecked wordmark drawn from the game's title font"
cp "$HERE/assets/ReDecked/plate.png" "$WIN32/ReDecked/plate.png"
say "ReDecked title nameplate installed"

# ---- console achievement sounds, from this Deck's Decky AudioLoader packs if they're installed (never shipped) ------
if command -v ffmpeg >/dev/null; then
    for pair in "x360|Xbox 360 UI/Achievement.wav" "xone|Xbox One Sound Pack/deck_ui_achievement_toast.wav" \
                "ps3|XMB/deck_ui_achievement_toast.wav"; do
        n=${pair%%|*}; src=""
        for d in "$HOME/homebrew/sounds" "$HOME/Documents/homebrew/sounds"; do   # AudioLoader has used both
            [ -f "$d/${pair#*|}" ] && { src="$d/${pair#*|}"; break; }
        done
        [ -n "$src" ] || continue
        mkdir -p "$WIN32/Achievements/sounds"
        ffmpeg -v error -y -i "$src" -map_metadata -1 -ac 2 -ar 44100 -c:a pcm_s16le "$WIN32/Achievements/sounds/$n.wav" \
            && say "Achievement sound $n.wav made from your AudioLoader pack"
    done
fi

# ---- Steam's own achievement sound for the Steam popup style, from this Deck's Steam install ----------------------
if [ -f "$STEAM/steamui/sounds/deck_ui_achievement_toast.wav" ]; then
    mkdir -p "$WIN32/Achievements/sounds"
    cp "$STEAM/steamui/sounds/deck_ui_achievement_toast.wav" "$WIN32/Achievements/sounds/steam.wav"
    say "Steam achievement sound copied from your Steam install"
fi

# ---- tell Proton to load the mod ---------------------------------------------------------------------------------
# The same as the launch option WINEDLLOVERRIDES="dinput8=n,b", stored in the game's own Proton prefix instead.
REG="$LIB/steamapps/compatdata/$APPID/pfx/user.reg"
if [ -f "$REG" ]; then
    cp -p "$REG" "$BK/user.reg"
    python3 -I - "$REG" <<'PY'
import sys, re
p = sys.argv[1]; s = open(p, encoding='utf-8', errors='surrogateescape').read()
key = '[Software\\\\Wine\\\\DllOverrides]'
if key in s:
    i = s.index(key); j = s.find('\n[', i + 1); j = len(s) if j < 0 else j
    sec = s[i:j]
    sec = re.sub(r'\n"\*?dinput8"="[^"]*"', '', sec)
    sec = sec.rstrip('\n') + '\n"dinput8"="native,builtin"\n\n'
    s = s[:i] + sec + s[j:].lstrip('\n')
else:
    s = s.rstrip('\n') + '\n\n' + key + ' 1700000000\n"dinput8"="native,builtin"\n'
open(p, 'w', encoding='utf-8', errors='surrogateescape').write(s)
PY
    say "Proton will load the mod (dinput8 override set in the game's prefix)"
else
    say "The game has not been started yet, so its Proton prefix does not exist."
    echo "    Either start the game once, quit, and run this installer again,"
    echo "    or set this in Steam > Alice: Madness Returns > Properties > Launch Options:"
    echo '        WINEDLLOVERRIDES="dinput8=n,b" %command%'
fi

# ---- every startup logo skippable on its own (a press skips only the logo on screen) ------------------------------
# The game's defaults file (so it holds before the first start, when the Proton prefix doesn't exist yet) ...
DEF="$GAME/AliceGame/Config/DefaultEngine.ini"
if [ -f "$DEF" ] && ! grep -q '^+SkippableMovies=Intro_EA.bik' "$DEF"; then
    cp -p "$DEF" "$BK/DefaultEngine.ini"
    sed -i '/^;+SkippableMovies=Intro_Nvidia.bik/a +SkippableMovies=Intro_EA.bik\r\n+SkippableMovies=Intro_SH.bik\r\n+SkippableMovies=TechLogo_Short.bik\r' "$DEF"
    sed -i 's/^+SkipEALogoTime=[0-9.]*/+SkipEALogoTime=0.5/' "$DEF"
fi
# ... and the player's own copy in the prefix, if the game has been started before
ENGINE="$LIB/steamapps/compatdata/$APPID/pfx/drive_c/users/steamuser/Documents/My Games/Alice Madness Returns/AliceGame/Config/AliceEngine.ini"
if [ -f "$ENGINE" ]; then
    cp -p "$ENGINE" "$BK/AliceEngine.ini"
    if ! grep -q '^SkippableMovies=Intro_EA.bik' "$ENGINE"; then
        sed -i '/^\[FullScreenMovie\]/a SkippableMovies=Intro_EA.bik\r\nSkippableMovies=Intro_SH.bik\r\nSkippableMovies=TechLogo_Short.bik\r' "$ENGINE"
    fi
    sed -i 's/^SkipEALogoTime=[0-9.]*/SkipEALogoTime=0.5/' "$ENGINE"
    say "Startup logos: each one can be skipped with a press"
fi

# ---- faster launch -----------------------------------------------------------------------------------------------
# Steam re-runs the game's install script before every launch (its registry step), booting Proton just for that: ~4 s.
# Once the first launch has written those keys and the redistributables, the script has nothing left to do, so it is
# set aside. uninstall.sh (or Steam's Verify integrity) brings it back.
SYSREG="$LIB/steamapps/compatdata/$APPID/pfx/system.reg"
if [ -f "$GAME/installscript.vdf" ] && [ -f "$SYSREG" ] \
   && grep -q 'EA Games\\\\Alice Madness Returns\]' "$SYSREG" \
   && grep -A5 'Valve\\\\Steam\\\\Apps\\\\19680\]' "$SYSREG" | grep -q '"vcredist"=dword:00000001'; then
    mv "$GAME/installscript.vdf" "$GAME/installscript.vdf.redecked-off"
    say "Launch speed-up: Steam's per-launch install check is skipped (it already ran once)"
elif [ -f "$GAME/installscript.vdf" ]; then
    say "Launch speed-up skipped: start Alice once from Steam first, then run this installer again"
fi

say "Done! Start Alice from Steam. In game: L3 + R3 (or F1) opens the ReDecked settings."
echo "    To undo everything: run uninstall.sh"
echo
echo "    Thank you for your participation in this mod that I dedicated my time and effort into creating."
echo "    I hope you enjoy! :)"
