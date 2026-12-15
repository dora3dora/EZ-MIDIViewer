#include "core/notemap.h"

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "port/port.h" // Win32 file / shell calls, or their macOS stand-in

#include "core/midi.h"
#include "core/model.h"
#include "core/naming.h"  // the name, the folders, envValue
#include "core/settings.h" // settingsDataFolder

namespace tmv {
namespace {

const wchar_t *const kNoteNames[12] = {L"C",  L"C#", L"D",  L"D#", L"E",  L"F",
                                       L"F#", L"G",  L"G#", L"A",  L"A#", L"B"};

int clampKey(int key) {
   return std::max(0, std::min(127, key));
}

} // namespace

std::wstring midiKeyName(int key) {
   const int k = clampKey(key);
   wchar_t   buf[24];
   ezSwprintf(buf, 24, L"%s%d", kNoteNames[k % 12], k / 12 - 1);
   return buf;
}

// ------------------------------------------------------------------ rules
void NoteMap::clear() { rules.clear(); }

bool NoteMap::usesSourceKey(int key) const {
   for (const NoteMapRule &r : rules)
      if (r.from == key)
         return true;
   return false;
}

int NoteMap::firstFreeSourceKey(int prefer) const {
   const int start = clampKey(prefer);
   for (int k = start; k <= 127; ++k)
      if (!usesSourceKey(k))
         return k;
   for (int k = 0; k < start; ++k)
      if (!usesSourceKey(k))
         return k;
   return -1; // every key is mapped already
}

int NoteMap::suggestedTarget(int from) const {
   const int f = clampKey(from);
   auto used_as_target = [&](int k) {
      for (const NoteMapRule &r : rules)
         if (r.to == k)
            return true;
      return false;
   };
   // step up first (the usual "this pad one key over"), then down
   for (int step = 1; step <= 127; ++step) {
      const int up = f + step;
      if (up <= 127 && !used_as_target(up))
         return up;
      const int dn = f - step;
      if (dn >= 0 && !used_as_target(dn))
         return dn;
   }
   // everything is a target somewhere: the first key that is not the source
   for (int k = f + 1; k <= 127; ++k)
      if (k != f)
         return k;
   for (int k = f - 1; k >= 0; --k)
      if (k != f)
         return k;
   return -1;
}

bool NoteMap::setRuleKeys(size_t index, int from, int to) {
   if (index >= rules.size())
      return false;
   if (from < 0 || from > 127 || to < 0 || to > 127)
      return false;
   if (from == to)
      return false; // not a mapping
   for (size_t i = 0; i < rules.size(); ++i)
      if (i != index && rules[i].from == from)
         return false; // another rule already maps that key
   rules[index].from    = from;
   rules[index].to      = to;
   rules[index].enabled = true;
   return true;
}

int NoteMap::addRule(int from, int to) {
   const int f = clampKey(from);
   const int t = clampKey(to);
   if (f == t)
      return -1; // mapping a key onto itself is not a mapping

   for (size_t i = 0; i < rules.size(); ++i) {
      if (rules[i].from == f) { // one rule per source key: replace it
         rules[i].to      = t;
         rules[i].enabled = true;
         return int(i);
      }
   }
   rules.push_back(NoteMapRule{f, t, true});
   return int(rules.size() - 1);
}

bool NoteMap::removeRule(size_t index) {
   if (index >= rules.size())
      return false;
   rules.erase(rules.begin() + long(index));
   return true;
}

bool NoteMap::setEnabled(size_t index, bool on) {
   if (index >= rules.size())
      return false;
   rules[index].enabled = on;
   return true;
}

bool NoteMap::toggleEnabled(size_t index) {
   if (index >= rules.size())
      return false;
   rules[index].enabled = !rules[index].enabled;
   return true;
}

bool NoteMap::shiftTarget(size_t index, int semitones) {
   if (index >= rules.size())
      return false;
   rules[index].to = clampKey(rules[index].to + semitones);
   return true;
}

bool NoteMap::shiftSource(size_t index, int semitones) {
   if (index >= rules.size())
      return false;
   rules[index].from = clampKey(rules[index].from + semitones);
   return true;
}

int NoteMap::enabledCount() const {
   int n = 0;
   for (const NoteMapRule &r : rules)
      if (r.enabled)
         ++n;
   return n;
}

// ------------------------------------------------------------------ mapping
int NoteMap::remap(int key) const {
   const int k = clampKey(key);
   for (const NoteMapRule &r : rules)
      if (r.enabled && r.from == k)
         return r.to;
   return k;
}

void NoteMap::apply(MidiData &m) const {
   if (!active())
      return;
   for (Note &n : m.notes)
      n.key = remap(n.key);
   // the ticks did not move, but two notes may now share a key: keep the order
   m.sortNotes();
}

std::wstring NoteMap::describe(int max_rules) const {
   std::wstring out;
   int          shown = 0;
   for (const NoteMapRule &r : rules) {
      if (!r.enabled)
         continue;
      if (shown >= max_rules) {
         const int rest = enabledCount() - shown;
         if (rest > 0)
            out += L" (+" + std::to_wstring(rest) + L")";
         break;
      }
      if (shown > 0)
         out += L", ";
      out += midiKeyName(r.from);
      out += L"->";
      out += midiKeyName(r.to);
      ++shown;
   }
   return out;
}

// ------------------------------------------------------------------ typed keys
// "36", "C4", "c4", "F#2", "Gb3", "A#0", "C-1" -> a key number, -1 when the text
// is not a key. The octave is the one midiKeyName prints (C4 = 60, A0 = 21).
int parseMidiKey(const std::wstring &raw) {
   std::wstring t;
   for (const wchar_t c : raw)
      if (c != L' ' && c != L'\t' && c != L'_' && c != L';')
         t.push_back(c);
   if (t.empty())
      return -1;

   bool digits_only = true;
   for (const wchar_t c : t)
      if (c < L'0' || c > L'9')
         digits_only = false;
   if (digits_only) {
      const long v = std::wcstol(t.c_str(), nullptr, 10);
      return (v >= 0 && v <= 127) ? int(v) : -1;
   }

   const wchar_t letter = (t[0] >= L'a' && t[0] <= L'z') ? wchar_t(t[0] - 32) : t[0];
   static const wchar_t kLetters[7] = {L'C', L'D', L'E', L'F', L'G', L'A', L'B'};
   static const int     kPitch[7]   = {0, 2, 4, 5, 7, 9, 11};
   int                  pc          = -1;
   for (int i = 0; i < 7; ++i)
      if (kLetters[i] == letter)
         pc = kPitch[i];
   if (pc < 0)
      return -1;

   size_t i = 1;
   while (i < t.size()) {
      const wchar_t c = t[i];
      if (c == L'#' || c == L's' || c == L'S') {
         pc += 1;
         ++i;
      } else if (c == L'b' || c == L'f') { // flat (the German `f` too)
         pc -= 1;
         ++i;
      } else if (c == L'x') { // double sharp
         pc += 2;
         ++i;
      } else {
         break; // the rest has to be the octave
      }
   }
   if (i >= t.size())
      return -1; // a name without an octave would only be a guess

   const bool negative = t[i] == L'-';
   if (negative || t[i] == L'+')
      ++i;
   if (i >= t.size())
      return -1;

   long octave = 0;
   for (; i < t.size(); ++i) {
      if (t[i] < L'0' || t[i] > L'9')
         return -1;
      octave = octave * 10 + long(t[i] - L'0');
   }
   if (negative)
      octave = -octave;

   const long key = (octave + 1) * 12 + long(pc);
   return (key >= 0 && key <= 127) ? int(key) : -1;
}

// ------------------------------------------------------------------ presets
namespace {

std::wstring trimWs(const std::wstring &s) {
   size_t a = 0, b = s.size();
   while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n'))
      ++a;
   while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n'))
      --b;
   return s.substr(a, b - a);
}

std::wstring lowerWs(std::wstring s) {
   for (auto &c : s)
      c = wchar_t(towlower(c));
   return s;
}

// the state word at the end of a rule line ("on", "off", "= on"); -1 when the
// line carries none, 0 = off, 1 = on. `right` keeps only the key part.
int stateWord(std::wstring &right) {
   size_t      cut = std::wstring::npos;
   const size_t eq = right.find(L'=');
   if (eq != std::wstring::npos)
      cut = eq;
   else
      cut = right.find_last_of(L" \t");
   if (cut == std::wstring::npos)
      return -1;

   const std::wstring tail = lowerWs(trimWs(right.substr(cut + 1)));
   const std::wstring head = trimWs(right.substr(0, cut));
   if (tail == L"on" || tail == L"yes" || tail == L"1" || tail == L"true") {
      right = head;
      return 1;
   }
   if (tail == L"off" || tail == L"no" || tail == L"0" || tail == L"false") {
      right = head;
      return 0;
   }
   return -1; // not a state word: leave the line as it was
}

} // namespace

std::wstring noteMapPresetText(const std::wstring &name, const NoteMap &map) {
   std::wstring t;
   t += L"# EZ-MIDIViewer - note map preset\r\n";
   t += L"# one rule per line: <source> -> <target> on|off\r\n";
   t += L"# a key is written as a number (36) or as a name (C4, F#2, Bb1)\r\n";
   t += L"name=" + name + L"\r\n";
   for (const NoteMapRule &r : map.rules)
      t += midiKeyName(r.from) + L" -> " + midiKeyName(r.to) + (r.enabled ? L" on" : L" off") + L"\r\n";
   return t;
}

bool parseNoteMapPresetText(const std::wstring &text, NoteMap &map, std::wstring &name) {
   NoteMap      fresh;
   std::wstring named;
   bool         header = false, any_rule = false;

   size_t at = 0;
   while (at < text.size()) {
      const size_t nl       = text.find(L'\n', at);
      const size_t line_end = (nl == std::wstring::npos) ? text.size() : nl;
      const std::wstring line = trimWs(text.substr(at, line_end - at));
      at                      = (nl == std::wstring::npos) ? text.size() : nl + 1;

      if (line.empty())
         continue;
      if (line[0] == L'#' || line[0] == L';') {
         if (lowerWs(line).find(L"note map preset") != std::wstring::npos)
            header = true;
         continue;
      }
      if (lowerWs(line).compare(0, 5, L"name=") == 0) {
         named  = trimWs(line.substr(5));
         header = true;
         continue;
      }

      size_t arrow = line.find(L"->");
      size_t alen  = 2;
      if (arrow == std::wstring::npos) {
         arrow = line.find(L"\u2192"); // the arrow glyph, if a human typed it
         alen  = 1;
      }
      if (arrow == std::wstring::npos) {
         arrow = line.find(L'=');
         alen  = 1;
      }
      if (arrow == std::wstring::npos)
         continue; // not a rule line

      std::wstring left  = trimWs(line.substr(0, arrow));
      std::wstring right = trimWs(line.substr(arrow + alen));
      const int    state = stateWord(right);

      const int f = parseMidiKey(left);
      const int t = parseMidiKey(right);
      if (f < 0 || t < 0 || f == t)
         continue;
      const int index = fresh.addRule(f, t);
      if (index < 0)
         continue;
      fresh.rules[size_t(index)].enabled = (state != 0);
      any_rule                           = true;
   }

   if (!any_rule && !header)
      return false; // not one of our files
   map  = fresh;
   name = named;
   return true;
}

std::wstring sanitizeMapPresetName(const std::wstring &name) {
   static const wchar_t kBad[] = L"\\/:*?\"<>|";
   std::wstring         out;
   bool                 space = false;
   for (const wchar_t c : name) {
      if (c < 32 || wcschr(kBad, c) != nullptr) // the characters a file name cannot hold
         continue;
      if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r') {
         if (!out.empty())
            space = true; // a run of them becomes exactly one space, later
         continue;
      }
      if (space) {
         out.push_back(L' '); // a name may hold spaces: "SD3 snare", not "SD3-snare"
         space = false;
      }
      if (out.size() < 64)
         out.push_back(c);
   }
   while (!out.empty() && (out.back() == L' ' || out.back() == L'-' || out.back() == L'.'))
      out.pop_back();
   return out.empty() ? std::wstring(L"map") : out;
}

