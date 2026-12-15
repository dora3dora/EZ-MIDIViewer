#!/bin/sh
# dev_link_ports.sh - which names does the shared code still want from the macOS side?
#
# The shared sources (core/, plugin/, gui/) are built here against the stand-in headers, then
# thrown into one shared object on Linux. A shared object is allowed to keep holes, and the
# holes are what the .mm files of src/port/apple and src/gui have to fill on a Mac. This lists
# them, so a missing implementation is found on the Windows desk instead of at the link step on
# the Mac. Run it with
#   wsl -d Ubuntu bash scripts/dev_link_ports.sh
cd "$(cd "$(dirname "$0")/.." && pwd)" || exit 1

CXX=${CXX:-g++}
out=build/link_ports
rm -rf "$out"
mkdir -p "$out"

n=0
for f in src/plugin/entry.cpp src/plugin/plugin.cpp src/plugin/params.cpp src/plugin/state.cpp \
         src/gui/gui_window.cpp src/gui/gui_panes.cpp src/gui/gui_input.cpp \
         src/core/midi.cpp src/core/tree.cpp src/core/model.cpp src/core/state.cpp \
         src/core/settings.cpp src/core/notemap.cpp src/core/theme.cpp src/core/sound.cpp \
         src/core/naming.cpp src/audio/synth.cpp \
         src/port/wformat.cpp src/port/wpath.cpp src/port/apple/win32_base.cpp; do
   n=$((n + 1))
   # the number in front: two folders of this project have a file of the same name
   # (src/core/state.cpp and src/plugin/state.cpp), and one object per source has to stay
   $CXX -c -std=c++17 -w -fPIC -Isrc -Iclap/include "$f" -o "$out/$(printf '%02d' "$n")_$(basename "$f" .cpp).o" || {
      echo "compile failed: $f"
      exit 1
   }
done

$CXX -shared -o "$out/ports.so" "$out"/*.o || { echo "link failed"; exit 1; }

# The holes of that shared object, without the noise of libc and libstdc++: what is left is
# exactly what the macOS side has to answer - src/port/apple/*.mm, src/gui/gui_cocoa.mm and
# src/dnd/dnd_cocoa.mm.
nm -C --undefined-only "$out/ports.so" | c++filt | grep -v '@' |
   grep -vE '^ *w ' | grep -vE '^(std::|__|_|\.)' |
   sed 's/^ *U //' | grep -vE '^(typeinfo|vtable|operator)' | sort -u > "$out/needed.txt"

mac_sources="src/port/apple/win32_base.cpp src/port/apple/os_cocoa.mm src/port/apple/d2d_canvas.mm
src/gui/gui_cocoa.mm src/dnd/dnd_cocoa.mm src/port/wformat.cpp src/port/apple/win32_base.h
src/port/apple/d2d_canvas.h"

echo "the shared code asks the macOS side for $(wc -l < "$out/needed.txt") names"
missing=0
while IFS= read -r sym; do
   # the last name of the signature: `tmv::os::pickFolder(...)` -> pickFolder,
   # `CanvasTarget::BeginDraw()` -> BeginDraw, `GetKeyState(int)` -> GetKeyState
   name=$(printf '%s' "$sym" | sed -E 's/\[abi:cxx11\]//; s/\(.*$//; s/.*::([^:]*)$/\1/; s/^typeinfo for //')
   [ -z "$name" ] && continue
   found=0
   for m in $mac_sources; do
      [ -f "$m" ] || continue
      if grep -q -- "$name" "$m"; then found=1; break; fi
   done
   if [ "$found" = 0 ]; then
      missing=$((missing + 1))
      printf '   NOT ANSWERED: %s\n' "$sym"
   fi
done < "$out/needed.txt"

if [ "$missing" = 0 ]; then
   echo "every name is answered by a macOS source - the .clap will link"
else
   echo "$missing name(s) have no macOS answer - the link on a Mac would stop there"
fi
exit $missing
