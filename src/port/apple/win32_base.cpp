// The file system, the environment, the clock and the text conversions of the macOS
// stand-in (see src/port/apple/win32_base.h).
//
// Paths inside this program are kept with `\` as their separator - the spelling the whole
// library already uses - and are turned into `/` here, at the only place that touches the
// operating system. Paths that come back from the system (a folder chosen by the user, a
// temp folder, a name read from a directory) get the opposite step, so the program never
// sees the two spellings in one string.
#include "port/apple/win32_base.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#if !defined(_WIN32)
#include <iconv.h> // SHIFT_JIS, for the ini files a Windows build wrote
#include <dlfcn.h> // dladdr: which image this code lives in
#endif

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace {

// ---------------------------------------------------------------- path spelling
// Internal path -> the path the operating system understands.
std::string toNative(const std::wstring &w) {
   std::string out;
   out.reserve(w.size() + 8);
   for (size_t i = 0; i < w.size(); ++i) {
      const uint32_t ch = uint32_t(w[i]);
      if (ch == L'\\') {
         out.push_back('/');
      } else if (ch < 0x80) {
         out.push_back(char(ch));
      } else if (ch < 0x800) {
         out.push_back(char(0xC0 | (ch >> 6)));
         out.push_back(char(0x80 | (ch & 0x3F)));
      } else if (ch < 0x10000) {
         out.push_back(char(0xE0 | (ch >> 12)));
         out.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         out.push_back(char(0x80 | (ch & 0x3F)));
      } else {
         out.push_back(char(0xF0 | (ch >> 18)));
         out.push_back(char(0x80 | ((ch >> 12) & 0x3F)));
         out.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         out.push_back(char(0x80 | (ch & 0x3F)));
      }
   }
   return out;
}

// A path the system handed us -> the spelling the program keeps.
std::wstring fromNative(const std::string &s) {
   std::wstring out;
   out.reserve(s.size());
   size_t         i = 0;
   const uint8_t *p = reinterpret_cast<const uint8_t *>(s.data());
   while (i < s.size()) {
      const uint32_t c = p[i];
      uint32_t       ch;
      size_t         len;
      if (c < 0x80) {
         ch  = c;
         len = 1;
      } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
         ch  = uint32_t((c & 0x1F) << 6) | uint32_t(p[i + 1] & 0x3F);
         len = 2;
      } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
         ch  = uint32_t(c & 0x0F) << 12 | uint32_t(p[i + 1] & 0x3F) << 6 | uint32_t(p[i + 2] & 0x3F);
         len = 3;
      } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
         ch  = uint32_t(c & 0x07) << 18 | uint32_t(p[i + 1] & 0x3F) << 12 | uint32_t(p[i + 2] & 0x3F) << 6 |
               uint32_t(p[i + 3] & 0x3F);
         len = 4;
      } else {
         ch  = L'?';
         len = 1;
      }
      out.push_back(ch == L'/' ? L'\\' : wchar_t(ch));
      i += len;
   }
   return out;
}

// A string the system handed over (an environment variable, a value read from a file):
// decoded as UTF-8, with the separator rule applied so a path keeps the program's spelling.
std::wstring fromUtf8Local(const std::string &s) { return fromNative(s); }

// errno -> the codes the callers compare against.
thread_local DWORD g_last_error = 0;

void setFromErrno() {
   switch (errno) {
      case ENOENT:
         g_last_error = ERROR_FILE_NOT_FOUND;
         break;
      case EACCES:
         g_last_error = ERROR_ACCESS_DENIED;
         break;
      case EEXIST:
         g_last_error = ERROR_ALREADY_EXISTS;
         break;
      default:
         g_last_error = ERROR_PATH_NOT_FOUND;
         break;
   }
}

