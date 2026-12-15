// The drawing device of the gui on macOS: the part of Direct2D / DirectWrite this window
// actually calls, answered by CoreGraphics and the AppKit text machinery
// (src/port/apple/d2d_canvas.mm).
//
// It is deliberately small. The painters fill rectangles, frame them, draw a line, clip to
// a box and set a label - nothing else - and that stays true whether the target is a D2D
// render target of an hwnd or the CGContext of an NSView. What is not here (geometry,
// bitmaps, layers, glyph runs) this project never asked for; leaving it out keeps the
// stand-in readable, and a call that is missing shows up at compile time instead of
// silently drawing something else.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include "port/apple/win32_base.h"

// ---------------------------------------------------------------- the value shapes
struct D2D1_COLOR_F {
   float r = 0.0f;
   float g = 0.0f;
   float b = 0.0f;
   float a = 1.0f;
};
struct D2D1_RECT_F {
   float left   = 0.0f;
   float top    = 0.0f;
   float right  = 0.0f;
   float bottom = 0.0f;
};
struct D2D1_POINT_2F {
   float x = 0.0f;
   float y = 0.0f;
};
struct D2D1_SIZE_U {
   uint32_t width  = 0;
   uint32_t height = 0;
};
struct D2D1_SIZE_F {
   float width  = 0.0f;
   float height = 0.0f;
};

namespace D2D1 {
inline D2D1_COLOR_F ColorF(float r, float g, float b, float a = 1.0f) {
   D2D1_COLOR_F c;
   c.r = r;
   c.g = g;
   c.b = b;
   c.a = a;
   return c;
}
inline D2D1_RECT_F RectF(float left, float top, float right, float bottom) {
   D2D1_RECT_F r;
   r.left   = left;
   r.top    = top;
   r.right  = right;
   r.bottom = bottom;
   return r;
}
inline D2D1_POINT_2F Point(float x, float y) {
   D2D1_POINT_2F p;
   p.x = x;
   p.y = y;
   return p;
}
// The spelling the painters reach for most (the same value, the other name).
inline D2D1_POINT_2F Point2F(float x, float y) { return Point(x, y); }
inline D2D1_RECT_F   Rect(float left, float top, float right, float bottom) {
   return RectF(left, top, right, bottom);
}
inline D2D1_SIZE_U SizeU(uint32_t w, uint32_t h) {
   D2D1_SIZE_U s;
   s.width  = w;
   s.height = h;
   return s;
}
inline D2D1_SIZE_F SizeF(float w, float h) {
   D2D1_SIZE_F s;
   s.width  = w;
   s.height = h;
   return s;
}
} // namespace D2D1

// ---------------------------------------------------------------- the flags
enum D2D1_ANTIALIAS_MODE {
   D2D1_ANTIALIAS_MODE_INHERITED = 0,
   D2D1_ANTIALIAS_MODE_ALIASED   = 1
};
enum D2D1_DRAW_TEXT_OPTIONS {
   D2D1_DRAW_TEXT_OPTIONS_NONE = 0,
   D2D1_DRAW_TEXT_OPTIONS_CLIP = 0x00000004
};
enum D2D1_TEXT_ANTIALIAS_MODE {
   D2D1_TEXT_ANTIALIAS_MODE_DEFAULT    = 0,
   D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE  = 1,
   D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE  = 2,
   D2D1_TEXT_ANTIALIAS_MODE_ALIASED    = 3
};

