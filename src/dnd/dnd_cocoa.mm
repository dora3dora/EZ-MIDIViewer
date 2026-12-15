// Drag out, the clipboard, and the file that arrives from the desktop - on a Mac.
//
// The gesture is run by the plug-in's own view (src/gui/gui_cocoa.mm), because that is how
// AppKit wants it: a dragging session belongs to the view the pointer went down in, and a
// drop is handed to the view that registered for the dragged types. This file is the door
// between that and the language the window code already speaks (effects, outcomes, a result
// line for the log). See src/dnd/dnd_cocoa.h for what has no twin here.
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "core/naming.h"
#include "core/settings.h"
#include "dnd/dnd_cocoa.h"
#include "port/apple/cocoa_view.h"
#include "port/apple/win32_base.h"

namespace tmv {
namespace {

// ---------------------------------------------------------------- the drag log
std::wstring g_log_path;
std::mutex   g_log_mtx;

std::wstring logPathLocal() {
   const std::wstring folder = settingsDataFolder();
   if (folder.empty())
      return kDragLogName;
   return folder + L"\\" + kDragLogName;
}

// ---------------------------------------------------------------- what is on offer
// A Mac drag carries one thing: the file, as a URL. The pasteboard of the session also gets
// the plain path, so a receiver that only reads text still finds the file.
std::string summaryOf(const std::wstring &file) {
   size_t                  bytes = 0;
   WIN32_FIND_DATAW        fd;
   const HANDLE            h = FindFirstFileW(file.c_str(), &fd);
   if (h != INVALID_HANDLE_VALUE) {
      bytes = (size_t(fd.nFileSizeHigh) << 32) | size_t(fd.nFileSizeLow);
      FindClose(h);
   }
   const std::string utf8 = ezUtf8OfWide(file);
   const size_t      sep  = utf8.find_last_of('/');
   const std::string leaf = (sep == std::string::npos) ? utf8 : utf8.substr(sep + 1);
   return "file URL " + leaf + " (" + std::to_string(bytes) + " bytes), the path as text";
}

// ---------------------------------------------------------------- the reads of a receiver
// On Windows a drop target names formats one by one, and that list is what tells an
// imported item from a window that said "copy" and read nothing. Here the receiver reads the
// pasteboard on its own, so what can honestly be reported is what was put on it.
std::vector<std::string> g_reads;
std::mutex               g_reads_mtx;
std::string              g_last_result;

void noteRead(const std::string &what) {
   std::lock_guard<std::mutex> lk(g_reads_mtx);
   g_reads.push_back(what);
}

std::string readsSince(size_t mark) {
   std::lock_guard<std::mutex> lk(g_reads_mtx);
   std::string                 out;
   for (size_t i = mark; i < g_reads.size(); ++i) {
      if (!out.empty())
         out += ", ";
      out += g_reads[i];
   }
   return out;
}

} // namespace

// ---------------------------------------------------------------- no COM here
bool oleEnsureInit(HRESULT *out_hr) {
   if (out_hr)
      *out_hr = S_OK;
   return true;
}
bool oleEnsureFullInit(HRESULT *out_hr, bool *already_full) {
   if (out_hr)
      *out_hr = S_OK;
   if (already_full)
      *already_full = true;
   return true;
}
void oleUninit() {}

DragOutcome classifyDrag(HRESULT hr, DWORD effect) {
   if (FAILED(hr))
      return DragOutcome::failed;
   if (effect != DROPEFFECT_NONE)
      return DragOutcome::dropped;
   return DragOutcome::cancelled;
}

bool leftButtonHeld() { return ([NSEvent pressedMouseButtons] & 1) != 0; }

bool dragLoopWasCutShort(HRESULT hr, DWORD effect, bool button_still_held) {
   // A dragging session never leaves its loop early: the window server runs it to the end.
   (void)hr;
   (void)effect;
   (void)button_still_held;
   return false;
}

// ---------------------------------------------------------------- the drag log
std::wstring dndLogPath() {
   std::lock_guard<std::mutex> lk(g_log_mtx);
   if (g_log_path.empty())
      g_log_path = logPathLocal();
   return g_log_path;
}

void dndLog(const std::string &line) {
   if (line.empty())
      return;
   const std::wstring path = dndLogPath();
   FILE              *f    = _wfopen(path.c_str(), L"ab");
   if (!f)
      return;
   std::fwrite(line.data(), 1, line.size(), f);
   std::fwrite("\n", 1, 1, f);
   std::fclose(f);
}

void dndLog(const std::wstring &line) { dndLog(ezUtf8OfWide(line)); }


// ---------------------------------------------------------------- the windows
// There is no window list to walk on a Mac; the honest answer is this view, named by the
// class the plug-in gave it.
std::wstring describeWindow(HWND hwnd) {
   wchar_t cls[128] = {};
   if (hwnd)
      GetClassNameW(hwnd, cls, 127);
   const std::wstring name = cls[0] ? std::wstring(cls) : std::wstring(L"(no plug-in window)");
   return L"cocoa view " + name;
}

std::string windowChainText(HWND own, POINT screen_pt) {
   (void)screen_pt;
   return "view: " + ezUtf8OfWide(describeWindow(own));
}

std::wstring arrangeViewHint(const std::wstring &name) {
   (void)name;
   return std::wstring();
}

bool windowTakesNoFileDrops(const std::wstring &name) {
   (void)name;
   return false;
}

std::wstring windowUnderPointer(HWND own, std::wstring *cls_out, bool *inside_own, std::wstring *leaf_out,
                                bool *no_drop_class) {
   const std::wstring name = describeWindow(own);
   if (cls_out)
      *cls_out = name;
   if (leaf_out)
      *leaf_out = name;
   if (inside_own)
      *inside_own = true;
   if (no_drop_class)
      *no_drop_class = false;
   return name;
}

// The point GetCursorPos answers here is the point inside this view, in physical pixels -
// so a point inside the view is one that never left it.
bool pointInWindow(HWND hwnd, POINT screen_pt) {
   void *view = hwnd ? ezGuiViewOf(hwnd) : nullptr;
   if (!view)
      return false;
   const NSRect bounds = [(NSView *)view bounds];
   return screen_pt.x >= 0 && screen_pt.y >= 0 && double(screen_pt.x) <= bounds.size.width &&
          double(screen_pt.y) <= bounds.size.height;
}

// ---------------------------------------------------------------- what was on offer
std::string dragPayloadSummary(const std::wstring &file) { return summaryOf(file); }

void dragResetAsks() {
   std::lock_guard<std::mutex> lk(g_reads_mtx);
   g_reads.clear();
}
std::string dragAskedText() { return readsSince(0); }
size_t      dragAskedCount() {
   std::lock_guard<std::mutex> lk(g_reads_mtx);
   return g_reads.size();
}
size_t dragAskMark() {
   std::lock_guard<std::mutex> lk(g_reads_mtx);
   return g_reads.size();
}
std::string dragAskedSince(size_t mark) { return readsSince(mark); }

std::string dragResultLine(const std::string &route, HRESULT hr, DWORD effect, DWORD loop_ms,
                           const std::string &verdict, const std::string &window, size_t format_reads) {
   char code[16];
   std::snprintf(code, sizeof(code), "%08lx", static_cast<unsigned long>(hr));
   return "RESULT route=" + (route.empty() ? std::string("?") : route) + " hr=0x" + code + " effect=" +
          std::to_string(unsigned(effect)) + " loop=" + std::to_string(unsigned(loop_ms)) + "ms verdict=" +
          (verdict.empty() ? std::string("?") : verdict) + " taker=" +
          (window.empty() ? std::string("(none)") : window) + " reads=" + std::to_string(format_reads);
}


// ---------------------------------------------------------------- the drag out
// The view runs the session and blocks until the pointer came up; everything here is the
// bookkeeping around it, so the window code reads the same gesture it reads on Windows.
bool startFileDragEx(HWND source, const std::wstring &file, DWORD effects, DWORD *out_effect, std::wstring *error,
                     std::wstring *route, HRESULT *out_hr, DragOutcome *out_outcome, DropWhere *out_where) {
   if (out_effect)
      *out_effect = DROPEFFECT_NONE;
   if (out_hr)
      *out_hr = S_OK;
   if (route)
      *route = L"cocoa";

   if (file.empty()) {
      if (error)
         *error = L"there is no file to drag";
      if (out_outcome)
         *out_outcome = DragOutcome::failed;
      return false;
   }
   if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
      if (error)
         *error = L"the file is gone: " + file;
      if (out_outcome)
         *out_outcome = DragOutcome::failed;
      return false;
   }

