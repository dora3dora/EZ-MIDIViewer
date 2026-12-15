// The Win32 vocabulary this project uses, for the platforms that have none.
//
// Every name below is answered by src/port/apple/win32_base.cpp (files, folders, the
// environment, the clock, ini reading) or by src/port/apple/shell_cocoa.mm (the handful
// of calls that want the desktop: the file manager, the pointer, the modifier keys).
// The point is not to emulate Windows: it is to keep core/, plugin/ and gui/ unaware of
// the operating system underneath, so one source tree builds the .clap of both.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <string>

// ---------------------------------------------------------------- the scalar shapes
typedef void      *HANDLE;
typedef void      *HWND;
typedef void      *HINSTANCE;
typedef void      *HMODULE;
typedef void      *HDC;
typedef void      *HGLOBAL;
typedef uint8_t    BYTE;
typedef uint16_t   WORD;
typedef uint32_t   DWORD;
typedef uint32_t   DWORD32;
typedef uint64_t   DWORD64;
typedef uint32_t   UINT32;
typedef int32_t    INT32;
typedef uint64_t   UINT64;
typedef uint64_t   ULONGLONG;
typedef intptr_t   LONG_PTR;
typedef uintptr_t  ULONG_PTR;
typedef float      FLOAT;
typedef int32_t    LONG;
typedef uint32_t   UINT;
typedef int16_t    SHORT;
typedef int32_t    HRESULT;
typedef wchar_t    WCHAR;
typedef WCHAR     *LPWSTR;
typedef const WCHAR *LPCWSTR;
typedef void      *LPVOID;
typedef const void *LPCVOID;
// BOOL is not this project's to invent on a Mac: objc.h already hands out that name, as a
// `bool` on Apple Silicon and as a `signed char` elsewhere. The stand-in keeps that very
// shape - a BOOL function declared here (a .cpp of the shared code) and answered in a .mm
// of the port has to reach the linker under one name, or the plug-in will not link.
#if defined(__OBJC__)
#include <objc/objc.h> // the BOOL of the runtime this file is compiled for
#elif defined(__arm64__) || defined(__aarch64__)
typedef bool       BOOL;
#else
typedef signed char BOOL;
#endif
typedef uintptr_t  WPARAM;
typedef intptr_t   LPARAM;
typedef intptr_t   LRESULT;
typedef uint32_t   COLORREF;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

// The path lengths the Win32 side of the project sizes its buffers with. Paths are kept
// in std::wstring wherever they travel, so this only bounds the C style buffers.
#ifndef MAX_PATH
#define MAX_PATH 260
#endif

#define RGB(r, g, b)                                                                                               \
   ((COLORREF)(((BYTE)(r)) | ((COLORREF)((BYTE)(g)) << 8) | ((COLORREF)((BYTE)(b)) << 16)))

// ---------------------------------------------------------------- results
#define S_OK ((HRESULT)0x00000000L)
#define S_FALSE ((HRESULT)0x00000001L)
#define E_FAIL ((HRESULT)(int32_t)0x80004005L)
#define E_INVALIDARG ((HRESULT)(int32_t)0x80070057L)
#define E_NOINTERFACE ((HRESULT)(int32_t)0x80004002L)
#define E_NOTIMPL ((HRESULT)(int32_t)0x80004001L)

inline bool SUCCEEDED(HRESULT hr) { return hr >= 0; }
inline bool FAILED(HRESULT hr) { return hr < 0; }

// The codes the settings code and the drag code compare against. The file system calls
// here set them with SetLastError().
#define ERROR_SUCCESS 0x00000000L
#define ERROR_FILE_NOT_FOUND 0x00000002L
#define ERROR_PATH_NOT_FOUND 0x00000003L
#define ERROR_ALREADY_EXISTS 0x000000B7L
#define ERROR_NO_MORE_FILES 0x00000018L
#define ERROR_SHARING_VIOLATION 0x00000020L
#define ERROR_LOCK_VIOLATION 0x00000021L
#define ERROR_ACCESS_DENIED 0x00000005L

