// CoreGraphics / AppKit answers for the Direct2D calls of this window. See the header for
// what is covered and what deliberately is not.
//
// A frame runs like this: the view hands its CGContext over (attachContext), the window
// calls BeginDraw, the painters fill and frame boxes and set labels, EndDraw closes the
// frame. The view is flipped, so the origin is the top left and the y axis goes down -
// which is the coordinate system the painters already work in.
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

#include <map>
#include <string>

#include "port/apple/d2d_canvas.h"

namespace {

// The wide characters of this project are UTF-32; NSString speaks UTF-16. Every name the
// window shows lives in the BMP, so the pair step is there for correctness, not because a
// label needs it today.
NSString *ezString(const WCHAR *text, uint32_t count) {
   if (!text || !count)
      return @"";
   std::u16string utf16;
   utf16.reserve(count);
   for (uint32_t i = 0; i < count; ++i) {
      const uint32_t ch = uint32_t(text[i]);
      if (ch < 0x10000) {
         utf16.push_back(char16_t(ch));
      } else {
         const uint32_t v = ch - 0x10000;
         utf16.push_back(char16_t(0xD800 + (v >> 10)));
         utf16.push_back(char16_t(0xDC00 + (v & 0x3FF)));
      }
   }
   return [NSString stringWithCharacters:reinterpret_cast<const unichar *>(utf16.data())
                                  length:(NSUInteger)utf16.size()];
}

// The two families this window asks for: the interface font (which on a Mac reaches the
// Japanese glyphs by fallback) and a monospaced one for the numbers.
bool wantsMono(const std::wstring &family) {
   return family.find(L"Consolas") != std::wstring::npos || family.find(L"Mono") != std::wstring::npos;
}

NSFont *ezFont(const CanvasTextFormat *fmt) {
   static std::map<uint64_t, NSFont *> cache;

   const float size   = fmt ? fmt->GetFontSize() : 12.0f;
   const int   weight = fmt ? fmt->GetWeight() : DWRITE_FONT_WEIGHT_NORMAL;
   const bool  mono   = fmt ? wantsMono(fmt->Family()) : false;

   const uint64_t key = (uint64_t(uint32_t(size * 16.0f)) << 8) | uint64_t(weight & 0x7F) |
                        (mono ? uint64_t(1) << 40 : 0);
   auto           it  = cache.find(key);
   if (it != cache.end())
      return it->second;

   NSFontWeight ns_weight = NSFontWeightRegular;
   if (weight >= DWRITE_FONT_WEIGHT_BOLD)
      ns_weight = NSFontWeightBold;
   else if (weight >= DWRITE_FONT_WEIGHT_SEMI_BOLD)
      ns_weight = NSFontWeightSemibold;

   NSFont *font = mono ? [NSFont monospacedSystemFontOfSize:size weight:ns_weight]
                       : [NSFont systemFontOfSize:size weight:ns_weight];
   if (!font)
      font = [NSFont systemFontOfSize:size];
   if (font)
      cache[key] = [font retain]; // kept for the life of the process: a dozen entries at most
   return font;
}

NSColor *ezColor(const CanvasBrush *brush) {
   if (!brush)
      return [NSColor blackColor];
   float a = brush->color.a * brush->opacity;
   if (a < 0.0f)
      a = 0.0f;
   if (a > 1.0f)
      a = 1.0f;
   return [NSColor colorWithSRGBRed:brush->color.r green:brush->color.g blue:brush->color.b alpha:a];
}

CGRect ezRect(const D2D1_RECT_F &r) {
   const float w = r.right - r.left;
   const float h = r.bottom - r.top;
   return CGRectMake(CGFloat(r.left), CGFloat(r.top), CGFloat(w < 0.0f ? 0.0f : w),
                     CGFloat(h < 0.0f ? 0.0f : h));
}

} // namespace

// ---------------------------------------------------------------- brush / format
void CanvasBrush::Release() { delete this; }

void CanvasTextFormat::Release() { delete this; }

void CanvasFactory::Release() { delete this; }

void CanvasTextFactory::Release() { delete this; }

HRESULT CanvasTextFactory::CreateTextFormat(const WCHAR *family, const void *locale, int weight, int style,
                                            int stretch, float font_size, const WCHAR *locale_name,
                                            CanvasTextFormat **out) {
   (void)locale;
   (void)locale_name;
   if (!out)
      return E_INVALIDARG;
   *out = new CanvasTextFormat(family ? std::wstring(family) : std::wstring(), font_size, weight, style,
                               stretch);
   return *out ? S_OK : E_FAIL;
}


