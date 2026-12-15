// Direct2D painting of the four panes: toolbar, library tree, viewer, arrange.
#include "gui/gui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

#include "core/tree.h"
#include "plugin/plugin.h"

namespace tmv {
namespace {

float estimateTextWidth(const std::wstring &s, float px) {
   float wide = 0.0f;
   for (wchar_t ch : s)
      wide += (ch > 0x2E80) ? px * 1.0f : px * 0.56f;
   return wide;
}

// What kind of row a directory is, in one short word, at the right end of the row. A
// section - a folder that carries the library's `header` file only - needs no word there:
// the row reads as itself (no triangle to open, no count of its own), and the word only got
// in the way of the pattern count of the folders (0.15.0).
std::wstring entryTagOf(const TNode &n) {
   (void)n;
   return std::wstring();
}

std::wstring fitText(const std::wstring &s, float max_w, float px) {
   if (estimateTextWidth(s, px) <= max_w)
      return s;
   std::wstring out;
   float        w = 0.0f;
   for (wchar_t ch : s) {
      const float cw = (ch > 0x2E80) ? px : px * 0.56f;
      if (w + cw > max_w - px * 0.7f)
         break;
      w += cw;
      out.push_back(ch);
   }
   while (!out.empty() && out.back() == L' ')
      out.pop_back();
   out += L"...";
   return out;
}

std::wstring fmt1(double v) {
   wchar_t buf[64];
   ezSwprintf(buf, 64, L"%.1f", v);
   return buf;
}

// A path is read from its end - the folder name at the right is what tells two
// similar paths apart - so a long one is cut at the front instead of the back.
std::wstring fitPathTail(const std::wstring &s, float max_w, float px) {
   if (estimateTextWidth(s, px) <= max_w)
      return s;
   const float dots = px * 1.4f; // "..."
   size_t      head = 0;
   float       w    = dots;
   for (size_t i = s.size(); i > 0; --i) {
      const wchar_t ch = s[i - 1];
      const float   cw = (ch > 0x2E80) ? px : px * 0.56f;
      if (w + cw > max_w)
         break;
      w += cw;
      head = i - 1;
   }
   if (head == 0)
      return s;
   return L"..." + s.substr(head);
}

const char *keyName(int key) {
   static const char *names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
   static char        buf[16];
   std::snprintf(buf, sizeof(buf), "%s%d", names[key % 12], key / 12 - 1);
   return buf;
}

} // namespace

// ------------------------------------------------------------------ widgets
// A triangle inside a box: the ▶ of a play button, the ▼ of a ruler mark, the ▸ of a tree
// branch. `scale` says how much of the box the mark itself takes, because the same 10 x 23
// point box carries a speck of a mark and a plainly visible one alike (0.16.2: the ARRANGE
// cursor's ▼ is drawn larger, so a seat can find its bar without hunting for it). `ink`
// overrides the colour the filled / unfilled choice would pick.
void Gui::drawTriangle(ID2D1RenderTarget *rt, const Rect &r, bool filled, bool right, float scale,
                       ID2D1SolidColorBrush *ink) {
   ID2D1SolidColorBrush *b = ink ? ink : (filled ? _c_accent : _c_dim);
   if (!b)
      return;

   const float cx = r.x + r.w * 0.5f;
   const float cy = r.y + r.h * 0.5f;
   const float s  = std::min(r.w, r.h) * std::max(0.05f, scale);

   D2D1_POINT_2F p0, p1, p2;
   if (right) {
      p0 = D2D1::Point2F(cx - s * 0.7f, cy - s);
      p1 = D2D1::Point2F(cx + s, cy);
      p2 = D2D1::Point2F(cx - s * 0.7f, cy + s);
   } else {
      p0 = D2D1::Point2F(cx - s, cy - s * 0.7f);
      p1 = D2D1::Point2F(cx + s, cy - s * 0.7f);
      p2 = D2D1::Point2F(cx, cy + s);
   }

   if (filled) {
      // A plain Direct2D 1.0 render target has no FillTriangle, so the icon is
      // painted with an even-odd scan line pass - no geometry objects needed.
      const D2D1_POINT_2F pts[3] = {p0, p1, p2};
      float               top    = pts[0].y;
      float               bot    = pts[0].y;
      for (int i = 1; i < 3; ++i) {
         top = std::min(top, pts[i].y);
         bot = std::max(bot, pts[i].y);
      }
      for (float y = std::floor(top) + 0.5f; y < bot; y += 1.0f) {
         float xs[3];
         int   n = 0;
         for (int i = 0; i < 3; ++i) {
            const D2D1_POINT_2F &a = pts[i];
            const D2D1_POINT_2F &c = pts[(i + 1) % 3];
            if ((a.y <= y && c.y > y) || (c.y <= y && a.y > y)) {
               const double t = double(y - a.y) / double(c.y - a.y);
               xs[n++]        = a.x + float(t) * (c.x - a.x);
            }
         }
         if (n != 2)
            continue;
         const float lo = std::min(xs[0], xs[1]);
         const float hi = std::max(xs[0], xs[1]);
         if (hi - lo < 0.5f)
            continue;
         fillRect(rt, Rect{lo, y, hi - lo, 1.0f}, b);
      }
      return;
   }
   rt->DrawLine(p0, p1, b, 1.4f);
   rt->DrawLine(p1, p2, b, 1.4f);
   rt->DrawLine(p2, p0, b, 1.4f);
}

// A button says three things at once: can it be pressed at all, is it switched on,
// and is the pointer above it. Before the colours were a setting, "cannot be pressed"
// was only a slightly darker rectangle - easy to mistake for a button that does
// nothing when clicked. It now reads differently on purpose: a pressable button is a
// filled, outlined shape with bright text, a switched on one carries the accent
// colour in its outline and its caption, and one that cannot be pressed is sunken into
// the background with dimmed text and no outline at all.
void Gui::drawButton(ID2D1RenderTarget *rt, const Rect &r, const std::wstring &label, bool active, bool enabled,
                     uint32_t tint) {
   if (!rt)
      return;
   if (!enabled) {
      // sunk into the surface it sits on, no edge: there is nothing to press here
      fillRect(rt, r, brushFor(rt, themeShiftLightness(_theme[TH_HEAD], 0.04)));
      frameRect(rt, r, brushFor(rt, themeShiftLightness(_theme[TH_HEAD], -0.12)), 1.0f);
      if (_f_bold)
         text(rt, label, _f_bold, Rect{r.x + 4, r.y + 2, r.w - 8, r.h - 4},
              brushFor(rt, themeShiftLightness(_theme[TH_DIM], -0.35)));
      return;
   }

   // A tinted button is the one that is kept lit out of the ordinary: its own colour carries
   // the meaning (the DRAG handle is red, so it cannot be mistaken for the EXPORT button that
   // sits next to it), and the colour is a slot of the scheme - the "colours..." editor has it
   // in its list, so a user may set it to another warm colour or to the plain accent.
   if (tint) {
      fillRect(rt, r, brushFor(rt, themeShiftLightness(tint, -0.55)));
      frameRect(rt, r, brushFor(rt, tint), 2.0f);
      if (_f_bold)
         text(rt, label, _f_bold, Rect{r.x + 4, r.y + 2, r.w - 8, r.h - 4},
              brushFor(rt, themeShiftLightness(tint, 0.45)));
      return;
   }

   ID2D1SolidColorBrush *bg = brushFor(rt, active ? _theme[TH_BTN_ON] : _theme[TH_BTN]);
   ID2D1SolidColorBrush *bd = brushFor(rt, active ? _theme[TH_ACCENT] : _theme[TH_BTN_EDGE]);
   fillRect(rt, r, bg);
   frameRect(rt, r, bd, active ? 2.0f : 1.0f);
   if (_f_bold)
      text(rt, label, _f_bold, Rect{r.x + 4, r.y + 2, r.w - 8, r.h - 4},
           active ? brushFor(rt, _theme[TH_ACCENT]) : _c_text);
}

// The rotary controls of the window: the output gain of the built-in synth (in the
// toolbar and in the SYNTH pop-up) and the velocity ratio of the item the VIEWER is
// editing. The pointer turns from a little past the lower left to a little past the
// lower right, and the arc that has been travelled is drawn in the accent colour.
void Gui::drawKnob(ID2D1RenderTarget *rt, const Rect &r, double value, double lo, double hi, bool enabled) {
   if (!rt || hi <= lo)
      return;
   const double t = std::max(0.0, std::min(1.0, (value - lo) / (hi - lo)));
   const float  cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
   const float  rad = std::max(4.0f, std::min(r.w, r.h) * 0.5f - 1.0f);

   ID2D1SolidColorBrush *body = brushFor(rt, enabled ? _theme[TH_BTN] : themeShiftLightness(_theme[TH_HEAD], 0.02));
   ID2D1SolidColorBrush *edge = brushFor(rt, enabled ? _theme[TH_BTN_EDGE] : themeShiftLightness(_theme[TH_HEAD], -0.1));
   ID2D1SolidColorBrush *mark = brushFor(rt, enabled ? _theme[TH_ACCENT] : themeShiftLightness(_theme[TH_DIM], -0.3));

   // the body: a filled circle, built from scan lines (no geometry objects on a plain
   // Direct2D 1.0 target)
   for (float y = std::floor(cy - rad); y <= cy + rad; y += 1.0f) {
      const double dy  = double(y) - double(cy);
      const double rr  = rad * rad - dy * dy;
      if (rr <= 0.0)
         continue;
      const float half = float(std::sqrt(rr));
      fillRect(rt, Rect{cx - half, y, half * 2.0f, 1.0f}, body);
   }

   // the travelled part of the range: 240 degrees, from -120 to +120 degrees
   const double start = -120.0, sweep = 240.0;
   for (double deg = start; deg <= start + sweep; deg += 1.0) {
      const bool on = deg <= start + sweep * t;
      const double a = (deg - 90.0) * 3.14159265358979323846 / 180.0;
      const float  px = cx + float(std::cos(a)) * (rad + 2.0f);
      const float  py = cy + float(std::sin(a)) * (rad + 2.0f);
      fillRect(rt, Rect{px - 0.7f, py - 0.7f, 1.6f, 1.6f}, on ? mark : edge);
   }

   // the pointer of the knob itself
   const double pa = (start + sweep * t - 90.0) * 3.14159265358979323846 / 180.0;
   for (float k = 0.0f; k < rad; k += 1.0f) {
      const float px = cx + float(std::cos(pa)) * k;
      const float py = cy + float(std::sin(pa)) * k;
      fillRect(rt, Rect{px - 0.7f, py - 0.7f, 1.6f, 1.6f}, mark);
   }
}

// ------------------------------------------------------------------ toolbar
void Gui::paintToolbar(ID2D1RenderTarget *rt) {
   const Rect area = _rc_toolbar;
   fillRect(rt, area, _c_head);

   // ---- the title line: which tool this window is --------------------------
   // A plug-in lives inside a host's FX list, where nothing but this window says what
   // is open. The name goes at the very top left, the version at the right end of the
   // same line, and a hairline keeps them apart from the buttons below. Nothing here
   // answers to a click, so no element is registered.
   {
      const Rect t = toolTitleRect(area);
      text(rt, kToolNameWide, _f_title, t, _c_text);

      const std::wstring ver = std::wstring(L"version ") + kVersionWide;
      const float        vw  = estimateTextWidth(ver, 11.0f);
      text(rt, ver, _f_small, Rect{area.right() - kToolPad - vw - 2.0f, t.y + 4.0f, vw + 4.0f, t.h - 6},
           _c_dim);

      fillRect(rt, toolTitleRuleRect(area), brushFor(rt, themeShiftLightness(_theme[TH_HEAD], 0.12)));
   }

   const bool   playing    = _plugin->previewPlaying();
   const bool   has_clips  = !_plugin->state().arrangement.clips.empty();
   const bool   can_play   = _plugin->previewSource() != PreviewSource::None || has_clips;

   // The row is read as four groups, and the groups are drawn as blocks: a band a
   // shade lighter than the toolbar, a thin outline, and a clear gap with a separator
   // line between one group and the next. The gap is wider than the distance between
   // the buttons inside a group (14 against 6), which is what makes the grouping
   // visible without having to read a label to know why these buttons belong together.
   auto band = [&](const Rect &first, const Rect &last) {
      const Rect g = toolGroupRect(first, last);
      fillRect(rt, g, brushFor(rt, themeShiftLightness(_theme[TH_HEAD], 0.055)));
      frameRect(rt, g, brushFor(rt, themeShiftLightness(_theme[TH_HEAD], 0.13)), 1.0f);
   };
   band(playBtnRect(area), playBtnRect(area));         // transport (one button: play / stop)
   band(loopBtnRect(area), hostSyncBtnRect(area));     // how the arrangement behaves
   band(notesOutBtnRect(area), audioOutBtnRect(area));  // what is sent where
   band(dragBtnRect(area), copyBtnRect(area));          // the merged file, handed over
   band(undoBtnRect(area), redoBtnRect(area));          // the edits of the panes below
   band(settingsBtnRect(area), settingsBtnRect(area));  // the plug-in itself

   // ---- row 1: transport, the mix switches and the merged file ------------
   // One button, twice as wide as it was: the stop square next to it did the same thing
   // (pressing "play" while the preview runs takes it back), so it is gone and the room it
   // had went to the control that is actually pressed.
   const Rect play = playBtnRect(area);
   drawButton(rt, play, L"", playing, can_play || playing);
   if (playing)
      fillRect(rt, Rect{play.x + play.w * 0.5f - 6.0f, play.y + play.h * 0.5f - 6.0f, 12.0f, 12.0f}, _c_play);
   else
      drawTriangle(rt, play, true, true);
   _elems.push_back(Elem{EL_BTN_PLAY, play, -1, 0, 0.0});

   // group separator: transport | how the arrangement behaves
   fillRect(rt, toolSepRect(play), _c_line);

   // The snap grid left this row (0.15.2): the grid steers the drags of the ARRANGE view, so
   // the button now stands at the head of that pane's header, in front of the "bar 1" it
   // works with. What is left here is the rest of how the arrangement behaves.
   const Rect loopb = loopBtnRect(area);
   drawButton(rt, loopb, L"LOOP", _plugin->previewLoop());
   _elems.push_back(Elem{EL_BTN_LOOP, loopb, -1, 0, 0.0});

   // The third button of this group: HOST SYNC lets the DAW transport start, stop
   // and position the arrangement (see also the guidance line of row 4).
   const Rect hostb = hostSyncBtnRect(area);
   drawButton(rt, hostb, L"HOST SYNC", _plugin->followHost());
   _elems.push_back(Elem{EL_BTN_HOST, hostb, -1, 0, 0.0});

   // group separator: what is sent where
   fillRect(rt, toolSepRect(hostb), _c_line);

   const Rect outb = notesOutBtnRect(area);
   drawButton(rt, outb, L"NOTES OUT", _plugin->noteOutEnabled());
   _elems.push_back(Elem{EL_BTN_OUT, outb, -1, 0, 0.0});

   // The switch of the built-in drum synth: OFF leaves the audio-out port silent
   // while the preview keeps running, so only the note output reaches the DAW.
   const Rect audiob = audioOutBtnRect(area);
   drawButton(rt, audiob, L"AUDIO OUT", _plugin->audioOutEnabled());
   _elems.push_back(Elem{EL_BTN_AUDIO, audiob, -1, 0, 0.0});

   // group separator: the merged file leaves this window
   fillRect(rt, toolSepRect(audiob), _c_line);

   // DRAG is kept lit, in its own colour of the scheme: it is the handle the merged file is
   // carried out by, and a press-and-drag has to read as different from the two commands
   // beside it that fire on a single click (COPY puts the same file on the clipboard, EXPORT
   // writes it out and leaves it where it is).
   const Rect drag = dragBtnRect(area);
   drawButton(rt, drag, L"DRAG", true, has_clips, has_clips ? _theme[TH_DRAG] : 0u);
   _elems.push_back(Elem{EL_BTN_DRAG, drag, -1, 0, 0.0});

   // COPY is the twin of DRAG: the very same file, on the clipboard, for a host
   // that refuses a drag or a user who prefers Ctrl+V. It is an ordinary button - the
   // emphasis belongs to the one control whose gesture is not a click.
   const Rect copyb = copyBtnRect(area);
   drawButton(rt, copyb, L"COPY", false, has_clips);
   _elems.push_back(Elem{EL_BTN_COPY, copyb, -1, 0, 0.0});

   // The EXPORT button is gone (0.16.3): DRAG and COPY hand the very same merged file over,
   // and the folder it is written into is picked in SETTINGS - so the row no longer carries a
   // third way to do what the two beside it already do. The `E` key still writes the file out
   // for the hand that knows it.
   // ---- the undo / redo group ------------------------------------------
   // Both of them work on whatever the pointer was last in: the ARRANGE area or the note
   // editor of the VIEWER. A stack that is empty shows a sunken button, so the row itself
   // says how much is left to take back (and `Ctrl+Z` / `Ctrl+Y` do the same two things for a
   // host that lets this window keep the keyboard).
   fillRect(rt, toolSepRect(copyb), _c_line);
   const size_t undo_depth = _plugin->undoDepth();
   const size_t redo_depth = _plugin->redoDepth();
   const Rect   undob = undoBtnRect(area);
   const Rect   redob = redoBtnRect(area);
   drawButton(rt, undob, L"undo", _hover.kind == EL_BTN_UNDO, undo_depth > 0);
   drawButton(rt, redob, L"redo", _hover.kind == EL_BTN_REDO, redo_depth > 0);
   _elems.push_back(Elem{EL_BTN_UNDO, undob, -1, 0, double(undo_depth)});
   _elems.push_back(Elem{EL_BTN_REDO, redob, -1, 0, double(redo_depth)});

   // SETTINGS used to sit on the last row of the toolbar, below the status line - the
   // one place where nobody looks. It belongs with the buttons that are always needed,
   // so it closes row 1 behind its own separator. The MAP button that used to be on
   // that last row is gone: the LIBRARY pane has its own NOTE MAP tab, so the toolbar
   // button only repeated what the tab already did.
   fillRect(rt, toolSepRect(redob), _c_line);
   const Rect setb = settingsBtnRect(area);
   drawButton(rt, setb, L"SETTINGS", _settings_open);
   _elems.push_back(Elem{EL_BTN_SETTINGS, setb, -1, 0, 0.0});

   // ---- row 2: the preview tempo, the colours, the library folder ---------
   const double over  = _plugin->previewTempoOverride();
   const double tempo = _plugin->previewTempo();
   wchar_t      tb[48];
   ezSwprintf(tb, 48, L"%.1f", tempo);

   const Rect tdown = tempoDownRect(area);
   drawButton(rt, tdown, L"-", over > 0.0);
   _elems.push_back(Elem{EL_BTN_TEMPO_DOWN, tdown, -1, 0, 0.0});

   const Rect tval = tempoValueRect(area);
   if (_tempo_edit) {
      // direct text entry: the read-out is an edit field while this is active
      fillRect(rt, tval, brushFor(rt, 0x1B2735FF));
      frameRect(rt, tval, _c_play, 2.0f);
      if (_tempo_text.empty()) {
         // the value on screen is only a placeholder while the field is empty
         text(rt, std::wstring(tb) + (over > 0.0 ? L" bpm" : L" auto"), _f_small,
              Rect{tval.x + 3, tval.y + 3, tval.w - 6, tval.h - 5}, brushFor(rt, 0x6A7385FF));
         text(rt, L"|", _f_small, Rect{tval.x + 3, tval.y + 3, 12.0f, tval.h - 5}, _c_play);
      } else {
         text(rt, _tempo_text + L"|", _f_small, Rect{tval.x + 3, tval.y + 3, tval.w - 6, tval.h - 5},
              _c_play);
      }
   } else {
      fillRect(rt, tval, brushFor(rt, over > 0.0 ? 0x22303FFF : 0x242834FF));
      frameRect(rt, tval, over > 0.0 ? _c_accent : _c_line, 1.0f);
      text(rt, std::wstring(tb) + (over > 0.0 ? L" bpm" : L" auto"), _f_small,
           Rect{tval.x + 3, tval.y + 3, tval.w - 6, tval.h - 5}, over > 0.0 ? _c_accent : _c_dim);
   }
   _elems.push_back(Elem{EL_TEMPO_VALUE, tval, -1, 0, 0.0});

   const Rect tup = tempoUpRect(area);
   drawButton(rt, tup, L"+", over > 0.0);
   _elems.push_back(Elem{EL_BTN_TEMPO_UP, tup, -1, 0, 0.0});

   const Rect tauto = tempoAutoRect(area);
   drawButton(rt, tauto, L"AUTO", over <= 0.0);
   _elems.push_back(Elem{EL_BTN_TEMPO_AUTO, tauto, -1, 0, 0.0});

   const int colors = paletteCount();
   for (int i = 0; i < colors; ++i) {
      const Rect sw = colorSwatchRect(area, i);
      fillRect(rt, sw, brushFor(rt, paletteColor(i)));
      const bool current = _plugin->state().color_index == i;
      frameRect(rt, sw, current ? _c_text : brushFor(rt, 0x14161CFF), current ? 2.0f : 1.0f);
      _elems.push_back(Elem{EL_BTN_COLOR, Rect{sw.x - 1, sw.y - 1, sw.w + 2, sw.h + 2}, i, 0, 0.0});
   }

   // The built-in sound source: its output gain knob and the button that opens the
   // pop-up where the sound and the mapped keys are set. They sit as their own group
   // behind the clip colours, on the row that holds the other "how it sounds" controls.
   band(synthGainRect(area), synthBtnRect(area));
   // the separator of this group stands exactly as tall as its band (row 2 is the row whose
   // tallest element is the knob, not its buttons), so it stops short of the read-out line
   fillRect(rt, toolRow2SepRect(area), _c_line);
   {
      const SynthPatch &kit = _plugin->synthPatch();
      const Rect        kn  = synthGainRect(area);
      drawKnob(rt, kn, kit.gain, 0.0, 2.0, kit.gain > 0.0);
      wchar_t gv[32];
      ezSwprintf(gv, 32, L"%.0f%%", kit.gain * 100.0);
      text(rt, gv, _f_small, Rect{synthGainTextX(area), area.y + kToolRow2Y + 3.0f,
                                  synthGroupTextW(area), kToolRow2H - 5},
           kit.gain > 0.0 ? _c_accent : _c_dim);
      _elems.push_back(Elem{EL_SYN_GAIN, kn, -1, 0, kit.gain});
      _elems.push_back(Elem{EL_SYN_GAIN, Rect{synthGainTextX(area), area.y + kToolRow2Y,
                                              synthGroupTextW(area), kToolRow2H},
                            -1, 0, kit.gain});
   }
   {
      const Rect sb = synthBtnRect(area);
      drawButton(rt, sb, L"SYNTH", _syn_open);
      _elems.push_back(Elem{EL_BTN_SYNTH, sb, -1, 0, 0.0});
   }

   // ---- the `Global vel` knob of the window, at the right hand edge (0.16.1)
   // It is the ratio every note this plug-in sends out goes through - x100 % is what the
   // file holds, and the knob reaches from silence to four times as hard, exactly the range and
   // the gesture of the VIEWER's `Clip vel` dial under its roll. It belongs up here because it
   // belongs to no pane and no item: it is the window's answer for everything that
   // leaves, to the DAW, to the merged file, and to the built-in sound source. (The `pan` dial
   // that stood to its left until 0.16.4 is gone: what leaves carries no panning of its own.)
   {
      // the same band the groups of this row wear, measured from the knob itself: it
      // reaches 6 points above and below it, which is exactly where the row's own band
      // stops short of the read-out line under it
      const Rect gb = outKnobsBandRect(area);
      fillRect(rt, gb, brushFor(rt, themeShiftLightness(_theme[TH_HEAD], 0.055)));
      frameRect(rt, gb, brushFor(rt, themeShiftLightness(_theme[TH_HEAD], 0.13)), 1.0f);

      // the dial and its read-out: x100 % is what the files write, and that is where it starts
      const double vel = _plugin->midiVelRatio();
      wchar_t      vv[32];
      ezSwprintf(vv, 32, L"Global vel x%.0f%%", vel * 100.0);

      const Rect vk = outVelKnobRect(area);
      drawKnob(rt, vk, vel, kOutVelLo, kOutVelHi, true);
      text(rt, vv, _f_small, outVelTextRect(area),
           std::fabs(vel - kOutVelDefault) > 1e-6 ? _c_accent : _c_dim);
      _elems.push_back(Elem{EL_MIDI_VEL_KNOB, vk, -1, 0, vel});
      _elems.push_back(Elem{EL_MIDI_VEL_KNOB, outVelTextRect(area), -1, 0, vel});
   }

   // Row 2 keeps the tempo group, the colours and the synth; the folders are shown as
   // a read-out here and edited in the settings pop-up (SETTINGS, at the end of row 1).
   {
      const Rect ro = libraryReadoutRect(area);
      const std::wstring lib  = _plugin->rootFolder();
      const std::wstring out  = _plugin->exportFolder();
      std::wstring line;
      if (lib.empty())
         line += L"library: (not chosen yet)";
      else
         line += L"library: " + fitPathTail(lib, ro.w * 0.45f, 11.0f);
      line += L"    out: " + fitPathTail(out, ro.w * 0.45f, 11.0f);
      if (ro.w > 120.0f)
         text(rt, line, _f_small, ro, _c_dim);
   }

   // ---- row 3: the export destination (full path), the status, the transport
   // The read-out is grown to whatever width is available: being able to read the
   // whole path is the point of this line, so an ellipsis is the last resort.
   const TransportMirror  &tr = _plugin->transport();
   wchar_t                 tbuf[96];
   ezSwprintf(tbuf, 96, L"%.0f bpm  %d/%d  %s", tr.tempo.load(), tr.tsigNum(), tr.tsigDenom(),
                 tr.hostPlaying() ? L"host running" : L"internal clock");
   const std::wstring transport = tbuf;

   std::wstring src = _plugin->previewLabel();
   if (_plugin->previewSource() == PreviewSource::Arrangement)
      src = L"[arrange] " + src;
   else if (_plugin->previewSource() == PreviewSource::File)
      src = L"[file] " + src;

   const float        right_x    = area.right() - kToolPad;
   const float        read_y     = area.y + kToolRow3Y + 2.0f;
   const float        t_w        = estimateTextWidth(transport, 11.0f);
   const std::wstring src_fitted = fitText(src, area.w * 0.26f, 11.0f);
   const float        s_w        = estimateTextWidth(src_fitted, 11.0f);
   const float        far_x      = right_x - t_w - s_w - 30.0f; // where the right block begins

   // Clicking the read-out opens Explorer with that file selected, so the merged
   // MIDI can be picked up without guessing where the plug-in wrote it.
   const std::wstring last      = _plugin->lastExportPath();
   const std::wstring path_text = last.empty() ? (L"out: " + _plugin->exportFolder())
                                               : (L"\u2192 " + last); // the full path itself
   Rect  pathbox    = exportPathRect(area);
   const float need = estimateTextWidth(path_text, 11.0f) + 12.0f;
   const float avail = std::max(140.0f, far_x - pathbox.x - 14.0f);
   if (need > pathbox.w)
      pathbox.w = std::min(need, avail);
   fillRect(rt, pathbox, brushFor(rt, last.empty() ? 0x242834FF : 0x22303FFF));
   frameRect(rt, pathbox, last.empty() ? _c_line : _c_accent, 1.0f);
   text(rt, fitText(path_text, pathbox.w - 10.0f, 11.0f), _f_small,
        Rect{pathbox.x + 5, pathbox.y + 2, pathbox.w - 10, pathbox.h - 3},
        last.empty() ? _c_dim : _c_text);
   _elems.push_back(Elem{EL_BTN_EXPORT_PATH, pathbox, -1, 0, 0.0});

   text(rt, transport, _f_small, Rect{right_x - t_w, read_y, t_w + 4, kToolRow3H - 3}, _c_dim);
   text(rt, src_fitted, _f_small, Rect{far_x + 16.0f, read_y, s_w + 4, kToolRow3H - 3},
        playing ? _c_play : _c_text);

   // ---- the status line (a pinned one - an export path - does not expire) --
   wchar_t info_buf[192];
   info_buf[0] = 0;
   if (has_clips)
      ezSwprintf(info_buf, 192,
                    L"%d clips, %d selected - A place, G drag out, C copy, Del remove, "
                    L"Ctrl+Z / Ctrl+Y undo",
                    int(_plugin->state().arrangement.clips.size()),
                    _plugin->state().arrangement.selectedCount());
   else
      ezSwprintf(info_buf, 192, L"browse a folder then double click a .mid file to hear it - \"+ place\" puts it in the arrange area");

   const std::wstring info = _status.empty() ? std::wstring(info_buf[0] ? info_buf : L"") : _status;
   const float        info_x = pathbox.right() + 14.0f;
   const float        info_w = far_x - info_x;
   if (!info.empty() && info_w > 90.0f)
      text(rt, fitText(info, info_w, 11.0f), _f_small, Rect{info_x, read_y, info_w, kToolRow3H - 3},
           _status.empty() ? _c_dim : _c_text);

   // ---- row 4: the guidance line ------------------------------------------
   // The two buttons that used to sit here moved: SETTINGS closed row 1, and the MAP
   // button is gone because the LIBRARY pane has its own NOTE MAP tab. What is left on
   // this row is the line that explains the current state - and it now starts at the
   // very left of the toolbar, which is where the eye begins anyway.
   const NoteMap &map = _plugin->noteMap();
   std::wstring row4;
   if (_settings_open)
      row4 = L"settings: the library and export folders, the colour scheme - typed or picked, saved in the ini";
   else if (_syn_open)
      row4 = L"synth: " + _plugin->synthPatch().describe() + L"   - / + change a key's sound, none leaves it silent";
   else if (_tempo_edit)
      row4 = L"tempo: type a number, Enter takes it (0 = back to auto), Esc cancels";
   else if (_plugin->hasLoopRange()) {
      wchar_t lp[96];
      ezSwprintf(lp, 96, L"loop range on: beat %s .. %s - the play head wraps there",
                    fmt1(loopStart()).c_str(), fmt1(loopEnd()).c_str());
      row4 = lp;
   }
   else if (!map.empty())
      row4 = L"note map: " + map.describe(4) + L"   (the NOTE MAP tab of the LIBRARY pane edits it)";
   else if (_plugin->followHost())
      row4 = L"follows the DAW transport   COPY = the merged file on the clipboard   "
             L"DRAG = press and drag onto a DAW track";
   else
      row4 = L"HOST SYNC off: the arrangement only plays when play is pressed here";

   const float row4_x  = mapReadoutX(area);
   const float row4_w  = std::max(40.0f, area.right() - kToolPad - row4_x);
   text(rt, fitText(row4, row4_w, 11.0f), _f_small,
        Rect{row4_x, area.y + kToolRow4Y + 2.0f, row4_w, kToolRow4H - 3},
        _tempo_edit ? _c_play : (map.empty() ? _c_dim : _c_text));
}


// ------------------------------------------------------------------ library tree
void Gui::paintTree(ID2D1RenderTarget *rt) {
   const Rect area = _rc_tree;
   fillRect(rt, area, _c_panel);

   const float hh    = kHeaderH;
   const float row_h = kRowH;

   std::lock_guard<std::mutex> lk(_plugin->treeMutex());
   const TreeSnapshot         &tree = _plugin->tree();

   fillRect(rt, Rect{area.x, area.y, area.w, hh}, _c_head);
   // The header word says whose content the play button arms (0.15.2): lit in the scheme's
   // `play subject` colour while the library file is what ▶ takes, and pressing the word hands
   // the button to this pane (or back to the ARRANGE view, from its own header).
   const int   subject    = playSubject();
   const Rect  head_word  = paneHeadRect(area);
   text(rt, L"LIBRARY", _f_bold, head_word,
        subject == kHeadLibrary ? brushFor(rt, _theme[TH_SUBJECT]) : _c_text);
   _elems.push_back(Elem{EL_PANE_HEAD, head_word, kHeadLibrary, 0, 0.0});

   // The tab strip under the header: the tree, or the note map table. Both live in
   // this pane; clicking a tab is a click on a widget, no keyboard needed.
   const NoteMap &map = _plugin->noteMap();
   {
      const Rect tab_lib = treeTabRect(area, 0);
      const Rect tab_map = treeTabRect(area, 1);
      drawButton(rt, tab_lib, L"LIBRARY", !_map_tab);
      const std::wstring map_label =
          map.empty() ? std::wstring(L"NOTE MAP") : (L"NOTE MAP " + std::to_wstring(map.rules.size()));
      drawButton(rt, tab_map, map_label, _map_tab);
      _elems.push_back(Elem{EL_MAP_TAB, tab_lib, 0, 0, 0.0});
      _elems.push_back(Elem{EL_MAP_TAB, tab_map, 1, 0, 0.0});
   }

   if (_map_tab) {
      drawNoteMap(rt); // the same pane, the key mapping table instead of the tree
      return;
   }

   wchar_t cnt[64];
   // The LIBRARY header counts the patterns it can play. The sections are not played and
   // their word is not shown on their rows either (0.15.0), so the count line leaves them out
   // as well - what is in the library is the number of patterns.
   ezSwprintf(cnt, 64, L"%d midi", tree.midi_count);
   // The widths here are estimates, and an estimate that runs a hair short clips the tail
   // of a label against the pane edge - so every box carries its own slack, and the root
   // path gives up the room the counts need.
   const float cnt_w  = estimateTextWidth(cnt, 11.0f) * 1.15f + 14.0f;
   const float root_w = std::max(60.0f, area.w - 82.0f - cnt_w - 18.0f);
   text(rt, cnt, _f_small, Rect{area.right() - cnt_w, area.y + 5, cnt_w - 6, hh - 4}, _c_dim);

   const std::wstring root_label =
      tree.root.empty() ? std::wstring(L"(no folder set)") : fitText(tree.root, root_w, 11.0f);
   // the header word of this pane owns the first 78 points (it is clickable now), so the
   // root path starts behind it
   text(rt, root_label, _f_small, Rect{area.x + 82, area.y + 5, root_w, kHeaderH - 5}, _c_dim);

   // The filter line under the tab strip. When a word is in the box there is a small "x"
   // at its right end: clearing the filter by keyboard is out of reach for a host that
   // keeps the focus, so the box carries its own way back to the whole library.
   const float fh   = kFilterH;
   const Rect  fbox = treeFilterRect(area);
   fillRect(rt, fbox, brushFor(rt, _filter_active ? 0x1E222CFF : 0x242834FF));
   frameRect(rt, fbox, _filter_active ? _c_accent : _c_line, 1.0f);
   const Rect fx = treeFilterClearRect(area);
   if (_filter.empty()) {
      text(rt, L"filter / search...", _f_small, Rect{fbox.x + 6, fbox.y + 6, fbox.w - 12, fh - 8}, _c_dim);
   } else {
      // the typed word gives up the room the cross needs, so it never runs under it
      const float text_w = std::max(24.0f, fx.x - 8.0f - (fbox.x + 6.0f));
      text(rt, _filter + (_filter_active ? L"|" : L""), _f_norm, Rect{fbox.x + 6, fbox.y + 4, text_w, fh - 6},
           _c_text);
      drawButton(rt, fx, L"x", _hover.kind == EL_FILTER_CLEAR, true);
   }
   _elems.push_back(Elem{EL_FILTER, fbox, -1, 0, 0.0});
   if (!_filter.empty())
      _elems.push_back(Elem{EL_FILTER_CLEAR, fx, -1, 0, 0.0});

   // ---- the favourite filter -----------------------------------------
   // A star beside the box: pressed, the tree shows nothing but the patterns that carry a
   // star (and the folders that lead to one). The marks live in the settings ini, so the same
   // handful of patterns is starred in the next project of this user too.
   const Rect favf = libFavFilterRect(area);
   drawButton(rt, favf, L"\u2605", _fav_only, true);
   _elems.push_back(Elem{EL_LIB_FAV_FILTER, favf, -1, 0, 0.0});

   const float rows_top = treeRowsTop(area);
   const float rows_h   = std::max(0.0f, area.bottom() - rows_top - 4.0f);

   // Rows are rebuilt when the filter, the tree or an expansion changed. The
   // scroll position is kept: expanding a folder used to throw the whole view
   // back to the top, which is what the anchor row logic below avoids.
   // Marking a pattern as a favourite is deliberately not one of these triggers: the star of a
   // row is drawn from the store every frame, so the list does not have to be laid out again -
   // and under the favourite filter the list stays exactly as it was until that filter's own
   // star is pressed again.
   const bool filter_touched = _rows_filter != _filter || _rows_fav_only != _fav_only;
   if (_rows_dirty || filter_touched || _rows_tree_size != tree.nodes.size()) {
      const double old_top = _tree_scroll;
      int          old_row = -1;
      if (_keep_node >= 0) {
         for (size_t i = 0; i < _rows.size(); ++i)
            if (_rows[int(i)] == _keep_node) {
               old_row = int(i);
               break;
            }
      }
      const double keep_y = (old_row >= 0) ? double(old_row) * double(row_h) - old_top : -1.0;

      // Under the favourite filter the marked set that list was drawn from is kept: a pattern
      // starred or un-starred after that filter was pressed cannot appear or disappear from under
      // the pointer, whatever else made the rows be laid out again. The filter is applied when its
      // own star is pressed - and a new word in the box starts a filtered set of its own.
      if (_fav_only && !filter_touched && _rows_fav_only)
         _rows = flattenTree(tree, _filter, _fav_only, _rows_favs);
      else {
         _rows      = flattenTree(tree, _filter, _fav_only, _plugin->favourites());
         _rows_favs = _plugin->favourites();
      }
      _rows_filter    = _filter;
      _rows_fav_only  = _fav_only;
      _rows_tree_size = tree.nodes.size();
      _rows_dirty     = false;

      if (filter_touched) {
         _tree_scroll = 0.0; // a new filter starts at its own top
      } else if (keep_y >= 0.0) {
         int new_row = -1;
         for (size_t i = 0; i < _rows.size(); ++i)
            if (_rows[int(i)] == _keep_node) {
               new_row = int(i);
               break;
            }
         if (new_row >= 0)
            _tree_scroll = double(new_row) * double(row_h) - keep_y;
      }
      _keep_node = -1;
      if (_tree_scroll < 0.0)
         _tree_scroll = 0.0;
   }

   const int   total       = int(_rows.size());
   const double content    = double(total) * row_h;
   const double max_scroll = std::max(0.0, content - double(rows_h));
   _tree_scroll            = std::min(std::max(0.0, _tree_scroll), max_scroll);

   _selected_path = _plugin->state().selected_path;

   const int first = int(double(_tree_scroll) / row_h);
   const int last  = std::min(total, int((double(_tree_scroll) + rows_h) / row_h) + 2);

   for (int i = first; i < last; ++i) {
      const int    node = _rows[size_t(i)];
      const TNode &n    = tree.nodes[size_t(node)];
      const float  y    = rows_top + float(i) * row_h - float(_tree_scroll);
      const Rect   row{area.x + 3, y, area.w - 8, row_h - 1};

      const bool selected = n.isMidi() && (n.path == _selected_path);
      const bool hovered  = _hover.kind == EL_TREE_ROW && _hover.index == node;
      if (selected)
         fillRect(rt, row, brushFor(rt, 0x2E3F52FF));
      else if (hovered)
         fillRect(rt, row, brushFor(rt, 0x333A49FF));

      const float indent = treeRowIndent(area, n.depth);
      if (n.isFolder()) {
         const Rect tri{indent, y, kTreeMarkW - 2.0f, row_h - 1};
         drawTriangle(rt, tri, n.expanded, !n.expanded);
         _elems.push_back(Elem{EL_TREE_TOGGLE, tri, node, 0, 0.0});
      }
      // A section - the library's own announcement of a set of patterns - carries no mark of
      // its own at all (0.15.0): no triangle because there is nothing to open, and no square
      // in front of the name, which only pushed the name to the right. What it is stays
      // readable from the row being a leaf, and the row is still painted in the accent colour.

      // What the description of a row spells out and its label leaves room for: the time
      // signature ("...@STRAIGHT_4#4" -> 4/4) and the tempo ("...@_68_BPM"). The sort key in
      // front of the '@' only says where the row stands - it is never a detail. Folders and
      // .mid patterns follow the same naming rule, so both can carry these.
      std::wstring detail;
      if (!n.isSection()) {
         std::wstring upper_name;
         for (auto c : n.name)
            upper_name += wchar_t(std::towupper(c));
         const std::wstring tsig = (n.num > 0 && n.denom > 0)
                                      ? std::to_wstring(n.num) + L"/" + std::to_wstring(n.denom)
                                      : std::wstring();
         if (!tsig.empty() && upper_name.find(tsig) == std::wstring::npos)
            detail = tsig;
         if (n.bpm > 0.0 && upper_name.find(L"BPM") == std::wstring::npos)
            detail += (detail.empty() ? std::wstring() : L" ") + std::to_wstring(int(n.bpm)) + L" BPM";
      }
      // The widths here are estimates, and an estimate that runs a hair short clips the tail
      // of a label against the pane edge - so every box carries its own slack.
      const float detail_w = detail.empty() ? 0.0f : estimateTextWidth(detail, 11.0f) * 1.15f + 16.0f;
      const std::wstring tag = n.isDir() ? entryTagOf(n) : std::wstring();
      wchar_t nb[24];
      ezSwprintf(nb, 24, L"%d", n.midi_count);
      const std::wstring right_text = tag.empty() ? std::wstring(nb) : tag;
      const float        right_w    = estimateTextWidth(right_text, 11.0f) * 1.15f + 12.0f;

      // A section has nothing to open and carries no mark of its own, so the room a triangle
      // would take is not kept empty for it: the word starts at the indent, flush with the
      // left of its own level (0.15.2). Folders and patterns keep that room - a folder's
      // triangle and a pattern's name stand in it.
      const float text_x = treeRowTextX(area, n.depth, n.isSection());
      const float avail  = area.right() - text_x - right_w - 26.0f;
      ID2D1SolidColorBrush *brush = nullptr;
      if (n.isSection())
         brush = _c_accent; // the library announces a set here: the row is highlighted
      else if (n.isFolder())
         brush = n.depth == 0 ? _c_play : (n.midi_count == 0 ? _c_dim : _c_text);
      else
         brush = selected ? _c_accent : _c_text;
      text(rt, fitText(n.name, avail, 13.0f), _f_norm, Rect{text_x, y + 1, avail, row_h - 2}, brush);
      if (!detail.empty()) {
         const float name_w = std::min(estimateTextWidth(n.name, 13.0f) * 1.15f + 12.0f, avail);
         text(rt, detail, _f_small, Rect{text_x + name_w, y + 3, detail_w - 10.0f, row_h - 4}, _c_line);
      }

      if (n.isDir()) {
         if (!tag.empty()) {
            // a section holds no pattern of its own: the word takes the place of a count
            text(rt, tag, _f_small, Rect{area.right() - right_w, y + 4, right_w - 6, row_h - 4}, _c_accent);
         } else {
            // how many patterns are inside; the pale "0" is a branch that has none (yet)
            text(rt, nb, _f_small, Rect{area.right() - right_w, y + 4, right_w - 6, row_h - 4},
                 n.midi_count > 0 ? _c_dim : _c_line);
         }
      } else {
         // ---- the star of a pattern -------------------------------------
         // One click marks this .mid as a favourite (and takes the mark away again). A marked
         // row carries a filled star in amber, an unmarked one a hollow outline that brightens
         // under the pointer - the row itself keeps the width of its name.
         const Rect star = treeRowFavRect(area.right(), y, row_h);
         const bool fav  = _plugin->isFavourite(n.path);
         const bool hot  = _hover.kind == EL_TREE_FAV && _hover.index == node;
         text(rt, fav ? L"\u2605" : L"\u2606", _f_norm,
              Rect{star.x, y + (row_h - 15.0f) * 0.5f, star.w, 15.0f},
              fav ? brushFor(rt, 0xE5C07BFF) : (hot ? _c_accent : brushFor(rt, 0x5A6377FF)));
         _elems.push_back(Elem{EL_TREE_FAV, star, node, 0, fav ? 1.0 : 0.0});
      }

      _elems.push_back(Elem{EL_TREE_ROW, row, node, 0, 0.0});
   }

   if (total == 0) {
      const std::wstring msg = _plugin->scanRunning()
                                  ? std::wstring(L"scanning the library...")
                                  : (tree.root.empty()
                                        ? std::wstring(L"no folder: press BROWSE")
                                        : (_fav_only && _filter.empty()
                                               ? std::wstring(L"no starred pattern: press the star again, or star "
                                                              L"one in a row's menu")
                                               : (tree.error.empty() ? std::wstring(L"nothing matches the filter")
                                                                            : tree.error)));
      text(rt, msg, _f_norm, Rect{area.x + 10, rows_top + 6, area.w - 20, 20}, _c_dim);
   }

   if (max_scroll > 1.0) {
      const float bar_x = area.right() - 8.0f;
      const float track = rows_h;
      const float size  = std::max(20.0f, track * float(track) / float(content));
      const float pos   = float(_tree_scroll / max_scroll) * (track - size);
      fillRect(rt, Rect{bar_x, rows_top + pos, 4.0f, size}, brushFor(rt, 0x59627BFF));
      _elems.push_back(Elem{EL_TREE_SCROLL, Rect{bar_x - 3, rows_top, 10.0f, track}, -1, 0, max_scroll});
   }
}

// ------------------------------------------------------------------ note map
// The left pane in NOTE MAP mode: the key mapping table. Each rule says "the note
// written as this key has to sound as that key"; the preview, the notes handed to
// the host, EXPORT and DRAG all follow it.
void Gui::drawNoteMap(ID2D1RenderTarget *rt) {
   const Rect    area = _rc_tree;
   const NoteMap &map = _plugin->noteMap();

   // ---- the commands: one rule, clear the table, save it under a name ------
   const Rect add   = mapAddRect(area);
   const Rect clear = mapClearRect(area);
   const Rect save  = mapSaveRect(area);
   const Rect name  = mapNameRect(area);
   drawButton(rt, add, L"+ rule", false);
   drawButton(rt, clear, L"clear", false, !map.empty());
   drawButton(rt, save, L"save", false, true);
   _elems.push_back(Elem{EL_MAP_ADD, add, -1, 0, 0.0});
   _elems.push_back(Elem{EL_MAP_CLEAR, clear, -1, 0, 0.0});
   _elems.push_back(Elem{EL_MAP_SAVE, save, -1, 0, 0.0});

   // The preset name: what `save` writes the file as, and which preset row is the
   // one currently in use. Clicking it lets a new name be typed.
   const std::wstring stored = _plugin->mapPresetName();
   const std::wstring shown  = _map_name_edit
                                   ? (_map_name_text.empty() ? std::wstring(L"(type a name)")
                                                             : _map_name_text)
                                   : (stored.empty() ? std::wstring(L"(unnamed)") : stored);
   fillRect(rt, name, brushFor(rt, _map_name_edit ? 0x1B2735FF : 0x242834FF));
   frameRect(rt, name, _map_name_edit ? _c_play : _c_line, _map_name_edit ? 2.0f : 1.0f);
   text(rt, fitText(shown + (_map_name_edit ? L"|" : L""), name.w - 8.0f, 11.0f), _f_small,
        Rect{name.x + 4, name.y + 2, name.w - 8, name.h - 4},
        _map_name_edit ? _c_play : (stored.empty() ? _c_dim : _c_text));
   _elems.push_back(Elem{EL_MAP_NAME_FIELD, name, -1, 0, 0.0});

   const int rule_rows   = map.count();
   const int preset_rows = int(_map_presets.size());
   const float rows_top  = mapRowsTop(area);

   wchar_t head[128];
   ezSwprintf(head, 128, L"%d rule(s), %d on", rule_rows, map.enabledCount());
   // The caption has its own band between the buttons and the rows: it used to be painted
   // right where the "+ rule" row of buttons sits, which made it unreadable.
   const Rect caption = mapHeadRect(area);
   const Rect learn   = mapLearnRect(area);
   const bool learning = _map_listen;
   text(rt, head, _f_small, Rect{caption.x, caption.y + 1, caption.w - learn.w - 12.0f, caption.h - 2},
        learning ? _c_play : _c_dim);
   drawButton(rt, learn, learning ? L"listening" : L"learn", learning);
   _elems.push_back(Elem{EL_MAP_LEARN, learn, -1, 0, 0.0});
   if (learning) {
      // What the table is waiting for. A rule is only made once a key has been detected, so
      // while nothing has arrived yet the line says that the next key starts one; "multiple
      // learn" says how it ends.
      const wchar_t *want = (_map_learn_half != 0)
                                ? L"play the key it should sound as: it becomes the target"
                                : (_map_learn_row < 0
                                       ? (_map_multi ? L"multiple learn: play a key - it makes a new rule; press \"listening\" to stop"
                                                     : L"play a key on the pad or keyboard: it becomes the source of a new rule")
                                       : L"play a key on the pad or keyboard: it becomes the source");
      text(rt, want, _f_small, Rect{caption.x, area.bottom() - 16.0f, caption.w, 14}, _c_play);
   }

   // ---- one scroll for the whole column: rules first, presets underneath ---
   const float content = float(rule_rows) * kMapRowH + 22.0f
                         + float(preset_rows) * kMapPresetRowH + 8.0f;
   const float view_h  = std::max(0.0f, area.bottom() - rows_top - 20.0f);
   _map_max_scroll     = std::max(0.0, double(content) - double(view_h));
   _map_scroll         = std::max(0.0, std::min(_map_max_scroll, _map_scroll));
   const float dy      = -float(_map_scroll);

   if (rule_rows == 0) {
      text(rt, L"no mapping yet", _f_small, Rect{area.x + 8, rows_top + dy + 4, area.w - 20, 16}, _c_dim);
      text(rt, L"+ rule adds one; clicking a key lets it be typed in", _f_small,
           Rect{area.x + 8, rows_top + dy + 22, area.w - 20, 16}, _c_line);
   }

   for (int i = 0; i < rule_rows; ++i) {
      const Rect  base = mapRowRect(area, i);
      const Rect  row{base.x, base.y + dy, base.w, base.h};
      if (row.bottom() < rows_top || row.y > area.bottom())
         continue;

      const NoteMapRule &r       = map.rules[size_t(i)];
      const bool         hovered = _hover.kind == EL_MAP_ROW && _hover.index == i;
      fillRect(rt, row, brushFor(rt, r.enabled ? (hovered ? 0x2E3A4CFF : 0x28313FFF) : 0x22262FFF));
      if (r.enabled)
         frameRect(rt, row, _c_accent, 1.0f);
      // the background of the row: clicking it switches the rule on / off
      _elems.push_back(Elem{EL_MAP_ROW, row, i, 0, 0.0});

      // the on / off box at the head of the row
      const Rect  sb    = mapRowSwitchRect(area, i);
      const Rect  sw{sb.x, sb.y + dy, sb.w, sb.h};
      const bool  sh    = _hover.kind == EL_MAP_SWITCH && _hover.index == i;
      fillRect(rt, sw, brushFor(rt, r.enabled ? 0x2F6F56FF : 0x191D25FF));
      frameRect(rt, sw, sh ? _c_play : (r.enabled ? _c_accent : _c_line), sh ? 2.0f : 1.0f);
      text(rt, r.enabled ? L"on" : L"off", _f_small,
           Rect{sw.x + 1, sw.y + 3, sw.w - 2, sw.h - 5}, r.enabled ? _c_text : _c_dim);
      _elems.push_back(Elem{EL_MAP_SWITCH, sw, i, 0, 0.0});

      // the five small controls: source - / +, target - / +, the delete cross
      for (int p = 0; p < 5; ++p) {
         const Rect     b      = mapRowPartRect(area, i, p);
         const Rect     part{b.x, b.y + dy, b.w, b.h};
         const ElemKind kind   = ElemKind(int(EL_MAP_SRC_DOWN) + p);
         const bool     hot    = _hover.kind == kind && _hover.index == i;
         drawButton(rt, part, p == 4 ? L"x" : (p == 0 || p == 2 ? L"-" : L"+"), hot, r.enabled);
         _elems.push_back(Elem{kind, part, i, 0, 0.0});
      }

      // The two keys get the wide middle of the row, each in its own box, so the
      // whole pair is readable ("C2 (36)" -> "D2 (38)") and each half can be
      // clicked to be typed into.
      for (int half = 0; half < 2; ++half) {
         const Rect  kb      = mapRowKeyRect(area, i, half);
         const Rect  key{kb.x, kb.y + dy, kb.w, kb.h};
         const int   value   = half == 0 ? r.from : r.to;
         const bool  typing  = _map_edit_row == i && _map_edit_half == half;
         const std::wstring label =
             typing ? (_map_edit_text.empty() ? midiKeyName(value) : _map_edit_text)
                    : (midiKeyName(value) + L" (" + std::to_wstring(value) + L")");
         fillRect(rt, key, brushFor(rt, typing ? 0x1B2735FF : 0x202630FF));
         if (typing)
            frameRect(rt, key, _c_play, 2.0f);
         text(rt, fitText(label + (typing ? L"|" : L""), key.w - 6.0f, 11.0f), _f_small,
              Rect{key.x + 3, key.y + 4, key.w - 6, key.h - 6},
              typing ? _c_play : (r.enabled ? _c_text : _c_dim));
         _elems.push_back(Elem{half == 0 ? EL_MAP_SRC_TEXT : EL_MAP_DST_TEXT, key, i, 0, 0.0});
      }

      const Rect k0 = mapRowKeyRect(area, i, 0);
      const Rect k1 = mapRowKeyRect(area, i, 1);
      text(rt, L"\u2192", _f_small,
           Rect{k0.right(), k0.y + dy + 4.0f, std::max(4.0f, k1.x - k0.right()), k0.h - 8}, _c_accent);
   }

   // ---- the presets: named map files, click loads one ----------------------
   const float ph2 = mapPresetsTop(area, rule_rows) + dy;
   if (ph2 + 14.0f >= rows_top && ph2 < area.bottom()) {
      wchar_t pl[128];
      ezSwprintf(pl, 128, L"presets: %d   click = load, x = remove", preset_rows);
      text(rt, pl, _f_small, Rect{area.x + 6, ph2, area.w - 16.0f, 14}, _c_dim);
   }
   for (int i = 0; i < preset_rows; ++i) {
      const Rect  pb   = mapPresetRect(area, rule_rows, i);
      const Rect  pr{pb.x, pb.y + dy, pb.w, pb.h};
      if (pr.bottom() < rows_top || pr.y > area.bottom())
         continue;

      const std::wstring &pname   = _map_presets[size_t(i)];
      const bool          current = stored == pname;
      const bool          hovered = _hover.kind == EL_MAP_PRESET && _hover.index == i;
      fillRect(rt, pr, brushFor(rt, current ? 0x2A3546FF : (hovered ? 0x262C38FF : 0x23272FFF)));
      if (current)
         frameRect(rt, pr, _c_accent, 1.0f);
      text(rt, fitText(pname, pr.w - 34.0f, 11.0f), _f_small, Rect{pr.x + 6, pr.y + 3, pr.w - 34, pr.h - 5},
           current ? _c_text : _c_dim);
      _elems.push_back(Elem{EL_MAP_PRESET, pr, i, 0, 0.0});

      const Rect  db   = mapPresetDelRect(area, rule_rows, i);
      const Rect  del{db.x, db.y + dy, db.w, db.h};
      const bool  hot  = _hover.kind == EL_MAP_PRESET_DEL && _hover.index == i;
      drawButton(rt, del, L"x", hot, true);
      _elems.push_back(Elem{EL_MAP_PRESET_DEL, del, i, 0, 0.0});
   }
   if (preset_rows == 0 && ph2 + 16.0f < area.bottom())
      text(rt, L"save writes the table as a preset next to the settings ini", _f_small,
           Rect{area.x + 8, ph2 + 18.0f, area.w - 20, 16}, _c_line);

   // The vertical bar of the whole column - and since 0.15.2 it is an element, so the pointer
   // can hold it: the bar used to be painted with nothing behind it, which made a long column
   // of rules and presets say "there is more below" while only the wheel could reach it.
   if (_map_max_scroll > 0.5 && view_h > 8.0f) {
      const Rect  track = mapBarTrackRect(area);
      const float th    = std::max(18.0f, (view_h / content) * view_h);
      const float ty    = rows_top + float(_map_scroll / _map_max_scroll) * (view_h - th);
      fillRect(rt, Rect{track.x, rows_top, 5.0f, view_h}, brushFor(rt, 0x14171F80u));
      fillRect(rt, Rect{track.x, ty, 5.0f, th}, brushFor(rt, 0x59627BFF));
      _elems.push_back(Elem{EL_MAP_SCROLL, track, -1, 0, _map_max_scroll});
   }

   wchar_t hint[256];
   ezSwprintf(hint, 256,
                 L"click a key = type it (C2 or 36)   - / + = semitone   "
                 L"Shift = octave");
   text(rt, hint, _f_small, Rect{area.x + 6, area.bottom() - 32, area.w - 16, 14}, _c_dim);
   text(rt, L"the map is used by preview, notes out, DRAG and COPY", _f_small,
        Rect{area.x + 6, area.bottom() - 16, area.w - 16, 14}, _c_line);
}

// ------------------------------------------------------------------ settings pop-up
// Drawn over every pane: the two folders the plug-in works with. Each one is a
// text box (the current path can be read in full and typed straight in) with the
// folder picker, the reset and the rescan beside it. This is where BROWSE,
// RESCAN and OUT FOLDER moved to.
void Gui::drawSettings(ID2D1RenderTarget *rt) {
   const Rect p = settingsPanelRect(Rect{0.0f, 0.0f, _w, _h});

   // the backdrop: the panes behind stay visible but recede, and a click on it
   // (outside the panel) closes the pop-up again
   fillRect(rt, Rect{0.0f, 0.0f, _w, _h}, brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.35) & 0xFFFFFF00u | 0xA0u));
   _elems.push_back(Elem{EL_SET_CLOSE, Rect{0.0f, 0.0f, _w, _h}, -1, 0, 0.0});
   fillRect(rt, p, brushFor(rt, themeShiftLightness(_theme[TH_BG], 0.06)));
   frameRect(rt, p, _c_accent, 1.5f);
   _elems.push_back(Elem{EL_SET_PANEL, p, -1, 0, 0.0}); // the body itself swallows a click

   text(rt, L"SETTINGS", _f_bold, Rect{p.x + kSetPad, p.y + 10.0f, 90.0f, 20.0f}, _c_text);
   text(rt, L"the folders the plug-in works with", _f_small,
        Rect{p.x + kSetPad + 92.0f, p.y + 15.0f, p.w - 180.0f, 16.0f}, _c_dim);

   const Rect close = settingsCloseRect(p);
   drawButton(rt, close, L"x", _hover.kind == EL_SET_X, true);
   _elems.push_back(Elem{EL_SET_X, close, -1, 0, 0.0});

   const Settings &cfg = _plugin->settings();
   struct RowDef {
      const wchar_t *label;
      std::wstring   current;
      std::wstring   fallback;
      int            which; // 0 = library root, 1 = export
   };
   const RowDef rows[2] = {
      {L"MIDI library folder", _plugin->rootFolder(), L"(detected automatically)", 0},
      {L"Export folder (DRAG / COPY)", _plugin->exportFolder(),
       L"(the temp folder, EZ-MIDIViewer)", 1},
   };
   const ElemKind field_kinds[2] = {EL_SET_ROOT_FIELD, EL_SET_EXPORT_FIELD};
   // slot 0 = BROWSE (pick a folder), 1 = RESCAN / TEMP, 2 = AUTO / SHOW
   const ElemKind btn_kinds[2][3] = {
      {EL_SET_ROOT_BROWSE, EL_SET_RESCAN, EL_SET_ROOT_CLEAR},
      {EL_SET_EXPORT_BROWSE, EL_SET_EXPORT_CLEAR, EL_SET_EXPORT_REVEAL},
   };
   const wchar_t *btn_labels[2][3] = {
      {L"BROWSE", L"RESCAN", L"AUTO"},
      {L"BROWSE", L"TEMP", L"SHOW"},
   };

   for (int row = 0; row < 2; ++row) {
      const RowDef &d = rows[row];
      text(rt, d.label, _f_small, settingsLabelRect(p, row), _c_dim);

      const Rect f = settingsFieldRect(p, row);
      const bool editing = _set_field == row;
      const bool empty   = d.current.empty();
      fillRect(rt, f, brushFor(rt, editing ? themeShiftLightness(_theme[TH_BG], -0.10)
                                          : themeShiftLightness(_theme[TH_FIELD_BG], 0.05)));
      frameRect(rt, f, editing ? _c_play : _c_line, editing ? 2.0f : 1.0f);
      // while editing, the path in use is only a placeholder: what is typed is
      // what replaces it
      const std::wstring shown = editing
                                     ? (_set_text.empty()
                                            ? L"(type or paste a path here)  now: " + fitPathTail(d.current, f.w - 60.0f, 11.0f)
                                            : _set_text)
                                     : (empty ? d.fallback : d.current);
      text(rt, fitPathTail(shown + (editing ? L"|" : L""), f.w - 10.0f, 11.0f), _f_small,
           Rect{f.x + 5, f.y + 5, f.w - 10, f.h - 8}, editing ? _c_play : (empty ? _c_dim : _c_text));
      _elems.push_back(Elem{field_kinds[d.which], f, row, 0, 0.0});

      for (int slot = 0; slot < 3; ++slot) {
         const Rect     b    = settingsBtnRect(p, row, slot);
         const ElemKind kind = btn_kinds[d.which][slot];
         const bool     hot  = _hover.kind == kind;
         const bool     busy = slot == 1 && d.which == 0 && _plugin->scanRunning();
         drawButton(rt, b, btn_labels[d.which][slot], hot || busy, true);
         _elems.push_back(Elem{kind, b, row, uint64_t(slot), 0.0});
      }
   }

   // ---- the user's own MIDI folders (row 2) -------------------------------
   // Several folders can be set, and each of them opens as a branch of its own, last in the
   // LIBRARY tree. The line above the list is where a new folder is typed or pasted in (BROWSE
   // picks one); the list under it carries the folders already set, each with the name its
   // branch shows, an "x" that takes the folder away and a "show" that opens it in Explorer.
   {
      const std::vector<UserFolder> users = _plugin->userFolders();

      text(rt, L"User MIDI folders - each one joins the LIBRARY tree as its own \"USER MIDI\" branch",
           _f_small, settingsLabelRect(p, 2), _c_dim);

      const Rect f       = settingsFieldRect(p, 2);
      const bool editing = _set_field == 2;
      fillRect(rt, f, brushFor(rt, editing ? themeShiftLightness(_theme[TH_BG], -0.10)
                                          : themeShiftLightness(_theme[TH_FIELD_BG], 0.05)));
      frameRect(rt, f, editing ? _c_play : _c_line, editing ? 2.0f : 1.0f);
      // what is typed here is a folder to add: a path already in the list is never edited in
      // place - its row goes out with the "x", the other one comes in here
      const std::wstring shown = editing
                                     ? (_set_text.empty()
                                            ? L"(type or paste a folder, then ADD)"
                                            : _set_text)
                                     : (users.empty()
                                            ? L"(a folder of your own patterns - type it here, or press BROWSE)"
                                            : (std::to_wstring(users.size())
                                               + L" folder(s) listed below - type another one here, or press BROWSE"));
      text(rt, fitPathTail(shown + (editing ? L"|" : L""), f.w - 10.0f, 11.0f), _f_small,
           Rect{f.x + 5, f.y + 5, f.w - 10, f.h - 8}, editing ? _c_play : _c_dim);
      _elems.push_back(Elem{EL_SET_USER_FIELD, f, 2, 0, 0.0});

      const wchar_t *ulabels[2] = {L"BROWSE", L"ADD"};
      const ElemKind ukinds[2]  = {EL_SET_USER_BROWSE, EL_SET_USER_ADD};
      for (int slot = 0; slot < 2; ++slot) {
         const Rect   b   = settingsBtnRect(p, 2, slot);
         const bool   hot = _hover.kind == ukinds[slot];
         drawButton(rt, b, ulabels[slot], hot, true);
         _elems.push_back(Elem{ukinds[slot], b, 2, uint64_t(slot), 0.0});
      }
   }

   // the list of those folders, under the line that adds one. More folders than the panel has
   // room for are carried by the bar at its right end (0.15.3).
   {
      const std::vector<UserFolder> users = _plugin->userFolders();
      text(rt, L"branch name (click to rename)   folder   x = take this folder away", _f_small,
           settingsUserCaptionRect(p), _c_line);

      const Rect   area            = settingsUserListRect(p);
      const double listed          = double(users.size());
      _user_max_scroll             = std::max(0.0, listed * double(kUserRowH) - double(area.h));
      _user_scroll                 = std::max(0.0, std::min(_user_max_scroll, _user_scroll));
      _user_rows_shown             = double(area.h) / double(kUserRowH);
      fillRect(rt, area, brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.06)));
      frameRect(rt, area, _c_line, 1.0f);
      rt->PushAxisAlignedClip(D2D1::RectF(area.x, area.y, area.right(), area.bottom()),
                              D2D1_ANTIALIAS_MODE_ALIASED);
      if (users.empty())
         text(rt, L"(nothing of your own yet: type a folder above, or press BROWSE)", _f_small,
              Rect{area.x + 6, area.y + 4, area.w - 12.0f, kUserRowH}, _c_dim);
      for (int i = 0; i < int(users.size()); ++i) {
         const Rect r = settingsUserRowRect(p, i, _user_scroll);
         if (r.bottom() < area.y)
            continue;
         if (r.y > area.bottom())
            break;
         fillRect(rt, r, brushFor(rt, themeShiftLightness(_theme[TH_BG], i % 2 ? 0.02 : 0.045)));

         const Rect dl = settingsUserRowDelRect(p, i, _user_scroll);
         drawButton(rt, dl, L"x", _hover.kind == EL_SET_USER_ROW_DEL, true);
         _elems.push_back(Elem{EL_SET_USER_ROW_DEL, dl, i, 0, 0.0});

         const Rect           nm     = settingsUserRowNameRect(p, i, _user_scroll);
         const bool           naming = _user_name_edit == i;
         const std::wstring   branch = userBranchName(users[size_t(i)], size_t(i));
         fillRect(rt, nm, brushFor(rt, naming ? themeShiftLightness(_theme[TH_BG], -0.10)
                                             : themeShiftLightness(_theme[TH_FIELD_BG], 0.04)));
         frameRect(rt, nm, naming ? _c_play : _c_line, naming ? 2.0f : 1.0f);
         text(rt, fitText((naming ? (_user_name_text.empty() ? L"(name)" : _user_name_text) : branch)
                              + (naming ? L"|" : L""), nm.w - 10.0f, 11.0f),
              _f_small, Rect{nm.x + 5, nm.y + 3, nm.w - 10, nm.h - 5}, naming ? _c_play : _c_accent);
         _elems.push_back(Elem{EL_SET_USER_ROW_NAME, nm, i, 0, 0.0});

         const Rect pp = settingsUserRowPathRect(p, i, _user_scroll);
         text(rt, fitPathTail(users[size_t(i)].path, pp.w - 8.0f, 11.0f), _f_small,
              Rect{pp.x + 4, pp.y + 3, pp.w - 8, pp.h - 5}, _c_dim);

         const Rect sh = settingsUserRowShowRect(p, i, _user_scroll);
         drawButton(rt, sh, L"show", _hover.kind == EL_SET_USER_ROW_SHOW, true);
         _elems.push_back(Elem{EL_SET_USER_ROW_SHOW, sh, i, 0, 0.0});
      }
      rt->PopAxisAlignedClip();

      // the bar: hold the thumb and carry it, or click the track and bring that part of the
      // list to the pointer - the two gestures every other list of this window uses
      const Rect track = settingsUserBarTrackRect(p);
      const Rect thumb = synthBarThumbRect(track, _user_scroll, _user_max_scroll, listed, _user_rows_shown);
      if (thumb.h > 0.0f) {
         fillRect(rt, track, brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.18)));
         frameRect(rt, track, _c_line, 1.0f);
         _elems.push_back(Elem{EL_SET_USER_SCROLL, track, 1, 0, _user_max_scroll});
         fillRect(rt, thumb, brushFor(rt, themeShiftLightness(_theme[TH_ACCENT], -0.25)));
         frameRect(rt, thumb, _c_accent, 1.0f);
         _elems.push_back(Elem{EL_SET_USER_SCROLL, thumb, 0, 0, _user_max_scroll});
      }
   }

   // ---- the colour scheme (row 3) ----------------------------------------
   // The colours of the window are a setting like the folders are. The field shows the
   // name of the scheme in use and can be typed into: a name that exists in the scheme
   // folder is pulled in on Enter (that is how a saved scheme is called up without
   // hunting through a list). "Default" puts the colours this build started with back,
   // "◀" / "▶" walk through the saved schemes and "colours..." opens the editor where
   // every colour of the window can be changed and saved under a name of its own.
   {
      text(rt, L"COLOUR SCHEME", _f_small, settingsLabelRect(p, 3), _c_dim);
      const Rect f = settingsFieldRect(p, 3);
      const bool editing = _set_field == 3;
      fillRect(rt, f, brushFor(rt, editing ? themeShiftLightness(_theme[TH_BG], -0.10)
                                          : themeShiftLightness(_theme[TH_FIELD_BG], 0.05)));
      frameRect(rt, f, editing ? _c_play : _c_line, editing ? 2.0f : 1.0f);

      // the scheme's own colours, shown as a handful of chips in the field
      const std::wstring shown = editing ? (_set_text.empty() ? L"(type a scheme name: Default, my room...)"
                                                              : _set_text)
                                         : _plugin->themeName();
      text(rt, fitText(shown + (editing ? L"|" : L""), f.w - 118.0f, 12.0f), _f_norm,
           Rect{f.x + 6, f.y + 4, f.w - 118, f.h - 7}, editing ? _c_play : _c_text);
      const int chip_slots[4] = {TH_ACCENT, TH_PLAY, TH_BG, TH_PANEL};
      for (int i = 0; i < 4; ++i) {
         const Rect c{f.right() - 4.0f - float(4 - i) * 24.0f, f.y + 5, 18.0f, f.h - 10};
         fillRect(rt, c, brushFor(rt, _theme[chip_slots[i]]));
         frameRect(rt, c, brushFor(rt, _theme[TH_BTN_EDGE]), 1.0f);
      }
      _elems.push_back(Elem{EL_SET_THEME_NAME, f, 3, 0, 0.0});

      const wchar_t *labels[4] = {L"Default", L"\u25C0", L"\u25B6", L"colours..."};
      const ElemKind kinds[4]  = {EL_COL_RESET, EL_SET_THEME_DOWN, EL_SET_THEME_UP, EL_SET_THEME_EDIT};
      for (int slot = 0; slot < 4; ++slot) {
         const Rect b = settingsBtnRect(p, 3, slot);
         // "Default" is dimmed when the standard colours are already in use: there is
         // nothing to switch back to
         const bool enabled = slot != 0 || _theme != standardTheme();
         drawButton(rt, b, labels[slot], _hover.kind == kinds[slot], enabled);
         _elems.push_back(Elem{kinds[slot], b, 3, uint64_t(slot), 0.0});
      }
   }

   // ---- asking before a preset goes away (row 4, 0.16.1) ------------------
   // The x of a preset row - a note map, a built-in kit, a colour scheme - asks first. The
   // switch is a button that says which of the two ways it stands: asked, or at once. Turning
   // it off is a deliberate thing to do (a session of tidying up a preset folder), so the row
   // spells out what each answer means.
   {
      const bool ask = _plugin->confirmPresetDelete();
      text(rt, L"PRESET DELETION - \\\"x\\\" of a preset row", _f_small, settingsLabelRect(p, 4), _c_dim);

      const Rect tx = settingsAskTextRect(p);
      text(rt,
           ask ? L"the window asks first: OK removes the file, Cancel keeps it"
               : L"no question - the preset file goes as soon as its x is pressed",
           _f_small, Rect{tx.x, tx.y + 4, tx.w, tx.h - 6}, ask ? _c_text : brushFor(rt, _theme[TH_DANGER]));

      const Rect sw = settingsAskSwitchRect(p);
      drawButton(rt, sw, ask ? L"ask first" : L"at once", _hover.kind == EL_SET_CONFIRM || ask, true);
      _elems.push_back(Elem{EL_SET_CONFIRM, sw, -1, 0, ask ? 1.0 : 0.0});
   }

   wchar_t info[384];
   const Rect preb = settingsPresetBtnRect(p);
   const float info_w = p.w - 2.0f * kSetPad - kSetBtnW - 8.0f;
   ezSwprintf(info, 384, L"note map presets: %s", _plugin->noteMapPresetFolder().c_str());
   text(rt, fitPathTail(info, info_w, 11.0f), _f_small,
        Rect{p.x + kSetPad, settingsInfoRect(p, 0).y, info_w, 17.0f}, _c_dim);
   const bool hot_pre = _hover.kind == EL_SET_PRESET_FOLDER;
   drawButton(rt, preb, L"SHOW", hot_pre, true);
   _elems.push_back(Elem{EL_SET_PRESET_FOLDER, preb, 0, 0, 0.0});

   ezSwprintf(info, 384, L"settings ini: %s", cfg.path.empty() ? L"(not chosen yet)" : cfg.path.c_str());
   text(rt, fitPathTail(info, p.w - 2.0f * kSetPad, 11.0f), _f_small, settingsInfoRect(p, 1), _c_dim);

   if (p.h >= kSetH - 2.0f) {
      // room for a second guidance line: the list of one's own folders is the one part of this
      // pop-up that grows past what is on screen
      text(rt, L"the user midi line adds a folder (Enter or ADD) - a listed path is changed with its x and a new ADD",
           _f_small, Rect{p.x + kSetPad, settingsHintY(p) - 20.0f, p.w - 2.0f * kSetPad, 16.0f}, _c_line);
   }
   text(rt, L"click a box and type a path - Enter takes it, Esc keeps the old one, click outside closes",
        _f_small, Rect{p.x + kSetPad, settingsHintY(p), p.w - 2.0f * kSetPad, 16.0f}, _c_line);
}

