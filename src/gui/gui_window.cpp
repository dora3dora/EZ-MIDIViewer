// The window of the plug-in gui, and the device it is painted with.
//
// The shared half of the class lives here: the layout of the four panes, the brush cache,
// the painting of one frame, the geometry of size and scale. The half that is a window of
// one particular desktop - an hwnd with a Direct2D target - sits behind `#ifdef _WIN32`
// below, and is answered for macOS in src/gui/gui_cocoa.mm (an NSView with a CoreGraphics
// canvas). What the painters and the input code see stays one code path either way.
#include "gui/gui.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>

#if defined(_WIN32)
#include <shellapi.h>
#include <windowsx.h>
#include "dnd/dnd.h"
#else
#include "dnd/dnd_cocoa.h"
#endif

#include "plugin/plugin.h"

namespace tmv {
namespace {

// The class name carries the tool's name (core/naming.h): it is what the drag log and a
// host's window list show, and it is what tmharness looks for when it drives the gui.
const wchar_t *const kWindowClass = kGuiWindowClass;
constexpr int kTimerRepaint = 0x51;

#if defined(_WIN32)
HMODULE moduleOfThisCode() {
   HMODULE mod = nullptr;
   GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                      reinterpret_cast<LPCWSTR>(&kWindowClass), &mod);
   return mod;
}

using GetDpiForWindow_t = UINT(WINAPI *)(HWND);

UINT dpiOfWindow(HWND hwnd) {
   static GetDpiForWindow_t fn = reinterpret_cast<GetDpiForWindow_t>(
      GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
   if (fn) {
      const UINT dpi = fn(hwnd);
      if (dpi >= 48 && dpi <= 480)
         return dpi;
   }
   HDC dc = GetDC(hwnd ? hwnd : nullptr);
   const int dpi_x = GetDeviceCaps(dc, LOGPIXELSX);
   ReleaseDC(hwnd ? hwnd : nullptr, dc);
   return dpi_x > 0 ? UINT(dpi_x) : 96;
}
#endif // _WIN32

} // namespace

// ------------------------------------------------------------------ creation
Gui::Gui(Plugin *plugin) : _plugin(plugin) {}

Gui::~Gui() {
   if (_created)
      destroy();
}

// What the window learned that belongs to the project: the pane sizes, the scrolls and the
// size of the window itself. Both desktops hand it over the same way when their window goes
// away, so the two cannot drift apart.
void Gui::rememberGeometryForState() {
   if (!_plugin)
      return;
   PluginState &st  = _plugin->stateRef();
   st.tree_width    = _tree_width;
   st.arrange_height = _arrange_height;
   st.tree_scroll   = _tree_scroll;
   st.viewer_scroll = _view_scroll;
   st.window_width  = _phys_w;
   st.window_height = _phys_h;
   _plugin->detachGui(this);
}

// The numbers the project carries, taken over when a window is built: the pane sizes, the
// scrolls, and the window size the host left behind. Both desktops start from these.
bool Gui::prepareGeometry() {
   if (!_plugin)
      return false;

   _tree_width     = float(_plugin->state().tree_width);
   _arrange_height = float(_plugin->state().arrange_height);
   _tree_scroll    = _plugin->state().tree_scroll;
   _view_scroll    = _plugin->state().viewer_scroll;
   _phys_w         = _plugin->state().window_width;
   _phys_h         = _plugin->state().window_height;
   _size_from_host = _phys_w >= 320.0 && _phys_h >= 240.0;
   if (_size_from_host) {
      _w = float(_phys_w); // the real logical size follows from the dpi / scale
      _h = float(_phys_h);
   }
   if (_tree_width <= 0.0f)
      _tree_width = 340.0f;
   if (_arrange_height <= 0.0f)
      _arrange_height = 260.0f;
   return true;
}

#if defined(_WIN32)
bool Gui::registerClass() {
   static bool registered = false;
   if (registered)
      return true;

   WNDCLASSEXW wc;
   ZeroMemory(&wc, sizeof(wc));
   wc.cbSize        = sizeof(wc);
   wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
   wc.lpfnWndProc   = &Gui::wndProc;
   wc.hInstance     = moduleOfThisCode();
   wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
   wc.hbrBackground = nullptr;
   wc.lpszClassName = kWindowClass;
   if (!RegisterClassExW(&wc))
      return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
   registered = true;
   return true;
}

bool Gui::create(const char *api, bool is_floating) {
   if (_created)
      return true;
   if (!_plugin)
      return false;

   _floating = is_floating;
   _scale    = 1.0;
   if (!prepareGeometry())
      return false;

   if (!registerClass()) {
      _plugin->log(CLAP_LOG_ERROR, "gui: cannot register the window class");
      return false;
   }

   oleEnsureInit();

   const HRESULT hr1 = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &_factory);
   const HRESULT hr2 = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                           reinterpret_cast<IUnknown **>(&_dwrite));
   if (FAILED(hr1) || !_factory || FAILED(hr2) || !_dwrite) {
      _plugin->log(CLAP_LOG_ERROR, "gui: Direct2D/DWrite unavailable (%08lx / %08lx)", DWORD(hr1), DWORD(hr2));
      releaseTarget();
      return false;
   }

   _created = true;
   // The name of the tool in the host's log, next to the name the window paints at its
   // own top left: a screenshot of the log is enough to say which tool made it.
   _plugin->log(CLAP_LOG_INFO, "gui: created (%s / %s) - the window shows %s %s at its top left",
                api && *api ? api : "unknown api", is_floating ? "floating" : "embedded", kToolNameUtf8,
                kVersionUtf8);
   return true;
}

void Gui::destroy() {
   if (!_created)
      return;

   if (_hwnd) {
      if (_timer_on) {
         KillTimer(_hwnd, kTimerRepaint);
         _timer_on = false;
      }
      const HWND hwnd = _hwnd;
      _hwnd = nullptr;
      if (_drop_ok) {
         oleRemoveDropTarget(hwnd);
         _drop_ok = false;
      }
      DestroyWindow(hwnd);
   }

   releaseTarget();

   if (_dwrite) {
      _dwrite->Release();
      _dwrite = nullptr;
   }
   if (_factory) {
      _factory->Release();
      _factory = nullptr;
   }

   _created = false;
   oleUninit();

   rememberGeometryForState();
   if (_plugin)
      _plugin->log(CLAP_LOG_INFO, "gui: destroyed (%dx%d px, tree %.0f, arrange %.0f)", int(_phys_w),
                   int(_phys_h), _tree_width, _arrange_height);
}
#endif // _WIN32

