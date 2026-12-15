// The built-in synth patch: the standard kit, the .tmsynth files and the small
// helpers the SYNTH pop-up drives.
#include "core/sound.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <string>

#include "port/port.h" // Win32 file / shell calls, or their macOS stand-in

#include "core/midi.h"
#include "core/model.h"  // utf8FromWide / wideFromUtf8
#include "core/naming.h"  // the name, the folders, envValue
#include "core/settings.h" // settingsDataFolder
#include "core/notemap.h" // midiKeyName / parseMidiKey, for the "<key>=<sound>" lines
#include "core/theme.h"   // sanitizePresetName, the same rules for every preset

namespace tmv {
namespace {

// The sounds the pop-up can put on a key, in the order its - / + walk through.
struct SoundEntry {
   DrumKind     kind;
   const char * label;
};
const SoundEntry kSounds[kSynthSoundCount] = {
    {DRUM_KICK, "kick"},   {DRUM_SNARE, "snare"}, {DRUM_CLAP, "clap"},
    {DRUM_HAT_CLOSED, "hat closed"}, {DRUM_HAT_OPEN, "hat open"}, {DRUM_RIDE, "ride"},
    {DRUM_CRASH, "crash"}, {DRUM_TOM_LOW, "tom low"}, {DRUM_TOM_MID, "tom mid"},
    {DRUM_TOM_HIGH, "tom high"}, {DRUM_CLICK, "click"}, {DRUM_TONE, "tone"},
};

std::wstring presetPathIn(const std::wstring &dir, const std::wstring &name) {
   const std::wstring clean = sanitizePresetName(name, L"kit");
   if (dir.empty() || clean.empty())
      return std::wstring();
   std::wstring d = dir;
   while (!d.empty() && (d.back() == L'\\' || d.back() == L'/'))
      d.pop_back();
   return d + L"\\" + clean + L".tmsynth";
}

std::wstring presetWhy(const wchar_t *why, const std::wstring &file) {
   std::wstring out = why;
   out += L": ";
   out += file;
   return out;
}

double clampRange(double v, double lo, double hi) {
   if (!(v == v)) // NaN
      return lo;
   return std::max(lo, std::min(hi, v));
}

} // namespace

bool SynthPatch::operator==(const SynthPatch &o) const {
   if (gain != o.gain || tune != o.tune || decay != o.decay || tone != o.tone)
      return false;
   if (default_kind != o.default_kind || default_level != o.default_level)
      return false;
   for (int k = 0; k < 128; ++k)
      if (kind[k] != o.kind[k] || level[k] != o.level[k] || mute[k] != o.mute[k])
         return false;
   for (int s = 0; s < kShapeCount; ++s)
      if (shape[s] != o.shape[s])
         return false;
   return true;
}

bool SynthPatch::operator!=(const SynthPatch &o) const {
   return !(*this == o);
}

// The kit this build plays when nothing was asked for. Since 0.15.2 the kit carries a
// sound of its own for every key that was never given one - "tone" - so the table only
// holds the keys that actually name a drum: the ones the tone would not have said. That is
// exactly what this build played before (the drum range by name, everything else a tone),
// only written down once instead of 77 times.
SynthPatch SynthPatch::standard() {
   SynthPatch p; // default_kind = tone, default_level = 0.9
   p.gain = 1.0;
   for (int k = 0; k < 128; ++k) {
      const DrumKind kind = drumKindFor(k);
      if (kind == DRUM_TONE)
         continue; // the kit's own default answers that key
      p.kind[k]  = uint8_t(kind);
      p.level[k] = 0.9;
   }
   return p;
}

// Nothing named, and the default answer is silence too: this kit plays no key at all.
SynthPatch SynthPatch::silent() {
   SynthPatch p;
   p.default_kind  = uint8_t(DRUM_NONE);
   p.default_level = 0.0;
   return p;
}

// A key stands out when the table says something about it: a sound of its own, or a
// silence of its own. Those are the rows the SYNTH pop-up lists.
bool SynthPatch::mapped(int key) const {
   return key >= 0 && key < 128 && (kind[key] != uint8_t(DRUM_NONE) || mute[key] != 0);
}

bool SynthPatch::assigned(int key) const {
   return key >= 0 && key < 128 && kind[key] != uint8_t(DRUM_NONE);
}

bool SynthPatch::silenced(int key) const {
   return key >= 0 && key < 128 && kind[key] == uint8_t(DRUM_NONE) && mute[key] != 0;
}

int SynthPatch::mappedCount() const {
   int n = 0;
   for (int k = 0; k < 128; ++k)
      if (mapped(k))
         ++n;
   return n;
}

DrumKind SynthPatch::soundOf(int key) const {
   if (key < 0 || key >= 128)
      return DRUM_NONE;
   if (kind[key] != uint8_t(DRUM_NONE))
      return DrumKind(kind[key]);
   if (mute[key] != 0)
      return DRUM_NONE; // this key was silenced on purpose
   return DrumKind(default_kind); // nothing of its own: the kit answers
}

double SynthPatch::levelOf(int key) const {
   if (key < 0 || key >= 128)
      return 0.0;
   if (kind[key] != uint8_t(DRUM_NONE))
      return clampRange(level[key], 0.0, 1.0);
   if (mute[key] != 0)
      return 0.0;
   return clampRange(default_level, 0.0, 1.0);
}

DrumKind SynthPatch::defaultSound() const {
   return DrumKind(default_kind); // DRUM_NONE = a key with nothing of its own stays silent
}

double SynthPatch::defaultLevel() const {
   return clampRange(default_level, 0.0, 1.0);
}

// ---- the shape of one sound ------------------------------------------------
void DrumShape::clampValues() {
   gain       = clampRange(gain, 0.0, 2.0);
   source     = (source < DS_DEFAULT || source > DS_BOTH) ? DS_DEFAULT : source;
   pitch      = clampRange(pitch, -24.0, 24.0);
   attack     = (attack < 0.0) ? -1.0 : clampRange(attack, 0.0, 0.20);
   release    = clampRange(release, 0.2, 5.0);
   pitch_env  = clampRange(pitch_env, -24.0, 48.0);
   tone       = clampRange(tone, 0.2, 5.0);
   length     = clampRange(length, 0.2, 5.0);
}

const DrumShape &SynthPatch::shapeOf(int sound_kind) const {
   static const DrumShape neutral;
   if (sound_kind <= 0 || sound_kind >= kShapeCount)
      return neutral; // "none" has nothing to shape
   return shape[sound_kind];
}

DrumShape &SynthPatch::shapeRef(int sound_kind) {
   // The popup only ever asks for a sound that can be played, so out of range requests
   // are put on the "tone" slot rather than dropped on the floor.
   if (sound_kind <= 0 || sound_kind >= kShapeCount)
      sound_kind = DRUM_TONE;
   return shape[sound_kind];
}

// One line for the SYNTH pop-up and the log: everything this sound was given, in the
// order the controls ask for it.
std::wstring SynthPatch::describeShape(int sound_kind) const {
   const DrumShape &s = shapeOf(sound_kind);
   const wchar_t *src = (s.source == DS_TONE)   ? L"pitch"
                        : (s.source == DS_NOISE) ? L"noise"
                        : (s.source == DS_BOTH)  ? L"pitch+noise"
                                                 : L"as is";
   wchar_t  buf[256];
   ezSwprintf(buf, 256, L"gain %.2f   source %s   pitch %+.1f   attack %s   release %.2f   "
                          L"pitch env %+.1f   brightness %.2f   length %.2f",
                 s.gain, src, s.pitch,
                 s.attack < 0.0 ? std::wstring(L"as is").c_str()
                                : (std::to_wstring(int(s.attack * 1000.0)) + L" ms").c_str(),
                 s.release, s.pitch_env, s.tone, s.length);
   return buf;
}

void SynthPatch::setSound(int key, DrumKind sound, double key_level) {
   if (key < 0 || key >= 128)
      return;
   if (sound == DRUM_NONE) {
      // "no sound" is an answer of its own: the key keeps a row, and the kit's default
      // cannot talk over it
      silence(key);
      return;
   }
   kind[key]  = uint8_t(sound);
   mute[key]  = 0;
   level[key] = clampRange(key_level, 0.0, 1.0);
}

void SynthPatch::setLevel(int key, double value) {
   if (key < 0 || key >= 128 || !mapped(key))
      return;
   level[key] = clampRange(value, 0.0, 1.0);
}

// The key's own setting is taken away: it plays whatever the kit answers for a key that
// was never given one (silence, when the kit's own default is "none").
void SynthPatch::unmapped(int key) {
   if (key < 0 || key >= 128)
      return;
   kind[key]  = uint8_t(DRUM_NONE);
   mute[key]  = 0;
   level[key] = 0.0;
}

// ... and the other way round: this key plays nothing, whatever the default says.
void SynthPatch::silence(int key) {
   if (key < 0 || key >= 128)
      return;
   kind[key]  = uint8_t(DRUM_NONE);
   mute[key]  = 1;
   level[key] = 0.0;
}

void SynthPatch::setDefaultSound(DrumKind sound) {
   default_kind = uint8_t((sound == DRUM_NONE) ? DRUM_NONE : sound);
}

void SynthPatch::setDefaultLevel(double level_value) {
   default_level = clampRange(level_value, 0.0, 1.0);
}

void SynthPatch::cycleDefaultSound(int steps) {
   int at = synthSoundSlot(defaultSound());
   if (at < 0)
      at = 0;
   at = ((at + steps) % kSynthSoundSlots + kSynthSoundSlots) % kSynthSoundSlots;
   setDefaultSound(synthSoundSlotAt(at));
}

// The whole table emptied at once. The four knobs, the shapes of the sounds and the kit's
// own default are left alone: "clear map" is about which key says something for itself, not
// about how it sounds - that way a kit can be laid out again without re-tuning every sound.
int SynthPatch::clearMap() {
   int left = 0;
   for (int k = 0; k < 128; ++k)
      if (mapped(k)) {
         unmapped(k);
         ++left;
      }
   return left;
}

void SynthPatch::cycleSound(int key, int steps) {
   if (key < 0 || key >= 128)
      return;
   int at = synthSoundSlot(soundOf(key));
   if (at < 0)
      at = 0;
   at = ((at + steps) % kSynthSoundSlots + kSynthSoundSlots) % kSynthSoundSlots;
   setSound(key, synthSoundSlotAt(at), mapped(key) ? levelOf(key) : 0.9);
}

int SynthPatch::firstFreeKey(int prefer) const {
   // Walked up from `prefer` and around the end: a kit that answers most keys with its own
   // default has many keys without a row, and "map a key" should land near the drum seat
   // rather than at C-1.
   if (prefer < 0 || prefer >= 128)
      prefer = 36;
   for (int i = 0; i < 128; ++i) {
      const int k = (prefer + i) % 128;
      if (!mapped(k))
         return k;
   }
   return -1;
}

std::wstring SynthPatch::describeKey(int key) const {
   if (key < 0 || key >= 128)
      return std::wstring();
   if (silenced(key))
      return midiKeyName(key) + L" (silent on its own)";
   wchar_t buf[80];
   ezSwprintf(buf, 80, L" x%.2f", levelOf(key));
   std::wstring tail;
   if (!assigned(key))
      tail = L"   (the kit's default - it has nothing of its own)";
   return midiKeyName(key) + L" = " + wideFromUtf8(synthSoundLabel(soundOf(key))) + buf + tail;
}

std::wstring SynthPatch::describe() const {
   wchar_t buf[128];
   ezSwprintf(buf, 128, L"%d key(s) of their own, the rest play %ls, gain %.0f%%", mappedCount(),
                 wideFromUtf8(synthSoundLabel(defaultSound())).c_str(), gain * 100.0);
   return buf;
}

bool SynthPatch::sameKeysAs(const SynthPatch &o) const {
   for (int k = 0; k < 128; ++k)
      if (kind[k] != o.kind[k] || level[k] != o.level[k] || mute[k] != o.mute[k])
         return false;
   return true;
}

void SynthPatch::clampValues() {
   gain  = clampRange(gain, 0.0, 2.0);
   tune  = clampRange(tune, 0.25, 4.0);
   decay = clampRange(decay, 0.2, 5.0);
   tone  = clampRange(tone, 0.2, 5.0);
   if (default_kind > uint8_t(DRUM_TONE))
      default_kind = uint8_t(DRUM_TONE);
   default_level = clampRange(default_level, 0.0, 1.0);
   for (int k = 0; k < 128; ++k) {
      if (kind[k] > uint8_t(DRUM_TONE))
         kind[k] = uint8_t(DRUM_NONE);
      mute[k] = mute[k] ? 1 : 0;
      if (mute[k] && kind[k] != uint8_t(DRUM_NONE))
         mute[k] = 0; // a sound of its own wins: the row is not a silence
      level[k] = mapped(k) ? clampRange(level[k], 0.0, 1.0) : 0.0;
   }
   for (int s = 0; s < kShapeCount; ++s)
      shape[s].clampValues();
}

DrumKind synthSoundAt(int index) {
   if (index < 0 || index >= kSynthSoundCount)
      return DRUM_NONE;
   return kSounds[index].kind;
}

int synthSoundIndex(DrumKind kind) {
   for (int i = 0; i < kSynthSoundCount; ++i)
      if (kSounds[i].kind == kind)
         return i;
   return -1;
}

const char *synthSoundLabel(DrumKind kind) {
   const int i = synthSoundIndex(kind);
   return i >= 0 ? kSounds[i].label : "none";
}

// "none" holds the first slot, the twelve sounds follow in the order above
DrumKind synthSoundSlotAt(int slot) {
   if (slot <= 0)
      return DRUM_NONE;
   return synthSoundAt(slot - 1);
}

int synthSoundSlot(DrumKind kind) {
   if (kind == DRUM_NONE)
      return 0;
   const int i = synthSoundIndex(kind);
   return (i < 0) ? -1 : i + 1;
}

// The sound one key produces with this patch. A drum keeps its own pitch and only
// takes the kit's tune (so a whole kit can be moved up or down), a tone follows the
// key it is played on.
bool voiceDescWithPatch(const SynthPatch &patch, int key, int vel, VoiceDesc &out) {
   const DrumKind kind = patch.soundOf(key);
   if (key < 0 || key >= 128 || kind == DRUM_NONE)
      return false;
   out      = voiceDescForKey(key, vel);
   out.kind = kind;
   if (kind == DRUM_TONE)
      out.freq = 440.0 * std::pow(2.0, double(key - 69) / 12.0);
   out.freq *= clampRange(patch.tune, 0.25, 4.0);
   if (out.freq < 20.0)
      out.freq = 20.0;
   out.vel = std::max(1, std::min(127, vel));
   return true;
}


std::wstring synthPatchText(const std::wstring &name, const SynthPatch &patch) {
   std::wstring out = L"# EZ-MIDIViewer - the built-in synth\n";
   out += L"name=" + sanitizePresetName(name, L"kit") + L"\n";
   // 2 = this file spells the kit's own answer for a key that was never given one (the
   // `default=` line below). A file of the first kits (no `format=` line) names every key
   // it wants to sound, and everything else stays silent - which is still what it means.
   out += L"format=2\n";
   wchar_t buf[64];
   ezSwprintf(buf, 64, L"gain=%.2f\ntune=%.2f\ndecay=%.2f\ntone=%.2f\n", patch.gain, patch.tune,
                 patch.decay, patch.tone);
   out += buf;
   // what a key with nothing of its own plays. "none" leaves those keys silent, which is
   // how a kit that only names its drums is written down.
   ezSwprintf(buf, 64, L"default=%ls %.2f\n", wideFromUtf8(synthSoundLabel(patch.defaultSound())).c_str(),
                 patch.defaultLevel());
   out += buf;
   out += L"# one key per line: <key or name>=<sound> <level>\n";
   out += L"# a key that is not listed plays the default above; =none silences it\n";
   for (int k = 0; k < 128; ++k) {
      if (!patch.mapped(k))
         continue;
      out += midiKeyName(k) + L"=" + wideFromUtf8(synthSoundLabel(patch.soundOf(k)));
      ezSwprintf(buf, 64, L" %.2f", patch.levelOf(k));
      out += buf;
      out += L"\n";
   }
   // The shape of every sound that was given one. A sound nobody touched keeps what this
   // build plays by default, so it gets no line at all.
   out += L"# the shape of a sound: shape <sound>= gain .. src tone|noise|both|as_is ..\n";
   for (int s = 1; s <= DRUM_TONE; ++s) {
      const DrumShape &sh = patch.shapeOf(s);
      if (sh.untouched())
         continue;
      const std::wstring src = (sh.source == DS_TONE)    ? L"tone"
                               : (sh.source == DS_NOISE) ? L"noise"
                               : (sh.source == DS_BOTH)  ? L"both"
                                                         : L"as_is";
      const std::wstring att = sh.attack < 0.0 ? std::wstring(L"as_is")
                                               : std::to_wstring(sh.attack);
      wchar_t  sbuf[256];
      ezSwprintf(sbuf, 256,
                    L"shape %s= gain %.2f src %s pitch %.1f attack %s release %.2f penv %.1f "
                    L"tone %.2f len %.2f\n",
                    wideFromUtf8(synthSoundLabel(DrumKind(s))).c_str(), sh.gain, src.c_str(), sh.pitch,
                    att.c_str(), sh.release, sh.pitch_env, sh.tone, sh.length);
      out += sbuf;
   }
   return out;
}

bool parseSynthPatchText(const std::wstring &text, SynthPatch &patch, std::wstring &name) {
   SynthPatch out  = SynthPatch::silent();
   bool       seen = false;
   name.clear();
   size_t     start = 0;
   while (start <= text.size()) {
      const size_t nl   = text.find(L'\n', start);
      std::wstring line = text.substr(start, nl == std::wstring::npos ? std::wstring::npos : nl - start);
      while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t'))
         line.pop_back();
      if (!line.empty() && line.front() == L'\uFEFF')
         line.erase(line.begin());
      if (!line.empty() && line.front() != L'#') {
         const size_t eq = line.find(L'=');
         if (eq != std::wstring::npos) {
            std::wstring key = line.substr(0, eq), rest = line.substr(eq + 1);
            while (!key.empty() && key.back() == L' ')
               key.pop_back();
            // the value is a sound name plus an optional level; the name itself may
            // hold a space ("hat closed"), so the level is read from the end
            double       lvl   = 0.9;
            std::wstring sound = rest;
            const size_t sp    = sound.find_last_of(L" \t");
            if (sp != std::wstring::npos) {
               double v = 0.0;
               if (swscanf(sound.substr(sp + 1).c_str(), L"%lf", &v) == 1) {
                  lvl   = v;
                  sound = sound.substr(0, sp);
               }
            }
            while (!sound.empty() && (sound.back() == L' ' || sound.back() == L'\t'))
               sound.pop_back();
            while (!sound.empty() && (sound.front() == L' ' || sound.front() == L'\t'))
               sound.erase(sound.begin());
            for (auto &ch : sound)
               ch = wchar_t(std::towlower(ch));

            if (key == L"name") {
               name = rest;
               seen = true;
            } else if (key == L"default" || key == L"default_sound") {
               // "default=tone 0.90": what a key plays when the table says nothing about
               // it. "none" is an answer too - that is how a kit names only its drums.
               DrumKind kind = DRUM_NONE;
               for (int i = 0; i < kSynthSoundCount; ++i) {
                  std::wstring lab = wideFromUtf8(kSounds[i].label);
                  for (auto &ch : lab)
                     ch = wchar_t(std::towlower(ch));
                  if (lab == sound) {
                     kind = kSounds[i].kind;
                     break;
                  }
               }
               out.setDefaultSound(kind);
               out.setDefaultLevel(lvl);
               seen = true;
            } else if (key == L"gain" || key == L"tune" || key == L"decay" || key == L"tone") {
               double v = 0.0;
               if (swscanf(rest.c_str(), L"%lf", &v) == 1) {
                  if (key == L"gain")
                     out.gain = v;
                  else if (key == L"tune")
                     out.tune = v;
                  else if (key == L"decay")
                     out.decay = v;
                  else
                     out.tone = v;
                  seen = true;
               }
            } else if (key.size() > 6 && key.compare(0, 6, L"shape ") == 0) {
               // "shape kick= gain 1.20 src both pitch 3.0 attack 0.005 release 1.40
               //  penv 12.0 tone 1.20 len 0.80": pairs of word and value, so a kit file
               // stays readable and hand editable
               std::wstring which = key.substr(6);
               for (auto &ch : which)
                  ch = wchar_t(std::towlower(ch));
               int kind = -1;
               for (int i = 0; i < kSynthSoundCount; ++i) {
                  std::wstring lab = wideFromUtf8(kSounds[i].label);
                  for (auto &ch : lab)
                     ch = wchar_t(std::towlower(ch));
                  if (lab == which) {
                     kind = int(kSounds[i].kind);
                     break;
                  }
               }
               if (kind >= 0) {
                  DrumShape &sh = out.shapeRef(kind);
                  size_t     at = 0;
                  while (at < rest.size()) {
                     while (at < rest.size() && (rest[at] == L' ' || rest[at] == L'\t'))
                        ++at;
                     size_t b = at;
                     while (at < rest.size() && rest[at] != L' ' && rest[at] != L'\t')
                        ++at;
                     const std::wstring p = rest.substr(b, at - b);
                     while (at < rest.size() && (rest[at] == L' ' || rest[at] == L'\t'))
                        ++at;
                     b = at;
                     while (at < rest.size() && rest[at] != L' ' && rest[at] != L'\t')
                        ++at;
                     const std::wstring v = rest.substr(b, at - b);
                     if (p.empty())
                        break;
                     double     d    = 0.0;
                     const bool num  = swscanf(v.c_str(), L"%lf", &d) == 1;
                     if (p == L"gain" && num)
                        sh.gain = d;
                     else if (p == L"src")
                        sh.source = (v == L"tone")   ? DS_TONE
                                    : (v == L"noise") ? DS_NOISE
                                    : (v == L"both")  ? DS_BOTH
                                                     : DS_DEFAULT;
                     else if (p == L"pitch" && num)
                        sh.pitch = d;
                     else if (p == L"attack")
                        sh.attack = num ? d : -1.0;
                     else if (p == L"release" && num)
                        sh.release = d;
                     else if (p == L"penv" && num)
                        sh.pitch_env = d;
                     else if (p == L"tone" && num)
                        sh.tone = d;
                     else if (p == L"len" && num)
                        sh.length = d;
                  }
                  seen = true;
               }
            } else {
               const int k = parseMidiKey(key);
               if (k >= 0) {
                  DrumKind kind = DRUM_NONE;
                  if (sound == L"none" || sound.empty())
                     kind = DRUM_NONE;
                  else {
                     for (int i = 0; i < kSynthSoundCount; ++i) {
                        std::wstring lab = wideFromUtf8(kSounds[i].label);
                        for (auto &ch : lab)
                           ch = wchar_t(std::towlower(ch));
                        if (lab == sound) {
                           kind = kSounds[i].kind;
                           break;
                        }
                     }
                  }
                  if (kind != DRUM_NONE) {
                     out.setSound(k, kind, lvl);
                     seen = true;
                  } else if (sound == L"none") {
                     out.silence(k); // an explicit silence of its own, against the default
                     seen = true;
                  }
               }
            }
         }
      }
      if (nl == std::wstring::npos)
         break;
      start = nl + 1;
   }
   if (!seen)
      return false;
   out.clampValues();
   patch = out;
   return true;
}


std::wstring synthPresetDir() {
   // %EZMV_SYNTH% wins (the tests use it), then the folder of the settings ini, then
   // %APPDATA%\EZ-MIDIViewer\synths
   const std::wstring over = envValue({kEnvSynth});
   if (!over.empty())
      return over;
   const std::wstring ini = envValue({kEnvSettings});
   if (!ini.empty()) {
      const size_t sep = ini.find_last_of(L"\\/");
      if (sep != std::wstring::npos)
         return ini.substr(0, sep) + L"\\synths";
   }
   const std::wstring base = settingsDataFolder();
   if (!base.empty())
      return base + L"\\synths";
   return std::wstring(L".\\") + kDataFolderName + L"\\synths";
}

bool saveSynthPresetTo(const std::wstring &dir, const std::wstring &name, const SynthPatch &patch,
                       std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"the kit needs a name";
      return false;
   }
   const size_t sep = file.find_last_of(L"\\/");
   if (sep != std::wstring::npos) {
      const std::wstring folder = file.substr(0, sep);
      const DWORD        err    = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
      if (err != ERROR_SUCCESS && err != ERROR_ALREADY_EXISTS) {
         if (error)
            *error = presetWhy(L"the kit folder could not be created", folder);
         return false;
      }
   }
   const std::string    utf8{utf8FromWide(synthPatchText(name, patch))};
   std::vector<uint8_t> bytes{0xEF, 0xBB, 0xBF};
   bytes.insert(bytes.end(), utf8.begin(), utf8.end());
   if (!writeFileBytes(file, bytes.data(), bytes.size())) {
      if (error)
         *error = presetWhy(L"the kit could not be written", file);
      return false;
   }
   return true;
}

