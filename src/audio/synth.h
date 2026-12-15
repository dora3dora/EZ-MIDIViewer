// Small built-in drum/pitch synthesiser used for the preview and for notes
// arriving from the host.
#pragma once

#include <cstdint>
#include <vector>

#include "core/midi.h"

namespace tmv {

enum DrumKind {
   DRUM_NONE = 0,
   DRUM_KICK,
   DRUM_SNARE,
   DRUM_CLAP,
   DRUM_HAT_CLOSED,
   DRUM_HAT_OPEN,
   DRUM_RIDE,
   DRUM_CRASH,
   DRUM_TOM_LOW,
   DRUM_TOM_MID,
   DRUM_TOM_HIGH,
   DRUM_CLICK,
   DRUM_TONE, // pitched fallback for non drum notes
};

DrumKind drumKindFor(int key);
const char *drumKindName(DrumKind k);

struct VoiceDesc {
   DrumKind kind = DRUM_TONE;
   double   freq = 220.0;
   int      key  = 0;
   int      vel  = 100;
   double   pan  = 0.0; // -1 .. 1
};

VoiceDesc voiceDescForKey(int key, int vel);

// ---- the built-in sound source, as data -----------------------------------
// Which note plays which sound, how loud that note is on its own, and how the whole
// kit is shaped. The SYNTH pop-up edits this, it travels with the project, and it can
// be kept as a named preset (the file form of it lives in core/sound.h). It sits next
// to DrumKind on purpose: the kind is what a key gets mapped to.
// ---- how one sound of the kit is shaped -----------------------------------
// Every sound (kick, snare, hat, tom, click, tone...) carries this on its own, so the same
// kit can be re-shaped without touching which key plays what. The SYNTH pop-up edits it,
// it travels with the project, and it is kept in the kit preset file.
// The values below leave a sound exactly as this build plays it by default.
enum DrumSource {
   DS_DEFAULT = 0, // as the sound has it itself (a hat is noise, a kick is a swept tone)
   DS_TONE   = 1, // the pitch only
   DS_NOISE  = 2, // the noise only
   DS_BOTH   = 3  // both, evenly
};

struct DrumShape {
   double gain      = 1.0; // the sound's own output level, 0 .. 2
   int    source    = DS_DEFAULT;
   double pitch     = 0.0;  // semitones on top of the pitch the key carries, -24 .. +24
   double attack    = -1.0; // seconds of the way up (-1 = as the sound has it), 0 .. 0.20
   double release   = 1.0;  // how fast it fades away: 0.25 = long, 4 = short
   double pitch_env = 0.0;  // extra semitones the pitch travels while it sounds
   double tone      = 1.0;  // brightness of the noise part, 0.2 .. 5
   double length    = 1.0;  // how long the sound may run, 0.2 .. 5

   bool operator==(const DrumShape &o) const {
      return gain == o.gain && source == o.source && pitch == o.pitch && attack == o.attack
             && release == o.release && pitch_env == o.pitch_env && tone == o.tone
             && length == o.length;
   }
   bool operator!=(const DrumShape &o) const { return !(*this == o); }
   // nothing chosen: the sound keeps what this build gives it
   bool untouched() const {
      return gain == 1.0 && source == DS_DEFAULT && pitch == 0.0 && attack == -1.0
             && release == 1.0 && pitch_env == 0.0 && tone == 1.0 && length == 1.0;
   }
   void clampValues();
};

struct SynthPatch {
   double gain  = 1.0; // the output of the built-in synth, 0 .. 2 (1 = as it is)
   double tune  = 1.0; // every pitch, as a ratio (0.25 .. 4)
   double decay = 1.0; // every length, as a ratio (0.2 .. 5)
   double tone  = 1.0; // every brightness, as a ratio (0.2 .. 5)

   // ---- what a key with no assignment of its own plays (0.15.2) --------------
   // A kit does not have to name all 128 keys. The sound here is what a key plays when it
   // was never given one of its own - "tone" by default, which is what makes a piano part
   // audible without a single row in the table. `default_level` is how loud those keys are.
   // A key that was silenced on purpose keeps an entry of its own (mute[]), so it stays
   // out of the sound whatever the default is set to.
   uint8_t default_kind  = uint8_t(DRUM_TONE);
   double  default_level = 0.9;

   uint8_t kind[128]  = {}; // a key's own DrumKind, 0 = it plays the kit's default
   double  level[128] = {}; // and its own level (0 .. 1)
   uint8_t mute[128]  = {}; // 1 = this key plays nothing, whatever the default says

   // The shape of every sound, indexed by DrumKind (index 0 = "none", unused). This is
   // what makes a kick shorter or a hat noisier without re-mapping a single key.
   static constexpr int kShapeCount = DRUM_TONE + 1;
   DrumShape shape[kShapeCount] = {};

   bool operator==(const SynthPatch &o) const;
   bool operator!=(const SynthPatch &o) const;

   // the kit this build plays when nothing else was asked for
   static SynthPatch standard();
   // an empty kit: every key silent, the globals at their normal values
   static SynthPatch silent();