// Is the tail of `pattern` a wildcard, and does `name` match it? Only `*` and `?` are
// needed: every scan this project runs asks for `*`, `*.mid`, `*.tmmap` or the like.
bool matchesPattern(const std::string &pattern, const std::string &name) {
   size_t p = 0, n = 0;
   size_t star_p = std::string::npos, star_n = 0;
   while (n < name.size()) {
      if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == name[n])) {
         ++p;
         ++n;
      } else if (p < pattern.size() && pattern[p] == '*') {
         star_p = p++;
         star_n = n;
      } else if (star_p != std::string::npos) {
         p = star_p + 1;
         n = ++star_n;
      } else {
         return false;
      }
   }
   while (p < pattern.size() && pattern[p] == '*')
      ++p;
   return p == pattern.size();
}

uint32_t attributesOf(const struct stat &st) {
   uint32_t a = FILE_ATTRIBUTE_NORMAL;
   if (S_ISDIR(st.st_mode))
      a = FILE_ATTRIBUTE_DIRECTORY;
   else if (!(st.st_mode & S_IWUSR))
      a |= FILE_ATTRIBUTE_READONLY;
   if (S_ISLNK(st.st_mode))
      a |= FILE_ATTRIBUTE_REPARSE_POINT;
   return a;
}

std::string homeFolder() {
   const char *h = std::getenv("HOME");
   return (h && *h) ? std::string(h) : std::string("/tmp");
}

std::string appSupportFolder() {
   return homeFolder() + "/Library/Application Support";
}

} // namespace

// ---------------------------------------------------------------- the shapes the header promises
DWORD GetLastError() { return g_last_error; }
void  SetLastError(DWORD code) { g_last_error = code; }

// The cursor a directory scan walks: the names of one folder, matched once, then read out
// a row at a time (the shape FindFirstFileW / FindNextFileW have).
struct FindCursor {
   std::vector<std::string> names;
   std::vector<uint32_t>    attrs;
   std::vector<uint64_t>    sizes;
   size_t                   next = 0;
};

// ---------------------------------------------------------------- files and folders
HANDLE FindFirstFileW(LPCWSTR pattern, WIN32_FIND_DATAW *out) {
   if (!pattern || !out) {
      SetLastError(ERROR_PATH_NOT_FOUND);
      return INVALID_HANDLE_VALUE;
   }
   const std::string native = toNative(pattern);
   const size_t      sep    = native.find_last_of('/');
   const std::string dir    = (sep == std::string::npos) ? std::string(".") : native.substr(0, sep);
   const std::string leaf   = (sep == std::string::npos) ? native : native.substr(sep + 1);

   DIR *d = opendir(dir.c_str());
   if (!d) {
      setFromErrno();
      return INVALID_HANDLE_VALUE;
   }

   FindCursor *cur = new FindCursor();
   for (dirent *e = readdir(d); e; e = readdir(d)) {
      const std::string nm = e->d_name;
      if (nm == "." || nm == "..")
         continue;
      if (!matchesPattern(leaf, nm))
         continue;
      struct stat st;
      const std::string full = dir + "/" + nm;
      if (lstat(full.c_str(), &st) != 0)
         continue;
      cur->names.push_back(nm);
      cur->attrs.push_back(attributesOf(st));
      cur->sizes.push_back(S_ISDIR(st.st_mode) ? 0ull : uint64_t(st.st_size));
   }
   closedir(d);

   if (cur->names.empty()) {
      delete cur;
      SetLastError(ERROR_NO_MORE_FILES);
      return INVALID_HANDLE_VALUE;
   }
   FindNextFileW(HANDLE(cur), out); // the first row, the way Windows hands it out
   return HANDLE(cur);
}

BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW *out) {
   FindCursor *cur = reinterpret_cast<FindCursor *>(find);
   if (!cur || !out)
      return FALSE;
   if (cur->next >= cur->names.size()) {
      SetLastError(ERROR_NO_MORE_FILES);
      return FALSE;
   }
   const std::wstring wide = fromNative(cur->names[cur->next]);
   *out = WIN32_FIND_DATAW{};
   out->dwFileAttributes = cur->attrs[cur->next];
   out->nFileSizeHigh    = DWORD(cur->sizes[cur->next] >> 32);
   out->nFileSizeLow     = DWORD(cur->sizes[cur->next] & 0xFFFFFFFFull);
   size_t put = wide.size();
   if (put >= MAX_PATH)
      put = MAX_PATH - 1;
   for (size_t i = 0; i < put; ++i)
      out->cFileName[i] = wide[i];
   out->cFileName[put] = 0;
   ++cur->next;
   return TRUE;
}