std::wstring noteMapPresetDir() {
   // %EZMV_PRESETS% wins (that is what the tests use), then the folder the settings ini
   // lives in, then %APPDATA%\EZ-MIDIViewer\note_maps.
   const std::wstring over = envValue({kEnvPresets});
   if (!over.empty())
      return over;
   const std::wstring ini = envValue({kEnvSettings});
   if (!ini.empty()) {
      const size_t sep = ini.find_last_of(L"\\/");
      if (sep != std::wstring::npos)
         return ini.substr(0, sep) + L"\\note_maps";
   }
   const std::wstring base = settingsDataFolder();
   if (!base.empty())
      return base + L"\\note_maps";
   return std::wstring(L".\\") + kDataFolderName + L"\\note_maps";
}

namespace {

std::wstring presetPathIn(const std::wstring &dir, const std::wstring &name) {
   const std::wstring clean = sanitizeMapPresetName(name);
   if (dir.empty() || clean.empty())
      return std::wstring();
   std::wstring d = dir;
   while (!d.empty() && (d.back() == L'\\' || d.back() == L'/'))
      d.pop_back();
   return d + L"\\" + clean + L".tmmap";
}

std::wstring presetWhy(const wchar_t *why, const std::wstring &file) {
   std::wstring out = why;
   out += L": ";
   out += file;
   return out;
}

} // namespace

