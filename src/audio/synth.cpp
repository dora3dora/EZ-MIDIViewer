#include "audio/synth.h"

#include <algorithm>
#include <cmath>

#include "core/sound.h" // voiceDescWithPatch: the patch decides what a key is

namespace tmv {

DrumKind drumKindFor(int key) {
   switch (key) {
      case 32: case 33: case 35: case 36: return DRUM_KICK;
      case 37: return DRUM_CLICK;                         // side stick
      case 38: case 40: case 117: return DRUM_SNARE;
      case 39: case 28: return DRUM_CLAP;
      case 42: case 43: case 46: return DRUM_HAT_CLOSED;
      case 44: case 54: return DRUM_HAT_OPEN;
      case 51: case 53: case 57: case 58: return DRUM_RIDE;
      case 49: case 52: case 55: return DRUM_CRASH;
      case 41: case 45: case 47: case 60: case 61: return DRUM_TOM_MID;
      case 48: case 50: case 62: case 63: return DRUM_TOM_HIGH;
      default: break;
   }
   if (key >= 35 && key <= 81)
      return DRUM_CLICK;
   return DRUM_TONE;
}

const char *drumKindName(DrumKind k) {
   switch (k) {
      case DRUM_KICK:       return "kick";
      case DRUM_SNARE:      return "snare";
      case DRUM_CLAP:       return "clap";
      case DRUM_HAT_CLOSED: return "hat-closed";
      case DRUM_HAT_OPEN:   return "hat-open";
      case DRUM_RIDE:       return "ride";
      case DRUM_CRASH:      return "crash";
      case DRUM_TOM_LOW:    return "tom-low";
      case DRUM_TOM_MID:    return "tom-mid";
      case DRUM_TOM_HIGH:   return "tom-high";
      case DRUM_CLICK:      return "click";
      default:              return "tone";
   }
}

VoiceDesc voiceDescForKey(int key, int vel) {
   VoiceDesc d;
   d.kind = drumKindFor(key);
   d.key  = key;
   d.vel  = vel > 0 ? vel : 100;

   switch (d.kind) {
      case DRUM_KICK:       d.freq = 58.0;   d.pan = 0.00; break;
      case DRUM_SNARE:      d.freq = 190.0;  d.pan = -0.08; break;
      case DRUM_CLAP:       d.freq = 1150.0; d.pan = 0.05; break;
      case DRUM_HAT_CLOSED:
      case DRUM_HAT_OPEN:   d.freq = 9000.0; d.pan = 0.22; break;
      case DRUM_RIDE:       d.freq = 7200.0; d.pan = 0.30; break;
      case DRUM_CRASH:      d.freq = 6200.0; d.pan = -0.28; break;
      case DRUM_TOM_LOW:    d.freq = 95.0 + double(key - 41) * 1.5;  d.pan = -0.22; break;
      case DRUM_TOM_MID:    d.freq = 135.0 + double(key - 45) * 1.8; d.pan = 0.00; break;
      case DRUM_TOM_HIGH:   d.freq = 190.0 + double(key - 48) * 2.0; d.pan = 0.22; break;
      case DRUM_CLICK:      d.freq = 2400.0; d.pan = 0.12; break;
      default:
         d.freq = 440.0 * std::pow(2.0, double(key - 69) / 12.0);
         d.pan  = 0.0;
         break;
   }
   if (d.freq < 20.0)
      d.freq = 20.0;
   d.pan = std::max(-0.6, std::min(0.6, d.pan));
   return d;
}

int DrumSynth::nextRand() {
   _rnd = _rnd * 1103515245 + 12345;
   return int((_rnd >> 8) & 0xFFFFFF);
}

void DrumSynth::setSampleRate(double sr) {
   _sr = sr > 4000.0 ? sr : 44100.0;
}

void DrumSynth::setLevel(float linear) {
   if (linear < 0.0f)
      linear = 0.0f;
   if (linear > 4.0f)
      linear = 4.0f;
   _level = linear;
}

// The kit's own places between the speakers are what a voice gets (kick centre, hats right,
// the toms walked across). There is no spread put on top of that: the window's panning knob of
// 0.16.1 and the item's of 0.16.3 were taken away in 0.16.5.

// The kit this synth plays. Voices that are already running keep playing with the
// settings they were started with - re-loading a kit while the preview runs must not
// change a sound that was already heard.
void DrumSynth::setPatch(const SynthPatch &patch) {
   _patch = patch;
   _patch.clampValues();
}

int DrumSynth::activeVoices() const {
   int n = 0;
   for (const auto &v : _voices)
      if (v.active)
         ++n;
   return n;
}

void DrumSynth::allOff() {
   for (auto &v : _voices)
      v.active = false;
}

void DrumSynth::noteOff(int key) {
   for (auto &v : _voices) {
      if (!v.active || v.key != key)
         continue;
      v.held = false;
      if (v.kind != DRUM_TONE)
         v.dur = std::max(0.02, std::min(v.dur, v.age + 0.05));
   }
}

DrumSynth::Voice *DrumSynth::allocVoice(const VoiceDesc &d) {
   Voice  *best        = nullptr;
   double  best_score  = -1e30;
   for (auto &v : _voices) {
      if (!v.active) {
         best = &v;
         break;
      }
      const double score = v.age / std::max(0.01, v.dur);
      if (score > best_score) {
         best_score = score;
         best       = &v;
      }
   }
   if (!best)
      best = &_voices[0];

   Voice v;
   v.active = true;
   v.kind   = d.kind;
   v.key    = d.key;
   v.vel    = d.vel;
   v.freq   = d.freq;
   // The place the kit has for this kind of drum, and nothing on top of it. A hit keeps the
   // side it belongs to, and the end of the field stops it.
   v.pan    = std::max(-1.0, std::min(1.0, d.pan));
   v.phase  = 0.0;
   v.held   = (d.kind == DRUM_TONE);
   v.tone   = 0.0;
   v.noise  = 0.0;
   // what the patch brings to this voice: the key's own level (turned down to 0 the
   // key is silent, which is how a kit can leave one pad out), and the kit's length
   // ratio (a longer sound has to fade more slowly, so a stretched kit keeps its
   // shape). The brightness ratio divides the low-pass coefficient further down.
   v.level = _patch.levelOf(d.key);
   if (v.level > 1.0)
      v.level = 1.0;
   v.len = _patch.decay > 0.0 ? _patch.decay : 1.0;

   switch (d.kind) {
      case DRUM_KICK:       v.dur = 0.45; v.freq2 = d.freq * 0.55; v.lp_b = 0.35; break;
      case DRUM_SNARE:      v.dur = 0.30; v.freq2 = d.freq * 0.90; v.lp_b = 0.55; break;
      case DRUM_CLAP:       v.dur = 0.35; v.freq2 = d.freq;        v.lp_b = 0.25; break;
      case DRUM_HAT_CLOSED: v.dur = 0.08; v.freq2 = d.freq;        v.lp_b = 0.02; break;
      case DRUM_HAT_OPEN:   v.dur = 0.45; v.freq2 = d.freq;        v.lp_b = 0.02; break;
      case DRUM_RIDE:       v.dur = 1.10; v.freq2 = d.freq;        v.lp_b = 0.05; break;
      case DRUM_CRASH:      v.dur = 1.60; v.freq2 = d.freq;        v.lp_b = 0.10; break;
      case DRUM_TOM_LOW:    v.dur = 0.55; v.freq2 = d.freq * 0.60; v.lp_b = 0.30; break;
      case DRUM_TOM_MID:    v.dur = 0.45; v.freq2 = d.freq * 0.60; v.lp_b = 0.30; break;
      case DRUM_TOM_HIGH:   v.dur = 0.38; v.freq2 = d.freq * 0.60; v.lp_b = 0.30; break;
      case DRUM_CLICK:      v.dur = 0.09; v.freq2 = d.freq;        v.lp_b = 0.15; break;
      default:              v.dur = 1.20; v.freq2 = d.freq;        v.lp_b = 0.20; break;
   }
   // the kit's ratios, applied to whatever this sound is on its own
   v.dur *= v.len;
   if (_patch.tone > 0.0) {
      v.lp_b /= _patch.tone; // a brighter kit keeps more of the noise
      v.lp_b = std::max(0.001, std::min(0.95, v.lp_b));
   }

   // What the **shape of this sound** adds (0.14.3): what it is built from, its own gain,
   // the way up, how fast it fades away, its pitch and how far that pitch travels while it
   // sounds, and its brightness. A sound nobody shaped is left exactly as the block above
   // made it.
   const DrumShape &sh = _patch.shapeOf(int(d.kind));
   v.source  = sh.source;
   v.sgain   = sh.gain;
   v.attack  = sh.attack;
   v.release = sh.release;
   if (sh.pitch != 0.0) {
      const double mul = std::pow(2.0, sh.pitch / 12.0);
      v.freq  *= mul;
      v.freq2 *= mul;
   }
   // the sweep the sound has by itself, in semitones, plus what was asked for on top
   v.env_semi = (v.freq > 0.0 && v.freq2 != v.freq) ? std::log2(v.freq2 / v.freq) * 12.0 : 0.0;
   if (sh.pitch_env != 0.0)
      v.env_semi += sh.pitch_env;
   if (v.env_semi != 0.0)
      v.freq2 = v.freq * std::pow(2.0, v.env_semi / 12.0);
   if (sh.length != 1.0)
      v.dur = std::max(0.01, v.dur * sh.length);
   if (sh.tone != 1.0) {
      v.lp_b /= sh.tone;
      v.lp_b = std::max(0.001, std::min(0.95, v.lp_b));
   }

   *best = v;
   return best;
}

void DrumSynth::noteOn(int key, int vel, double note_len_seconds) {
   if (key < 0 || key > 127)
      return;
   // The patch decides what a key is: a key that is not mapped stays silent, which is
   // how the SYNTH pop-up can leave one pad of the library alone.
   VoiceDesc d;
   if (!voiceDescWithPatch(_patch, key, vel, d))
      return;
   Voice *v = allocVoice(d);
   if (note_len_seconds > 0.0) {
      const double held = note_len_seconds;
      if (d.kind == DRUM_TONE)
         v->dur = std::max(0.12, std::min(8.0, held + 0.20));
      else
         v->dur = std::max(0.03, std::min(held + 0.05, v->dur + held));
   }
}

void DrumSynth::renderVoice(Voice &v, float *outL, float *outR, uint32_t frames) {
   const double INV_PI = 3.14159265358979323846;
   const double inv_sr = 1.0 / _sr;
   const double vel    = std::pow(double(v.vel) / 127.0, 1.6);
   const double ang    = (v.pan + 1.0) * INV_PI / 4.0;
   const double pan_l  = std::cos(ang);
   const double pan_r  = std::sin(ang);

   double decay = 2.2, amp = 0.4;
   switch (v.kind) {
      case DRUM_KICK:       decay = 12.0; amp = 1.00; break;
      case DRUM_SNARE:      decay = 16.0; amp = 0.70; break;
      case DRUM_CLAP:       decay = 10.0; amp = 0.55; break;
      case DRUM_HAT_CLOSED: decay = 90.0; amp = 0.28; break;
      case DRUM_HAT_OPEN:   decay = 12.0; amp = 0.32; break;
      case DRUM_RIDE:       decay = 4.0;  amp = 0.26; break;
      case DRUM_CRASH:      decay = 3.0;  amp = 0.38; break;
      case DRUM_TOM_LOW:
      case DRUM_TOM_MID:
      case DRUM_TOM_HIGH:   decay = 9.0;  amp = 0.62; break;
      case DRUM_CLICK:      decay = 45.0; amp = 0.26; break;
      default:              decay = 2.2;  amp = 0.40; break;
   }
   // the patch's own level for this key, and its length ratio: a stretched sound has
   // to fade away more slowly, or a stretched kit would only be louder at the start
   amp *= v.level;
   if (v.len > 0.0 && v.len != 1.0)
      decay /= v.len;
   // the shape of the sound: its own output level, and how fast it fades away
   // (a release of 2 fades twice as fast, 0.5 keeps it twice as long)
   amp *= v.sgain;
   if (v.release > 0.0 && v.release != 1.0)
      decay *= v.release;

   const bool noise_like = (v.kind == DRUM_HAT_CLOSED || v.kind == DRUM_HAT_OPEN || v.kind == DRUM_RIDE ||
                            v.kind == DRUM_CRASH || v.kind == DRUM_SNARE || v.kind == DRUM_CLAP ||
                            v.kind == DRUM_CLICK);
   const bool swept = (v.kind == DRUM_KICK || v.kind == DRUM_TOM_LOW || v.kind == DRUM_TOM_MID ||
                       v.kind == DRUM_TOM_HIGH);

   for (uint32_t i = 0; i < frames; ++i) {
      if (!v.active)
         return;
      const double t = v.age;
      if (t >= v.dur) {
         v.active = false;
         return;
      }

      double env = std::exp(-t * decay);
      // the way up: what the shape of the sound chose, or the near-instant rise the
      // sound has by itself
      if (v.attack >= 0.0)
         env *= (1.0 - std::exp(-t / std::max(0.0001, v.attack)));
      else if (noise_like || v.kind == DRUM_TONE)
         env *= (1.0 - std::exp(-t * 3000.0));
      if (!v.held)
         env *= std::exp(-t * 6.0);
      if (v.kind == DRUM_CLAP) {
         double b = 0.0;
         for (int k = 0; k < 3; ++k) {
            const double ts = t - k * 0.013;
            if (ts >= 0.0)
               b += std::exp(-ts * 22.0);
         }
         env *= b * 0.6;
      }

      v.noise = double(nextRand()) / 8388607.0 - 1.0;
      v.tone += v.lp_b * (v.noise - v.tone);
      const double band = v.noise - v.tone;

      // The two parts a sound is built from. Every sound keeps its own mix of them; the
      // shape of the sound can then ask for the pitch alone, the noise alone, or both.
      // A swept pitch travels from where it started down to where it ends, on the same
      // curve the swept sounds always used.
      const double fcur = (v.env_semi != 0.0)
                             ? (v.freq2 + (v.freq - v.freq2) * std::exp(-t * 32.0))
                             : v.freq;
      double tone_part  = 0.0;
      double noise_part = 0.0;
      if (swept) {
         v.phase += 2.0 * INV_PI * fcur * inv_sr;
         tone_part = std::sin(v.phase);
         if (v.kind == DRUM_KICK)
            noise_part = 0.25 * band * std::exp(-t * 200.0);
      } else if (v.kind == DRUM_TONE) {
         v.phase += 2.0 * INV_PI * fcur * inv_sr;
         if (v.phase > 2.0 * INV_PI)
            v.phase -= 2.0 * INV_PI;
         tone_part = std::sin(v.phase) + 0.5 * std::sin(2.0 * v.phase)
                   + 0.25 * std::sin(3.0 * v.phase);
      } else {
         v.phase += 2.0 * INV_PI * fcur * inv_sr;
         if (v.phase > 2.0 * INV_PI)
            v.phase -= 2.0 * INV_PI;
         switch (v.kind) {
            case DRUM_SNARE:
               tone_part = 0.5 * std::sin(v.phase);
               noise_part = 0.6 * band;
               break;
            case DRUM_CLAP: noise_part = band; break;
            case DRUM_HAT_CLOSED:
            case DRUM_HAT_OPEN:
               tone_part  = 0.25 * std::sin(3.0 * v.phase);
               noise_part = 0.75 * band;
               break;
            case DRUM_RIDE:
            case DRUM_CRASH:
               tone_part  = 0.2 * std::sin(2.0 * v.phase);
               noise_part = 0.6 * v.noise + 0.25 * v.tone;
               break;
            case DRUM_CLICK:
               tone_part  = 0.35 * std::sin(v.phase);
               noise_part = band;
               break;
            default: noise_part = band; break;
         }
      }

      double s = tone_part + noise_part; // as the sound has it
      if (v.source == DS_TONE)
         s = tone_part;
      else if (v.source == DS_NOISE)
         s = noise_part;

      const double out = s * env * vel * amp;
      outL[i] += float(out * pan_l);
      outR[i] += float(out * pan_r);

      v.age += inv_sr;
   }
}

void DrumSynth::render(float *outL, float *outR, uint32_t frames) {
   if (frames == 0)
      return;
   for (uint32_t i = 0; i < frames; ++i) {
      outL[i] = 0.0f;
      outR[i] = 0.0f;
   }
   for (auto &v : _voices)
      if (v.active)
         renderVoice(v, outL, outR, frames);

   // The patch's output gain sits on top of the plug-in's own level: the knob of the
   // SYNTH pop-up (and the one in the toolbar) is what this is.
   const float lvl = _level * float(_patch.gain);
   for (uint32_t i = 0; i < frames; ++i) {
      const float l = outL[i] * lvl;
      const float r = outR[i] * lvl;
      // soft clip to keep the preview safe
      outL[i] = std::tanh(double(l)) > 1.0 ? float(std::tanh(double(l))) : l;
      outR[i] = std::tanh(double(r)) > 1.0 ? float(std::tanh(double(r))) : r;
   }
}

// ---------------------------------------------------------------- preview plan
PreviewPlan buildPlanFromMidi(const MidiData &m, double start_beat) {
   PreviewPlan p;
   const int   div = m.division > 0 ? m.division : 9600;
   p.events.reserve(m.notes.size() * 2);
   for (const Note &n : m.notes) {
      PreviewEvent on;
      on.beat = start_beat + n.tick / double(div);
      on.on   = true;
      on.key  = n.key;
      on.vel  = n.vel;
      p.events.push_back(on);

      PreviewEvent off;
      off.beat = start_beat + (n.tick + std::max(1.0, n.dur)) / double(div);
      off.on   = false;
      off.key  = n.key;
      off.vel  = 0;
      p.events.push_back(off);
   }
   std::stable_sort(p.events.begin(), p.events.end(), [](const PreviewEvent &a, const PreviewEvent &b) {
      if (a.beat != b.beat)
         return a.beat < b.beat;
      return !a.on && b.on; // note-off first
   });
   // The bar aligned length: a pattern that stops a hair before its bar line still
   // occupies the whole bar, so the plan (and a loop) lines up with the grid.
   p.length_beats = start_beat + m.musicalLengthBeats();
   return p;
}
} // namespace tmv
