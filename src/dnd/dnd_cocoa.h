// Drag out, clipboard, and the drop that comes in - the same door src/dnd/dnd.h opens on
// Windows, answered by the desktop of a Mac (src/dnd/dnd_cocoa.mm).
//
// The names and the shapes are kept on purpose: the window code that arranges a drag has no
// idea which desktop is under it, and its log lines ("the DAW took the merged file", "the
// file is on the clipboard now") stay the one wording a report is built from.
//
// What has no twin here, and what the library therefore answers honestly:
//   - the payload formats (CF_HDROP and friends). On a Mac the file travels as a file URL in
//     a dragging session or on the pasteboard, and the receiver reads it from there. So the
//     "what the window asked us for" line names the URL form instead of a list of formats.
//   - the hand carried drop (the door for a host that cannot run OLE's modal loop). A Mac
//     drag is always run by the window server, so that route is never taken; it answers
//     "no window there takes the file", and the caller falls back to the clipboard.
//   - the window under the pointer. There is no window list to ask, so the answers name this
//     view, and a foreign window is reported as unknown rather than guessed at.
#pragma once

#include <string>
#include <vector>

#include "port/port.h"

namespace tmv {

// There is no COM to initialise here; kept so the window code reads the same on both.
bool oleEnsureInit(HRESULT *out_hr = nullptr);
bool oleEnsureFullInit(HRESULT *out_hr = nullptr, bool *already_full = nullptr);
void oleUninit();

enum class DragOutcome {
   dropped,     // a view took the file
   cancelled,   // the button came back up in our own view, or Escape
   refused,     // the drag ran, but nothing wanted it
   interrupted, // never started properly
   failed       // the drag could not be created
};
DragOutcome classifyDrag(HRESULT hr, DWORD effect);

// Is the left button still held? A dragging session knows this itself, so the window code
// gets "yes" for as long as it is inside one.
bool leftButtonHeld();
bool dragLoopWasCutShort(HRESULT hr, DWORD effect, bool button_still_held);

struct DropWhere {
   std::wstring window;    // the view that took the file
   std::wstring view_hint; // empty: there is no window class to read a warning from
   bool         inside_own = false;
   bool         tool_window = false;
};

// The log every drag appends to, beside the settings file.
std::wstring dndLogPath();
void         dndLog(const std::string &line);
void         dndLog(const std::wstring &line);

std::string  windowChainText(HWND own, POINT screen_pt);
std::wstring arrangeViewHint(const std::wstring &name);
std::wstring windowUnderPointer(HWND own = nullptr, std::wstring *cls_out = nullptr,
                                bool *inside_own = nullptr, std::wstring *leaf_out = nullptr,
                                bool *no_drop_class = nullptr);
bool         windowTakesNoFileDrops(const std::wstring &name);
bool         pointInWindow(HWND hwnd, POINT screen_pt);
std::wstring describeWindow(HWND hwnd);

struct HandDropResult {
   bool         asked  = false;
   bool         foreign = false;
   DWORD        effect = DROPEFFECT_NONE;
   std::wstring window;
   HRESULT      hr     = S_OK;
   std::wstring cls;
   std::wstring view_hint;
   bool         tool_window = false;
   size_t       queries     = 0;
   std::string  asked_text;
   std::string  lookup;
};

// No twin of a hand carried drop on a Mac: see the header above.
bool dropFileOnWindow(HWND hwnd, const std::wstring &file, POINT screen_pt,
                      HandDropResult *out = nullptr, std::wstring *error = nullptr);
bool postFileDropMessage(HWND hwnd, const std::wstring &file, POINT screen_pt,
                         HWND *out_window = nullptr, std::wstring *error = nullptr);

bool startFileDrag(HWND source, const std::wstring &file, DWORD *out_effect, std::wstring *error);
bool startFileDragEx(HWND source, const std::wstring &file, DWORD effects, DWORD *out_effect,
                     std::wstring *error, std::wstring *route = nullptr, HRESULT *out_hr = nullptr,
                     DragOutcome *out_outcome = nullptr, DropWhere *out_where = nullptr);

bool copyFilesToClipboard(HWND owner, const std::vector<std::wstring> &files, std::wstring *error);
bool copyFileToClipboard(HWND owner, const std::wstring &file, std::wstring *error);

// The window's callbacks for a file that arrives from the desktop.
typedef bool (*DropFileFn)(void *ctx, const std::wstring &file, POINT client_pt);
typedef DWORD (*DropProbeFn)(void *ctx, const std::wstring &file, POINT client_pt);

bool oleAddDropTarget(HWND hwnd, DropFileFn fn, DropProbeFn probe, void *ctx, HRESULT *out_hr = nullptr);
void oleRemoveDropTarget(HWND hwnd);

// What the drag of this file carries, for the log.
std::string dragPayloadSummary(const std::wstring &file);

void        dragResetAsks();
std::string dragAskedText();
size_t      dragAskedCount();
size_t      dragAskMark();
std::string dragAskedSince(size_t mark);

std::string dragResultLine(const std::string &route, HRESULT hr, DWORD effect, DWORD loop_ms,
                           const std::string &verdict, const std::string &window,
                           size_t format_requests);
std::string dragLastResult();

} // namespace tmv