enum DWRITE_FONT_WEIGHT {
   DWRITE_FONT_WEIGHT_NORMAL    = 400,
   DWRITE_FONT_WEIGHT_SEMI_BOLD = 600,
   DWRITE_FONT_WEIGHT_DEMI_BOLD = DWRITE_FONT_WEIGHT_SEMI_BOLD,
   DWRITE_FONT_WEIGHT_BOLD      = 700
};
enum DWRITE_FONT_STYLE { DWRITE_FONT_STYLE_NORMAL = 0, DWRITE_FONT_STYLE_ITALIC = 2 };
enum DWRITE_FONT_STRETCH { DWRITE_FONT_STRETCH_NORMAL = 0 };
enum DWRITE_TEXT_ALIGNMENT {
   DWRITE_TEXT_ALIGNMENT_LEADING = 0,
   DWRITE_TEXT_ALIGNMENT_TRAILING = 1,
   DWRITE_TEXT_ALIGNMENT_CENTER  = 2,
   DWRITE_TEXT_ALIGNMENT_NEAR    = DWRITE_TEXT_ALIGNMENT_LEADING,
   DWRITE_TEXT_ALIGNMENT_FAR     = DWRITE_TEXT_ALIGNMENT_TRAILING
};
enum DWRITE_PARAGRAPH_ALIGNMENT {
   DWRITE_PARAGRAPH_ALIGNMENT_NEAR   = 0,
   DWRITE_PARAGRAPH_ALIGNMENT_CENTER = 1,
   DWRITE_PARAGRAPH_ALIGNMENT_FAR    = 2
};
enum DWRITE_WORD_WRAPPING {
   DWRITE_WORD_WRAPPING_WRAP            = 0,
   DWRITE_WORD_WRAPPING_NO_WRAP         = 1,
   DWRITE_WORD_WRAPPING_EMERGENCY_BREAK = 2
};
enum DWRITE_TRIMMING_GRANULARITY {
   DWRITE_TRIMMING_GRANULARITY_NONE     = 0,
   DWRITE_TRIMMING_GRANULARITY_CHARACTER = 1,
   DWRITE_TRIMMING_GRANULARITY_WORD     = 2
};
enum DWRITE_FACTORY_TYPE { DWRITE_FACTORY_TYPE_SHARED = 0, DWRITE_FACTORY_TYPE_ISOLATED = 1 };

struct DWRITE_TRIMMING {
   DWRITE_TRIMMING_GRANULARITY granularity    = DWRITE_TRIMMING_GRANULARITY_NONE;
   uint32_t                    delimiter      = 0;
   uint32_t                    delimiterCount = 0;
};

// ---------------------------------------------------------------- the device
class CanvasBrush;
class CanvasTextFormat;
class CanvasTarget;
class CanvasTextFactory;
class CanvasFactory;

// The names the gui code uses. `ID2D1RenderTarget` and `ID2D1HwndRenderTarget` name one
// and the same class here: the window hands its target around, and nothing reads the
// difference between the two interfaces.

// A solid colour, cached per colour value by the window (Gui::_brushes) exactly like on
// Windows. CoreGraphics needs no brush object, so this only carries the colour.
class CanvasBrush {
public:
   D2D1_COLOR_F color;
   float        opacity = 1.0f;

   void               SetOpacity(float o) { opacity = o; }
   void               SetColor(const D2D1_COLOR_F &c) { color = c; }
   const D2D1_COLOR_F &GetColor() const { return color; }
   // The window releases a brush when a colour scheme goes away; nothing else holds one.
   void Release();
};

// One set of font choices: the family, the size, the weight and how a label sits in its
// box. The painters only ever read the size back (Gui::text grows a box that is too short).
class CanvasTextFormat {
public:
   void SetTextAlignment(int alignment) { text_align_ = alignment; }
   void SetParagraphAlignment(int alignment) { para_align_ = alignment; }
   void SetWordWrapping(int wrapping) { no_wrap_ = wrapping != DWRITE_WORD_WRAPPING_WRAP; }
   void SetTrimming(const DWRITE_TRIMMING *trim, const void *symmetric_others) {
      (void)symmetric_others;
      if (trim)
         trimming_ = *trim;
   }
   void SetFontFeatures(const char *) {}

   float GetFontSize() const { return size_; }
   int   GetTextAlignment() const { return text_align_; }
   int   GetParagraphAlignment() const { return para_align_; }
   int   GetWeight() const { return weight_; }
   bool  GetNoWrap() const { return no_wrap_; }
   const std::wstring &Family() const { return family_; }

   void Release();

