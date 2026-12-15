// The built-in sound source, as data: which MIDI note plays which sound, how loud
// that note is on its own, and how the whole kit is shaped (output gain, pitch,
// length, brightness). Everything the SYNTH pop-up shows is in here, and the whole
// thing travels with the project and can be kept as a named preset:
//
//   <name>.tmsynth          one patch per file, in synthPresetDir()
//     name=My kit
//     format=2              2 = the file carries a `default=` line (0.15.2). A file of an
//                           older build names every key it wants to hear and leaves the
//                           rest silent, and it is still read that way.
//     gain=0.80  tune=1.00  decay=1.00  tone=1.00
//     default=tone 0.90     what a key plays when the table says nothing about it
//                           ("none" leaves those keys silent)
//     C2=kick 0.90          <key>=<sound> <level>
//     38=snare 0.85         a key may also be written as a plain number
//     40=none               "none" leaves that one key silent, default or not
//
// "Standard" is the kit this build plays when nothing else was asked for; it is
// written into the preset folder on the first run so it can be pulled back.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "audio/synth.h"

namespace tmv {

constexpr int kSynthSoundCount = 12; // DRUM_KICK .. DRUM_TONE (the selectable sounds)

// SynthPatch itself lives next to DrumKind (audio/synth.h): what a key is mapped to
// is a DrumKind, so the two belong together and the synth can hold a copy of a patch
// without another include. What is here is the file form of a patch and the preset
// folder around it.

// the sound one key produces with this patch (pitch and pan included). Returns false
// when that key is silent.
bool voiceDescWithPatch(const SynthPatch &patch, int key, int vel, VoiceDesc &out);

// ------------------------------------------------------------------- presets
std::wstring synthPatchText(const std::wstring &name, const SynthPatch &patch);
bool         parseSynthPatchText(const std::wstring &text, SynthPatch &patch, std::wstring &name);

// where the patches live: %EZMV_SYNTH% when set (the tests use that), otherwise the
// folder of the settings ini + "\synths", otherwise %APPDATA%\EZ-MIDIViewer\synths
std::wstring synthPresetDir();
bool saveSynthPresetTo(const std::wstring &dir, const std::wstring &name, const SynthPatch &patch,
                       std::wstring *error = nullptr);
// is there a kit file by that name?
bool synthPresetExists(const std::wstring &dir, const std::wstring &name);
bool loadSynthPresetFrom(const std::wstring &dir, const std::wstring &name, SynthPatch &patch,
                         std::wstring *error = nullptr);
bool deleteSynthPresetIn(const std::wstring &dir, const std::wstring &name, std::wstring *error = nullptr);
std::vector<std::wstring> listSynthPresetsIn(const std::wstring &dir);

// writes <dir>\Standard.tmsynth when it is not there yet
bool ensureStandardSynthPreset(std::wstring *error = nullptr);

// the sound names the pop-up and the file use, in the order the - / + walk through
DrumKind synthSoundAt(int index);
int      synthSoundIndex(DrumKind kind);
const char *synthSoundLabel(DrumKind kind); // "kick", "hat closed", "tone" ...

// The row a key walks through when its sound is stepped: "none" (silent of its own) comes
// first, then the twelve sounds - so a key can be silenced without leaving the table, and
// the table's default answer is one step away in the other direction (0.15.2).
constexpr int kSynthSoundSlots = kSynthSoundCount + 1;
DrumKind synthSoundSlotAt(int slot); // 0 = "none", 1..kSynthSoundCount = the sounds
int      synthSoundSlot(DrumKind kind); // -1 when that is not a sound of this kit

} // namespace tmv
