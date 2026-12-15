#!/bin/sh
# dev_port_signatures.sh - do the macOS definitions match the declarations the shared code
# compiles against?
#
# A member function defined in a .mm with the wrong signature is an error on the Mac
# ("no declaration matches"). A free function is not: it simply becomes an extra overload and
# the name the shared code needs stays undefined. This script puts every declaration of the
# port headers next to the definition of the macOS side so the two can be read against each
# other, and lists the declarations with no definition at all.
#
#   wsl -d Ubuntu bash scripts/dev_port_signatures.sh
cd "$(cd "$(dirname "$0")/.." && pwd)" || exit 1

headers="src/port/apple/win32_base.h src/port/os.h src/dnd/dnd_cocoa.h src/port/apple/d2d_canvas.h src/port/apple/cocoa_view.h"
impls="src/port/apple/win32_base.cpp src/port/apple/os_cocoa.mm src/dnd/dnd_cocoa.mm src/port/apple/d2d_canvas.mm src/gui/gui_cocoa.mm"

tmp=build/port_signatures
rm -rf "$tmp"
mkdir -p "$tmp"

# every declaration: a line in a header that ends with `;` and holds a `(` before it
for h in $headers; do
   grep -nE '^[A-Za-z_].*\(' "$h" | grep -E '\);\s*(const)?;?\s*(//.*)?$' | grep -v '(\*' |
      while IFS=: read -r ln rest; do
         printf '%s\n' "$rest" | tr -s ' ' >> "$tmp/decl.txt"
      done
done

# the name of each declaration, then its definition (if any) in the macOS sources
sed -E 's/\(.*//' "$tmp/decl.txt" | sed -E 's/.*[ >*&]([A-Za-z_~][A-Za-z0-9_]*)$/\1/' |
   grep -vE '^(if|for|while|switch|return|inline|typedef|using|struct|class|enum|namespace|define|case|else|do|DWORD|bool|void|FILE)$' |
   sort -u > "$tmp/names.txt"

missing=0
: > "$tmp/report.txt"
while IFS= read -r name; do
   [ -z "$name" ] && continue
   decls=$(grep -hE "(^|[^A-Za-z0-9_])${name}\(" $headers 2>/dev/null | tr -s ' ')
   defs=$(grep -hnE "^[A-Za-z_].*[^A-Za-z0-9_]${name}\(" $impls 2>/dev/null | tr -s ' ')
   {
      printf '### %s\n' "$name"
      printf '   declared: %s\n' "$(printf '%s' "$decls" | head -1)"
      if [ -n "$defs" ]; then
         printf '   defined : %s\n' "$(printf '%s' "$defs" | head -1)"
      else
         printf '   defined : (none found)\n'
         missing=$((missing + 1))
      fi
   } >> "$tmp/report.txt"
done < "$tmp/names.txt"

echo "$(wc -l < "$tmp/names.txt") declarations checked, $missing without a definition"
echo "side by side: $tmp/report.txt"
