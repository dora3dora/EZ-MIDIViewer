#!/bin/sh
# make_clap_bundle.sh - wrap a built .dylib in the bundle a CLAP host on macOS expects.
#
#   sh tools/make_clap_bundle.sh <the .dylib> <the .clap to make> <binary name> <version> \
#                                <plug-in id> <vendor>
#
# A CLAP on a Mac is a folder:
#     EZ-MIDIViewer.clap/Contents/Info.plist
#     EZ-MIDIViewer.clap/Contents/MacOS/<binary>
# REAPER and the other CLAP hosts read the bundle out of ~/Library/CLAP or /Library/CLAP.
# The plain .dylib stays where CMake put it, for a host that takes a library directly.
# The plug-in id and the vendor come from src/core/naming.h (CMake reads them there), so the
# Info.plist and the CLAP descriptor cannot say two different things.
set -eu

dylib=${1:?}
bundle=${2:?}
binary=${3:-ez_midiviewer}
version=${4:-0.0.0}
plugin_id=${5:-dev.dora3dora.midi-viewer}
vendor=${6:-dora3dora}

if [ ! -f "$dylib" ]; then
   echo "make_clap_bundle: no such library: $dylib" >&2
   exit 1
fi

rm -rf "$bundle"
mkdir -p "$bundle/Contents/MacOS"

cp "$dylib" "$bundle/Contents/MacOS/$binary"
chmod 755 "$bundle/Contents/MacOS/$binary"   # a host dlopens it: the bit has to be there

cat > "$bundle/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
   <key>CFBundleExecutable</key>      <string>$binary</string>
   <key>CFBundleIdentifier</key>     <string>$plugin_id</string>
   <key>CFBundleName</key>           <string>EZ-MIDIViewer</string>
   <key>CFBundlePackageType</key>    <string>BRPL</string>
   <key>CFBundleShortVersionString</key> <string>$version</string>
   <key>CFBundleVersion</key>        <string>$version</string>
   <key>CFBundleInfoDictionaryVersion</key> <string>6.0</string>
   <key>NSHumanReadableCopyright</key> <string>$vendor</string>
   <key>NSPrincipalClass</key>       <string></string>
   <key>LSMinimumSystemVersion</key> <string>11.0</string>
</dict>
</plist>
PLIST

printf 'BNDLPLIST' > "$bundle/Contents/PkgInfo"

# A bundle a host can load: the binary inside has to be signed, even if only ad hoc, or a
# Mac built for arm64 refuses it ("code signature invalid"). `codesign -s -` is the ad hoc
# signature; a Developer ID signature replaces it for a release.
if command -v codesign >/dev/null 2>&1; then
   codesign --force --sign - --timestamp=none "$bundle" >/dev/null 2>&1 || \
      echo "make_clap_bundle: ad hoc signing failed - the host may refuse the bundle" >&2
fi

echo "bundled: $bundle"
