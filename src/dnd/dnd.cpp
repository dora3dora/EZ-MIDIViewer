// OLE drag & drop: the arrange area hands the DAW the merged .mid file, the
// library tree drags a single library file the same way, and our own window
// accepts drops so that a drag can be ended inside the arrange area (or come
// from any other application into it).
//
// A DAW only accepts what it can see, so the file is offered the way Explorer
// offers it:
//   1. the shell path (SHCreateDataObject + SHDoDragDrop). That data object
//      publishes CF_HDROP, FileGroupDescriptorW + FileContents, the preferred
//      drop effect and friends - the set every host knows how to read;
//   2. when the shell refuses, our own IDataObject. The important part of it is
//      EnumFormatEtc(): a target that cannot enumerate the offered formats
//      tends to decline the whole drag, which is what showed up as
//      "the host or the desktop refused the drag". It answers CF_HDROP, both group
//      descriptors, the shell id list, FileContents (as a stream and as memory), the
//      text and url forms, Preferred and Logical Performed DropEffect, InShellDragLoop
//      (these bytes come from a drag, not a paste) and DropDescription;
//   3. if even that is refused, copyFilesToClipboard() puts the very same file
//      on the clipboard - a paste reaches what a drop would have.
//
// A drag whose modal loop was left mid gesture is not a refused drop: no window was
// ever asked for the file then (the helper answered with DRAGDROP_S_CONTINUE,
// 0x00040103, which is the answer our own IDropSource gave a moment earlier). While
// the button is still held the same gesture goes back into the loop, so the pointer
// can still reach a track lane of the DAW - see dragLoopWasCutShort().
#include "dnd/dnd.h"

#include "port/port.h" // ezSwprintf: the wide sprintf of both desks

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <ole2.h>
#include <oleidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include "core/midi.h" // readFileBytes, for the contents of a dragged file
#include "core/naming.h"   // the folders and the log file name
#include "core/settings.h" // settingsWritePath, for where the drag log goes

// The modern SDK headers dropped a couple of these constants.
#ifndef DRAGDROP_S_CONTINUE
#define DRAGDROP_S_CONTINUE _HRESULT_TYPEDEF_(0x00040103L)
#endif
#ifndef DRAGDROP_S_USEDEFAULTCURSORS
#define DRAGDROP_S_USEDEFAULTCURSORS _HRESULT_TYPEDEF_(0x00040102L)
#endif
#ifndef DV_E_FORMATETC
#define DV_E_FORMATETC _HRESULT_TYPEDEF_(0x80040100L)
#endif
#ifndef OLE_E_NOTRUNNING
#define OLE_E_NOTRUNNING _HRESULT_TYPEDEF_(0x800401E3L)
#endif
#ifndef DROPEFFECT_NONE
#define DROPEFFECT_NONE 0
#endif

namespace tmv {
namespace {

// ------------------------------------------------------------------ helpers
std::wstring hrHex(HRESULT hr) {
   wchar_t buf[32];
   ezSwprintf(buf, 32, L"%08lx", DWORD(hr));
   return buf;
}

// The left mouse button as the hardware reports it right now, whatever the message
// plumbing of the host says. See DragSource::QueryContinueDrag and leftButtonHeld().
bool leftButtonDownNow() { return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0; }

// ------------------------------------------------------------------ drag log
// "The drop was accepted and nothing appeared" cannot be told apart from inside the
// plug-in: what decides it is which window took the file, which window sits under the
// pointer, which route ran and what was on offer. All of that goes into a plain text
// file next to the settings ini (%APPDATA%\EZ-MIDIViewer\dnd_debug.log), so a
// report can be assembled without a debugger. The file is appended to, timestamped,
// and small - one block per gesture.
std::wstring dndLogPathLocal() {
   const std::wstring ini = settingsWritePath(std::wstring());
   if (ini.empty())
      return kDragLogName;
   const size_t sep = ini.find_last_of(L"\\/");
   if (sep == std::wstring::npos)
      return kDragLogName;
   return ini.substr(0, sep + 1) + kDragLogName;
}

std::string wideToUtf8Local(const std::wstring &w) {
   if (w.empty())
      return std::string();
   const int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
   if (need <= 0)
      return std::string();
   std::vector<char> out(need > 0 ? size_t(need) : 1);
   WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), need, nullptr, nullptr);
   return std::string(out.data());
}

void dndLogLocal(const std::string &line) {
   const std::wstring path = dndLogPath();
   // FILE_APPEND_DATA to write at the end, FILE_WRITE_DATA as well because only that
   // lets the file be cut back (SetEndOfFile refuses without it).
   const HANDLE       h    = CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_WRITE_DATA,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
   if (h == INVALID_HANDLE_VALUE)
      return;

   // One report has to stay readable: the file is cut back to nothing once it has grown
   // past a quarter of a megabyte, and a fresh file gets the header again. Both are
   // decided by the file itself, not by what this process did before.
   DWORD sz = GetFileSize(h, nullptr);
   if (sz > 250000) {
      SetFilePointer(h, 0, nullptr, FILE_BEGIN);
      SetEndOfFile(h);
      sz = 0;
   }
   const bool fresh = sz == 0;

   SYSTEMTIME  st{};
   GetLocalTime(&st);
   wchar_t     stamp[64] = {};
   ezSwprintf(stamp, 64, L"%04d-%02d-%02d %02d:%02d:%02d.%03d", st.wYear, st.wMonth, st.wDay,
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

   std::string text = wideToUtf8Local(stamp);
   text += " pid ";
   text += std::to_string(unsigned(GetCurrentProcessId()));
   text += " tid ";
   text += std::to_string(unsigned(GetCurrentThreadId()));
   text += "  ";
   text += line;
   text += "\r\n";

   if (fresh)
      text = std::string("---- EZ-MIDIViewer: drag & drop log ----\r\n")
           + "reading it: each gesture is one block. The lines that matter are\r\n"
           + "  drag out: armed / route ... / verdict ... / pointer window chain ...\r\n"
           + "  which window took the file, and whether that window is the arrange area.\r\n"
           + "log file: " + wideToUtf8Local(path) + "\r\n"
           + text; // the header goes before the line, never in place of it

   DWORD written = 0;
   WriteFile(h, text.data(), DWORD(text.size()), &written, nullptr);
   CloseHandle(h);
}

// The last `RESULT ...` line of this process, so the plug-in's own log can repeat the
// one line a report needs (the drag log file holds it too).
std::string g_last_result;

void logResult(const std::string &line) {
   g_last_result = "RESULT " + line;
   dndLogLocal(g_last_result);
}

// The windows under a point, from the leaf up to the root, each as
// "<class> \"<title>\" rect l,t,r,b pid N". This is what makes a report readable:
// REAPER answers DROPEFFECT_COPY whether the pointer stood on the arrange area or on
// the track panel, and only the chain says which one it was.
std::string windowChainTextLocal(HWND own, POINT pt) {
   std::string out = "pointer " + std::to_string(int(pt.x)) + "," + std::to_string(int(pt.y));
   HWND        w   = WindowFromPoint(pt);
   if (!w) {
      out += " | nothing under the pointer";
      return out;
   }
   for (int depth = 0; w && depth < 6; ++depth) {
      wchar_t cls[128] = {}, title[160] = {};
      GetClassNameW(w, cls, 127);
      GetWindowTextW(w, title, 159);
      RECT  r{};
      GetWindowRect(w, &r);
      DWORD pid = 0;
      GetWindowThreadProcessId(w, &pid);

      out += depth == 0 ? " | leaf: " : " | parent: ";
      out += wideToUtf8Local(cls[0] ? std::wstring(cls) : std::wstring(L"?"));
      if (title[0])
         out += " \"" + wideToUtf8Local(std::wstring(title)) + "\"";
      out += " rect " + std::to_string(int(r.left)) + "," + std::to_string(int(r.top)) + ","
           + std::to_string(int(r.right)) + "," + std::to_string(int(r.bottom));
      out += " pid " + std::to_string(unsigned(pid));
      if (own && w == own) {
         out += "  <== the plug-in's own window";
         break;
      }
      w = GetParent(w);
   }
   if (own) {
      RECT  orr{};
      GetWindowRect(own, &orr);
      out += " | plug-in window rect " + std::to_string(int(orr.left)) + "," + std::to_string(int(orr.top))
           + "," + std::to_string(int(orr.right)) + "," + std::to_string(int(orr.bottom));
   }
   return out;
}

std::wstring leafOf(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   return (sep == std::wstring::npos) ? path : path.substr(sep + 1);
}

// The clipboard formats of a shell style file drag. RegisterClipboardFormatW is
// idempotent, so asking for it on every drag costs nothing.
UINT cfFileDescriptor() {
   static UINT cf = RegisterClipboardFormatW(L"FileGroupDescriptorW");
   return cf;
}
UINT cfFileContents() {
   static UINT cf = RegisterClipboardFormatW(L"FileContents");
   return cf;
}
UINT cfPreferredDropEffect() {
   static UINT cf = RegisterClipboardFormatW(L"Preferred DropEffect");
   return cf;
}
// The ANSI twin of the group descriptor: a target that asks for "FileGroupDescriptor"
// (no W) reads the 32 bit shell structures, and gets nothing at all if we only answer
// the wide form - which shows up as a drop that is accepted and imports nothing.
UINT cfFileDescriptorA() {
   static UINT cf = RegisterClipboardFormatW(L"FileGroupDescriptor");
   return cf;
}
// "Shell IDList Array": the shell identity of the dragged item. A target that resolves
// the item through the shell (for the display name, or to read it as an item) starts
// here; Explorer always offers it.
UINT cfShellIdList() {
   static UINT cf = RegisterClipboardFormatW(L"Shell IDList Array"); // CFSTR_NEWCIDA
   return cf;
}
// "Logical Performed DropEffect" (CFSTR_LOGICALPERFORMEDDROPEFFECT): what the source
// would do if the target simply performed the drop. A copy for us - a target that
// reads it knows it must not move, delete or rename the dragged file. The name of this
// format is spelled with the "ed": 0.14.6 through 0.14.9 registered
// "Logical Perform DropEffect", so a target that asked for the documented name got
// `(we have no such thing)` in the drag log and had to fall back to another form.
UINT cfLogicalDropEffect() {
   static UINT cf = RegisterClipboardFormatW(L"Logical Performed DropEffect");
   return cf;
}
// "InShellDragLoop" (CFSTR_INDRAGLOOP): a DWORD saying these bytes arrive from a drag
// that is running, not from a clipboard paste. Shell style targets ask it before they
// do the drop work, and a data object that cannot answer it looks like "not a drag" -
// which is exactly what a hand carried drop (dropFileOnWindow, for a host that cannot
// run OLE's modal loop) has to prove it is.
UINT cfInShellDragLoop() {
   static UINT cf = RegisterClipboardFormatW(L"InShellDragLoop");
   return cf;
}
// "DropDescription": the shell's small block that names the operation (copy) and the
// text a target may show while hovering. Explorer answers it for every file drag.
UINT cfDropDescription() {
   static UINT cf = RegisterClipboardFormatW(L"DropDescription");
   return cf;
}
// "UniformResourceLocatorW" / "UniformResourceLocator" (CFSTR_URLW / CFSTR_URL): the
// item as a file:/// url. A target that takes url drops (browsers, several hosts) asks
// for these first; Explorer always answers them for a file system item.
UINT cfUrlWide() {
   static UINT cf = RegisterClipboardFormatW(L"UniformResourceLocatorW");
   return cf;
}
UINT cfUrlAnsi() {
   static UINT cf = RegisterClipboardFormatW(L"UniformResourceLocator");
   return cf;
}

// A payload block that can travel to another process: GHND (zeroed, moveable)
// plus GMEM_SHARE, because a host that reads the bytes of a drag or a paste lives
// on the other side of a process boundary and the block is copied there.
HGLOBAL allocPayload(size_t bytes) { return GlobalAlloc(GHND | GMEM_SHARE, bytes); }

// CF_HDROP carries the point the pointer stood on. A target that places the item where
// that point is (it asks `DragQueryPoint`) must be given the point where the user **let
// go** - not the point where the drag was picked up, which sits inside the plug-in's own
// window and lands the item far away from the part of the arrange being looked at. The
// payload is built when the target reads it, which is during DragEnter/DragOver/Drop, so
// asking the pointer then is the honest answer; the stored point is only the fallback.
// What was actually handed over is remembered for the log line: "the drop was accepted
// and nothing appeared" is often "the item went to the point the list carried".
POINT g_hdrop_point{};
bool  g_hdrop_point_set = false;

POINT liveDragPoint(POINT fallback) {
   POINT p{};
   if (!GetCursorPos(&p))
      return fallback;
   g_hdrop_point     = p;
   g_hdrop_point_set = true;
   return p;
}

// CF_HDROP: the file names, exactly what Explorer puts on a copy or a drag.
HGLOBAL makeDropFiles(const std::vector<std::wstring> &files, POINT pt) {
   size_t chars = 1; // the extra terminator of the double terminated list
   for (const auto &f : files)
      chars += f.size() + 1;

   const size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
   HGLOBAL      h     = allocPayload(bytes);
   if (!h)
      return nullptr;

   auto *df   = static_cast<DROPFILES *>(GlobalLock(h));
   df->pFiles = static_cast<DWORD>(sizeof(DROPFILES));
   df->pt     = pt;
   df->fWide  = TRUE;
   df->fNC    = FALSE;

   wchar_t *out = reinterpret_cast<wchar_t *>(reinterpret_cast<unsigned char *>(df) + sizeof(DROPFILES));
   for (const auto &f : files) {
      wcscpy(out, f.c_str());
      out += f.size() + 1;
   }
   *out = 0;

   GlobalUnlock(h);
   return h;
}

// FileGroupDescriptorW: the names (with size and time) of the group. Hosts that
// read the *content* instead of the path - plenty of them, for MIDI in
// particular - start here and then ask for FileContents item by item.
HGLOBAL makeFileGroupDescriptor(const std::vector<std::wstring> &files) {
   const size_t bytes = sizeof(FILEGROUPDESCRIPTORW)
                        + (files.empty() ? 0u : (files.size() - 1u) * sizeof(FILEDESCRIPTORW));
   HGLOBAL h = allocPayload(bytes);
   if (!h)
      return nullptr;

   auto *grp = static_cast<FILEGROUPDESCRIPTORW *>(GlobalLock(h));
   grp->cItems = UINT(files.size());
   for (size_t i = 0; i < files.size(); ++i) {
      FILEDESCRIPTORW   &fd   = grp->fgd[i];
      const std::wstring leaf = leafOf(files[i]);
      wcsncpy(fd.cFileName, leaf.c_str(), MAX_PATH - 1);
      fd.cFileName[MAX_PATH - 1] = 0;
      fd.dwFileAttributes        = FILE_ATTRIBUTE_NORMAL;
      fd.dwFlags                 = FD_FILESIZE | FD_ATTRIBUTES | FD_PROGRESSUI;

      WIN32_FILE_ATTRIBUTE_DATA attr{};
      if (GetFileAttributesExW(files[i].c_str(), GetFileExInfoStandard, &attr)) {
         fd.ftLastWriteTime = attr.ftLastWriteTime;
         fd.nFileSizeLow    = attr.nFileSizeLow;
         fd.nFileSizeHigh   = attr.nFileSizeHigh;
      }
   }
   GlobalUnlock(h);
   return h;
}

// The ANSI twin of the group descriptor (FILEGROUPDESCRIPTORA / FILEDESCRIPTORA): the
// form an older or 32 bit aware target asks for by the name "FileGroupDescriptor".
HGLOBAL makeFileGroupDescriptorA(const std::vector<std::wstring> &files) {
   const size_t bytes = sizeof(FILEGROUPDESCRIPTORA)
                        + (files.empty() ? 0u : (files.size() - 1u) * sizeof(FILEDESCRIPTORA));
   HGLOBAL h = allocPayload(bytes);
   if (!h)
      return nullptr;

   auto *grp = static_cast<FILEGROUPDESCRIPTORA *>(GlobalLock(h));
   grp->cItems = UINT(files.size());
   for (size_t i = 0; i < files.size(); ++i) {
      FILEDESCRIPTORA  &fd   = grp->fgd[i];
      const std::wstring  leaf = leafOf(files[i]);
      char              ansi[MAX_PATH] = {0};
      WideCharToMultiByte(CP_ACP, 0, leaf.c_str(), -1, ansi, MAX_PATH - 1, nullptr, nullptr);
      strncpy(fd.cFileName, ansi, MAX_PATH - 1);
      fd.cFileName[MAX_PATH - 1] = 0;
      fd.dwFileAttributes        = FILE_ATTRIBUTE_NORMAL;
      fd.dwFlags                 = FD_FILESIZE | FD_ATTRIBUTES | FD_PROGRESSUI;

      WIN32_FILE_ATTRIBUTE_DATA attr{};
      if (GetFileAttributesExW(files[i].c_str(), GetFileExInfoStandard, &attr)) {
         fd.ftLastWriteTime = attr.ftLastWriteTime;
         fd.nFileSizeLow    = attr.nFileSizeLow;
         fd.nFileSizeHigh   = attr.nFileSizeHigh;
      }
   }
   GlobalUnlock(h);
   return h;
}

// "Shell IDList Array" (CIDA): the shell identity of the dragged file, so a target can
// resolve it as a shell item the way it resolves anything dragged out of Explorer.
// The layout is the documented one: the number of items, the offset of each relative
// item id list, the offset of the absolute pidl, then those id lists themselves.
HGLOBAL makeShellIdListArray(const std::vector<std::wstring> &files) {
   if (files.empty())
      return nullptr;
   const PIDLIST_ABSOLUTE abs = ILCreateFromPathW(files.front().c_str());
   if (!abs)
      return nullptr;
   const PCUITEMID_CHILD rel    = ILFindLastID(abs);
   const size_t          abs_cb = ILGetSize(abs);
   const size_t          rel_cb = rel ? ILGetSize(rel) : 0;

   const size_t head  = sizeof(DWORD) * 3; // cidl, one aoffset, aabsolute
   const size_t bytes = head + rel_cb + abs_cb;
   HGLOBAL      h     = allocPayload(bytes);
   if (!h) {
      CoTaskMemFree(abs);
      return nullptr;
   }

   auto *base = static_cast<unsigned char *>(GlobalLock(h));
   auto *d    = reinterpret_cast<DWORD *>(base);
   d[0] = 1;                     // one item
   d[1] = DWORD(head);           // its relative id list
   d[2] = DWORD(head + rel_cb);  // the absolute pidl
   if (rel_cb)
      memcpy(base + head, rel, rel_cb);
   memcpy(base + head + rel_cb, abs, abs_cb);
   GlobalUnlock(h);
   CoTaskMemFree(abs);
   return h;
}

// The bytes behind one item of the group.
std::vector<uint8_t> contentsOf(const std::vector<std::wstring> &files, int index) {
   std::vector<uint8_t> bytes;
   if (index < 0 || size_t(index) >= files.size())
      return bytes;
   readFileBytes(files[size_t(index)], bytes);
   return bytes;
}

// FileContents as a block of memory. Some targets ask for this.
HGLOBAL makeFileContents(const std::vector<std::wstring> &files, int index) {
   const std::vector<uint8_t> bytes = contentsOf(files, index);
   if (bytes.empty())
      return nullptr;

   HGLOBAL g = allocPayload(bytes.size());
   if (!g)
      return nullptr;
   void *dst = GlobalLock(g);
   if (!dst) {
      GlobalUnlock(g);
      GlobalFree(g);
      return nullptr;
   }
   memcpy(dst, bytes.data(), bytes.size());
   GlobalUnlock(g);
   return g;
}

// FileContents as a stream - the way Explorer hands the bytes over, and what most
// hosts (REAPER included) ask for: they read the group descriptor, then open
// item 0 as a stream and import what they find there. Handing out only memory
// here is how a drag ends up "accepted" but nothing landing on the track.
IStream *makeFileContentsStream(const std::vector<std::wstring> &files, int index) {
   const HGLOBAL g = makeFileContents(files, index);
   if (!g)
      return nullptr;

   IStream *stm = nullptr;
   if (FAILED(CreateStreamOnHGlobal(g, TRUE, &stm)) || !stm) {
      GlobalFree(g); // the stream did not take it over
      return nullptr;
   }
   return stm;
}

HGLOBAL makeWideText(const std::wstring &text) {
   const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
   HGLOBAL      h     = allocPayload(bytes);
   if (!h)
      return nullptr;
   wchar_t *dst = static_cast<wchar_t *>(GlobalLock(h));
   if (dst) {
      wcscpy(dst, text.c_str());
      GlobalUnlock(h);
   }
   return h;
}

HGLOBAL makeAnsiText(const std::string &text) {
   const size_t bytes = text.size() + 1;
   HGLOBAL      h     = allocPayload(bytes);
   if (!h)
      return nullptr;
   char *dst = static_cast<char *>(GlobalLock(h));
   if (dst) {
      memcpy(dst, text.c_str(), bytes);
      GlobalUnlock(h);
   }
   return h;
}

// A path list in the ANSI flavour, for the targets that read CF_TEXT.
std::string ansiOf(const std::wstring &w) {
   if (w.empty())
      return std::string();
   std::vector<char> out(w.size() * 4 + 8); // UTF-16 never needs more than this in ACP
   const int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, out.data(), int(out.size()), nullptr, nullptr);
   return n > 0 ? std::string(out.data(), size_t(n - 1)) : std::string();
}

