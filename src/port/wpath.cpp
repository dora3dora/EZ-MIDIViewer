// The spelling of a path inside this program.
//
// The project keeps one path representation: a std::wstring with `\` between the parts, the way
// it came out of Win32. That is what its own code splits, joins and compares with, and the macOS
// stand-in turns it into `/` only when a POSIX call is made (src/port/apple/win32_base.cpp).
//
// A path that arrives from outside therefore has to be brought into that spelling before it is
// used: the argument of a test run, the folder an NSOpenPanel chose, a file a dragging session
// handed over, the path a CLAP host gave the entry point. On Windows the call changes nothing
// (a Windows path already reads this way), which is what lets the call sites stay single sourced.
#include "port/port.h"

#include <string>

std::wstring ezPathFromDesktop(const std::wstring &path) {
   std::wstring out;
   out.reserve(path.size());
   for (const wchar_t ch : path)
      out.push_back(ch == L'/' ? L'\\' : ch);
   return out;
}
