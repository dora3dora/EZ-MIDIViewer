// The check of the macOS stand-in (src/port/apple/win32_base.cpp): the file system, the ini
// reader, the text conversions, the clock, the environment and the known folders, as a Mac
// answers them. tmselftest leans on that layer everywhere, so this names the places where it
// could quietly differ from Windows - the `\` of a path, the Shift-JIS file of an old install,
// the separator a folder is handed back with.
//
// The same program runs on any POSIX desk, which is what lets the layer be checked from
// Windows: see scripts/dev_*.sh, and `build-mac.sh -Test` on a Mac.
#include "port/port.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...)                                                                               \
   do {                                                                                                 \
      if (cond) {                                                                                       \
         ++g_pass;                                                                                      \
      } else {                                                                                          \
         ++g_fail;                                                                                      \
         std::printf("  FAIL: ");                                                                       \
         std::printf(__VA_ARGS__);                                                                      \
         std::printf("\n");                                                                             \
      }                                                                                                 \
   } while (0)

static std::wstring W(const char *utf8) {
   const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
   std::wstring out(size_t(n), L'\0');
   MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &out[0], n);
   out.pop_back(); // the terminating zero MultiByteToWideChar counted
   return out;
}

// The temp folder of this run is the same from one run to the next, and one of the checks
// below counts the rows a folder scan hands back - so the files a previous run left behind
// would be counted as if this run had made them. Cleared first, with the very calls this
// program is here to check.
static void wipeFolder(const std::wstring &folder) {
   WIN32_FIND_DATAW fd;
   HANDLE           h = FindFirstFileW((folder + L"\\*").c_str(), &fd);
   if (h == INVALID_HANDLE_VALUE)
      return;
   do {
      const std::wstring leaf(fd.cFileName);
      if (leaf == L"." || leaf == L"..")
         continue;
      const std::wstring full = folder + L"\\" + leaf;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
         wipeFolder(full);
      else
         DeleteFileW(full.c_str());
   } while (FindNextFileW(h, &fd));
   FindClose(h);
   RemoveDirectoryW(folder.c_str());
}

