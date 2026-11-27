#!/bin/bash
# Alice: Madness Returns ReDecked - puts back what install.sh replaced (from the newest ReDecked-backup folder).
set -euo pipefail
APPID=19680
EXE_RE='^[A-Z]:\\.*AliceMadnessR[e]turns\.exe$'
say() { printf '\n\033[1;35m==>\033[0m %s\n' "$*"; }
die() { printf '\n\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }
STEAM=""
for s in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
    [ -f "$s/steamapps/libraryfolders.vdf" ] && { STEAM=$s; break; }
done
[ -n "$STEAM" ] || die "Steam was not found."
GAME=""; LIB=""
while IFS= read -r lib; do
    [ -f "$lib/steamapps/common/Alice Madness Returns/Binaries/Win32/AliceMadnessReturns.exe" ] && { LIB=$lib; GAME="$lib/steamapps/common/Alice Madness Returns"; break; }
done < <(grep -o '"path"[[:space:]]*"[^"]*"' "$STEAM/steamapps/libraryfolders.vdf" | sed 's/.*"path"[[:space:]]*"//; s/"$//')
[ -n "$GAME" ] || die "Alice: Madness Returns is not installed."
WIN32="$GAME/Binaries/Win32"
if pgrep -f "$EXE_RE" >/dev/null; then die "Alice is running. Quit it first."; fi
BK=$(ls -d "$WIN32"/ReDecked-backup-* 2>/dev/null | sort | head -1 || true)   # the oldest = before ReDecked
rm -f "$WIN32/dinput8.dll"; rm -rf "$WIN32/mods/SteamDeckPrompts" "$WIN32/mods/ReDeckedTitle" "$WIN32/ReDecked"
if [ -n "$BK" ]; then
    for f in dinput8.dll MadnessPatch.ini; do [ -e "$BK/$f" ] && cp -p "$BK/$f" "$WIN32/"; done
    [ -e "$BK/DefaultEngine.ini" ] && cp -p "$BK/DefaultEngine.ini" "$GAME/AliceGame/Config/DefaultEngine.ini"
    [ -d "$BK/Achievements" ] && { rm -rf "$WIN32/Achievements"; cp -rp "$BK/Achievements" "$WIN32/"; }
    [ -d "$BK/mods/SteamDeckPrompts" ] && cp -rp "$BK/mods/SteamDeckPrompts" "$WIN32/mods/"
    # what ReDecked added to a game that had none of it
    [ -e "$BK/MadnessPatch.ini" ] || rm -f "$WIN32/MadnessPatch.ini"
    [ -d "$BK/Achievements" ] || rm -rf "$WIN32/Achievements"
    rmdir "$WIN32/mods" 2>/dev/null || true
    ENGINE="$LIB/steamapps/compatdata/$APPID/pfx/drive_c/users/steamuser/Documents/My Games/Alice Madness Returns/AliceGame/Config/AliceEngine.ini"
    if [ -f "$ENGINE" ]; then   # undo only the logo-skip lines, keep the player's own settings in that file
        sed -i -e '/^SkippableMovies=\(Intro_EA\|Intro_SH\|TechLogo_Short\)\.bik\r\?$/d' -e 's/^SkipEALogoTime=0\.5/SkipEALogoTime=6.0/' "$ENGINE"
    fi
    say "Restored the files from $(basename "$BK")"
fi
if [ ! -e "$WIN32/dinput8.dll" ]; then
    REG="$LIB/steamapps/compatdata/$APPID/pfx/user.reg"
    [ -f "$REG" ] && sed -i '/^"dinput8"="native,builtin"$/d' "$REG" && say "Removed the dinput8 override from the Proton prefix"
fi
[ -f "$GAME/installscript.vdf.redecked-off" ] && mv "$GAME/installscript.vdf.redecked-off" "$GAME/installscript.vdf" && say "Restored Steam's install script"
say "ReDecked is uninstalled."