HGLOBAL makeDropEffect(DWORD effect) {
   HGLOBAL h = allocPayload(sizeof(DWORD));
   if (!h)
      return nullptr;
   auto *p = static_cast<DWORD *>(GlobalLock(h));
   if (p)
      *p = effect;
   GlobalUnlock(h);
   return h;
}

// "InShellDragLoop" is one DWORD: 1 while a drag is running. Without it a shell style
// target reads the payload as a paste and can leave the drop alone.
HGLOBAL makeInShellDragLoop() { return makeDropEffect(1); }

// The shell's DropDescription block. The SDK declares the struct only in its idl, so
// the layout is written out here: the operation (DESCD_COPY = 1), the version the
// shell expects (1), the verb it shows and the text next to it.
HGLOBAL makeDropDescription(const std::vector<std::wstring> &files) {
   struct DropDescription {
      INT     type;
      DWORD   version;
      wchar_t sz_type[16];
      wchar_t sz_text[260];
   };
   HGLOBAL h = allocPayload(sizeof(DropDescription));
   if (!h)
      return nullptr;
   auto *d = static_cast<DropDescription *>(GlobalLock(h));
   if (d) {
      d->type    = 1; // DESCD_COPY
      d->version = 1;
      wcscpy(d->sz_type, L"copy");
      const std::wstring leaf = files.empty() ? std::wstring() : leafOf(files.front());
      wcsncpy(d->sz_text, leaf.c_str(), 259);
      d->sz_text[259] = 0;
   }
   GlobalUnlock(h);
   return h;
}

// The item as a file:/// url, the way Explorer writes CFSTR_URL: the path with forward
// slashes, then the CRLF the readers of that format expect.
std::wstring urlOf(const std::wstring &path) {
   std::wstring out = L"file:///";
   for (const wchar_t c : path)
      out += (c == L'\\') ? L'/' : c;
   return out + L"\r\n";
}

HGLOBAL makeUrlBuffer(const std::vector<std::wstring> &files, bool wide) {
   if (files.empty())
      return nullptr;
   const std::wstring url = urlOf(files.front());
   return wide ? makeWideText(url) : makeAnsiText(ansiOf(url));
}

// ------------------------------------------------------------------ formats
// Our own IEnumFORMATETC. Returning E_NOTIMPL from EnumFormatEtc is what makes a
// careful drop target (and the shell's drag helper) see a data object that offers
// nothing, so the drag is refused long before the pointer reaches the DAW.
// Enumerating the real set is the difference between "works from Explorer" and
// "the host or the desktop refused the drag".
class FormatEnum final : public IEnumFORMATETC {
public:
   explicit FormatEnum(std::vector<FORMATETC> list) : _list(std::move(list)) {}

   HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
      if (!ppv)
         return E_INVALIDARG;
      if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
         *ppv = static_cast<IEnumFORMATETC *>(this);
         AddRef();
         return S_OK;
      }
      *ppv = nullptr;
      return E_NOINTERFACE;
   }

   ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&_ref)); }
   ULONG STDMETHODCALLTYPE Release() override {
      const ULONG left = ULONG(InterlockedDecrement(&_ref));
      if (left == 0)
         delete this;
      return left;
   }

   HRESULT STDMETHODCALLTYPE Next(ULONG count, FORMATETC *items, ULONG *fetched) override {
      if (!items && count != 0)
         return E_INVALIDARG;
      ULONG done = 0;
      while (done < count && _at < _list.size()) {
         items[done] = _list[_at++];
         ++done;
      }
      if (fetched)
         *fetched = done;
      return done == count ? S_OK : S_FALSE;
   }

   HRESULT STDMETHODCALLTYPE Skip(ULONG count) override {
      _at += std::min<size_t>(size_t(count), _list.size() - _at);
      return S_OK;
   }

   HRESULT STDMETHODCALLTYPE Reset() override {
      _at = 0;
      return S_OK;
   }

   HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC **cloned) override {
      if (!cloned)
         return E_INVALIDARG;
      auto *out = new (std::nothrow) FormatEnum(_list);
      if (!out)
         return E_OUTOFMEMORY;
      out->_at = _at;
      *cloned  = static_cast<IEnumFORMATETC *>(out);
      return S_OK;
   }

private:
   std::vector<FORMATETC> _list;
   size_t                 _at  = 0;
   long                   _ref = 1;
};

// ------------------------------------------------------------------ what was asked
// A host that accepts a drop and then imports nothing is a payload question, and the
// only place its request is visible is our own data object. Every format the target
// names is recorded here - with the answer it got - and written into the drag log when
// the gesture ends. "the DAW took the file and nothing appeared" is answered by that
// line: the target either asked for something we do not carry, asked for a form of it
// we cannot hand over, or asked for nothing at all.
std::vector<std::string> g_asked;
std::string              g_asked_line;
size_t                   g_ask_count = 0; // every query, also the repeats of a name

std::string namedFormat(CLIPFORMAT cf) {
   switch (cf) {
      case CF_HDROP:       return "CF_HDROP";
      case CF_TEXT:        return "CF_TEXT";
      case CF_UNICODETEXT: return "CF_UNICODETEXT";
      default: break;
   }
   wchar_t name[128] = {};
   const int n = GetClipboardFormatNameW(cf, name, 127);
   if (n <= 0)
      return "cf 0x" + std::to_string(unsigned(cf));
   return ansiOf(std::wstring(name, size_t(n)));
}

// The storage medium a FORMATETC names, in words. "we do not carry that format" and
// "we carry it, but not in the medium you asked for" are different answers, and a host
// that asked for the contents as a stream while only memory was ready read as a plain
// refusal in the log unless the two can be told apart.
std::string mediumText(DWORD tymed) {
   if (!tymed)
      return "any medium";
   static const struct {
      DWORD       m;
      const char *name;
   } names[] = {{TYMED_HGLOBAL, "HGLOBAL"},  {TYMED_ISTREAM, "ISTREAM"},
                {TYMED_ISTORAGE, "ISTORAGE"}, {TYMED_GDI, "GDI"},
                {TYMED_MFPICT, "MFPICT"},     {TYMED_ENHMF, "ENHMF"}};
   std::string out;
   for (const auto &n : names)
      if (tymed & n.m)
         out += (out.empty() ? std::string() : std::string("|")) + n.name;
   return out.empty() ? "medium 0x" + std::to_string(unsigned(tymed)) : out;
}