   void *raw = source ? ezGuiViewOf(source) : nullptr;
   if (!raw || ![(id)raw conformsToProtocol:@protocol(EzGuiView)]) {
      if (error)
         *error = L"the plug-in window is not open, so there is nothing to drag from";
      if (out_outcome)
         *out_outcome = DragOutcome::failed;
      return false;
   }

   dragResetAsks();
   noteRead("file URL (given)");
   noteRead("the path as text (given)");
   dndLog("gui: the dragging session starts: " + summaryOf(file) +
          ((effects & DROPEFFECT_MOVE) ? " (move offered)" : " (copy only)"));

   id<EzGuiView> view             = static_cast<id<EzGuiView>>(raw);
   BOOL          inside           = NO;
   const unsigned long long began = GetTickCount64();
   const DWORD   effect           = DWORD([view ezRunFileDrag:ezNSStringOfPath(file) endedInside:&inside]);
   const DWORD   took_ms          = DWORD(GetTickCount64() - began);

   if (out_effect)
      *out_effect = effect;
   if (out_where) {
      out_where->window      = describeWindow(source);
      out_where->view_hint   = std::wstring();
      out_where->inside_own  = inside != NO;
      out_where->tool_window = false;
   }

   DragOutcome how = DragOutcome::refused;
   if (effect != DROPEFFECT_NONE)
      how = DragOutcome::dropped;
   else if (inside != NO)
      how = DragOutcome::cancelled;

