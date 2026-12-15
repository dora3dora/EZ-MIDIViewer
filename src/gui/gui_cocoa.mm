// The plug-in window on macOS: one NSView painted with CoreGraphics, embedded in the host's
// view (CLAP_WINDOW_API_COCOA) or floating in a window of its own.
//
// What this file owns is the desktop half of Gui: the view, the pointer and keyboard
// messages of AppKit turned into the onMouseDown / onChar / onWheel calls the input code
// already has, the drag that leaves the window, the file that arrives from the desktop, the
// repaint timer, and the clap_plugin_gui table a host drives. Everything that decides what
// the window looks like, or what a click means, stays in gui_panes.cpp / gui_input.cpp.
//
// A CLAP cocoa host works in points and does not call set_scale, so a point is this window's
// logical unit; the canvas turns logical units into points through its dpi, and a Retina
// backing makes the drawing sharp without the painters knowing anything about it.
#include "gui/gui.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include "dnd/dnd_cocoa.h"
#include "plugin/plugin.h"
#include "port/apple/cocoa_view.h"
#include "port/os.h" // the modifier keys of a drag, straight from the desktop

using tmv::Gui;
using tmv::DropFileCb;
using tmv::DropProbeCb;

// The class name this window is known by in a log or a drag report (core/naming.h keeps the
// spelling both builds share).
static const wchar_t *const kWindowClass = tmv::kGuiWindowClass;

// The pointer names of the shared cursor table -> the cursor a Mac has for it.
static NSCursor *cursorForToken(const wchar_t *token) {
   if (!token)
      return [NSCursor arrowCursor];
   const std::wstring t(token);
   if (t == IDC_IBEAM)
      return [NSCursor IBeamCursor];
   if (t == IDC_HAND)
      return [NSCursor pointingHandCursor];
   if (t == IDC_SIZEWE)
      return [NSCursor resizeLeftRightCursor];
   if (t == IDC_SIZENS)
      return [NSCursor resizeUpDownCursor];
   if (t == IDC_SIZEALL)
      return [NSCursor closedHandCursor];
   if (t == IDC_SIZENWSE || t == IDC_CROSS)
      return [NSCursor crosshairCursor];
   if (t == IDC_NO)
      return [NSCursor operationNotAllowedCursor];
   return [NSCursor arrowCursor];
}

// The modifiers of an event, in the MK_* shape the input code reads.
static UINT modifierKeysOf(NSEvent *event) {
   const NSEventModifierFlags f = [event modifierFlags];
   UINT                       k = 0;
   if (f & NSEventModifierFlagShift)
      k |= MK_SHIFT;
   if (f & NSEventModifierFlagControl)
      k |= MK_CONTROL;
   if (f & NSEventModifierFlagOption)
      k |= MK_MBUTTON;
   return k;
}

// Where the pointer of an event stands inside this view. The view is flipped, so AppKit
// already hands the point over in the top-left spelling the window works in.
static POINT pointOfEvent(NSEvent *event, NSView *view) {
   const NSPoint p = [view convertPoint:[event locationInWindow] fromView:nil];
   return POINT{LONG(p.x), LONG(p.y)};
}

// ------------------------------------------------------------------ the view
@interface EzMvView : NSView <EzGuiView, NSDraggingSource, NSDraggingDestination> {
@public
   Gui              *gui; // not owned: the plug-in owns the window, this view paints it
   DropFileCb        drop_fn;
   DropProbeCb       drop_probe;
   void             *drop_ctx;
   NSTimer          *repaint;
   NSEvent          *down_event; // the press a dragging session belongs to
   NSDraggingSession *session;
   BOOL              drag_done;
   NSDragOperation   drag_effect;
   NSPoint           drag_end_pt;
}
- (instancetype)initWithGui:(Gui *)g frame:(NSRect)frame;
- (void)startRepaintTimer;
- (void)stopRepaintTimer;
- (void)tick:(NSTimer *)timer;
- (void)applyCursor;
- (NSDragOperation)probeDragging:(id<NSDraggingInfo>)sender;
- (NSString *)firstFileOfDrag:(id<NSDraggingInfo>)sender;
@end


@implementation EzMvView

- (instancetype)initWithGui:(Gui *)g frame:(NSRect)frame {
   self = [super initWithFrame:frame];
   if (!self)
      return nil;
   gui        = g;
   drop_fn    = nullptr;
   drop_probe = nullptr;
   drop_ctx   = nullptr;
   repaint    = nil;
   down_event = nil;
   session    = nil;
   drag_done  = YES;
   drag_effect = 0;
   [self registerForDraggedTypes:[NSArray arrayWithObjects:NSPasteboardTypeFileURL,
                                                            NSPasteboardTypeString, nil]];
   return self;
}

