// The desktop services of the macOS build: the folder panel, the colour panel, showing a
// file where it lives, the pointer and the modifier keys - and the answers for the few
// window questions the stand-in has to be able to give (SetFocus, IsWindowVisible,
// GetClassNameW).
//
// This file knows AppKit; nothing else in the project does. The window itself lives in
// src/gui/gui_cocoa.mm, which registers its view here so that a call like SetFocus(_hwnd)
// in the shared input code reaches an NSView instead of an hwnd.
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <cstring>
#include <dlfcn.h>

#include <string>
#include <vector>

#include "port/apple/win32_base.h"
#include "port/os.h"

// ---------------------------------------------------------------- the two spellings
// A path of this program (`\` as the separator) -> the same path as NSString. The step also
// carries the UTF-8 encoding, which is what keeps the Japanese names of a library readable
// in a panel. These four are declared in port/apple/cocoa_view.h: every macOS .mm of the
// project reaches a path or a label through them.
NSString *ezNSStringOfPath(const std::wstring &w) {
   std::string utf8;
   utf8.reserve(w.size() + 8);
   for (size_t i = 0; i < w.size(); ++i) {
      const uint32_t ch = uint32_t(w[i]);
      if (ch == L'\\') {
         utf8.push_back('/');
      } else if (ch < 0x80) {
         utf8.push_back(char(ch));
      } else if (ch < 0x800) {
         utf8.push_back(char(0xC0 | (ch >> 6)));
         utf8.push_back(char(0x80 | (ch & 0x3F)));
      } else if (ch < 0x10000) {
         utf8.push_back(char(0xE0 | (ch >> 12)));
         utf8.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         utf8.push_back(char(0x80 | (ch & 0x3F)));
      } else {
         utf8.push_back(char(0xF0 | (ch >> 18)));
         utf8.push_back(char(0x80 | ((ch >> 12) & 0x3F)));
         utf8.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         utf8.push_back(char(0x80 | (ch & 0x3F)));
      }
   }
   return [NSString stringWithUTF8String:utf8.c_str()];
}

// ... and back: an NSString (or any UTF-8 text) -> the wide, `\` separated spelling.
std::wstring ezWideOfUtf8(const char *s) {
   std::wstring out;
   if (!s)
      return out;
   const std::string utf8(s);
   size_t            i = 0;
   const uint8_t    *p = reinterpret_cast<const uint8_t *>(utf8.data());
   while (i < utf8.size()) {
      const uint32_t c = p[i];
      uint32_t       ch;
      size_t         len;
      if (c < 0x80) {
         ch  = c;
         len = 1;
      } else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
         ch  = uint32_t(c & 0x1F) << 6 | uint32_t(p[i + 1] & 0x3F);
         len = 2;
      } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
         ch  = uint32_t(c & 0x0F) << 12 | uint32_t(p[i + 1] & 0x3F) << 6 | uint32_t(p[i + 2] & 0x3F);
         len = 3;
      } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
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

std::wstring ezWideOfNSString(NSString *s) { return s ? ezWideOfUtf8([s UTF8String]) : std::wstring(); }

std::string ezUtf8OfWide(const std::wstring &w) {
   std::string utf8;
   for (size_t i = 0; i < w.size(); ++i) {
      const uint32_t ch = uint32_t(w[i]);
      if (ch < 0x80)
         utf8.push_back(char(ch));
      else if (ch < 0x800) {
         utf8.push_back(char(0xC0 | (ch >> 6)));
         utf8.push_back(char(0x80 | (ch & 0x3F)));
      } else if (ch < 0x10000) {
         utf8.push_back(char(0xE0 | (ch >> 12)));
         utf8.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         utf8.push_back(char(0x80 | (ch & 0x3F)));
      } else {
         utf8.push_back(char(0xF0 | (ch >> 18)));
         utf8.push_back(char(0x80 | ((ch >> 12) & 0x3F)));
         utf8.push_back(char(0x80 | ((ch >> 6) & 0x3F)));
         utf8.push_back(char(0x80 | (ch & 0x3F)));
      }
   }
   return utf8;
}