BOOL FindClose(HANDLE find) {
   delete reinterpret_cast<FindCursor *>(find);
   return TRUE;
}

DWORD GetFileAttributesW(LPCWSTR path) {
   if (!path || !*path)
      return INVALID_FILE_ATTRIBUTES;
   struct stat st;
   if (lstat(toNative(path).c_str(), &st) != 0) {
      setFromErrno();
      return INVALID_FILE_ATTRIBUTES;
   }
   SetLastError(ERROR_SUCCESS);
   return attributesOf(st);
}

BOOL DeleteFileW(LPCWSTR path) {
   if (!path)
      return FALSE;
   if (std::remove(toNative(path).c_str()) == 0) {
      SetLastError(ERROR_SUCCESS);
      return TRUE;
   }
   setFromErrno();
   return FALSE;
}

BOOL MoveFileW(LPCWSTR from, LPCWSTR to) {
   if (!from || !to)
      return FALSE;
   const std::string a = toNative(from), b = toNative(to);
   if (std::rename(a.c_str(), b.c_str()) == 0) {
      SetLastError(ERROR_SUCCESS);
      return TRUE;
   }
   if (errno == EXDEV) { // across volumes: copy it, then let go of the original
      if (CopyFileW(from, to, TRUE) && DeleteFileW(from))
         return TRUE;
      return FALSE;
   }
   setFromErrno();
   return FALSE;
}

BOOL CopyFileW(LPCWSTR from, LPCWSTR to, BOOL fail_if_exists) {
   if (!from || !to)
      return FALSE;
   const std::string a = toNative(from), b = toNative(to);
   if (fail_if_exists) {
      struct stat st;
      if (stat(b.c_str(), &st) == 0) {
         SetLastError(ERROR_ALREADY_EXISTS);
         return FALSE;
      }
   }
   FILE *in = std::fopen(a.c_str(), "rb");
   if (!in) {
      setFromErrno();
      return FALSE;
   }
   FILE *out = std::fopen(b.c_str(), "wb");
   if (!out) {
      std::fclose(in);
      setFromErrno();
      return FALSE;
   }
   std::vector<char> buf(64 * 1024);
   bool              bad = false;
   while (true) {
      const size_t got = std::fread(buf.data(), 1, buf.size(), in);
      if (got == 0)
         break;
      if (std::fwrite(buf.data(), 1, got, out) != got) {
         bad = true;
         break;
      }
   }
   // the error flags have to be read before the streams are closed: after fclose the
   // object is gone, and asking it anything is a lie
   const bool read_bad  = std::ferror(in) != 0;
   const bool write_bad = std::ferror(out) != 0;
   std::fclose(in);
   std::fclose(out);
   if (bad || read_bad || write_bad) {
      std::remove(b.c_str());
      SetLastError(ERROR_PATH_NOT_FOUND);
      return FALSE;
   }
   SetLastError(ERROR_SUCCESS);
   return TRUE;
}

BOOL CreateDirectoryW(LPCWSTR path, void *security) {
   (void)security;
   if (!path)
      return FALSE;
   if (mkdir(toNative(path).c_str(), 0777) == 0) {
      SetLastError(ERROR_SUCCESS);
      return TRUE;
   }
   setFromErrno();
   return FALSE;
}

BOOL RemoveDirectoryW(LPCWSTR path) {
   if (!path)
      return FALSE;
   if (rmdir(toNative(path).c_str()) == 0) {
      SetLastError(ERROR_SUCCESS);
      return TRUE;
   }
   setFromErrno();
   return FALSE;
}

