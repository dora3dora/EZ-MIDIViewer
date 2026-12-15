// The name this tool carries, and everything that is named after it.
//
// The tool is **EZ-MIDIViewer**, made by **dora3dora**. Every place the name is written
// down - the CLAP descriptor, the window titles, the title line at the top left of the
// window, the settings ini, the folder the merged .mid files are written into, the headers
// of the preset files, the drag log - reads from here, so the names cannot drift apart.
//
// There is exactly one spelling of everything. Nothing of a former name is read: no folder,
// no ini file, no environment variable and no preset is looked for under another name, and
// nothing is carried over from one. What a build writes here is what it reads back.
//
// The one name that is **not** the tool's own is "Toontrack": that is the maker of the MIDI
// drum libraries this tool browses, and the folder layout it reads is named after them.
#pragma once

#include <initializer_list>
#include <string>

namespace tmv {

// ---------------------------------------------------------------- the name
// what the window, the DAW's plug-in list and the file headers say
inline constexpr const wchar_t *kToolNameWide = L"EZ-MIDIViewer";
inline constexpr const char    *kToolNameUtf8 = "EZ-MIDIViewer";

// who made the plug-in, and how a DAW addresses it: the id is the vendor's own name with
// the tool behind it. Both go into the CLAP descriptor and into the Info.plist of a macOS
// bundle, and they are read from here so the two cannot disagree.
inline constexpr const char *kVendorUtf8   = "dora3dora";
inline constexpr const char *kPluginIdUtf8 = "dev.dora3dora.midi-viewer";

// the version, in one place: the CLAP descriptor and the title line cannot disagree
inline constexpr const char    *kVersionUtf8 = "0.2.0";
inline constexpr const wchar_t *kVersionWide = L"0.2.0";

// ---------------------------------------------------------------- folders and files
inline constexpr const wchar_t *kDataFolderName   = L"EZ-MIDIViewer";    // %APPDATA%\<this>
inline constexpr const wchar_t *kTempFolderName   = L"EZ-MIDIViewer";    // %TEMP%\<this>
inline constexpr const wchar_t *kSettingsFileName = L"ez_midiviewer.ini";
inline constexpr const wchar_t *kExportLeafStem   = L"ez_midiviewer_";   // <stem>YYYYMMDD_HHMMSS.mid
inline constexpr const wchar_t *kDragLogName      = L"dnd_debug.log";    // beside the settings ini

// ---------------------------------------------------------------- window classes
// Registered while the code runs, so these are free to follow the name. They show up in
// the drag log ("<class> \"<title>\""), where the new spelling makes the plug-in easy to
// recognise inside a host's window tree.
inline constexpr const wchar_t *kGuiWindowClass = L"EZMV_MidiViewerGui_v1";
inline constexpr const wchar_t *kGuiWindowPrefix = L"EZMV_MidiViewerGui"; // what a host looks for
inline constexpr const wchar_t *kHostWindowClass = L"EZMV_HarnessHost";   // tmharness' own window
inline constexpr const wchar_t *kStandInDaWClass = L"EZMVStandInDAW";     // the test arrange view

// ---------------------------------------------------------------- the environment
// The overrides this tool has, all of them carrying its own name: the settings ini, the
// library root, the three preset folders. A plain name (APPDATA, TEMP) is read through
// envValue() too. Nothing of a former name is looked for here.
inline constexpr const wchar_t *kEnvSettings = L"EZMV_SETTINGS";
inline constexpr const wchar_t *kEnvMidiRoot = L"EZMV_MIDI_ROOT";
inline constexpr const wchar_t *kEnvPresets  = L"EZMV_PRESETS";
inline constexpr const wchar_t *kEnvThemes   = L"EZMV_THEMES";
inline constexpr const wchar_t *kEnvSynth    = L"EZMV_SYNTH";

// The value of the first name that is set, empty when none is. Plain names (APPDATA,
// TEMP) work through this too.
std::wstring envValue(std::initializer_list<const wchar_t *> names);

} // namespace tmv
