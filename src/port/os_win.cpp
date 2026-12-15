// The desktop services of src/port/os.h, answered with Win32.
//
// The gui mostly calls the shell directly (the folder browser, ChooseColorW), because that
// is the road this tool has always driven on. These wrappers exist so the same questions can
// be asked without knowing the desktop: the macOS build (src/port/apple/os_cocoa.mm) answers
// them with NSOpenPanel, a colour well and NSWorkspace.
#include "port/os.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>

namespace tmv {
namespace os {

std::wstring selfImagePath() {
   wchar_t      file[MAX_PATH * 8] = {0};
   HMODULE      mod                = nullptr;
   if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&selfImagePath), &mod) &&
       GetModuleFileNameW(mod, file, MAX_PATH * 8) > 0)
      return std::wstring(file);
   return std::wstring();
}

std::wstring pickFolder(void *parent, const std::wstring &title, const std::wstring &start) {
   BROWSEINFOW bi;
   ZeroMemory(&bi, sizeof(bi));
   bi.hwndOwner = static_cast<HWND>(parent);
   bi.lpszTitle = title.empty() ? nullptr : title.c_str();
   bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_USENEWUI;
   if (!start.empty())
      bi.lpfn = nullptr; // the callback of the window itself: the shared path stays simple

   const PIDLIST_ABSOLUTE pid = SHBrowseForFolderW(&bi);
   if (!pid)
      return std::wstring();
   wchar_t    folder[MAX_PATH * 8] = {0};
   const bool ok                   = SHGetPathFromIDListW(pid, folder) != FALSE;
   CoTaskMemFree(pid);
   return ok ? std::wstring(folder) : std::wstring();
}

bool pickColour(void *parent, uint32_t *rgb, uint32_t *custom, int custom_count) {
   CHOOSECOLORW cc = {};
   cc.lStructSize  = sizeof(cc);
   cc.hwndOwner    = static_cast<HWND>(parent);
   cc.lpCustColors = reinterpret_cast<LPDWORD>(custom);
   // 0xRRGGBB of this header -> COLORREF (0x00BBGGRR) of the dialog
   const uint32_t in = rgb ? *rgb : 0u;
   cc.rgbResult      = ((in & 0xFFu) << 16) | (in & 0xFF00u) | ((in >> 16) & 0xFFu);
   cc.Flags          = CC_RGBINIT | CC_SOLIDCOLOR | CC_ANYCOLOR;
   (void)custom_count;

   if (!ChooseColorW(&cc))
      return false;
   if (rgb)
      *rgb = ((cc.rgbResult & 0xFFu) << 16) | (cc.rgbResult & 0xFF00u) | ((cc.rgbResult >> 16) & 0xFFu);
   return true;
}

bool revealPath(const std::wstring &path, std::wstring *error) {
   if (path.empty()) {
      if (error)
         *error = L"there is no path to show";
      return false;
   }
   const DWORD      attr = GetFileAttributesW(path.c_str());
   if (attr == INVALID_FILE_ATTRIBUTES) {
      if (error)
         *error = L"the path is gone";
      return false;
   }
   const bool is_dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;

   bool shown = false;
   if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path.c_str())) {
      HRESULT hr = S_FALSE;
      if (is_dir) {
         hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
      } else {
         const PCUITEMID_CHILD child = ILFindLastID(pidl);
         ILRemoveLastID(pidl);
         hr = SHOpenFolderAndSelectItems(pidl, 1, const_cast<PCUITEMID_CHILD *>(&child), 0);
      }
      CoTaskMemFree(pidl);
      shown = SUCCEEDED(hr);
   }
   if (!shown) {
      // the shell refused (a locked down host?): fall back to a plain folder window
      std::wstring folder = path;
      if (!is_dir) {
         const size_t sep = folder.find_last_of(L"\\/");
         if (sep != std::wstring::npos)
            folder = folder.substr(0, sep);
      }
      shown = reinterpret_cast<INT_PTR>(
                  ShellExecuteW(nullptr, L"explore", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL))
              > 32;
   }
   if (!shown && error)
      *error = L"the shell refused to open that path";
   return shown;
}

bool openPath(const std::wstring &path, std::wstring *error) {
   const INT_PTR r = reinterpret_cast<INT_PTR>(
      ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
   if (r <= 32) {
      if (error)
         *error = L"nothing is registered for that file";
      return false;
   }
   return true;
}

bool cursorOnScreen(int *x, int *y) {
   POINT p{};
   if (!GetCursorPos(&p))
      return false;
   if (x)
      *x = int(p.x);
   if (y)
      *y = int(p.y);
   return true;
}

unsigned int heldModifiers() {
   unsigned int keys = 0;
   if (GetKeyState(VK_SHIFT) & 0x8000)
      keys |= MK_SHIFT;
   if (GetKeyState(VK_CONTROL) & 0x8000)
      keys |= MK_CONTROL;
   return keys;
}

int dragThresholdPx() { return GetSystemMetrics(SM_CXDRAG); }

unsigned int doubleClickMs() { return GetDoubleClickTime(); }

} // namespace os
} // namespace tmv

#endif // _WIN32