// Every folder of the path, from the root down - what SHCreateDirectoryExW means, and what
// the settings folder / preset folder / export folder all rely on.
DWORD SHCreateDirectoryExW(HWND owner, LPCWSTR path, void *security) {
   (void)owner;
   (void)security;
   if (!path || !*path)
      return ERROR_PATH_NOT_FOUND;
   const std::string native = toNative(path);
   std::string       built;
   for (size_t i = 0; i < native.size(); ++i) {
      const char c = native[i];
      if (c != '/') {
         built.push_back(c);
         continue;
      }
      if (built.empty()) {
         built.push_back('/');
         continue;
      }
      struct stat st;
      if (stat(built.c_str(), &st) == 0) {
         if (!S_ISDIR(st.st_mode))
            return ERROR_PATH_NOT_FOUND;
      } else if (mkdir(built.c_str(), 0777) != 0 && errno != EEXIST) {
         setFromErrno();
         return g_last_error;
      }
      built.push_back('/');
   }
   struct stat st;
   if (stat(native.c_str(), &st) == 0)
      return S_ISDIR(st.st_mode) ? ERROR_SUCCESS : ERROR_PATH_NOT_FOUND;
   if (mkdir(native.c_str(), 0777) != 0 && errno != EEXIST) {
      setFromErrno();
      return g_last_error;
   }
   SetLastError(ERROR_SUCCESS);
   return ERROR_SUCCESS;
}

// ---------------------------------------------------------------- the folders of the system
DWORD GetTempPathW(DWORD buffer_chars, LPWSTR buffer) {
   if (!buffer || buffer_chars < 2)
      return 0;
   const char *t = std::getenv("TMPDIR");
   std::string   s = (t && *t) ? std::string(t) : std::string("/tmp");
   if (s.empty() || s.back() != '/')
      s.push_back('/');
   const std::wstring wide = fromNative(s);
   const size_t       room = size_t(buffer_chars) - 1;
   const size_t       put  = wide.size() < room ? wide.size() : room;
   for (size_t i = 0; i < put; ++i)
      buffer[i] = wide[i];
   buffer[put] = 0;
   return DWORD(put);
}

const KNOWNFOLDERID FOLDERID_RoamingAppData = 1;
const KNOWNFOLDERID FOLDERID_LocalAppData  = 2;

HRESULT SHGetKnownFolderPath(KNOWNFOLDERID id, DWORD flags, HANDLE token, LPWSTR *out) {
   (void)flags;
   (void)token;
   if (!out)
      return E_INVALIDARG;
   if (id != FOLDERID_RoamingAppData && id != FOLDERID_LocalAppData)
      return E_INVALIDARG;
   // ~/Library/Application Support: the folder that roves with the person on a Mac, and the
   // one a sandboxed host rewrites to its own container - which is exactly what a plug-in
   // inside that host wants to write into.
   const std::wstring wide = fromNative(homeFolder() + "/Library/Application Support");
   LPWSTR             buf  = new WCHAR[wide.size() + 1];
   for (size_t i = 0; i < wide.size(); ++i)
      buf[i] = wide[i];
   buf[wide.size()] = 0;
   *out             = buf;
   return S_OK;
}

// Only ever handed back a block SHGetKnownFolderPath allocated with new[].
void CoTaskMemFree(const void *ptr) { delete[] static_cast<LPWSTR>(const_cast<void *>(ptr)); }

DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buffer, DWORD buffer_chars) {
   if (!name)
      return 0;
   const char *v = std::getenv(toNative(name).c_str());
   if (!v)
      return 0;
   const std::wstring wide = fromUtf8Local(v);
   if (!buffer || buffer_chars == 0)
      return DWORD(wide.size() + 1);
   const size_t room = size_t(buffer_chars) - 1;
   const size_t put  = wide.size() < room ? wide.size() : room;
   for (size_t i = 0; i < put; ++i)
      buffer[i] = wide[i];
   buffer[put] = 0;
   if (wide.size() > room)
      return DWORD(wide.size() + 1); // the caller's buffer was too small, like Windows
   return DWORD(put);
}