// Does a kit file by that name exist? (Same reason as themePresetExists: the settings
// ini names a kit, and a name without a file must not leave the plug-in silent.)
bool synthPresetExists(const std::wstring &dir, const std::wstring &name) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty())
      return false;
   const DWORD attr = GetFileAttributesW(file.c_str());
   return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool loadSynthPresetFrom(const std::wstring &dir, const std::wstring &name, SynthPatch &patch,
                         std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"that kit has no name";
      return false;
   }
   std::vector<uint8_t> bytes;
   if (!readFileBytes(file, bytes)) {
      if (error)
         *error = presetWhy(L"the kit could not be read", file);
      return false;
   }
   std::wstring text = wideFromUtf8(std::string(bytes.begin(), bytes.end()));
   if (!text.empty() && text.front() == L'\uFEFF')
      text.erase(text.begin());
   std::wstring read_name;
   if (!parseSynthPatchText(text, patch, read_name)) {
      if (error)
         *error = presetWhy(L"the kit file holds no key", file);
      return false;
   }
   patch.clampValues();
   return true;
}

bool deleteSynthPresetIn(const std::wstring &dir, const std::wstring &name, std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"that kit has no name";
      return false;
   }
   // A file that was just read or written can still be held for a moment by the
   // indexer or by the reader, so the removal is tried a few times before it is
   // reported - the same patience the clipboard code uses.
   for (int tryn = 0; tryn < 20; ++tryn) {
      if (DeleteFileW(file.c_str()) != FALSE)
         return true;
      const DWORD why = GetLastError();
      if (why != ERROR_SHARING_VIOLATION && why != ERROR_LOCK_VIOLATION) {
         if (error)
            *error = presetWhy(L"the kit could not be removed", file);
         return false;
      }
      Sleep(25);
   }
   if (error)
      *error = presetWhy(L"the kit is held by another window", file);
   return false;
}

