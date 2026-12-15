#include "core/naming.h"

#include "port/port.h" // GetEnvironmentVariableW, or the stand-in of it

namespace tmv {

// The first of `names` that the environment carries. Every override this tool has is
// looked up through here, so one place answers all of them - and a plain known folder
// name (APPDATA, TEMP) can be asked the same way.
std::wstring envValue(std::initializer_list<const wchar_t *> names) {
   for (const wchar_t *name : names) {
      if (!name || !*name)
         continue;
      wchar_t      buf[MAX_PATH * 8] = {0};
      const DWORD  n = GetEnvironmentVariableW(name, buf, DWORD(MAX_PATH * 8) - 2);
      if (n > 0 && n < MAX_PATH * 8)
         return std::wstring(buf, n);
   }
   return std::wstring();
}

} // namespace tmv