// ------------------------------------------------------------------ the question about a preset
// The x of a preset row - a note map, a built-in kit, a colour scheme - does not remove the
// file on its own: the window puts this in front of everything, and only OK answers it. The
// pop-up that asked stays behind, dimmed and as it was, so a Cancel leaves the person exactly
// where they were. The name and the folder are written out, because "the file that goes" has
// to be checkable before it is gone.
void Gui::drawConfirm(ID2D1RenderTarget *rt) {
   const Rect win{0.0f, 0.0f, _w, _h};
   const Rect p = confirmPanelRect(win);

   fillRect(rt, win, brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.35) & 0xFFFFFF00u | 0xC0u));
   _elems.push_back(Elem{EL_CONFIRM_BACK, win, _ask_index, 0, 0.0});

   fillRect(rt, p, brushFor(rt, themeShiftLightness(_theme[TH_BG], 0.08)));
   frameRect(rt, p, brushFor(rt, _theme[TH_DANGER]), 1.5f);
   _elems.push_back(Elem{EL_CONFIRM_PANEL, p, _ask_index, 0, 0.0});

   text(rt, L"REMOVE THIS PRESET?", _f_bold, confirmTitleRect(p), brushFor(rt, _theme[TH_DANGER]));

   std::wstring folder;
   const wchar_t *stays = L"what is in use right now is not touched - only the saved file goes";
   switch (_ask_kind) {
      case PRESET_KIT:    folder = _plugin ? _plugin->synthPresetFolder() : std::wstring(); break;
      case PRESET_SCHEME: folder = _plugin ? _plugin->themePresetFolder() : std::wstring();
                          stays = L"the colours on screen stay as they are - only the saved file goes";
                          break;
      default:            folder = _plugin ? _plugin->noteMapPresetFolder() : std::wstring();
                          stays = L"the rules in the table stay as they are - only the saved file goes";
                          break;
   }

   text(rt, presetKindWord(_ask_kind) + L"  \u201C" + _ask_name + L"\u201D", _f_norm,
        Rect{p.x + kAskPad, p.y + 42.0f, p.w - 2.0f * kAskPad, 20.0f}, _c_text);
   text(rt, fitPathTail(folder + L"\\", p.w - 2.0f * kAskPad - 12.0f, 11.0f) + _ask_name +
                presetKindSuffix(_ask_kind),
        _f_small, Rect{p.x + kAskPad, p.y + 66.0f, p.w - 2.0f * kAskPad, 16.0f}, _c_dim);
   text(rt, stays, _f_small, Rect{p.x + kAskPad, p.y + 88.0f, p.w - 2.0f * kAskPad, 16.0f}, _c_line);

   const Rect ok = confirmOkRect(p);
   drawButton(rt, ok, L"OK", _hover.kind == EL_CONFIRM_OK, true);
   _elems.push_back(Elem{EL_CONFIRM_OK, ok, _ask_index, uint64_t(_ask_kind), 0.0});

   const Rect cancel = confirmCancelRect(p);
   drawButton(rt, cancel, L"Cancel", _hover.kind == EL_CONFIRM_CANCEL, true);
   _elems.push_back(Elem{EL_CONFIRM_CANCEL, cancel, _ask_index, uint64_t(_ask_kind), 0.0});

   text(rt, L"Enter = OK   Esc or a click outside = Cancel", _f_small,
        Rect{cancel.right() + 14.0f, cancel.y + 6.0f,
             std::max(40.0f, p.right() - kAskPad - cancel.right() - 14.0f), 16.0f},
        _c_line);
}

