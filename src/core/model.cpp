#include "core/model.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "port/port.h" // the OS this runs on: Win32, or the stand-in of src/port/apple

namespace tmv {

// colours are stored as 0xRRGGBBAA
static const uint32_t PALETTE[] = {
   0x4FA3D9FF, 0xE06C75FF, 0x98C379FF, 0xE5C07BFF,
   0xC678DDFF, 0x56B6C2FF, 0xD19A66FF, 0xABB2BFFF,
};

uint32_t paletteColor(int index) {
   const int n = int(sizeof(PALETTE) / sizeof(PALETTE[0]));
   if (index < 0)
      index = 0;
   return PALETTE[index % n];
}

int paletteCount() { return int(sizeof(PALETTE) / sizeof(PALETTE[0])); }

int paletteIndexFor(uint32_t rgba) {
   const int n = paletteCount();
   for (int i = 0; i < n; ++i)
      if (PALETTE[i] == rgba)
         return i;
   return 0;
}

// ---------------------------------------------------------------- arrangement
Clip *Arrangement::find(uint64_t id) {
   for (auto &c : clips)
      if (c.id == id)
         return &c;
   return nullptr;
}

const Clip *Arrangement::find(uint64_t id) const {
   for (const auto &c : clips)
      if (c.id == id)
         return &c;
   return nullptr;
}

bool Arrangement::removeId(uint64_t id) {
   const size_t before = clips.size();
   clips.erase(std::remove_if(clips.begin(), clips.end(),
                              [&](const Clip &c) { return c.id == id; }),
               clips.end());
   return clips.size() != before;
}

void Arrangement::removeSelected() {
   clips.erase(std::remove_if(clips.begin(), clips.end(),
                              [&](const Clip &c) { return c.selected; }),
               clips.end());
}

void Arrangement::removeIds(const std::vector<uint64_t> &ids) {
   if (ids.empty())
      return;
   auto hit = [&ids](const Clip &c) {
      for (uint64_t id : ids)
         if (c.id == id)
            return true;
      return false;
   };
   clips.erase(std::remove_if(clips.begin(), clips.end(), hit), clips.end());
}

std::vector<uint64_t> Arrangement::selectedIds() const {
   std::vector<uint64_t> out;
   for (const Clip &c : clips)
      if (c.selected)
         out.push_back(c.id);
   return out;
}

void Arrangement::selectIds(const std::vector<uint64_t> &ids, bool add_to_selection) {
   if (!add_to_selection)
      clearSelection();
   for (Clip &c : clips) {
      for (uint64_t id : ids) {
         if (c.id == id) {
            c.selected = true;
            break;
         }
      }
   }
}

bool Arrangement::idsAreSelected(const std::vector<uint64_t> &ids) const {
   for (uint64_t id : ids) {
      const Clip *c = find(id);
      if (!c || !c->selected)
         return false;
   }
   return true;
}

void Arrangement::moveIdsTo(const std::vector<uint64_t> &ids, const std::vector<double> &orig_beats,
                            double delta_beats) {
   if (ids.empty() || ids.size() != orig_beats.size())
      return;

   // the group is clamped as a whole: the leftmost place it started from stops at beat 0 and
   // the others follow it, so their relative positions never change. The limit is read from
   // the places the press found - never from where the clips stand by now, which is what a
   // gesture has already moved.
   double applied = delta_beats;
   for (size_t i = 0; i < ids.size(); ++i) {
      if (!find(ids[i]))
         continue;
      applied = std::max(applied, -orig_beats[i]); // never push a clip left of beat 0
   }

   // every clip is placed from its own original beat, so asking for the same gesture twice
   // changes nothing: the group stands where the pointer holds it
   for (size_t i = 0; i < ids.size(); ++i) {
      Clip *c = find(ids[i]);
      if (!c)
         continue;
      c->start_beat = std::max(0.0, orig_beats[i] + applied);
   }
}

void Arrangement::clearSelection() {
   for (auto &c : clips)
      c.selected = false;
}

void Arrangement::selectAll() {
   for (auto &c : clips)
      c.selected = true;
}

int Arrangement::selectedCount() const {
   int n = 0;
   for (const auto &c : clips)
      if (c.selected)
         ++n;
   return n;
}

void Arrangement::setColorSelected(uint32_t rgba) {
   for (auto &c : clips)
      if (c.selected)
         c.rgba = rgba;
}

uint64_t Arrangement::addClip(const std::wstring &path, const std::wstring &label, double start, double len) {
   Clip c;
   c.id           = next_id++;
   c.path         = path;
   c.label        = label;
   c.start_beat   = std::max(0.0, start);
   c.length_beats = len;
   c.rgba         = paletteColor(int(clips.size()) % paletteCount());
   const uint64_t id = c.id;
   clips.push_back(std::move(c));
   return id;
}

// A copy of an item that is already placed. Everything about the playback is the
// same (file, length, where inside the source it starts), and when the item carries
// its own note data the copy gets a copy of that too - so the two items are separate
// data from here on, and the library file on disk is never written to.
uint64_t Arrangement::addClipLike(const Clip &src, double start) {
   Clip c;
   c.id               = next_id++;
   c.path             = src.path;
   c.label            = src.label;
   c.start_beat       = std::max(0.0, start);
   c.length_beats     = src.length_beats;
   c.src_offset_beats = src.src_offset_beats;
   c.rgba             = src.rgba ? src.rgba : paletteColor(int(clips.size()) % paletteCount());
   if (src.notes)
      c.notes = std::make_shared<MidiData>(*src.notes);
   const uint64_t id = c.id;
   clips.push_back(std::move(c));
   return id;
}

double Arrangement::snapValue(double beat) const {
   if (snap_beats <= 0.0)
      return beat;
   return std::round(beat / snap_beats) * snap_beats;
}

// ---------------------------------------------------------------- cut / stretch
double Clip::playLen(double src_len) const {
   if (length_beats > 0.0)
      return length_beats;
   // "as long as the source is left": a clip that was cut starts further inside
   const double left = src_len - src_offset_beats;
   return left > 0.0 ? left : 0.0;
}

double Clip::endBeat(double src_len) const { return start_beat + playLen(src_len); }

Clip *Arrangement::onlySelected() {
   const std::vector<uint64_t> ids = selectedIds();
   return ids.size() == 1 ? find(ids.front()) : nullptr;
}

const Clip *Arrangement::onlySelected() const {
   const std::vector<uint64_t> ids = selectedIds();
   return ids.size() == 1 ? find(ids.front()) : nullptr;
}

bool Arrangement::canSplit(uint64_t id, double beat, double src_len) const {
   const Clip *c = find(id);
   if (!c)
      return false;
   const double len  = c->playLen(src_len);
   const double cut  = beat - c->start_beat; // inside the clip
   return len > 0.0 && cut > 1e-6 && cut < len - 1e-6;
}

uint64_t Arrangement::splitAt(uint64_t id, double beat, double src_len) {
   const int index = int(std::find_if(clips.begin(), clips.end(),
                                      [&](const Clip &c) { return c.id == id; }) - clips.begin());
   if (size_t(index) >= clips.size())
      return 0;
   Clip &left   = clips[size_t(index)];
   if (!canSplit(id, beat, src_len))
      return 0;

   const double cut     = beat - left.start_beat;
   const double full    = left.playLen(src_len);
   const double rightLen = full - cut;

   Clip right       = left;
   right.id         = next_id++;
   right.start_beat = beat;
   right.src_offset_beats = left.src_offset_beats + cut;
   right.length_beats     = rightLen;
   right.selected   = true;
   // Each half keeps its **own** note data: when the clip had been edited, the new
   // item gets its own copy so later changes to one half never reach the other.
   if (left.notes)
      right.notes = std::make_shared<MidiData>(*left.notes);

   left.length_beats = cut; // keeps its own offset: it plays the first part
   left.selected     = false;

   clips.insert(clips.begin() + long(index) + 1, std::move(right));
   return clips[size_t(index) + 1].id;
}

bool Arrangement::stretchLeft(uint64_t id, double new_start, double src_len, bool allow_wrap) {
   Clip *c = find(id);
   if (!c || src_len <= 0.0)
      return false;

   const double end  = c->endBeat(src_len);
   const double from = std::max(0.0, new_start);
   if (end - from <= 1e-6)
      return false; // a clip is never squeezed away

   // The right end stays put, so the source slides by the same amount: stretching
   // to the left makes the offset negative and the pattern wraps under the clip.
   double offset = c->src_offset_beats + (from - c->start_beat);
   if (!allow_wrap)
      offset = std::max(0.0, offset);

   c->start_beat        = from;
   c->src_offset_beats  = offset;
   c->length_beats      = end - from;
   return true;
}

bool Arrangement::stretchRight(uint64_t id, double new_end, double src_len, bool allow_wrap) {
   Clip *c = find(id);
   if (!c || src_len <= 0.0)
      return false;

   const double to = std::max(c->start_beat + 1e-6, new_end);
   const double len = to - c->start_beat;

   // Growing beyond the source repeats it (when allowed); shrinking simply cuts the
   // window. The offset is untouched - the left end stays.
   if (!allow_wrap && len > src_len - c->src_offset_beats)
      return false;

   c->length_beats = len;
   return true;
}

double Arrangement::endBeat() const {
   double e = 0.0;
   for (const auto &c : clips)
      e = std::max(e, c.start_beat + std::max(0.0, c.length_beats));
   return e;
}

void Arrangement::normalizeStart() {
   double min_start = 1e30;
   for (const auto &c : clips)
      min_start = std::min(min_start, c.start_beat);
   if (min_start > 1e29 || min_start == 0.0)
      return;
   for (auto &c : clips)
      c.start_beat -= min_start;
}

void Arrangement::buildLanes() const {
   lanes.assign(clips.size(), 0);
   std::vector<int> order(clips.size());
   for (size_t i = 0; i < order.size(); ++i)
      order[i] = int(i);
   std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
      const Clip &ca = clips[size_t(a)];
      const Clip &cb = clips[size_t(b)];
      if (ca.start_beat != cb.start_beat)
         return ca.start_beat < cb.start_beat;
      return ca.id < cb.id;
   });

   std::vector<double> lane_end;
   for (int idx : order) {
      const Clip  &c = clips[size_t(idx)];
      const double s = c.start_beat;
      const double e = c.start_beat + std::max(0.5, c.length_beats);
      int          lane = -1;
      for (size_t l = 0; l < lane_end.size(); ++l) {
         if (lane_end[l] <= s + 1e-6) {
            lane = int(l);
            break;
         }
      }
      if (lane < 0) {
         lane = int(lane_end.size());
         lane_end.push_back(0.0);
      }
      lane_end[size_t(lane)] = e;
      lanes[size_t(idx)]     = lane;
   }
}