// ---------------------------------------------------------------- the target
CanvasTarget *CanvasTarget::create(uint32_t px_w, uint32_t px_h, double dpi) {
   CanvasTarget *t = new CanvasTarget();
   t->px_w_        = px_w;
   t->px_h_        = px_h;
   t->dpi_x_       = float(dpi > 0.0 ? dpi : 96.0);
   t->dpi_y_       = t->dpi_x_;
   return t;
}

void CanvasTarget::attachContext(void *cg_context, uint32_t px_w, uint32_t px_h) {
   ctx_  = cg_context;
   px_w_ = px_w;
   px_h_ = px_h;
}

HRESULT CanvasTarget::CreateSolidColorBrush(const D2D1_COLOR_F &color, CanvasBrush **out) {
   if (!out)
      return E_INVALIDARG;
   CanvasBrush *b = new CanvasBrush();
   b->color       = color;
   *out           = b;
   return S_OK;
}

D2D1_SIZE_U CanvasTarget::GetPixelSize() const {
   D2D1_SIZE_U s;
   s.width  = px_w_;
   s.height = px_h_;
   return s;
}

HRESULT CanvasTarget::Resize(const D2D1_SIZE_U &px) {
   px_w_ = px.width;
   px_h_ = px.height;
   return S_OK;
}

void CanvasTarget::SetDpi(float dpi_x, float dpi_y) {
   if (dpi_x > 0.0f)
      dpi_x_ = dpi_x;
   if (dpi_y > 0.0f)
      dpi_y_ = dpi_y;
}

void CanvasTarget::Release() {
   ctx_ = nullptr;
   delete this;
}

void CanvasTarget::BeginDraw() {
   if (!ctx_)
      return;
   CGContextRef ctx = static_cast<CGContextRef>(ctx_);
   CGContextSaveGState(ctx);

   // The painters work in the window's logical units; the target turns those into the
   // points of the view, the way SetDpi does for a Direct2D target.
   const double s = scale();
   if (s != 1.0)
      CGContextScaleCTM(ctx, CGFloat(s), CGFloat(s));

   CGContextSetShouldAntialias(ctx, true);
   CGContextSetAllowsFontSmoothing(ctx, true);
   CGContextSetShouldSmoothFonts(ctx, true);
   // No subpixel positioning: the piano roll and the grid lines want their edges to land
   // on whole pixels, which is what the aliased clips of the Windows build already give.
   CGContextSetShouldSubpixelPositionFonts(ctx, false);
   CGContextSetShouldSubpixelQuantizeFonts(ctx, false);
   depth_ = 0;
}

HRESULT CanvasTarget::EndDraw() {
   if (!ctx_)
      return E_FAIL;
   CGContextRef ctx = static_cast<CGContextRef>(ctx_);
   while (depth_ > 0) { // an unbalanced clip would leave the state stack dirty
      CGContextRestoreGState(ctx);
      --depth_;
   }
   CGContextRestoreGState(ctx);
   return S_OK;
}

void CanvasTarget::PushAxisAlignedClip(const D2D1_RECT_F &rect, int antialias) {
   if (!ctx_)
      return;
   CGContextRef ctx = static_cast<CGContextRef>(ctx_);
   CGContextSaveGState(ctx);
   ++depth_;
   if (antialias == D2D1_ANTIALIAS_MODE_ALIASED)
      CGContextSetShouldAntialias(ctx, false);
   CGContextClipToRect(ctx, ezRect(rect));
}

void CanvasTarget::PopAxisAlignedClip() {
   if (!ctx_ || depth_ <= 0)
      return;
   CGContextRestoreGState(static_cast<CGContextRef>(ctx_));
   --depth_;
}

// ---------------------------------------------------------------- the shapes
void CanvasTarget::FillRectangle(const D2D1_RECT_F &r, const CanvasBrush *brush) {
   if (!ctx_ || !brush)
      return;
   const CGRect box = ezRect(r);
   if (box.size.width <= 0.0 || box.size.height <= 0.0)
      return;
   CGContextRef ctx = static_cast<CGContextRef>(ctx_);
   CGContextSetFillColorWithColor(ctx, ezColor(brush).CGColor);
   // whole pixels, like an aliased D2D target: a half pixel row would come out grey
   const CGRect whole = CGRectMake(floor(box.origin.x), floor(box.origin.y), ceil(box.size.width),
                                   ceil(box.size.height));
   CGContextFillRect(ctx, whole);
}