// ------------------------------------------------------------------ the pop-up menus
// Right-clicking a .mid row of the LIBRARY pane opens the commands that work on that one file;
// right-clicking the "learn" button of the NOTE MAP table opens the ways it can listen;
// right-clicking a "snap" button opens the grid it works on (0.16.2). All of them are painted
// over everything and their elements outrank the panes, so what lies underneath cannot answer
// the click that belongs to a command. The click that closes a menu (outside the panel) is
// swallowed on purpose: a menu that also acted on what lies under it would place or play by
// accident.
void Gui::drawContextMenu(ID2D1RenderTarget *rt) {
   const Rect win{0.0f, 0.0f, _w, _h};
   const int  items = std::max(1, _menu_items);
   const Rect menu = contextMenuRect(_menu_x, _menu_y, items, win);

   // everything outside the panel closes the menu - no dim backdrop here: the library
   // has to stay readable while one of its rows is being looked at
   _elems.push_back(Elem{EL_LIB_MENU_BACK, win, -1, 0, 0.0});

   fillRect(rt, menu, brushFor(rt, themeShiftLightness(_theme[TH_BG], 0.10)));
   frameRect(rt, menu, _c_accent, 1.5f);
   // A snap menu names the settings themselves, so it says which one is in use: the row the
   // button would have cycled to next and the row that stands now are told apart without
   // anyone having to remember what the header's label read.
   const bool snap_menu = (_menu_kind == MENU_ARR_SNAP || _menu_kind == MENU_VIEW_SNAP);
   const int  current   = snap_menu
                              ? snapMenuItemOf(_menu_kind, _plugin ? _plugin->snapMode() : 1,
                                               _plugin ? _plugin->rollSnapOn() : true,
                                               _plugin ? _plugin->rollSnapDiv() : kRollSnapDefault)
                              : -1;
   for (int i = 0; i < items; ++i) {
      const Rect it  = contextMenuItemRect(menu, i);
      const bool hot = _hover.kind == EL_LIB_MENU_ITEM && _hover.index == i;
      if (hot)
         fillRect(rt, it, brushFor(rt, _theme[TH_BTN_ON]));
      // the mark of the row in use: a small block at the row's left edge, in the colour a
      // switched-on control wears
      if (i == current)
         fillRect(rt, Rect{it.x + 2.0f, it.y + 6.0f, 3.0f, it.h - 12.0f}, brushFor(rt, _theme[TH_ACCENT]));
      text(rt, contextMenuLabel(i), _f_norm, Rect{it.x + 12, it.y + 5, it.w - 17, it.h - 6},
           (hot || i == current) ? _c_accent : _c_text);
      _elems.push_back(Elem{EL_LIB_MENU_ITEM, it, i, 0, 0.0});
   }
   // the note map's menu says what its two commands change, so they can be told apart
   if (_menu_kind == MENU_MAP_LEARN)
      text(rt, L"\"multiple learn\" goes on after a rule; the listening button ends it", _f_small,
           Rect{menu.x + 6, menu.bottom() - 16.0f, menu.w - 12, 14}, _c_line);
}


