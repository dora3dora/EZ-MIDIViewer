// OLE drag out: the arrange area hands the DAW one merged .mid file, the library
// tree drags a single library file the same way, and our own window accepts drops
// so that a drag from the tree can be ended inside the arrange area (or from any
// other application into it).
//
// The file is offered the way Explorer offers it (CF_HDROP plus the shell's
// FileGroupDescriptorW / FileContents pair), because that is what a DAW knows how
// to read. Whatever the reason a host refuses the drag, the very same file can
// always be put on the clipboard instead: a paste reaches what a drop would have.
#pragma once

#include <string>
#include <vector>

#include <windows.h>
#include <ole2.h>
#include <oleidl.h> // IDataObject / IStream, for the drag payload

namespace tmv {

// Must be called on the gui thread before starting a drag. Returns true when
// this thread owns the COM initialisation (so it must uninitialise it too).
// `out_hr` receives the CoInitializeEx result, useful for diagnostics.
bool oleEnsureInit(HRESULT *out_hr = nullptr);

// The full OLE initialisation (message filter, clipboard, drag & drop). A host
// that only did CoInitializeEx leaves DoDragDrop with OLE_E_NOTRUNNING, so this
// is what a drag wants. `already_full` reports that the thread had it already.
bool oleEnsureFullInit(HRESULT *out_hr = nullptr, bool *already_full = nullptr);
void oleUninit();

// What a finished drag means, from the code the drag helper returned and the drop
// effect it settled on. The helpers answer with more success codes than the three
// usually quoted, so a caller that compares against DRAGDROP_S_DROP / _CANCEL /
// S_OK alone reports a drop that worked as a failure.
enum class DragOutcome {
   dropped,     // a window took the file
   cancelled,   // the button came back up in our own window, or Escape: nothing happened
   refused,     // the drag ran, but the window under the pointer did not want it
   interrupted, // the drag loop was left mid gesture: no window was ever asked for the file
   failed       // the drag never started (COM/OLE, no window, bad arguments)
};
DragOutcome classifyDrag(HRESULT hr, DWORD effect);

// The left mouse button as the hardware reports it. A host that takes the mouse
// capture away from this window also takes the button flags out of the key state
// OLE hands to QueryContinueDrag, and the drag then ends a few pixels out of the
// window - long before the pointer reached the DAW's arrange.
bool leftButtonHeld();

// Did the drag helper leave its loop in the middle of the gesture? DoDragDrop and
// SHDoDragDrop answer S_OK / DRAGDROP_S_DROP / DRAGDROP_S_CANCEL once the pointer
// came up. DRAGDROP_S_CONTINUE (0x00040103) as *their* return is the answer our own
// IDropSource gave a moment ago: the loop was cut short while the button was still
// held and no window was asked for the file. While the button is held the very same
// gesture can be handed to the loop again, which is what lets the drag still reach
// the arrange of the DAW.
bool dragLoopWasCutShort(HRESULT hr, DWORD effect, bool button_still_held);

// Where a finished drag actually went. A target can answer DROPEFFECT_COPY and still be
// the wrong window - the bytes went somewhere, but no item appeared on a track - so the
// caller needs to know whose window took the file: the one that started the drag (the
// plug-in's own arrange view), or a tool window of the host (an FX chain, a browser, a
// toolbar) that is not the arrange at all.
struct DropWhere {
   std::wstring window;        // "<class> \"<title>\"" of the window under the pointer
   std::wstring view_hint;     // what that part of the host is, when it is not the arrange
   bool         inside_own  = false; // that window is the one that started the drag
   bool         tool_window = false; // its class is one that takes no file drops
};

// The plain text file every drag out appends to: the routes that ran, their codes, the
// window chain under the pointer and what was on offer. "the drop was accepted and
// nothing appeared" is decided by information that only exists outside the plug-in, so
// it is written down for the report. <settings folder>\dnd_debug.log.
std::wstring dndLogPath();
void         dndLog(const std::string &line);
void         dndLog(const std::wstring &line);
// "<class> \"<title>\" rect ... pid ..." for the leaf under the point and its parents.
std::string  windowChainText(HWND own, POINT screen_pt);
// "the track panel of REAPER ..." for the parts of a host that are not the arrange
// area; empty when there is nothing to warn about.
std::wstring arrangeViewHint(const std::wstring &class_name);

// The class/title of the window the pointer is over right now, for a message that
// says who declined the file. Empty when it cannot be determined. `own` is the
// window that started the drag: `inside_own` comes back true when the pointer came
// back over it - that is a drag that never left, not a window that declined one.
// `cls_out` gets the class of the top level window, `leaf_out` the class of the
// control the pointer stands on, `no_drop_class` says whether either of the two is a
// window that takes no file drops at all (`windowTakesNoFileDrops`).
std::wstring windowUnderPointer(HWND own = nullptr, std::wstring *cls_out = nullptr,
                                bool *inside_own = nullptr, std::wstring *leaf_out = nullptr,
                                bool *no_drop_class = nullptr);

// True for the windows that take no file drop at all: the dialogs of a host (the
// class #32770 is what Win32 gives every one of them - REAPER's FX chain window
// "FX: Track 1" among them), toolbars, tree and list views, plain controls. Naming
// them is the difference between "the drag is broken" and "let go over its
// arrange / track panel".
bool windowTakesNoFileDrops(const std::wstring &class_name);

// Does the screen point lie on `hwnd` or on one of its children? A drag that ends
// there never reached the host, and must not be reported as a declined drop.
bool pointInWindow(HWND hwnd, POINT screen_pt);

// "<class> \"<title>\"" of one window, for a message that says who took the file -
// or who was asked and did not.
std::wstring describeWindow(HWND hwnd);

// The drop delivered by hand, with no modal drag loop at all: the file is offered to
// the drop target of `hwnd` (that window, then its parents - the way OLE looks one up)
// through DragEnter / DragOver / Drop. A host that leaves DoDragDrop's loop at once
// (the helper answering DRAGDROP_S_CONTINUE, 0x00040103) still takes the file this
// way: a drop target only ever sees those three calls, and the point handed to them
// is the one given here. `out` says who was asked and what it answered.
struct HandDropResult {
   bool         asked   = false; // a window was reached and asked
   bool         foreign = false; // its drop target belongs to another process
   DWORD        effect = DROPEFFECT_NONE; // what that window's drop target answered
   std::wstring window;        // the window the file was handed to
   HRESULT      hr     = S_OK; // what the last call answered
   // A target can answer DROPEFFECT_COPY without placing anything: `DROPEFFECT_COPY`
   // only says that window took the bytes. So the result also carries what kind of
   // window it was, and how much of the payload it actually read - the two facts that
   // tell a real import from a drop that went nowhere.
   std::wstring cls;           // window class of the window that was handed the file
   std::wstring view_hint;     // "that is not the arrange area: ..." when it is not
   bool         tool_window = false; // a dialog / toolbar / list: takes no file drops
   size_t       queries  = 0;  // how often that target named a format of ours
   std::string  asked_text;    // which formats it named, and whether we had them
   std::string  lookup;        // how the target was found ("OleGetDropTarget", ...)
};
bool dropFileOnWindow(HWND hwnd, const std::wstring &file, POINT screen_pt,
                      HandDropResult *out = nullptr, std::wstring *error = nullptr);

// The file handed over the way it arrives from Explorer when the host's window proc
// watches for WM_DROPFILES instead of an OLE drop target: a DROPFILES block is
// allocated and posted to the top level window, which reads it with DragQueryFile and
// frees it with DragFinish. Only a window of *this* process can be given the block -
// the handle is not valid across a process boundary - so that is checked first.
// `out_window` reports the window the message was posted to.
bool postFileDropMessage(HWND hwnd, const std::wstring &file, POINT screen_pt,
                         HWND *out_window = nullptr, std::wstring *error = nullptr);

// Starts a modal drag of a single existing file. Returns false on failure and
// fills `error` with a human readable reason (including the OLE result code, so
// "the host refused it" and "the drag could not start" can be told apart).
bool startFileDrag(HWND source, const std::wstring &file, DWORD *out_effect, std::wstring *error);

// Same but with explicit drop effects (used for tree -> arrange / tree -> DAW).
// `route` reports which way the drag travelled ("shell", "ole", ...) so a host
// that refuses one route can be told apart from a drag that never started.
// `out_hr` receives the raw result of the drag helper. `out_outcome` is the
// verdict of this library - the reading the message was written from, and the only
// one that knows which window the pointer came to rest over. A caller that
// classifies `out_hr` on its own misses that and can blame a window for a drag
// that never reached one. `out_where` names the window the file went to (also for a
// successful drop: taken by this window, or by a tool window of the host, is not the
// same as taken by the arrange view).
bool startFileDragEx(HWND source, const std::wstring &file, DWORD effects, DWORD *out_effect,
                     std::wstring *error, std::wstring *route = nullptr, HRESULT *out_hr = nullptr,
                     DragOutcome *out_outcome = nullptr, DropWhere *out_where = nullptr);

// Puts the listed files on the clipboard (CF_HDROP + FileGroupDescriptorW +
// FileContents + plain text + the url form). Returns false and fills `error` when
// the clipboard is held by another process.
bool copyFilesToClipboard(HWND owner, const std::vector<std::wstring> &files, std::wstring *error);

// one file, the shape the gui uses most
bool copyFileToClipboard(HWND owner, const std::wstring &file, std::wstring *error);

// Called for every file dropped on the window; `client_pt` is in window client
// coordinates. Return true when the drop was accepted.
using DropFileFn = bool (*)(void *ctx, const std::wstring &file, POINT client_pt);

// Asked while a drag is moving: `file` is the first file offered (empty when the
// drag has just left the window and `client_pt` is (-1,-1)). Return the drop
// effect to advertise, DROPEFFECT_NONE to refuse. The implementation usually
// paints feedback as a side effect.
using DropProbeFn = DWORD (*)(void *ctx, const std::wstring &file, POINT client_pt);

bool oleAddDropTarget(HWND hwnd, DropFileFn fn, DropProbeFn probe, void *ctx, HRESULT *out_hr = nullptr);
void oleRemoveDropTarget(HWND hwnd);

// ---------------------------------------------------------------- test surface
// The exact bytes a shell style file drag offers. They are exposed so the tests
// can read them back - a DAW sees the very same buffers, and a host that cannot
// enumerate or read these is the host that answers "the drag was refused".
// The format ids are 0 when registration failed (it should not).
UINT fileDescriptorFormat();   // "FileGroupDescriptorW"
UINT fileDescriptorAFormat();  // "FileGroupDescriptor" (the ANSI twin a target may ask for)
UINT fileContentsFormat();     // "FileContents"
UINT shellIdListFormat();      // "Shell IDList Array" (the shell identity of the item)
UINT logicalDropEffectFormat();// "Logical Performed DropEffect" (CFSTR_LOGICALPERFORMEDDROPEFFECT)
UINT preferredDropEffectFormat();
UINT inShellDragLoopFormat();  // "InShellDragLoop": these bytes come from a drag, not a paste
UINT dropDescriptionFormat();  // "DropDescription": the shell's "copy <name>" of the drop
UINT urlWideFormat();          // "UniformResourceLocatorW" (the item as a file:/// url)
UINT urlAnsiFormat();          // "UniformResourceLocator" (the ANSI twin)

// Global buffers: free them with GlobalFree when they were not handed to OLE.
HGLOBAL dropFilesBuffer(const std::vector<std::wstring> &files, POINT pt);
HGLOBAL fileGroupDescriptorBuffer(const std::vector<std::wstring> &files);
HGLOBAL fileGroupDescriptorABuffer(const std::vector<std::wstring> &files);
HGLOBAL shellIdListBuffer(const std::vector<std::wstring> &files);
HGLOBAL fileContentsBuffer(const std::vector<std::wstring> &files, int index);
HGLOBAL inShellDragLoopBuffer();     // a DWORD: 1 = a drag is running
HGLOBAL dropDescriptionBuffer(const std::vector<std::wstring> &files);
HGLOBAL urlBuffer(const std::vector<std::wstring> &files, bool wide);

// One ASCII line: the formats a drag of this file offers, and the size of the file.
// What a host decides to read is invisible from the outside, but what is on offer is
// not - and "the drop was accepted and nothing appeared" starts its investigation
// right there, so the plug-in writes this into the log when a drag is armed.
std::string dragPayloadSummary(const std::wstring &file);

// What the window under the pointer named during the last drag, and whether we had
// it - the line that separates "the host wanted a form we do not carry" from "the host
// asked for nothing at all". `dragResetAsks` opens a new gesture.
// The wording says which of the three answers a query got:
//   `CF_HDROP (given)`                                - we handed it over
//   `FileGroupDescriptorW (we have no such thing)`     - the format is not on offer
//   `CF_HDROP asking ISTREAM (we can give it as HGLOBAL)` - the format is here, the
//                                                      medium the target named is not
// `dragAskedCount` counts every query (also the repeats), so a target that answered
// COPY without reading a single format is recognisable: its count is 0.
// `dragAskMark` + `dragAskedSince` give the part of the list a single route added.
void        dragResetAsks();
std::string dragAskedText();
size_t      dragAskedCount();
size_t      dragAskMark();
std::string dragAskedSince(size_t mark);

// One line holding everything a report needs, so a user can copy a single line instead
// of a block: the route that ran, its OLE code and effect, how long the loop was open,
// the verdict, which window took the file, how many format requests came in, and the
// point handed inside CF_HDROP - where a host that asks `DragQueryPoint` puts the item.
// It is written into the drag log as `RESULT ...` for every gesture.
std::string dragResultLine(const std::string &route, HRESULT hr, DWORD effect, DWORD loop_ms,
                           const std::string &verdict, const std::string &window,
                           size_t format_requests);

// The same line the drag log last got (`RESULT route=... taker=... requests=...
// hdrop_point=x,y`), so the plug-in's own log can carry it too.
std::string dragLastResult();

// The data object itself, so the tests can read it exactly like a drop target
// does: EnumFormatEtc, QueryGetData, then GetData for the path, the group
// descriptor (wide and ANSI), the shell id list, the contents (as a stream, the way
// Explorer hands them over) and the drop effects. `drag_pt` is the point that travels
// inside CF_HDROP - a target that asks DragQueryPoint places the item there.
// Returns false when the object could not be created.
bool createFileDataObject(const std::vector<std::wstring> &files, IDataObject **out,
                          POINT drag_pt = {});

// The shell's object for one file (SHCreateDataObject) behind the same supplementing
// wrapper a drag puts in front of it, so a test can read what a host sees on the shell
// route: what the shell carries, plus what we answer where the shell says no.
bool createShellDataObject(const std::wstring &file, IDataObject **out, POINT drag_pt = {});

// one item of the contents as a stream (release it when done)
IStream *fileContentsStream(const std::vector<std::wstring> &files, int index);

} // namespace tmv