// ------------------------------------------------------------------ geometry
bool Gui::setScale(double scale) {
   if (scale <= 0.05 || scale > 16.0)
      return false;
   _scale           = scale;
   _scale_from_host = true;
   if (_rt) {
      _rt->SetDpi(float(96.0 * _scale), float(96.0 * _scale));
      clearBrushCache();
   }
   syncClientSize();
   _need_paint = true;
   invalidate();
   return true;
}

// what the host asks and expects: physical pixels
bool Gui::getSize(uint32_t *width, uint32_t *height) const {
   if (!width || !height)
      return false;
   const double s = _scale > 0.0 ? _scale : 1.0;
   *width         = uint32_t(std::max(kMinWinW, double(_w) * s));
   *height        = uint32_t(std::max(kMinWinH, double(_h) * s));
   return true;
}

bool Gui::getResizeHints(clap_gui_resize_hints_t *hints) const {
   if (!hints)
      return false;
   hints->can_resize_horizontally = true;
   hints->can_resize_vertically   = true;
   hints->preserve_aspect_ratio   = false;
   hints->aspect_ratio_width      = 0;
   hints->aspect_ratio_height     = 0;
   return true;
}

bool Gui::adjustSize(uint32_t *width, uint32_t *height) const {
   if (!width || !height)
      return false;
   *width  = std::max<uint32_t>(*width, uint32_t(kMinWinW));
   *height = std::max<uint32_t>(*height, uint32_t(kMinWinH));
   return true;
}

#if defined(_WIN32)
bool Gui::setSize(uint32_t width, uint32_t height) {
   if (width < 320 || height < 240)
      return false;
   _phys_w         = double(width);
   _phys_h         = double(height);
   _size_from_host = true;
   const double s  = _scale > 0.0 ? _scale : 1.0;
   _w              = float(double(width) / s);
   _h              = float(double(height) / s);

   // The host decided the size: our window has to follow it, also when embedded.
   // (The D2D target follows the real client size from WM_SIZE.)
   if (_hwnd) {
      if (_floating)
         MoveWindow(_hwnd, 0, 0, int(width), int(height), TRUE);
      else
         SetWindowPos(_hwnd, nullptr, 0, 0, int(width), int(height), SWP_NOMOVE | SWP_NOZORDER);
      syncClientSize();
   }
   clampScrolls();
   _need_paint = true;
   invalidate();
   return true;
}

// The corner grip path: ask the host first, then follow its answer. A floating
// window is ours, so it is resized directly.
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
      if (_floating) {
         // the asked size is the client size: grow the frame by its decorations and
         // keep the frame where it is (screen coordinates belong to the frame)
         RECT wr{};
         GetWindowRect(_hwnd, &wr);
         RECT want{0, 0, LONG(phys_w), LONG(phys_h)};
         AdjustWindowRectEx(&want, DWORD(GetWindowLongW(_hwnd, GWL_STYLE)), FALSE,
                            DWORD(GetWindowLongW(_hwnd, GWL_EXSTYLE)));
         ::MoveWindow(_hwnd, wr.left, wr.top, want.right - want.left, want.bottom - want.top, TRUE);
      } else {
         // An embedded window is a child: its position belongs to the host, only
         // the size is ours. Passing screen coordinates here (GetWindowRect) would
         // push most of the window out of the parent and leave it unpainted.
         SetWindowPos(_hwnd, nullptr, 0, 0, int(phys_w), int(phys_h), SWP_NOMOVE | SWP_NOZORDER);
      }
      syncClientSize();
   }
   _need_paint = true;
   invalidate();
   return true;
}

bool Gui::setParent(void *parent) {
   if (!parent || !_created)
      return false;
   _parent = static_cast<HWND>(parent);

   if (!_hwnd) {
      // An embedded window starts at the size we asked for (set_size / a restored
      // state), falling back to the parent's client area.
      RECT pr{};
      GetClientRect(_parent, &pr);
      const double s = _scale > 0.0 ? _scale : 1.0;
      int pw = pr.right - pr.left;
      int ph = pr.bottom - pr.top;
      if (_size_from_host && _phys_w >= 320.0 && _phys_h >= 240.0) {
         pw = int(_phys_w);
         ph = int(_phys_h);
      }
      if (pw < 8 || ph < 8) {
         pw = std::max(1, int(_w * s));
         ph = std::max(1, int(_h * s));
      }
      _hwnd = CreateWindowExW(0, kWindowClass, kToolNameWide,
                              WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, pw, ph, _parent, nullptr,
                              moduleOfThisCode(), this);
      if (!_hwnd) {
         _plugin->log(CLAP_LOG_ERROR, "gui: CreateWindow failed (%lu)", GetLastError());
         return false;
      }
   } else {
      SetParent(_hwnd, _parent);
      // the parent may be a different size now, follow it unless the host sized us
      RECT nr{};
      GetClientRect(_parent, &nr);
      const int pw = nr.right - nr.left;
      const int ph = nr.bottom - nr.top;
      if (pw > 7 && ph > 7 && !_size_from_host)
         SetWindowPos(_hwnd, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER);
   }

   refreshDpi();
   _drop_ok = false;
   ensureDropTarget();
   _plugin->log(CLAP_LOG_INFO, "gui: embedded, %dx%d px at %g dpi", int(_phys_w), int(_phys_h), double(_dpi));
   invalidate();
   return true;
}

bool Gui::setTransient(void *owner) {
   _parent = static_cast<HWND>(owner);
   return true;
}

void Gui::suggestTitle(const char *title) {
   _title = title ? wideFromUtf8(title) : std::wstring();
   if (_hwnd && _floating)
      SetWindowTextW(_hwnd, _title.empty() ? kToolNameWide : _title.c_str());
}