- (void)dealloc {
   [self stopRepaintTimer];
   [down_event release];
   [super dealloc];
}

// The window paints from its top left - the origin the painters and the hit tests use.
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isOpaque { return YES; }

- (void)updateTrackingAreas {
   [super updateTrackingAreas];
   for (NSTrackingArea *old in [self trackingAreas])
      [self removeTrackingArea:old];
   NSTrackingArea *area = [[NSTrackingArea alloc]
      initWithRect:[self bounds]
           options:(NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways
                   | NSTrackingInVisibleRect)
             owner:self
          userInfo:nil];
   [self addTrackingArea:area];
   [area release];
}

// ------------------------------------------------------------------ one frame
- (void)drawRect:(NSRect)dirtyRect {
   (void)dirtyRect;
   if (!gui)
      return;
   NSGraphicsContext *nc  = [NSGraphicsContext currentContext];
   void              *ctx = (void *)[nc CGContext];

   const NSRect   b  = [self bounds];
   const uint32_t pw = uint32_t(std::max(1.0, double(b.size.width)));
   const uint32_t ph = uint32_t(std::max(1.0, double(b.size.height)));
   gui->platformPaint(ctx, pw, ph);
}

- (void)setFrameSize:(NSSize)newSize {
   [super setFrameSize:newSize];
   if (gui)
      gui->platformFrameChanged(double(newSize.width), double(newSize.height));
}

// ------------------------------------------------------------------ the repaint timer
// 33 ms, and only while the window is on screen: the same deal the hwnd build makes with
// SetTimer, and what the CLAP timer-support asks the host for.
- (void)startRepaintTimer {
   if (repaint)
      return;
   repaint = [NSTimer scheduledTimerWithTimeInterval:0.033 target:self
                                            selector:@selector(tick:)
                                            userInfo:nil
                                             repeats:YES];
}

- (void)stopRepaintTimer {
   if (!repaint)
      return;
   [repaint invalidate];
   repaint = nil;
}

- (void)tick:(NSTimer *)timer {
   (void)timer;
   if (gui)
      gui->platformTick();
}

- (void)applyCursor {
   if (!gui)
      return;
   [cursorForToken(gui->platformCursor()) set];
}

// ------------------------------------------------------------------ the pointer
- (void)mouseDown:(NSEvent *)event {
   [down_event release];
   down_event = [event retain]; // a dragging session belongs to the press that started it
   if (gui)
      gui->platformMouseDown(pointOfEvent(event, self), [event clickCount] >= 2);
   [self applyCursor];
}

- (void)mouseDragged:(NSEvent *)event {
   if (gui)
      gui->platformMouseMove(pointOfEvent(event, self));
}

- (void)mouseUp:(NSEvent *)event {
   if (gui)
      gui->platformMouseUp(pointOfEvent(event, self));
   [self applyCursor];
}

- (void)rightMouseDown:(NSEvent *)event {
   if (gui)
      gui->platformRightClick(pointOfEvent(event, self));
}

- (void)mouseMoved:(NSEvent *)event {
   if (gui)
      gui->platformMouseMove(pointOfEvent(event, self));
   [self applyCursor];
}

// The wheel of the Windows build arrives in notches (WHEEL_DELTA to the unit); a Mac gives
// lines or, for a trackpad, pixels. Both are turned into notches here, which is what keeps
// the scroll handling of the window single sourced.
- (void)scrollWheel:(NSEvent *)event {
   if (!gui)
      return;
   const BOOL  precise    = [event hasPreciseScrollingDeltas];
   const BOOL  horizontal = ([event deltaX] != 0.0 && [event deltaY] == 0.0);
   CGFloat     amount     = horizontal ? [event deltaX] : [event deltaY];
   if (precise)
      amount /= 10.0; // a trackpad travels points: ten of them make one notch of a wheel
   const short delta = short(amount * WHEEL_DELTA);
   if (delta == 0)
      return;
   gui->platformWheel(pointOfEvent(event, self), delta, modifierKeysOf(event));
}

