// Arrangement (clips placed on a beat grid) + tiny binary stream helpers used
// by the CLAP state extension and by the tests.
#pragma once

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/midi.h"

namespace tmv {

// Palette used by the arrange view; index is stored in the state.
uint32_t paletteColor(int index);
int      paletteCount();
int      paletteIndexFor(uint32_t rgba);

struct Clip {
   uint64_t     id = 0;
   std::wstring path;         // .mid path
   std::wstring label;        // short display label
   double       start_beat    = 0.0;
   double       length_beats  = 0.0; // 0 -> the rest of the source from the offset on
   // Where inside the source this clip starts to play. `cut` (split at the cursor)
   // moves this right for the second half, and stretching a clip to the left makes
   // it negative - the source then wraps around, so the content loops instead of
   // sliding out of the clip.
   double       src_offset_beats = 0.0;
   uint32_t     rgba          = 0;
   bool         selected      = false;
   bool         muted         = false;

   // The velocity of this clip's notes, as a ratio (1.0 = as they are written in the
   // file). The knob in the VIEWER sets it, and it affects **this item only**: two
   // items made of the same file can be played at different strengths. It is applied
   // on the way out (the notes handed to the DAW, the preview, and the merged file of
   // EXPORT / DRAG / COPY), so the library file is never rewritten.
   double       vel_scale     = 1.0;

   // The panning of this clip's notes, as a ratio of the place each of those sounds has in
   // the kit (1.0 = exactly where the kit puts it, 0 = every hit dead centre, 4 = every hit
   // four times as far out). Like the velocity ratio this belongs to **this item only**: two
   // items made of the same file can be heard at different widths, and the library file is
   // never rewritten. It is multiplied with the window's own `pan` knob on the way out - the
   // note output (a channel 10 control change), the built-in sound source, and the merged
   // file. Since 0.16.3 the VIEWER carries a knob of its own for it.
   double       pan_spread    = 1.0;

   // ---- the notes this clip plays, in memory ------------------------------
   // Empty means "the notes of the library file, exactly as they are there" (the
   // file is read once and shared through the plug-in's cache). Editing a clip -
   // which only ever happens for an item placed in the arrange area - fills this
   // with a **private copy**, so
   //   - the library file is never modified, and
   //   - two clips made from the same file are separate data: changing one does
   //     not touch the other.
   // This copy is deliberately not written to the project state: it lives in this
   // session, and the way to keep it is EXPORT / DRAG / COPY.
   std::shared_ptr<MidiData> notes;

   // The right end of the clip (length 0 means: up to the end of the source).
   double endBeat(double src_len) const;
   // The length this clip actually plays, given the source length.
   double playLen(double src_len) const;
   // True when this clip holds its own (edited) note data.
   bool edited() const { return bool(notes); }
};

struct Arrangement {
   std::vector<Clip> clips;
   double   snap_beats = 1.0;  // 0 -> snapping off
   double   px_per_beat = 24.0;
   double   view_beat   = 0.0; // first visible beat
   double   bpm_fallback = 120.0;
   uint64_t next_id     = 1;

   Clip   *find(uint64_t id);
   const  Clip *find(uint64_t id) const;
   bool    removeId(uint64_t id);
   void    removeSelected();
   void    removeIds(const std::vector<uint64_t> &ids);
   void    clearSelection();
   void    selectAll();
   int     selectedCount() const;
   void    setColorSelected(uint32_t rgba);
   uint64_t addClip(const std::wstring &path, const std::wstring &label, double start, double len);
    // A copy of an item that is already placed: the same file, the same length and
    // the same place inside the source. When that item carries its own notes, the
    // new item gets a copy of them - the two items stay separate data, and the
    // library file behind them is never touched.
    uint64_t addClipLike(const Clip &src, double start);

   double  snapValue(double beat) const;
   double  endBeat() const;                     // rightmost clip end
   void    normalizeStart();                     // shift so the leftmost clip starts at 0
   int     assignLanes(double arrange_width) const; // returns lane count, fills `_lanes`
   int     laneOf(uint64_t clip_id) const;
   mutable std::vector<int> lanes;               // rebuilt by assignLanes

   void    buildLanes() const;

   // ---- marquee / group editing -------------------------------------------
   // The ids of the selected clips, in paint order.
   std::vector<uint64_t> selectedIds() const;
   // Makes exactly `ids` selected (add_to_selection keeps what was already lit).
   void selectIds(const std::vector<uint64_t> &ids, bool add_to_selection);
   // Puts every listed clip at `orig_beats[i] + delta_beats`. The places handed in are the
   // ones the press found, which is what a drag measures its delta from: a gesture asks for
   // the same delta over and over while the pointer travels, and adding it to wherever the
   // clips stand by now would put the whole travel on top again with every move of the hand
   // (the group ran away from the pointer, and a gesture that had gone right could not come
   // back). The group never moves left of beat 0: it is clamped as a whole, from its leftmost
   // original place, so the gaps between the clips survive.
   void moveIdsTo(const std::vector<uint64_t> &ids, const std::vector<double> &orig_beats,
                  double delta_beats);
   bool idsAreSelected(const std::vector<uint64_t> &ids) const;

   // ---- cut / stretch ------------------------------------------------------
   // The one selected clip, or null when the selection is empty or has several.
   const Clip *onlySelected() const;
   Clip       *onlySelected();
   // Can `id` be split at `beat`? Both halves have to keep something to play, so
   // the cursor has to sit strictly inside the clip (its source length considered).
   bool canSplit(uint64_t id, double beat, double src_len) const;
   // Splits one clip at `beat` into two: the left part plays the source from where
   // it did, the right part continues the source (src_offset moves on by the cut).
   // Returns the id of the new (right) clip, 0 when the cut was refused.
   uint64_t splitAt(uint64_t id, double beat, double src_len);
   // Stretches / shrinks a clip at its LEFT edge: the right end stays where it is,
   // the source position slides with it (negative offsets wrap around when the
   // source is allowed to repeat, so the content loops instead of vanishing).
   // `new_start` is the requested left end (already snapped).
   bool stretchLeft(uint64_t id, double new_start, double src_len, bool allow_wrap);
   // Stretches at the RIGHT end (the left end stays). `new_end` is snapped.
   bool stretchRight(uint64_t id, double new_end, double src_len, bool allow_wrap);
};

// ---- binary helpers ------------------------------------------------------
class BinWriter {
public:
   void u8(uint8_t v);
   void u16(uint16_t v);
   void u32(uint32_t v);
   void u64(uint64_t v);
   void i32(int32_t v);
   void f64(double v);
   void str(const std::wstring &s); // utf8 + u32 length
   void raw(const void *p, size_t n);

   const std::vector<uint8_t> &data() const { return _v; }
   std::vector<uint8_t>       &data() { return _v; }

private:
   std::vector<uint8_t> _v;
};

class BinReader {
public:
   BinReader(const uint8_t *p, size_t n) : _p(p), _n(n) {}
   bool u8(uint8_t &v);
   bool u16(uint16_t &v);
   bool u32(uint32_t &v);
   bool u64(uint64_t &v);
   bool i32(int32_t &v);
   bool f64(double &v);
   bool str(std::wstring &s);
   bool eof() const { return _i >= _n; }
   size_t remaining() const { return _n - _i; }

private:
   const uint8_t *_p = nullptr;
   size_t         _n = 0;
   size_t         _i = 0;
};

// utf16 <-> utf8
std::string  utf8FromWide(const std::wstring &w);
std::wstring wideFromUtf8(const std::string &s);

} // namespace tmv