int Arrangement::assignLanes(double arrange_width) const {
   (void)arrange_width;
   buildLanes();
   int max_lane = 0;
   for (int l : lanes)
      max_lane = std::max(max_lane, l);
   return lanes.empty() ? 1 : max_lane + 1;
}

int Arrangement::laneOf(uint64_t clip_id) const {
   for (size_t i = 0; i < clips.size(); ++i)
      if (clips[i].id == clip_id)
         return i < lanes.size() ? lanes[i] : 0;
   return 0;
}

// ---------------------------------------------------------------- binary io
void BinWriter::u8(uint8_t v) { _v.push_back(v); }

void BinWriter::u16(uint16_t v) {
   _v.push_back(uint8_t(v & 0xFF));
   _v.push_back(uint8_t((v >> 8) & 0xFF));
}

void BinWriter::u32(uint32_t v) {
   for (int i = 0; i < 4; ++i)
      _v.push_back(uint8_t((v >> (8 * i)) & 0xFF));
}

void BinWriter::u64(uint64_t v) {
   for (int i = 0; i < 8; ++i)
      _v.push_back(uint8_t((v >> (8 * i)) & 0xFF));
}

void BinWriter::i32(int32_t v) { u32(uint32_t(v)); }

void BinWriter::f64(double v) {
   uint64_t u = 0;
   std::memcpy(&u, &v, 8);
   u64(u);
}

