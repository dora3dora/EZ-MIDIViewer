// Standard MIDI File (SMF) read / write / merge helpers.
#pragma once

#include <cstdint>
#include <cmath>
#include <string>
#include <vector>

namespace tmv {

struct Note {
   double tick = 0.0; // absolute tick inside the source file
   double dur  = 0.0;
   int    key  = 0;
   int    vel  = 0;
   int    chan = 0;
   // How far this hit sits from the middle of the kit, as a ratio of the place the sound
   // has by itself (1.0 = exactly where the kit puts it, 0 = dead centre, 4 = four times
   // as far out). Nothing in a MIDI file says this: it is put on a note on the way out, by
   // the `pan` knob of the one arrange item it belongs to (0.16.3), so two items of the
   // same file can be heard at different widths. It is deliberately not part of
   // `operator==`: whether a note was edited is a question about place, pitch, force and
   // channel - where it is heard is how it is played, not what stands in the file.
   double pan = 1.0;

   // two notes are the same note when position, length, pitch, force and channel
   // all agree (used to tell an edit from the file as it is on disk)
   bool operator==(const Note &o) const {
      return tick == o.tick && dur == o.dur && key == o.key && vel == o.vel && chan == o.chan;
   }
   bool operator!=(const Note &o) const { return !(*this == o); }
};

// ---- what the file carries besides its notes ------------------------------
// A pattern is more than its hits: it names its author, it carries a tempo map, and it
// may hold control changes, program changes and pitch bends. None of those is played by
// the built-in drum synth, but all of them are part of the data of the file, so they are
// kept and the VIEWER shows them.
enum MidiCtrlKind { MC_CC = 0, MC_PROGRAM = 1, MC_BEND = 2, MC_PRESSURE = 3 };

struct MidiCtrl {
   double tick  = 0.0; // the file's own ticks
   int    kind  = MC_CC;
   int    chan  = 0;
   int    cc    = 0; // the controller number (MC_CC only)
   int    value = 0; // 0..127, or 0..16383 for a bend (8192 = centre)
};

// a piece of text the file carries (SMF meta type: 1 text, 2 copyright, 3 name,
// 4 instrument, 5 lyric, 6 marker, 7 cue)
struct MidiText {
   double      tick = 0.0;
   int         kind = 1;
   std::string text;
};

// a tempo mark after the one at the start: the file's tempo map
struct MidiTempo {
   double tick = 0.0;
   double bpm  = 120.0;
};

struct MidiData {
   int    format       = 0;
   int    division     = 9600; // ticks per beat, metrical only
   double bpm          = 120.0;
   int    tsig_num     = 4;
   int    tsig_denom   = 4;
   bool   has_tsig     = false;
   // the key signature meta event (0 = C major / A minor, positive = sharps,
   // negative = flats), and whether the file said minor
   int    key_sig      = 0;
   bool   minor_key    = false;
   bool   has_key_sig  = false;
   std::vector<Note> notes;    // sorted by tick
   std::vector<MidiCtrl>  ctrls;  // in the order the tracks wrote them
   std::vector<MidiText>  texts;  // name / copyright / marker / lyric / cue
   std::vector<MidiTempo> tempos; // the tempo map, the first mark included

   std::string error;          // empty when ok

   double beatsPerBar() const;
   double endTick() const;     // last tick reached by any note
   double lengthBeats() const; // (endTick / division), in beats
   // The length a clip made of this file should have on the grid. A library
   // pattern normally ends a little before the bar line it belongs to (the last
   // hit is on it, its note-off is not), which used to place a slightly too short
   // clip: 31.62 beats for an eight bar pattern. Rounding up makes the clip tile
   // cleanly and shows its real size:
   //   within one beat of a whole bar count  -> that many bars
   //   else within half a beat of a beat     -> that beat
   //   else the exact length (a half bar fill stays a half bar fill)
   double musicalLengthBeats() const;
   int    keyMin() const;
   int    keyMax() const;
   // how hard the file hits: the softest and the loudest note velocity in it
   int    velMin() const;
   int    velMax() const;
   double bpmAtStart() const { return bpm; }