// The folder the process was started in, in the program's own spelling.
DWORD GetCurrentDirectoryW(DWORD buffer_chars, LPWSTR buffer) {
   if (!buffer || buffer_chars < 2)
      return 0;
   char  cwd[4096];
   if (!getcwd(cwd, sizeof(cwd) - 1))
      return 0;
   const std::wstring wide = fromUtf8Local(cwd);
   const size_t       room = size_t(buffer_chars) - 1;
   const size_t       put  = wide.size() < room ? wide.size() : room;
   for (size_t i = 0; i < put; ++i)
      buffer[i] = wide[i];
   buffer[put] = 0;
   return DWORD(put);
}

// The image this code was loaded from. `module` is ignored: a stand-in only ever knows the
// program it runs inside, which is what a test tool asks for.
DWORD GetModuleFileNameW(HMODULE module, LPWSTR buffer, DWORD buffer_chars) {
   (void)module;
   if (!buffer || buffer_chars < 2)
      return 0;
   Dl_info info;
   std::memset(&info, 0, sizeof(info));
   std::string path;
   if (dladdr(reinterpret_cast<const void *>(&GetModuleFileNameW), &info) && info.dli_fname)
      path = info.dli_fname;
   if (path.empty()) {
      char link[4096];
      const ssize_t n = readlink("/proc/self/exe", link, sizeof(link) - 1);
      if (n > 0) {
         link[n] = 0;
         path    = link;
      }
   }
   if (path.empty())
      return 0;
   const std::wstring wide = fromUtf8Local(path);
   const size_t       room = size_t(buffer_chars) - 1;
   const size_t       put  = wide.size() < room ? wide.size() : room;
   for (size_t i = 0; i < put; ++i)
      buffer[i] = wide[i];
   buffer[put] = 0;
   return DWORD(put);
}

BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value) {
   if (!name)
      return FALSE;
   const std::string key = toNative(name);
   if (!value) {
      unsetenv(key.c_str());
      return TRUE;
   }
   if (setenv(key.c_str(), toNative(value).c_str(), 1) != 0) {
      SetLastError(ERROR_PATH_NOT_FOUND);
      return FALSE;
   }
   return TRUE;
}

// The debugger log has no twin here: a plug-in's lines go where the host's own log goes, so
// the standard error carries them (and a host that captures it can show them).
void OutputDebugStringA(LPCSTR line) {
   if (!line || !*line)
      return;
   std::fputs(line, stderr);
   std::fflush(stderr);
}

void OutputDebugStringW(LPCWSTR line) {
   if (!line)
      return;
   std::string utf8;
   for (const wchar_t ch : std::wstring(line))
      utf8.push_back(ch < 0x80 ? char(ch) : char('?'));
   OutputDebugStringA(utf8.c_str());
}