// ---------------------------------------------------------------- our own windows
// The window layer registers the view it made, so the stand-in can answer what the shared
// input code asks about a handle: is it on screen, who is it (the class name the drag log
// prints), and can it be given the keyboard.
namespace {

struct RegisteredWindow {
   void                         *hwnd;
   __unsafe_unretained NSView   *view;
   std::wstring                  cls;
   BOOL                          visible;
   NSRect                        on_screen; // what WindowFromPoint would have to match
};

std::vector<RegisteredWindow> g_windows;

RegisteredWindow *findWindow(HWND hwnd) {
   for (RegisteredWindow &w : g_windows)
      if (w.hwnd == hwnd)
         return &w;
   return nullptr;
}

// Cocoa counts the screen from its bottom left, Windows from the top left of the screen the
// menu bar lives on. One height turns the one spelling into the other.
CGFloat ezScreenTopEdge() {
   const NSScreen *main = [NSScreen mainScreen];
   if (!main)
      return 0;
   const NSRect f = [main frame];
   return f.origin.y + f.size.height;
}

} // namespace

void ezRegisterGuiWindow(HWND hwnd, void *view, const wchar_t *cls, BOOL visible) {
   if (RegisteredWindow *w = findWindow(hwnd)) {
      w->view    = static_cast<NSView *>(view);
      w->cls     = cls ? std::wstring(cls) : std::wstring();
      w->visible = visible;
      return;
   }
   g_windows.push_back(
      RegisteredWindow{hwnd, static_cast<NSView *>(view), cls ? std::wstring(cls) : std::wstring(), visible,
                       NSMakeRect(0, 0, 0, 0)});
}

void ezSetGuiWindowVisible(HWND hwnd, BOOL visible) {
   if (RegisteredWindow *w = findWindow(hwnd))
      w->visible = visible;
}

void ezSetGuiWindowRect(HWND hwnd, double x, double y, double w, double h) {
   if (RegisteredWindow *win = findWindow(hwnd))
      win->on_screen = NSMakeRect(x, y, w, h);
}

void ezUnregisterGuiWindow(HWND hwnd) {
   for (size_t i = 0; i < g_windows.size(); ++i) {
      if (g_windows[i].hwnd == hwnd) {
         g_windows.erase(g_windows.begin() + long(i));
         return;
      }
   }
}

void *ezGuiViewOf(HWND hwnd) {
   const RegisteredWindow *w = findWindow(hwnd);
   return w ? static_cast<void *>(w->view) : nullptr;
}

BOOL IsWindowVisible(HWND hwnd) {
   const RegisteredWindow *w = findWindow(hwnd);
   return w ? w->visible : FALSE;
}

BOOL IsWindow(HWND hwnd) { return findWindow(hwnd) != nullptr; }

void ClientToScreen(HWND hwnd, POINT *pt) {
   RegisteredWindow *w = findWindow(hwnd);
   if (!w || !w->view || !pt)
      return;
   NSWindow *win = [w->view window];
   if (!win)
      return;
   // The view answers flipped (top left, like a client rect of Windows), so the point is
   // already in the units the shared code wants: view -> window -> screen, then the flip.
   const NSPoint in_window = [w->view convertPoint:NSMakePoint(CGFloat(pt->x), CGFloat(pt->y)) toView:nil];
   const NSPoint on_screen = [win convertPointToScreen:in_window];
   pt->x                   = LONG(on_screen.x);
   pt->y                   = LONG(ezScreenTopEdge() - on_screen.y);
}

void ScreenToClient(HWND hwnd, POINT *pt) {
   RegisteredWindow *w = findWindow(hwnd);
   if (!w || !w->view || !pt)
      return;
   NSWindow *win = [w->view window];
   if (!win)
      return;
   const NSPoint in_window =
       [win convertPointFromScreen:NSMakePoint(CGFloat(pt->x), CGFloat(ezScreenTopEdge() - CGFloat(pt->y)))];
   const NSPoint in_view   = [w->view convertPoint:in_window fromView:nil];
   pt->x                   = LONG(in_view.x);
   pt->y                   = LONG(in_view.y);
}

BOOL SetFocus(HWND hwnd) {
   RegisteredWindow *w = findWindow(hwnd);
   if (!w || !w->view)
      return FALSE;
   NSWindow *win = [w->view window];
   if (!win)
      return FALSE;
   [win makeFirstResponder:w->view];
   if (![win isKeyWindow])
      [win makeKeyWindow];
   return TRUE;
}

// A Mac has no mouse capture to grab: a view keeps getting the messages of a gesture it
// started, which is all the window code wants out of SetCapture.
BOOL SetCapture(HWND hwnd) {
   (void)hwnd;
   return TRUE;
}
BOOL ReleaseCapture() { return TRUE; }

DWORD GetClassNameW(HWND hwnd, LPWSTR out, int max_chars) {
   if (!out || max_chars <= 0)
      return 0;
   std::wstring cls;
   if (const RegisteredWindow *w = findWindow(hwnd))
      cls = w->cls;
   const size_t put = cls.size() < size_t(max_chars) - 1 ? cls.size() : size_t(max_chars) - 1;
   for (size_t i = 0; i < put; ++i)
      out[i] = cls[i];
   out[put] = 0;
   return DWORD(put);
}