enum AskKind {
   ask_given,     // the payload went out
   ask_no_format, // that format is not on offer at all
   ask_no_medium, // the format is here, the medium the target named is not
   ask_supplied,  // the shell's object refused it and ours answered instead
   ask_refused    // any other answer (what the shell's own object replies with)
};

void noteAsk(CLIPFORMAT cf, LONG lindex, AskKind kind, DWORD asked_tymed = 0,
             DWORD our_tymed = 0, HRESULT hr = S_OK) {
   ++g_ask_count;
   std::string name = namedFormat(CLIPFORMAT(cf))
                           + (lindex >= 0 ? "#" + std::to_string(int(lindex)) : std::string());
   switch (kind) {
      case ask_given:
         name += " (given)";
         break;
      case ask_no_format:
         name += " (we have no such thing)";
         break;
      case ask_no_medium:
         name += " asking " + mediumText(asked_tymed) + " (we can give it as "
               + mediumText(our_tymed) + ")";
         break;
      case ask_supplied:
         name += " (given by us: the shell's object refused it)";
         break;
      default:
         name += " (answered OLE 0x" + wideToUtf8Local(hrHex(hr)) + ", asking "
               + mediumText(asked_tymed) + ")";
         break;
   }
   for (const std::string &seen : g_asked)
      if (seen == name)
         return;
   g_asked.push_back(name);
   g_asked_line.clear();
   for (size_t i = 0; i < g_asked.size(); ++i) {
      if (i)
         g_asked_line += ", ";
      g_asked_line += g_asked[i];
   }
}

// The part of the list added since a mark: every route of a drag gets its own line in
// the log, so "what the host asked the shell's object for" is not mixed up with "what
// it asked ours for" - which is what made one `asked of us:` line hard to read.
std::string askedSince(size_t mark) {
   std::string out;
   for (size_t i = mark; i < g_asked.size(); ++i)
      out += (out.empty() ? std::string() : std::string(", ")) + g_asked[i];
   return out.empty() ? std::string("nothing was asked of us") : out;
}

// The data object handed to OLE. It answers the whole shell style set so a host
// can take the file by name (CF_HDROP), by content (FileGroupDescriptorW +
// FileContents) or as plain text.
class FileDataObject final : public IDataObject {
public:
   explicit FileDataObject(std::vector<std::wstring> files, POINT drag_pt = {})
       : _files(std::move(files)), _pt(drag_pt) {}

   HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
      if (!ppv)
         return E_INVALIDARG;
      if (riid == IID_IUnknown || riid == IID_IDataObject) {
         *ppv = static_cast<IDataObject *>(this);
         AddRef();
         return S_OK;
      }
      *ppv = nullptr;
      return E_NOINTERFACE;
   }

   ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&_ref)); }
   ULONG STDMETHODCALLTYPE Release() override {
      const ULONG left = ULONG(InterlockedDecrement(&_ref));
      if (left == 0)
         delete this;
      return left;
   }

   std::vector<FORMATETC> formats() const {
      std::vector<FORMATETC> out;
      auto                   add = [&out](UINT cf, LONG lindex, DWORD tymed) {
         FORMATETC f{};
         f.cfFormat  = CLIPFORMAT(cf);
         f.ptd       = nullptr;
         f.dwAspect  = DVASPECT_CONTENT;
         f.lindex    = lindex;
         f.tymed     = tymed;
         out.push_back(f);
      };
      if (CF_HDROP)
         add(CF_HDROP, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfFileDescriptor())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfFileDescriptorA())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfShellIdList())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfFileContents()) {
         // one entry per item: that is how the shell advertises the content. The
         // storage medium is a stream (what a host that imports the bytes expects)
         // and memory as well, for the hosts that only read HGLOBAL.
         for (int i = 0; i < int(_files.size()); ++i)
            add(cf, LONG(i), DWORD(TYMED_ISTREAM | TYMED_HGLOBAL));
      }
      if (CF_UNICODETEXT)
         add(CF_UNICODETEXT, -1, TYMED_HGLOBAL);
      if (CF_TEXT)
         add(CF_TEXT, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfPreferredDropEffect())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfLogicalDropEffect())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfInShellDragLoop())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfDropDescription())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfUrlWide())
         add(cf, -1, TYMED_HGLOBAL);
      if (const UINT cf = cfUrlAnsi())
         add(cf, -1, TYMED_HGLOBAL);
      return out;
   }

   // Does this object carry that format (with that item index)? `tymed_out` gets the
   // media it can be handed over in, which is what lets the ask list tell "no such
   // format" from "not in the medium you asked for".
   bool offered(CLIPFORMAT cf, LONG lindex, DWORD *tymed_out = nullptr) const {
      for (const FORMATETC &f : formats()) {
         if (f.cfFormat != cf)
            continue;
         if (f.lindex != lindex && f.lindex != -1 && lindex != -1)
            continue;
         if (tymed_out)
            *tymed_out = f.tymed;
         return true;
      }
      return false;
   }

   // Does this object carry that format (with that item index) in the medium asked for?
   // Asked without recording, by the wrapper in front of the shell's object.
   bool answers(CLIPFORMAT cf, LONG lindex, DWORD tymed) const {
      DWORD ours = 0;
      if (!offered(cf, lindex, &ours))
         return false;
      return tymed == 0 || (ours & tymed) != 0;
   }

   // The ask list holds what a target named. When this object sits behind the shell's
   // one, the wrapper does the recording and the object stays quiet, so one format is
   // not written to the log twice under two different wordings.
   void quiet(bool on) { _quiet = on; }
   void note(CLIPFORMAT cf, LONG lindex, AskKind kind, DWORD asked_tymed = 0,
             DWORD our_tymed = 0, HRESULT hr = S_OK) const {
      if (!_quiet)
         noteAsk(cf, lindex, kind, asked_tymed, our_tymed, hr);
   }

   // the payload for one format, nullptr when it is not offered
   HGLOBAL payload(const FORMATETC &f) const {
      if (f.cfFormat == CF_HDROP)
         return makeDropFiles(_files, liveDragPoint(_pt));
      if (f.cfFormat == cfFileDescriptor())
         return makeFileGroupDescriptor(_files);
      if (f.cfFormat == cfFileDescriptorA())
         return makeFileGroupDescriptorA(_files);
      if (f.cfFormat == cfShellIdList())
         return makeShellIdListArray(_files);
      if (f.cfFormat == cfFileContents())
         return makeFileContents(_files, f.lindex < 0 ? 0 : int(f.lindex));
      if (f.cfFormat == CF_UNICODETEXT)
         return makeWideText(_files.empty() ? std::wstring() : _files.front());
      if (f.cfFormat == CF_TEXT)
         return makeAnsiText(_files.empty() ? std::string() : ansiOf(_files.front()));
      if (f.cfFormat == cfPreferredDropEffect() || f.cfFormat == cfLogicalDropEffect())
         return makeDropEffect(DROPEFFECT_COPY);
      if (f.cfFormat == cfInShellDragLoop())
         return makeInShellDragLoop();
      if (f.cfFormat == cfDropDescription())
         return makeDropDescription(_files);
      if (f.cfFormat == cfUrlWide())
         return makeUrlBuffer(_files, true);
      if (f.cfFormat == cfUrlAnsi())
         return makeUrlBuffer(_files, false);
      return nullptr;
   }

   HRESULT STDMETHODCALLTYPE GetData(FORMATETC *format, STGMEDIUM *medium) override {
      if (!format || !medium)
         return E_INVALIDARG;
      ZeroMemory(medium, sizeof(*medium));

      // FileContents as a stream: the form Explorer uses, and the form a host that
      // imports the file by content (instead of by name) asks for. Answering only
      // with memory here is how a drop looks accepted but leaves nothing on the
      // track: the host opened item 0 as a stream, got nothing, and moved on.
      if (format->cfFormat == cfFileContents() && (format->tymed & TYMED_ISTREAM)) {
         IStream *stm = makeFileContentsStream(_files, format->lindex < 0 ? 0 : int(format->lindex));
         note(format->cfFormat, format->lindex, stm ? ask_given : ask_no_format, format->tymed,
              DWORD(TYMED_ISTREAM | TYMED_HGLOBAL));
         if (!stm)
            return DV_E_FORMATETC;
         medium->tymed          = TYMED_ISTREAM;
         medium->pstm           = stm;
         medium->pUnkForRelease = nullptr; // ReleaseStgMedium releases the stream
         return S_OK;
      }

      DWORD ours = 0;
      if ((format->tymed & TYMED_HGLOBAL) == 0) {
         const bool known = offered(format->cfFormat, format->lindex, &ours);
         note(format->cfFormat, format->lindex, known ? ask_no_medium : ask_no_format,
              format->tymed, ours);
         return DV_E_FORMATETC;
      }

      const HGLOBAL h = payload(*format);
      note(format->cfFormat, format->lindex, h ? ask_given : ask_no_format, format->tymed,
           TYMED_HGLOBAL);
      if (!h)
         return DV_E_FORMATETC;

      medium->tymed          = TYMED_HGLOBAL;
      medium->hGlobal        = h;
      medium->pUnkForRelease = nullptr;
      return S_OK;
   }

   // ---- the rest of IDataObject -------------------------------------------
   HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *format, STGMEDIUM *medium) override {
      if (!format || !medium)
         return E_INVALIDARG;
      if (format->tymed != TYMED_HGLOBAL)
         return GetData(format, medium); // the target asked for something else
      // the target pre-allocated the memory: copy our payload into it
      STGMEDIUM mine{};
      const HRESULT hr = GetData(format, &mine);
      if (FAILED(hr))
         return hr;
      if (mine.tymed != TYMED_HGLOBAL || medium->tymed != TYMED_HGLOBAL || !mine.hGlobal || !medium->hGlobal) {
         ReleaseStgMedium(&mine);
         return DV_E_FORMATETC;
      }
      const SIZE_T want  = GlobalSize(mine.hGlobal);
      const SIZE_T space = GlobalSize(medium->hGlobal);
      if (want > space) {
         ReleaseStgMedium(&mine);
         return DV_E_TYMED;
      }
      void *dst = GlobalLock(medium->hGlobal);
      void *src = GlobalLock(mine.hGlobal);
      if (dst && src)
         memcpy(dst, src, want);
      GlobalUnlock(medium->hGlobal);
      ReleaseStgMedium(&mine);
      return (dst && src) ? S_OK : E_OUTOFMEMORY;
   }

   HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *format) override {
      if (!format)
         return E_INVALIDARG;
      DWORD ours = 0;
      if (!offered(format->cfFormat, format->lindex, &ours)) {
         note(format->cfFormat, format->lindex, ask_no_format, format->tymed, 0);
         return DV_E_FORMATETC;
      }
      // a target usually names one medium; some pass 0 to mean "any of them"
      if (format->tymed == 0 || (ours & format->tymed) != 0) {
         note(format->cfFormat, format->lindex, ask_given, format->tymed, ours);
         return S_OK;
      }
      note(format->cfFormat, format->lindex, ask_no_medium, format->tymed, ours);
      return DV_E_FORMATETC;
   }

   HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *in, FORMATETC *out) override {
      if (!in || !out)
         return E_INVALIDARG;
      *out     = *in;
      out->ptd = nullptr;
      // S_FALSE means "the canonical form differs from what you asked for, use
      // the one you get back" - the shell's own data objects answer the same way
      return S_FALSE;
   }

   HRESULT STDMETHODCALLTYPE SetData(FORMATETC *, STGMEDIUM *, BOOL) override {
      return DV_E_FORMATETC; // this object only ever hands data out
   }

   HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC **ppenum) override {
      if (!ppenum)
         return E_INVALIDARG;
      *ppenum = nullptr;
      if (direction != DATADIR_GET)
         return DV_E_FORMATETC;
      auto *en = new (std::nothrow) FormatEnum(formats());
      if (!en)
         return E_OUTOFMEMORY;
      *ppenum = static_cast<IEnumFORMATETC *>(en);
      return S_OK;
   }

   HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *pdwConnection) override {
      if (pdwConnection)
         *pdwConnection = 0;
      return OLE_E_ADVISENOTSUPPORTED;
   }

   HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }

   HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **ppenumAdvise) override {
      if (ppenumAdvise)
         *ppenumAdvise = nullptr;
      return OLE_E_ADVISENOTSUPPORTED;
   }

private:
   long                      _ref = 1;
   std::vector<std::wstring> _files;
   // where the pointer stood when the drag began. CF_HDROP carries a point and a host
   // that asks `DragQueryPoint` to place the item reads it, so this is only the
   // fallback: the payload is built when the target reads it, and the live pointer is
   // used then (see liveDragPoint). A point inside the plug-in's own window puts the
   // item somewhere the user is not looking at - accepted, and nowhere to be seen.
   POINT                     _pt{};
   bool                      _quiet = false; // the wrapper in front of us records
};

// ------------------------------------------------------------------ drop source
class DragSource final : public IDropSource {
public:
   HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
      if (!ppv)
         return E_INVALIDARG;
      if (riid == IID_IUnknown || riid == IID_IDropSource) {
         *ppv = static_cast<IDropSource *>(this);
         AddRef();
         return S_OK;
      }
      *ppv = nullptr;
      return E_NOINTERFACE;
   }

   ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&_ref)); }
   ULONG STDMETHODCALLTYPE Release() override {
      const ULONG left = ULONG(InterlockedDecrement(&_ref));
      if (left == 0)
         delete this;
      return left;
   }

   // The loop calls this with the effect the window under the pointer is currently
   // offering. Nothing else during a drag says what a *foreign* window answered, so
   // every change of window or effect is written to the drag log: that is the trace
   // which tells an accepted-but-empty drop from a refused one, and which part of the
   // host answered what.
   HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD effect) override {
      POINT pt{};
      GetCursorPos(&pt);
      HWND w = WindowFromPoint(pt);
      if (w != _seen_win || effect != _seen_effect) {
         _seen_win     = w;
         _seen_effect  = effect;
         dndLogLocal("  over " + wideToUtf8Local(describeWindow(w)) + ", effect "
                     + std::to_string(unsigned long(effect)));
      }
      return DRAGDROP_S_USEDEFAULTCURSORS;
   }

   // OLE asks this whenever the pointer, a key or a button changed. The button flag
   // it hands over comes from the message it saw: a host that took the mouse capture
   // away from the plug-in window sees those messages itself, and OLE then reports no
   // MK_LBUTTON at all - the drag ended a few pixels out of our window, long before
   // the pointer reached the arrange of the DAW, and the file never got anywhere.
   // What the hardware says is what decides; the flag OLE passes is taken as an extra
   // "still held", so a synthesised (touch) drag whose release never arrives here ends
   // as soon as the button is really up.
   HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape_pressed, DWORD key_state) override {
      if (escape_pressed)
         return DRAGDROP_S_CANCEL;
      if (!leftButtonDownNow() && (key_state & MK_LBUTTON) == 0)
         return DRAGDROP_S_DROP;
      return DRAGDROP_S_CONTINUE;
   }