bool saveNoteMapPresetTo(const std::wstring &dir, const std::wstring &name, const NoteMap &map,
                         std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"the preset needs a name";
      return false;
   }

   const size_t sep = file.find_last_of(L"\\/");
   if (sep != std::wstring::npos) {
      const std::wstring folder = file.substr(0, sep);
      const DWORD        err    = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
      if (err != ERROR_SUCCESS && err != ERROR_ALREADY_EXISTS) {
         if (error)
            *error = presetWhy(L"the preset folder could not be created", folder);
         return false;
      }
   }

   // utf-8 with a BOM, the same shape as the settings ini: a preset name written
   // in Japanese has to survive being opened in Notepad
   const std::string  utf8  = utf8FromWide(noteMapPresetText(sanitizeMapPresetName(name), map));
   std::vector<uint8_t> bytes;
   bytes.push_back(0xEF);
   bytes.push_back(0xBB);
   bytes.push_back(0xBF);
   bytes.insert(bytes.end(), utf8.begin(), utf8.end());

   if (!writeFileBytes(file, bytes.data(), bytes.size())) {
      if (error)
         *error = presetWhy(L"the preset could not be written", file);
      return false;
   }
   return true;
}

bool loadNoteMapPresetFrom(const std::wstring &dir, const std::wstring &name, NoteMap &map,
                           std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"the preset needs a name";
      return false;
   }
   std::vector<uint8_t> bytes;
   if (!readFileBytes(file, bytes)) {
      if (error)
         *error = presetWhy(L"this preset is not there", file);
      return false;
   }

   std::string text(bytes.begin(), bytes.end());
   if (text.size() >= 3 && uint8_t(text[0]) == 0xEF && uint8_t(text[1]) == 0xBB &&
       uint8_t(text[2]) == 0xBF)
      text.erase(0, 3);

   std::wstring named;
   if (!parseNoteMapPresetText(wideFromUtf8(text), map, named)) {
      if (error)
         *error = presetWhy(L"this file is not a note map preset", file);
      map.clear();
      return false;
   }
   return true;
}

