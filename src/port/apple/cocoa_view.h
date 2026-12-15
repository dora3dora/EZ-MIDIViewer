// What the drag & drop library (src/dnd/dnd_cocoa.mm) may ask of the plug-in's view, and
// what the view gives back. Only the Objective-C++ files see this header.
//
// The gesture itself lives in the view (src/gui/gui_cocoa.mm): on a Mac a drag is started
// by the view that owns the pointer, and a drop is delivered to the view that registers for
// the dragged types. The library therefore stays a thin door - it converts this project's
// "start a drag of this file" into a dragging session, and hands a arrived file to the
// callback the window registered.
#pragma once

#ifdef __APPLE__

#import <AppKit/AppKit.h>

#include <string>

#include "port/port.h"

namespace tmv {

// The callbacks of the window, the same shape the Windows build hands to OLE.
typedef bool (*DropFileCb)(void *ctx, const std::wstring &file, POINT client_pt);
typedef DWORD (*DropProbeCb)(void *ctx, const std::wstring &file, POINT client_pt);

} // namespace tmv

// ---------------------------------------------------------------- the two spellings
// Every macOS file of the project reaches a path or a label through these four; they are
// answered in src/port/apple/os_cocoa.mm, which is the one place that knows AppKit.
NSString   *ezNSStringOfPath(const std::wstring &path); // `\` becomes `/`, text becomes UTF-8
std::wstring ezWideOfNSString(NSString *s);
std::wstring ezWideOfUtf8(const char *utf8);
std::string  ezUtf8OfWide(const std::wstring &w);

@protocol EzGuiView <NSObject>

// ---- drag out ------------------------------------------------------------
// Carry that file to whatever view the pointer comes up over. Blocks until the gesture is
// over (the same shape as DoDragDrop's modal loop) and answers with the drop effect the
// receiver took, DROPEFFECT_NONE when nothing did. `ended_inside` says the pointer came
// back to rest over this very view - a drag that never reached the host.
- (DWORD)ezRunFileDrag:(NSString *)path endedInside:(BOOL *)ended_inside;

// ---- drop in -------------------------------------------------------------
// The callbacks to reach when a drag enters, moves over, or lands on this view.
- (void)ezSetDropCallbacks:(tmv::DropFileCb)fn probe:(tmv::DropProbeCb)probe ctx:(void *)ctx;

// ---- where is it ---------------------------------------------------------
- (NSRect)ezScreenRect;      // in screen coordinates, origin bottom-left
- (BOOL)ezHasMouseCapture;   // the pointer of a gesture this view is tracking

@end

#endif // __APPLE__