private:
   long  _ref         = 1;
   HWND  _seen_win    = nullptr; // what the trace already knows about
   DWORD _seen_effect = 0xFFFFFFFF;
};

// ------------------------------------------------------------------ OLE state
bool    g_com_owned  = false; // we ran CoInitializeEx on this thread and must undo it
bool    g_ole_full   = false; // we ran OleInitialize on this thread and must undo it
bool    g_com_done   = false; // the attempt was made, whatever its result was
HRESULT g_ole_hr     = S_OK;  // what it returned, for the log

// ------------------------------------------------------------------ drop target
// The first file name of a CF_HDROP payload, empty when there is none.
std::wstring firstDropFile(IDataObject *data) {
   if (!data)
      return std::wstring();
   const UINT cf = CF_HDROP;
   if (!cf)
      return std::wstring();

   FORMATETC fmt{};
   fmt.cfFormat = CLIPFORMAT(cf);
   fmt.ptd      = nullptr;
   fmt.dwAspect = DVASPECT_CONTENT;
   fmt.lindex   = -1;
   fmt.tymed    = TYMED_HGLOBAL;

   STGMEDIUM med{};
   if (FAILED(data->QueryGetData(&fmt)))
      return std::wstring();
   if (FAILED(data->GetData(&fmt, &med)) || med.tymed != TYMED_HGLOBAL || !med.hGlobal)
      return std::wstring();

   std::wstring out;
   const HANDLE drop = GlobalLock(med.hGlobal);
   if (drop) {
      wchar_t path[MAX_PATH * 8] = {0};
      if (DragQueryFileW(static_cast<HDROP>(drop), 0, path, MAX_PATH * 8) > 0)
         out.assign(path);
      GlobalUnlock(med.hGlobal);
   }
   ReleaseStgMedium(&med);
   return out;
}

// The bytes behind an STGMEDIUM, whichever medium the source chose to use.
bool mediumBytes(const STGMEDIUM &m, std::vector<uint8_t> &out) {
   out.clear();
   if (m.tymed == TYMED_HGLOBAL && m.hGlobal) {
      const SIZE_T n = GlobalSize(m.hGlobal);
      if (n == 0)
         return false;
      const void *p = GlobalLock(m.hGlobal);
      if (!p)
         return false;
      out.assign(static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n);
      GlobalUnlock(m.hGlobal);
      return true;
   }
   if (m.tymed == TYMED_ISTREAM && m.pstm) {
      STATSTG st{};
      if (FAILED(m.pstm->Stat(&st, STATFLAG_NONAME)) || st.cbSize.QuadPart <= 0)
         return false;
      const size_t n = size_t(st.cbSize.QuadPart);
      out.resize(n);
      LARGE_INTEGER zero{};
      if (FAILED(m.pstm->Seek(zero, STREAM_SEEK_SET, nullptr)))
         return false;
      ULONG got = 0;
      if (FAILED(m.pstm->Read(out.data(), ULONG(n), &got)) || got == 0) {
         out.clear();
         return false;
      }
      out.resize(size_t(got));
      return true;
   }
   return false;
}

// A drag that offers the file as content only (no path) is read straight out of
// the data object and written to a temporary file: the arrange area works with
// files, and that keeps the drop path alive for hosts like a clipboard chain.
std::wstring fileFromContentGroup(IDataObject *data) {
   if (!data)
      return std::wstring();
   const UINT cf_desc = cfFileDescriptor();
   const UINT cf_cont = cfFileContents();
   if (!cf_desc || !cf_cont)
      return std::wstring();

   FORMATETC fmt{};
   fmt.cfFormat  = CLIPFORMAT(cf_desc);
   fmt.ptd       = nullptr;
   fmt.dwAspect  = DVASPECT_CONTENT;
   fmt.lindex    = -1;
   fmt.tymed     = TYMED_HGLOBAL;

   STGMEDIUM med{};
   if (FAILED(data->GetData(&fmt, &med)) || med.tymed != TYMED_HGLOBAL || !med.hGlobal)
      return std::wstring();

   std::wstring name;
   auto        *grp = static_cast<const FILEGROUPDESCRIPTORW *>(GlobalLock(med.hGlobal));
   if (grp && grp->cItems > 0)
      name = grp->fgd[0].cFileName;
   GlobalUnlock(med.hGlobal);
   ReleaseStgMedium(&med);
   if (name.empty())
      return std::wstring();

   FORMATETC q{};
   q.cfFormat  = CLIPFORMAT(cf_cont);
   q.ptd       = nullptr;
   q.dwAspect  = DVASPECT_CONTENT;
   q.lindex    = 0;
   q.tymed     = DWORD(TYMED_ISTREAM | TYMED_HGLOBAL); // whatever the source offers

   STGMEDIUM body{};
   if (FAILED(data->GetData(&q, &body)))
      return std::wstring();

   std::vector<uint8_t> bytes;
   const bool           have = mediumBytes(body, bytes);
   ReleaseStgMedium(&body);
   if (!have || bytes.size() <= 12)
      return std::wstring();

   std::wstring out;
   wchar_t      tmp[MAX_PATH * 4] = {0};
   if (GetTempPathW(MAX_PATH * 4 - 24, tmp) > 0) {
      const std::wstring dir = std::wstring(tmp) + kTempFolderName + L"\\";
      const DWORD        err = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
      if ((err == ERROR_SUCCESS || err == ERROR_ALREADY_EXISTS) && out.size() < MAX_PATH * 4) {
         out = dir + name;
         if (!writeFileBytes(out, bytes.data(), bytes.size()))
            out.clear();
      }
   }
   return out;
}

class WindowDropTarget final : public IDropTarget {
public:
   WindowDropTarget(HWND hwnd, DropFileFn fn, DropProbeFn probe, void *ctx)
       : _hwnd(hwnd), _fn(fn), _probe(probe), _ctx(ctx) {}

   HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
      if (!ppv)
         return E_INVALIDARG;
      if (riid == IID_IUnknown || riid == IID_IDropTarget) {
         *ppv = static_cast<IDropTarget *>(this);
         AddRef();
         return S_OK;
      }
      *ppv = nullptr;
      return E_NOINTERFACE;
   }

   ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&_ref)); }
   ULONG STDMETHODCALLTYPE Release() override {
      const ULONG left = ULONG(InterlockedDecrement(&_ref));
      if (left == 0)
         delete this;
      return left;
   }

   HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *data, DWORD, POINTL pt, DWORD *effect) override {
      if (!data || !effect)
         return E_INVALIDARG;
      _file   = accepts(data) ? firstDropFile(data) : std::wstring();
      _bytes  = _file.empty() ? fileFromContentGroup(data) : std::wstring();
      if (_file.empty())
         _file = _bytes;
      *effect = hover(_file, pt);
      return S_OK;
   }

   HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD *effect) override {
      if (!effect)
         return E_INVALIDARG;
      *effect = hover(_file, pt);
      return S_OK;
   }

   HRESULT STDMETHODCALLTYPE DragLeave() override {
      if (_probe)
         _probe(_ctx, std::wstring(), POINT{-1, -1}); // let the ui drop its feedback
      _last = DROPEFFECT_NONE;
      return S_OK;
   }

   HRESULT STDMETHODCALLTYPE Drop(IDataObject *data, DWORD, POINTL pt, DWORD *effect) override {
      if (!data || !effect)
         return E_INVALIDARG;
      *effect = DROPEFFECT_NONE;
      if (!_hwnd || !_fn)
         return S_OK;

      POINT client{ LONG(pt.x), LONG(pt.y) };
      ScreenToClient(_hwnd, &client);

      std::vector<std::wstring> files;
      if (accepts(data)) {
         FORMATETC fmt{};
         fmt.cfFormat  = CF_HDROP;
         fmt.ptd       = nullptr;
         fmt.dwAspect  = DVASPECT_CONTENT;
         fmt.lindex    = -1;
         fmt.tymed     = TYMED_HGLOBAL;

         STGMEDIUM med{};
         if (SUCCEEDED(data->GetData(&fmt, &med)) && med.tymed == TYMED_HGLOBAL && med.hGlobal) {
            const HANDLE drop = GlobalLock(med.hGlobal);
            if (drop) {
               auto *hd = static_cast<HDROP>(drop);
               const UINT n = DragQueryFileW(hd, 0xFFFFFFFF, nullptr, 0);
               for (UINT i = 0; i < n; ++i) {
                  wchar_t path[MAX_PATH * 8] = {0};
                  if (DragQueryFileW(hd, i, path, MAX_PATH * 8) == 0)
                     continue;
                  files.push_back(std::wstring(path));
               }
               GlobalUnlock(med.hGlobal);
            }
            ReleaseStgMedium(&med);
         }
      }
      if (files.empty()) {
         // a content only drag (FileGroupDescriptorW): materialise the bytes
         const std::wstring made = fileFromContentGroup(data);
         if (!made.empty())
            files.push_back(made);
      }
      if (files.empty()) {
         // plain text: the path, or a list of paths, is better than nothing
         FORMATETC fmt{};
         fmt.cfFormat  = CF_UNICODETEXT;
         fmt.ptd       = nullptr;
         fmt.dwAspect  = DVASPECT_CONTENT;
         fmt.lindex    = -1;
         fmt.tymed     = TYMED_HGLOBAL;
         STGMEDIUM med{};
         if (SUCCEEDED(data->GetData(&fmt, &med)) && med.tymed == TYMED_HGLOBAL && med.hGlobal) {
            auto *txt = static_cast<const wchar_t *>(GlobalLock(med.hGlobal));
            while (txt && *txt) {
               std::wstring line;
               while (*txt && *txt != L'\r' && *txt != L'\n')
                  line.push_back(*txt++);
               while (*txt == L'\r' || *txt == L'\n')
                  ++txt;
               if (!line.empty() && GetFileAttributesW(line.c_str()) != INVALID_FILE_ATTRIBUTES)
                  files.push_back(line);
            }
            GlobalUnlock(med.hGlobal);
            ReleaseStgMedium(&med);
         }
      }

      for (const std::wstring &f : files) {
         if (_fn(_ctx, f, client))
            *effect = DROPEFFECT_COPY;
      }

      _last = *effect;
      _file.clear();
      _bytes.clear();
      if (_probe)
         _probe(_ctx, std::wstring(), POINT{-1, -1});
      return S_OK;
   }

   // asks the owner whether the drag may land here and updates its feedback
   DWORD hover(const std::wstring &file, const POINTL &screen_pt) {
      POINT client{ LONG(screen_pt.x), LONG(screen_pt.y) };
      if (_hwnd)
         ScreenToClient(_hwnd, &client);
      _last = _probe ? _probe(_ctx, file, client)
                     : (file.empty() ? DWORD(DROPEFFECT_NONE) : DWORD(DROPEFFECT_COPY));
      return _last;
   }

private:
   // the object carries something we can reach as a file path?
   static bool accepts(IDataObject *data) {
      if (!data)
         return false;
      if (const UINT cf = CF_HDROP) {
         FORMATETC fmt{};
         fmt.cfFormat  = CLIPFORMAT(cf);
         fmt.ptd       = nullptr;
         fmt.dwAspect  = DVASPECT_CONTENT;
         fmt.lindex    = -1;
         fmt.tymed     = TYMED_HGLOBAL;
         if (SUCCEEDED(data->QueryGetData(&fmt)))
            return true;
      }
      if (const UINT cf = cfFileDescriptor()) {
         FORMATETC fmt{};
         fmt.cfFormat  = CLIPFORMAT(cf);
         fmt.ptd       = nullptr;
         fmt.dwAspect  = DVASPECT_CONTENT;
         fmt.lindex    = -1;
         fmt.tymed     = TYMED_HGLOBAL;
         if (SUCCEEDED(data->QueryGetData(&fmt)))
            return true;
      }
      return false;
   }

   long         _ref   = 1;
   HWND         _hwnd  = nullptr;
   DropFileFn   _fn    = nullptr;
   DropProbeFn  _probe = nullptr;
   void        *_ctx   = nullptr;
   DWORD        _last  = DROPEFFECT_NONE;
   std::wstring _file;  // the path the current drag offers
   std::wstring _bytes; // set when a content only drag was written to a temp file
};

} // namespace

// ------------------------------------------------------------------ init
bool oleEnsureInit(HRESULT *out_hr) {
   if (g_com_done) {
      if (out_hr)
         *out_hr = g_ole_hr;
      return g_com_owned;
   }
   g_com_done = true;
   const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
   g_ole_hr         = hr;
   g_com_owned      = SUCCEEDED(hr); // RPC_E_CHANGED_MODE: the host owns the model
   if (out_hr)
      *out_hr = hr;
   return g_com_owned;
}