// The old Windows route for the settings ini. Only the reading of a file written by a build
// of before still asks for it, so a plain section / key scan is all it takes: the value is
// handed back as it stands in the file, quotes and the trailing comment aside.
DWORD GetPrivateProfileStringW(LPCWSTR section, LPCWSTR key, LPCWSTR fallback, LPWSTR buffer,
                               DWORD buffer_chars, LPCWSTR file) {
   const size_t room = buffer && buffer_chars ? size_t(buffer_chars) - 1 : 0;
   auto         put  = [&](const std::wstring &value) -> DWORD {
      if (!buffer || !room)
         return 0;
      const size_t n = value.size() < room ? value.size() : room;
      for (size_t i = 0; i < n; ++i)
         buffer[i] = value[i];
      buffer[n] = 0;
      return DWORD(n);
   };

   if (!file || !section || !key)
      return put(fallback ? fallback : L"");

   FILE *f = _wfopen(file, L"rb");
   if (!f)
      return put(fallback ? fallback : L"");

   std::vector<char> raw;
   char              chunk[4096];
   while (true) {
      const size_t got = std::fread(chunk, 1, sizeof(chunk), f);
      if (!got)
         break;
      raw.insert(raw.end(), chunk, chunk + got);
   }
   std::fclose(f);

   std::string text(raw.begin(), raw.end());
   if (text.size() >= 3 && uint8_t(text[0]) == 0xEF && uint8_t(text[1]) == 0xBB && uint8_t(text[2]) == 0xBF)
      text = text.substr(3);

   std::wstring wanted_section(section);
   std::wstring wanted_key(key);
   std::wstring current;
   bool         in_section = false;

   size_t at = 0;
   while (at <= text.size()) {
      size_t nl = text.find('\n', at);
      if (nl == std::string::npos)
         nl = text.size();
      std::string line = text.substr(at, nl - at);
      at               = nl + 1;
      while (!line.empty() && (line.back() == '\r'))
         line.pop_back();

      const std::wstring wide = fromUtf8Local(line);
      size_t             b    = 0;
      while (b < wide.size() && (wide[b] == L' ' || wide[b] == L'\t'))
         ++b;
      if (b >= wide.size() || wide[b] == L';' || wide[b] == L'#')
         continue;
      if (wide[b] == L'[') {
         const size_t e = wide.find(L']', b);
         current     = wide.substr(b + 1, (e == std::wstring::npos ? wide.size() : e) - b - 1);
         in_section = _wcsicmp(current.c_str(), wanted_section.c_str()) == 0;
         continue;
      }
      if (!in_section)
         continue;
      const size_t eq = wide.find(L'=', b);
      if (eq == std::wstring::npos)
         continue;
      std::wstring name = wide.substr(b, eq - b);
      while (!name.empty() && (name.back() == L' ' || name.back() == L'\t'))
         name.pop_back();
      if (_wcsicmp(name.c_str(), wanted_key.c_str()) != 0)
         continue;
      std::wstring value = wide.substr(eq + 1);
      size_t       v     = 0;
      while (v < value.size() && (value[v] == L' ' || value[v] == L'\t'))
         ++v;
      value = value.substr(v);
      if (!value.empty() && (value.front() == L'"')) {
         const size_t e = value.find(L'"', 1);
         value        = (e == std::wstring::npos) ? value.substr(1) : value.substr(1, e - 1);
      } else {
         const size_t semi = value.find(L';');
         if (semi != std::wstring::npos)
            value = value.substr(0, semi);
         while (!value.empty() && (value.back() == L' ' || value.back() == L'\t'))
            value.pop_back();
      }
      return put(value);
   }
   return put(fallback ? fallback : L"");
}


// ---------------------------------------------------------------- text
namespace {

// A strict UTF-8 reader: `0` when the bytes are not UTF-8 at all, which is how the settings
// code decides whether an ini was written as UTF-8 or in the old ANSI code page.
size_t utf8ToWide(const char *src, size_t n, std::wstring *out, bool strict) {
   size_t          i = 0, count = 0;
   const uint8_t  *p = reinterpret_cast<const uint8_t *>(src);
   while (i < n) {
      const uint32_t c = p[i];
      uint32_t       ch;
      size_t         len;
      if (c < 0x80) {
         ch  = c;
         len = 1;
      } else if ((c & 0xE0) == 0xC0 && i + 1 < n && (p[i + 1] & 0xC0) == 0x80) {
         ch  = uint32_t(c & 0x1F) << 6 | uint32_t(p[i + 1] & 0x3F);
         len = 2;
         if (ch < 0x80)
            len = 0;
      } else if ((c & 0xF0) == 0xE0 && i + 2 < n && (p[i + 1] & 0xC0) == 0x80 && (p[i + 2] & 0xC0) == 0x80) {
         ch  = uint32_t(c & 0x0F) << 12 | uint32_t(p[i + 1] & 0x3F) << 6 | uint32_t(p[i + 2] & 0x3F);
         len = 3;
         if (ch < 0x800)
            len = 0;
      } else if ((c & 0xF8) == 0xF0 && i + 3 < n && (p[i + 1] & 0xC0) == 0x80 && (p[i + 2] & 0xC0) == 0x80 &&
                 (p[i + 3] & 0xC0) == 0x80) {
         ch  = uint32_t(c & 0x07) << 18 | uint32_t(p[i + 1] & 0x3F) << 12 | uint32_t(p[i + 2] & 0x3F) << 6 |
               uint32_t(p[i + 3] & 0x3F);
         len = 4;
         if (ch < 0x10000 || ch > 0x10FFFF)
            len = 0;
      } else {
         len = 0;
      }
      if (!len) {
         if (strict)
            return 0;
         if (out)
            out->push_back(L'?');
         ++i;
         ++count;
         continue;
      }
      if (out)
         out->push_back(wchar_t(ch));
      i += len;
      ++count;
   }
   return count;
}

// The old ANSI code page this project has to read: Shift-JIS, the one the inis and the
// library names of a Japanese Windows wear. iconv knows it; a Mac without -liconv simply
// keeps the bytes, which is good enough for plain ASCII names.
std::string ansiToUtf8(const char *src, size_t n);

} // namespace