void BinWriter::str(const std::wstring &s) {
   const std::string u = utf8FromWide(s);
   u32(uint32_t(u.size()));
   raw(u.data(), u.size());
}

void BinWriter::raw(const void *p, size_t n) {
   const uint8_t *b = static_cast<const uint8_t *>(p);
   _v.insert(_v.end(), b, b + n);
}

bool BinReader::u8(uint8_t &v) {
   if (_i + 1 > _n)
      return false;
   v = _p[_i++];
   return true;
}

bool BinReader::u16(uint16_t &v) {
   if (_i + 2 > _n)
      return false;
   v = uint16_t(_p[_i]) | (uint16_t(_p[_i + 1]) << 8);
   _i += 2;
   return true;
}

bool BinReader::u32(uint32_t &v) {
   if (_i + 4 > _n)
      return false;
   v = 0;
   for (int i = 0; i < 4; ++i)
      v |= uint32_t(_p[_i + i]) << (8 * i);
   _i += 4;
   return true;
}

bool BinReader::u64(uint64_t &v) {
   if (_i + 8 > _n)
      return false;
   v = 0;
   for (int i = 0; i < 8; ++i)
      v |= uint64_t(_p[_i + i]) << (8 * i);
   _i += 8;
   return true;
}

bool BinReader::i32(int32_t &v) {
   uint32_t u = 0;
   if (!u32(u))
      return false;
   v = int32_t(u);
   return true;
}

bool BinReader::f64(double &v) {
   uint64_t u = 0;
   if (!u64(u))
      return false;
   std::memcpy(&v, &u, 8);
   return true;
}

bool BinReader::str(std::wstring &s) {
   uint32_t len = 0;
   if (!u32(len) || _i + len > _n)
      return false;
   s = wideFromUtf8(std::string(reinterpret_cast<const char *>(_p + _i), len));
   _i += len;
   return true;
}

// ---------------------------------------------------------------- strings
std::string utf8FromWide(const std::wstring &w) {
   if (w.empty())
      return std::string();
   const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
   if (n <= 0)
      return std::string();
   std::string out(size_t(n), '\0');
   WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), out.data(), n, nullptr, nullptr);
   return out;
}

std::wstring wideFromUtf8(const std::string &s) {
   if (s.empty())
      return std::wstring();
   const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
   if (n <= 0)
      return std::wstring();
   std::wstring out(size_t(n), L'\0');
   MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), out.data(), n);
   return out;
}
} // namespace tmv
