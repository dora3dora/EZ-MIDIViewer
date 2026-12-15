// The wide sprintf of this project: the same call on both desks.
//
// The code is written the Windows way, where `%s` inside a wide format stands for a wide
// string (src/core/notemap.cpp prints L"%s%d" for a key name, the painters do the same for a
// label). The POSIX libraries read that same sign as a byte string, so on a Mac the key name
// of C#2 comes out as C2 - and a kit file written like that loses keys when it is read back.
// The fix is one step in front of vswprintf: put the `l` on the string and character signs
// that have no length modifier of their own, and hand the rest over untouched.
//
// A sign that already carries a modifier (`%ls`, `%zu`, `%lld`) is left exactly as it is, so a
// call that means a byte string can still say so with `%hs` on either desk... except that MSVC
// knows no `%hs`; it reads `%h` as part of the width. Nothing in this project does that.
#include "port/port.h"

#include <cstdarg>
#include <cwchar>
#include <string>

int ezSwprintf(wchar_t *dst, size_t count, const wchar_t *fmt, ...) {
   std::wstring fixed;
   fixed.reserve(64);
   for (const wchar_t *p = fmt; *p; ++p) {
      if (*p != L'%') {
         fixed.push_back(*p);
         continue;
      }
      fixed.push_back(L'%');
      ++p;
      if (*p == L'%') { // the sign for a percent itself
         fixed.push_back(L'%');
         continue;
      }
      // flags, then width, then precision: everything in front of the conversion letter
      while (*p && std::wcschr(L"-+ #0'", *p))
         fixed.push_back(*p++);
      while (*p && (*p == L'*' || (*p >= L'0' && *p <= L'9')))
         fixed.push_back(*p++);
      if (*p == L'.' && p[1]) {
         fixed.push_back(*p++);
         while (*p && (*p == L'*' || (*p >= L'0' && *p <= L'9')))
            fixed.push_back(*p++);
      }
      if (!*p)
         break;
      // A length modifier means the caller already chose what it wants: `%ls` is a wide
      // string on either desk, `%zu`, `%lld` and MSVC's `%I64d` carry no string at all.
      const bool has_modifier = std::wcschr(L"lhjqzLtI", *p) != nullptr;
      if (!has_modifier && (*p == L's' || *p == L'c'))
         fixed.push_back(L'l');
      fixed.push_back(*p);
   }

   va_list ap;
   va_start(ap, fmt);
   const int written = ::vswprintf(dst, count, fixed.c_str(), ap);
   va_end(ap);
   return written;
}
