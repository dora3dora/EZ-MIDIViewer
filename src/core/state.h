// The persistable part of the plug-in: root folder, tree expansion, arrangement
// and the view/preview settings. It lives in the core library so that the
// round-trip can be checked by tmselftest without any CLAP host.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/model.h"
#include "core/notemap.h"
#include "core/sound.h"
#include "core/tree.h" // UserFolder: the branches of one's own MIDI folders

namespace tmv {

constexpr uint32_t EZMV_STATE_MAGIC   = 0x455a4d56; // "EZMV"
// version 9 drops the note edits that used to be keyed by file: notes are edited
// **per arrange clip** now, in memory, and the library files are never touched -
// so nothing about them belongs to the project state any more. A v8 payload still
// loads (its note-edit tail is read and discarded).
//
// version 10 adds the loop range of the ARRANGE view (start, end and whether it is
// switched on), the name of the colour scheme, the built-in synth patch (which note
// plays which sound, and how that sound is shaped) and the velocity ratio of the
// clips that have one. A v9 payload simply stops before that tail and keeps the
// defaults: no loop range, the "Default" scheme, the standard kit, every velocity as
// it is written in the file.
//
// version 11 adds the user's own MIDI folder - the branch the LIBRARY pane lists last,
// under "USER MIDI". A v10 payload stops before it, and no user folder is set for it.
//
// version 12 adds the grid the VIEWER's note editor snaps to: whether it snaps at all and
// which place on the beat a note lands on. A v11 payload stops before that tail, and the
// grid then is the one this build uses by default (on, eighth notes).
//
// version 13 adds the kit's own answer for a key that was never given one (the sound and
// its level) and the keys that were silenced on purpose. A payload of v12 or older spelled
// silence by leaving a key at "no sound", because there was no default to fall back on -
// the reader keeps that meaning for it, so an older project sounds exactly as it did.
//
// version 14 adds the list of the user's own MIDI folders: several can be named now, each
// with the caption of the branch it opens in the LIBRARY pane (empty = "USER MIDI <n>"). A
// payload of v13 or older carries one path only, and that becomes the first entry - unnamed,
// which is exactly what those projects showed.
//
// version 15 adds the panning ratio of the arrange clips that have one - the `pan` knob of
// the VIEWER works on one item at a time (0.16.3). A payload of v14 stops before that tail,
// and every item of it keeps the places the kit gives its sounds.
constexpr uint32_t EZMV_STATE_VERSION = 15;

// ---- the grid of the VIEWER's note editor ---------------------------------
// The places on the beat a note of the piano roll can be snapped to. Index 0 is the bar
// (which follows the time signature), the rest are the whole divisions down to
// sixty-fourth notes. The name of an index and its length in beats live here, so the
// buttons of the roll header, the project state and the snapping code cannot disagree
// about what "1/16" means.
constexpr int   kRollSnapCount   = 7;
constexpr int   kRollSnapDefault = 3; // 1/8: where a drum hit stands most of the time
inline constexpr const char *kRollSnapNames[kRollSnapCount] = {"bar", "1/2", "1/4", "1/8",
                                                               "1/16", "1/32", "1/64"};

// The width of one grid step in beats. `bar_beats` is what a bar of the song is worth
// (the time signature of the host, 4 by default).
inline double rollSnapBeats(int index, double bar_beats) {
   const double bar = (bar_beats > 0.0) ? bar_beats : 4.0;
   switch (index) {
      case 0: return bar;
      case 1: return 2.0;
      case 2: return 1.0;
      case 3: return 0.5;
      case 4: return 0.25;
      case 5: return 0.125;
      case 6: return 0.0625;
      default: return 0.5;
   }
}

struct PluginState {
   std::wstring root_folder; // empty -> auto detection
   // the user's own MIDI folders, empty = none set. Their patterns join the library tree as
   // the last top level branches ("USER MIDI <n>", or the caption given for one), with the
   // same naming rules inside. `user_folder` is the first of them - the spelling of a payload
   // of v11..v13 and of a settings file that knows only one.
   std::wstring              user_folder;
   std::vector<UserFolder>   user_folders;
   // the folders this state really works with: the list, or the single path of an older project
   std::vector<UserFolder>   userFolderList() const;
   std::wstring              selected_path;
   std::vector<std::wstring> expanded;