// ------------------------------------------------------------------ the keyboard
// The keys this window reads without a character (arrows, Enter, Escape, Delete, the grid
// step of the snap menu) come in as the virtual key the input code switches on; everything
// else arrives as a character, the way WM_CHAR hands it over on Windows.
- (void)keyDown:(NSEvent *)event {
   if (!gui)
      return;

   WPARAM vk = 0;
   switch ([event keyCode]) {
      case 53:
         vk = VK_ESCAPE;
         break;
      case 36:
      case 76:
         vk = VK_RETURN;
         break;
      case 48:
         vk = VK_TAB;
         break;
      case 51:
         vk = VK_BACK;
         break;
      case 117:
         vk = VK_DELETE;
         break;
      case 49:
         vk = VK_SPACE;
         break;
      case 115:
         vk = VK_HOME;
         break;
      case 119:
         vk = VK_END;
         break;
      case 116:
         vk = VK_PRIOR;
         break;
      case 121:
         vk = VK_NEXT;
         break;
      case 123:
         vk = VK_LEFT;
         break;
      case 124:
         vk = VK_RIGHT;
         break;
      case 125:
         vk = VK_DOWN;
         break;
      case 126:
         vk = VK_UP;
         break;
      case 69:
         vk = VK_ADD;
         break;
      case 78:
         vk = VK_SUBTRACT;
         break;
      case 27:
         vk = VK_OEM_MINUS;
         break;
      case 24:
         vk = VK_OEM_PLUS;
         break;
      default:
         break;
   }
   if (vk) {
      gui->platformKey(vk);
      return;
   }

   const BOOL   command = ([event modifierFlags] & NSEventModifierFlagCommand) != 0;
   NSString    *typed   = [[event charactersIgnoringModifiers] uppercaseString];
   if (command && [typed isEqualToString:@"A"]) {
      gui->platformKey('A'); // the one shortcut this window reads as a key (select all)
      return;
   }

   NSString *chars = [event characters];
   for (NSUInteger i = 0; i < [chars length]; ++i) {
      const unichar u = [chars characterAtIndex:i];
      if (u >= 32 && u < 0xE000)
         gui->platformChar(WCHAR(u));
   }
}

- (void)flagsChanged:(NSEvent *)event {
   // The modifiers are read live (GetKeyState asks the desktop), so nothing to remember -
   // but the pointer may want a different cursor now that Shift came down over a drag.
   (void)event;
   [self applyCursor];
}


// ------------------------------------------------------------------ the way out
// A file leaves this view in a dragging session. The session is asynchronous, so the call
// pumps the run loop until the gesture is over: the same modal shape DoDragDrop has on
// Windows, which is what lets the window code say what happened right after it did.
- (DWORD)ezRunFileDrag:(NSString *)path endedInside:(BOOL *)ended_inside {
   drag_done   = NO;
   drag_effect = 0;
   drag_end_pt = NSZeroPoint;
   if (ended_inside)
      *ended_inside = NO;
   if (!path || !down_event)
      return 0;

   NSURL          *url  = [NSURL fileURLWithPath:path];
   NSDraggingItem *item = [[NSDraggingItem alloc] initWithPasteboardWriter:url];

   // The picture that rides with the file: a small card naming it, so a person dragging a
   // pattern out of the library can see which pattern they are holding.
   const CGSize card   = NSMakeSize(220, 30);
   NSImage     *ghost  = [[NSImage alloc] initWithSize:card];
   [ghost lockFocus];
   [[NSColor colorWithSRGBRed:0.20 green:0.22 blue:0.26 alpha:1.0] set];
   NSRectFill(NSMakeRect(0, 0, card.width, card.height));
   NSDictionary *attrs = @{
      NSFontAttributeName : [NSFont systemFontOfSize:12],
      NSForegroundColorAttributeName : [NSColor colorWithSRGBRed:0.85 green:0.88 blue:0.92 alpha:1.0],
   };
   [path drawAtPoint:NSMakePoint(6, 7) withAttributes:attrs];
   [ghost unlockFocus];
   [item setDraggingFrame:NSMakeRect(0, 0, card.width, card.height) contents:ghost];
   [ghost release];

   session = [self beginDraggingSessionWithItems:[NSArray arrayWithObject:item]
                                           event:down_event
                                          source:self];
   [item release];
   if (!session)
      return 0;

   // Keep the main thread moving until the gesture is over. AppKit delivers the events of a
   // dragging session to the session itself; this loop only keeps the run loop turning.
   const NSTimeInterval deadline = [NSDate timeIntervalSinceReferenceDate] + 60.0;
   while (!drag_done && [NSDate timeIntervalSinceReferenceDate] < deadline) {
      NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                       untilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]
                                          inMode:NSDefaultRunLoopMode
                                         dequeue:YES];
      if (ev)
         [NSApp sendEvent:ev];
      else
         [NSThread sleepForTimeInterval:0.002];
   }
   session = nil;

   if (ended_inside)
      *ended_inside = [self screenPointInsideWindow:drag_end_pt] ? YES : NO;
   return drag_effect != 0 ? DWORD(DROPEFFECT_COPY) : DWORD(DROPEFFECT_NONE);
}