// DoDragDrop / SHDoDragDrop want more than COM: the OLE library has to be
// initialised on the calling thread (message filter, clipboard support). A host
// that only did CoInitializeEx leaves us with OLE_E_NOTRUNNING, which is what
// "the host or the desktop refused the drag" usually turns out to be.
bool oleEnsureFullInit(HRESULT *out_hr, bool *already_full) {
   oleEnsureInit(out_hr);
   if (already_full)
      *already_full = g_ole_full;
   if (g_ole_full)
      return true;

   const HRESULT hr = OleInitialize(nullptr);
   if (SUCCEEDED(hr)) {
      g_ole_full = true;
      if (out_hr)
         *out_hr = hr;
      return true;
   }
   // The thread runs a different COM model, or OLE refuses to start. The drag can
   // still work - the host may have initialised OLE for itself - but the code
   // must be reported, that is the whole point of the diagnostics.
   if (out_hr)
      *out_hr = hr;
   return false;
}

void oleUninit() {
   if (g_ole_full)
      OleUninitialize();
   else if (g_com_owned)
      CoUninitialize();
   g_com_owned = false;
   g_com_done  = false;
   g_ole_full  = false;
   g_ole_hr    = S_OK;
}

// ------------------------------------------------------------------ drop target
bool oleAddDropTarget(HWND hwnd, DropFileFn fn, DropProbeFn probe, void *ctx, HRESULT *out_hr) {
   if (!hwnd || !fn)
      return false;
   oleEnsureInit(); // the host may already own the COM initialisation of this thread

   auto *target = new (std::nothrow) WindowDropTarget(hwnd, fn, probe, ctx);
   if (!target)
      return false;

   HRESULT hr = RegisterDragDrop(hwnd, target);
   if (FAILED(hr)) {
      // A host may have initialised COM but not OLE, and drag & drop wants the
      // full OLE initialisation on this thread.
      bool already_full = false;
      oleEnsureFullInit(nullptr, &already_full);
      if (!already_full)
         hr = RegisterDragDrop(hwnd, target);
   }
   target->Release(); // OLE keeps its own reference until RevokeDragDrop
   if (out_hr)
      *out_hr = hr;
   return SUCCEEDED(hr);
}

void oleRemoveDropTarget(HWND hwnd) {
   if (!hwnd)
      return;
   RevokeDragDrop(hwnd);
}

// ------------------------------------------------------------------ drag out
// 1. The shell path: SHCreateDataObject builds the data object Explorer uses
//    (CF_HDROP, FileGroupDescriptorW + FileContents, the preferred drop effect
//    and friends) and SHDoDragDrop runs the loop with the shell's drag helper.
//    That is the form a DAW accepts - and it is also the only helper that bridges
//    to a host that listens for the plain WM_DROPFILES message instead of an OLE
//    drop target, which is why the shell route is always tried first.
// The shell's data object is what a host reads when the drag runs through
// `SHDoDragDrop` - and what it reads is exactly the question "was the information we
// need on offer?". So the shell's object is wrapped: every format the target names
// (through QueryGetData or GetData) is recorded in the ask list, which the drag log
// prints as `asked of us: ...`. Nothing is changed on the way through.
// The answer the shell's own object gave, recorded honestly: only `S_OK` means "here it
// is". `S_FALSE` (0x00000001) means "the form you asked for is not how I carry it", and
// the shell answers a *file system* item that way for CF_HDROP as well as for the forms
// it never carries. Reading S_FALSE as success is what made the old log line show
// `CF_HDROP (given)` for a drag that handed the target nothing it could use.
void noteAskShell(CLIPFORMAT cf, LONG lindex, DWORD asked_tymed, HRESULT hr) {
   noteAsk(cf, lindex, hr == S_OK ? ask_given : ask_refused, asked_tymed, 0, hr);
}

// The shell's object is wrapped by this: every format the target names is recorded, and
// - new since 0.14.11 - whatever the shell refuses is answered from our own payload.
// For a file system item the shell offers CF_HDROP, the id list and the drop effects,
// but **not** FileGroupDescriptorW / FileContents (those are for virtual files) nor the
// drag-state formats a careful target reads first. A target that asks those and is
// refused gets a log line full of "(we have no such thing)" and may quietly drop
// nothing; behind this wrapper it is answered.
class ShellDataObject final : public IDataObject {
public:
   ShellDataObject(IDataObject *inner, FileDataObject *mine)
       : _inner(inner), _mine(mine) {
      _inner->AddRef();
      _mine->quiet(true); // the wrapper records; the payload object stays silent
      _mine->AddRef();
   }

   HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
      if (!ppv)
         return E_INVALIDARG;
      if (riid == IID_IUnknown || riid == IID_IDataObject) {
         *ppv = static_cast<IDataObject *>(this);
         AddRef();
         return S_OK;
      }
      return _inner->QueryInterface(riid, ppv);
   }

   ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&_ref)); }
   ULONG STDMETHODCALLTYPE Release() override {
      const ULONG left = ULONG(InterlockedDecrement(&_ref));
      if (left == 0) {
         _inner->Release();
         _mine->Release();
         delete this;
      }
      return left;
   }

   // CF_HDROP carries the point where the drag stands. The shell's object fills it with
   // the point the drag was **picked up** at - inside the plug-in's window - and a target
   // that places the item by `DragQueryPoint` then puts it somewhere the user is not
   // looking at. The block is rewritten with the live pointer as it goes out.
   void patchDropPoint(STGMEDIUM *m) {
      if (!m || m->tymed != TYMED_HGLOBAL || !m->hGlobal)
         return;
      const SIZE_T size = GlobalSize(m->hGlobal);
      if (size < sizeof(DROPFILES))
         return;
      auto *df = static_cast<DROPFILES *>(GlobalLock(m->hGlobal));
      if (df) {
         df->pt = liveDragPoint(df->pt);
         GlobalUnlock(m->hGlobal);
      }
   }

   HRESULT STDMETHODCALLTYPE GetData(FORMATETC *f, STGMEDIUM *m) override {
      if (!f || !m)
         return E_INVALIDARG;
      const HRESULT hr = _inner->GetData(f, m);
      noteAskShell(f->cfFormat, f->lindex, f->tymed, hr);
      if (hr == S_OK) {
         if (f->cfFormat == CF_HDROP)
            patchDropPoint(m);
         return S_OK;
      }
      // S_FALSE with a medium in hand is still data - hand it over as the success the
      // target is looking for, with the drop point corrected.
      if (SUCCEEDED(hr) && m->tymed != TYMED_NULL) {
         if (f->cfFormat == CF_HDROP)
            patchDropPoint(m);
         return S_OK;
      }
      // The shell gave nothing usable (S_FALSE without data, or a refusal). For a file
      // system item that is the normal answer to FileGroupDescriptorW / FileContents,
      // InShellDragLoop, DropDescription and the url forms - ours carries them.
      ZeroMemory(m, sizeof(*m));
      if (_mine->answers(f->cfFormat, f->lindex, f->tymed) && SUCCEEDED(_mine->GetData(f, m))) {
         noteAsk(f->cfFormat, f->lindex, ask_supplied, f->tymed);
         return S_OK;
      }
      return hr;
   }

   HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *f, STGMEDIUM *m) override {
      if (!f || !m)
         return E_INVALIDARG;
      const HRESULT hr = _inner->GetDataHere(f, m);
      noteAskShell(f->cfFormat, f->lindex, f->tymed, hr);
      if (hr == S_OK)
         return S_OK;
      if (_mine->answers(f->cfFormat, f->lindex, f->tymed) && SUCCEEDED(_mine->GetDataHere(f, m))) {
         noteAsk(f->cfFormat, f->lindex, ask_supplied, f->tymed);
         return S_OK;
      }
      return hr;
   }

   HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *f) override {
      if (!f)
         return E_INVALIDARG;
      const HRESULT hr = _inner->QueryGetData(f);
      noteAskShell(f->cfFormat, f->lindex, f->tymed, hr);
      if (hr == S_OK)
         return S_OK;
      // S_FALSE is "not in the form you asked for", and a target that insists on S_OK has
      // just been turned down for CF_HDROP itself. Our object answers, so say yes.
      if (_mine->answers(f->cfFormat, f->lindex, f->tymed)) {
         noteAsk(f->cfFormat, f->lindex, ask_supplied, f->tymed);
         return S_OK;
      }
      return hr;
   }

   HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *in, FORMATETC *out) override {
      return _inner->GetCanonicalFormatEtc(in, out);
   }

   HRESULT STDMETHODCALLTYPE SetData(FORMATETC *f, STGMEDIUM *m, BOOL release) override {
      return _inner->SetData(f, m, release);
   }

   // Both sets on offer: what the shell carries plus what we carry. A target that
   // enumerates before it asks must see the supplemented formats too, or it never asks.
   HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dir, IEnumFORMATETC **pen) override {
      if (!pen)
         return E_INVALIDARG;
      *pen = nullptr;
      std::vector<FORMATETC> all;
      IEnumFORMATETC        *en = nullptr;
      if (SUCCEEDED(_inner->EnumFormatEtc(dir, &en)) && en) {
         FORMATETC one{};
         while (en->Next(1, &one, nullptr) == S_OK)
            all.push_back(one);
         en->Release();
      }
      if (dir == DATADIR_GET)
         for (const FORMATETC &f : _mine->formats()) {
            bool seen = false;
            for (const FORMATETC &e : all)
               if (e.cfFormat == f.cfFormat && e.lindex == f.lindex) {
                  seen = true;
                  break;
               }
            if (!seen)
               all.push_back(f);
         }
      if (all.empty())
         return _inner->EnumFormatEtc(dir, pen); // the shell's own answer, whatever it is
      auto *both = new (std::nothrow) FormatEnum(std::move(all));
      if (!both)
         return E_OUTOFMEMORY;
      *pen = static_cast<IEnumFORMATETC *>(both);
      return S_OK;
   }

   HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *f, DWORD advf, IAdviseSink *sink, DWORD *p) override {
      return _inner->DAdvise(f, advf, sink, p);
   }

   HRESULT STDMETHODCALLTYPE DUnadvise(DWORD ad) override { return _inner->DUnadvise(ad); }

   HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **pen) override {
      return _inner->EnumDAdvise(pen);
   }

private:
   IDataObject   *_inner; // the shell's object
   FileDataObject *_mine; // ours: answers what the shell refuses
   long           _ref = 1;
};

// The shell's object behind our supplementing wrapper (see ShellDataObject). Returns
// the object to offer, or nullptr when either part could not be made; the reference to
// the shell's object is handed to the wrapper.
static IDataObject *wrapShellObject(IDataObject *shell_object, const std::wstring &file, POINT pt) {
   auto *mine = new (std::nothrow) FileDataObject(std::vector<std::wstring>{file}, pt);
   if (!mine)
      return nullptr;
   auto *offered = new (std::nothrow) ShellDataObject(shell_object, mine);
   mine->Release(); // the wrapper holds its own reference
   return offered;
}

HRESULT shellDrag(HWND hwnd, const std::wstring &file, DWORD effects, DWORD *effect, bool own_source) {
   PIDLIST_ABSOLUTE  pidl = ILCreateFromPathW(file.c_str());
   if (!pidl)
      return E_INVALIDARG;

   IDataObject      *data  = nullptr;
   LPCITEMIDLIST     items[1] = {pidl};
   HRESULT           hr =
       SHCreateDataObject(nullptr, 1, items, nullptr, IID_IDataObject, reinterpret_cast<void **>(&data));
   if (FAILED(hr) || !data) {
      CoTaskMemFree(pidl);
      return FAILED(hr) ? hr : E_OUTOFMEMORY;
   }

   POINT pt{};
   if (!GetCursorPos(&pt) && hwnd)
      ClientToScreen(hwnd, &pt);

   // record what the target asks, answer what the shell refuses, and put the live
   // pointer into CF_HDROP (see ShellDataObject)
   IDataObject *offered = wrapShellObject(data, file, pt);
   if (offered)
      data->Release(); // the wrapper holds the only reference from here on
   else
      offered = data;

   DragSource *src = own_source ? new (std::nothrow) DragSource() : nullptr;
   if (own_source && !src) {
      offered->Release();
      CoTaskMemFree(pidl);
      return E_OUTOFMEMORY;
   }

   hr = SHDoDragDrop(hwnd, offered, src, effects, effect);
   if (src)
      src->Release();
   offered->Release();
   CoTaskMemFree(pidl);
   return hr;
}

// 2. Plain OLE with our own data object, for a host whose shell helpers are not
//    available (or a shell that refuses them).
HRESULT oleDrag(HWND hwnd, const std::wstring &file, DWORD effects, DWORD *effect) {
   // CF_HDROP carries the point the drag was picked up at; a host that asks
   // DragQueryPoint where to place the item reads that value, and a zero lands the
   // item at the top left of the arrange - accepted, but out of sight.
   POINT pt{};
   if (!GetCursorPos(&pt) && hwnd)
      ClientToScreen(hwnd, &pt);
   auto *data = new (std::nothrow) FileDataObject(std::vector<std::wstring>{file}, pt);
   auto *src  = new (std::nothrow) DragSource();
   if (!data || !src) {
      if (data)
         data->Release();
      if (src)
         src->Release();
      return E_OUTOFMEMORY;
   }

   const HRESULT hr = DoDragDrop(data, src, effects ? effects : DROPEFFECT_COPY, effect);
   data->Release();
   src->Release();
   (void)hwnd; // DoDragDrop tracks the pointer itself, the window is only the owner
   return hr;
}

// The verdict in words, for the drag log.
static std::wstring verdictName(DragOutcome v) {
   switch (v) {
      case DragOutcome::dropped:     return L"dropped (a window took the file)";
      case DragOutcome::cancelled:   return L"cancelled";
      case DragOutcome::refused:     return L"refused (the window under the pointer declined it)";
      case DragOutcome::interrupted: return L"interrupted (the loop never ran in this host)";
      default:                       return L"failed (the drag could not start)";
   }
}