// ------------------------------------------------------------------ synth pop-up
// The built-in sound source: its output gain, the shape of its sound, and the table
// that says which MIDI note plays which sound. Everything here is a preset: the kit
// can be saved under a name and pulled back, and "Standard" is the kit this build
// plays when nothing else was asked for.
void Gui::drawSynth(ID2D1RenderTarget *rt) {
   const Rect p = synthPanelRect(Rect{0.0f, 0.0f, _w, _h});
   const SynthPatch &kit = _plugin->synthPatch();

   fillRect(rt, Rect{0.0f, 0.0f, _w, _h},
            brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.35) & 0xFFFFFF00u | 0xA0u));
   _elems.push_back(Elem{EL_SYN_BACK, Rect{0.0f, 0.0f, _w, _h}, -1, 0, 0.0});
   fillRect(rt, p, brushFor(rt, themeShiftLightness(_theme[TH_BG], 0.06)));
   frameRect(rt, p, _c_accent, 1.5f);
   _elems.push_back(Elem{EL_SYN_PANEL, p, -1, 0, 0.0});

   text(rt, L"SYNTH", _f_bold, Rect{p.x + kSynPad, p.y + 10.0f, 84.0f, 20.0f}, _c_text);
   text(rt, L"the built-in sound source: which note plays which sound", _f_small,
        Rect{p.x + kSynPad + 86.0f, p.y + 15.0f, p.w - 260.0f, 16.0f}, _c_dim);

   const Rect close = synthCloseRect(p);
   drawButton(rt, close, L"x", _hover.kind == EL_SYN_X, true);
   _elems.push_back(Elem{EL_SYN_X, close, -1, 0, 0.0});

   // ---- the four knobs: the output gain and the three shape ratios ----
   const wchar_t *knob_names[4] = {L"output gain", L"pitch", L"length", L"brightness"};
   const double   knob_val[4]   = {kit.gain, kit.tune, kit.decay, kit.tone};
   for (int i = 0; i < 4; ++i) {
      text(rt, knob_names[i], _f_small, synthKnobLabelRect(p, i), _c_dim);
      const Rect k = synthKnobRect(p, i);
      drawKnob(rt, k, knob_val[i], kSynKnobLo[i], kSynKnobHi[i], true);
      _elems.push_back(Elem{EL_SYN_KNOB, k, i, 0, knob_val[i]});

      wchar_t val[32];
      if (i == 0)
         ezSwprintf(val, 32, L"%.0f%%", knob_val[i] * 100.0);
      else
         ezSwprintf(val, 32, L"x%.2f", knob_val[i]);
      const Rect vr = synthKnobValueRect(p, i);
      text(rt, val, _f_small, vr, std::fabs(knob_val[i] - 1.0) > 1e-6 ? _c_accent : _c_dim);
      // the number itself answers to a drag: grabbing a read-out turns that knob the
      // same way grabbing the knob does, which is what a fine setting asks for
      _elems.push_back(Elem{EL_SYN_KNOB, vr, i, 0, knob_val[i]});
   }

   // ---- what a key with nothing of its own plays (0.15.2) ------------------
   // The table does not have to name all 128 keys any more: the kit answers for the rest, and
   // that answer is set here. "standard kit" leaves the drum keys as rows and lets the tone
   // keys stand for this one line, which is why the table is short enough to read.
   const DrumKind dsound = kit.defaultSound();
   text(rt, L"a key with nothing of its own plays", _f_small, synthDefaultLabelRect(p), _c_dim);
   text(rt, wideFromUtf8(synthSoundLabel(dsound)), _f_norm, synthDefaultTextRect(p, 0),
        dsound == DRUM_NONE ? _c_dim : _c_accent);
   wchar_t dl[24];
   ezSwprintf(dl, 24, L"%.2f", kit.defaultLevel());
   text(rt, dl, _f_small, synthDefaultTextRect(p, 1), _c_dim);
   {
      const wchar_t *dlbl[4] = {L"-", L"+", L"-", L"+"};
      for (int part = 0; part < 4; ++part) {
         const Rect b = synthDefaultBtnRect(p, part);
         drawButton(rt, b, dlbl[part], _hover.kind == EL_SYN_DEFAULT && _hover.index == part, true);
         _elems.push_back(Elem{EL_SYN_DEFAULT, b, part, 0, 0.0});
      }
   }

   // ---- the mapped key list ----
   // Only the keys that say something about themselves are rows (0.15.2): a key the kit
   // answers for with its default line is not in this table, and does not need to be.
   const std::vector<int> keys = synthMappedKeys(kit); // the same order the input reads

   // ---- the shape of the sound the selected key plays (0.14.3) ----
   // Every sound of the kit carries this on its own: its output gain, what it is built
   // from (its pitch, its noise, or both), its pitch, the way up and the way down, how far
   // the pitch travels while it sounds, its brightness and its length.
   const int         sel_key  = (_syn_sel >= 0 && size_t(_syn_sel) < keys.size())
                                   ? keys[size_t(_syn_sel)] : -1;
   const int         sel_kind = (sel_key >= 0) ? int(kit.soundOf(sel_key)) : 0;
   const DrumShape   sh       = kit.shapeOf(sel_kind);
   const std::wstring head    = (sel_key >= 0)
                                   ? std::wstring(L"the shape of ")
                                       + wideFromUtf8(synthSoundLabel(kit.soundOf(sel_key)))
                                       + L"   ( - / + one parameter, click \"source\" to cycle it )"
                                   : std::wstring(L"the shape of a sound   ( pick a key in the list below first )");
   text(rt, head, _f_small, Rect{p.x + kSynPad, synthShapeTop(p), p.w - 2.0f * kSynPad, 14.0f},
        sel_key >= 0 ? _c_dim : _c_line);
   for (int param = 0; param < kSynShapeCount; ++param) {
      const Rect c        = synthShapeCellRect(p, param);
      const bool untouched = sh.untouched();
      if (sel_key >= 0)
         fillRect(rt, c, brushFor(rt, themeShiftLightness(_theme[TH_BG], (param / 4) % 2 ? 0.03 : 0.055)));

      // the cell first, then its two buttons: equal rank means the one recorded last wins,
      // and the buttons have to answer before the cell they sit in
      if (param == 1 && sel_key >= 0)
         _elems.push_back(Elem{EL_SYN_SHAPE, c, param, 0, 0.0}); // a click cycles the source

      text(rt, synthShapeLabel(param), _f_small,
           Rect{c.x + 3.0f, c.y + 3.0f, c.w - 2.0f * kSynBtnSz - 14.0f, c.h - 4}, _c_text);
      text(rt, synthShapeValueText(sh, param), _f_small,
           synthShapeNumberRect(p, param),
           (sel_key >= 0 && !untouched) ? _c_accent : _c_dim);
      // the number can be grabbed and dragged up / down, like a knob: the - / + buttons
      // step, the drag goes where the pointer is taken
      if (sel_key >= 0)
         _elems.push_back(Elem{EL_SYN_SHAPE_NUMBER, synthShapeNumberRect(p, param), param, 0,
                               synthShapeValue(sh, param)});
      for (int part = 0; part < 2; ++part) {
         const Rect b = synthShapeBtnRect(p, param, part);
         drawButton(rt, b, part == 0 ? L"-" : L"+",
                    _hover.kind == EL_SYN_SHAPE && _hover.index == param, sel_key >= 0);
         _elems.push_back(Elem{EL_SYN_SHAPE, b, param, 0, part == 0 ? -1.0 : 1.0});
      }
   }

   const Rect  list    = synthListArea(p);
   const float needed  = float(keys.size()) * kSynRowH;
   _syn_max_scroll     = std::max(0.0, double(needed) - double(list.h - 18.0f));
   _syn_scroll         = std::max(0.0, std::min(_syn_scroll, _syn_max_scroll));
   _syn_rows_shown     = double(list.h - 18.0f) / double(kSynRowH);

   text(rt, L"key", _f_small, Rect{list.x, list.y, 96.0f, 15.0f}, _c_dim);
   text(rt, L"keys of their own  ( < / > step the sound - \"none\" is one step away; x takes the row away )",
        _f_small, Rect{list.x + 100.0f, list.y, list.w - 200.0f, 15.0f}, _c_line);
   text(rt, L"level", _f_small, Rect{list.x + 272.0f, list.y, 90.0f, 15.0f}, _c_dim);
   fillRect(rt, Rect{list.x, list.y + 16.0f, list.w, 1.0f}, _c_line);

   const int first_row = int(_syn_scroll / kSynRowH);
   for (int visible = 0; visible < int(keys.size()); ++visible) {
      const int idx = first_row + visible;
      const Rect r  = synthRowRect(p, visible);
      if (r.y > list.bottom())
         break;
      if (r.bottom() < list.y + 18.0f)
         continue;
      const int  key = keys[size_t(idx)];
      const bool sel = _syn_sel == idx;
      if (sel)
         fillRect(rt, r, brushFor(rt, themeShiftLightness(_theme[TH_ACCENT], -0.72)));
      else if (idx % 2)
         fillRect(rt, r, brushFor(rt, themeShiftLightness(_theme[TH_BG], 0.035)));

      text(rt, wideFromUtf8(keyName(key)), _f_norm, synthRowTextRect(p, visible, 0),
           sel ? _c_accent : _c_text);
      const wchar_t *lbl[6] = {L"-", L"+", L"<", L">", L"-", L"+"};
      const ElemKind kinds[6] = {EL_SYN_NOTE_DOWN, EL_SYN_NOTE_UP, EL_SYN_KIND_DOWN, EL_SYN_KIND_UP,
                                 EL_SYN_LEVEL_DOWN, EL_SYN_LEVEL_UP};
      for (int part = 0; part < 6; ++part) {
         const Rect pb = synthRowPartRect(p, visible, part);
         drawButton(rt, pb, lbl[part], _hover.kind == kinds[part], true);
         _elems.push_back(Elem{kinds[part], pb, idx, 0, double(key)});
      }
      text(rt, wideFromUtf8(synthSoundLabel(kit.soundOf(key))), _f_norm,
           synthRowTextRect(p, visible, 1), _c_text);
      wchar_t lv[24];
      ezSwprintf(lv, 24, L"%.2f", kit.levelOf(key));
      const Rect lr = synthLevelNumberRect(p, visible);
      text(rt, lv, _f_norm, lr, _c_dim);
      // the level number is a drag target too: fine setting without hunting for the
      // small - / + boxes on every row
      _elems.push_back(Elem{EL_SYN_LEVEL_NUMBER, lr, idx, 0, kit.levelOf(key)});

      const Rect xr = synthRowPartRect(p, visible, 6);
      drawButton(rt, xr, L"x", _hover.kind == EL_SYN_ROW_DELETE, true);
      _elems.push_back(Elem{EL_SYN_ROW_DELETE, xr, idx, 0, double(key)});
      _elems.push_back(Elem{EL_SYN_ROW, r, idx, 0, double(key)});
   }

   // The scroll bar of the list: only when the rows do not fit. The thumb carries the
   // part of the table that is on screen, and a click anywhere in the track brings that
   // part to the pointer - a long kit is browsable without the wheel.
   const Rect track = synthBarTrackRect(p);
   const Rect thumb = synthBarThumbRect(track, _syn_scroll, _syn_max_scroll, double(keys.size()),
                                        _syn_rows_shown);
   if (thumb.h > 0.0f) {
      fillRect(rt, track, brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.18)));
      frameRect(rt, track, _c_line, 1.0f);
      _elems.push_back(Elem{EL_SYN_SCROLL_BAR, track, 1, 0, 0.0}); // the track: jump there
      fillRect(rt, thumb, brushFor(rt, themeShiftLightness(_theme[TH_ACCENT], -0.25)));
      frameRect(rt, thumb, _c_accent, 1.0f);
      _elems.push_back(Elem{EL_SYN_SCROLL_BAR, thumb, 0, 0, 0.0}); // the thumb: drag it
   }

   drawSynthLowerHalf(rt, p, kit);
}

// The bottom part of the SYNTH pop-up: the buttons under the key list, the name the
// kit is saved under, and the kits that are already saved.
void Gui::drawSynthLowerHalf(ID2D1RenderTarget *rt, const Rect &p, const SynthPatch &kit) {
   const Rect add = synthAddRect(p);
   drawButton(rt, add, L"map a key", _hover.kind == EL_SYN_ADD, kit.mappedCount() < 128);
   _elems.push_back(Elem{EL_SYN_ADD, add, -1, 0, 0.0});

   const Rect rst = synthResetRect(p);
   drawButton(rt, rst, L"standard kit", _hover.kind == EL_SYN_RESET, kit != SynthPatch::standard());
   _elems.push_back(Elem{EL_SYN_RESET, rst, -1, 0, 0.0});

   // every mapped key leaves the table at once: the way to empty a kit before another
   // one is laid out, without pressing `x` on a hundred rows
   const Rect clr = synthClearMapRect(p);
   drawButton(rt, clr, L"clear map", _hover.kind == EL_SYN_CLEAR_MAP, kit.mappedCount() > 0);
   _elems.push_back(Elem{EL_SYN_CLEAR_MAP, clr, -1, 0, 0.0});

   const Rect sv = synthSaveRect(p);
   drawButton(rt, sv, L"save", _hover.kind == EL_SYN_SAVE, true);
   _elems.push_back(Elem{EL_SYN_SAVE, sv, -1, 0, 0.0});

   const Rect fld = synthFolderBtnRect(p);
   drawButton(rt, fld, L"kit folder", _hover.kind == EL_SYN_PRESET_FOLDER, true);
   _elems.push_back(Elem{EL_SYN_PRESET_FOLDER, fld, -1, 0, 0.0});

   const Rect nf = synthNameRect(p);
   const bool editing = _syn_name_edit;
   fillRect(rt, nf, brushFor(rt, editing ? themeShiftLightness(_theme[TH_BG], -0.10)
                                       : themeShiftLightness(_theme[TH_FIELD_BG], 0.05)));
   frameRect(rt, nf, editing ? _c_play : _c_line, editing ? 2.0f : 1.0f);
   const std::wstring shown = editing
                                  ? (_syn_name_text.empty() ? L"(name this kit, then press save)" : _syn_name_text)
                                  : (_plugin->synthPresetName().empty() ? std::wstring(L"(edited by hand)")
                                                                       : _plugin->synthPresetName());
   text(rt, fitText(shown + (editing ? L"|" : L""), nf.w - 10.0f, 12.0f), _f_norm,
        Rect{nf.x + 5, nf.y + 3, nf.w - 10, nf.h - 5}, editing ? _c_play : _c_text);
   _elems.push_back(Elem{EL_SYN_NAME_FIELD, nf, -1, 0, 0.0});

   // the saved kits: one row each, a click pulls one into the table, x removes the file. The
   // list scrolls on its own now (0.15.2): a folder of kits longer than the panel used to keep
   // its last presets out of reach - they were listed, but nothing could be pressed on them.
   if (!_syn_presets_known)
      refreshSynthPresets();
   const Rect pa = synthPresetArea(p);
   text(rt, L"saved kits  ( a click pulls one in, x removes the file )", _f_small,
        synthPresetCaptionRect(p), _c_line);
   const double rows          = double(_syn_presets.size());
   _syn_preset_max_scroll     = std::max(0.0, rows * double(kSynPresetRowH) - double(pa.h));
   _syn_preset_scroll         = std::max(0.0, std::min(_syn_preset_max_scroll, _syn_preset_scroll));
   _syn_preset_rows_shown     = double(pa.h) / double(kSynPresetRowH);
   for (int i = 0; i < int(_syn_presets.size()); ++i) {
      const std::wstring &name = _syn_presets[size_t(i)];
      const Rect  r = synthPresetRect(p, i, _syn_preset_scroll);
      if (r.bottom() < pa.y)
         continue;
      if (r.y > pa.bottom())
         break;
      const bool current = _plugin->synthPresetName() == name;
      fillRect(rt, r, brushFor(rt, current ? themeShiftLightness(_theme[TH_ACCENT], -0.68)
                                         : themeShiftLightness(_theme[TH_BG], 0.04)));
      text(rt, name, _f_small, Rect{r.x + 6, r.y + 2, r.w - 60.0f, r.h - 3},
           current ? _c_accent : _c_text);
      _elems.push_back(Elem{EL_SYN_PRESET, r, i, 0, 0.0});
      const Rect dr = synthPresetDelRect(p, i, _syn_preset_scroll);
      drawButton(rt, dr, L"x", _hover.kind == EL_SYN_PRESET_DEL, true);
      _elems.push_back(Elem{EL_SYN_PRESET_DEL, dr, i, 0, 0.0});
   }
   if (_syn_presets.empty())
      text(rt, L"(none saved yet - change a sound, type a name, then save)", _f_small,
           Rect{pa.x, pa.y, pa.w, 16.0f}, _c_dim);

   // the bar of that list, drawn whenever the kits do not fit: the thumb carries the part
   // that is on screen, a click in the track brings another part to the pointer
   {
      const Rect track = synthPresetBarTrackRect(p);
      const Rect thumb = synthBarThumbRect(track, _syn_preset_scroll, _syn_preset_max_scroll, rows,
                                            _syn_preset_rows_shown);
      if (thumb.h > 0.0f) {
         fillRect(rt, track, brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.18)));
         frameRect(rt, track, _c_line, 1.0f);
         _elems.push_back(Elem{EL_SYN_PRESET_SCROLL, track, 1, 0, _syn_preset_max_scroll});
         fillRect(rt, thumb, brushFor(rt, themeShiftLightness(_theme[TH_ACCENT], -0.25)));
         frameRect(rt, thumb, _c_accent, 1.0f);
         _elems.push_back(Elem{EL_SYN_PRESET_SCROLL, thumb, 0, 0, _syn_preset_max_scroll});
      }
   }

   wchar_t hint[256];
   ezSwprintf(hint, 256, L"%d key(s) name a sound of their own, the rest play %s    - / + next to a key move "
                           L"it by a semitone, < / > change its sound, - / + its level    %d kit(s) saved",
                 kit.mappedCount(), wideFromUtf8(synthSoundLabel(kit.defaultSound())).c_str(),
                 int(_syn_presets.size()));
   text(rt, fitText(hint, p.w - 2.0f * kSynPad, 11.0f), _f_small,
        Rect{p.x + kSynPad, synthPresetHintY(p), p.w - 2.0f * kSynPad, 16.0f}, _c_dim);
}

