#!/bin/bash
# Builds dinput8.dll (MadnessPatch + AliceMod) on Linux with clang-cl + lld-link and the MSVC CRT / Windows SDK from xwin.
# Usage: build-linux.sh TOOLS_DIR   (the folder holding LLVM-*/ and winsdk/; or set ALICEMOD_TOOLS)
set -euo pipefail
TOOLS=${1:-${ALICEMOD_TOOLS:?usage: build-linux.sh TOOLS_DIR (holds LLVM-*/ and winsdk/), or set ALICEMOD_TOOLS}}
SRC=$(cd "$(dirname "$0")" && pwd)
LLVM=$(echo "$TOOLS"/LLVM-*/bin)
SDK=$TOOLS/winsdk
OUT=$TOOLS/build
mkdir -p "$OUT/obj"

INC=(-imsvc "$SDK/crt/include" -imsvc "$SDK/sdk/include/ucrt" -imsvc "$SDK/sdk/include/um" -imsvc "$SDK/sdk/include/shared")
FLAGS=(--target=i686-pc-windows-msvc -fdelayed-template-parsing -fms-compatibility -fms-extensions /std:c++latest /EHsc /O2 /MD /GS- /W0
       /DWIN32 /DNDEBUG /D_WINDOWS /D_USRDLL /DMADNESSPATCH_EXPORTS /DUNICODE /D_UNICODE
       /I"$SRC/src" /I"$SRC/include" "${INC[@]}" -Wno-everything)

SOURCES=$(grep -o 'ClCompile Include="[^"]*"' "$SRC/MadnessPatch/MadnessPatch.vcxproj" | sed 's/ClCompile Include="..\\//; s/"$//; s/\\/\//g')
OBJS=()
pids=()
for f in $SOURCES; do
  o="$OUT/obj/$(echo "$f" | tr '/' '_').obj"
  OBJS+=("$o")
  # Rebuild when the source or any header it included last time (from its .d file) is newer than the object
  stale=
  if [ ! -f "$o" ] || [ ! -f "$o.d" ] || [ -n "${REBUILD:-}" ]; then stale=1
  else
    while read -r dep; do
      if [ "$dep" -nt "$o" ]; then stale=1; break; fi
    done < <(sed -e 's/^[^:]*://' -e 's/\\$//' "$o.d" | tr ' ' '\n' | grep -v '^$')
  fi
  if [ -n "$stale" ]; then
    lang=(); [[ $f == *.c ]] && lang=(/TC /std:c11)
    "$LLVM/clang-cl" "${FLAGS[@]}" "${lang[@]}" /clang:-MD /clang:-MF"$o.d" /c "$SRC/$f" /Fo"$o" &
    pids+=($!)
    if [ ${#pids[@]} -ge 4 ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
  fi
done
for p in "${pids[@]}"; do wait "$p"; done

"$LLVM/lld-link" /dll /machine:x86 /subsystem:windows /out:"$OUT/dinput8.dll" /map:"$OUT/dinput8.map" /def:"$SRC/src/dinput8.def" \
  /libpath:"$SDK/crt/lib/x86" /libpath:"$SDK/sdk/lib/um/x86" /libpath:"$SDK/sdk/lib/ucrt/x86" /libpath:"$SRC/lib" \
  /opt:ref /opt:icf "${OBJS[@]}" winmm.lib imm32.lib version.lib setupapi.lib user32.lib kernel32.lib gdi32.lib \
  ole32.lib oleaut32.lib advapi32.lib shell32.lib uuid.lib
ls -la "$OUT/dinput8.dll"