// The window code asks this only on the way out of a drag, and on a Mac the dragging
// session - not the pointer's neighbourhood - decides who takes the file. Answering with
// "nobody" sends the caller down the clipboard road, which is the honest answer.
HWND WindowFromPoint(POINT screen_pt) {
   (void)screen_pt;
   return nullptr;
}

BOOL GetCursorPos(POINT *out) {
   if (!out)
      return FALSE;
   RegisteredWindow *w = nullptr;
   for (RegisteredWindow &cand : g_windows) {
      if (cand.view && [cand.view window] && [[cand.view window] isKeyWindow]) {
         w = &cand;
         break;
      }
   }
   if (!w) {
      for (RegisteredWindow &cand : g_windows) {
         if (cand.view && [cand.view window]) {
            w = &cand;
            break;
         }
      }
   }
   if (!w || !w->view)
      return FALSE;

   const NSPoint  p     = [NSEvent mouseLocation]; // screen, origin bottom-left
   NSWindow      *win   = [w->view window];
   if (!win)
      return FALSE;
   const NSPoint in_window = [win convertPointFromScreen:p];
   const NSPoint in_view   = [w->view convertPoint:in_window fromView:nil];
   out->x                  = LONG(in_view.x);
   out->y                  = LONG(in_view.y);
   return TRUE;
}

// The modifier keys as the window code reads them. A held key is reported with the sign
// bit, like GetKeyState.
SHORT GetKeyState(int virtual_key) {
   const NSEventModifierFlags f = [NSEvent modifierFlags];
   bool                       down = false;
   switch (virtual_key) {
      case VK_SHIFT:
         down = (f & NSEventModifierFlagShift) != 0;
         break;
      case VK_CONTROL:
         // The key this window's shortcuts call Ctrl is the Command key on a Mac: a person
         // presses Cmd+A, not Ctrl+A. Both answer, so neither spelling is wrong here.
         down = (f & (NSEventModifierFlagControl | NSEventModifierFlagCommand)) != 0;
         break;
      case VK_MENU:
         down = (f & NSEventModifierFlagOption) != 0;
         break;
      default:
         break;
   }
   return down ? SHORT(0x8000) : SHORT(0);
}

int GetSystemMetrics(int index) {
   // How far the pointer has to travel before a press becomes a drag. The cocoa window
   // layer uses the same number for its own threshold, so the two stay together.
   (void)index;
   return 4;
}

DWORD GetDoubleClickTime() {
   const NSNumber *pref = [[NSUserDefaults standardUserDefaults] objectForKey:@"ApplePressAndHoldEnabled"];
   (void)pref;
   return 500; // the interval AppKit itself settles on for a double click
}

// ---------------------------------------------------------------- the colour question
// The Windows build opens ChooseColorW; a Mac has no such dialog, but it has a colour well
// and a modal window. This is that window: one well, the two answers, and nothing else -
// the point is only ever to reach a colour outside the candidates of a colour slot.
@interface EzColourAsk : NSObject {
@public
   NSWindow    *win_;
   NSColorWell *well_;
   NSButton    *ok_;
   NSButton    *cancel_;
   BOOL         taken_;
}
- (id)init;
- (void)accept:(id)sender;
- (void)refuse:(id)sender;
@end

@implementation EzColourAsk
- (id)init {
   self = [super init];
   if (!self)
      return nil;
   win_ = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 260, 96)
                                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                                        backing:NSBackingStoreBuffered
                                          defer:NO];
   [win_ setTitle:@"Pick a colour"];
   well_ = [[NSColorWell alloc] initWithFrame:NSMakeRect(16, 52, 228, 28)];
   ok_   = [[NSButton alloc] initWithFrame:NSMakeRect(140, 12, 60, 26)];
   [ok_ setTitle:@"OK"];
   [ok_ setBezelStyle:NSBezelStyleRounded];
   [ok_ setTarget:self];
   [ok_ setAction:@selector(accept:)];
   cancel_ = [[NSButton alloc] initWithFrame:NSMakeRect(72, 12, 62, 26)];
   [cancel_ setTitle:@"Cancel"];
   [cancel_ setBezelStyle:NSBezelStyleRounded];
   [cancel_ setTarget:self];
   [cancel_ setAction:@selector(refuse:)];
   [[win_ contentView] addSubview:well_];
   [[win_ contentView] addSubview:ok_];
   [[win_ contentView] addSubview:cancel_];
   taken_ = NO;
   return self;
}
- (void)accept:(id)sender {
   (void)sender;
   taken_ = YES;
   [NSApp stopModal];
}
- (void)refuse:(id)sender {
   (void)sender;
   taken_ = NO;
   [NSApp stopModal];
}
@end