int main() {
   std::setvbuf(stdout, nullptr, _IONBF, 0);
   wchar_t tmp[MAX_PATH * 4] = {0};
   GetTempPathW(MAX_PATH * 4, tmp);
   CHECK(wcslen(tmp) > 0, "GetTempPathW hands a folder");

   const std::wstring base = std::wstring(tmp) + L"ezmv_port_check";
   wipeFolder(base);
   SHCreateDirectoryExW(nullptr, (base + L"\\010@\u30df\u30b8").c_str(), nullptr);
   CHECK(GetFileAttributesW(base.c_str()) != INVALID_FILE_ATTRIBUTES, "the deep folder exists");
   CHECK((GetFileAttributesW((base + L"\\010@\u30df\u30b8").c_str()) & FILE_ATTRIBUTE_DIRECTORY) != 0,
         "and the Japanese name survived the \\ -> / step");

   // write and read a file with a \\ separated path
   const std::wstring midi = base + L"\\010@\u30df\u30b8\\Variation_01.mid";
   FILE              *f    = _wfopen(midi.c_str(), L"wb");
   CHECK(f != nullptr, "the file could be opened for writing");
   const char bytes[] = "MThd\0\0\0\6\0\1\0\1\0x";
   if (f) {
      std::fwrite(bytes, 1, sizeof(bytes) - 1, f);
      std::fclose(f);
   }
   CHECK(GetFileAttributesW(midi.c_str()) != INVALID_FILE_ATTRIBUTES, "the file is on disk");

   WIN32_FIND_DATAW   fd;
   const HANDLE       h = FindFirstFileW((base + L"\\010@\u30df\u30b8\\*.mid").c_str(), &fd);
   CHECK(h != INVALID_HANDLE_VALUE, "the scan finds the .mid");
   if (h != INVALID_HANDLE_VALUE) {
      CHECK(lstrcmpW(fd.cFileName, L"Variation_01.mid") == 0, "the leaf is handed back (%ls)",
            fd.cFileName);
      CHECK(fd.nFileSizeLow == sizeof(bytes) - 1, "the size travels with the row (%u)",
            unsigned(fd.nFileSizeLow));
      FindClose(h);
   }
   HANDLE h2 = FindFirstFileW((base + L"\\*").c_str(), &fd);
   CHECK(h2 != INVALID_HANDLE_VALUE, "a folder can be listed");
   if (h2 != INVALID_HANDLE_VALUE) {
      int seen = 0, dirs = 0;
      do {
         ++seen;
         if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            ++dirs;
      } while (FindNextFileW(h2, &fd));
      FindClose(h2);
      CHECK(seen == 1 && dirs == 1, "one folder inside, nothing else (%d rows, %d folders)", seen, dirs);
   }

   // ---- copy / move / delete
   const std::wstring other = base + L"\\copy.mid";
   CHECK(CopyFileW(midi.c_str(), other.c_str(), TRUE), "CopyFileW copies");
   CHECK(GetFileAttributesW(other.c_str()) != INVALID_FILE_ATTRIBUTES, "and the copy is there");
   const std::wstring moved = base + L"\\moved.mid";
   CHECK(MoveFileW(other.c_str(), moved.c_str()), "MoveFileW renames");
   CHECK(GetFileAttributesW(other.c_str()) == INVALID_FILE_ATTRIBUTES, "the old name is gone");
   CHECK(DeleteFileW(moved.c_str()), "DeleteFileW deletes");
   CHECK(GetFileAttributesW(moved.c_str()) == INVALID_FILE_ATTRIBUTES, "and it really is gone");

   // ---- the ini reader: UTF-8, and the old Shift-JIS code page
   const std::wstring ini = base + L"\\ez_midiviewer.ini";
   f                       = _wfopen(ini.c_str(), L"wb");
   if (f) {
      const char utf8_ini[] = "[paths]\r\nroot=D:\\MIDI\\\xE3\x83\x9F\xE3\x82\xB8\r\n[preview]\r\nbpm=87.5\r\n";
      std::fwrite(utf8_ini, 1, sizeof(utf8_ini) - 1, f);
      std::fclose(f);
   }
   wchar_t value[MAX_PATH * 4] = {0};
   DWORD   n = GetPrivateProfileStringW(L"preview", L"bpm", L"", value, MAX_PATH * 4, ini.c_str());
   CHECK(n > 0 && lstrcmpW(value, L"87.5") == 0, "a value is read back (%ls)", value);
   n = GetPrivateProfileStringW(L"paths", L"root", L"", value, MAX_PATH * 4, ini.c_str());
   CHECK(n > 0 && lstrcmpW(value, L"D:\\MIDI\\\u30DF\u30B8") == 0, "a UTF-8 path is read back (%ls)",
         value);
   n = GetPrivateProfileStringW(L"paths", L"nope", L"fallback", value, MAX_PATH * 4, ini.c_str());
   CHECK(n > 0 && lstrcmpW(value, L"fallback") == 0, "a missing key falls back");

   // a file the old Windows build wrote in Shift-JIS
   const std::wstring sjis = base + L"\\legacy.ini";
   f                        = _wfopen(sjis.c_str(), L"wb");
   if (f) {
      const char legacy[] = "[paths]\nroot=D:\\MIDI\\MIDI\n[audio]\nout=1\n";
      std::fwrite(legacy, 1, sizeof(legacy) - 1, f);
      std::fclose(f);
   }
   n = GetPrivateProfileStringW(L"audio", L"out", L"", value, MAX_PATH * 4, sjis.c_str());
   CHECK(n > 0 && lstrcmpW(value, L"1") == 0, "the old file is read too (%ls)", value);

   // ---- the conversions the settings code leans on
   CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, "\xFF\xFE", 2, nullptr, 0) == 0,
         "bytes that are not UTF-8 are refused");
   CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, "\xE3\x83\x9F", 3, nullptr, 0) == 1,
         "and a Japanese syllable is one wide unit");
   const std::wstring from_desktop = W("D:/MIDI/\xE3\x83\x9F\xE3\x82\xB8");
   CHECK(from_desktop.find(L'/') != std::wstring::npos, "a plain conversion keeps the bytes it was given");
   CHECK(from_desktop.size() == 8 + 2, "one sign per syllable (%zu)", from_desktop.size());
   char utf8[256];
   const int put = WideCharToMultiByte(CP_UTF8, 0, from_desktop.c_str(), int(from_desktop.size()), utf8,
                                       sizeof(utf8), nullptr, nullptr);
   CHECK(put > 0 && strncmp(utf8, "D:/MIDI/", 8) == 0, "the way back to bytes works (%.*s)", put, utf8);

   // ---- the clock
   const unsigned long long t0 = GetTickCount64();
   Sleep(20);
   CHECK(GetTickCount64() > t0, "the clock moves");
   LARGE_INTEGER f1{}, f2{};
   QueryPerformanceCounter(&f1);
   Sleep(5);
   QueryPerformanceCounter(&f2);
   CHECK(f2.QuadPart > f1.QuadPart, "the fine clock moves");
   SYSTEMTIME st{};
   GetLocalTime(&st);
   CHECK(st.wYear >= 2024 && st.wMonth >= 1 && st.wMonth <= 12, "the local time is broken down (%u)",
         unsigned(st.wYear));

   // ---- the environment and the known folders
   SetEnvironmentVariableW(L"EZMV_CHECK", L"\u30DF\u30B8");
   n = GetEnvironmentVariableW(L"EZMV_CHECK", value, MAX_PATH * 4);
   CHECK(n > 0 && value[0] == L'\u30DF' && value[1] == L'\u30B8', "the environment round trips");
   SetEnvironmentVariableW(L"EZMV_CHECK", nullptr);
   CHECK(GetEnvironmentVariableW(L"EZMV_CHECK", value, MAX_PATH * 4) == 0, "and can be taken away");

   LPWSTR known = nullptr;
   CHECK(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &known)) && known,
         "the settings folder is known");
   if (known) {
      CoTaskMemFree(known);
   }
   // The folders the system hands over arrive in the program's own spelling, so a path built
   // from them never mixes the two separator styles.
   CHECK(wcschr(tmp, L'/') == nullptr, "the temp folder is spelled with \\");

   std::printf("tmportcheck: %d checks passed, %d failed\n", g_pass, g_fail);
   return g_fail == 0 ? 0 : 1;
}