- (BOOL)screenPointInsideWindow:(NSPoint)screen_pt {
   NSWindow *w = [self window];
   if (!w)
      return NO;
   const NSRect f = [w frame];
   return screen_pt.x >= f.origin.x && screen_pt.x <= f.origin.x + f.size.width &&
          screen_pt.y >= f.origin.y && screen_pt.y <= f.origin.y + f.size.height;
}

// What this view offers to whatever is under the pointer. A file leaves this window to be
// copied - never moved: the library keeps its own file, and the tool has no use for a move.
- (NSDragOperation)draggingSession:(NSDraggingSession *)aSession
    sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
   (void)aSession;
   (void)context;
   return NSDragOperationCopy;
}

- (void)draggingSession:(NSDraggingSession *)sess willBeginAtPoint:(NSPoint)screenPoint {
   (void)sess;
   (void)screenPoint;
   drag_done = NO;
}

- (void)draggingSession:(NSDraggingSession *)aSession
            endedAtPoint:(NSPoint)screenPoint
               operation:(NSDragOperation)operation {
   (void)aSession;
   drag_end_pt = screenPoint;
   drag_effect = operation;
   drag_done   = YES;
}

- (void)updateDraggingItemForSession:(NSDraggingSession *)aSession
                            fromRect:(NSRect)previousDraggingCoordinates
                             toIndex:(NSUInteger)itemIndex {
   (void)aSession;
   (void)previousDraggingCoordinates;
   (void)itemIndex;
}

- (BOOL)draggingSession:(NSDraggingSession *)aSession sourceHandleDrop:(id<NSDraggingInfo>)sender {
   // Let the destination answer: this view may well be that destination, which is how a
   // pattern dragged out of the library comes back into the plug-in's own arrange area.
   (void)aSession;
   (void)sender;
   return NO;
}


// ------------------------------------------------------------------ the way in
- (void)ezSetDropCallbacks:(DropFileCb)fn probe:(DropProbeCb)probe ctx:(void *)ctx {
   drop_fn    = fn;
   drop_probe = probe;
   drop_ctx   = ctx;
}

- (NSRect)ezScreenRect {
   NSWindow *w = [self window];
   return w ? [w convertRectToScreen:[self frame]] : NSZeroRect;
}

- (BOOL)ezHasMouseCapture { return session != nil; }

// The first file the drag offers. A Mac hands a file as a URL; a tool that offers only the
// name as text is answered the same way, so a path typed into a panel can be dropped too.
- (NSString *)firstFileOfDrag:(id<NSDraggingInfo>)sender {
   NSPasteboard *board = [sender draggingPasteboard];
   NSArray      *urls  = [board readObjectsForClasses:[NSArray arrayWithObject:[NSURL class]]
                                              options:nil];
   if ([urls count]) {
      NSString *path = [(NSURL *)[urls objectAtIndex:0] path];
      if (path)
         return path;
   }
   return [board stringForType:NSPasteboardTypeString];
}