   if (out_outcome)
      *out_outcome = how;

   const char *verdict = how == DragOutcome::dropped    ? "dropped"
                        : how == DragOutcome::cancelled ? "cancelled"
                                                        : "refused";
   g_last_result       = dragResultLine("cocoa", S_OK, effect, took_ms, verdict,
                                        ezUtf8OfWide(describeWindow(source)), dragAskedCount());
   dndLog(g_last_result);
   if (how != DragOutcome::dropped && error)
      *error = how == DragOutcome::cancelled ? L"the drag came back into this window"
                                             : L"nothing took the file from the dragging session";
   return true;
}

bool startFileDrag(HWND source, const std::wstring &file, DWORD *out_effect, std::wstring *error) {
   return startFileDragEx(source, file, DROPEFFECT_COPY, out_effect, error, nullptr, nullptr, nullptr, nullptr);
}


// ---------------------------------------------------------------- the clipboard
// The file as a URL - which is what a Mac application pastes - and the path as text for the
// tool that only reads text.
bool copyFilesToClipboard(HWND owner, const std::vector<std::wstring> &files, std::wstring *error) {
   (void)owner;
   if (files.empty()) {
      if (error)
         *error = L"there is no file to put on the clipboard";
      return false;
   }
   NSMutableArray *urls = [NSMutableArray arrayWithCapacity:files.size()];
   for (const std::wstring &f : files) {
      if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES)
         continue;
      [urls addObject:[NSURL fileURLWithPath:ezNSStringOfPath(f)]];
   }
   if (![urls count]) {
      if (error)
         *error = L"none of those files could be read";
      return false;
   }

   NSPasteboard *board = [NSPasteboard generalPasteboard];
   if ([board declareTypes:[NSArray arrayWithObject:NSPasteboardTypeFileURL] owner:nil] == 0) {
      if (error)
         *error = L"another application holds the clipboard";
      return false;
   }
   [board writeObjects:urls];
   if (files.size() == 1)
      [board setString:ezNSStringOfPath(files[0]) forType:NSPasteboardTypeString];

   noteRead("file URL on the clipboard (given)");
   dndLog("gui: the clipboard now holds " + std::to_string(files.size()) + " file URL(s)");
   return true;
}

bool copyFileToClipboard(HWND owner, const std::wstring &file, std::wstring *error) {
   return copyFilesToClipboard(owner, std::vector<std::wstring>{file}, error);
}

// ---------------------------------------------------------------- the way in
// The view keeps the callbacks: it is the one AppKit asks when a drag enters, moves over or
// lands on it.
bool oleAddDropTarget(HWND hwnd, DropFileFn fn, DropProbeFn probe, void *ctx, HRESULT *out_hr) {
   void *raw = hwnd ? ezGuiViewOf(hwnd) : nullptr;
   if (out_hr)
      *out_hr = S_OK;
   if (!raw || ![(id)raw conformsToProtocol:@protocol(EzGuiView)]) {
      if (out_hr)
         *out_hr = E_FAIL;
      return false;
   }
   [(id<EzGuiView>)raw ezSetDropCallbacks:fn probe:probe ctx:ctx];
   return true;
}

void oleRemoveDropTarget(HWND hwnd) {
   void *raw = hwnd ? ezGuiViewOf(hwnd) : nullptr;
   if (!raw || ![(id)raw conformsToProtocol:@protocol(EzGuiView)])
      return;
   [(id<EzGuiView>)raw ezSetDropCallbacks:nullptr probe:nullptr ctx:nullptr];
}

// ---------------------------------------------------------------- the hand carried drop
// A Mac has no drop target to call by hand: the window server owns the gesture. Answering
// "nothing takes the file this way" sends the window code down the clipboard road, which is
// the same file to the same place.
bool dropFileOnWindow(HWND hwnd, const std::wstring &file, POINT screen_pt, HandDropResult *out,
                      std::wstring *error) {
   (void)file;
   (void)screen_pt;
   if (out) {
      *out        = HandDropResult{};
      out->asked  = false;
      out->window = describeWindow(hwnd);
      out->effect = DROPEFFECT_NONE;
      out->lookup = "no drop target on cocoa";
   }
   if (error)
      *error = L"a Mac drag is run by the window server, so a file cannot be handed over by hand";
   return false;
}

bool postFileDropMessage(HWND hwnd, const std::wstring &file, POINT screen_pt, HWND *out_window,
                         std::wstring *error) {
   (void)hwnd;
   (void)file;
   (void)screen_pt;
   if (out_window)
      *out_window = nullptr;
   if (error)
      *error = L"there is no file message to post on a Mac";
   return false;
}

// The last `RESULT ...` line of this process, so the plug-in's own log can repeat the
// one line a report needs (the drag log file holds it too).
std::string dragLastResult() { return g_last_result; }

} // namespace tmv