// What a finished drag means is declared with dnd.h: the drag helpers answer with
// more codes than the three usually quoted (the shell hands back its own success
// hints in the 0x000401xx range), and what counts is whether the code says the drag
// **ran** - only `effect` says whether anything took the file. Kept apart from the
// call below so the codes can be checked without running a real drag.
DragOutcome classifyDrag(HRESULT hr, DWORD effect) {
   if (FAILED(hr))
      return hr == DRAGDROP_S_CANCEL ? DragOutcome::cancelled : DragOutcome::failed;
   if (effect != DROPEFFECT_NONE)
      return DragOutcome::dropped;
   // DRAGDROP_S_CONTINUE is not an answer a drag helper is allowed to give for a
   // gesture that came to an end (DoDragDrop documents S_OK / DRAGDROP_S_DROP /
   // DRAGDROP_S_CANCEL / E_UNSPEC). Getting it back means the modal loop was left
   // mid gesture: no drop target was ever asked, so no window can be blamed.
   if (hr == DRAGDROP_S_CONTINUE)
      return DragOutcome::interrupted;
   return hr == DRAGDROP_S_CANCEL ? DragOutcome::cancelled : DragOutcome::refused;
}

// The button, and whether the loop still has a gesture to follow. The caller runs
// the drag again when both say yes, which is what lets a drag a host interrupted
// still land on a track of that host.
bool leftButtonHeld() { return leftButtonDownNow(); }

// ------------------------------------------------------------------ drag diagnostics
// The plain text log every drag out appends (see the note at the top of this file):
// which route ran, which window took the file, what the pointer stood over.
std::wstring dndLogPath() { return dndLogPathLocal(); }
void         dndLog(const std::string &line) { dndLogLocal(line); }
void         dndLog(const std::wstring &line) { dndLogLocal(wideToUtf8Local(line)); }
std::string  windowChainText(HWND own, POINT screen_pt) { return windowChainTextLocal(own, screen_pt); }

// Which part of a host window the pointer came to rest over, when that part is not the
// arrange area. The names below were read from a running REAPER (tools\dnd_probe.ps1):
//   REAPERwnd                       the main window, and the root of all of these
//   REAPERTrackListWindow "trackview"  the arrange itself - THIS is where an item lands
//   REAPERTCPDisplay                the track control panel at the left of the arrange
//   REAPERMCPDisplay                a mixer strip
//   REAPERTimeDisplay / REAPERVirtWndDlgHost / REAPERstatusdisp / WDLTabCtrl / #32770
//                                   the toolbars, the ruler, the docks, the status bar
// An empty answer means "there is nothing to warn about".
std::wstring arrangeViewHint(const std::wstring &cls) {
   if (cls.empty())
      return std::wstring();
   struct Named {
      const wchar_t *cls;
      const wchar_t *what;
   };
   static const Named known[] = {
      {L"REAPERTrackListWindow", nullptr}, // the track view: the right place to let go
      {L"REAPERwnd",             nullptr}, // the main window, the track view lives in it
      {L"REAPERTCPDisplay",      L"the track control panel of REAPER, at the left of the arrange: let go in the track view, to its right"},
      {L"REAPERMCPDisplay",      L"a mixer strip of REAPER: let go in the track view of the arrange instead"},
      {L"REAPERTimeDisplay",     L"a time display of REAPER: let go lower down, in the track view"},
      {L"REAPERVirtWndDlgHost",  L"a toolbar or docked window of REAPER: let go in the track view"},
      {L"REAPERstatusdisp",      L"the status bar of REAPER: let go in the track view"},
      {L"WDLTabCtrl",            L"a dock tab of REAPER: let go in the track view"},
   };
   for (const Named &n : known)
      if (_wcsicmp(cls.c_str(), n.cls) == 0)
         return n.what ? std::wstring(n.what) : std::wstring();
   if (windowTakesNoFileDrops(cls))
      return L"a dialog, toolbar or list of the host - that is not the track view of the arrange";
   return std::wstring();
}

bool dragLoopWasCutShort(HRESULT hr, DWORD effect, bool button_still_held) {
   if (!button_still_held)
      return false;         // the pointer came up: the gesture is over, whatever the code says
   if (FAILED(hr))
      return false;         // the drag never started, restarting it answers the same way
   if (effect != DROPEFFECT_NONE)
      return false;         // a window already took the file
   return hr == DRAGDROP_S_CONTINUE;
}

// Does `screen_pt` belong to `hwnd` - the same question a drag answers when it looks
// for a drop target? "Inside its rectangle" is not the same thing: another window (the
// host's own, a tooltip, a stand-in) can sit on top of it, and then it is that window
// which takes the file. So the hit test decides, and the rectangle only answers when the
// hit test finds nothing at all.
bool pointInWindow(HWND hwnd, POINT screen_pt) {
   if (!hwnd)
      return false;
   if (HWND w = WindowFromPoint(screen_pt)) {
      for (HWND t = w; t; t = GetParent(t))
         if (t == hwnd)
            return true;
      return false;
   }
   RECT r{};
   return GetWindowRect(hwnd, &r) && PtInRect(&r, screen_pt) != FALSE;
}

// "<class> \"<title>\"": who the pointer stood on, in one readable line.
std::wstring describeWindow(HWND hwnd) {
   if (!hwnd)
      return std::wstring();
   wchar_t  cls[128]   = {};
   wchar_t  title[160] = {};
   GetClassNameW(hwnd, cls, 127);
   GetWindowTextW(hwnd, title, 159);
   std::wstring out = cls[0] ? std::wstring(cls) : std::wstring(L"a window");
   if (title[0])
      out += L" \"" + std::wstring(title) + L"\"";
   return out;
}

// Which window the pointer ended over. A host that never registered an IDropTarget
// answers with "drop effect none", and naming the window is what turns that into
// something one can act on. The top level window is the one named - but the plug-in's
// own window lives inside the window of the host that holds it, so `own` is what tells
// a drag that came back over this window from a drag that reached a window of the host.
// `cls_out` gets the class of the top level window, `leaf_out` the class of the control
// the pointer stands on, and `no_drop_class` says whether either of the two is a window
// that takes no file drops at all (`windowTakesNoFileDrops`).
std::wstring windowUnderPointer(HWND own, std::wstring *cls_out, bool *inside_own,
                                std::wstring *leaf_out, bool *no_drop_class) {
   POINT p{};
   if (!GetCursorPos(&p))
      return std::wstring();
   HWND w = WindowFromPoint(p);
   if (!w)
      return std::wstring();

   if (inside_own)
      *inside_own = own != nullptr && pointInWindow(own, p);

   HWND       top = GetAncestor(w, GA_ROOT);
   if (!top)
      top = w;

   wchar_t leaf[128] = {};
   wchar_t cls[128]  = {};
   GetClassNameW(w, leaf, 127);
   GetClassNameW(top, cls, 127);

   if (cls_out)
      *cls_out = cls;
   if (leaf_out)
      *leaf_out = leaf;
   if (no_drop_class)
      *no_drop_class = windowTakesNoFileDrops(cls) || windowTakesNoFileDrops(leaf);

   std::wstring out = describeWindow(top);
   if (leaf[0] && _wcsicmp(leaf, cls) != 0)
      out += L" / control " + std::wstring(leaf);
   return out;
}

// A window that carries controls rather than material: a dialog of the host (the class
// #32770 is what Win32 gives every one of them - REAPER's FX chain window "FX: Track 1"
// among them), a toolbar, a tree or list view. Those never take a file drop, and saying so
// is the difference between "the drag is broken" and "let go over its arrange / track
// panel". A window class is only a hint, so this chooses wording, never behaviour.
bool windowTakesNoFileDrops(const std::wstring &cls) {
   if (cls.empty())
      return false;
   static const wchar_t *kinds[] = {L"#32770", L"#32769", L"#32779", L"ToolbarWindow32",
                                    L"SysTreeView32", L"SysListView32", L"SysHeader32",
                                    L"Button", L"Edit", L"STATIC", L"msctls_trackbar32"};
   for (const wchar_t *k : kinds)
      if (_wcsicmp(cls.c_str(), k) == 0)
         return true;
   return false;
}

// ------------------------------------------------------------------ handed to the host
// OLE's modal drag loop is not always usable from inside a host: the plug-in window
// sits in a window the host made, and the loop can be left the moment it starts (the
// helper comes back with DRAGDROP_S_CONTINUE - the answer our own IDropSource had
// just given - while the pointer never left this window). Trying it again changes
// nothing, which is why a hundred attempts fail the way one does.
//
// A drop target does not need that loop. It wants DragEnter, DragOver and Drop with a
// data object and a point. So the gesture is finished by hand here: the same payload a
// drag would carry (CF_HDROP plus FileGroupDescriptorW / FileContents / text / the
// preferred effect) is offered to the drop target of the window the pointer was let go
// over, and what that window answered is reported.
// The drop target a window registered with RegisterDragDrop - or the one its nearest
// parent registered, which is the lookup a drag loop performs when the pointer moves.
// ole32 has that lookup itself: `OleGetDropTarget`. This SDK declares neither the
// function nor its import, but ole32.dll exports it, so it is taken at runtime and is
// the first thing tried - it unwraps what the window property holds and answers with an
// interface this call owns.
// Failing that, the property itself is read the way ole32 keeps it: `RegisterDragDrop`
// stores the interface in the window property "OleDropTargetInterface". For a window of
// *another* process that property holds a marshalling structure rather than the
// interface, so the process is checked before the value is used as a pointer; `foreign`
// reports that. `how_out` names the lookup that worked, `owned_out` whether the returned
// pointer is already owned by us (ole32's answer) or still has to be AddRef'd.
typedef HRESULT(STDAPICALLTYPE *GetDropTargetFn)(HWND, IDropTarget **);

static GetDropTargetFn oleGetDropTargetFn() {
   static const GetDropTargetFn fn = []() -> GetDropTargetFn {
      const HMODULE mod = GetModuleHandleW(L"ole32.dll");
      if (!mod)
         return nullptr;
      return reinterpret_cast<GetDropTargetFn>(GetProcAddress(mod, "OleGetDropTarget"));
   }();
   return fn;
}

static IDropTarget *registeredDropTarget(HWND w, HWND *owner_out, bool *foreign_out,
                                         const char **how_out = nullptr,
                                         bool *owned_out = nullptr) {
   if (how_out)
      *how_out = "no drop target";
   if (owned_out)
      *owned_out = false;
   if (!w)
      return nullptr;

   DWORD pid = 0;
   GetWindowThreadProcessId(w, &pid);
   if (foreign_out)
      *foreign_out = pid != GetCurrentProcessId();

   if (const GetDropTargetFn fn = oleGetDropTargetFn()) {
      IDropTarget *pdt = nullptr;
      if (SUCCEEDED(fn(w, &pdt)) && pdt) {
         if (owner_out)
            *owner_out = w;
         if (how_out)
            *how_out = "OleGetDropTarget";
         if (owned_out)
            *owned_out = true;
         return pdt; // ole32 handed us a reference of our own
      }
   }

   for (HWND t = w; t; t = GetParent(t)) {
      const HANDLE h = GetPropW(t, L"OleDropTargetInterface");
      if (!h)
         continue;
      if (owner_out)
         *owner_out = t;
      DWORD tpid = 0;
      GetWindowThreadProcessId(t, &tpid);
      if (tpid != GetCurrentProcessId()) {
         if (foreign_out)
            *foreign_out = true;
         return nullptr; // not an interface pointer: using it would crash
      }
      if (foreign_out)
         *foreign_out = false;
      if (how_out)
         *how_out = "window property";
      return static_cast<IDropTarget *>(static_cast<void *>(h));
   }
   return nullptr;
}