   bool     mapped(int key) const;   // that key stands out: its own sound, or silence of its own
   bool     assigned(int key) const; // it was given a sound of its own
   bool     silenced(int key) const; // it was left silent against the kit's default
   int      mappedCount() const;     // how many rows the table holds
   DrumKind soundOf(int key) const;  // what it plays (the kit's default when it has none)
   double   levelOf(int key) const; // 0 when that key is silent
   // the kit's own answer for a key that was never given one
   DrumKind defaultSound() const;
   double   defaultLevel() const;
   // the shape of the sound a key plays (the "none" slot answers with a neutral shape)
   const DrumShape &shapeOf(int sound_kind) const;
   DrumShape      &shapeRef(int sound_kind);
   // the same shape as text for the SYNTH pop-up and the log: "gain 1.0, tone, pitch +3,
   // attack 5 ms, release 1.0, pitch env 12, brightness 1.0, length 1.0"
   std::wstring    describeShape(int sound_kind) const;
   void     setSound(int key, DrumKind kind, double key_level = 0.9);
   void     setLevel(int key, double level);
   // the key's own setting goes away: it plays what the kit's default says
   void     unmapped(int key);
   // the key plays nothing at all, whatever the default is
   void     silence(int key);
   // the kit's default sound / level, for every key that has nothing of its own
   void     setDefaultSound(DrumKind sound);
   void     setDefaultLevel(double level);
   // the default walked one step through the sounds (0.15.2: the SYNTH pop-up's - / +)
   void     cycleDefaultSound(int steps);
   // every key leaves the map at once: the knobs, the levels and the shapes of the
   // sounds stay as they were, only the key -> sound table is emptied. What is left is
   // the kit's default sound - the table no longer says anything about a key.
   int      clearMap(); // returns how many keys left the table
   // moves one key's sound by `steps` through the list of sounds (the - / + buttons),
   // which starts at "none": a row can be silenced without leaving the table
   void   cycleSound(int key, int steps);
   // the lowest key that is not used yet, starting at `prefer`
   int  firstFreeKey(int prefer) const;
   // "C2 = kick x0.90" for one row, and a one-liner for the toolbar / the log
   std::wstring describeKey(int key) const;
   std::wstring describe() const;
   // the same key set and levels, ignoring the globals: tells an edited kit from the
   // standard one
   bool sameKeysAs(const SynthPatch &o) const;
   void clampValues();
};

class DrumSynth {
public:
   void   setSampleRate(double sr);
   void   noteOn(int key, int vel, double note_len_seconds = -1.0);
   void   noteOff(int key);
   void   allOff();
   void   setLevel(float linear);
   float  level() const { return _level; }
   int    activeVoices() const;

   // The patch this synth plays: which key is mapped to which sound, its own level,
   // and the kit's gain / tune / decay / tone. A key that is not mapped stays silent,
   // which is how the SYNTH pop-up can turn a pad of the library off. The output gain
   // of the patch multiplies the level, so the knob of the toolbar and the preview
   // level of the plug-in both work on top of it.
   void             setPatch(const SynthPatch &patch);
   const SynthPatch &patch() const { return _patch; }
   // the same, one key at a time: the pop-up and the harness use these
   bool             keyMapped(int key) const { return _patch.mapped(key); }

   void   render(float *outL, float *outR, uint32_t frames);

private:
   struct Voice {
      bool     active = false;
      DrumKind kind   = DRUM_TONE;
      double   age    = 0.0;
      double   dur    = 0.4;
      double   freq   = 220.0;
      double   freq2  = 220.0; // pitch target for sweeps
      double   phase  = 0.0;
      double   noise  = 0.0;
      double   nphase = 0.0;
      int      key    = 0;
      int      vel    = 100;
      double   pan    = 0.0;
      double   gate   = 1.0;
      bool     held   = false;
      double   lp_a   = 0.0;
      double   lp_b   = 0.0;
      double   tone   = 0.0;
      // what the patch added to this voice: its own level, and the kit's decay (the
      // envelope is divided by it, so a longer sound also fades more slowly)
      double   level  = 1.0;
      double   len    = 1.0;
      // what the **shape of its sound** adds: what it is built from (tone / noise / both),
      // its own gain, the way up in seconds (<0 = the sound's own), how fast it fades
      // away, and how far the pitch travels while it sounds (semitones)
      int      source   = DS_DEFAULT;
      double   sgain    = 1.0;
      double   attack   = -1.0;
      double   release  = 1.0;
      double   env_semi = 0.0;
      double   base_freq = 220.0;
   };

   double      _sr    = 48000.0;
   float  _level = 0.8f;
   int      _rnd   = 0x1234abcd;
   Voice      _voices[24];
   SynthPatch _patch = SynthPatch::standard();

   int    nextRand();
   Voice *allocVoice(const VoiceDesc &d);
   void   renderVoice(Voice &v, float *outL, float *outR, uint32_t frames);
};

// ---- preview scheduling --------------------------------------------------
struct PreviewEvent {
   double beat = 0.0;
   bool   on   = true;
   int    key  = 0;
   int    vel  = 100;
};

struct PreviewPlan {
   std::vector<PreviewEvent> events; // sorted by beat
   double                    length_beats = 0.0;
   std::wstring              label;
   bool                      loop = true;
   // The loop window this plan plays inside, in the plan's own beats. Set by the loop
   // range of the ARRANGE view when it is switched on: the plan keeps its arrange
   // beats (so the playhead lines up with the ruler exactly where the range is) and the
   // window decides where the plug-in's own clock folds a pass back. 0 / 0 = all of the
   // plan. The events themselves are never trimmed: a DAW that drives the transport
   // with HOST SYNC on plays the arrangement as written, band or no band.
   double loop_from_beat = 0.0;
   double loop_to_beat   = 0.0; // 0 = the end of the plan
   // The keys that a pass inside the window leaves sounding: their note-off lies past
   // the right hand end of the window, so the wrap has to turn them off. Worked out
   // when the window is set, because the plan holds every event of the arrangement.
   std::vector<int> loop_open_keys;
   bool   hasLoop() const { return loop_to_beat > loop_from_beat + 1e-9; }
   bool   empty() const { return events.empty(); }
};

PreviewPlan buildPlanFromMidi(const MidiData &m, double start_beat = 0.0);

} // namespace tmv