DWORD GetLastError();
void  SetLastError(DWORD code);

// ---------------------------------------------------------------- geometry
struct POINT {
   LONG x = 0;
   LONG y = 0;
};
struct SIZE {
   LONG cx = 0;
   LONG cy = 0;
};
struct RECT {
   LONG left   = 0;
   LONG top    = 0;
   LONG right  = 0;
   LONG bottom = 0;
};

// ---------------------------------------------------------------- the file system
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

#define FILE_ATTRIBUTE_READONLY 0x00000001L
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010L
#define FILE_ATTRIBUTE_ARCHIVE 0x00000020L
#define FILE_ATTRIBUTE_NORMAL 0x00000080L
#define FILE_ATTRIBUTE_HIDDEN 0x00000002L
#define FILE_ATTRIBUTE_REPARSE_POINT 0x00000400L

struct FILETIME {
   DWORD dwLowDateTime  = 0;
   DWORD dwHighDateTime = 0;
};

// The record a directory scan hands back. cFileName is the leaf on its own, exactly like
// on Windows, so every caller that joins it to a folder keeps working.
struct WIN32_FIND_DATAW {
   DWORD    dwFileAttributes   = 0;
   FILETIME ftLastWriteTime    = {};
   DWORD    nFileSizeHigh      = 0;
   DWORD    nFileSizeLow       = 0;
   WCHAR    cFileName[MAX_PATH]      = {};
   WCHAR    cAlternateFileName[14]   = {};
};

HANDLE FindFirstFileW(LPCWSTR pattern, WIN32_FIND_DATAW *out);
BOOL   FindNextFileW(HANDLE find, WIN32_FIND_DATAW *out);
BOOL   FindClose(HANDLE find);

DWORD  GetFileAttributesW(LPCWSTR path);
BOOL   DeleteFileW(LPCWSTR path);
BOOL   MoveFileW(LPCWSTR from, LPCWSTR to);
BOOL   CopyFileW(LPCWSTR from, LPCWSTR to, BOOL fail_if_exists);
BOOL   CreateDirectoryW(LPCWSTR path, void *security);
BOOL   RemoveDirectoryW(LPCWSTR path);
// Creates the folder and every folder above it. ERROR_SUCCESS / ERROR_ALREADY_EXISTS.
DWORD  SHCreateDirectoryExW(HWND owner, LPCWSTR path, void *security);

// The temp folder, with a trailing separator, the way GetTempPathW writes it.
DWORD GetTempPathW(DWORD buffer_chars, LPWSTR buffer);

// The folder the settings and the presets live in (%APPDATA% on Windows).
typedef int KNOWNFOLDERID;
extern const KNOWNFOLDERID FOLDERID_RoamingAppData;
extern const KNOWNFOLDERID FOLDERID_LocalAppData;
HRESULT SHGetKnownFolderPath(KNOWNFOLDERID id, DWORD flags, HANDLE token, LPWSTR *out);
void    CoTaskMemFree(const void *ptr);

// ---------------------------------------------------------------- the environment
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buffer, DWORD buffer_chars);
// The folder the process was started in.
DWORD GetCurrentDirectoryW(DWORD buffer_chars, LPWSTR buffer);
// The image this code lives in: the .exe of a test tool, or the .clap of a plug-in. A null
// module means "the program itself", like on Windows.
DWORD GetModuleFileNameW(HMODULE module, LPWSTR buffer, DWORD buffer_chars);
// The environment of this process.
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value);
// The log a debugger watches. On a Mac the same line goes to the standard error, which is
// where the log of a plug-in loaded by a host shows up when the host writes one out.
typedef char        CHAR;
typedef CHAR       *LPSTR;
typedef const CHAR *LPCSTR;
void OutputDebugStringA(LPCSTR line);
void OutputDebugStringW(LPCWSTR line);
// The ini reader the old Windows route used; only the fallback path still asks for it.
DWORD GetPrivateProfileStringW(LPCWSTR section, LPCWSTR key, LPCWSTR fallback, LPWSTR buffer,
                               DWORD buffer_chars, LPCWSTR file);