bool dropFileOnWindow(HWND hwnd, const std::wstring &file, POINT screen_pt,
                      HandDropResult *out, std::wstring *error) {
   HandDropResult res;
   res.window = describeWindow(hwnd);

   // What kind of window is this? An accepted drop only means the bytes went there;
   // whether that window can place a file is a separate question, and the caller needs
   // the answer to say "the track panel took it, the arrange never did" instead of
   // cheering about a drop that left nothing behind.
   wchar_t leaf_cls[128] = {};
   if (hwnd)
      GetClassNameW(hwnd, leaf_cls, 127);
   res.cls = leaf_cls[0] ? std::wstring(leaf_cls) : std::wstring();
   HWND     top      = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
   wchar_t  top_cls[128] = {};
   if (top)
      GetClassNameW(top, top_cls, 127);
   const std::wstring root_cls = top_cls[0] ? std::wstring(top_cls) : std::wstring();
   res.view_hint   = arrangeViewHint(res.cls.empty() ? root_cls : res.cls);
   if (res.view_hint.empty())
      res.view_hint = arrangeViewHint(root_cls);
   res.tool_window = windowTakesNoFileDrops(res.cls) || windowTakesNoFileDrops(root_cls);

   dragResetAsks(); // what this window names is its own list

   if (!hwnd) {
      if (error)
         *error = L"there is no window to hand the file to";
      if (out)
         *out = res;
      return false;
   }
   if (file.empty() || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
      if (error)
         *error = L"the file to hand over is not readable";
      if (out)
         *out = res;
      return false;
   }

   // The target is OLE, so OLE has to be running on this thread (message filter too).
   oleEnsureFullInit();

   IDataObject *data = nullptr;
   if (!createFileDataObject(std::vector<std::wstring>{file}, &data, screen_pt) || !data) {
      if (error)
         *error = L"the file could not be offered to " + res.window;
      if (out)
         *out = res;
      return false;
   }

   // The same lookup a drag loop performs when the pointer moves: that window, then
   // its parents until one of them registered a drop target.
   HWND        target_owner = nullptr;
   bool        foreign      = false;
   bool        owned        = false;
   const char *how          = "no drop target";
   IDropTarget *target      = registeredDropTarget(hwnd, &target_owner, &foreign, &how, &owned);
   res.lookup               = how;
   if (foreign) {
      data->Release();
      dndLog("  hand off: the drop target of " + wideToUtf8Local(describeWindow(target_owner))
             + " belongs to another process (cannot be reached from here)");
      if (error)
         *error = describeWindow(target_owner) + L" belongs to another process, so its "
               L"drop target cannot be reached from here - paste the file (Ctrl+V)";
      res.foreign = true;
      res.hr      = E_NOINTERFACE;
      if (out)
         *out = res;
      return false;
   }
   if (!target) {
      data->Release();
      if (error)
         *error = L"no window up from " + res.window + L" has a drop target registered";
      res.hr = E_NOINTERFACE;
      if (out)
         *out = res;
      return false;
   }

   // The window property holds an unowned pointer: hold a reference of our own across
   // the calls. What ole32's own lookup hands back is already ours to release.
   if (!owned)
      target->AddRef();

   res.asked  = true;
   const POINTL where{LONG(screen_pt.x), LONG(screen_pt.y)};
   DWORD        effect = DROPEFFECT_NONE;

   // Ask the way a drag hover asks. Whatever it agrees to is what may be dropped:
   // a target that says "nothing" for both DragEnter and DragOver is left alone
   // (calling Drop anyway could put the file somewhere the user never meant it, the
   // desktop being the loudest example of a target that would happily take it).
   res.hr = target->DragEnter(data, MK_LBUTTON, where, &effect);
   if (SUCCEEDED(res.hr) && effect == DROPEFFECT_NONE)
      res.hr = target->DragOver(MK_LBUTTON, where, &effect);

   if (effect == DROPEFFECT_NONE) {
      target->DragLeave();
      res.effect = DROPEFFECT_NONE;
      target->Release();
      data->Release();
      res.queries    = dragAskedCount();
      res.asked_text = dragAskedText();
      dndLog("  hand off: " + wideToUtf8Local(res.window) + " answered drop effect none, no Drop");
      dndLog("  hand off: it asked of us: " + res.asked_text + " (" + std::to_string(res.queries)
             + " format request(s) reached our data object)");
      if (error)
         *error = L"no drop target wants the file there (" + res.window
               + L" answered drop effect none)";
      if (out)
         *out = res;
      return false;
   }

   DWORD want = effect;
   const HRESULT dropped = target->Drop(data, MK_LBUTTON, where, &want);
   res.queries    = dragAskedCount();
   res.asked_text = dragAskedText();
   dndLog("  hand off: Drop on " + wideToUtf8Local(res.window) + " (class " + wideToUtf8Local(res.cls)
          + ", target found by " + res.lookup + ") answered OLE 0x"
          + wideToUtf8Local(hrHex(dropped)) + ", effect " + std::to_string(unsigned long(want)));
   dndLog("  asked of us: " + res.asked_text + " (" + std::to_string(res.queries)
          + " format request(s) reached our data object)");
   if (!res.view_hint.empty())
      dndLog("  hand off: that window is not the arrange area: " + wideToUtf8Local(res.view_hint));
   dndLog("RESULT " + dragResultLine("hand off (" + res.lookup + ")", dropped, want, 0,
                                     (SUCCEEDED(dropped) && want != DROPEFFECT_NONE)
                                         ? "taken by hand"
                                         : "refused by hand",
                                     wideToUtf8Local(res.window), res.queries));

   if (SUCCEEDED(dropped) && want != DROPEFFECT_NONE) {
      res.effect = want;
      res.hr     = dropped;
      target->Release();
      data->Release();
      if (out)
         *out = res;
      return true;
   }

   // Nothing was taken: leave the target as a cancelled drag would have.
   target->DragLeave();
   res.effect = want;
   res.hr     = dropped;
   target->Release();
   data->Release();
   if (error)
      *error = res.window + L" was handed the file and answered drop effect none (OLE 0x"
            + hrHex(dropped) + L")";
   if (out)
      *out = res;
   return false;
}

// The file handed over the way Explorer's drops arrive at a host that watches for the
// plain WM_DROPFILES message instead of registering an OLE drop target: a DROPFILES
// block is allocated and posted to the window, which reads it with DragQueryFile and
// frees it with DragFinish. This is not an OLE call at all, so a host whose modal drag
// loop cannot run - the reason the hand carried drop exists - can still take the file
// through the door it has always had.
// The handle only means something inside this process: a window of another one would
// read garbage, so the process is checked and the attempt refused when it differs.
bool postFileDropMessage(HWND hwnd, const std::wstring &file, POINT screen_pt,
                         HWND *out_window, std::wstring *error) {
   if (!hwnd) {
      if (error)
         *error = L"there is no window to send the file message to";
      return false;
   }
   if (file.empty() || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
      if (error)
         *error = L"the file to send is not readable";
      return false;
   }

   // The message does not bubble: the top level window is the one that usually owns the
   // file-drop handling of an application, so that is where it goes.
   HWND top = GetAncestor(hwnd, GA_ROOT);
   if (!top)
      top = hwnd;

   DWORD pid = 0;
   GetWindowThreadProcessId(top, &pid);
   if (pid != GetCurrentProcessId()) {
      if (error)
         *error = describeWindow(top) + L" belongs to another process, so a file message "
               L"cannot carry the block to it - paste the file (Ctrl+V)";
      dndLog("  file message: refused, " + wideToUtf8Local(describeWindow(top))
             + " belongs to another process");
      return false;
   }

   HGLOBAL h = makeDropFiles(std::vector<std::wstring>{file}, screen_pt);
   if (!h) {
      if (error)
         *error = L"the file list for the drop message could not be built";
      return false;
   }
   if (!PostMessageW(top, WM_DROPFILES, WPARAM(h), 0)) {
      GlobalFree(h); // the receiver never got it, so this side frees it
      if (error)
         *error = L"the window refused the file message (win32 error " + std::to_wstring(GetLastError())
               + L")";
      dndLog("  file message: WM_DROPFILES could not be posted to "
             + wideToUtf8Local(describeWindow(top)));
      return false;
   }
   if (out_window)
      *out_window = top;
   dndLog("  file message: WM_DROPFILES posted to " + wideToUtf8Local(describeWindow(top))
          + " - the window reads it with DragQueryFile and frees it with DragFinish");
   return true;
}

// How far the drag loop may be handed the gesture back when a host leaves it early:
// a loop that returns at once does so every time, so this is a handful of tries with
// a short pause, not a hunt for a loop that finally runs.
static constexpr int       kMaxDragLoopEntries = 3;
static constexpr DWORD     kInstantLoopMs      = 80;

bool startFileDragEx(HWND source, const std::wstring &file, DWORD effects, DWORD *out_effect,
                     std::wstring *error, std::wstring *route, HRESULT *out_hr,
                     DragOutcome *out_outcome, DropWhere *out_where) {
   if (file.empty() || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
      if (error)
         *error = L"the file to drag is not readable";
      return false;
   }

   // The drag needs OLE on this thread. Ask for it up front: a host that only did
   // CoInitializeEx would otherwise reject the drag with OLE_E_NOTRUNNING
   // (0x800401e3) without ever showing a drag cursor.
   HRESULT ole_hr       = S_OK;
   bool    already_full = false;
   oleEnsureFullInit(&ole_hr, &already_full);

   const DWORD    wanted = effects ? effects : DROPEFFECT_COPY;
   DWORD          effect = DROPEFFECT_NONE;
   HRESULT        hr     = E_FAIL;
   std::wstring   which;
   int            entered = 0;
   DWORD          loop_ms = 0;

   {
      POINT at{};
      GetCursorPos(&at);
      dragResetAsks(); // one gesture, one list of what the target named
      dndLog("drag out: file " + wideToUtf8Local(file) + ", effects " + std::to_string(unsigned(wanted))
             + ", source " + (source ? "given" : "none"));
      dndLog("  at the start: " + windowChainTextLocal(source, at));
      dndLog("  payload: " + dragPayloadSummary(file));
   }

   for (;;) {
      ++entered;
      effect = DROPEFFECT_NONE; // one entry into the loop, one answer out of it
      hr     = E_FAIL;
      which.clear();

      const ULONGLONG began = GetTickCount64();

      // Three ways out, tried in order until one gives an answer to work with: the
      // shell's data object with the shell's helper (what Explorer does when a file is
      // dragged), the same helper with its own drop source, and plain DoDragDrop with
      // our data object. A code that is FAILED moves on, and so does DRAGDROP_S_CONTINUE
      // with no effect - a host that cannot run the shell's loop may well run the plain
      // one, and taking that code as the final answer is what made every attempt look
      // identical in the log.
      for (int way = 0; way < 3; ++way) {
         effect = DROPEFFECT_NONE;
         const size_t asks_before = dragAskMark(); // one ask list per route
         switch (way) {
            case 0:
               if (!source)
                  continue;
               hr    = shellDrag(source, file, wanted, &effect, true);
               which = L"shell";
               break;
            case 1:
               if (!source)
                  continue;
               hr    = shellDrag(source, file, wanted, &effect, false);
               which = L"shell(default source)";
               break;
            default:
               hr    = oleDrag(source, file, wanted, &effect);
               which = L"ole";
               break;
         }
         if (hr == OLE_E_NOTRUNNING) { // a host that only did CoInitializeEx
            OleInitialize(nullptr);
            hr    = oleDrag(source, file, wanted, &effect);
            which = L"ole(after OleInitialize)";
         }
         // What that one route was asked for: the shell's data object and ours answer
         // differently, and one combined list hid which of the two a host was talking to.
         dndLog("  " + wideToUtf8Local(which) + " asked of us: " + askedSince(asks_before));
         if (SUCCEEDED(hr) && (hr != DRAGDROP_S_CONTINUE || effect != DROPEFFECT_NONE))
            break; // a drop, a cancel, a refusal: something the caller can report
      }
      loop_ms = DWORD(GetTickCount64() - began);
      dndLog("  loop entered " + std::to_string(entered) + ", last route " + wideToUtf8Local(which)
             + " answered OLE 0x" + wideToUtf8Local(hrHex(hr)) + ", effect "
             + std::to_string(unsigned long(effect)) + " in " + std::to_string(loop_ms) + " ms");

      // A host that takes the pointer away leaves OLE's modal loop with the answer
      // our own IDropSource had just handed it: DRAGDROP_S_CONTINUE (0x00040103).
      // No drop target was ever asked for the file then, and the button is still
      // held. Trying again is worth one short pause - but a loop that answers in no
      // time never started at all, and the host's window plumbing is not going to
      // change between attempts. The caller is told, and it finishes the gesture by
      // hand (dropFileOnWindow): the file reaches the same drop target the host
      // registers for its arrange, without a loop.
      if (!dragLoopWasCutShort(hr, effect, leftButtonHeld()))
         break;
      if (entered >= kMaxDragLoopEntries || loop_ms < kInstantLoopMs)
         break;
      Sleep(30); // let the pointer travel before the loop looks at it again
   }

   if (out_effect)
      *out_effect = effect;
   if (out_hr)
      *out_hr = hr;

   // What the drag helper answers is not limited to the three codes usually quoted.
   // The shell hands back its own success hints (0x000401xx and friends), and every
   // one of them means the same thing: the drag **ran** and the pointer came up
   // somewhere - whether anything took the file is carried by `effect`, not by the
   // code. Only a FAILED code means the drag could not start. Accepting just
   // DRAGDROP_S_DROP / _CANCEL / S_OK used to report a drag that the DAW had already
   // taken as "the drag could not start (shell): OLE 0x00040103", and pushed the same
   // file to the clipboard on top of a drop that had worked.
   if (route) {
      const std::wstring how = effect != DROPEFFECT_NONE
                                   ? std::wstring(L", accepted effect ") + std::to_wstring(unsigned long(effect))
       : classifyDrag(hr, effect) == DragOutcome::cancelled
           ? std::wstring(L", cancelled (code ") + hrHex(hr) + L")"
           : std::wstring(L", nothing took it (code ") + hrHex(hr) + L")";
      *route = which + (entered > 1 ? L", loop entered " + std::to_wstring(entered) + L" times"
                                    : std::wstring())
               + L", loop ran " + std::to_wstring(loop_ms) + L" ms" + how;
   }

   // Which window the pointer came to rest over. Only worth asking when the drag did
   // not carry the file: this is the sentence the user reads, and it has to name the
   // right window. The plug-in's own window lives inside the window of the host that
   // holds it (REAPER puts it in a dialog of class #32770 titled "FX: Track 1"), so a
   // drag that never left this window used to be reported as a refusal by that very
   // dialog - while the host had never been asked for the file at all.
   DragOutcome  verdict = classifyDrag(hr, effect);
   std::wstring where, cls, leaf;
   bool         inside_own = false, no_drop_class = false;
   if (verdict == DragOutcome::dropped || verdict == DragOutcome::refused ||
       verdict == DragOutcome::interrupted) {
      where = windowUnderPointer(source, &cls, &inside_own, &leaf, &no_drop_class);
      if (verdict == DragOutcome::refused && inside_own)
         verdict = DragOutcome::cancelled; // the pointer came back home: nothing was declined
   }
   if (out_outcome)
      *out_outcome = verdict;
   // An accepted drop is only good news when the window that accepted it can actually
   // place the file. Who took it belongs in the report either way.
   if (out_where) {
      out_where->window      = where;
      out_where->inside_own  = inside_own;
      out_where->tool_window = no_drop_class;
      out_where->view_hint   = arrangeViewHint(leaf.empty() ? cls : leaf);
      if (out_where->view_hint.empty())
         out_where->view_hint = arrangeViewHint(cls);
   }

   {
      POINT at{};
      GetCursorPos(&at);
      dndLog("  verdict: " + wideToUtf8Local(verdictName(verdict)) + ", effect "
             + std::to_string(unsigned long(effect)) + ", OLE 0x" + wideToUtf8Local(hrHex(hr))
             + ", loop " + std::to_string(loop_ms) + " ms, attempts " + std::to_string(entered)
             + ", button " + (leftButtonDownNow() ? "still down" : "up"));
      dndLog("  " + windowChainTextLocal(source, at));
      if (!where.empty())
         dndLog("  pointer window: " + wideToUtf8Local(where));
      if (out_where && !out_where->view_hint.empty())
         dndLog("  that window is not the arrange area: " + wideToUtf8Local(out_where->view_hint));
      dndLog("  asked of us: " + dragAskedText() + " (" + std::to_string(dragAskedCount())
             + " format request(s) reached a data object of ours)");
      // The one line worth copying into a report.
      logResult(dragResultLine(wideToUtf8Local(which), hr, effect, loop_ms,
                               wideToUtf8Local(verdictName(verdict)), wideToUtf8Local(where),
                               dragAskedCount()));
      if (error && !error->empty())
         dndLog("  reason: " + wideToUtf8Local(*error));
   }

   switch (verdict) {
      case DragOutcome::dropped:
         return true;
      case DragOutcome::cancelled:
         // The button came back up in this window (or Escape was pressed). Nothing
         // went wrong, so there is nothing to put on the clipboard either.
         if (error)
            *error = inside_own
                       ? std::wstring(L"the pointer came back over this plug-in's own window")
                         + (where.empty() ? std::wstring() : L" (over " + where + L")")
                         + L", so the DAW was never asked for the file: press and drag again "
                           L"and let go over a track lane of the DAW"
                       : std::wstring(L"the drag was cancelled - the button was let go inside "
                                      L"this window, or Escape was pressed");
         return true;
      case DragOutcome::refused:
         // The drag ran end to end; the window under the pointer simply did not want
         // the file. Naming it is what makes that actionable (a host with no OLE drop
         // target, or a drop point on a part of the arrange view that ignores files).
         if (error) {
            *error = std::wstring(L"the window under the pointer declined the file")
                   + (where.empty() ? std::wstring() : L" (" + where + L")")
                   + L", drop effect none (OLE 0x" + hrHex(hr) + L")";
            if (no_drop_class)
               *error += L" - the pointer stood on a tool window of the host, which takes no "
                          L"file drops: let go over its arrange / track panel";
         }
         return true;
      case DragOutcome::interrupted:
         // Not a window saying no: the host left the loop the moment it was entered,
         // and no window was asked for the file. An OLE code alone (0x00040103) reads
         // exactly like a refusal, so the sentence says what actually happened - and
         // where the pointer stood (the plug-in's own window lives inside the host's
         // dialog of class #32770, which is why that dialog was blamed before).
         if (error)
            *error = std::wstring(L"the drag loop never ran in this host (") + which
                   + L" answered OLE 0x" + hrHex(hr) + L" in " + std::to_wstring(loop_ms)
                   + L" ms, " + std::to_wstring(entered) + L" attempt(s))"
                   + (where.empty() ? std::wstring() : L"; the pointer stood on " + where)
                   + (inside_own
                        ? std::wstring(L" - the pointer never left this window: let go over a "
                                       L"track lane of the DAW and the file is handed over by hand")
                        : std::wstring(L" - let go over a track lane of the DAW, or paste the "
                                       L"file (Ctrl+V)"));
         return true;
      case DragOutcome::failed:
      default:
         break;
   }

   if (error)
      *error = L"the drag could not start (" + which + L"): OLE 0x" + hrHex(hr) + L", init 0x"
             + hrHex(ole_hr) + (already_full ? L" (ole already running)" : L" (ole init refused)");
   return false;
}