int MultiByteToWideChar(UINT code_page, DWORD flags, const char *src, int src_chars, LPWSTR dst, int dst_chars) {
   if (!src && !dst)
      return 0;
   // src_chars < 0 means "up to and including the terminating zero", like Windows: that zero
   // is part of the count, and a wide zero is written for it.
   const bool   include_nul = src_chars < 0;
   const size_t n           = include_nul ? std::strlen(src) + 1 : size_t(src_chars);

   std::wstring wide;
   if (code_page == CP_UTF8) {
      if (!utf8ToWide(src, n, &wide, (flags & MB_ERR_INVALID_CHARS) != 0))
         return 0;
   } else {
      const std::string utf8 = ansiToUtf8(src, n);
      if (!utf8ToWide(utf8.data(), utf8.size(), &wide, false))
         return 0;
   }

   if (!dst)
      return int(wide.size());
   const size_t put = wide.size() < size_t(dst_chars) ? wide.size() : size_t(dst_chars);
   for (size_t i = 0; i < put; ++i)
      dst[i] = wide[i];
   return int(put);
}

int WideCharToMultiByte(UINT code_page, DWORD flags, LPCWSTR src, int src_chars, char *dst, int dst_chars,
                        const char *unused_default, BOOL *used_default) {
   (void)flags;
   (void)unused_default;
   if (used_default)
      *used_default = FALSE;
   if (!src)
      return 0;
   const size_t n = (src_chars < 0) ? std::wcslen(src) + 1 : size_t(src_chars);

   std::string out;
   out.reserve(n + 8);
   for (size_t i = 0; i < n; ++i) {
      const uint32_t ch = uint32_t(src[i]);
      if (ch == 0) {
         if (src_chars < 0)
            out.push_back('\0'); // the terminating zero is part of the count, like Windows
         break;
      }
      if (ch < 0x80) {
         out.push_back(char(ch));
      } else if (ch < 0x800) {
         out.push_back(char(0xC0 | (ch >> 6)));
         out.push_back(char(0x80 | (ch & 0x3F)));
      } else if (ch < 0x10000) {
         out.push_back(char(0xE0 | (ch >> 12)));
         out.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         out.push_back(char(0x80 | (ch & 0x3F)));
      } else {
         out.push_back(char(0xF0 | (ch >> 18)));
         out.push_back(char(0x80 | ((ch >> 12) & 0x3F)));
         out.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         out.push_back(char(0x80 | (ch & 0x3F)));
      }
   }
   (void)code_page; // the only target this project writes is UTF-8
   if (!dst)
      return int(out.size());
   const size_t put = out.size() < size_t(dst_chars) ? out.size() : size_t(dst_chars);
   for (size_t i = 0; i < put; ++i)
      dst[i] = out[i];
   return int(put);
}

