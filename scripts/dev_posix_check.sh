#!/bin/sh
# dev_posix_check.sh - run the checks of the macOS layer without a Mac.
#
# src/port/apple/win32_base.cpp answers the Win32 names with POSIX calls, and the same POSIX
# calls answer on Linux. So the library checks (tmselftest) and the check of the stand-in
# itself (tmportcheck) can be built and run here, from the Windows desk, through WSL:
#
#   wsl -d Ubuntu bash scripts/dev_posix_check.sh
#
# What it does not cover is the Cocoa part (src/port/apple/*.mm, src/gui/gui_cocoa.mm): that
# wants the SDK of a Mac. scripts/dev_link_ports.sh is how the names those files owe the rest
# of the project are found.
cd "$(cd "$(dirname "$0")/.." && pwd)" || exit 1

CXX=${CXX:-g++}
out=build/posix_check
mkdir -p "$out"

common="-std=c++17 -Isrc -Iclap/include"
libs="-lpthread"

fail=0

printf 'tmportcheck ... '
if $CXX $common -o "$out/tmportcheck" tests/portcheck.cpp src/port/apple/win32_base.cpp src/port/wformat.cpp src/port/wpath.cpp $libs 2>"$out/port_err.txt"; then
   echo
   "$out/tmportcheck" || fail=1
else
   fail=1
   echo 'FAILED to build'
   head -20 "$out/port_err.txt"
fi

printf '\ntmselftest ... '
if $CXX $common -o "$out/tmselftest" tests/selftest.cpp src/core/*.cpp src/audio/synth.cpp \
      src/port/apple/win32_base.cpp src/port/wformat.cpp src/port/wpath.cpp $libs 2>"$out/self_err.txt"; then
   echo
   if [ -d mididata ]; then
      "$out/tmselftest" "$(pwd)/mididata" || fail=1
   else
      "$out/tmselftest" || fail=1
   fi
else
   fail=1
   echo 'FAILED to build'
   head -20 "$out/self_err.txt"
fi

if [ "$fail" = 0 ]; then
   echo
   echo "the portable layer and the library hold up on a POSIX desk"
fi
exit $fail