// May this file land where the pointer stands? The window answers with its own drop probe,
// and painting the ghost of the drag is a side effect of asking it.
- (NSDragOperation)probeDragging:(id<NSDraggingInfo>)sender {
   if (!gui || !drop_probe)
      return NSDragOperationNone;
   NSString    *file = [self firstFileOfDrag:sender];
   const NSPoint  p  = [self convertPoint:[sender draggingLocation] fromView:nil];
   const POINT    pt = POINT{LONG(p.x), LONG(p.y)};
   const DWORD    eff = drop_probe(drop_ctx, file ? ezWideOfNSString(file) : std::wstring(), pt);
   return (eff & DROPEFFECT_COPY) ? NSDragOperationCopy : NSDragOperationNone;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender { return [self probeDragging:sender]; }
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender { return [self probeDragging:sender]; }

- (void)draggingExited:(id<NSDraggingInfo>)sender {
   (void)sender;
   if (!gui || !drop_probe)
      return;
   drop_probe(drop_ctx, std::wstring(), POINT{LONG(-1), LONG(-1)});
}

- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender {
   return [self probeDragging:sender] != NSDragOperationNone;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
   if (!gui || !drop_fn)
      return NO;
   NSString *file = [self firstFileOfDrag:sender];
   if (!file)
      return NO;
   const NSPoint p  = [self convertPoint:[sender draggingLocation] fromView:nil];
   const POINT   pt = POINT{LONG(p.x), LONG(p.y)};
   return drop_fn(drop_ctx, ezWideOfNSString(file), pt) ? YES : NO;
}

- (void)concludeDragOperation:(id<NSDraggingInfo>)sender {
   (void)sender;
   [self setNeedsDisplay:YES];
}

@end


// ------------------------------------------------------------------ the window
namespace tmv {

// The cocoa half of Gui. The numbers of the window (pane sizes, scrolls, the size a project
// left behind) are taken over by prepareGeometry(), the brushes and the painting by the
// shared code in gui_window.cpp: what is here is the view, its frames and its life.
bool Gui::create(const char *api, bool is_floating) {
   if (_created)
      return true;
   if (!_plugin)
      return false;

   _floating = is_floating;
   _scale    = 1.0; // a cocoa host speaks points, and the backing resolution does the rest
   if (!prepareGeometry())
      return false;

   if (!_dwrite)
      _dwrite = new CanvasTextFactory();

   _created = true;
   _plugin->log(CLAP_LOG_INFO, "gui: created (%s / %s) - the window shows %s %s at its top left",
                api && *api ? api : "unknown api", is_floating ? "floating" : "embedded", kToolNameUtf8,
                kVersionUtf8);
   return true;
}

void Gui::destroy() {
   if (!_created)
      return;

   if (_hwnd) {
      EzMvView *view = static_cast<EzMvView *>(_hwnd);
      if (_timer_on) {
         [view stopRepaintTimer];
         _timer_on = false;
      }
      if (_drop_ok) {
         oleRemoveDropTarget(_hwnd);
         _drop_ok = false;
      }
      ezUnregisterGuiWindow(_hwnd);
      _hwnd = nullptr;
      [view removeFromSuperview];
      [view release];
   }

   if (_platform) {
      NSWindow *win = static_cast<NSWindow *>(_platform);
      _platform     = nullptr;
      [win orderOut:nil];
      [win release];
   }

   releaseTarget();
   if (_dwrite) {
      _dwrite->Release();
      _dwrite = nullptr;
   }

   _created = false;
   rememberGeometryForState();
   if (_plugin)
      _plugin->log(CLAP_LOG_INFO, "gui: destroyed (%dx%d pt, tree %.0f, arrange %.0f)", int(_phys_w),
                   int(_phys_h), _tree_width, _arrange_height);
}

// The host's view takes us as a subview. A restored project names a size, and that size wins
// over whatever rectangle the host happened to give its plug-in area.
bool Gui::setParent(void *parent) {
   if (!parent || !_created)
      return false;
   NSView *outer = static_cast<NSView *>(parent);
   _parent       = static_cast<HWND>(outer);

   if (!_hwnd) {
      const NSRect pr = [outer bounds];
      double       pw = pr.size.width;
      double       ph = pr.size.height;
      if (_size_from_host && _phys_w >= 320.0 && _phys_h >= 240.0) {
         pw = _phys_w;
         ph = _phys_h;
      }
      if (pw < 8 || ph < 8) {
         pw = std::max(1.0, double(_w));
         ph = std::max(1.0, double(_h));
      }
      EzMvView *view = [[EzMvView alloc] initWithGui:this frame:NSMakeRect(0, 0, pw, ph)];
      _hwnd          = static_cast<HWND>(view); // this retain is given back in destroy()
      [outer addSubview:view];
      ezRegisterGuiWindow(_hwnd, view, kWindowClass, TRUE);
   } else {
      EzMvView *view = static_cast<EzMvView *>(_hwnd);
      [outer addSubview:view];
      if (!_size_from_host) {
         const NSRect pr = [outer bounds];
         if (pr.size.width > 7 && pr.size.height > 7)
            [view setFrame:NSMakeRect(0, 0, pr.size.width, pr.size.height)];
      }
   }

   refreshDpi();
   syncClientSize();
   _drop_ok = false;
   ensureDropTarget();
   _plugin->log(CLAP_LOG_INFO, "gui: embedded in a cocoa view, %.0fx%.0f pt", _phys_w, _phys_h);
   invalidate();
   return true;
}

bool Gui::setTransient(void *owner) {
   _parent = static_cast<HWND>(owner);
   return true;
}

void Gui::suggestTitle(const char *title) {
   _title = title ? wideFromUtf8(title) : std::wstring();
   if (_platform) {
      NSWindow *win = static_cast<NSWindow *>(_platform);
      [win setTitle:_title.empty() ? ezNSStringOfPath(kToolNameWide) : ezNSStringOfPath(_title)];
   }
}

bool Gui::show() {
   if (!_created)
      return false;

   // A floating window is ours: build the panel around the view the first time it is shown.
   if (_floating && !_hwnd) {
      uint32_t w = 0, h = 0;
      getSize(&w, &h);
      NSView *outer = _parent ? static_cast<NSView *>(_parent) : nil;
      (void)outer; // the owner of a floating window is only its owner, never its container
      NSWindow *win = [[NSWindow alloc]
         initWithContentRect:NSMakeRect(0, 0, double(w), double(h))
                   styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                              | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                     backing:NSBackingStoreBuffered
                       defer:NO];
      [win setReleasedWhenClosed:NO];
      [win setTitle:ezNSStringOfPath(_title.empty() ? std::wstring(kToolNameWide) : _title)];
      EzMvView *view = [[EzMvView alloc] initWithGui:this frame:NSMakeRect(0, 0, w, h)];
      [[win contentView] addSubview:view];
      _hwnd     = static_cast<HWND>(view);
      _platform = static_cast<void *>(win);
      ezRegisterGuiWindow(_hwnd, view, kWindowClass, TRUE);
      [win center];
   }
   if (!_hwnd)
      return false;

   EzMvView *view = static_cast<EzMvView *>(_hwnd);
   [view setHidden:NO];
   if (_platform) {
      NSWindow *win = static_cast<NSWindow *>(_platform);
      [win makeKeyAndOrderFront:nil];
   }
   ezSetGuiWindowVisible(_hwnd, TRUE);

   refreshDpi();
   syncClientSize();
   SetFocus(_hwnd);
   if (!_timer_on) {
      [view startRepaintTimer];
      _timer_on = true;
   }
   ensureDropTarget();
   invalidate();
   return true;
}

bool Gui::hide() {
   if (!_hwnd)
      return true;
   EzMvView *view = static_cast<EzMvView *>(_hwnd);
   if (_timer_on) {
      [view stopRepaintTimer];
      _timer_on = false;
   }
   [view setHidden:YES];
   ezSetGuiWindowVisible(_hwnd, FALSE);
   return true;
}

void Gui::invalidate() {
   _need_paint = true;
   if (_hwnd && IsWindowVisible(_hwnd))
      [static_cast<NSView *>(_hwnd) setNeedsDisplay:YES];
}


// ------------------------------------------------------------------ the device
// The canvas of this view: a CoreGraphics answer for the Direct2D target of the Windows
// build (src/port/apple/d2d_canvas.*). The fonts are built the same way, because the
// stand-in takes the same calls - so a colour scheme switch, a resize or a lost target is
// handled by the shared code without knowing anything changed.
bool Gui::ensureTarget() {
   if (_rt)
      return true;
   if (!_hwnd)
      return false;

   UINT pw = 0, ph = 0;
   if (!clientPx(&pw, &ph) || pw < 8 || ph < 8)
      return false;

   const double scale = _scale > 0.0 ? _scale : 1.0;
   _rt                = CanvasTarget::create(pw, ph, 96.0 * scale);
   if (!_rt) {
      if (_plugin)
         _plugin->log(CLAP_LOG_ERROR, "gui: cannot create the canvas");
      return false;
   }
   // A Mac has no ClearType: the antialiased text of CoreGraphics is what the window gets.
   _rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

   if (!_f_norm) {
      if (!_dwrite)
         _dwrite = new CanvasTextFactory();
      // The two families the window asks for stay as they are spelled: the stand-in answers
      // "Yu Gothic UI, Segoe UI" with the interface font (which reaches the Japanese glyphs
      // by fallback) and "Consolas" with the monospaced one.
      const wchar_t *family = L"Yu Gothic UI, Segoe UI";
      auto           make   = [&](const wchar_t *fam, float size, DWRITE_FONT_WEIGHT weight,
                                  DWRITE_TEXT_ALIGNMENT align, IDWriteTextFormat **out) {
         if (FAILED(_dwrite->CreateTextFormat(fam, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, size, L"", out))) {
            *out = nullptr;
            return;
         }
         (*out)->SetTextAlignment(align);
         (*out)->SetParagraphAlignment(align == DWRITE_TEXT_ALIGNMENT_CENTER
                                          ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                          : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
         (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
         DWRITE_TRIMMING trim{};
         trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
         (*out)->SetTrimming(&trim, nullptr);
      };
      make(family, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_norm);
      make(family, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_small);
      make(family, 12.0f, DWRITE_FONT_WEIGHT_DEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, &_f_bold);
      make(family, 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_title);
      make(L"Consolas", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_mono);
   }

   makeWellKnownBrushes();
   return true;
}

// ------------------------------------------------------------------ size / dpi
// A CLAP cocoa host speaks points and does not call set_scale, so one point is one logical
// unit here; a scale the host does insist on is carried by the canvas through its dpi.
void Gui::refreshDpi() {
   if (!_hwnd)
      return;
   const double want    = _scale_from_host ? _scale : 1.0;
   const bool   changed = std::fabs(want - _scale) > 1e-4;
   _scale               = want > 0.0 ? want : 1.0;
   _dpi                 = UINT(96.0 * _scale);
   if (changed && _rt) {
      _rt->SetDpi(float(96.0 * _scale), float(96.0 * _scale));
      clearBrushCache();
   }
}

bool Gui::clientPx(UINT *w, UINT *h) const {
   if (!_hwnd || !w || !h)
      return false;
   const NSRect b = [static_cast<NSView *>(_hwnd) bounds];
   *w             = UINT(std::max(0.0, b.size.width) + 0.5);
   *h             = UINT(std::max(0.0, b.size.height) + 0.5);
   return true;
}

bool Gui::setSize(uint32_t width, uint32_t height) {
   if (width < 320 || height < 240)
      return false;
   _phys_w         = double(width);
   _phys_h         = double(height);
   _size_from_host = true;
   const double s  = _scale > 0.0 ? _scale : 1.0;
   _w              = float(double(width) / s);
   _h              = float(double(height) / s);

   if (_hwnd) {
      NSView *view = static_cast<NSView *>(_hwnd);
      if (_platform) {
         // a floating panel: the frame of the window carries the decorations
         NSWindow *win = static_cast<NSWindow *>(_platform);
         [win setContentSize:NSMakeSize(double(width), double(height))];
      } else {
         [view setFrame:NSMakeRect(0, 0, double(width), double(height))];
      }
      syncClientSize();
   }
   clampScrolls();
   _need_paint = true;
   invalidate();
   return true;
}

// The corner grip: ask the host first, then follow its answer (the shared half of this
// decision lives in requestWindowSize's caller, the arrange view's grip).
bool Gui::requestWindowSize(double phys_w, double phys_h) {
   if (phys_w < kMinWinW)
      phys_w = kMinWinW;
   if (phys_h < kMinWinH)
      phys_h = kMinWinH;

   if (!_floating && _plugin && !_plugin->requestHostResize(uint32_t(phys_w), uint32_t(phys_h)))
      return false;

   _phys_w = phys_w;
   _phys_h = phys_h;
   if (_hwnd) {
      if (_platform)
         [static_cast<NSWindow *>(_platform) setContentSize:NSMakeSize(phys_w, phys_h)];
      else
         [static_cast<NSView *>(_hwnd) setFrame:NSMakeRect(0, 0, phys_w, phys_h)];
      syncClientSize();
   }
   _need_paint = true;
   invalidate();
   return true;
}


// ------------------------------------------------------------------ the view's questions
void Gui::platformPaint(void *cg_context, uint32_t px_w, uint32_t px_h) {
   if (!ensureTarget())
      return;
   _rt->attachContext(cg_context, px_w, px_h);
   layout();
   paintAll();
   _rt->attachContext(nullptr, 0, 0); // the frame is over: the context belongs to the view
}

void Gui::platformFrameChanged(double px_w, double px_h) {
   onSize(int(px_w + 0.5), int(px_h + 0.5));
}

void Gui::platformTick() { onRepaintTick(); }

const wchar_t *Gui::platformCursor() { return cursorToken(); }

bool Gui::platformDrop(const std::wstring &file, POINT client_pt) {
   return dropFileAt(file, std::wstring(), toLogical(client_pt));
}

DWORD Gui::platformDropProbe(const std::wstring &file, POINT client_pt) {
   return dropProbe(file, client_pt);
}

// ------------------------------------------------------------------ the pointer
// The same three steps the hwnd build takes, without the capture dance: a Mac view keeps
// getting the messages of a gesture it started.
void Gui::platformMouseDown(POINT p, bool double_click) {
   _mouse_keys = os::heldModifiers();
   // A press that arrives while a drag is still open closes that drag first - the same
   // safety the Windows path has for a host that swallows the release.
   if (_drag != DRAG_NONE) {
      if (_plugin)
         _plugin->log(CLAP_LOG_DEBUG, "gui: a new press closes the running drag (%d)", int(_drag));
      onMouseUp(toLogical(_last_pt));
   }
   _press_pt = p;
   _last_pt  = p;
   _drag_pt  = toLogical(p);
   _captured = true;
   SetFocus(_hwnd);
   onMouseDown(_drag_pt, double_click);
}

void Gui::platformMouseMove(POINT p) {
   _last_pt    = p;
   _mouse_keys = os::heldModifiers();
   onMouseMove(toLogical(p));
}

void Gui::platformMouseUp(POINT p) {
   _mouse_keys = os::heldModifiers();
   _captured   = false;
   onMouseUp(toLogical(p));
}

void Gui::platformRightClick(POINT p) {
   _last_pt = p;
   SetFocus(_hwnd);
   onRightClick(toLogical(p));
}

void Gui::platformWheel(POINT p, short delta, UINT key_state) {
   onWheel(toLogical(p), delta, key_state);
}

void Gui::platformChar(WCHAR ch) { onChar(ch); }
void Gui::platformKey(WPARAM key) { onKey(key); }

// ------------------------------------------------------------------ clap table
static bool CLAP_ABI guiIsApi(const clap_plugin_t *, const char *api, bool is_floating) {
   if (!api || !*api)
      return is_floating; // floating windows may skip the api
   return std::strcmp(api, CLAP_WINDOW_API_COCOA) == 0;
}

static bool CLAP_ABI guiPreferred(const clap_plugin_t *, const char **api, bool *is_floating) {
   if (api)
      *api = CLAP_WINDOW_API_COCOA;
   if (is_floating)
      *is_floating = false;
   return true;
}

static bool CLAP_ABI guiCreate(const clap_plugin_t *p, const char *api, bool is_floating) {
   Plugin *plugin = self(p);
   if (plugin->gui())
      return true;
   auto *gui = new (std::nothrow) Gui(plugin);
   if (!gui || !gui->create(api, is_floating)) {
      delete gui;
      return false;
   }
   plugin->attachGui(gui);
   return true;
}

static void CLAP_ABI guiDestroy(const clap_plugin_t *p) {
   Plugin *plugin = self(p);
   Gui    *gui    = plugin->gui();
   if (!gui)
      return;
   plugin->attachGui(nullptr); // the gui must not call back into the plug-in
   gui->destroy();
   delete gui;
}

static bool CLAP_ABI guiSetScale(const clap_plugin_t *p, double scale) {
   Gui *gui = self(p)->gui();
   return gui ? gui->setScale(scale) : false;
}

static bool CLAP_ABI guiGetSize(const clap_plugin_t *p, uint32_t *w, uint32_t *h) {
   Gui *gui = self(p)->gui();
   return gui ? gui->getSize(w, h) : false;
}

static bool CLAP_ABI guiCanResize(const clap_plugin_t *p) {
   Gui *gui = self(p)->gui();
   return gui ? gui->canResize() : false;
}

static bool CLAP_ABI guiResizeHints(const clap_plugin_t *p, clap_gui_resize_hints_t *hints) {
   Gui *gui = self(p)->gui();
   return gui ? gui->getResizeHints(hints) : false;
}

static bool CLAP_ABI guiAdjustSize(const clap_plugin_t *p, uint32_t *w, uint32_t *h) {
   Gui *gui = self(p)->gui();
   return gui ? gui->adjustSize(w, h) : false;
}

static bool CLAP_ABI guiSetSize(const clap_plugin_t *p, uint32_t w, uint32_t h) {
   Gui *gui = self(p)->gui();
   return gui ? gui->setSize(w, h) : false;
}

static bool CLAP_ABI guiSetParent(const clap_plugin_t *p, const clap_window_t *window) {
   if (!window || !window->api || std::strcmp(window->api, CLAP_WINDOW_API_COCOA) != 0)
      return false;
   Gui *gui = self(p)->gui();
   return gui ? gui->setParent(window->cocoa) : false;
}

static bool CLAP_ABI guiSetTransient(const clap_plugin_t *p, const clap_window_t *window) {
   if (!window)
      return false;
   Gui *gui = self(p)->gui();
   return gui ? gui->setTransient(window->cocoa) : false;
}

static void CLAP_ABI guiSuggestTitle(const clap_plugin_t *p, const char *title) {
   Gui *gui = self(p)->gui();
   if (gui)
      gui->suggestTitle(title);
}

static bool CLAP_ABI guiShow(const clap_plugin_t *p) {
   Gui *gui = self(p)->gui();
   return gui ? gui->show() : false;
}

static bool CLAP_ABI guiHide(const clap_plugin_t *p) {
   Gui *gui = self(p)->gui();
   return gui ? gui->hide() : false;
}

const clap_plugin_gui_t kGuiExt = {&guiIsApi,     &guiPreferred,  &guiCreate,  &guiDestroy,  &guiSetScale,
                                   &guiGetSize,   &guiCanResize,  &guiResizeHints, &guiAdjustSize, &guiSetSize,
                                   &guiSetParent, &guiSetTransient, &guiSuggestTitle, &guiShow, &guiHide};

}