bool deleteNoteMapPresetIn(const std::wstring &dir, const std::wstring &name, std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"the preset needs a name";
      return false;
   }
   if (!DeleteFileW(file.c_str())) {
      if (error)
         *error = presetWhy(L"the preset file could not be removed", file);
      return false;
   }
   return true;
}

std::vector<std::wstring> listNoteMapPresetsIn(const std::wstring &dir) {
   std::vector<std::wstring> out;
   if (dir.empty())
      return out;
   WIN32_FIND_DATAW fd;
   HANDLE           h = FindFirstFileW((dir + L"\\*.tmmap").c_str(), &fd);
   if (h == INVALID_HANDLE_VALUE)
      return out;
   do {
      const std::wstring leaf = fd.cFileName;
      if (leaf.size() <= 6)
         continue;
      out.push_back(leaf.substr(0, leaf.size() - 6)); // the name, without ".tmmap"
   } while (FindNextFileW(h, &fd));
   FindClose(h);
   std::sort(out.begin(), out.end());
   return out;
}

// ------------------------------------------------------------ the factory presets
namespace {

// The map that comes with the plug-in: the keys a Toontrack library writes its drum
// patterns with, laid onto the General MIDI kit the built-in synth and most DAW instruments
// answer to. The text below is the preset file itself, so the map travels inside the .clap
// and does not need a data folder next to it - on Windows or on a Mac.
const wchar_t *const kFactoryNoteMapTexts[kFactoryNoteMapCount] = {
    LR"TM(name=Toontrack_to_GM
G9 -> C#2 on
F#9 -> D2 on
F9 -> D2 on
E9 -> Bb2 on
Eb9 -> Bb2 on
D9 -> F#2 on
C#9 -> Bb2 on
C9 -> Bb2 on
B8 -> F#2 on
Bb8 -> A3 on
A8 -> Eb3 on
Ab8 -> Eb3 on
G8 -> B3 on
F#8 -> F3 on
F8 -> Eb3 on
E8 -> Eb3 on
Eb8 -> Eb3 on
D8 -> B3 on
C#8 -> F3 on
C8 -> Eb3 on
B7 -> A3 on
Bb7 -> A3 on
A7 -> Eb3 on
Ab7 -> Eb3 on
G7 -> B3 on
F#7 -> F3 on
F7 -> Eb3 on
E7 -> Eb3 on
Eb7 -> Eb3 on
D7 -> B3 on
C#7 -> F3 on
C7 -> Eb3 on
B6 -> A3 on
Bb6 -> A3 on
A6 -> Eb3 on
Ab6 -> Eb3 on
G6 -> B3 on
F#6 -> F3 on
F6 -> Eb3 on
E6 -> Eb3 on
Eb6 -> Eb3 on
D6 -> B3 on
C#6 -> F3 on
C6 -> Eb3 on
B5 -> A3 on
Bb5 -> C3 on
A5 -> C3 on
Ab5 -> B2 on
G5 -> B2 on
F#5 -> B2 on
F5 -> B2 on
E5 -> Ab3 on
Eb5 -> F2 on
D5 -> F2 on
C#5 -> F2 on
C5 -> F2 on
B4 -> C#2 on
Bb4 -> D2 on
A4 -> D2 on
Ab4 -> D2 on
G4 -> C#2 on
F#4 -> D2 on
F4 -> F#2 on
E4 -> F#2 on
Eb4 -> F#2 on
D4 -> F#2 on
C#4 -> F#2 on
C4 -> Bb2 on
Bb1 -> C2 on
A1 -> D2 on
Ab1 -> A3 on
G1 -> A3 on
F#1 -> A3 on
F1 -> C#3 on
E1 -> C#3 on
Eb1 -> C#3 on
D1 -> Bb2 on
C#1 -> Bb2 on
C1 -> Bb2 on
B0 -> Ab2 on
Bb0 -> F#2 on
A0 -> Ab2 on
Ab0 -> F#2 on
G0 -> F#2 on
F#0 -> F#2 on
F0 -> Bb2 on
E0 -> Bb2 on
Eb0 -> Bb2 on
D0 -> Bb2 on
C#0 -> Bb2 on
C0 -> Bb2 on
B-1 -> F#2 on
Bb-1 -> Ab2 on
A-1 -> F#2 on
Ab-1 -> F#2 on
G-1 -> F#2 on
F#-1 -> D2 on
F-1 -> F2 on
E-1 -> F2 on
Eb-1 -> A2 on
D-1 -> A2 on
C#-1 -> C3 on
C-1 -> Eb3 on
)TM",
};

} // namespace