// ---------------------------------------------------------------- text
// wchar_t is UTF-32 here, and every name this tool meets lives in the BMP, so one wide
// unit is one character; the conversion needs no surrogate pairs.
#define CP_UTF8 65001
#define CP_ACP 0 // the legacy ANSI code page: Shift-JIS, the one the old ini files wear
#define MB_ERR_INVALID_CHARS 0x00000008

int MultiByteToWideChar(UINT code_page, DWORD flags, const char *src, int src_chars, LPWSTR dst,
                        int dst_chars);
int WideCharToMultiByte(UINT code_page, DWORD flags, LPCWSTR src, int src_chars, char *dst,
                        int dst_chars, const char *unused_default, BOOL *used_default);

// The case insensitive compares the library code leans on. Windows spells them with a
// leading underscore; C++ has towlower, which is all they need.
inline int _wcsicmp(LPCWSTR a, LPCWSTR b) {
   for (; *a && *b; ++a, ++b) {
      const wint_t ca = std::towlower(*a), cb = std::towlower(*b);
      if (ca != cb)
         return ca < cb ? -1 : 1;
   }
   if (*a)
      return 1;
   if (*b)
      return -1;
   return 0;
}
inline int _wcsnicmp(LPCWSTR a, LPCWSTR b, size_t n) {
   for (size_t i = 0; i < n; ++i) {
      const wint_t ca = std::towlower(a[i]), cb = std::towlower(b[i]);
      if (ca != cb)
         return ca < cb ? -1 : 1;
      if (!ca)
         return 0;
   }
   return 0;
}
inline int _stricmp(const char *a, const char *b) {
   for (; *a && *b; ++a, ++b) {
      const wint_t ca = std::towlower((unsigned char)*a), cb = std::towlower((unsigned char)*b);
      if (ca != cb)
         return ca < cb ? -1 : 1;
   }
   if (*a)
      return 1;
   if (*b)
      return -1;
   return 0;
}

// The compare helpers of Windows: the code compares paths with them in a few places.
inline int lstrcmpW(LPCWSTR a, LPCWSTR b) { return std::wcscmp(a, b); }
inline int lstrcmpiW(LPCWSTR a, LPCWSTR b) { return _wcsicmp(a, b); }
inline size_t lstrlenW(LPCWSTR a) { return std::wcslen(a); }

// The wide-open of _wfopen, with the `\` -> `/` step this stand-in owns.
FILE *_wfopen(LPCWSTR path, LPCWSTR mode);
int       _fseeki64(FILE *f, long long off, int origin);
long long _ftelli64(FILE *f);

// ---------------------------------------------------------------- the clock
unsigned long long GetTickCount64();
DWORD              GetTickCount();

// The broken-down local time, the shape the export file name is built from.
struct SYSTEMTIME {
   WORD wYear         = 0;
   WORD wMonth        = 0;
   WORD wDayOfWeek    = 0;
   WORD wDay          = 0;
   WORD wHour         = 0;
   WORD wMinute       = 0;
   WORD wSecond       = 0;
   WORD wMilliseconds = 0;
};
void GetLocalTime(SYSTEMTIME *out);
void GetSystemTime(SYSTEMTIME *out);

struct LARGE_INTEGER {
   int64_t QuadPart;
};
BOOL QueryPerformanceCounter(LARGE_INTEGER *out);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *out);
void Sleep(DWORD milliseconds);
void SleepEx(DWORD milliseconds, BOOL alertable);

// ---------------------------------------------------------------- the desktop
// The pointer, the modifier keys and the drag threshold: the few things the window code
// asks the desktop about. shell_cocoa.mm answers them.
BOOL GetCursorPos(POINT *out);
SHORT GetKeyState(int virtual_key);
int   GetSystemMetrics(int index);
DWORD GetDoubleClickTime();

#define SM_CXDRAG 68
#define SM_CYDRAG 69