bool Gui::show() {
   if (!_created)
      return false;

   if (_floating && !_hwnd) {
      uint32_t w = 0, h = 0;
      getSize(&w, &h);
      // the asked size is the client size, so grow the frame by the decorations
      RECT want{0, 0, LONG(w), LONG(h)};
      AdjustWindowRectEx(&want, WS_OVERLAPPEDWINDOW, FALSE, 0);
      _hwnd = CreateWindowExW(0, kWindowClass, _title.empty() ? kToolNameWide : _title.c_str(),
                              WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, CW_USEDEFAULT, CW_USEDEFAULT,
                              want.right - want.left, want.bottom - want.top, _parent, nullptr,
                              moduleOfThisCode(), this);
      if (!_hwnd)
         return false;
      refreshDpi();
      _drop_ok = false;
   }
   if (!_hwnd)
      return false;

   refreshDpi();
   ShowWindow(_hwnd, SW_SHOW);
   SetFocus(_hwnd);
   if (!_timer_on) {
      SetTimer(_hwnd, kTimerRepaint, 33, nullptr);
      _timer_on = true;
   }
   ensureDropTarget(); // a shown window can take drops
   invalidate();
   return true;
}

bool Gui::hide() {
   if (!_hwnd)
      return true;
   if (_timer_on) {
      KillTimer(_hwnd, kTimerRepaint);
      _timer_on = false;
   }
   ShowWindow(_hwnd, SW_HIDE);
   return true;
}

void Gui::invalidate() {
   _need_paint = true;
   if (_hwnd && IsWindowVisible(_hwnd) && !IsIconic(_hwnd))
      InvalidateRect(_hwnd, nullptr, FALSE);
}
#endif // _WIN32

// The drop target is what lets a library pattern dragged with the mouse land
// inside our own arrange area (and what accepts files dragged in from the
// desktop). Some hosts leave their thread without the full OLE initialisation,
// so a failure is retried once the window is shown and reported in the log.
bool Gui::ensureDropTarget() {
   if (_drop_ok || !_hwnd)
      return _drop_ok;

   ++_drop_tries;
   HRESULT hr = S_OK;
   _drop_ok   = oleAddDropTarget(_hwnd, &Gui::dropThunk, &Gui::dropProbeThunk, this, &hr);

   if (_plugin) {
      if (_drop_ok)
         _plugin->log(CLAP_LOG_INFO, "gui: this window accepts file drops");
      else
         _plugin->log(_drop_tries < 3 ? CLAP_LOG_WARNING : CLAP_LOG_INFO,
                      "gui: cannot register the drop target (%08lx)", DWORD(hr));
   }
   return _drop_ok;
}

// ------------------------------------------------------------------ device
void Gui::clearBrushCache() {
   for (auto &e : _brushes)
      if (e.brush)
         e.brush->Release();
   _brushes.clear();

   auto releaseOne = [](ID2D1SolidColorBrush *&b) {
      if (b) {
         b->Release();
         b = nullptr;
      }
   };
   releaseOne(_c_bg);
   releaseOne(_c_panel);
   releaseOne(_c_line);
   releaseOne(_c_text);
   releaseOne(_c_dim);
   releaseOne(_c_accent);
   releaseOne(_c_play);
   releaseOne(_c_head);
}

void Gui::releaseTarget() {
   clearBrushCache();
   auto releaseOne = [](IDWriteTextFormat *&f) {
      if (f) {
         f->Release();
         f = nullptr;
      }
   };
   releaseOne(_f_norm);
   releaseOne(_f_small);
   releaseOne(_f_bold);
   releaseOne(_f_mono);

   if (_rt) {
      _rt->Release();
      _rt = nullptr;
   }
}