void CanvasTarget::DrawRectangle(const D2D1_RECT_F &r, const CanvasBrush *brush, float width, void *style) {
   (void)style;
   if (!ctx_ || !brush)
      return;
   const CGRect box = ezRect(r);
   if (box.size.width <= 0.0 || box.size.height <= 0.0)
      return;
   CGContextRef ctx = static_cast<CGContextRef>(ctx_);
   const CGFloat w  = CGFloat(width > 0.0f ? width : 1.0f);
   CGContextSetStrokeColorWithColor(ctx, ezColor(brush).CGColor);
   CGContextSetLineWidth(ctx, w);
   CGContextStrokeRect(ctx, CGRectInset(box, w * 0.5, w * 0.5));
}

void CanvasTarget::DrawLine(D2D1_POINT_2F a, D2D1_POINT_2F b, const CanvasBrush *ink, float width, void *style) {
   (void)style;
   if (!ctx_ || !ink)
      return;
   CGContextRef ctx = static_cast<CGContextRef>(ctx_);
   CGContextSetStrokeColorWithColor(ctx, ezColor(ink).CGColor);
   CGContextSetLineWidth(ctx, CGFloat(width > 0.0f ? width : 1.0f));
   // A hairline that stands on a whole pixel is drawn across two of them: nudge the width
   // of one by half a pixel, which is what keeps the grid of the roll readable.
   const CGFloat shift = (CGFloat(width) == 1.0) ? 0.5 : 0.0;
   CGContextMoveToPoint(ctx, CGFloat(a.x) + shift, CGFloat(a.y) + shift);
   CGContextAddLineToPoint(ctx, CGFloat(b.x) + shift, CGFloat(b.y) + shift);
   CGContextStrokePath(ctx);
}


// ---------------------------------------------------------------- the labels
// One line, cut off at the box - the way the Windows build draws it: the format is built
// with no wrapping, and Gui::fitText has already put the ellipsis in the string itself when
// a label is too long for its widget.
void CanvasTarget::DrawText(const WCHAR *text, uint32_t count, const CanvasTextFormat *fmt,
                            const D2D1_RECT_F &rect, const CanvasBrush *brush, int options) {
   if (!ctx_ || !fmt || !brush || !text || !count)
      return;
   const CGRect box = ezRect(rect);
   if (box.size.width <= 0.0 || box.size.height <= 0.0)
      return;

   NSString *s = ezString(text, count);
   if (![s length])
      return;

   NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
   ps.alignment = (fmt->GetTextAlignment() == DWRITE_TEXT_ALIGNMENT_CENTER)
                    ? NSTextAlignmentCenter
                    : (fmt->GetTextAlignment() == DWRITE_TEXT_ALIGNMENT_TRAILING) ? NSTextAlignmentRight
                                                                                 : NSTextAlignmentLeft;
   ps.lineBreakMode = NSLineBreakByClipping;

   NSDictionary *attrs = @{
      NSFontAttributeName : ezFont(fmt),
      NSForegroundColorAttributeName : ezColor(brush),
      NSParagraphStyleAttributeName : ps,
   };
   [ps release];

   const CGSize need = [s sizeWithAttributes:attrs];

   CGFloat x = box.origin.x;
   if (fmt->GetTextAlignment() == DWRITE_TEXT_ALIGNMENT_CENTER)
      x += (box.size.width - need.width) * 0.5;
   else if (fmt->GetTextAlignment() == DWRITE_TEXT_ALIGNMENT_TRAILING)
      x += box.size.width - need.width;

   CGFloat y = box.origin.y;
   if (fmt->GetParagraphAlignment() == DWRITE_PARAGRAPH_ALIGNMENT_CENTER)
      y += (box.size.height - need.height) * 0.5;
   else if (fmt->GetParagraphAlignment() == DWRITE_PARAGRAPH_ALIGNMENT_FAR)
      y += box.size.height - need.height;

   CGContextRef ctx = static_cast<CGContextRef>(ctx_);
   CGContextSaveGState(ctx);
   ++depth_;
   if (options & D2D1_DRAW_TEXT_OPTIONS_CLIP)
      CGContextClipToRect(ctx, box);
   [s drawAtPoint:CGPointMake(x, y) withAttributes:attrs];
   CGContextRestoreGState(ctx);
   --depth_;
}