   Arrangement arrangement;

   int    color_index    = 0;
   double preview_level  = 0.8; // 0 .. 1
   bool   preview_loop   = true;
   bool   note_out       = true; // send the previewed notes back to the host
   // The built-in drum synth on the plug-in's own audio output. **Off by default**:
   // a fresh instance keeps its audio-out silent and only hands the notes to the
   // host, which is what a DAW with its own drum instrument needs. The `AUDIO OUT`
   // button switches it on, and the settings ini keeps that choice.
   bool   audio_out      = false;
   bool   expand_repeats = true; // a clip longer than its source repeats it
   int    ppq            = 9600; // pulses per quarter used by the merged file
   double preview_bpm    = 0.0;  // 0 = follow the source file / the host tempo
   std::wstring export_folder;   // empty = %TEMP%\EZ-MIDIViewer

   // the arrangement plays along with the host transport: as soon as the DAW runs,
   // the clips are played at their arrange position (the plug-in's own play button
   // stays usable while the host is stopped).
   bool follow_host = true;

   // "this key plays that key": applied to the preview, to the notes handed to the
   // host and to the merged MIDI file
   NoteMap note_map;

   // the name of the note map preset that is loaded, empty = typed by hand / none.
   // The preset files themselves live in noteMapPresetDir() (one .tmmap each).
   std::wstring map_preset;

   // ---- the loop range of the ARRANGE view (state version 10) --------------
   // The range is in arrangement beats, which is also the DAW's song beat: a press on
   // play starts at the left end and jumps back to it at the right one. `loop_active`
   // is the "loop" button of the arrange header; with it off the range is still shown
   // and can be moved, it only does nothing to playback.
   double loop_start_beat = 0.0;
   double loop_end_beat   = 4.0;
   bool   loop_active     = false;

   // the colour scheme the window is painted with. The colours themselves live in
   // <name>.tmtheme (see core/theme.h), the project only names the scheme - so a
   // scheme stays editable and shareable without being copied into every project.
   std::wstring theme_name = L"Default";

   // the built-in sound source: which note plays which sound, and how it sounds. The
   // name of the patch that is loaded is kept next to it (empty = edited by hand).
   // A fresh instance plays the standard kit; `silent()` is what a file that names no
   // key at all loads as.
   SynthPatch   synth = SynthPatch::standard();
   std::wstring synth_preset = L"Standard";

   // ---- the grid of the VIEWER's note editor (state version 12) ------------
   // The roll edits its notes on a grid of its own: `roll_snap_on` says whether a note
   // lands on it at all, `roll_snap_div` which place on the beat that is (the names and the
   // lengths of those places are above, next to kRollSnapCount). It travels with the project
   // because the grid a pattern was written on belongs to that song, and the roll draws its
   // guide lines at exactly these places.
   bool roll_snap_on  = true;
   int  roll_snap_div = kRollSnapDefault;

   // Note edits are **not** part of the project state: notes belong to the
   // arrange clips (Clip::notes, in memory), and the library files are read-only.

   // view (logical pixels / beats), not audio relevant
   double tree_width     = 340.0;
   double arrange_height = 260.0;
   double tree_scroll    = 0.0;
   double viewer_scroll  = 0.0;
   double filter_text    = 0.0; // reserved

   // the gui client size in physical pixels, 0 = the host decides
   double window_width  = 0.0;
   double window_height = 0.0;

   bool valid = false; // set by readPluginState()

   // helpers used by both the plug-in and the gui
   std::wstring arrangementLabel() const;
   void         setColorIndex(int index);
   uint32_t     currentColor() const;
};

void writeArrangement(const Arrangement &a, BinWriter &w);
bool readArrangement(Arrangement &a, BinReader &r);

void writePluginState(const PluginState &s, BinWriter &w);
bool readPluginState(PluginState &s, BinReader &r);

} // namespace tmv