// ------------------------------------------------------------------ colour editor
// Every colour the window is painted with, one row each: the chip shows the colour and
// a click on it cycles through the candidate colours of that kind, - / + step its
// lightness. The whole set is a scheme that can be saved under a name and pulled back
// (one <name>.tmtheme file each); "Default" is the scheme this build started with.
void Gui::drawColours(ID2D1RenderTarget *rt) {
   const Rect p = colourPanelRect(Rect{0.0f, 0.0f, _w, _h});

   fillRect(rt, Rect{0.0f, 0.0f, _w, _h},
            brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.45) & 0xFFFFFF00u | 0xC0u));
   _elems.push_back(Elem{EL_COL_BACK, Rect{0.0f, 0.0f, _w, _h}, -1, 0, 0.0});
   fillRect(rt, p, brushFor(rt, themeShiftLightness(_theme[TH_BG], 0.08)));
   frameRect(rt, p, _c_accent, 1.5f);
   _elems.push_back(Elem{EL_COL_PANEL, p, -1, 0, 0.0});

   text(rt, L"COLOURS", _f_bold, Rect{p.x + kColPad, p.y + 10.0f, 96.0f, 20.0f}, _c_text);
   text(rt, L"the scheme in use:", _f_small, Rect{p.x + kColPad + 98.0f, p.y + 15.0f, 110.0f, 16.0f}, _c_dim);
   text(rt, _plugin->themeName(), _f_bold, Rect{p.x + kColPad + 210.0f, p.y + 14.0f, 150.0f, 17.0f}, _c_accent);

   const Rect close = colourCloseRect(p);
   drawButton(rt, close, L"x", _hover.kind == EL_COL_X, true);
   _elems.push_back(Elem{EL_COL_X, close, -1, 0, 0.0});

   const char *const *names = themeSlotNames();
   for (int slot = 0; slot < themeSlotCount(); ++slot) {
      const Rect r  = colourRowRect(p, slot);
      const Rect ch = colourChipRect(p, slot);
      fillRect(rt, r, brushFor(rt, themeShiftLightness(_theme[TH_BG], slot % 2 ? 0.02 : 0.045)));

      fillRect(rt, ch, brushFor(rt, _theme[slot]));
      frameRect(rt, ch, brushFor(rt, _theme[TH_BTN_EDGE]), 1.0f);
      // Which candidate a click takes travels in `value`: -1 for this big chip, which
      // walks the ramp of the slot one step on. The swatches below carry their index.
      // The box the click is measured against is the whole row, not the painted chip:
      // a short window squeezes the rows, and a hit box of that size could not be aimed at.
      _elems.push_back(Elem{EL_COL_CHIP, colourChipHitRect(p, slot), slot, 0, -1.0});

      text(rt, wideFromUtf8(names[slot]), _f_norm, colourSlotNameRect(p, slot), _c_text);

      // the candidate colours of this row: clicking one takes it. **All** of them are painted
      // (0.15.3): a ramp of ten or sixteen colours used to show seven, so the colours that were
      // never painted could not be picked at all. The swatch pitch shrinks with the width the
      // panel has, so every one of them still stands clear of the row's own buttons.
      const std::vector<uint32_t> &ramp = themeCandidates(slot);
      const uint32_t current = _theme[slot];
      for (size_t i = 0; i < ramp.size() && i < size_t(kColMaxCandidates); ++i) {
         const Rect sw = colourSwatchRect(p, slot, int(i));
         fillRect(rt, sw, brushFor(rt, ramp[i]));
         if (ramp[i] == current)
            frameRect(rt, sw, _c_accent, 2.0f);
         else
            frameRect(rt, sw, brushFor(rt, _theme[TH_BTN_EDGE]), 1.0f);
         _elems.push_back(Elem{EL_COL_CHIP, colourSwatchHitRect(p, slot, int(i)), slot, uint64_t(i), double(i)});
      }

      const ElemKind kinds[2] = {EL_COL_DOWN, EL_COL_UP};
      const wchar_t *lbl[2]   = {L"-", L"+"};
      for (int part = 0; part < 2; ++part) {
         const Rect b = colourStepRect(p, slot, part);
         drawButton(rt, b, lbl[part], _hover.kind == kinds[part], true);
         _elems.push_back(Elem{kinds[part], b, slot, uint64_t(part), 0.0});
      }

      // "...": the candidates of a row are only a suggestion. This opens the system's
      // colour picker, which answers with any colour at all.
      const Rect pk = colourPickRect(p, slot);
      drawButton(rt, pk, L"...", _hover.kind == EL_COL_PICK, true);
      _elems.push_back(Elem{EL_COL_PICK, colourPickHitRect(p, slot), slot, 0, 0.0});
   }

   // the saved schemes, then the name to save under. The list scrolls on its own (0.15.2):
   // schemes past what the panel has room for used to be out of reach of any click.
   if (!_col_presets_known)
      refreshThemePresets();
   const Rect pa = colourPresetArea(p);
   text(rt, L"saved schemes  ( a click pulls one in, x removes the file )", _f_small,
        Rect{pa.x, pa.y - 15.0f, pa.w, 14.0f}, _c_line);
   const double rows           = double(_col_presets.size());
   _col_preset_max_scroll      = std::max(0.0, rows * double(kColPresetRowH) - double(pa.h));
   _col_preset_scroll          = std::max(0.0, std::min(_col_preset_max_scroll, _col_preset_scroll));
   _col_preset_rows_shown      = double(pa.h) / double(kColPresetRowH);
   for (int i = 0; i < int(_col_presets.size()); ++i) {
      const std::wstring &name = _col_presets[size_t(i)];
      const Rect  r = colourPresetRect(p, i, _col_preset_scroll);
      if (r.bottom() < pa.y)
         continue;
      if (r.y > pa.bottom())
         break;
      const bool current = _plugin->themeName() == name;
      fillRect(rt, r, brushFor(rt, current ? themeShiftLightness(_theme[TH_ACCENT], -0.68)
                                         : themeShiftLightness(_theme[TH_BG], 0.04)));
      text(rt, name, _f_small, Rect{r.x + 6, r.y + 2, r.w - 60.0f, r.h - 3},
           current ? _c_accent : _c_text);
      _elems.push_back(Elem{EL_COL_PRESET, r, i, 0, 0.0});
      const Rect dr = colourPresetDelRect(p, i, _col_preset_scroll);
      drawButton(rt, dr, L"x", _hover.kind == EL_COL_PRESET_DEL, name != L"Default");
      _elems.push_back(Elem{EL_COL_PRESET_DEL, dr, i, 0, 0.0});
   }
   {
      const Rect track = colourPresetBarTrackRect(p);
      const Rect thumb = synthBarThumbRect(track, _col_preset_scroll, _col_preset_max_scroll, rows,
                                           _col_preset_rows_shown);
      if (thumb.h > 0.0f) {
         fillRect(rt, track, brushFor(rt, themeShiftLightness(_theme[TH_BG], -0.18)));
         frameRect(rt, track, _c_line, 1.0f);
         _elems.push_back(Elem{EL_COL_PRESET_SCROLL, track, 1, 0, _col_preset_max_scroll});
         fillRect(rt, thumb, brushFor(rt, themeShiftLightness(_theme[TH_ACCENT], -0.25)));
         frameRect(rt, thumb, _c_accent, 1.0f);
         _elems.push_back(Elem{EL_COL_PRESET_SCROLL, thumb, 0, 0, _col_preset_max_scroll});
      }
   }

   const Rect nf = colourNameFieldRect(p);
   const bool editing = _col_name_edit;
   fillRect(rt, nf, brushFor(rt, editing ? themeShiftLightness(_theme[TH_BG], -0.10)
                                       : themeShiftLightness(_theme[TH_FIELD_BG], 0.05)));
   frameRect(rt, nf, editing ? _c_play : _c_line, editing ? 2.0f : 1.0f);
   const std::wstring shown = editing
                                  ? (_col_name_text.empty() ? L"(name this scheme, then press save)" : _col_name_text)
                                  : (_plugin->themeName().empty() ? std::wstring(L"(unnamed)")
                                                                 : _plugin->themeName());
   text(rt, fitText(shown + (editing ? L"|" : L""), nf.w - 10.0f, 12.0f), _f_norm,
        Rect{nf.x + 5, nf.y + 3, nf.w - 10, nf.h - 5}, editing ? _c_play : _c_text);
   _elems.push_back(Elem{EL_COL_NAME_FIELD, nf, -1, 0, 0.0});

   const Rect sv = colourSaveRect(p);
   drawButton(rt, sv, L"save", _hover.kind == EL_COL_SAVE, true);
   _elems.push_back(Elem{EL_COL_SAVE, sv, -1, 0, 0.0});

   const Rect rs = colourResetRect(p);
   drawButton(rt, rs, L"Default", _hover.kind == EL_COL_RESET, _theme != standardTheme());
   _elems.push_back(Elem{EL_COL_RESET, rs, -1, 0, 0.0});

   const Rect fd = colourFolderRect(p);
   drawButton(rt, fd, L"scheme folder", _hover.kind == EL_COL_PRESET_FOLDER, true);
   _elems.push_back(Elem{EL_COL_PRESET_FOLDER, fd, -1, 0, 0.0});

   text(rt, L"a click on a chip takes the next candidate, \"...\" opens the colour picker of "
            L"Windows for any colour at all - the scheme is kept in one file per name, so it can "
            L"be copied to another machine",
        _f_small, Rect{p.x + kColPad, colourHintY(p), p.w - 2.0f * kColPad, 16.0f}, _c_dim);
}


// ------------------------------------------------------------------ viewer
namespace {

bool isBlackKey(int key) {
   static const bool black[12] = {false, true, false, true, false, false, true, false, true, false, true, false};
   return key >= 0 && key <= 127 && black[key % 12];
}

std::wstring leafOf(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   std::wstring leaf = (sep == std::wstring::npos) ? path : path.substr(sep + 1);
   if (leaf.size() > 4 && leaf.compare(leaf.size() - 4, 4, L".mid") == 0)
      leaf.erase(leaf.size() - 4);
   return leaf;
}

// "12:2.50" style bar:beat position of a note
std::wstring notePos(const Note &n, double div, double bar_len) {
   const double beat   = n.tick / div;
   const int    bar_no = int(beat / bar_len) + 1;
   const double in_bar = beat - double(bar_no - 1) * bar_len;
   wchar_t      buf[48];
   ezSwprintf(buf, 48, L"%d:%.2f", bar_no, in_bar);
   return buf;
}

} // namespace

// What the file carries besides its hits, on one line: the force it writes its notes with,
// its key signature, the control messages between the hits, the text it says about itself
// and its tempo map. None of that is played by the built-in drum synth, but it is part of
// the data of the pattern, and hiding it made the VIEWER answer too little.
static std::wstring midiDataLine(const MidiData &m, double div) {
   std::wstring s;
   auto add = [&s](const std::wstring &piece) {
      if (!s.empty())
         s += L"   ";
      s += piece;
   };

   if (!m.notes.empty()) {
      wchar_t b[48];
      ezSwprintf(b, 48, L"force %d..%d", m.velMin(), m.velMax());
      add(b);
   }
   if (m.has_key_sig) {
      std::wstring acc;
      if (m.key_sig > 0)
         acc = std::to_wstring(m.key_sig) + L"#";
      else if (m.key_sig < 0)
         acc = std::to_wstring(-m.key_sig) + L"b";
      else
         acc = L"none";
      add(L"key " + acc + (m.minor_key ? L" minor" : L" major"));
   }
   // the messages: named the way a MIDI monitor names them, with the beat they sit on
   int shown = 0;
   for (const MidiCtrl &c : m.ctrls) {
      if (shown >= 3)
         break;
      wchar_t b[64];
      const double beat = div > 0.0 ? c.tick / div : 0.0;
      if (c.kind == MC_CC)
         ezSwprintf(b, 64, L"CC%d=%d @%.2f (ch%d)", c.cc, c.value, beat, c.chan + 1);
      else if (c.kind == MC_PROGRAM)
         ezSwprintf(b, 64, L"program %d @%.2f (ch%d)", c.value, beat, c.chan + 1);
      else if (c.kind == MC_BEND)
         ezSwprintf(b, 64, L"bend %d @%.2f (ch%d)", c.value, beat, c.chan + 1);
      else
         ezSwprintf(b, 64, L"pressure %d @%.2f (ch%d)", c.value, beat, c.chan + 1);
      add(b);
      ++shown;
   }
   if (m.ctrls.size() > size_t(shown))
      add(std::to_wstring(m.ctrls.size()) + L" messages in all");

   // what the file says about itself
   int texts_shown = 0;
   for (const MidiText &t : m.texts) {
      if (texts_shown >= 2)
         break;
      const char *kind = (t.kind == 2)   ? "by"
                         : (t.kind == 3) ? "name"
                         : (t.kind == 4) ? "instrument"
                         : (t.kind == 5) ? "lyric"
                         : (t.kind == 6) ? "marker"
                         : (t.kind == 7) ? "cue"
                                         : "text";
      std::string printable;
      for (char ch : t.text)
         if (unsigned(ch) >= 0x20 && unsigned(ch) < 0x7F)
            printable.push_back(ch);
      if (printable.empty())
         continue;
      add(wideFromUtf8(std::string(kind) + " \"" + printable + "\""));
      ++texts_shown;
   }
   if (m.texts.size() > size_t(texts_shown))
      add(std::to_wstring(m.texts.size()) + L" texts in all");

   if (m.tempos.size() > 1) {
      wchar_t b[64];
      ezSwprintf(b, 64, L"tempo map %d marks (%.1f .. %.1f bpm)", int(m.tempos.size()),
                    m.tempos.front().bpm, m.tempos.back().bpm);
      add(b);
   }
   return s;
}

void Gui::drawInfoLines(ID2D1RenderTarget *rt, const Rect &area, const MidiData &m, const std::wstring &path) {
   const double div     = m.division > 0 ? double(m.division) : 9600.0;
   const double bar_len = m.beatsPerBar() > 0.0 ? m.beatsPerBar() : 4.0;
   const double beats   = m.lengthBeats();

   const std::wstring kmin = wideFromUtf8(keyName(m.keyMin()));
   const std::wstring kmax = wideFromUtf8(keyName(m.keyMax()));
   const std::wstring first = m.notes.empty() ? std::wstring(L"-") : notePos(m.notes.front(), div, bar_len);
   const std::wstring last  = m.notes.empty() ? std::wstring(L"-") : notePos(m.notes.back(), div, bar_len);

   wchar_t line1[256];
   ezSwprintf(line1, 256, L"%d notes   %.2f bars (%.2f beats)   %.1f bpm   %d/%d   keys %s - %s",
                 int(m.notes.size()), beats / bar_len, beats, m.bpm, m.tsig_num, m.tsig_denom, kmin.c_str(),
                 kmax.c_str());
   text(rt, line1, _f_norm, Rect{area.x + 6, area.y + 1, area.w - 12, 17}, _c_text);

   wchar_t line2[256];
   if (std::fabs(m.musicalLengthBeats() - beats) > 0.01) {
      // the pattern ends a hair before its bar line: say what the clip becomes
      ezSwprintf(line2, 256,
                    L"division %d ppq   first note %s   last note %s   placed as %.2f beats (%.2f bars)",
                    int(div), first.c_str(), last.c_str(), m.musicalLengthBeats(),
                    m.musicalLengthBeats() / bar_len);
   } else {
      ezSwprintf(line2, 256, L"division %d ppq   first note %s   last note %s", int(div), first.c_str(),
                    last.c_str());
   }
   text(rt, line2, _f_small, Rect{area.x + 6, area.y + 19, area.w - 12, 14}, _c_dim);

   const std::wstring what = m.error.empty() ? path : (path + L"  (" + wideFromUtf8(m.error) + L")");
   text(rt, fitText(what, area.w - 12, 11.0f), _f_small, Rect{area.x + 6, area.y + 34, area.w - 12, 14},
        m.error.empty() ? _c_dim : brushFor(rt, 0xE06C75FF));

   // what else the file holds: its force, key signature, control messages, its own text
   // and its tempo map. This is the data the pattern really carries, so it is shown
   // whether or not the built-in synth can do anything with it.
   const std::wstring data = midiDataLine(m, div);
   if (!data.empty())
      text(rt, fitText(data, area.w - 12, 11.0f), _f_small,
           Rect{area.x + 6, area.y + 49, area.w - 12, 14}, _c_dim);

   // The note map is a plug-in wide switch: the roll shows the file as written, so
   // say what will actually sound.
   const NoteMap &map = _plugin->noteMap();
   if (!map.empty()) {
      const std::wstring mapped = L"played through the note map: " + map.describe(4)
                                  + (map.enabledCount() < map.count()
                                         ? (L"   (" + std::to_wstring(map.count() - map.enabledCount())
                                            + L" off)")
                                         : std::wstring());
      text(rt, fitText(mapped, area.w - 12, 11.0f), _f_small,
           Rect{area.x + 6, area.y + 64, area.w - 12, 14}, _c_accent);
   }
}

