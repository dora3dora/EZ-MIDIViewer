// The note map: a plug-in wide "that key plays this key" table. It is applied to
// everything the plug-in plays or writes out - the preview, the note output that
// goes to the host and the merged MIDI file - so a library whose material is
// written for one pad can be played on another one without editing the files.
//
// A rule is a plain key pair (0..127) with an on/off switch. Only the first
// enabled rule that matches a key is used, and an unmapped key stays as it is.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/midi.h"

namespace tmv {

struct NoteMapRule {
   int  from    = 60; // the key as it is written in the source file
   int  to      = 60; // the key that has to sound instead
   bool enabled = true;
};

struct NoteMap {
   std::vector<NoteMapRule> rules;

   void clear();

   // adds (or replaces) the rule for `from`; returns its index, -1 when refused
   int  addRule(int from, int to);
   bool removeRule(size_t index);
   bool setEnabled(size_t index, bool on);
   bool toggleEnabled(size_t index);
   // moves the target of one rule by semitones (clamped to the MIDI range)
   bool shiftTarget(size_t index, int semitones);
   bool shiftSource(size_t index, int semitones);

   int  count() const { return int(rules.size()); }
   int  enabledCount() const;
   bool active() const { return enabledCount() > 0; }
   bool empty() const { return rules.empty(); }
   bool usesSourceKey(int key) const;

   // A new rule has to start from a key that is not used yet (one rule per source
   // key), so `+ rule` pressed three times gives three rules and not one rule
   // moved around. `prefer` is the lowest key of the pattern on screen.
   int firstFreeSourceKey(int prefer) const;
   // a target that differs from `from` and has not been used by another rule
   int suggestedTarget(int from) const;

   // re-keys one rule from the keyboard (direct input). Refused when the two keys
   // would be the same, or when another rule already maps the new source key.
   bool setRuleKeys(size_t index, int from, int to);

   // the key a played note ends up on
   int remap(int key) const;
   // rewrites the keys of a MidiData in place (the tick order is untouched)
   void apply(MidiData &m) const;

   // "C2->D2, F#1->G1 (+3)" for the read-out, empty when there is nothing to show
   std::wstring describe(int max_rules = 3) const;
};

// "C4", "F#2", "A0", ... (our naming puts middle C at 60 = C4 and MIDI 21 at A0,
// the way REAPER and most drum machines name the pads)
std::wstring midiKeyName(int key);

// The other way round, for typing a key in: "36", "C4", "c4", "F#2", "Gb3",
// "A#0", "C-1" ... Returns -1 when the text is not a key. Flats (`b`) and sharps
// (`#` or `s`) are both accepted, and a plain number always works.
int parseMidiKey(const std::wstring &text);

// ------------------------------------------------------------------- presets
// A note map is a handful of key pairs, so a preset is a plain text file that a
// human can read and edit by hand:
//
//   # EZ-MIDIViewer - note map
//   name=SD3 pads
//   C2 -> D2 on
//   49 -> 51 off
//
// One file per preset (`<name>.tmmap`) inside one folder, so the same map can be
// pulled up in another project or shared between machines.
std::wstring noteMapPresetText(const std::wstring &name, const NoteMap &map);
bool         parseNoteMapPresetText(const std::wstring &text, NoteMap &map, std::wstring &name);

// where the presets live: %EZMV_PRESETS% when set (the tests use that), otherwise
// the folder of the settings ini + "\note_maps", otherwise %APPDATA%\EZ-MIDIViewer\note_maps
std::wstring noteMapPresetDir();

// a name that can be used as a file name (no \ / : * ? " < > | , no trailing dots)
std::wstring sanitizeMapPresetName(const std::wstring &name);

bool saveNoteMapPresetTo(const std::wstring &dir, const std::wstring &name, const NoteMap &map,
                         std::wstring *error = nullptr);
bool loadNoteMapPresetFrom(const std::wstring &dir, const std::wstring &name, NoteMap &map,
                           std::wstring *error = nullptr);
bool deleteNoteMapPresetIn(const std::wstring &dir, const std::wstring &name,
                           std::wstring *error = nullptr);
// the preset names in `dir`, sorted; empty when the folder does not exist yet
std::vector<std::wstring> listNoteMapPresetsIn(const std::wstring &dir);

// ------------------------------------------------------------ the factory presets
// A note map that ships with the plug-in. Its text lives in the source (core/notemap.cpp),
// so the .clap carries it on its own - no file has to travel next to it on either desk - and
// the first start writes it out into the preset folder. There it is an ordinary preset file
// again: it can be looked at, edited, copied or removed like one of one's own.
constexpr int kFactoryNoteMapCount = 1;
inline constexpr const wchar_t *kFactoryNoteMapNames[kFactoryNoteMapCount] = {L"Toontrack_to_GM"};

// the file name of factory preset `index` (empty when there is no such preset)
std::wstring factoryNoteMapName(int index);
// the text it is written from, in the shape parseNoteMapPresetText() reads
const wchar_t *factoryNoteMapText(int index);
// writes <dir>\<name>.tmmap for every factory preset the folder does not hold yet. A file
// that is already there is left exactly as it is - the person may have changed it.
bool ensureFactoryNoteMapPresets(const std::wstring &dir, std::wstring *error = nullptr);

} // namespace tmv