namespace {

// Shift-JIS (the old ANSI code page this project has to read) into UTF-8. iconv knows the
// table; without it the bytes are kept as they stand, which still carries a plain ASCII ini.
std::string ansiToUtf8(const char *src, size_t n) {
   std::string out;
   if (!src || !n)
      return out;

#if defined(__APPLE__) || defined(__linux__)
   iconv_t cv = iconv_open("UTF-8", "SHIFT_JIS");
   if (cv != (iconv_t)-1) {
      std::vector<char> dst(n * 4 + 16);
      char             *in  = const_cast<char *>(src);
      size_t            left = n;
      char             *op  = dst.data();
      size_t            room = dst.size();
      if (iconv(cv, &in, &left, &op, &room) != (size_t)-1) {
         const size_t put = dst.size() - room;
         iconv_close(cv);
         return std::string(dst.data(), put);
      }
      iconv_close(cv);
   }
#endif
   out.assign(src, n);
   return out;
}

} // namespace

// ---------------------------------------------------------------- the wide file open
FILE *_wfopen(LPCWSTR path, LPCWSTR mode) {
   if (!path || !mode)
      return nullptr;
   std::string m;
   for (const wchar_t ch : std::wstring(mode))
      m.push_back(char(ch));
   return std::fopen(toNative(path).c_str(), m.c_str());
}

int _fseeki64(FILE *f, long long off, int origin) {
   return fseeko(f, off_t(off), origin);
}

long long _ftelli64(FILE *f) { return (long long)ftello(f); }

// ---------------------------------------------------------------- the clock
unsigned long long GetTickCount64() {
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   const unsigned long long sec  = (unsigned long long)ts.tv_sec;
   const unsigned long long nsec = (unsigned long long)ts.tv_nsec;
   return sec * 1000ull + nsec / 1000000ull;
}

DWORD GetTickCount() { return DWORD(GetTickCount64() & 0xFFFFFFFFull); }

namespace {
void breakDown(time_t when, SYSTEMTIME *out) {
   struct tm parts;
   localtime_r(&when, &parts);
   out->wYear         = WORD(parts.tm_year + 1900);
   out->wMonth        = WORD(parts.tm_mon + 1);
   out->wDayOfWeek    = WORD(parts.tm_wday);
   out->wDay          = WORD(parts.tm_mday);
   out->wHour         = WORD(parts.tm_hour);
   out->wMinute       = WORD(parts.tm_min);
   out->wSecond       = WORD(parts.tm_sec);
   out->wMilliseconds = 0;
}
} // namespace

void GetLocalTime(SYSTEMTIME *out) {
   if (!out)
      return;
   *out = SYSTEMTIME{};
   breakDown(std::time(nullptr), out);
}

void GetSystemTime(SYSTEMTIME *out) {
   if (!out)
      return;
   *out        = SYSTEMTIME{};
   const time_t now = std::time(nullptr);
   struct       tm parts;
   gmtime_r(&now, &parts);
   out->wYear      = WORD(parts.tm_year + 1900);
   out->wMonth     = WORD(parts.tm_mon + 1);
   out->wDayOfWeek = WORD(parts.tm_wday);
   out->wDay       = WORD(parts.tm_mday);
   out->wHour      = WORD(parts.tm_hour);
   out->wMinute    = WORD(parts.tm_min);
   out->wSecond    = WORD(parts.tm_sec);
}

BOOL QueryPerformanceCounter(LARGE_INTEGER *out) {
   if (!out)
      return FALSE;
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   out->QuadPart = int64_t(ts.tv_sec) * 1000000000ll + int64_t(ts.tv_nsec);
   return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER *out) {
   if (!out)
      return FALSE;
   out->QuadPart = 1000000000ll;
   return TRUE;
}

void Sleep(DWORD milliseconds) {
   struct timespec ts;
   ts.tv_sec  = time_t(milliseconds / 1000u);
   ts.tv_nsec = long((milliseconds % 1000u) * 1000000ul);
   nanosleep(&ts, nullptr);
}

void SleepEx(DWORD milliseconds, BOOL alertable) {
   (void)alertable;
   Sleep(milliseconds);
}