// The roll is the whole VIEWER: it shows the notes of the file that is selected
// (or of the arrange clip that is being edited), it takes the selection, the
// dragging of notes and both zoom axes. `RollGeo` is written out here and read
// back by the input code, so painter and hit test can never drift apart.
void Gui::drawPianoRoll(ID2D1RenderTarget *rt, const Rect &area, const MidiData &m) {
   _roll   = RollGeo{};
   _roll_midi = nullptr;
   if (area.w <= 16.0f || area.h <= 18.0f)
      return;

   fillRect(rt, area, brushFor(rt, 0x1B1F27FF));

   int lo = m.keyMin();
   int hi = m.keyMax();
   if (hi < lo) {
      lo = 21; // GM percussion range
      hi = 89;
   }
   lo = std::max(0, lo - 1);
   hi = std::min(127, hi + 1);

   // Zoomed out past "the pattern's own range fits the pane" the roll shows the whole
   // kit: every one of the 128 keys, which is how a drum kit is looked over. The rows
   // keep shrinking from there (down to kRollKeyMin), so a whole kit can be squeezed
   // into a small pane or one key can fill most of a tall one.
   if (_view_all_keys) {
      lo = 0;
      hi = 127;
   }

   const int    keys   = std::max(1, hi - lo + 1);
   const double div    = m.division > 0 ? double(m.division) : 9600.0;
   const double total  = std::max(0.5, m.musicalLengthBeats());
   const double bar_in = std::max(1.0, m.beatsPerBar());
   const float  pad    = 2.0f;

   // ---- the clip window: the VIEWER follows an arrange item, so what the roll
   // shows is the part of the file that item actually plays -------------------
   double window_from = 0.0, window_len = 0.0;
   if (const Clip *sc = shownClip()) {
      window_from = sc->src_offset_beats;
      window_len  = sc->playLen(total);
   }
   if (_edit_clip && !_plugin->state().arrangement.find(_edit_clip))
      _edit_clip = 0; // the item is gone: leave the edit mode
   if (window_len <= 0.0)
      window_len = std::max(0.5, total - (window_from > 0.0 ? window_from : 0.0));
   const double base_beat = window_from > 0.0 ? window_from : 0.0;

   // ---- the vertical axis: one row per key --------------------------------
   double key_px = double(std::max(1.0f, area.h - 2.0f * pad)) / double(keys);
   if (_view_key_px > 0.0)
      key_px = std::max(double(kRollKeyMin), std::min(double(kRollKeyMax), _view_key_px));

   // The key-name gutter is there whenever the pane has the width for it: even
   // with thin rows it is the way to grab a whole key (click = select + hear).
   const float gut     = area.w > 150.0f ? 42.0f : 0.0f;
   const float inner_w = std::max(1.0f, area.w - 2.0f * pad - gut);
   const float inner_h = std::max(1.0f, area.h - 2.0f * pad);
   const float left    = area.x + pad + gut;

   const double content_h = double(keys) * key_px;
   _view_max_scroll       = std::max(0.0, content_h - double(inner_h));
   _view_scroll           = std::min(std::max(0.0, _view_scroll), _view_max_scroll);
   const float row_h      = float(key_px);

   // ---- the horizontal axis: beats, and it can be zoomed as well ----------
   double ppb = inner_w / std::max(0.25, window_len);
   if (_view_ppb > 0.0)
      ppb = std::max(0.5, std::min(600.0, _view_ppb));
   _view_ppb = _view_ppb > 0.0 ? ppb : 0.0; // 0 stays "fit the pane"

   const double visible_beats = double(inner_w) / ppb;
   _view_max_hscroll = std::max(0.0, window_len - visible_beats);
   _view_hscroll     = std::max(0.0, std::min(_view_max_hscroll, _view_hscroll));
   const float  ppb_f = float(ppb);

   RollGeo &geo      = _roll;
   geo.ok            = true;
   geo.body          = Rect{left, area.y + pad, inner_w, inner_h};
   geo.left          = left;
   geo.right         = left + inner_w;
   geo.top           = area.y + pad;
   geo.ppb           = ppb_f;
   geo.row_h         = row_h;
   geo.lo            = lo;
   geo.hi            = hi;
   geo.div           = div;
   geo.beats         = window_len;
   geo.scroll_beats  = base_beat + _view_hscroll;
   geo.scroll_px     = _view_scroll;
   geo.window_from   = base_beat;
   geo.window_len    = window_len;
   geo.editing       = _edit_clip != 0; // only an arrange item has editable notes

   // everything below is clipped to the roll: panning and zooming must not leak
   // into the toolbar or into the neighbouring panes
   rt->PushAxisAlignedClip(D2D1::RectF(left, area.y + pad, area.right() - pad, area.bottom() - pad),
                           D2D1_ANTIALIAS_MODE_ALIASED);

   // the row of a key (the highest key sits at the top) and the x of a beat
   const auto  rowY   = [&](int key) { return float(geo.rowY(key)); };
   const auto  beatX  = [&](double beat) { return left + float(beat - geo.scroll_beats) * ppb_f; };

   // keyboard shading: the C rows are lighter, the accidentals darker
   if (row_h >= 2.5f) {
      for (int key = lo; key <= hi; ++key) {
         const float y = rowY(key);
         if (y + row_h < area.y || y > area.bottom())
            continue;
         const bool black = isBlackKey(key);
         if (!black && (key % 12) != 0)
            continue;
         fillRect(rt, Rect{left, y, inner_w, std::max(1.0f, row_h)},
                  black ? brushFor(rt, 0x15181FFF) : brushFor(rt, 0x242A36FF));
      }
   }

   // the key that was just clicked in the gutter keeps its row lit for a moment:
   // that is the feedback for the "click a key name, hear that note" preview
   if (_peek_key >= lo && _peek_key <= hi && GetTickCount64() < _peek_until)
      fillRect(rt, Rect{left, rowY(_peek_key), inner_w, std::max(1.0f, row_h)},
               brushFor(rt, 0x61AFFC44u));

   // beat + bar grid. The subdivisions are the grid the notes snap to when there is one, so
   // the guide lines stand exactly where a note lands - what you see is where it goes. With
   // the grid switched off the roll falls back to the plain beat divisions of the zoom.
   // A grid line that would be drawn closer than a few pixels to its neighbour is thinned
   // out: a sixty-fourth grid at one pixel per beat is a grey wall, not a guide.
   const double grid_beats = rollGridStep(); // 0 = no grid (the switch is off)
   int          sub        = ppb >= 34.0 ? 4 : (ppb >= 16.0 ? 2 : 1);
   if (grid_beats > 1e-6) {
      int want = int(std::lround(1.0 / grid_beats)); // steps per beat ("1/16" -> 4)
      if (want < 1)
         want = 1; // a bar grid: the bar lines carry it
      if (want > 64)
         want = 64;
      while (want > 1 && ppb / double(want) < 7.0)
         want = (want + 1) / 2;
      sub = want;
   }
   const double first     = geo.scroll_beats - 1.0;
   const double last      = geo.scroll_beats + visible_beats + 1.0;
   const long long bar_every = std::max(1LL, llround(bar_in));
   for (long long b = llround(std::floor(first * double(sub))); double(b) <= last * double(sub); ++b) {
      const double beat = double(b) / double(sub);
      const float  x    = beatX(beat);
      if (x < left - 1.0f)
         continue;
      if (x > left + inner_w)
         break;
      const bool whole    = (b % sub) == 0;
      const bool bar_line = whole && (std::llround(beat) % bar_every) == 0;
      if (!whole && !bar_line && !geo.editing)
         continue;
      fillRect(rt, Rect{x, area.y + pad, 1.0f, inner_h},
               bar_line ? _c_line
                        : (whole ? brushFor(rt, 0x242A36FF) : brushFor(rt, 0x20252FFF)));
   }

   // the edges of the clip window: what is outside of them does not play
   if (shownClip()) {
      for (double edge_beat : {geo.window_from, geo.window_from + geo.window_len}) {
         const float x = beatX(edge_beat);
         if (x < left || x > left + inner_w)
            continue;
         fillRect(rt, Rect{x, area.y + pad, 1.0f, inner_h}, brushFor(rt, 0xE5C07B90u));
      }
   }

   // ---- what the host is playing right now --------------------------------
   // A note that arrived on the plug-in's input (a DAW keyboard, an upstream MIDI effect)
   // lights the whole row of its key for a moment and fades again: the roll answers
   // "which pad was that?" without a track view anywhere near it. The stamps come from the
   // plug-in's heard ring, drained once per timer tick, so a note that came in between two
   // paints is still lit exactly once.
   const unsigned long long now_ms = GetTickCount64();
   for (int key = lo; key <= hi; ++key) {
      const uint32_t tint = heardTint(key, now_ms);
      if (!tint)
         continue;
      const float y = rowY(key);
      if (y + row_h < area.y || y > area.bottom())
         continue;
      fillRect(rt, Rect{left, y, inner_w, std::max(1.0f, row_h)}, brushFor(rt, tint));
   }

   // the notes take the colour of the clip when the file is already placed
   const std::wstring vpath = rollPath();
   uint32_t           color = 0x4FA3D9FF;
   const Clip        *shown = shownClip();
   for (const Clip &c : _plugin->state().arrangement.clips) {
      if (c.path == vpath) {
         color = c.rgba ? c.rgba : color;
         if (shown && c.id == shown->id)
            break; // the shown item wins: it is what the roll is about
      }
   }

   const size_t count = m.notes.size();
   // The subject of the roll is the file **or** one arrange item: the note
   // selection never follows over from one subject to the next.
   const std::wstring subject =
       shown ? (L"item " + std::to_wstring(shown->id) + L" " + vpath) : vpath;
   if (_roll_key != subject) {
      _roll_key = subject;
      _note_sel.clear();
   }
   if (_note_sel.size() != count)
      _note_sel.assign(count, 0); // a different content: start with nothing lit

   for (size_t i = 0; i < count; ++i) {
      const Note  &n = m.notes[i];
      const double  t = n.tick / div;
      if (t < geo.window_from - 0.001 || t > geo.window_from + geo.window_len + 0.001)
         continue;
      const double d = std::max(0.0, n.dur) / div;
      const float  x = beatX(t);
      const float  r = beatX(t + d);
      float        w = std::max(2.0f, r - x);
      if (x + w < left || x > left + inner_w)
         continue;

      const int   k    = std::max(lo, std::min(hi, n.key));
      const float y    = rowY(k) + 1.0f;
      const float vh   = std::max(1.0f, row_h - (row_h > 5.0f ? 2.0f : 0.0f));
      // the force of the hit, straight from the file: the note's own opacity says how hard
      // it was struck. Four coarse steps hid the difference between 60 and 90, so the
      // value runs along the whole range instead.
      const int   v01  = std::max(0, std::min(127, n.vel));
      const bool  lit  = i < _note_sel.size() && _note_sel[i] != 0;
      const uint32_t alpha = uint32_t(0x55 + (long(v01) * 0xA5L) / 127L);

      fillRect(rt, Rect{x, y, w, vh}, brushFor(rt, (color & 0xFFFFFF00u) | alpha));
      if (lit) {
         fillRect(rt, Rect{x, y, w, vh}, brushFor(rt, 0xE5C07B55u));
         frameRect(rt, Rect{x, y, w, vh}, _c_play, 2.0f);
      }
      // A note big enough to read carries its force inside it: which hit was struck hard
      // and which softly is the question the velocity answers.
      if (row_h >= 11.0f && w >= 20.0f) {
         wchar_t vb[8];
         ezSwprintf(vb, 8, L"%d", v01);
         text(rt, vb, _f_small, Rect{x + 2.0f, y + 1.0f, w - 4.0f, row_h - 2.0f},
              v01 > 88 ? brushFor(rt, 0x10151CFFu) : brushFor(rt, 0xFFF2D8C0u));
      }
      // ---- the handles of the note --------------------------------------
      // Three grips, each drawn where the pointer will find it: the strip along the **top**
      // edge is grabbed and dragged up / down for how hard this hit was struck (0.15.1: the
      // bottom edge no longer carries one - it is the edge of the note again), and the two
      // strips at its ends are pulled sideways for its length. The right end takes the end
      // along; the left end (new in 0.15.1) takes the start along and leaves the end where it
      // was, which is the same grip the left end of an arrange clip offers.
      // They are painted on the note the pointer stands on (and on the one being dragged), so
      // the grip one has to catch is visible without every note of a pattern wearing lines.
      // Only a row tall enough for a grabbable middle has the velocity strip at all, and only a
      // note wide enough to keep a body between its two handles has those.
      const bool hot = _hover.kind == EL_VIEW_NOTE && _hover.index == int(i);
      if (geo.editing) {
         if (row_h >= kNoteVelMinRow && vh >= 2.0f * kNoteVelBand) {
            const bool grabbed = _drag == DRAG_NOTE_VEL && _drag_note == int(i);
            if (hot || grabbed) {
               const float bh = std::min(kNoteVelBand, vh * 0.34f);
               fillRect(rt, Rect{x, y, w, bh}, brushFor(rt, grabbed ? 0xF2F5FAD0u : 0xF2F5FA90u));
            }
         }
         const bool sizing = _drag == DRAG_NOTE_SIZE || _drag == DRAG_NOTE_SIZE_L;
         if (hot || sizing) {
            const float gw  = std::max(5.0f, w);          // the very width the hit test works on
            const float zw  = noteLenZoneW(gw);
            const float hw  = std::min(zw, w);            // never over the note that is drawn
            const bool  both = gw >= 2.0f * zw + 3.0f;
            const uint32_t on  = 0xF2F5FAD0u, dim = 0xF2F5FA55u;
            if (both)
               fillRect(rt, Rect{x, y, hw, vh},
                        brushFor(rt, (_drag == DRAG_NOTE_SIZE_L && _drag_note == int(i)) ? on : dim));
            fillRect(rt, Rect{x + w - hw, y, hw, vh},
                     brushFor(rt, (_drag == DRAG_NOTE_SIZE && _drag_note == int(i)) ? on : dim));
         }
      }
      // A note whose key the host just played stands out in the same amber that lights its
      // row, so the eye finds the hit itself and not only the lane it sits in.
      if (heardTint(n.key, now_ms)) {
         fillRect(rt, Rect{x, y, w, vh}, brushFor(rt, 0xF0BE73D0u));
         if (row_h >= 4.0f)
            frameRect(rt, Rect{x, y, w, vh}, brushFor(rt, 0xFFF2D8FFu), 1.0f);
      }

      // the hit box of the note (a couple of pixels generous, a 1 px tall row is
      // still grabbable) - the index is the position inside m.notes
      const float grab_w = std::max(5.0f, w);
      const float grab_h = std::max(4.0f, vh);
      _elems.push_back(
          Elem{EL_VIEW_NOTE, Rect{x, y - (grab_h - vh) * 0.5f, grab_w, grab_h}, int(i), uint64_t(n.key), t});
   }

   // the rubber band of a note selection
   if (_band_active) {
      const float bx = std::min(float(_band_from.x), float(_band_to.x));
      const float by = std::min(float(_band_from.y), float(_band_to.y));
      const float bw = std::abs(float(_band_to.x) - float(_band_from.x));
      const float bh = std::abs(float(_band_to.y) - float(_band_from.y));
      fillRect(rt, Rect{bx, by, bw, bh}, brushFor(rt, 0x61AFFC26u));
      frameRect(rt, Rect{bx, by, bw, bh}, _c_play, 1.0f);
   }

   rt->PopAxisAlignedClip();

   // The key names sit outside the clipped body, and every one of them is a
   // control: a click there selects every note of that key and sounds it.
   if (gut > 0.0f) {
      for (int key = lo; key <= hi; ++key) {
         const float y = rowY(key);
         if (y + row_h < area.y + pad || y > area.bottom() - pad)
            continue;
         const bool black = isBlackKey(key);
         // does this key hold notes at all, and are any of them selected?
         bool holds = false, lit = false;
         for (const Note &n : m.notes) {
            if (n.key != key)
               continue;
            const double t = n.tick / div;
            if (t < geo.window_from - 0.001 || t > geo.window_from + geo.window_len + 0.001)
               continue;
            holds = true;
            break;
         }
         for (size_t i = 0; i < m.notes.size() && !lit; ++i)
            if (m.notes[i].key == key && i < _note_sel.size() && _note_sel[i])
               lit = true;
         const bool hot = _hover.kind == EL_VIEW_KEYROW && _hover.index == key;
         // The gutter lights up as well: that is where the name of a key the host just
         // played is written, so the eye can find the row without hunting the roll.
         const uint32_t heard = heardTint(key, now_ms);

         if ((key % 12) == 0 || hot || lit)
            fillRect(rt, Rect{area.x + pad, y, gut - 2.0f, std::max(1.0f, row_h)},
                     lit ? brushFor(rt, 0x3D4C63FF) : (hot ? brushFor(rt, 0x34404FFF) : brushFor(rt, 0x2A3140FF)));
         if (heard)
            fillRect(rt, Rect{area.x + pad, y, gut - 2.0f, std::max(1.0f, row_h)}, brushFor(rt, heard));

         const bool label = row_h >= 4.0f && (!black || row_h >= 11.0f);
         if (label)
            text(rt, wideFromUtf8(keyName(key)), _f_small,
                 Rect{area.x + pad + 2, y + (row_h > 12.0f ? 1.0f : 0.0f), gut - 6.0f,
                      std::max(1.0f, row_h - 1.0f)},
                 heard ? brushFor(rt, 0xFFF2D8FFu) : ((key % 12) == 0 ? _c_text : _c_dim));
         if (holds && row_h >= 2.0f)
            fillRect(rt, Rect{area.right() - pad - 3.0f, y, 2.0f, std::max(1.0f, row_h - 1.0f)},
                     lit ? _c_play : brushFor(rt, 0x4A5468FF));

         _elems.push_back(Elem{EL_VIEW_KEYROW, Rect{area.x + pad, y, gut - 2.0f, std::max(1.0f, row_h)}, key,
                               uint64_t(key), 0.0});
      }
      fillRect(rt, Rect{left - 1.0f, area.y + pad, 1.0f, inner_h}, _c_line);
   }

   // the vertical scroll bar of a zoomed roll
   if (_view_max_scroll > 1.0) {
      const float bar_x = area.right() - 8.0f;
      const float size  = std::max(18.0f, inner_h * inner_h / float(content_h));
      const float pos   = float(_view_scroll / _view_max_scroll) * (inner_h - size);
      fillRect(rt, Rect{bar_x, area.y + pad + pos, 4.0f, size}, brushFor(rt, 0x59627BFF));
      _elems.push_back(Elem{EL_VIEW_SCROLL, Rect{bar_x - 3.0f, area.y + pad, 10.0f, inner_h}, -1, 0,
                            _view_max_scroll});
   } else {
      _view_scroll = 0.0;
   }

   // the horizontal bar: there whenever the roll is zoomed in on the beat axis
   if (_view_max_hscroll > 0.01) {
      const float bar_y = area.bottom() - pad - 6.0f;
      const float frac  = float(1.0 / std::max(1e-6, window_len / std::max(0.01, visible_beats)));
      const float size  = std::max(18.0f, inner_w * frac);
      const float pos   = float(_view_hscroll / _view_max_hscroll) * (inner_w - size);
      fillRect(rt, Rect{left + pos, bar_y, size, 4.0f}, brushFor(rt, 0x59627BFF));
      _elems.push_back(Elem{EL_VIEW_HSCROLL, Rect{left, bar_y - 3.0f, inner_w, 10.0f}, -1, 0,
                            _view_max_hscroll});
   } else {
      _view_hscroll = 0.0;
   }

   frameRect(rt, area, _c_line, 1.0f);
}

// The beat of the roll's own axis that is sounding right now, or -1 when nothing of this
// pattern is. A preview of a single library file hands its beat over as it is; while the
// arrangement sounds, the beat is taken back into the window of the item the roll shows - the
// ruler, the roll and the ARRANGE view then all speak about the same hit.
double Gui::viewerPlayHeadBeat() const {
   if (!_plugin || !_roll.ok || !_plugin->previewPlaying())
      return -1.0;
   const double pb = _plugin->transport().preview_beat.load();
   if (_plugin->previewSource() == PreviewSource::File)
      return pb;
   if (_plugin->previewSource() != PreviewSource::Arrangement)
      return -1.0;
   const Clip *c = shownClip();
   if (!c)
      return -1.0;
   const double lo = _roll.window_from;
   const double hi = _roll.window_from + _roll.window_len;
   double       at = c->src_offset_beats + (pb - c->start_beat);
   if ((at < lo - 1e-9 || at > hi + 1e-9) && _plugin->expandRepeats()) {
      // the clip is longer than its source: the pattern runs through again under it, and the
      // head belongs to whichever pass is sounding
      const std::shared_ptr<const MidiData> src = _plugin->midiForClip(*c);
      const double len = src ? src->musicalLengthBeats() : 0.0;
      if (len > 1e-6 && lo - at > 1e-9) {
         const double steps = std::floor((lo - at) / len);
         if (steps != 0.0)
            at += steps * len;
      }
   }
   if (at < lo - 1e-9 || at > hi + 1e-9)
      return -1.0;
   return at;
}

// The bar ruler of the VIEWER (0.16.3, moved under the words for 0.16.4): the bars of the
// pattern the roll shows, drawn in the roll's own horizontal mapping so a bar line of the
// strip stands over the same bar line of the roll; the cursor, which walks with the play head
// while that pattern sounds and otherwise stands where a press of the strip put it; and, hard
// against the left edge of the strip, that position said out loud as a bar number.
void Gui::drawViewerRuler(ID2D1RenderTarget *rt, const Rect &ruler, const MidiData &m) {
   if (!_roll.ok || _roll.ppb <= 0.0f)
      return;
   const double bar_in  = m.beatsPerBar() > 0.0 ? m.beatsPerBar() : 4.0;
   const double visible = double(_roll.body.w) / double(_roll.ppb);
   const double from    = _roll.scroll_beats;
   const double to      = from + visible;
   const auto   xOf     = [&](double beat) {
      return _roll.left + float(beat - _roll.scroll_beats) * _roll.ppb;
   };

   // Where this strip stands, in words. It is measured before the bar numbers and drawn last,
   // and it sits hard against the **right hand end** of the strip - over the last bar that is
   // on screen, clear of the number of bar 1, which arrives at the left end the moment the
   // pattern is scrolled to its beginning (0.16.4: left aligned it stood right on that "1").
   const double head = viewerPlayHeadBeat();
   const double mark = (_view_beat >= 0.0) ? _view_beat : _roll.window_from;
   // The cursor of the strip follows the play head while this pattern sounds, the way the
   // ARRANGE cursor does; a press hands it the place to stand at while nothing runs.
   const double cur = head >= 0.0 ? head : mark;
   const double at  = cur;
   const double bfloor = std::floor(at / bar_in);
   wchar_t      pos[48];
   ezSwprintf(pos, 48, L"bar %d +%.2f", int(bfloor + 1.0), at - bfloor);
   const float pw  = std::min(ruler.w - 6.0f, estimateTextWidth(pos, 11.0f) + 12.0f);
   const float r_at = std::min(ruler.right() - 3.0f, _roll.body.right() + 1.0f);
   const Rect  box{r_at - pw, ruler.y + 3.0f, pw, ruler.h - 5};

   fillRect(rt, ruler, brushFor(rt, _theme[TH_RULER_BG]));
   for (double b = std::floor(from / bar_in) * bar_in; b <= to + bar_in; b += bar_in) {
      const float x = xOf(b);
      if (x < _roll.left - 1.0f || x > _roll.body.right() + 1.0f)
         continue;
      fillRect(rt, Rect{x, ruler.y + 2.0f, 1.0f, ruler.h - 2.0f}, _c_line);
      const long long no = std::llround(b / bar_in) + 1;
      // the number of a bar, unless the read-out stands over its place
      if (no >= 1 && x + 40.0f < _roll.body.right() && x + 5.0f < box.x) {
         wchar_t nb[24];
         ezSwprintf(nb, 24, L"%lld", no);
         text(rt, nb, _f_small, Rect{x + 5, ruler.y + 4, 34.0f, ruler.h - 5}, _c_dim);
      }
   }

   // the play head, when this pattern is what is sounding
   if (head >= 0.0) {
      const float hx = xOf(head);
      if (hx >= _roll.left && hx <= _roll.body.right())
         fillRect(rt, Rect{hx, ruler.y, 1.0f, ruler.h}, _c_play);
   }

   // and the cursor itself - the place a press asked to hear from, or the beat that sounds
   const float cx = xOf(cur);
   if (cx >= _roll.left - 1.0f && cx <= _roll.body.right() + 1.0f) {
      ID2D1SolidColorBrush *pen = brushFor(rt, _theme[TH_CURSOR]);
      fillRect(rt, Rect{cx, ruler.y + 1.0f, 1.0f, ruler.h - 1.0f}, pen);
      drawTriangle(rt, rulerMarkRect(cx, ruler), true, false, kRulerMarkTip, pen);
   }

   // the read-out, last, so nothing of it is painted over
   if (box.w > 20.0f) {
      fillRect(rt, box, brushFor(rt, _theme[TH_HEAD]));
      frameRect(rt, box, _c_line, 1.0f);
      text(rt, fitText(pos, box.w - 8.0f, 11.0f), _f_small,
           Rect{box.x + 4, box.y + 1, box.w - 6, box.h - 3}, head >= 0.0 ? _c_play : _c_text);
   }

   _elems.push_back(Elem{EL_VIEW_RULER, ruler, -1, 0, cur});
}

// The ratio of the one arrange item the roll shows (0.16.3): `Clip vel` is the strength of
// that item's hits, and x100% is the untouched value. A library file is no item, so the knob
// is drawn sunk and answers nothing - turning something that could have no effect would be
// the worse promise. (The panning knob that stood to its left until 0.16.4 is gone.)
void Gui::drawViewerItemKnobs(ID2D1RenderTarget *rt, const Rect &area, const Clip *sc) {
   if (!viewerKnobsFit(area))
      return;
   const bool   can = sc != nullptr;
   const double vel = sc ? sc->vel_scale : 1.0;

   const Rect vk = viewerVelKnobRect(area);
   wchar_t    vv[32];
   ezSwprintf(vv, 32, L"Clip vel x%.0f%%", vel * 100.0);

   drawKnob(rt, vk, vel, kItemVelLo, kItemVelHi, can);
   text(rt, vv, _f_small, viewerVelTextRect(area),
        !can ? _c_dim : (std::fabs(vel - 1.0) > 1e-6 ? _c_accent : _c_dim));

   const uint64_t id = can ? sc->id : 0;
   _elems.push_back(Elem{EL_VIEW_VEL_KNOB, vk, -1, id, vel});
   _elems.push_back(Elem{EL_VIEW_VEL_KNOB, viewerVelTextRect(area), -1, id, vel});
}