// One notch of the mouse wheel, in the units the wheel messages carry. The cocoa window
// layer turns the scroll deltas of a trackpad into this same scale.
#define WHEEL_DELTA 120

// The mouse pointer this window asks for. The Windows names stay as the spelling the
// painters use; the macOS side turns each one into the cursor it has for it.
#define IDC_ARROW L"arrow"
#define IDC_IBEAM L"ibeam"
#define IDC_HAND L"hand"
#define IDC_SIZEWE L"sizewe"
#define IDC_SIZENS L"sizens"
#define IDC_SIZEALL L"sizeall"
#define IDC_SIZENWSE L"sizenwse"
#define IDC_CROSS L"cross"
#define IDC_WAIT L"wait"
#define IDC_NO L"nonsense"

// The virtual keys the window's keyboard handling switches on. The values match Windows
// so that the character keys ('A', '0', ...) keep their own code, and the cocoa layer
// turns an NSEvent into one of these.
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_CANCEL 0x03
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_CLEAR 0x0C
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_SELECT 0x29
#define VK_PRINT 0x2A
#define VK_EXECUTE 0x2B
#define VK_SNAPSHOT 0x2C
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_HELP 0x2F
#define VK_LWIN 0x5B
#define VK_RWIN 0x5C
#define VK_APPS 0x5D
#define VK_NUMPAD0 0x60
#define VK_NUMPAD9 0x69
#define VK_MULTIPLY 0x6A
#define VK_ADD 0x6B
#define VK_SEPARATOR 0x6C
#define VK_SUBTRACT 0x6D
#define VK_DECIMAL 0x6E
#define VK_DIVIDE 0x6F
#define VK_F1 0x70
#define VK_F12 0x7B
#define VK_OEM_1 0xBA
#define VK_OEM_PLUS 0xBB
#define VK_OEM_COMMA 0xBC
#define VK_OEM_MINUS 0xBD
#define VK_OEM_PERIOD 0xBE
#define VK_OEM_2 0xBF
#define VK_OEM_3 0xC0
#define VK_OEM_4 0xDB
#define VK_OEM_5 0xDC
#define VK_OEM_6 0xDD
#define VK_OEM_7 0xDE
#define VK_OEM_102 0xE2

#define MK_LBUTTON 0x0001
#define MK_RBUTTON 0x0002
#define MK_SHIFT 0x0004
#define MK_CONTROL 0x0008
#define MK_MBUTTON 0x0010

// The drop effects of a drag. The window code speaks in these, and the cocoa drag hands
// the file with the copy effect - the only one this tool ever offers.
#define DROPEFFECT_NONE 0x00000000L
#define DROPEFFECT_COPY 0x00000001L
#define DROPEFFECT_MOVE 0x00000002L
#define DROPEFFECT_LINK 0x00000004L

// The class name of a window, and the window under a point: the macOS stand-in answers
// with the name of the host's view, which is what the drag log wants to be able to say.
DWORD GetClassNameW(HWND hwnd, LPWSTR out, int max_chars);
HWND  WindowFromPoint(POINT screen_pt);
BOOL  SetFocus(HWND hwnd);
BOOL  SetCapture(HWND hwnd);
BOOL  ReleaseCapture();
BOOL  IsWindowVisible(HWND hwnd);
BOOL  IsWindow(HWND hwnd);
void  ClientToScreen(HWND hwnd, POINT *pt);
void  ScreenToClient(HWND hwnd, POINT *pt);

// The window layer (src/gui/gui_cocoa.mm) registers its view here, which is what lets the
// calls above answer anything at all about a handle.
void ezRegisterGuiWindow(HWND hwnd, void *view, const wchar_t *cls, BOOL visible);
void ezSetGuiWindowVisible(HWND hwnd, BOOL visible);
void ezSetGuiWindowRect(HWND hwnd, double x, double y, double w, double h);
void ezUnregisterGuiWindow(HWND hwnd);
// The NSView behind a handle, for the drag library (nil when this handle is not ours).
void *ezGuiViewOf(HWND hwnd);