namespace tmv {
namespace os {

// ---------------------------------------------------------------- who am I
// The .clap this code was loaded from. A CLAP host hands the path to the entry's init -
// this is the fallback for a host that does not, and for the test tools.
std::wstring selfImagePath() {
   Dl_info info;
   std::memset(&info, 0, sizeof(info));
   if (dladdr(reinterpret_cast<const void *>(&selfImagePath), &info) && info.dli_fname)
      return ezWideOfUtf8(info.dli_fname);
   return std::wstring();
}

// ---------------------------------------------------------------- the panels
std::wstring pickFolder(void *parent, const std::wstring &title, const std::wstring &start) {
   (void)parent;
   NSOpenPanel *panel = [NSOpenPanel openPanel];
   [panel setCanChooseFiles:NO];
   [panel setCanChooseDirectories:YES];
   [panel setAllowsMultipleSelection:NO];
   [panel setResolvesAliases:YES];
   if (!title.empty())
      [panel setMessage:ezNSStringOfPath(title)];
   if (!start.empty())
      [panel setDirectoryURL:[NSURL fileURLWithPath:ezNSStringOfPath(start)]];

   if ([panel runModal] != NSModalResponseOK)
      return std::wstring();
   return ezWideOfNSString([[panel URL] path]);
}


bool pickColour(void *parent, uint32_t *rgb, uint32_t *custom, int custom_count) {
   (void)parent;
   if (!NSApp)
      return false;

   EzColourAsk *ask = [[EzColourAsk alloc] init];
   if (!ask || !ask->win_)
      return false;

   const uint32_t start = rgb ? *rgb : 0u;
   [ask->well_
      setColor:[NSColor colorWithSRGBRed:double((start >> 16) & 0xFF) / 255.0
                                   green:double((start >> 8) & 0xFF) / 255.0
                                    blue:double(start & 0xFF) / 255.0
                                   alpha:1.0]];

   [ask->win_ center];
   [NSApp runModalForWindow:ask->win_];

   const bool taken = ask->taken_ != NO;
   if (taken) {
      NSColor *c = [ask->well_ color];
      c          = [c colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
      if (c) {
         const uint32_t r = uint32_t([c redComponent] * 255.0 + 0.5);
         const uint32_t g = uint32_t([c greenComponent] * 255.0 + 0.5);
         const uint32_t b = uint32_t([c blueComponent] * 255.0 + 0.5);
         if (rgb)
            *rgb = (r << 16) | (g << 8) | b;
         // the last slot is where the Windows picker keeps what the person mixed; the
         // colour editor reads that row back when it is opened again
         if (custom && custom_count > 0)
            custom[custom_count - 1] = (r << 16) | (g << 8) | b;
      }
   }

   [ask->win_ orderOut:nil];
   [ask release];
   return taken;
}

// ---------------------------------------------------------------- the file manager
bool revealPath(const std::wstring &path, std::wstring *error) {
   NSString *full = ezNSStringOfPath(path);
   if (!full) {
      if (error)
         *error = L"the path could not be read";
      return false;
   }
   NSString *parent = [full stringByDeletingLastPathComponent];
   const BOOL shown = [[NSWorkspace sharedWorkspace] selectFile:full inFileViewerRootedAtPath:parent];
   if (!shown && error)
      *error = L"the file manager refused to show it";
   return shown != NO;
}

bool openPath(const std::wstring &path, std::wstring *error) {
   NSString *full = ezNSStringOfPath(path);
   if (!full) {
      if (error)
         *error = L"the path could not be read";
      return false;
   }
   const BOOL opened = [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:full]];
   if (!opened && error)
      *error = L"nothing is registered for that file";
   return opened != NO;
}

// ---------------------------------------------------------------- pointer / keyboard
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
   const NSEventModifierFlags f = [NSEvent modifierFlags];
   unsigned int               keys = 0;
   if (f & NSEventModifierFlagShift)
      keys |= MK_SHIFT;
   if (f & NSEventModifierFlagControl)
      keys |= MK_CONTROL;
   return keys;
}

int dragThresholdPx() { return GetSystemMetrics(SM_CXDRAG); }

unsigned int doubleClickMs() { return unsigned(GetDoubleClickTime()); }

} // namespace os
} // namespace tmv