void Gui::paintViewer(ID2D1RenderTarget *rt) {
   const Rect area = _rc_view;
   fillRect(rt, area, _c_panel);

   // Whether this roll is being edited is the single most important thing to see about it -
   // and it was written only in the little "done" button. The header row wears its own colour
   // of the scheme while notes are being edited (0.15.2, `edit-head`), a reddish band by
   // default that reads from across the room.
   const bool editing_now = rollEditing();
   fillRect(rt, Rect{area.x, area.y, area.w, kHeaderH},
            brushFor(rt, editing_now ? _theme[TH_EDIT_HEAD] : _theme[TH_HEAD]));
   text(rt, L"VIEWER", _f_bold, Rect{area.x + 4, area.y + 3, 74.0f, kHeaderH - 5}, _c_text);

   // ---- the bar ruler of this pane (0.16.3, under the words since 0.16.4) ---
   // The ARRANGE view has had one for ages; the pattern the VIEWER shows only had its bar
   // lines inside the roll, with no word about which bar is sounding and no place to point at
   // for "play it from here". The strip stands between the lines that spell out what the file
   // holds and the roll itself, and its numbers are drawn after the roll, because the two
   // share one horizontal mapping - the roll's - and that only exists once the roll has been
   // laid out.
   const float info_h = viewerInfoH(!_plugin->noteMap().empty());
   const Rect  ruler  = viewerRulerRect(area, info_h);

   // The roll shows one arrange item - the item being edited, or the single item
   // selected in the arrange area - or the library file selected in the tree.
   const std::wstring path    = rollPath();
   const Clip        *sc      = shownClip();
   const bool         editing = editing_now;
   const uint64_t     sid     = sc ? sc->id : 0;

   // A new subject: the roll starts fitted again, and the plug-in says in the log
   // what it is showing now (with its own note count when the item has any).
   if (sid != _shown_id || path != _shown_path) {
      _shown_id    = sid;
      _shown_path  = path;
      _view_ppb    = 0.0; // both axes back to "fits the pane"
      _view_key_px = 0.0;
      _view_all_keys = false; // a new subject starts at its own range, not the whole kit
      _view_hscroll = 0.0;
      _view_scroll  = 0.0;
      if (_plugin) {
         if (sc) {
            const std::shared_ptr<const MidiData> sm = rollShownMidi();
            const double src_len = sm ? sm->musicalLengthBeats() : 0.0;
            _plugin->log(CLAP_LOG_INFO,
                         "gui: the viewer shows arrange item %llu of %s: window %.2f .. %.2f beats, "
                         "notes %d%s",
                         sid, utf8FromWide(path).c_str(), sc->src_offset_beats,
                         sc->src_offset_beats + sc->playLen(src_len), sm ? int(sm->notes.size()) : 0,
                         sc->edited() ? " (its own, in memory)" : "");
         } else if (!path.empty()) {
            _plugin->log(CLAP_LOG_INFO, "gui: the viewer shows the library file %s (read-only)",
                         utf8FromWide(path).c_str());
         }
      }
   }

   // The header buttons, right to left: "fit" | the vertical zoom of the key rows
   // ("\u2195-" / "\u2195+") | "-" "+" (the beat zoom) | "x note" "+ note" | "done".
   // The placement buttons are NOT here any more: "+ place" and "+ copy" sit in the
   // ARRANGE header, which is the area they actually change.
   // Editing is only ever possible for an item
   // placed in the ARRANGE area (double-click it there, or select one and press
   // "edit"), so the button reads "done" while that is the case and is enabled as
   // soon as one item is shown - the library files are read-only by design.
   const bool has_midi = !path.empty();
   struct HeadBtn {
      Rect          r;
      const wchar_t *label;
      ElemKind      kind;
      bool          on;
      bool          enabled;
      uint32_t      tint = 0; // a button kept in its own colour (0.16.2: "done")
   };
   const HeadBtn head[] = {
       {viewerFitRect(area), L"fit", EL_VIEW_ZOOM_FIT,
        _view_ppb <= 0.0 && _view_key_px <= 0.0, has_midi},
       {viewerKeyZoomInRect(area), L"\u2195+", EL_VIEW_KEY_ZOOM_IN, false, has_midi},
       {viewerKeyZoomOutRect(area), L"\u2195-", EL_VIEW_KEY_ZOOM_OUT, false, has_midi},
       {viewerZoomInRect(area), L"+", EL_VIEW_ZOOM_IN, false, has_midi},
       {viewerZoomOutRect(area), L"-", EL_VIEW_ZOOM_OUT, false, has_midi},
       {viewerNoteDelRect(area), L"x note", EL_VIEW_NOTE_DEL, false, editing && selectedNoteCount() > 0},
       {viewerNoteAddRect(area), L"+ note", EL_VIEW_NOTE_ADD, false, editing || sc != nullptr},
       // "done" is the way out of an edit, so it wears the scheme's `done` colour - a warm
       // yellow that stands out of the reddish header band it sits in. "edit" is a plain
       // button: nobody needs to be led towards starting.
       {viewerEditRect(area), editing ? L"done" : L"edit", EL_VIEW_EDIT, editing,
        editing || sc != nullptr, editing ? _theme[TH_DONE] : 0u},
   };
   for (const HeadBtn &b : head) {
      const bool hot = _hover.kind == b.kind;
      drawButton(rt, b.r, b.label, hot || b.on, b.enabled,
                 b.tint ? (hot ? themeShiftLightness(b.tint, 0.20) : b.tint) : 0u);
      _elems.push_back(Elem{b.kind, b.r, -1, 0, 0.0});
   }

   // ---- the grid the notes snap to ---------------------------------------
   // "snap" is the switch, the button beside it names the grid and cycles through the places
   // on the beat (bar, 1/2, ... 1/64). The roll draws its guide lines at exactly these
   // places, so the grid can be seen and does not have to be remembered; a note added or
   // dragged lands on it unless `Shift` is held. With the switch off the notes go where the
   // pointer is put - which is what a swung or human feel pattern asks for. A **right click**
   // on either of the two puts the whole list on the screen (0.16.2), so a division can be
   // picked at once instead of walked around.
   // The pair is only there when the pane is wide enough for it. Since 0.16.4 it answers
   // **without** an edit being open: the bar strip over the roll catches a press on the very
   // same grid, so the grid has to be switchable while the pattern is only being listened to.
   // Editing a note works exactly as before.
   if (viewerSnapFits(area)) {
      const int  div    = _plugin->rollSnapDiv();
      const bool active = _plugin->rollSnapOn();
      const bool can    = has_midi;
      const Rect sr     = viewerSnapRect(area);
      const Rect dr     = viewerSnapDivRect(area);
      drawButton(rt, sr, L"snap", active, can);
      drawButton(rt, dr, rollSnapName(div), active, can);
      _elems.push_back(Elem{EL_VIEW_SNAP, sr, -1, 0, active ? 1.0 : 0.0});
      _elems.push_back(Elem{EL_VIEW_SNAP_DIV, dr, div, 0, 0.0});
   }

   if (!path.empty()) {
      // What this roll is showing, and what may be done with it: the notes of an
      // arrange item live in memory and belong to that item alone, a library file
      // is read-only. The two pieces are measured separately so neither one is cut
      // off (the estimate for the leaf name gets its own box).
      const float        left   = area.x + 84.0f;
      const float        budget = std::max(40.0f, viewerBtnLeft(area) - left - 12.0f);
      const std::wstring leaf   = leafOf(path);
      std::wstring       mode;
      if (editing)
         mode = L"being edited - its own notes, in memory";
      else if (sc) {
         wchar_t at[32];
         ezSwprintf(at, 32, L"%.2f", sc->start_beat);
         mode = std::wstring(L"arrange item at beat ") + at
                + (sc->edited() ? L" - its own notes, in memory" : L" - plays this window of the file");
      } else
         mode = L"library file (read-only)";
      const float leaf_w = std::min(budget, estimateTextWidth(leaf, 13.0f) + 10.0f);
      text(rt, fitText(leaf, leaf_w, 13.0f), _f_norm, Rect{left, area.y + 3, leaf_w, kHeaderH - 5},
           sc ? _c_play : _c_accent);
      if (budget - leaf_w > 30.0f)
         text(rt, fitText(mode, budget - leaf_w, 11.0f), _f_small,
              Rect{left + leaf_w, area.y + 5, budget - leaf_w, kHeaderH - 7},
              sc ? _c_play : _c_dim);
   }

   if (path.empty()) {
      _roll = RollGeo{}; // nothing shown: the ruler has no mapping to line itself up with
      text(rt, L"double-click a .mid file in the library to hear it, then press \"+ place\" in the ARRANGE header (or drag it into the arrange area)",
           _f_norm, Rect{area.x + 12, area.y + kHeaderH + 14, area.w - 24, 40}, _c_dim);
      _elems.push_back(Elem{EL_VIEW_BODY, area, -1, 0, 0.0});
      return;
   }

   // the notes behind the roll: this clip's own copy while an arrange item is
   // being edited, otherwise the library file itself (read-only)
   const std::shared_ptr<const MidiData> m = rollShownMidi();
   if (!m || m->notes.empty()) {
      _roll = RollGeo{}; // ... and the ruler of an unreadable file stays empty
      const std::wstring msg = !m ? L"the file cannot be read"
                                  : (m->error.empty() ? L"this file holds no note" : wideFromUtf8(m->error));
      text(rt, msg, _f_norm, Rect{area.x + 12, area.y + kHeaderH + 14, area.w - 24, 40},
           brushFor(rt, 0xE06C75FF));
      _elems.push_back(Elem{EL_VIEW_BODY, area, -1, 0, 0.0});
      return;
   }

   drawInfoLines(rt, Rect{area.x, area.y + kHeaderH, area.w, info_h}, *m, path);

   // the note list at the bottom of this pane was dropped: the piano roll now
   // takes the whole remaining height and handles zoom / panning itself
   const float top  = area.y + kHeaderH + info_h + kViewRulerH + 2.0f;
   const float rest = std::max(40.0f, area.bottom() - top - 26.0f);

   const Rect roll{area.x + 8, top, std::max(60.0f, area.w - 18), std::max(40.0f, rest)};
   drawPianoRoll(rt, roll, *m);
   if (_roll.ok)
      _roll_midi = m; // the input code reads the same notes back through this
   // The pane's own grab area is the whole pane, not only the roll: a press anywhere that is
   // not a control (the information block over the roll, the strip under it) carries the shown
   // pattern out - into the arrange area or to the DAW. Every control inside the pane ranks
   // above this one, so none of them is stolen: the bar strip, the knobs, the scroll bars, the
   // key names and the notes themselves answer where they are drawn.
   _elems.push_back(Elem{EL_VIEW_BODY, area, -1, 0, 0.0});

   // The strip above and the knob under the roll can only be laid out once the roll is
   // there: the strip shares the roll's mapping, and the knob stands in the strip's row.
   drawViewerRuler(rt, ruler, *m);
   drawViewerItemKnobs(rt, area, sc);

   // ---- what the knobs of this window say about these notes ----------
   // The knob at the top of the window works on every note this plug-in sends; the one below
   // the roll works on the one arrange item the roll shows (0.16.3). The line says both, so the
   // roll still tells what is going to sound.
   wchar_t hint[512];
   std::wstring src_note;
   if (sc)
      src_note = sc->edited() ? std::wstring(L" (this item's own notes, in memory)")
                              : std::wstring(L" (the arrange item plays this part of the file)");
   else
      src_note = L" (library file, read-only)";
   ezSwprintf(hint, 512,
                 L"%d notes%s, %d selected   Ctrl+wheel = the beats, \u2195- / \u2195+ (or Alt+wheel) = the rows, "
                 L"drag across the key names = hear them one by one   the strip above plays from where it is "
                 L"clicked   `Clip vel` under the roll is this item's (x%.0f%%), `Global vel` at the top "
                 L"of the window every note this plug-in sends (x%.0f%%)%s",
                 int(m->notes.size()), src_note.c_str(), selectedNoteCount(),
                 sc ? sc->vel_scale * 100.0 : 100.0,
                 _plugin->midiVelRatio() * 100.0,
                 editing ? L"   double-click adds a note, drag it moves it, drag either end its "
                          L"length, drag its top edge its velocity, \"snap\" = the grid"
                         : (sc ? L"   \"edit\" (or double-click the item) changes these notes"
                               : L"   double-click an ARRANGE item to edit its notes"));
   const bool  knobs_here = viewerKnobsFit(area);
   const float hint_w = std::max(60.0f,
                                 (knobs_here ? viewerKnobsLeft(area) : area.right() - 8.0f)
                                     - (area.x + 8.0f));
   text(rt, fitText(hint, hint_w, 11.0f), _f_small, Rect{area.x + 8, area.bottom() - 17, hint_w, 14},
        _c_dim);
}

