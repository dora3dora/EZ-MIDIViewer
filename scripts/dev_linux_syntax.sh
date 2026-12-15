#!/bin/sh
# dev_linux_syntax.sh - a quick syntax pass over every file that is built the same way on
# both desks, using the macOS stand-in headers (src/port/apple/*.h). It needs no SDK: the
# stand-in hand-out is plain C++, and only the .mm files themselves want CoreGraphics.
#
# This is the check to run on a Windows machine when there is no Mac at hand: it catches what
# the shared code asks for and the stand-in does not offer. Run it with
#   wsl -d Ubuntu bash scripts/dev_linux_syntax.sh
cd "$(cd "$(dirname "$0")/.." && pwd)" || exit 1

CXX=${CXX:-g++}
FLAGS="-fsyntax-only -std=c++17 -Wall -Wextra -Wno-unused-parameter -Isrc -Iclap/include"

fail=0
for f in src/plugin/entry.cpp src/plugin/plugin.cpp src/plugin/params.cpp src/plugin/state.cpp \
         src/gui/gui_window.cpp src/gui/gui_panes.cpp src/gui/gui_input.cpp \
         src/core/midi.cpp src/core/tree.cpp src/core/model.cpp src/core/state.cpp \
         src/core/settings.cpp src/core/notemap.cpp src/core/theme.cpp src/core/sound.cpp \
         src/core/naming.cpp src/audio/synth.cpp src/port/apple/win32_base.cpp \
         src/port/wformat.cpp src/port/wpath.cpp tests/selftest.cpp tests/portcheck.cpp; do
   printf '%-34s ' "$f"
   out=$($CXX $FLAGS "$f" 2>&1 | grep -E ' error' | head -4)
   if [ -n "$out" ]; then
      fail=1
      printf 'ERRORS\n%s\n' "$out"
   else
      printf 'ok\n'
   fi
done

# the plug-in's own entry symbol has to be there, spelled the way a host looks it up
printf '%-34s ' 'clap_entry visible'
if grep -n 'CLAP_EXPORT const clap_plugin_entry_t clap_entry' src/plugin/entry.cpp >/dev/null; then
   printf 'ok\n'
else
   fail=1
   printf 'MISSING - a host cannot find the plug-in\n'
fi

exit $fail