std::vector<std::wstring> listSynthPresetsIn(const std::wstring &dir) {
   std::vector<std::wstring> out;
   if (dir.empty())
      return out;
   std::wstring d = dir;
   while (!d.empty() && (d.back() == L'\\' || d.back() == L'/'))
      d.pop_back();
   WIN32_FIND_DATAW fd{};
   const std::wstring mask = d + L"\\*.tmsynth";
   const HANDLE       h    = FindFirstFileW(mask.c_str(), &fd);
   if (h == INVALID_HANDLE_VALUE)
      return out;
   do {
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
         continue;
      std::wstring n = fd.cFileName;
      const size_t dot = n.find_last_of(L'.');
      if (dot != std::wstring::npos)
         n.erase(dot);
      out.push_back(n);
   } while (FindNextFileW(h, &fd));
   FindClose(h);
   std::sort(out.begin(), out.end());
   return out;
}

// "Standard" is written once so the kit this build plays can be pulled back after an
// edit, exactly like a saved kit of one's own.
bool ensureStandardSynthPreset(std::wstring *error) {
   const std::wstring dir  = synthPresetDir();
   const std::wstring file = presetPathIn(dir, L"Standard");
   if (file.empty()) {
      if (error)
         *error = L"the kit folder is not known";
      return false;
   }
   if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
      return saveSynthPresetTo(dir, L"Standard", SynthPatch::standard(), error);

   // A "Standard" of a build before 0.15.2 names every one of the 128 keys, because there
   // was no default answer to fall back on. When that file is still the untouched standard
   // kit, it is rewritten in the new spelling - the drum keys as rows, the tone keys left
   // to the kit's own `default=tone`, so the pop-up shows the same sound in a tenth of the
   // rows and the default can be changed. A kit somebody edited is left exactly as it is.
   std::vector<uint8_t> bytes;
   if (!readFileBytes(file, bytes))
      return true;
   std::wstring text = wideFromUtf8(std::string(bytes.begin(), bytes.end()));
   if (!text.empty() && text.front() == L'\uFEFF')
      text.erase(text.begin());
   if (text.find(L"format=") != std::wstring::npos)
      return true; // written by this build already

   SynthPatch   stored;
   std::wstring stored_name;
   if (!parseSynthPatchText(text, stored, stored_name))
      return true; // not something this tool can read: keep the file

   SynthPatch untouched_old = SynthPatch::silent(); // no default: every key had to be named
   for (int k = 0; k < 128; ++k) {
      untouched_old.kind[k]  = uint8_t(drumKindFor(k));
      untouched_old.level[k] = 0.9;
   }
   const bool same_kit = stored.sameKeysAs(untouched_old) && stored.defaultSound() == DRUM_NONE
                         && stored.gain == 1.0 && stored.tune == 1.0 && stored.decay == 1.0
                         && stored.tone == 1.0;
   if (!same_kit)
      return true;
   return saveSynthPresetTo(dir, L"Standard", SynthPatch::standard(), error);
}

} // namespace tmv

