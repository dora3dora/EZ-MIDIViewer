#!/bin/sh
#
# build-mac.sh - configure, build and check the macOS build of EZ-MIDIViewer.
#
#   ./build-mac.sh                 configure + build (Release)
#   ./build-mac.sh -Debug          build with the debug settings
#   ./build-mac.sh -Test           build, then run tmselftest against mididata
#   ./build-mac.sh -Install        copy ez_midiviewer.clap to ~/Library/CLAP
#   ./build-mac.sh -Clean          throw build-mac/ away first
#   ./build-mac.sh -Arch arm64     build for one architecture (arm64 | x86_64 | universal)
#   ./build-mac.sh -NoBundle       keep the plain .dylib, without the .clap bundle
#
# What it needs: Xcode (or the Command Line Tools), CMake, and a compiler that speaks
# Objective-C++ - which every Xcode install has. Nothing else: the CLAP headers live in
# clap/ of this repository, and the macOS side of the operating system calls is in src/port.
#
# The Windows build has its own script (build.ps1) because it needs the Visual Studio tool
# chain; both read the same CMakeLists.txt, so the two builds cannot drift apart.
set -eu

root=$(cd "$(dirname "$0")" && pwd)
cd "$root"

config=Release
build=build-mac
run_test=0
install=0
clean=0
arch=""
bundle=1

while [ $# -gt 0 ]; do
   case "$1" in
      -Debug|-debug)   config=Debug ;;
      -Test|-test)     run_test=1 ;;
      -Install|-install) install=1 ;;
      -Clean|-clean)   clean=1 ;;
      -Arch|-arch)     shift; arch=${1:-} ;;
      -NoBundle|-nobundle) bundle=0 ;;
      -h|-help|--help)
         sed -n '3,18p' "$0"
         exit 0 ;;
      *)
         echo "unknown option: $1" >&2
         exit 2 ;;
   esac
   shift
done

# ---- the tools ---------------------------------------------------------------
cmake=$(command -v cmake || true)
if [ -z "$cmake" ] && [ -x /opt/homebrew/bin/cmake ]; then cmake=/opt/homebrew/bin/cmake; fi
if [ -z "$cmake" ] && [ -x /usr/local/bin/cmake ]; then cmake=/usr/local/bin/cmake; fi
if [ -z "$cmake" ]; then
   echo "cmake was not found. Install it with:  brew install cmake" >&2
   exit 1
fi
if ! command -v cc >/dev/null 2>&1 && ! xcrun --find clang >/dev/null 2>&1; then
   echo "no compiler. Install the tools with:  xcode-select --install" >&2
   exit 1
fi

ninja=$(command -v ninja || true)
gen=""
if [ -n "$ninja" ]; then gen="-GNinja -DCMAKE_MAKE_PROGRAM=$ninja"; fi

echo "cmake      : $cmake"
echo "generator  : ${ninja:+Ninja}${ninja:-Unix Makefiles}"
echo "build type : $config"
if [ -n "$arch" ]; then echo "arch       : $arch"; fi

# ---- configure + build ------------------------------------------------------
if [ "$clean" = 1 ] && [ -d "$build" ]; then rm -rf "$build"; fi

args="-S . -B $build -DCMAKE_BUILD_TYPE=$config -DEZMV_MAC_BUNDLE=$bundle"
if [ -n "$arch" ] && [ "$arch" != universal ]; then
   args="$args -DCMAKE_OSX_ARCHITECTURES=$arch"
elif [ "$arch" = universal ]; then
   args="$args -DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
fi

# arm64 is what a Mac of today is; a plain x86_64 build still runs under Rosetta.
if [ -z "$arch" ] && [ "$(uname -m)" = "arm64" ]; then
   args="$args -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0"
fi

# shellcheck disable=SC2086
$cmake $args $gen
$cmake --build "$build"

bin="$build/bin"
echo
echo "built:"
ls -1 "$bin" | sed 's/^/   /'

# ---- the checks -------------------------------------------------------------
if [ "$run_test" = 1 ]; then
   if [ -d "$root/mididata" ]; then
      "$bin/tmselftest" "$root/mididata"
   else
      # tmselftest walks a library of MIDI files, and that library is not in the repository.
      # It can be pointed at one of its own:  build-mac/bin/tmselftest "<a folder of .mid>"
      echo "tmselftest skipped: no mididata/ here (the port checks below need none)" >&2
   fi
   if [ -x "$bin/tmportcheck" ]; then
      "$bin/tmportcheck"
   fi
fi

# ---- install ----------------------------------------------------------------
if [ "$install" = 1 ]; then
   target="$HOME/Library/CLAP"
   mkdir -p "$target"
   if [ -d "$bin/ez_midiviewer.clap" ]; then
      rm -rf "$target/ez_midiviewer.clap"
      cp -R "$bin/ez_midiviewer.clap" "$target"
      echo "installed: $target/ez_midiviewer.clap"
   elif [ -f "$bin/libez_midiviewer.dylib" ]; then
      cp -f "$bin/libez_midiviewer.dylib" "$target/ez_midiviewer.clap"
      echo "installed (a plain library): $target/ez_midiviewer.clap"
   else
      echo "nothing was built to install" >&2
      exit 1
   fi
   echo "a host that scans ~/Library/CLAP (REAPER, and the CLAP_PATH variable) finds it there."
fi