bool startFileDrag(HWND source, const std::wstring &file, DWORD *out_effect, std::wstring *error) {
   return startFileDragEx(source, file, DROPEFFECT_COPY, out_effect, error);
}

// ------------------------------------------------------------------ clipboard
// The very file the drag offers. A host that refuses the drag always has this
// door left open: Ctrl+V reads the same formats we write here.
bool copyFilesToClipboard(HWND owner, const std::vector<std::wstring> &files, std::wstring *error) {
   if (files.empty()) {
      if (error)
         *error = L"nothing to copy";
      return false;
   }
   for (const std::wstring &f : files) {
      if (f.empty() || GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) {
         if (error)
            *error = L"the file to copy is not readable";
         return false;
      }
   }

   oleEnsureFullInit();

   if (!OpenClipboard(owner)) {
      if (error)
         *error = L"the clipboard is held by another window, try again";
      return false;
   }
   EmptyClipboard();

   bool ok = false;
   if (HGLOBAL h = makeDropFiles(files, POINT{0, 0})) {
      if (SetClipboardData(CF_HDROP, h))
         ok = true; // CF_HDROP alone is enough for every DAW we know of
      else
         GlobalFree(h);
   }

   // FileGroupDescriptorW + FileContents: a host that wants the bytes instead of
   // the path gets them. Best effort, never fatal.
   if (const UINT cf = cfFileDescriptor()) {
      HGLOBAL h = makeFileGroupDescriptor(files);
      if (h && !SetClipboardData(cf, h))
         GlobalFree(h);
   }
   if (const UINT cf = cfFileContents()) {
      for (size_t i = 0; i < files.size(); ++i) {
         HGLOBAL h = makeFileContents(files, int(i));
         if (h && !SetClipboardData(cf, h))
            GlobalFree(h);
      }
   }
   if (const UINT cf = CF_UNICODETEXT) {
      HGLOBAL h = makeWideText(files.front());
      if (h && !SetClipboardData(cf, h))
         GlobalFree(h);
   }
   // The url form as well: a target whose paste reads "UniformResourceLocatorW" - the
   // same set a drag offers - finds it on the clipboard too.
   if (const UINT cf = cfUrlWide()) {
      HGLOBAL h = makeUrlBuffer(files, true);
      if (h && !SetClipboardData(cf, h))
         GlobalFree(h);
   }

   const DWORD win_err = GetLastError();
   CloseClipboard();
   if (!ok && error)
      *error = L"the clipboard refused the file (win32 error " + std::to_wstring(win_err) + L")";
   return ok;
}

bool copyFileToClipboard(HWND owner, const std::wstring &file, std::wstring *error) {
   return copyFilesToClipboard(owner, std::vector<std::wstring>{file}, error);
}

// ------------------------------------------------------------------ test surface
// The same buffers a drag and a paste carry, handed out for the tests to read.
UINT fileDescriptorFormat() { return cfFileDescriptor(); }
UINT fileDescriptorAFormat() { return cfFileDescriptorA(); }
UINT fileContentsFormat() { return cfFileContents(); }
UINT shellIdListFormat() { return cfShellIdList(); }
UINT logicalDropEffectFormat() { return cfLogicalDropEffect(); }
UINT preferredDropEffectFormat() { return cfPreferredDropEffect(); }
UINT inShellDragLoopFormat() { return cfInShellDragLoop(); }
UINT dropDescriptionFormat() { return cfDropDescription(); }
UINT urlWideFormat() { return cfUrlWide(); }
UINT urlAnsiFormat() { return cfUrlAnsi(); }

HGLOBAL dropFilesBuffer(const std::vector<std::wstring> &files, POINT pt) {
   return makeDropFiles(files, pt);
}
HGLOBAL fileGroupDescriptorBuffer(const std::vector<std::wstring> &files) {
   return makeFileGroupDescriptor(files);
}
HGLOBAL fileGroupDescriptorABuffer(const std::vector<std::wstring> &files) {
   return makeFileGroupDescriptorA(files);
}
HGLOBAL shellIdListBuffer(const std::vector<std::wstring> &files) {
   return makeShellIdListArray(files);
}
HGLOBAL fileContentsBuffer(const std::vector<std::wstring> &files, int index) {
   return makeFileContents(files, index);
}
HGLOBAL inShellDragLoopBuffer() { return makeInShellDragLoop(); }
HGLOBAL dropDescriptionBuffer(const std::vector<std::wstring> &files) {
   return makeDropDescription(files);
}
HGLOBAL urlBuffer(const std::vector<std::wstring> &files, bool wide) {
   return makeUrlBuffer(files, wide);
}

// The readable name of a clipboard format id (the registered name, or the well known
// constant's own name).
static std::string formatName(CLIPFORMAT cf) {
   switch (cf) {
      case CF_HDROP:        return "CF_HDROP";
      case CF_TEXT:         return "CF_TEXT";
      case CF_UNICODETEXT:  return "CF_UNICODETEXT";
      default: break;
   }
   wchar_t name[128] = {};
   const int n = GetClipboardFormatNameW(cf, name, 127);
   if (n <= 0)
      return "cf 0x" + std::to_string(unsigned(cf));
   return ansiOf(std::wstring(name, size_t(n)));
}

// The formats the window under the pointer named during the last drag, and whether we
// had each of them: the line the log needs when a drop was accepted but nothing came of
// it. `dragResetAsks` opens a new gesture, `dragAskedCount` counts every query (a
// target that answered "copy" without asking for a single format shows 0), and
// `dragAskedSince` gives the part a single route of the drag collected.
void        dragResetAsks() {
   g_asked.clear();
   g_asked_line.clear();
   g_ask_count     = 0;
   g_hdrop_point_set = false;
}
std::string dragAskedText() { return g_asked_line.empty() ? std::string("nothing was asked of us") : g_asked_line; }
size_t      dragAskedCount() { return g_ask_count; }
size_t      dragAskMark() { return g_asked.size(); }
std::string dragAskedSince(size_t mark) { return askedSince(mark); }

// One line holding everything a report needs, so a user can copy a single line instead
// of a block: the route that ran, its OLE code and the effect it settled on, how long
// the loop was open, the verdict, which window took the file, how many format requests
// reached a data object of ours, and the point that went out inside CF_HDROP - the spot
// a host that asks `DragQueryPoint` places the item at.
std::string dragResultLine(const std::string &route, HRESULT hr, DWORD effect, DWORD loop_ms,
                           const std::string &verdict, const std::string &window,
                           size_t format_requests) {
   const std::string point =
       g_hdrop_point_set
           ? std::to_string(int(g_hdrop_point.x)) + "," + std::to_string(int(g_hdrop_point.y))
           : std::string("not handed");
   return "route=" + (route.empty() ? std::string("none") : route)
        + " ole=0x" + wideToUtf8Local(hrHex(hr))
        + " effect=" + std::to_string(unsigned long(effect))
        + " loop_ms=" + std::to_string(unsigned(loop_ms))
        + " verdict=" + (verdict.empty() ? std::string("unknown") : verdict)
        + " taker=" + (window.empty() ? std::string("(none)") : window)
        + " requests=" + std::to_string(format_requests)
        + " hdrop_point=" + point;
}

// The last `RESULT ...` line of this process, so the plug-in's own log can repeat the
// one line a report needs (the drag log file holds it too).
std::string dragLastResult() { return g_last_result; }

// The shell's object for one file behind the same supplementing wrapper a drag uses, so
// a test can read exactly what a host sees on the shell route.
bool createShellDataObject(const std::wstring &file, IDataObject **out, POINT drag_pt) {
   if (!out)
      return false;
   *out = nullptr;
   if (file.empty() || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
      return false;

   const PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(file.c_str());
   if (!pidl)
      return false;
   IDataObject       *data = nullptr;
   LPCITEMIDLIST      items[1] = {pidl};
   const HRESULT      hr     = SHCreateDataObject(nullptr, 1, items, nullptr, IID_IDataObject,
                                                  reinterpret_cast<void **>(&data));
   CoTaskMemFree(pidl);
   if (FAILED(hr) || !data)
      return false;

   IDataObject *offered = wrapShellObject(data, file, drag_pt);
   if (offered)
      data->Release();
   else
      offered = data;
   if (!offered)
      return false;
   *out = offered; // the caller owns the first reference
   return true;
}

std::string dragPayloadSummary(const std::wstring &file) {
   std::string out;
   IDataObject *data = nullptr;
   if (!createFileDataObject(std::vector<std::wstring>{file}, &data) || !data)
      return "nothing (the data object could not be built)";

   IEnumFORMATETC *en = nullptr;
   if (SUCCEEDED(data->EnumFormatEtc(DATADIR_GET, &en)) && en) {
      FORMATETC   got[32];
      ULONG       n = 0;
      en->Next(32, got, &n);
      en->Release();
      for (ULONG i = 0; i < n; ++i) {
         if (i)
            out += ", ";
         out += formatName(got[i].cfFormat);
      }
   }
   data->Release();

   WIN32_FILE_ATTRIBUTE_DATA attr{};
   if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attr)) {
      const ULONGLONG size = ULONGLONG(attr.nFileSizeLow) | (ULONGLONG(attr.nFileSizeHigh) << 32);
      out += " | " + std::to_string(unsigned long long(size)) + " bytes";
      out += ", " + ansiOf(file);
   } else {
      out += " | the file cannot be read";
   }

   // ...and what stands inside it. "The drop was accepted and nothing appeared" is a
   // question about the content as much as about the formats: a valid .mid holding no
   // note is taken by any host and leaves an empty item - or nothing at all. So the file
   // is parsed here and its facts are reported next to the formats.
   MidiData m;
   if (parseMidiFile(file, m)) {
      out += " | " + std::to_string(m.notes.size()) + " notes";
      if (!m.notes.empty()) {
         int lo = 127, hi = 0;
         for (const Note &n : m.notes) {
            if (n.key < lo) lo = n.key;
            if (n.key > hi) hi = n.key;
         }
         out += ", keys " + std::to_string(lo) + ".." + std::to_string(hi);
      }
      out += ", " + std::to_string(m.division) + " ppq";
      out += ", " + std::to_string(long(m.lengthBeats() * 100.0) / 100.0) + " beats";
      if (!m.tempos.empty())
         out += ", " + std::to_string(long(m.tempos.front().bpm * 10.0) / 10.0) + " bpm";
      if (m.notes.empty())
         out += "  <-- NO NOTE: the drop is taken, but nothing can appear";
   } else {
      out += " | not readable as MIDI: " + (m.error.empty() ? std::string("unknown reason") : m.error);
   }
   return out;
}

IStream *fileContentsStream(const std::vector<std::wstring> &files, int index) {
   return makeFileContentsStream(files, index);
}

bool createFileDataObject(const std::vector<std::wstring> &files, IDataObject **out, POINT drag_pt) {
   if (!out)
      return false;
   *out = nullptr;
   auto *data = new (std::nothrow) FileDataObject(files, drag_pt);
   if (!data)
      return false;
   *out = static_cast<IDataObject *>(data); // the caller owns the first reference
   return true;
}

} // namespace tmv