std::wstring factoryNoteMapName(int index) {
   if (index < 0 || index >= kFactoryNoteMapCount)
      return std::wstring();
   return kFactoryNoteMapNames[size_t(index)];
}

const wchar_t *factoryNoteMapText(int index) {
   if (index < 0 || index >= kFactoryNoteMapCount)
      return L"";
   return kFactoryNoteMapTexts[size_t(index)];
}

// Written once, then left alone: from here on the map is a preset like any other one, and
// what the person did with it is their own business.
bool ensureFactoryNoteMapPresets(const std::wstring &dir, std::wstring *error) {
   if (dir.empty()) {
      if (error)
         *error = L"the note map folder is not known";
      return false;
   }
   bool ok = true;
   for (int i = 0; i < kFactoryNoteMapCount; ++i) {
      const std::wstring name = factoryNoteMapName(i);
      const std::wstring file = presetPathIn(dir, name);
      if (file.empty()) {
         if (error)
            *error = L"the built-in map needs a name";
         ok = false;
         continue;
      }
      if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES)
         continue; // the folder holds it already, be it the shipped one or an edited one
      NoteMap      map;
      std::wstring named;
      if (!parseNoteMapPresetText(factoryNoteMapText(i), map, named)) {
         if (error)
            *error = L"the built-in map could not be read: " + name;
         ok = false;
         continue;
      }
      if (!saveNoteMapPresetTo(dir, name, map, error)) {
         ok = false;
         continue;
      }
      if (error)
         error->clear();
   }
   return ok;
}

} // namespace tmv