   void sortNotes();
   void clear();
};

// Parsing ------------------------------------------------------------------
bool parseMidi(const uint8_t *data, size_t size, MidiData &out);
bool parseMidiFile(const std::wstring &path, MidiData &out);
bool readFileBytes(const std::wstring &path, std::vector<uint8_t> &out);
bool writeFileBytes(const std::wstring &path, const uint8_t *data, size_t size);

// Building -----------------------------------------------------------------
// Writes a single-track format-0 file using m.division / m.bpm / m.tsig.
std::vector<uint8_t> buildMidi(const MidiData &m);

// Every note that sounds inside one clip window, in the order they should be
// played. `fn(beat_in_clip, note)` gets the beat measured from the clip start.
// A clip offset may be positive (the clip is the second half of a cut) or negative
// (stretched to the left); with `repeats` the source wraps around, so the pattern
// loops under the clip instead of sliding out of it.
template <class Fn>
void forEachNoteInClipWindow(const MidiData &src, double offset_beats, double length_beats, bool repeats,
                             Fn &&fn) {
   const double div = src.division > 0 ? double(src.division) : 9600.0;
   const double len = src.musicalLengthBeats();
   if (div <= 0.0 || len <= 0.0 || src.notes.empty())
      return;
   const double window = length_beats > 0.0 ? length_beats : (len - offset_beats);
   if (window <= 0.0)
      return;

   // How many source passes the window covers (one when it fits inside a pass).
   // Without `repeats` the source is only ever played once, from its own start.
   const int start_pass = repeats ? int(std::floor(offset_beats / len)) : 0;
   int       passes     = 1;
   if (repeats) {
      passes = int(std::floor((offset_beats + window) / len)) - start_pass + 1;
      if (passes > 4096)
         passes = 4096; // a runaway window: stop rather than spin
   }
   if (passes <= 0)
      return;

   for (int p = 0; p < passes; ++p) {
      const double shift = double(start_pass + p) * len - offset_beats; // clip time of tick 0
      for (const Note &n : src.notes) {
         const double t = n.tick / div + shift;
         if (t >= window)
            break; // the notes are sorted by tick
         if (t < 0.0)
            continue; // the clip window cuts the source here
         fn(t, n);
      }
   }
}

// Merging ------------------------------------------------------------------
struct MergeClip {
   const MidiData *src         = nullptr;
   double          start_beat  = 0.0; // position inside the merged timeline
   double          length_beats = 0.0; // <= 0 -> the rest of the source, from the offset on
   // where inside the source this clip starts to play (cut / stretched clips)
   double          src_offset_beats = 0.0;
   // the velocity ratio of this one clip (1.0 = as the file writes it). The knob in
   // the VIEWER sets it, and it only ever affects the item it was set for.
   double          vel_scale   = 1.0;
   // ... and the same for its panning (0.16.3): a ratio of the place each of the item's
   // sounds has in the kit. 1.0 = the kit as it stands, 0 = every hit of the item pulled
   // to the middle, 4 = every hit four times as far out. It rides on the notes as they
   // leave, so the item's own width multiplies with the window's `pan` knob.
   double          pan_scale   = 1.0;
};

// Merges every clip into one format-0 MidiData.
//  - notes are converted to beats using their own division, then re-quantized to `ppq`
//  - a clip shorter than its source cuts the notes
//  - a longer clip repeats the source when `repeats` is true, otherwise the
//    source is played once and the rest of the clip stays empty
//  - when `normalize` is true the earliest clip start becomes tick 0
MidiData mergeMidi(const std::vector<MergeClip> &clips, int ppq = 9600, bool normalize = true,
                   bool repeats = true);

} // namespace tmv