#if defined(_WIN32)
bool Gui::ensureTarget() {
   if (_rt)
      return true;
   if (!_factory || !_dwrite || !_hwnd)
      return false;

   RECT rc{};
   GetClientRect(_hwnd, &rc);
   const UINT pw = UINT(std::max(0L, rc.right - rc.left));
   const UINT ph = UINT(std::max(0L, rc.bottom - rc.top));
   if (pw < 8 || ph < 8)
      return false;

   D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 0.0f,
      0.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);

   const D2D1_SIZE_U px_size = D2D1::SizeU(pw, ph);
   const HRESULT hr = _factory->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(_hwnd, px_size),
                                                       &_rt);
   if (FAILED(hr) || !_rt) {
      _rt = nullptr;
      if (_plugin)
         _plugin->log(CLAP_LOG_ERROR, "gui: cannot create the render target (%08lx)", DWORD(hr));
      return false;
   }

   const double scale = _scale > 0.0 ? _scale : 1.0;
   _rt->SetDpi(float(96.0 * scale), float(96.0 * scale));
   _rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);

   _w = float(pw) / float(scale);
   _h = float(ph) / float(scale);

   if (!_f_norm) {
      const wchar_t *family = L"Yu Gothic UI, Segoe UI";
      auto make = [&](const wchar_t *fam, float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                      IDWriteTextFormat **out) {
         const HRESULT h = _dwrite->CreateTextFormat(fam, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                     DWRITE_FONT_STRETCH_NORMAL, size, L"", out);
         if (FAILED(h)) {
            *out = nullptr;
            return;
         }
         (*out)->SetTextAlignment(align);
         (*out)->SetParagraphAlignment(align == DWRITE_TEXT_ALIGNMENT_CENTER ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                                                           : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
         // One line only: a widget that is too narrow must cut the label (the
         // painters use fitText for the ellipsis), never wrap it into a second
         // line that the clipped box would hide.
         (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
         DWRITE_TRIMMING trim{};
         trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
         trim.delimiter    = 0;
         trim.delimiterCount = 0;
         (*out)->SetTrimming(&trim, nullptr);
      };
      make(family, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_norm);
      make(family, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_small);
      make(family, 12.0f, DWRITE_FONT_WEIGHT_DEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, &_f_bold);
      // The tool's own name, on the top line of the window: larger than a label and a
      // little heavier, so it reads as the heading of the whole window.
      make(family, 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_title);
      make(L"Consolas", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, &_f_mono);
   }

   // The colours come from the scheme the window is painted with (core/theme.h):
   // 0xRRGGBBAA, cached per colour value. A scheme is picked in the settings pop-up,
   // and switching it releases these brushes so the new colours are picked up at once.
   makeWellKnownBrushes();

   return true;
}
#endif // _WIN32

// The eight brushes the painters reach for by name. They are (re)built here so a scheme
// switch - which releases them - cannot leave the window unpainted: paintAll() bails out
// as long as _c_bg is missing.
void Gui::makeWellKnownBrushes() {
   if (!_rt)
      return;
   auto colorOf = [](uint32_t rgba) {
      return D2D1::ColorF(float((rgba >> 24) & 0xFF) / 255.0f, float((rgba >> 16) & 0xFF) / 255.0f,
                          float((rgba >> 8) & 0xFF) / 255.0f, float((rgba >> 0) & 0xFF) / 255.0f);
   };
   auto makeBrush = [&](uint32_t rgba, ID2D1SolidColorBrush **out) {
      if (*out)
         return;
      if (FAILED(_rt->CreateSolidColorBrush(colorOf(rgba), out)))
         *out = nullptr;
   };
   makeBrush(_theme[TH_BG], &_c_bg);         // background
   makeBrush(_theme[TH_PANEL], &_c_panel);   // panel
   makeBrush(_theme[TH_LINE], &_c_line);     // separators
   makeBrush(_theme[TH_TEXT], &_c_text);     // text
   makeBrush(_theme[TH_DIM], &_c_dim);       // secondary text
   makeBrush(_theme[TH_ACCENT], &_c_accent); // selection
   makeBrush(_theme[TH_PLAY], &_c_play);     // running
   makeBrush(_theme[TH_HEAD], &_c_head);     // pane headers
}

// The colours changed: every cached brush belongs to the old scheme, and the eight
// well known ones have to be rebuilt from the new one.
void Gui::applyTheme() {
   clearBrushCache();
   auto releaseOne = [](ID2D1SolidColorBrush **b) {
      if (*b) {
         (*b)->Release();
         *b = nullptr;
      }
   };
   releaseOne(&_c_bg);
   releaseOne(&_c_panel);
   releaseOne(&_c_line);
   releaseOne(&_c_text);
   releaseOne(&_c_dim);
   releaseOne(&_c_accent);
   releaseOne(&_c_play);
   releaseOne(&_c_head);
   _theme_applied = _plugin ? _plugin->themeName() : std::wstring(L"Default");
   if (ensureTarget())
      makeWellKnownBrushes(); // the eight brushes above were just released: build them anew
   invalidate();
}

ID2D1SolidColorBrush *Gui::brushFor(ID2D1RenderTarget *rt, uint32_t rgba) {
   for (const auto &e : _brushes)
      if (e.rgba == rgba)
         return e.brush;
   ID2D1SolidColorBrush *b = nullptr;
   const D2D1_COLOR_F c    = D2D1::ColorF(float((rgba >> 24) & 0xFF) / 255.0f, float((rgba >> 16) & 0xFF) / 255.0f,
                                          float((rgba >> 8) & 0xFF) / 255.0f, float((rgba >> 0) & 0xFF) / 255.0f);
   if (FAILED(rt->CreateSolidColorBrush(c, &b)))
      b = nullptr;
   if (b)
      _brushes.push_back(BrushEntry{rgba, b});
   return b;
}

void Gui::fillRect(ID2D1RenderTarget *rt, const Rect &r, ID2D1SolidColorBrush *b) {
   if (!rt || !b || r.w <= 0.0f || r.h <= 0.0f)
      return;
   rt->FillRectangle(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), b);
}

void Gui::frameRect(ID2D1RenderTarget *rt, const Rect &r, ID2D1SolidColorBrush *b, float width) {
   if (!rt || !b || r.w <= 0.0f || r.h <= 0.0f)
      return;
   const float half = width * 0.5f;
   rt->DrawRectangle(D2D1::RectF(r.x + half, r.y + half, r.right() - half, r.bottom() - half), b, width);
}

