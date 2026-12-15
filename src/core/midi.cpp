#include "core/midi.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "port/port.h" // _wfopen / _fseeki64, and the macOS answer to them

namespace tmv {

double MidiData::beatsPerBar() const {
   if (tsig_denom <= 0)
      return 4.0;
   const double b = tsig_num * 4.0 / double(tsig_denom);
   return b > 0.0 ? b : 4.0;
}

double MidiData::endTick() const {
   double e = 0.0;
   for (const Note &n : notes)
      e = std::max(e, n.tick + n.dur);
   return e;
}

double MidiData::lengthBeats() const {
   return division > 0 ? endTick() / double(division) : 0.0;
}

double MidiData::musicalLengthBeats() const {
   const double len = lengthBeats();
   if (len <= 0.0)
      return 0.0;

   const double bar = beatsPerBar();
   if (bar > 0.0) {
      const double up  = std::ceil(len / bar - 1e-6) * bar;
      const double tol = std::max(1.0, 0.25 * bar); // a short tail, not a missing bar
      if (up > len && up - len <= tol + 1e-9)
         return up; // a hair short of a whole number of bars -> that many bars
   }

   const double beat_up = std::ceil(len - 1e-6);
   if (beat_up > len && beat_up - len <= 0.5 + 1e-9)
      return beat_up; // a short rest at the end of the last beat
   return len;
}

int MidiData::keyMin() const {
   int k = 127;
   for (const Note &n : notes)
      k = std::min(k, n.key);
   return notes.empty() ? 0 : k;
}

int MidiData::keyMax() const {
   int k = 0;
   for (const Note &n : notes)
      k = std::max(k, n.key);
   return k;
}

// how hard the file hits: the range of the velocities it writes
int MidiData::velMin() const {
   int v = 127;
   for (const Note &n : notes)
      v = std::min(v, n.vel);
   return notes.empty() ? 0 : v;
}

int MidiData::velMax() const {
   int v = 0;
   for (const Note &n : notes)
      v = std::max(v, n.vel);
   return v;
}

void MidiData::sortNotes() {
   std::stable_sort(notes.begin(), notes.end(), [](const Note &a, const Note &b) {
      if (a.tick != b.tick)
         return a.tick < b.tick;
      return a.key < b.key;
   });
}

void MidiData::clear() { *this = MidiData(); }

// ---------------------------------------------------------------- utilities
static uint32_t be32(const uint8_t *p) {
   return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
static uint16_t be16(const uint8_t *p) { return (uint16_t(p[0]) << 8) | uint16_t(p[1]); }

static bool readVarLen(const uint8_t *p, size_t end, size_t &i, uint32_t &val) {
   val   = 0;
   int   count = 0;
   while (i < end) {
      const uint8_t c = p[i++];
      val = (val << 7) | (c & 0x7F);
      if ((c & 0x80) == 0)
         return true;
      if (++count > 4)
         return false;
   }
   return false;
}

static void putVarLen(std::vector<uint8_t> &out, uint32_t v) {
   uint8_t buf[5];
   int     n = 0;
   buf[n++]  = uint8_t(v & 0x7F);
   v >>= 7;
   while (v) {
      buf[n++] = uint8_t((v & 0x7F) | 0x80);
      v >>= 7;
   }
   while (n > 0)
      out.push_back(buf[--n]);
}

static void putBe16(std::vector<uint8_t> &out, uint16_t v) {
   out.push_back(uint8_t(v >> 8));
   out.push_back(uint8_t(v & 0xFF));
}

static void putBe32(std::vector<uint8_t> &out, uint32_t v) {
   out.push_back(uint8_t(v >> 24));
   out.push_back(uint8_t((v >> 16) & 0xFF));
   out.push_back(uint8_t((v >> 8) & 0xFF));
   out.push_back(uint8_t(v & 0xFF));
}

bool readFileBytes(const std::wstring &path, std::vector<uint8_t> &out) {
   FILE *f = _wfopen(path.c_str(), L"rb");
   if (!f)
      return false;
   _fseeki64(f, 0, SEEK_END);
   const long long sz = _ftelli64(f);
   _fseeki64(f, 0, SEEK_SET);
   if (sz <= 0 || sz > (1 << 26)) {
      fclose(f);
      return false;
   }
   out.resize(size_t(sz));
   const size_t got = fread(out.data(), 1, size_t(sz), f);
   fclose(f);
   if (got != size_t(sz)) {
      out.clear();
      return false;
   }
   return true;
}

bool writeFileBytes(const std::wstring &path, const uint8_t *data, size_t size) {
   FILE *f = _wfopen(path.c_str(), L"wb");
   if (!f)
      return false;
   const size_t put = fwrite(data, 1, size, f);
   fclose(f);
   return put == size;
}

// ---------------------------------------------------------------- parsing
bool parseMidi(const uint8_t *data, size_t size, MidiData &out) {
   out.clear();

   if (size < 14 || std::memcmp(data, "MThd", 4) != 0) {
      out.error = "not a standard midi file (MThd)";
      return false;
   }
   const uint32_t hlen = be32(data + 4);
   if (hlen < 6 || size_t(8 + hlen) > size) {
      out.error = "bad header length";
      return false;
   }
   out.format   = be16(data + 8);
   int ntracks  = be16(data + 10);
   out.division = be16(data + 12);

   if (out.format != 0 && out.format != 1) {
      out.error = "unsupported midi format " + std::to_string(out.format);
      return false;
   }
   if (out.division & 0x8000) {
      out.error = "SMPTE (negative) division is not supported";
      return false;
   }
   if (out.division == 0) {
      out.error = "invalid division";
      return false;
   }
   if (ntracks <= 0)
      ntracks = 1;

   // one small FIFO per channel/key: overlapping notes of the same key must survive
   const int MAX_PEND = 8;
   double    pend[16][128][MAX_PEND];
   uint8_t   pvel[16][128][MAX_PEND]; // the force that key was hit with, as the file wrote it
   int       pcount[16][128];
   auto      resetPending = [&]() {
      for (int c = 0; c < 16; ++c)
         for (int k = 0; k < 128; ++k)
            pcount[c][k] = 0;
   };
   resetPending();

   size_t i           = size_t(8 + hlen);
   bool   tempo_found = false;

   for (int t = 0; t < ntracks && i + 8 <= size; ++t) {
      if (std::memcmp(data + i, "MTrk", 4) != 0) {
         out.error = "missing MTrk";
         return false;
      }
      const uint32_t tlen = be32(data + i + 4);
      i += 8;
      size_t end = i + tlen;
      if (end > size)
         end = size;

      size_t   p      = i;
      uint32_t tick_u = 0;
      uint8_t  status = 0;
      resetPending();

      while (p < end) {
         uint32_t delta = 0;
         if (!readVarLen(data, end, p, delta))
            break;
         tick_u += delta;
         const double tick = double(tick_u);

         if (p >= end)
            break;
         uint8_t b = data[p];
         if (b & 0x80) {
            status = b;
            ++p;
         } else {
            b = status; // running status: the data byte stays where it is
         }
         (void)b;
         if (status == 0)
            break;

         if (status == 0xFF) { // meta event
            if (p >= end)
               break;
            const uint8_t type = data[p++];
            uint32_t      len  = 0;
            if (!readVarLen(data, end, p, len))
               break;
            if (size_t(p) + len > end)
               break;
            if (type == 0x51 && len == 3) {
               const uint32_t us =
                  (uint32_t(data[p]) << 16) | (uint32_t(data[p + 1]) << 8) | uint32_t(data[p + 2]);
               if (us > 0) {
                  const double bpm_here = 60000000.0 / double(us);
                  // every mark is kept: a file may change its tempo along the way, and
                  // the VIEWER shows the map instead of hiding it
                  out.tempos.push_back(MidiTempo{double(tick), bpm_here});
                  if (!tempo_found) {
                     out.bpm     = bpm_here;
                     tempo_found = true;
                  }
               }
            } else if (type == 0x58 && len >= 2 && !out.has_tsig) {
               out.tsig_num   = data[p];
               out.tsig_denom = 1 << data[p + 1];
               out.has_tsig   = true;
            } else if (type == 0x59 && len >= 2) {
               out.key_sig     = int(int8_t(data[p])); // sharps (positive) / flats (negative)
               out.minor_key   = data[p + 1] != 0;
               out.has_key_sig = true;
            } else if (type >= 1 && type <= 7 && len > 0) {
               // what the file says about itself: text, copyright, a track name, an
               // instrument name, a lyric, a marker or a cue
               MidiText mtext;
               mtext.tick = double(tick);
               mtext.kind = int(type);
               mtext.text.assign(reinterpret_cast<const char *>(data + p), size_t(len));
               out.texts.push_back(mtext);
            }
            p += len;
            if (type == 0x2F)
               break; // end of track
         } else if (status == 0xF0 || status == 0xF7) { // sysex
            uint32_t len = 0;
            if (!readVarLen(data, end, p, len))
               break;
            if (size_t(p) + len > end)
               break;
            p += len;
            status = 0; // sysex clears the running status
         } else {
            const uint8_t hi = status & 0xF0;
            const int     ch = status & 0x0F;
            if (hi == 0x80 || hi == 0x90 || hi == 0xA0 || hi == 0xB0 || hi == 0xE0) {
               if (p + 2 > end)
                  break;
               const uint8_t d1 = data[p];
               const uint8_t d2 = data[p + 1];
               p += 2;
               if (d1 > 127)
                  continue;
               // the messages between the hits are part of the file's data as well: they
               // are kept for the VIEWER (the built-in drum synth has nothing to do with them)
               if (hi == 0xB0) {
                  MidiCtrl e;
                  e.tick  = tick;
                  e.kind  = MC_CC;
                  e.chan  = ch;
                  e.cc    = int(d1);
                  e.value = int(d2);
                  out.ctrls.push_back(e);
               } else if (hi == 0xE0) {
                  MidiCtrl e; // a pitch bend: 14 bits, 8192 in the middle
                  e.tick  = tick;
                  e.kind  = MC_BEND;
                  e.chan  = ch;
                  e.value = int(d1) | (int(d2) << 7);
                  out.ctrls.push_back(e);
               }
               if (hi == 0x90 && d2 > 0) {
                  if (pcount[ch][d1] < MAX_PEND) {
                     pend[ch][d1][pcount[ch][d1]] = tick;
                     pvel[ch][d1][pcount[ch][d1]] = d2; // the force, remembered for the note-off
                     ++pcount[ch][d1];
                  } else {
                     // too many stacked notes: close the oldest one right here
                     Note n;
                     n.tick = pend[ch][d1][0];
                     n.dur  = std::max(1.0, tick - n.tick);
                     n.key  = d1;
                     n.vel  = pvel[ch][d1][0] ? int(pvel[ch][d1][0]) : int(d2);
                     n.chan = ch;
                     out.notes.push_back(n);
                     for (int s = 1; s < MAX_PEND; ++s) {
                        pend[ch][d1][s - 1] = pend[ch][d1][s];
                        pvel[ch][d1][s - 1] = pvel[ch][d1][s];
                     }
                     pcount[ch][d1] = MAX_PEND - 1;
                  }
               } else if (hi == 0x80 || (hi == 0x90 && d2 == 0)) {
                  if (pcount[ch][d1] > 0) {
                     Note n;
                     n.tick = pend[ch][d1][0];
                     n.dur  = std::max(1.0, tick - n.tick);
                     n.key  = d1;
                     // the force is the one the file wrote **on the way in**: a note-off
                     // carries no velocity of its own (0x90 with 0 is a note-off, and the
                     // second byte of 0x80 is a release value). Taking it from here instead
                     // played every pattern at one fixed force.
                     n.vel = pvel[ch][d1][0] ? int(pvel[ch][d1][0]) : 100;
                     n.chan = ch;
                     out.notes.push_back(n);
                     for (int s = 1; s < pcount[ch][d1]; ++s) {
                        pend[ch][d1][s - 1] = pend[ch][d1][s];
                        pvel[ch][d1][s - 1] = pvel[ch][d1][s];
                     }
                     --pcount[ch][d1];
                  }
               }
            } else if (hi == 0xC0 || hi == 0xD0) {
               if (p + 1 > end)
                  break;
               MidiCtrl e; // a program change or the channel's aftertouch
               e.tick  = tick;
               e.kind  = (hi == 0xC0) ? MC_PROGRAM : MC_PRESSURE;
               e.chan  = ch;
               e.value = int(data[p]);
               out.ctrls.push_back(e);
               p += 1;
            } else {
               break; // corrupted stream
            }
         }
      }

      // close the notes left hanging when the track stopped
      const double trackEnd = double(tick_u);
      for (int c = 0; c < 16; ++c)
         for (int k = 0; k < 128; ++k)
            while (pcount[c][k] > 0) {
               Note n;
               n.tick = pend[c][k][0];
               n.dur  = std::max(1.0, trackEnd - n.tick);
               n.key  = k;
               n.vel  = pvel[c][k][0] ? int(pvel[c][k][0]) : 100;
               n.chan = c;
               out.notes.push_back(n);
               for (int s = 1; s < pcount[c][k]; ++s)
                  pend[c][k][s - 1] = pend[c][k][s];
               --pcount[c][k];
            }

      i = end;
   }

   out.sortNotes();
   return true;
}

bool parseMidiFile(const std::wstring &path, MidiData &out) {
   out.clear();
   std::vector<uint8_t> bytes;
   if (!readFileBytes(path, bytes)) {
      out.error = "cannot read file";
      return false;
   }
   return parseMidi(bytes.data(), bytes.size(), out);
}

// ---------------------------------------------------------------- building
std::vector<uint8_t> buildMidi(const MidiData &m) {
   const int div = m.division > 0 ? m.division : 9600;

   struct Ev {
      double              tick;
      int                 order; // note-off first when the ticks are equal
      std::vector<uint8_t> bytes;
   };
   std::vector<Ev> evs;

   {
      const uint32_t us = uint32_t(std::max(1.0, 60000000.0 / std::max(1.0, m.bpm)));
      Ev             e;
      e.tick  = 0;
      e.order = -2;
      e.bytes = {0xFF, 0x51, 0x03, uint8_t(us >> 16), uint8_t((us >> 8) & 0xFF), uint8_t(us & 0xFF)};
      evs.push_back(e);
   }
   {
      int denom_exp = 2;
      while ((1 << denom_exp) < m.tsig_denom && denom_exp < 8)
         ++denom_exp;
      Ev e;
      e.tick  = 0;
      e.order = -1;
      e.bytes = {0xFF, 0x58, 0x04, uint8_t(m.tsig_num > 0 ? m.tsig_num : 4), uint8_t(denom_exp), 24, 8};
      evs.push_back(e);
   }

   for (const Note &n : m.notes) {
      const int ch  = (n.chan >= 0 && n.chan < 16) ? n.chan : 0;
      const int key = (n.key >= 0 && n.key < 128) ? n.key : 60;
      const int vel = (n.vel > 0 && n.vel < 128) ? n.vel : 100;

      Ev on;
      on.tick  = n.tick;
      on.order = 2;
      on.bytes = {uint8_t(0x90 | ch), uint8_t(key), uint8_t(vel)};
      evs.push_back(on);

      Ev off;
      off.tick  = n.tick + std::max(1.0, n.dur);
      off.order = 1;
      off.bytes = {uint8_t(0x80 | ch), uint8_t(key), 0};
      evs.push_back(off);
   }

   // The control changes the data carries (0.16.1: the merged file speaks the panning of a
   // kit). They stand at their own tick and ahead of any note that shares it, so a host
   // reads the place of a hit before the hit itself. Pitch bends and pressure stay what
   // they have always been here: kept for the VIEWER, not written out.
   for (const MidiCtrl &c : m.ctrls) {
      if (c.kind == MC_CC) {
         const int ch = (c.chan >= 0 && c.chan < 16) ? c.chan : 0;
         Ev        e;
         e.tick  = c.tick;
         e.order = 0;
         e.bytes = {uint8_t(0xB0 | ch), uint8_t(c.cc & 0x7F), uint8_t(c.value & 0x7F)};
         evs.push_back(e);
      } else if (c.kind == MC_PROGRAM) {
         const int ch = (c.chan >= 0 && c.chan < 16) ? c.chan : 0;
         Ev        e;
         e.tick  = c.tick;
         e.order = 0;
         e.bytes = {uint8_t(0xC0 | ch), uint8_t(c.value & 0x7F)};
         evs.push_back(e);
      }
   }

   std::stable_sort(evs.begin(), evs.end(), [](const Ev &a, const Ev &b) {
      if (a.tick != b.tick)
         return a.tick < b.tick;
      return a.order < b.order;
   });

   std::vector<uint8_t> track;
   uint64_t             last_tick = 0;
   uint8_t              running   = 0;
   for (const Ev &e : evs) {
      uint64_t t   = uint64_t(std::llround(e.tick));
      uint64_t d   = t > last_tick ? t - last_tick : 0;
      last_tick    = t;
      putVarLen(track, uint32_t(d));
      if (!e.bytes.empty()) {
         const uint8_t st = e.bytes[0];
         if ((st & 0xF0) >= 0x80 && (st & 0xF0) <= 0xE0) {
            if (st == running)
               track.insert(track.end(), e.bytes.begin() + 1, e.bytes.end());
            else {
               running = st;
               track.insert(track.end(), e.bytes.begin(), e.bytes.end());
            }
         } else {
            running = 0;
            track.insert(track.end(), e.bytes.begin(), e.bytes.end());
         }
      }
   }
   putVarLen(track, 0);
   track.insert(track.end(), {0xFF, 0x2F, 0x00});

   std::vector<uint8_t> out;
   out.insert(out.end(), {'M', 'T', 'h', 'd'});
   putBe32(out, 6);
   putBe16(out, 0); // format 0
   putBe16(out, 1); // one track
   putBe16(out, uint16_t(div));
   out.insert(out.end(), {'M', 'T', 'r', 'k'});
   putBe32(out, uint32_t(track.size()));
   out.insert(out.end(), track.begin(), track.end());
   return out;
}

// ---------------------------------------------------------------- merging
MidiData mergeMidi(const std::vector<MergeClip> &clips, int ppq, bool normalize, bool repeats) {
   MidiData r;
   r.division = ppq > 0 ? ppq : 9600;

   double min_start = 1e30;
   bool   first     = true;
   for (const MergeClip &c : clips) {
      if (!c.src)
         continue;
      min_start = std::min(min_start, c.start_beat);
      if (first) {
         r.bpm        = c.src->bpm;
         r.tsig_num   = c.src->tsig_num;
         r.tsig_denom = c.src->tsig_denom;
         r.has_tsig   = c.src->has_tsig;
         first        = false;
      }
   }
   if (first)
      return r; // nothing to merge
   if (!normalize || min_start < -1e30)
      min_start = 0.0;

   for (const MergeClip &c : clips) {
      if (!c.src)
         continue;
      const MidiData &s   = *c.src;
      const int       sdiv = s.division > 0 ? s.division : 9600;
      // the bar aligned length, so repeats and clip ends line up with the grid
      const double src_beats = s.musicalLengthBeats();
      if (s.notes.empty() || src_beats <= 0.0)
         continue;

      double len = c.length_beats > 0.0 ? c.length_beats : (src_beats - c.src_offset_beats);
      if (len <= 0.0)
         continue;

      // The clip window over the source: `src_offset_beats` may be positive (the
      // clip is the second half of a `cut`) or negative (stretched to the left).
      // With `repeats` the source wraps around, so the pattern keeps looping under
      // the clip instead of sliding out of it.
      const double clip_start = c.start_beat - min_start;
      forEachNoteInClipWindow(s, c.src_offset_beats, len, repeats, [&](double t, const Note &n) {
         const double nb  = clip_start + t;
         const double nbe = nb + std::max(0.0, n.dur) / double(sdiv);
         const double end = clip_start + len;
         if (nb >= end - 1e-9)
            return;
         Note o = n;
         o.tick = nb * r.division;
         o.dur  = std::min(nbe, end) * r.division - o.tick;
         if (o.dur < 1.0)
            o.dur = 1.0;
         // The velocity ratio of the clip: one item of the same file can be played
         // softer or harder than another, and the merged file carries that.
         if (c.vel_scale != 1.0) {
            const double scaled = double(n.vel) * c.vel_scale;
            o.vel = int(std::lround(std::max(1.0, std::min(127.0, scaled))));
         }
         // ... and the width of its panning (0.16.3): the item's own ratio multiplies with
         // whatever the note already carried, so one item of a file can sit wider, or nearer
         // the middle, than its neighbours. Which way the number is spent - a channel 10
         // control change in a file, the place of a voice in the built-in synth - is the
         // caller's business; it simply travels with the note.
         if (c.pan_scale != 1.0 || n.pan != 1.0)
            o.pan = n.pan * c.pan_scale;
         r.notes.push_back(o);
      });
   }

   r.sortNotes();
   return r;
}
} // namespace tmv