// ------------------------------------------------------------------ arrange
void Gui::paintArrange(ID2D1RenderTarget *rt) {
   const Rect      area  = _rc_arrange;
   Arrangement    &arr   = _plugin->arrangement();
   const double    bar_in = barBeats();

   fillRect(rt, area, _c_panel);
   fillRect(rt, Rect{area.x, area.y, area.w, kHeaderH}, _c_head);
   // The word that owns the play button is lit in its own colour of the scheme (0.15.2): two
   // panes hold something that can be played, and the window has to say which one ▶ takes.
   // Clicking the word is the hand that switches it, so it is an element of its own.
   const int subject = playSubject();
   text(rt, L"ARRANGE", _f_bold, paneHeadRect(area),
        subject == kHeadArrange ? brushFor(rt, _theme[TH_SUBJECT]) : _c_text);
   _elems.push_back(Elem{EL_PANE_HEAD, paneHeadRect(area), kHeadArrange, 0, 0.0});

   // All of the header's commands sit at its LEFT end, in the order they are used, in three
   // groups:
   //   <<   <   ▶   >   >>   loop   snap 1/8  |  + place  + copy  - del  / split  mute  |  select all
   // The first group is the view's own transport - the cursor home ("<<" was "bar 1"), one
   // step of the grid back and forth, this view playing, the cursor to the last item, the loop
   // range of the ruler switched on and off, and the grid those drags land on. "snap" came down
   // from the toolbar in 0.15.2 and stands to the right of "loop" since 0.16.2: both of them
   // decide what happens in the ruler and the lane area under it, so they belong in one group.
   // "+ place" / "+ copy" used to sit in the VIEWER header; they belong here, because
   // this is the area they change. "- del", "/ split" and "select all" are what "remove",
   // "cut" and "all" were called: the mark in front says what the button does to the
   // selection, and "select all" spells itself out instead of being an abbreviation.
   const bool show_nav  = arrangeNavFits(area);     // the view's own transport row
   const bool show_cmd  = arrangeCommandsFit(area); // what the selection is done with
   const bool show_snap = arrangeSnapFits(area);    // the grid those drags land on

   wchar_t head[320];
   ezSwprintf(head, 320, L"%d clips (%d selected)   end %.1f bars   %.0f px/beat   snap %s   %s   %s",
                 int(arr.clips.size()), arr.selectedCount(), arr.endBeat() / bar_in, arr.px_per_beat,
                 arrangeSnapName(std::max(0, std::min(kArrSnapItemCount - 1, _plugin->snapMode()))),
                 _plugin->expandRepeats() ? L"repeats on" : L"trim only",
                 _plugin->followHost() ? L"DAW sync" : L"manual play");
   // the read-out sits to the right of the row of buttons
   const int   last_grp = show_cmd ? ARR_BTN_ALL : (show_snap ? ARR_BTN_SNAP : (show_nav ? ARR_BTN_LOOP : -1));
   const float head_x   = last_grp >= 0 ? (arrangeButtonsEnd(area, last_grp) + 14.0f) : (area.x + kArrHeadX0);
   const float head_w = std::max(40.0f, area.right() - 10.0f - head_x);
   text(rt, fitText(head, head_w, 11.0f), _f_small, Rect{head_x, area.y + 5, head_w, kHeaderH - 6},
        _c_dim);

   // Mouse only arrange commands. A DAW keeps the keyboard focus in its own
   // window, so Del / Ctrl+A / M may never reach this plug-in: these buttons give
   // the same commands by click, and they are hit tested above the panes below.
   if (show_nav) {
      // ---- the view's own transport: "<< < ▶ > >> loop  snap 1/8" ---------------------
      // "<<" is what "bar 1" was called: the view and the insert marker back to the beginning.
      // "<" / ">" step the marker along the snap grid, ">>" carries marker and view to the last
      // place an item sits, ▶ plays this view (the toolbar's ▶ takes whatever its subject is;
      // this one says which view it means), "loop" is the switch of the ruler's range, and
      // "snap" next to it is the grid all of that lands on - to the right of "loop" since
      // 0.16.2, because both of them work on the ruler and the lanes under it.
      // "+ loop" and "x loop" are gone: the first press of "loop" takes a range from the
      // selection, and dragging an end of the band inside one step of the grid takes it away.
      const bool can_place = !_plugin->viewerPath().empty();
      const bool can_copy  = shownClip() != nullptr;
      const Rect b_place   = arrangeButtonRect(area, ARR_BTN_PLACE);
      const Rect b_copy    = arrangeButtonRect(area, ARR_BTN_COPY);

      // the 1 px line in the gap of each group, as tall as the buttons it separates
      auto sep = [&](int index) {
         const Rect ref = arrangeButtonRect(area, index);
         fillRect(rt, Rect{arrangeSepX(area, index), ref.y - 3.0f, 1.0f, ref.h + 6.0f}, _c_line);
      };

      const bool playing_arr = _plugin->previewPlaying()
                               && _plugin->previewSource() == PreviewSource::Arrangement;
      const bool has_clips   = !arr.clips.empty();
      const bool has_range   = loopEnd() > loopStart() + 1e-9;

      const Rect b_start = arrangeButtonRect(area, ARR_BTN_START);
      const Rect b_left  = arrangeButtonRect(area, ARR_BTN_LEFT);
      const Rect b_play  = arrangeButtonRect(area, ARR_BTN_PLAY);
      const Rect b_right = arrangeButtonRect(area, ARR_BTN_RIGHT);
      const Rect b_end   = arrangeButtonRect(area, ARR_BTN_END);
      const Rect b_loop  = arrangeButtonRect(area, ARR_BTN_LOOP);
      drawButton(rt, b_start, L"<<", _hover.kind == EL_ARR_START, true);
      drawButton(rt, b_left, L"<", _hover.kind == EL_ARR_STEP_LEFT, true);
      // ▶ wears the same icon as the toolbar's play button - the mark, not the word for it -
      // and the stop square while the arrangement sounds, so the row says where it stands.
      drawButton(rt, b_play, L"", playing_arr, has_clips);
      if (playing_arr)
         fillRect(rt, Rect{b_play.x + b_play.w * 0.5f - 5.0f, b_play.y + b_play.h * 0.5f - 5.0f, 10.0f, 10.0f},
                  _c_play);
      else
         drawTriangle(rt, b_play, true, true);
      drawButton(rt, b_right, L">", _hover.kind == EL_ARR_STEP_RIGHT, true);
      drawButton(rt, b_end, L">>", _hover.kind == EL_ARR_GOTO_END, has_clips);
      drawButton(rt, b_loop, L"loop", loopOn(), has_range || has_clips);
      _elems.push_back(Elem{EL_ARR_START, b_start, -1, 0, 0.0});
      _elems.push_back(Elem{EL_ARR_STEP_LEFT, b_left, -1, 0, 0.0});
      _elems.push_back(Elem{EL_ARR_PLAY, b_play, -1, 0, 0.0});
      _elems.push_back(Elem{EL_ARR_STEP_RIGHT, b_right, -1, 0, 0.0});
      _elems.push_back(Elem{EL_ARR_GOTO_END, b_end, -1, 0, 0.0});
      _elems.push_back(Elem{EL_ARR_LOOP_TOGGLE, b_loop, -1, 0, 0.0});

      // "snap": the grid this view snaps its drags to, standing to the right of "loop" (0.16.2)
      // inside the transport group. A press steps it on (off / bar / 1/2 / 1/4 / 1/8); a **right
      // click** puts the whole list on the screen so one of them can be picked at once. The same
      // height as the buttons beside it.
      if (show_snap) {
         const int  snap_mode = _plugin->snapMode();
         const Rect b_snap    = arrangeButtonRect(area, ARR_BTN_SNAP);
         drawButton(rt, b_snap,
                    std::wstring(L"snap ")
                        + arrangeSnapName(std::max(0, std::min(kArrSnapItemCount - 1, snap_mode))),
                    snap_mode > 0);
         _elems.push_back(Elem{EL_BTN_SNAP, b_snap, -1, 0, double(snap_mode)});
      }

      const int n_all = int(arr.clips.size());
      const int n_sel = arr.selectedCount();
      int       n_muted = 0;
      for (const Clip &c : arr.clips)
         if (c.selected && c.muted)
            ++n_muted;

      // cut needs exactly one selected clip and the cursor inside it
      uint64_t  cut_id = 0;
      bool      cut_ok = false;
      if (const Clip *one = arr.onlySelected()) {
         cut_id               = one->id;
         // the clip's own note data (its copy once edited, else the library file)
         const auto  src      = _plugin->midiForClip(*one);
         const double src_len = src ? src->musicalLengthBeats() : 0.0;
         cut_ok               = src_len > 0.0 && arr.canSplit(cut_id, _insert_beat, src_len);
      }

      // ---- the commands of the selection, then "select all", then the grid ----------
      // "+ place" / "+ copy" put something into the area, "- del" / "/ split" / "mute" do
      // something to what is selected; "select all" stands in a group of its own because it
      // is what decides the three before it have anything to work on. "/ cut" is "/ split"
      // now: the button splits one item in two, it never takes anything out.
      if (show_cmd) {
         sep(ARR_BTN_PLACE);
         const Rect b_del  = arrangeButtonRect(area, ARR_BTN_DEL);
         const Rect b_cut  = arrangeButtonRect(area, ARR_BTN_CUT);
         const Rect b_mute = arrangeButtonRect(area, ARR_BTN_MUTE);
         const Rect b_all  = arrangeButtonRect(area, ARR_BTN_ALL);
         drawButton(rt, b_place, L"+ place", _hover.kind == EL_ARR_PLACE, can_place);
         drawButton(rt, b_copy, L"+ copy", _hover.kind == EL_ARR_COPY, can_copy);
         drawButton(rt, b_del, L"- del", _hover.kind == EL_ARR_REMOVE, n_sel > 0);
         drawButton(rt, b_cut, L"/ split", _hover.kind == EL_ARR_CUT, cut_ok);
         drawButton(rt, b_mute, L"mute", n_sel > 0 && n_muted == n_sel, n_sel > 0);
         _elems.push_back(Elem{EL_ARR_PLACE, b_place, -1, 0, 0.0});
         _elems.push_back(Elem{EL_ARR_COPY, b_copy, -1, 0, 0.0});
         _elems.push_back(Elem{EL_ARR_REMOVE, b_del, -1, 0, 0.0});
         _elems.push_back(Elem{EL_ARR_CUT, b_cut, -1, cut_id, _insert_beat});
         _elems.push_back(Elem{EL_ARR_MUTE, b_mute, -1, 0, 0.0});
         sep(ARR_BTN_ALL);
         drawButton(rt, b_all, L"select all", n_all > 0 && n_sel == n_all, n_all > 0);
         _elems.push_back(Elem{EL_ARR_SELALL, b_all, -1, 0, 0.0});
      }
   }

   const float  ruler_y = area.y + kHeaderH;
   const Rect   ruler{area.x, ruler_y, area.w, kRulerH};
   fillRect(rt, ruler, brushFor(rt, _theme[TH_RULER_BG]));

   const float  ppf    = std::max(1.0f, float(arr.px_per_beat)); // pixels per beat
   // How far the view may run sideways: the material ends where the last item does (the loop
   // band and the insert marker count too), and a quarter of the screen should still hold
   // something of it. A view the wheel carried past that stays where the wheel left it; the
   // bar under the lane area shows the reach and can carry the view back.
   const double visible0 = double(area.w) / double(ppf);
   const double material = std::max({arr.endBeat(), loopEnd(), _insert_beat});
   _arrange_max_hscroll  = std::max(std::max(0.0, material - visible0 * 0.25), arr.view_beat);
   const double v0     = arr.view_beat;
   const double v1     = v0 + double(area.w) / double(ppf);
   const double first_bar_start = std::floor(v0 / bar_in) * bar_in;

   for (double b = first_bar_start; b <= v1 + bar_in; b += bar_in) {
      const float x = arrangeXOfBeat(b);
      if (x < area.x - 1.0f || x > area.right() + 1.0f)
         continue;
      fillRect(rt, Rect{x, ruler.y, 1.0f, ruler.h}, _c_line);
      const int bar_no = int(std::llround(b / bar_in)) + 1;
      wchar_t   nb[24];
      ezSwprintf(nb, 24, L"%d", bar_no);
      text(rt, nb, _f_small, Rect{x + 4, ruler.y + 2, 42.0f, ruler.h - 3}, _c_dim);
   }

   // ---- the loop range of the ARRANGE view -------------------------------
   // A band along the lower edge of the ruler, from the left end of the range to its
   // right one. Its middle can be dragged (moves the whole range) and its two ends can
   // be pulled (resize it); the header carries the button that switches the range on
   // and off. A range that is switched off is drawn in the plain line colour, so it is
   // visible but plainly does nothing.
   float loop_xa = -1e30f, loop_xb = -1e30f;
   bool  loop_on = false;
   {
      const double la = loopStart(); // Gui's own numbers: they carry a drag in progress
      const double lb = loopEnd();
      if (lb > la + 1e-9) {
         const float xa = arrangeXOfBeat(la), xb = arrangeXOfBeat(lb);
         loop_on = loopOn();
         ID2D1SolidColorBrush *fill =
             brushFor(rt, loop_on ? themeShiftLightness(_theme[TH_ACCENT], -0.55)
                                  : themeShiftLightness(_theme[TH_HEAD], 0.10));
         ID2D1SolidColorBrush *edge = brushFor(rt, loop_on ? _theme[TH_ACCENT] : _theme[TH_LINE]);
         if (xb > area.x && xa < area.right()) {
            const float cx = std::max(xa, area.x), cy = std::min(xb, area.right());
            fillRect(rt, Rect{cx, loopBandY(ruler), cy - cx, kLoopBandH}, fill);
            frameRect(rt, Rect{cx, loopBandY(ruler), cy - cx, kLoopBandH}, edge, 1.0f);
            // the two ends: a handle a little wider than the band is deep, standing 3 points
            // over the band's top edge - what a press grabs and what one drags to resize the
            // range. Its grab box is exactly this painted handle (0.16.2): the same rectangle
            // loopEdgeRect hands to the hit test.
            fillRect(rt, Rect{xa - 3.0f, loopBandY(ruler) - kLoopEdgeUp, 6.0f, kLoopBandH + kLoopEdgeUp}, edge);
            fillRect(rt, Rect{xb - 3.0f, loopBandY(ruler) - kLoopEdgeUp, 6.0f, kLoopBandH + kLoopEdgeUp}, edge);
            _elems.push_back(Elem{EL_ARR_LOOP_EDGE_L, loopEdgeRect(ruler, xa), -1, 0, la});
            _elems.push_back(Elem{EL_ARR_LOOP_EDGE_R, loopEdgeRect(ruler, xb), -1, 0, lb});
            if (xb - xa > 2.0f * kLoopEdgeW + 6.0f)
               _elems.push_back(
                   Elem{EL_ARR_LOOP_BAND, loopBandRect(ruler, xa + kLoopEdgeW, xb - kLoopEdgeW), -1, 0, la});
            loop_xa = xa;
            loop_xb = xb;
         }
      }
   }

   // The lane area stops short of the horizontal bar and the hint line under it (0.16.0), so
   // a clip is never painted under the bar and the bar is never where a clip can be grabbed.
   const Rect body = arrangeBodyRect(area);
   fillRect(rt, body, brushFor(rt, _theme[TH_ROLL_BG]));

   if (ppf >= 7.0f) {
      for (double b = std::floor(v0); b <= v1 + 1.0; b += 1.0) {
         const float x = arrangeXOfBeat(b);
         if (x < area.x || x >= area.right())
            continue;
         const bool bar_line = std::fabs(b - std::round(b / bar_in) * bar_in) < 1e-6;
         fillRect(rt, Rect{x, body.y, 1.0f, body.h}, bar_line ? _c_line
                                                             : brushFor(rt, themeShiftLightness(_theme[TH_ROLL_BG], 0.07)));
      }
   } else {
      for (double b = first_bar_start; b <= v1 + bar_in; b += bar_in) {
         const float x = arrangeXOfBeat(b);
         if (x < area.x || x >= area.right())
            continue;
         fillRect(rt, Rect{x, body.y, 1.0f, body.h}, _c_line);
      }
   }

   // The range carried down through the body: a soft wash over the part that loops and
   // a line at each end, so the range can be read against the clips and not only
   // against the ruler.
   if (loop_xb > -1e29f) {
      const float cx = std::max(loop_xa, body.x), cy = std::min(loop_xb, body.right());
      if (cy > cx) {
         ID2D1SolidColorBrush *wash =
             brushFor(rt, loop_on ? themeShiftLightness(_theme[TH_ACCENT], -0.85) : 0x00000000);
         if (loop_on)
            fillRect(rt, Rect{cx, body.y, cy - cx, body.h}, wash);
         ID2D1SolidColorBrush *edge = brushFor(rt, loop_on ? _theme[TH_ACCENT] : _theme[TH_LINE]);
         if (loop_xa >= body.x && loop_xa <= body.right())
            fillRect(rt, Rect{loop_xa, body.y, 1.0f, body.h}, edge);
         if (loop_xb >= body.x && loop_xb <= body.right())
            fillRect(rt, Rect{loop_xb, body.y, 1.0f, body.h}, edge);
      }
   }

   // The lanes never shrink below kMinLaneH: a thin lane cannot be grabbed, and
   // that is what made the clips impossible to move in a small plug-in window.
   // When they do not fit, the lane area scrolls (shift + wheel or its bar).
   const int    lanes            = std::max(1, arr.assignLanes(body.w));
   const float  lane_h           = std::max(kMinLaneH, body.h / float(lanes));
   const double lane_all         = double(lanes) * double(lane_h);
   _arrange_max_scroll           = std::max(0.0, lane_all - double(body.h));
   _arrange_scroll               = std::max(0.0, std::min(_arrange_max_scroll, _arrange_scroll));
   const float  lane_scroll      = float(_arrange_scroll);

   rt->PushAxisAlignedClip(D2D1::RectF(body.x, body.y, body.right(), body.bottom()),
                           D2D1_ANTIALIAS_MODE_ALIASED);
   for (int l = 1; l < lanes; ++l) {
      const float y = body.y + float(l) * lane_h - lane_scroll;
      if (y <= body.y || y >= body.bottom())
         continue;
      fillRect(rt, Rect{body.x, y, body.w, 1.0f}, brushFor(rt, 0x2A3040FF));
   }

   const TransportMirror &tr = _plugin->transport();

   for (const Clip &c : arr.clips) {
      // what this clip plays: its own notes once it has been edited, otherwise the
      // library file (which stays untouched and is shared through the cache)
      const std::shared_ptr<const MidiData> src = _plugin->midiForClip(c);
      const double src_len = (src && src->musicalLengthBeats() > 0.0) ? src->musicalLengthBeats() : 4.0;
      const double len     = c.length_beats > 0.0 ? c.length_beats : src_len;
      const double end     = c.start_beat + len;

      const float xa = arrangeXOfBeat(c.start_beat);
      const float xb = arrangeXOfBeat(end);
      if (xb < area.x - 4.0f || xa > area.right() + 4.0f)
         continue; // completely scrolled away

      const int   lane = arr.laneOf(c.id);
      const float y    = body.y + float(lane) * lane_h + 1.0f - lane_scroll;
      const float h    = std::max(9.0f, lane_h - 3.0f);
      const Rect  raw{xa, y, std::max(3.0f, xb - xa), h};

      // Both the painting and the hit areas are clamped to the lane area, so a
      // clip scrolled out of sight cannot swallow a click on the ruler or on the
      // clips that are visible.
      const float hx0 = std::max(raw.x, body.x);
      const float hy0 = std::max(raw.y, body.y);
      const float hx1 = std::min(raw.right(), body.right());
      const float hy1 = std::min(raw.bottom(), body.bottom());
      const Rect  clip{hx0, hy0, std::max(1.0f, hx1 - hx0), std::max(1.0f, hy1 - hy0)};
      if (raw.bottom() < body.y || raw.y > body.bottom())
         continue; // fully above / below the lane area

      const bool hovered = _hover.kind == EL_ARR_CLIP && _hover.id == c.id;

      uint32_t base = c.rgba ? c.rgba : paletteColor(0);
      base = (base & 0xFFFFFF00u) | (c.muted ? 0x38u : (c.selected ? 0xE8u : 0xB4u));
      fillRect(rt, clip, brushFor(rt, base));

      // a mini piano roll inside the clip when there is room for it: the window this
      // clip really plays is walked, **repeats included**. A clip that was stretched
      // past the length of its source therefore does not go blank - the pattern is
      // laid under it once more (and the `x1.50` badge says how many times over).
      // With "trim only" (the `repeats` switch off) the source ends where it ends.
      if (src && clip.w > 22.0f && ppf >= 3.0f && clip.h >= 8.0f) {
         const int    lo    = src->keyMin();
         const int    hi    = src->keyMax();
         const int    span  = std::max(1, hi - lo);
         const double sdiv  = src->division > 0 ? double(src->division) : 9600.0;
         const uint32_t ink = c.muted ? 0x0F121820u : 0x12161DE0u;
         forEachNoteInClipWindow(*src, c.src_offset_beats, len, _plugin->expandRepeats(),
                                 [&](double t, const Note &n) {
            const float nx = clip.x + float(t) * ppf;
            if (nx > clip.right() + 2.0f)
               return; // past the painted part of this clip
            float nw = float(std::max(0.0, n.dur) / sdiv) * ppf;
            if (nw < 1.0f)
               nw = 1.0f;
            const float ny = clip.y + (1.0f - float(n.key - lo) / float(span)) * (clip.h - 3.0f) + 1.0f;
            fillRect(rt, Rect{nx, ny, nw, 1.0f}, brushFor(rt, ink));
         });
      }

      const std::wstring label = c.label.empty() ? leafOf(c.path) : c.label;
      wchar_t            rb[40];
      rb[0]           = 0;
      float           rw = 0.0f;
      const bool      cut = c.length_beats > 0.0 && std::fabs(len - src_len) > 0.01;
      if (cut) {
         if (len > src_len)
            ezSwprintf(rb, 40, L"x%.2f", len / src_len);
         else
            ezSwprintf(rb, 40, L"trim %.2f", len);
         rw = estimateTextWidth(rb, 11.0f);
      }

      const float lw = estimateTextWidth(label, 11.0f);
      if (clip.h >= 12.0f) {
         // the label and the length badge must not run into each other
         if (lw + rw + 18.0f <= clip.w) {
            text(rt, label, _f_small, Rect{clip.x + 4, clip.y + 2, clip.w - 10, std::min(14.0f, clip.h - 3)},
                 brushFor(rt, 0x14171FFF));
         } else if (cut && rw + 10.0f <= clip.w) {
            text(rt, label, _f_small, Rect{clip.x + 4, clip.y + 2, clip.w - rw - 14, std::min(14.0f, clip.h - 3)},
                 brushFor(rt, 0x14171FFF));
         }
      }
      if (cut && rw + 10.0f <= clip.w && clip.h >= 12.0f)
         text(rt, rb, _f_small, Rect{clip.right() - rw - 5, clip.y + 2, rw + 2, 13}, brushFor(rt, 0x14171FFF));

      // A clip that carries its **own** notes (edited in the roll) says so: the
      // library file it came from is untouched, and so is every other clip of it.
      // The way to keep these notes is EXPORT / DRAG / COPY.
      if (c.edited()) {
         fillRect(rt, Rect{clip.x + 3.0f, clip.bottom() - (clip.h >= 12.0f ? 11.0f : 5.0f),
                           clip.w >= 70.0f ? 8.0f : 5.0f, clip.h >= 12.0f ? 8.0f : 5.0f},
                  brushFor(rt, 0xE5C07BE0u));
         if (clip.w >= 70.0f && clip.h >= 14.0f) {
            const std::wstring own = L"own notes (memory)";
            const float        ow  = estimateTextWidth(own, 11.0f);
            if (ow + 16.0f < clip.w)
               text(rt, own, _f_small, Rect{clip.x + 14.0f, clip.bottom() - 13.0f, ow + 6.0f, 12.0f},
                    brushFor(rt, 0x14171FA0u));
         }
      }

      if (c.selected)
         frameRect(rt, clip, _c_text, 2.0f);
      else if (hovered)
         frameRect(rt, clip, _c_accent, 1.0f);

      // the grab zone at the right edge, used to change the clip length
      fillRect(rt, Rect{clip.right() - 3.0f, clip.y, 3.0f, clip.h},
               brushFor(rt, c.rgba ? c.rgba : paletteColor(0)));

      // ... and the same at the left edge: pulling it left makes the clip longer
      // while its right end stays put, and the source then loops under the clip
      // (the hatched strip says "this part repeats").
      {
         const float lhw = std::min(7.0f, std::max(3.0f, clip.w * 0.12f));
         fillRect(rt, Rect{clip.x, clip.y, lhw, clip.h}, brushFor(rt, 0x14171F70u));
         if (clip.h >= 10.0f && lhw >= 4.0f) {
            ID2D1SolidColorBrush *ink = brushFor(rt, 0xF2F2F280u);
            if (ink)
               for (float yy = clip.y + 1.5f; yy < clip.bottom() - 1.0f; yy += 3.0f)
                  rt->DrawLine(D2D1::Point2F(clip.x + 1.0f, yy + 2.0f),
                               D2D1::Point2F(clip.x + lhw - 1.0f, yy), ink, 1.0f);
         }
         _elems.push_back(Elem{EL_ARR_EDGE_L, Rect{clip.x, clip.y, lhw + 3.0f, clip.h}, -1, c.id, c.start_beat});
      }

      // The red cross that used to stand on every clip is gone (0.16.0). A clip is removed by
      // picking it and pressing "- del" in the header - the two clicks a DAW asks for too, and
      // the one command that works on several clips at once instead of one at a time. The room
      // the cross took is the clip's own: a press there selects it, and the label can be read.

      _elems.push_back(Elem{EL_ARR_CLIP, clip, -1, c.id, c.start_beat});
      _elems.push_back(Elem{EL_ARR_EDGE, Rect{clip.right() - 9.0f, clip.y, 10.0f, clip.h}, -1, c.id, end});
   }

   rt->PopAxisAlignedClip();

   // the lane scroll bar: only there when the lanes do not fit the body
   if (_arrange_max_scroll > 0.5) {
      const float th = float(std::max(20.0, (double(body.h) / lane_all) * double(body.h)));
      const float ty = body.y + float(_arrange_scroll / _arrange_max_scroll) * (body.h - th);
      fillRect(rt, Rect{body.right() - 7.0f, body.y, 6.0f, body.h}, brushFor(rt, 0x14171F80u));
      fillRect(rt, Rect{body.right() - 7.0f, ty, 6.0f, th}, brushFor(rt, 0x59627BFF));
      _elems.push_back(Elem{EL_ARR_SCROLL, Rect{body.right() - 12.0f, body.y, 12.0f, body.h}, -1, 0,
                            _arrange_max_scroll});
   }
   // ---- the horizontal bar of the ARRANGE view -----------------------------
   // The lane area stops above this strip, so the bar never lies over a clip and a clip is
   // never where the bar is grabbed. The thumb is the part of the material that is on screen;
   // a press anywhere in the track brings that part to the pointer, and holding the button
   // carries the view along (`Shift` travels a quarter as far, which is how a bar boundary is
   // landed on instead of jumped over). Until 0.15.4 the view could only be paged by the wheel.
   {
      const Rect track = arrangeHBarTrackRect(area);
      fillRect(rt, track, brushFor(rt, 0x14171F60u));
      frameRect(rt, track, _c_line, 1.0f);
      if (_arrange_max_hscroll > 1e-6) {
         const double span = _arrange_max_hscroll + visible0; // beats reachable, plus the screen
         const double frac = (visible0 / span) * double(track.w);
         const float  tw   = float(std::min(double(track.w), std::max(24.0, frac)));
         const float  tx   = track.x + float((arr.view_beat / span) * (double(track.w) - double(tw)));
         const bool   hot  = _hover.kind == EL_ARR_HSCROLL || _drag == DRAG_ARR_HBAR;
         fillRect(rt, Rect{tx, track.y + 1.0f, tw, std::max(2.0f, track.h - 2.0f)},
                  brushFor(rt, hot ? 0x7A879EFF : 0x59627BFF));
         _elems.push_back(Elem{EL_ARR_HSCROLL, Rect{track.x, track.y - 2.0f, track.w, track.h + 4.0f}, -1, 0,
                               _arrange_max_hscroll});
      }
   }



   // the insert marker: a new clip lands there, "/ split" cuts there, and ▶ starts there.
   // It wears the scheme's `cursor` colour (0.16.2: red by default - the play head that runs
   // over the same lanes is green, and the two used to be a grey line and an accent triangle
   // that read as one thing), and its ▼ is drawn out of a wider box and larger than it was:
   // the mark is what says which bar is meant, and it was a speck.
   const float ix = arrangeXOfBeat(_insert_beat);
   if (ix >= area.x - 1.0f && ix <= area.right()) {
      ID2D1SolidColorBrush *mark = brushFor(rt, _theme[TH_CURSOR]);
      fillRect(rt, Rect{ix, body.y, 1.0f, body.h}, mark);
      drawTriangle(rt, rulerMarkRect(ix, ruler), true, false, kRulerMarkTip, mark);
   }

   // The play head. With HOST SYNC the DAW position IS the arrange position, so the
   // arrange view shows it even before the plug-in has scheduled a single note, and it
   // keeps the head inside the visible range: the view follows the DAW around.
   // A switched on loop range is the exception while the arrangement is playing: the
   // plug-in folds even a DAW position back into the band (see schedulePreview), so the
   // head and the view follow the beat that is actually sounding - the folded one
   // inside the range - instead of running off past the right hand end of the band.
   const bool host_driven = _plugin->followHost() && tr.hostPlaying() && _plugin->previewAbsolute();
   const bool own_preview = _plugin->previewPlaying() && _plugin->previewSource() == PreviewSource::Arrangement;
   const bool folded      = host_driven && own_preview && loopOn() && _plugin->loopEnd() > _plugin->loopStart();
   if (host_driven) {
      const double hb      = folded ? tr.preview_beat.load() : tr.beats.load();
      const double visible = double(area.w) / std::max(1.0, arr.px_per_beat);
      const float  left_gap = arrangeXOfBeat(hb) - area.x;
      if (left_gap < 8.0f || left_gap > area.w - 24.0f)
         arr.view_beat = std::max(0.0, std::min(_arrange_max_hscroll, hb - visible * 0.2));
   }

   if (host_driven || own_preview) {
      const double beat = (host_driven && !folded) ? tr.beats.load() : tr.preview_beat.load();
      const float  px   = arrangeXOfBeat(beat);
      if (px >= area.x && px <= area.right()) {
         fillRect(rt, Rect{px, ruler.y, 1.0f, body.bottom() - ruler.y}, _c_play);
         if (host_driven)
            drawTriangle(rt, Rect{px - 5.0f, ruler.y + 2, 10.0f, ruler.h - 4}, true, false);
      }
   }

   // the rubber band of a marquee selection: it selects by time and by lane
   if (_marquee_active) {
      const float x0 = std::min(float(_marquee_from.x), float(_marquee_to.x));
      const float x1 = std::max(float(_marquee_from.x), float(_marquee_to.x));
      const float y0 = std::max(body.y, std::min(float(_marquee_from.y), float(_marquee_to.y)));
      const float y1 = std::min(body.bottom(), std::max(float(_marquee_from.y), float(_marquee_to.y)));
      const Rect  band{x0, y0, std::max(1.0f, x1 - x0), std::max(1.0f, y1 - y0)};
      fillRect(rt, band, brushFor(rt, 0x4FA3D930));
      frameRect(rt, band, _c_accent, 1.5f);
      const double b0 = arrangeBeatAt(x0);
      const double b1 = arrangeBeatAt(x1);
      wchar_t      mb[96];
      ezSwprintf(mb, 96, L"%.2f - %.2f beats", b0, b1);
      text(rt, mb, _f_small, Rect{band.x, band.y - 15.0f, 180.0f, 13.0f}, _c_accent);
   }

   _elems.push_back(Elem{EL_ARR_BODY, body, -1, 0, 0.0});
   _elems.push_back(Elem{EL_ARR_RULER, ruler, -1, 0, 0.0});

   wchar_t hint[512];
   ezSwprintf(hint, 512,
                 L"insert %.2f   background drag = rectangle select   selected drag = move group   "
                  L"right edge = length (beyond the source the pattern repeats), hatched left edge loops it   "
                  L"\"/ split\" splits at the cursor   \"- del\" removes what is selected   double-click edits "
                  L"its notes   \"<<\" / \">>\" = cursor and view to either end   \"<\" / \">\" = one step of the "
                  L"grid   Shift holds a drag off the grid, and a quarter over a bar   the bar under this area carries the view",
                 _insert_beat);
   const Rect hint_rc = arrangeHintRect(area);
   text(rt, fitText(hint, hint_rc.w, 11.0f), _f_small, hint_rc, _c_dim);
}

// ------------------------------------------------------------------ splitters
// The pane splitters live in the gap between the panes. Grip dots make them
// visible, and the element pushed here is what the input code hit tests.
void Gui::drawSplitHandles(ID2D1RenderTarget *rt) {
   // vertical: library tree | viewer
   const Rect vband{_rc_tree.right(), _rc_tree.y, kGAP, _rc_tree.h};
   if (vband.h > 30.0f && vband.w > 1.0f) {
      const float cy = vband.y + vband.h * 0.5f;
      const bool  on = _hover.kind == EL_SPLIT_X || _drag == DRAG_SPLIT_X;
      ID2D1SolidColorBrush *b = on ? _c_accent : brushFor(rt, 0x59627BFF);
      for (int i = -2; i <= 2; ++i)
         fillRect(rt, Rect{vband.x + vband.w * 0.5f - 1.0f, cy + float(i) * 4.0f - 1.0f, 3.0f, 2.0f}, b);
      // grows to the viewer side so the tree scroll bar keeps its own grab zone
      _elems.push_back(Elem{EL_SPLIT_X, Rect{vband.x, vband.y, vband.w + 2.0f, vband.h}, -1, 0, 0.0});
   }

   // horizontal: tree + viewer row | arrange. The arrange pane is anchored to the
   // bottom edge, so dragging this band up makes the arrange area taller.
   const Rect hband{_rc_arrange.x, _rc_arrange.y - kGAP, _rc_arrange.w, kGAP};
   if (hband.w > 30.0f) {
      const float cx = hband.x + 26.0f;
      const bool  on = _hover.kind == EL_SPLIT_Y || _drag == DRAG_SPLIT_Y;
      ID2D1SolidColorBrush *b = on ? _c_accent : brushFor(rt, 0x59627BFF);
      for (int i = -2; i <= 2; ++i)
         fillRect(rt, Rect{cx + float(i) * 4.0f - 1.0f, hband.y + hband.h * 0.5f - 1.0f, 2.0f, 3.0f}, b);
      fillRect(rt, Rect{hband.x, hband.y + hband.h - 1.0f, hband.w, 1.0f}, _c_line);
      _elems.push_back(Elem{EL_SPLIT_Y, Rect{hband.x, hband.y - 3.0f, hband.w, hband.h + 6.0f}, -1, 0, 0.0});
   }
}

// ------------------------------------------------------------------ window grip
// The corner grip resizes the whole plug-in window: the host is asked first
// (clap_host_gui->request_resize), a floating window is resized directly.
void Gui::drawSizeGrip(ID2D1RenderTarget *rt) {
   const Rect g{_w - kGripSz, _h - kGripSz, kGripSz, kGripSz};
   if (g.w <= 2.0f || g.h <= 2.0f)
      return;

   fillRect(rt, g, _c_head);
   const bool on = _hover.kind == EL_WIN_GRIP || _drag == DRAG_WIN_SIZE;
   ID2D1SolidColorBrush *b = on ? _c_accent : brushFor(rt, 0x98A2B6FF);
   for (int i = 0; i < 3; ++i) {
      const float o = 3.0f + float(i) * 4.0f;
      rt->DrawLine(D2D1::Point2F(g.x + o, g.bottom() - 2.5f), D2D1::Point2F(g.right() - 2.5f, g.y + o), b, 1.4f);
   }
   _elems.push_back(Elem{EL_WIN_GRIP, Rect{g.x - 4.0f, g.y - 4.0f, g.w + 8.0f, g.h + 8.0f}, -1, 0, 0.0});
}

// ------------------------------------------------------------------ drag ghost
// Feedback for a running drag: the drop area lights up, the clip outline shows
// where the pattern will land and a label box follows the pointer.
void Gui::drawDragGhost(ID2D1RenderTarget *rt) {
   if (!_plugin)
      return;

   const bool         via_ole = _drop_hot && !_drop_file.empty();
   const bool         out_going = _drag == DRAG_FILE_OUT; // the merged file leaves for the DAW
   const POINT        p       = via_ole ? _drop_pt : _drag_pt;
   std::wstring       file    = via_ole ? _drop_file : _drag_src_path;
   if (file.empty() && out_going)
      file = _drag_arm_file;
   if (file.empty())
      return;

   const bool over_arrange = !out_going && _rc_arrange.contains(float(p.x), float(p.y));
   if (over_arrange) {
      fillRect(rt, _rc_arrange, brushFor(rt, 0x4FA3D926));

      const std::shared_ptr<const MidiData> m   = _plugin->midiForPath(file);
      const double                          len = (m && m->musicalLengthBeats() > 0.0) ? m->musicalLengthBeats() : 4.0;
      double                                 beat = arrangeBeatAt(float(p.x));
      if (!shiftDown())
         beat = _plugin->arrangement().snapValue(beat);
      const float xa = arrangeXOfBeat(std::max(0.0, beat));
      const float xb = arrangeXOfBeat(std::max(0.0, beat) + len);
      const Rect  ghost{xa, _rc_arrange.y + kHeaderH + kRulerH + 3.0f, std::max(5.0f, xb - xa), 16.0f};
      fillRect(rt, ghost, brushFor(rt, 0x4FA3D955));
      frameRect(rt, ghost, _c_accent, 1.5f);

      wchar_t at[48];
      ezSwprintf(at, 48, L"beat %.2f", std::max(0.0, beat));
      text(rt, at, _f_small, Rect{ghost.x, ghost.bottom() + 1.0f, std::max(90.0f, ghost.w), 13.0f}, _c_accent);
   } else if (!out_going) {
      fillRect(rt, _rc_tree, brushFor(rt, 0x98C3791A)); // the tree opens the file in the viewer
   }

   const std::wstring leaf = leafOf(file);
   const float        lw   = std::min(340.0f, estimateTextWidth(leaf, 12.0f) + 20.0f);
   const float        lx   = std::max(2.0f, std::min(_w - lw - 2.0f, float(p.x) + 14.0f));
   const float        ly   = std::max(2.0f, std::min(_h - 40.0f, float(p.y) + 14.0f));
   const Rect         tag{lx, ly, lw, out_going ? 34.0f : 22.0f};
   fillRect(rt, tag, brushFor(rt, 0x1B1E26F0));
   frameRect(rt, tag, over_arrange || !_drop_hot ? _c_accent : brushFor(rt, 0xE06C75FF), 1.0f);
   text(rt, fitText(leaf, tag.w - 10.0f, 12.0f), _f_small, Rect{tag.x + 5, tag.y + 4, tag.w - 10, 14},
        _c_text);
   if (out_going)
      text(rt, L"drag onto a DAW track - release there to insert", _f_small,
           Rect{tag.x + 5, tag.y + 19, tag.w - 10, 13}, _c_play);
}

} // namespace tmv