void Gui::text(ID2D1RenderTarget *rt, const std::wstring &s, IDWriteTextFormat *fmt, const Rect &r,
               ID2D1SolidColorBrush *brush) {
   if (!rt || !fmt || !brush || s.empty() || r.w <= 0.0f || r.h <= 0.0f)
      return;

   // The box we paint into is clipped, so a box shorter than one text line would
   // show the top half of the glyphs only - that is how the arrange header button
   // "x remove" came out looking like "^". A line of our fonts costs about 1.5x the
   // font size in height, so grow the box around its centre when it is too short:
   // the label keeps its place inside the widget and nothing else changes.
   const float need = fmt->GetFontSize() * 1.55f + 2.0f;
   Rect       box   = r;
   if (box.h < need) {
      const float cy = box.y + box.h * 0.5f;
      box            = Rect{box.x, cy - need * 0.5f, box.w, need};
   }

   rt->DrawText(s.c_str(), UINT32(s.size()), fmt, D2D1::RectF(box.x, box.y, box.right(), box.bottom()), brush,
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// ------------------------------------------------------------------ size / dpi
// The host may hand us a scale, otherwise the window dpi decides. Child windows
// do not receive WM_DPICHANGED on their own, so the dpi is re-read whenever the
// window is created, moved or resized.
#if defined(_WIN32)
void Gui::refreshDpi() {
   if (!_hwnd)
      return;
   const UINT dpi = dpiOfWindow(_hwnd);
   const double scale = _scale_from_host ? _scale : (dpi > 0 ? double(dpi) / 96.0 : 1.0);
   const bool  changed = dpi != _dpi || std::fabs(scale - _scale) > 1e-4;

   _dpi   = dpi;
   _scale = scale > 0.0 ? scale : 1.0;

   if (changed && _rt) {
      _rt->SetDpi(float(96.0 * _scale), float(96.0 * _scale));
      clearBrushCache(); // the cached brushes belong to the old target state
   }
}
#endif // _WIN32

// The client area of this window, in the pixels of the platform. The cocoa answer is in
// points, which is also what a CLAP host hands a cocoa plug-in.
#if defined(_WIN32)
bool Gui::clientPx(UINT *w, UINT *h) const {
   if (!_hwnd || !w || !h)
      return false;
   RECT rc{};
   GetClientRect(_hwnd, &rc);
   *w = UINT(std::max(0L, rc.right - rc.left));
   *h = UINT(std::max(0L, rc.bottom - rc.top));
   return true;
}
#endif // _WIN32

// adopts the real client rect so that the layout cannot drift away from the window
void Gui::syncClientSize() {
   if (!_hwnd)
      return;
   UINT pw = 0, ph = 0;
   if (!clientPx(&pw, &ph) || pw < 1 || ph < 1)
      return;

   const double s = _scale > 0.0 ? _scale : 1.0;
   _phys_w        = double(pw);
   _phys_h        = double(ph);
   _w             = float(double(pw) / s);
   _h             = float(double(ph) / s);
   rememberWindowSize();
}

void Gui::rememberWindowSize() {
   if (!_plugin || _phys_w < 1.0 || _phys_h < 1.0)
      return;
   PluginState &st = _plugin->stateRef();
   if (st.window_width != _phys_w || st.window_height != _phys_h) {
      st.window_width  = _phys_w;
      st.window_height = _phys_h;
      _plugin->markDirty();
   }
}

void Gui::onSize(int pw, int ph) {
   refreshDpi();

   if (pw < 8 || ph < 8) {
      // A host can hand us empty size parameters (minimized, or a re-parenting
      // step); fall back to the real client rect before giving up.
      UINT cw = 0, ch = 0;
      if (clientPx(&cw, &ch)) {
         pw = int(cw);
         ph = int(ch);
      }
   }
   if (pw < 8 || ph < 8) {
      // still minimized: keep the last good geometry, the target is not usable
      _need_paint = true;
      return;
   }

   if (_rt) {
      if (FAILED(_rt->Resize(D2D1::SizeU(UINT(pw), UINT(ph)))))
         releaseTarget(); // D2DERR_RECREATE_TARGET and friends: build a fresh one
   }
   if (!_rt)
      ensureTarget();

   _phys_w = double(pw);
   _phys_h = double(ph);
   const double s = _scale > 0.0 ? _scale : 1.0;
   _w            = float(double(pw) / s);
   _h            = float(double(ph) / s);

   layout();
   clampScrolls();
   rememberWindowSize();

   if (_plugin)
      _plugin->log(CLAP_LOG_INFO, "gui: size %dx%d px -> %.1fx%.1f logical, dpi %u, scale %.3f, rt %s", pw, ph,
                   double(_w), double(_h), _dpi, _scale, _rt ? "ok" : "none");

   _need_paint = true;
   invalidate();
}

void Gui::clampScrolls() {
   _tree_scroll = std::max(0.0, _tree_scroll);
   _view_scroll = std::max(0.0, _view_scroll);
   if (_view_max_scroll > 0.0)
      _view_scroll = std::min(_view_scroll, _view_max_scroll);
}

// ------------------------------------------------------------------ layout
// The arrange pane is anchored to the bottom edge so that the window resize grip
// always sits in its corner, and every pane stays inside the client area no
// matter how small the host made us.
void Gui::layout() {
   const float TB  = kToolbarH;
   const float GAP = kGAP;

   _tree_width = std::min(std::max(_tree_width, kMinTreeW), std::max(kMinTreeW, _w - kMinViewW - GAP));

   const float usable = std::max(0.0f, _h - TB - GAP);
   const float max_arr = std::max(kMinArrH, usable - kMinBodyH);
   _arrange_height    = std::min(std::max(_arrange_height, kMinArrH), max_arr);
   const float arr_h  = std::min(_arrange_height, std::max(kMinArrH, usable));

   const float arr_y  = std::max(TB + kMinBodyH + GAP, _h - arr_h);
   const float body_h = std::max(kMinBodyH, arr_y - TB - GAP);

   _rc_toolbar = Rect{0.0f, 0.0f, _w, TB};
   _rc_tree    = Rect{0.0f, TB, _tree_width, body_h};
   _rc_view    = Rect{_tree_width + GAP, TB, std::max(60.0f, _w - _tree_width - GAP), body_h};
   _rc_arrange = Rect{0.0f, arr_y, _w, std::max(kMinArrH, _h - arr_y)};
}

void Gui::paintAll() {
   if (!_rt || !_c_bg) {
      // A lost target or lost brushes leave the window unpainted - which looks like a
      // white window to a host. Say so once, and let the next WM_PAINT rebuild them.
      if (!_paint_bailed) {
         _paint_bailed = true;
         if (_plugin)
            _plugin->log(CLAP_LOG_WARNING, "gui: nothing to paint with yet (target %s, background brush %s)",
                         _rt ? "ok" : "none", _c_bg ? "ok" : "none");
      }
      return;
   }
   _paint_bailed = false;

   layout(); // the panes must match the current window size before anything is drawn

   // The target has to cover the whole client area. A stale size leaves the grown
   // part of the window unpainted, which is exactly the "wrong drawing after a
   // resize" symptom, so compare and repair before drawing.
   UINT cw = 0, ch = 0;
   clientPx(&cw, &ch);
   const D2D1_SIZE_U px = _rt->GetPixelSize();
   if (cw > 7 && ch > 7 && (px.width != cw || px.height != ch)) {
      if (_plugin)
         _plugin->log(CLAP_LOG_INFO, "gui: render target %ux%u lags the client %ux%u, resized", px.width, px.height,
                      cw, ch);
      if (FAILED(_rt->Resize(D2D1::SizeU(cw, ch)))) {
         releaseTarget();
         _need_paint = true;
         return;
      }
   }

   // The scheme the project names may have changed without a word to the window - a host
   // loaded another project, or the harness set the name. The next paint pulls it in, so
   // the colours on screen are always the colours the project asked for.
   if (_plugin && _theme_applied != _plugin->themeName())
      loadTheme();

   _rt->BeginDraw();
   _elems.clear();
   fillRect(_rt, Rect{0.0f, 0.0f, _w, _h}, _c_bg);
   paintToolbar(_rt);
   paintTree(_rt);
   paintViewer(_rt);
   paintArrange(_rt);

   // the splitters, the window resize grip and the drag ghost are drawn last so
   // that they sit above the panes
   drawSplitHandles(_rt);
   drawSizeGrip(_rt);
   if (_drag == DRAG_FILE_IN || _drag == DRAG_FILE_OUT || _drop_hot)
      drawDragGhost(_rt);

   // The pop-ups are the topmost layer: they are painted last and their elements
   // outrank everything else, so the panes behind them cannot answer a click. The
   // colour editor sits on top of the settings pop-up that opened it.
   if (_settings_open)
      drawSettings(_rt);
   if (_syn_open)
      drawSynth(_rt);
   if (_col_open)
      drawColours(_rt);
   // a pop-up menu (a library row's commands, or the note map's learn ways) is the very top
   // layer: it was opened last, and while it is on screen its commands are the only ones that
   // may answer
   if (_menu_open)
      drawContextMenu(_rt);
   // ... unless a preset is about to be thrown away: that question stands over everything,
   // including the pop-up whose row was pressed, and waits for OK or Cancel (0.16.1)
   if (_ask_open)
      drawConfirm(_rt);

   const HRESULT hr = _rt->EndDraw();
   if (FAILED(hr)) {
      if (_plugin)
         _plugin->log(CLAP_LOG_WARNING, "gui: the drawing was refused (0x%08X), the target is rebuilt",
                      unsigned(hr));
      releaseTarget();
      _need_paint = true;
      return;
   }
   _need_paint = false;
}

// ------------------------------------------------------------------ one tick
// The repaint timer of either desktop ends here: the tree scan is polled, the notes the host
// played are drained into the roll, and the status line is allowed to expire.
void Gui::onRepaintTick() {
   if (!_plugin)
      return;
   _plugin->pollTreeScan();
   drainHeardNotes(); // the VIEWER lights the rows the host just played
   if (!_status.empty() && GetTickCount64() >= _status_until) {
      _status.clear();
      _need_paint = true;
   }
   if (_plugin->previewPlaying() || _plugin->scanRunning() || heardAlive() || _need_paint)
      invalidate();
   _plugin->stateRef().tree_scroll   = _tree_scroll;
   _plugin->stateRef().viewer_scroll = _view_scroll;
}

POINT Gui::toLogical(POINT p) const {
   const double s = _scale > 0.0 ? _scale : 1.0;
   return POINT{LONG(double(p.x) / s), LONG(double(p.y) / s)};
}

// The pointer that fits what is under it, spelled as a name (IDC_ARROW and friends) so the
// desktop can turn it into whatever it has: a Win32 cursor, or an NSCursor. The hwnd build
// asks for it in WM_SETCURSOR, the cocoa build while the pointer moves over the view - the
// table below is the same for both, which is the reason it lives here.
const wchar_t *Gui::cursorToken() const {
   LPCWSTR cursor = IDC_ARROW;

   // while a drag runs the cursor follows the drag, not what is below us
   switch (_drag) {
      case DRAG_MOVE_CLIP:
         cursor = IDC_SIZEALL;
         break;
      case DRAG_MARQUEE:
         cursor = IDC_CROSS;
         break;
      case DRAG_SIZE_CLIP:
      case DRAG_SIZE_CLIP_L: // both ends of a clip are pulled sideways
      case DRAG_NOTE_SIZE:   // ... and both ends of a note of the roll
      case DRAG_NOTE_SIZE_L:
      case DRAG_SPLIT_X:
         cursor = IDC_SIZEWE;
         break;
      case DRAG_SPLIT_Y:
      case DRAG_WIN_SIZE:
      case DRAG_NOTE_VEL: // the band along a note's top edge: up / down = force
         cursor = IDC_SIZENS;
         break;
      case DRAG_FILE_IN:
      case DRAG_FILE_OUT:
         cursor = IDC_HAND;
         break;
      default:
         break;
   }

   if (_drag == DRAG_NONE) {
      switch (_hover.kind) {
         case EL_ARR_EDGE:
         case EL_SPLIT_X:
         case EL_TEMPO_VALUE: // this read-out can be scrubbed sideways
            cursor = IDC_SIZEWE;
            break;
         case EL_SPLIT_Y:
            cursor = IDC_SIZENS;
            break;
         case EL_WIN_GRIP:
            cursor = IDC_SIZENWSE;
            break;
         case EL_ARR_CLIP:
         case EL_ARR_DELETE:
            cursor = IDC_HAND;
            break;
         case EL_FILTER:
            cursor = IDC_IBEAM;
            break;
         case EL_ARR_PLACE:
         case EL_ARR_COPY:
         case EL_VIEW_KEY_ZOOM_IN:
         case EL_VIEW_KEY_ZOOM_OUT:
            cursor = IDC_HAND;
            break;
         case EL_BTN_PLAY:
         case EL_BTN_STOP:
         case EL_BTN_SNAP:
         case EL_BTN_LOOP:
         case EL_BTN_OUT:
         case EL_BTN_DRAG:
         case EL_BTN_BROWSE:
         case EL_BTN_RESCAN:
         case EL_BTN_COLOR:
         case EL_BTN_AUDIO:
         case EL_BTN_TEMPO_DOWN:
         case EL_BTN_TEMPO_UP:
         case EL_BTN_TEMPO_AUTO:
         case EL_BTN_EXPORT_PATH:
         case EL_BTN_EXPORT_FOLDER:
         case EL_ARR_REMOVE:
         case EL_ARR_SELALL:
         case EL_ARR_MUTE:
            cursor = IDC_HAND;
            break;
         default:
            break;
      }
   }
   // What the pointer says about the thing under it: a note in the roll
   // announces "move me" (a cross) or "lengthen me" (left/right), a key name that
   // the rows run up and down, a knob is turned up and down, and a button that
   // can be pressed gets the hand. Anything this does not know about keeps the
   // answer the two switches above gave.
   return cursorFor(_hover, _last_mouse, cursor);
}

// ------------------------------------------------------------------ window proc
#if defined(_WIN32)
void Gui::onCreate() {
   refreshDpi();
   syncClientSize();
   if (ensureTarget()) {
      layout();
      clampScrolls();
      invalidate();
   }
}

void Gui::onDestroy() {
   rememberWindowSize();
   _hwnd = nullptr;
   releaseTarget();
}

LRESULT CALLBACK Gui::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
   if (msg == WM_NCCREATE) {
      const CREATESTRUCTW *cs = reinterpret_cast<const CREATESTRUCTW *>(lp);
      if (cs) {
         SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
         // remember the handle already here: WM_CREATE and the first WM_SIZE come
         // before CreateWindowExW returns, and both need it
         if (Gui *gui = static_cast<Gui *>(cs->lpCreateParams))
            gui->_hwnd = hwnd;
      }
      return DefWindowProcW(hwnd, msg, wp, lp);
   }

   Gui *gui = reinterpret_cast<Gui *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
   if (!gui)
      return DefWindowProcW(hwnd, msg, wp, lp);
   return gui->handle(msg, wp, lp);
}

LRESULT Gui::handle(UINT msg, WPARAM wp, LPARAM lp) {
   switch (msg) {
      case WM_CREATE:
         onCreate();
         return 0;

      case WM_DESTROY:
         onDestroy();
         return 0;

      case WM_ERASEBKGND:
         return 1; // the panes paint everything

      case WM_SIZE:
         onSize(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
         return 0;

      case WM_WINDOWPOSCHANGED: {
         // A host may also grow the child window without ever sending WM_SIZE:
         // the WINDOWPOS flags then carry SWP_NOCLIENTSIZE and the size message is
         // skipped. The new geometry shows up here, so adopt it from this message
         // too - otherwise the panes and the render target lag behind the window.
         const WINDOWPOS *pos = reinterpret_cast<const WINDOWPOS *>(lp);
         const bool       new_size = pos && (double(pos->cx) != _phys_w || double(pos->cy) != _phys_h);
         if (pos && (pos->flags & SWP_NOSIZE) == 0)
            syncClientSize();
         else
            refreshDpi();
         if (new_size && _plugin)
            _plugin->log(CLAP_LOG_INFO, "gui: the client became %.0fx%.0f px with no WM_SIZE (flags %08x)", _phys_w,
                         _phys_h, pos ? unsigned(pos->flags) : 0u);
         _need_paint = true;
         invalidate();
         return 0;
      }

      case WM_DPICHANGED: {
         _scale_from_host = false; // the window moved to another monitor
         _dpi             = HIWORD(wp) ? UINT(HIWORD(wp)) : dpiOfWindow(_hwnd);
         _scale           = _dpi > 0 ? double(_dpi) / 96.0 : 1.0;
         if (_rt) {
            _rt->SetDpi(float(96.0 * _scale), float(96.0 * _scale));
            clearBrushCache();
         }
         const RECT *suggested = reinterpret_cast<const RECT *>(lp);
         if (_floating && suggested && _hwnd)
            MoveWindow(_hwnd, suggested->left, suggested->top, suggested->right - suggested->left,
                       suggested->bottom - suggested->top, TRUE);
         syncClientSize();
         layout();
         clampScrolls();
         invalidate();
         return 0;
      }

      case WM_TIMER:
         if (wp == kTimerRepaint)
            onRepaintTick();
         return 0;

      case WM_PAINT: {
         PAINTSTRUCT ps;
         BeginPaint(_hwnd, &ps);
         if (ensureTarget()) {
            layout();
            paintAll();
         }
         EndPaint(_hwnd, &ps);
         return 0;
      }

      case WM_GETMINMAXINFO: {
         if (_floating) {
            auto *mmi             = reinterpret_cast<MINMAXINFO *>(lp);
            mmi->ptMinTrackSize.x = LONG(kMinWinW * _scale);
            mmi->ptMinTrackSize.y = LONG(kMinWinH * _scale);
         }
         return 0;
      }

      // Automation hook (tmharness, test scripts): a WM_COPYDATA carrying
      //   L"<file>\t<x>\t<y"  with dwData == kEzmvDropHook
      // simulates dropping that file at a client point in physical pixels. Real
      // users drag with the mouse, which ends up in the very same code path.
      // With dwData == kEzmvHandDropHook the same point is the place a hand-carried
      // file is let go at: the window standing there gets the file through its own
      // drop target (the door for a host that cannot run OLE's drag loop).
      case WM_COPYDATA: {
         const COPYDATASTRUCT *cds = reinterpret_cast<const COPYDATASTRUCT *>(lp);
         const bool            drop_hook = cds && cds->dwData == kEzmvDropHook;
         const bool            hand_hook = cds && cds->dwData == kEzmvHandDropHook;
         if ((!drop_hook && !hand_hook) || !cds->lpData || cds->cbData < 4)
            return DefWindowProcW(_hwnd, msg, wp, lp);

         std::wstring text(static_cast<const wchar_t *>(cds->lpData), size_t(cds->cbData / sizeof(wchar_t)));
         while (!text.empty() && text.back() == L'\0')
            text.pop_back();

         const size_t s1 = text.find(L'\t');
         const size_t s2 = (s1 == std::wstring::npos) ? std::wstring::npos : text.find(L'\t', s1 + 1);
         if (s1 == std::wstring::npos || s2 == std::wstring::npos)
            return FALSE;

         const std::wstring file   = text.substr(0, s1);
         const long         phys_x = std::wcstol(text.c_str() + s1 + 1, nullptr, 10);
         const long         phys_y = std::wcstol(text.c_str() + s2 + 1, nullptr, 10);
         if (hand_hook) {
            // The point is this window's physical client coordinates (they may lie
            // outside the window): exactly where a hand-carried file is let go.
            POINT scr{LONG(phys_x), LONG(phys_y)};
            ClientToScreen(_hwnd, &scr);
            const bool took = handOffFile(file, toLogical(POINT{LONG(phys_x), LONG(phys_y)}), scr);
            if (_plugin)
               _plugin->log(CLAP_LOG_INFO, "gui: hand off of %s at %ld,%ld -> %s",
                            utf8FromWide(file).c_str(), phys_x, phys_y, took ? "taken" : "not taken");
            invalidate();
            return took ? TRUE : FALSE;
         }

         const POINT        logical = toLogical(POINT{LONG(phys_x), LONG(phys_y)});
         const bool placed         = dropFileAt(file, std::wstring(), logical);
         if (_plugin)
            _plugin->log(CLAP_LOG_INFO, "gui: simulated drop of %s at %ld,%ld -> %s",
                         utf8FromWide(file).c_str(), phys_x, phys_y, placed ? "accepted" : "refused");
         return placed ? TRUE : FALSE;
      }

      case WM_LBUTTONDOWN: {
         const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
         _mouse_keys = GET_KEYSTATE_WPARAM(wp);
         // A host can swallow our WM_LBUTTONUP (its own popup or drag takes the
         // pointer). Finish a still running drag at the last known point before a
         // new press starts, otherwise the next click would be read as part of the
         // old drag and the arrange items would stop responding.
         if (_drag != DRAG_NONE) {
            if (_plugin)
               _plugin->log(CLAP_LOG_DEBUG, "gui: a new press closes the running drag (%d)", int(_drag));
            onMouseUp(toLogical(_last_pt)); // _last_pt is physical
         }
         _press_pt = p;
         _last_pt  = p;
         _drag_pt  = toLogical(p);
         if (!_captured) {
            SetCapture(_hwnd);
            _captured = true;
         }
         SetFocus(_hwnd);
         onMouseDown(_drag_pt, false);
         return 0;
      }

      case WM_LBUTTONDBLCLK: {
         const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
         SetFocus(_hwnd);
         if (_drag != DRAG_NONE)
            onMouseUp(toLogical(_last_pt)); // the same safety as for a plain press
         _press_pt = p;
         _last_pt  = p;
         _drag_pt  = toLogical(p);
         onMouseDown(_drag_pt, true);
         return 0;
      }

      case WM_MOUSEMOVE: {
         const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
         _last_pt = p;
         // The modifiers of a drag ride on the pointer message. A host keeps the keyboard focus
         // while its plug-in window is dragged, so this is the one place a held `Shift` - the
         // fine step of every drag in this window - can be read for certain.
         _mouse_keys = GET_KEYSTATE_WPARAM(wp);
         onMouseMove(toLogical(p));
         return 0;
      }

      case WM_LBUTTONUP: {
         const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
         _mouse_keys = GET_KEYSTATE_WPARAM(wp);
         if (_captured) {
            ReleaseCapture();
            _captured = false;
         }
         onMouseUp(toLogical(p));
         return 0;
      }

      case WM_RBUTTONDOWN: {
         const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
         _last_pt = p;
         SetFocus(_hwnd);
         onRightClick(toLogical(p)); // the menu of a library row, nothing else
         return 0;
      }

      case WM_CONTEXTMENU:
         // The menu is opened by the press above. Letting the default handler answer as
         // well would put a second one on top of it (and the keyboard route - Shift+F10,
         // the menu key - would open a menu with no row under the pointer).
         return 0;

      case WM_RBUTTONUP:
      case WM_MBUTTONUP:
         _drag = DRAG_NONE;
         return 0;

      case WM_CAPTURECHANGED:
         // A host may take the mouse capture away from us. That must NOT abort a
         // running drag: pointer messages keep arriving while the pointer is over
         // our window, and a splitter / clip / pattern drag has to finish normally.
         // (Aborting here is what made the pane splitters and the arrange items
         // un-usable in a DAW.)
         if (_captured)
            _captured = false;
         if (_plugin)
            _plugin->log(CLAP_LOG_DEBUG, "gui: the mouse capture left the window (drag %d)", int(_drag));
         return 0;

      case WM_MOUSEWHEEL: {
         POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
         ScreenToClient(_hwnd, &p);
         const short delta = short(GET_WHEEL_DELTA_WPARAM(wp));
         onWheel(toLogical(p), delta, GET_KEYSTATE_WPARAM(wp));
         return 0;
      }

      case WM_CHAR:
         if (wp >= 32 && wp < 0xE000)
            onChar(WCHAR(wp));
         return 0;

      case WM_KEYDOWN: {
         // printable keys must reach DefWindowProc so that a WM_CHAR is produced
         bool raw = false;
         switch (wp) {
            case VK_ESCAPE:
            case VK_RETURN:
            case VK_BACK:
            case VK_DELETE:
            case VK_SPACE:
            case VK_UP:
            case VK_DOWN:
            case VK_LEFT:
            case VK_RIGHT:
            case VK_HOME:
            case VK_END:
            case VK_PRIOR:
            case VK_NEXT:
            case VK_ADD:
            case VK_SUBTRACT:
            case VK_OEM_PLUS:
            case VK_OEM_MINUS:
               raw = true;
               break;
            case 'A':
               raw = !_filter_active && (GetKeyState(VK_CONTROL) & 0x8000) != 0;
               break;
            default:
               break;
         }
         if (raw) {
            onKey(wp);
            return 0;
         }
         return DefWindowProcW(_hwnd, msg, wp, lp);
      }

      case WM_SETFOCUS:
         invalidate();
         return 0;

      case WM_KILLFOCUS:
         _filter_active = false;
         invalidate();
         return 0;

      case WM_SETCURSOR: {
         if (LOWORD(lp) != HTCLIENT)
            return DefWindowProcW(_hwnd, msg, wp, lp);
         SetCursor(LoadCursorW(nullptr, cursorToken()));
         return TRUE;
      }

      default:
         return DefWindowProcW(_hwnd, msg, wp, lp);
   }
}

// ------------------------------------------------------------------ clap table
static bool CLAP_ABI guiIsApi(const clap_plugin_t *, const char *api, bool is_floating) {
   if (!api || !*api)
      return is_floating; // floating windows may skip the api
   return std::strcmp(api, CLAP_WINDOW_API_WIN32) == 0;
}

static bool CLAP_ABI guiPreferred(const clap_plugin_t *, const char **api, bool *is_floating) {
   if (api)
      *api = CLAP_WINDOW_API_WIN32;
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
   if (!window || !window->api || std::strcmp(window->api, CLAP_WINDOW_API_WIN32) != 0)
      return false;
   Gui *gui = self(p)->gui();
   return gui ? gui->setParent(window->win32) : false;
}

static bool CLAP_ABI guiSetTransient(const clap_plugin_t *p, const clap_window_t *window) {
   if (!window)
      return false;
   Gui *gui = self(p)->gui();
   return gui ? gui->setTransient(window->win32) : false;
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
#endif // _WIN32 (the window proc and the clap table of the hwnd build)






} // namespace tmv