   // built by CanvasTextFactory::CreateTextFormat
   CanvasTextFormat(std::wstring family, float size, int weight, int style, int stretch)
       : family_(std::move(family)), size_(size), weight_(weight), style_(style), stretch_(stretch) {}

private:
   std::wstring family_;
   float        size_    = 12.0f;
   int          weight_  = DWRITE_FONT_WEIGHT_NORMAL;
   int          style_   = DWRITE_FONT_STYLE_NORMAL;
   int          stretch_ = DWRITE_FONT_STRETCH_NORMAL;
   int          text_align_ = DWRITE_TEXT_ALIGNMENT_LEADING;
   int          para_align_ = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
   bool         no_wrap_    = true;
   DWRITE_TRIMMING trimming_;
};

// The device a frame is painted into. The window (src/gui/gui_cocoa.mm) hands over the
// CGContext of the view for the duration of one -[drawRect:] and calls BeginDraw / EndDraw
// around it, the same order the Direct2D code uses around an hwnd target.
class CanvasTarget {
public:
   // ---- the calls of the painters -------------------------------------------
   HRESULT CreateSolidColorBrush(const D2D1_COLOR_F &color, CanvasBrush **out);
   void    FillRectangle(const D2D1_RECT_F &r, const CanvasBrush *brush);
   void    DrawRectangle(const D2D1_RECT_F &r, const CanvasBrush *brush, float width = 1.0f, void *style = nullptr);
   void    DrawLine(D2D1_POINT_2F a, D2D1_POINT_2F b, const CanvasBrush *ink, float width = 1.0f,
                    void *style = nullptr);
   void    DrawText(const WCHAR *text, uint32_t count, const CanvasTextFormat *fmt, const D2D1_RECT_F &rect,
                    const CanvasBrush *brush, int options = D2D1_DRAW_TEXT_OPTIONS_NONE);
   void    PushAxisAlignedClip(const D2D1_RECT_F &rect, int antialias = D2D1_ANTIALIAS_MODE_INHERITED);
   void    PopAxisAlignedClip();

   void    BeginDraw();
   HRESULT EndDraw();

   void         SetDpi(float dpi_x, float dpi_y);
   float        GetDpiX() const { return dpi_x_; }
   void         SetTextAntialiasMode(int mode) { text_antialias_ = mode; }
   D2D1_SIZE_U  GetPixelSize() const;
   HRESULT      Resize(const D2D1_SIZE_U &px);
   void         Release();

   // ---- the platform's side -------------------------------------------------
   // The CGContext of the view being drawn, and its size in device pixels. The logical
   // size follows from the dpi, the way a D2D target maps its own units.
   void attachContext(void *cg_context, uint32_t px_w, uint32_t px_h);
   bool hasContext() const { return ctx_ != nullptr; }
   double scale() const { return dpi_x_ > 0.0 ? dpi_x_ / 96.0 : 1.0; }

   static CanvasTarget *create(uint32_t px_w, uint32_t px_h, double dpi);

private:
   void *ctx_       = nullptr; // the view's CGContext, kept for the length of a frame
   uint32_t px_w_   = 0;
   uint32_t px_h_   = 0;
   float  dpi_x_    = 96.0f;
   float  dpi_y_    = 96.0f;
   int    text_antialias_ = D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE;
   int    depth_    = 0; // PushAxisAlignedClip / PopAxisAlignedClip must stay balanced
};

// The two factories, so the window code that builds fonts looks the same on both systems.
class CanvasTextFactory {
public:
   HRESULT CreateTextFormat(const WCHAR *family, const void *locale, int weight, int style, int stretch,
                            float font_size, const WCHAR *locale_name, CanvasTextFormat **out);
   void    Release();
};

// Kept for symmetry with the Windows code, which holds an ID2D1Factory. Nothing is asked
// of it: the target is built directly (CanvasTarget::create).
class CanvasFactory {
public:
   void Release();
};

// The names gui.h and the painters use. Nothing in the gui has to know which device it is
// handed, and that is the whole point of this header.
typedef CanvasBrush       ID2D1SolidColorBrush;
typedef CanvasTarget      ID2D1RenderTarget;
typedef CanvasTarget      ID2D1HwndRenderTarget;
typedef CanvasTextFormat  IDWriteTextFormat;
typedef CanvasTextFactory IDWriteFactory;
typedef CanvasFactory     ID2D1Factory;

