// The user settings that have to survive without any DAW project: where the MIDI
// library lives, where merged files are written, the preview tempo and whether the
// built-in synth is audible. They are kept in a plain (utf-8) ini file so that a
// human can read and edit it.
//
//   [paths]
//   root=D:\MIDI\mididata          the MIDI library folder
//   export=D:\MIDI\exports         where EXPORT / DRAG write the merged .mid
//   user=D:\MIDI\my own patterns   the user's own MIDI folder, shown last in the LIBRARY
//                                  pane; since 0.15.3 this line may come **more than once**,
//                                  one folder per line, and the line after it may name the
//                                  branch that folder opens as:
//   user_name=Home takes           (empty / missing = "USER MIDI <n>", the place in the list)
//   [preview]
//   bpm=168.0                      the preview tempo, 0 = follow the source
//   [audio]
//   out=0                          built-in drum synth to the audio output
//                                  (0 = the default: only the notes leave)
//   [look]
//   scheme=Default                 the colour scheme in use, by preset name
//                                  (the colours themselves live in themes\<name>.tmtheme)
//   kit=Standard                   the built-in kit last picked, by preset name
//                                  (the kit itself lives in synths\<name>.tmsynth)
//   [midi]
//   vel=1.0                        the ratio **every** note this plug-in sends out goes
//                                  through: 0 = x0 % (silence), 1 = x100 % - the strength the
//                                  file writes, and where the `Global vel` knob starts - up to
//                                  4 = x400 %. (A file of version 5 or older carried an amount
//                                  here instead, -2 .. +2 of what the file writes; that line is
//                                  read as `1 + amount` and written back in the new spelling.)
//                                  Held in the ini because it is a habit of the person, not a
//                                  decision about one song.
//   pan=1.0                        how wide the panning of the outgoing notes is, as a
//                                  ratio around the middle: 0 = every note dead centre,
//                                  1 = as the kit has it (the middle of the knob),
//                                  4 = four times as far left / right as it was (the end of
//                                  the dial since 0.16.2).
//   [general]
//   confirm_delete=1               1 = the x of a preset row first puts a "are you sure?"
//                                  pop-up in front of you (the default); 0 = it removes the
//                                  preset file at once.
//   [library]
//   fav=MUSIC_CITY_USA\101@STRAIGHT_4#4\Variation_01.mid
//                                  one line per **favourite** pattern: the LIBRARY pane
//                                  marks these rows with a star and can show nothing but
//                                  them. They are kept here, not in the project, because a
//                                  favourite is a habit of the user and not a decision about
//                                  one song. Since 0.15.2 the path is written **relative to
//                                  [paths] root**, so moving the library somewhere else -
//                                  another drive, another folder - keeps every star where
//                                  the person put it.
//   fav_user=1=my fill.mid         the same, measured from a folder of [paths] user: a pattern
//                                  of the user's own MIDI folder ("USER MIDI" in the LIBRARY
//                                  pane). Since 0.15.3 the line says **which** of those folders
//                                  it belongs to, as `fav_user=<n>=<path>` with n the 1-based
//                                  place of that folder among the `user=` lines. A plain
//                                  `fav_user=<path>` (one folder, an older file) still reads and
//                                  belongs to the first one.
//
// A `fav=` line that is still an absolute path (a file written before 0.15.2, or one typed
// in by hand) is read as it stands; the next write turns it into the relative spelling.
//
// The file also carries its own version, which is how a line written by an older
// build is told apart from a choice somebody made:
//   no `version` line at all     a build whose built-in synth was ON by default. Its
//                                `out=1` was never asked for, so the plug-in does not
//                                treat it as a decision (see Plugin::loadSettingsFile).
//   version 2                    the switch defaults to off, and what this file says
//                                is what the user or the plug-in actually chose.
//   version 3                    the favourite patterns are stored relative to the
//                                folders of [paths] (see above). The `[audio] out` rule
//                                of version 2 still holds, which is why that rule asks
//                                for kSynthSwitchVersion and not for this build's number.
//   version 4                    [paths] user names **several** folders (one line each, with
//                                an optional `user_name=` after it), and a favourite of one of
//                                them says which folder it stands in (`fav_user=<n>=<path>`).
//                                A file of version 3 reads as a single unnamed folder.
//   version 5                    the two knobs of the outgoing MIDI (`[midi] vel` / `pan`) and
//                                the ask-before-deleting-a-preset switch (`[general]
//                                confirm_delete`) are in the file. Nothing about the older
//                                lines changed, so a file of version 4 still reads and simply
//                                starts with the defaults: the velocity knob in its middle
//                                (`vel=0`), the pan knob in its middle (`pan=1`), and the
//                                delete question asked.
//   version 6                    the `Global vel` knob of the window shows a **ratio** now
//                                (x0 % .. x400 %, x100 % = what the files write), so `[midi]
//                                vel` spells that ratio: `vel=1` is the untouched case. A file
//                                of version 5 or older carries an **amount** there (-2 .. +2,
//                                0 = untouched), and parseSettingsText() turns it into the ratio
//                                the old code multiplied by - `1 + amount` - so turning the knob
//                                to the end of its old dial lands on the same loudness.
//
// Read order (first hit wins per key):
//   1. the file named by %EZMV_SETTINGS% (a full .ini path, used by the tests)
//   2. %APPDATA%\EZ-MIDIViewer\ez_midiviewer.ini             (the write target)
//   3. <plug-in folder>\ez_midiviewer.ini                    (read only fallback)
// A file written by the old GetPrivateProfileStringW route therefore still works, in the
// spelling of this tool's own name only: nothing of a former name is read, and nothing is
// carried over from one.
#pragma once

#include <string>
#include <vector>

#include "core/tree.h" // UserFolder: a folder of one's own and the branch it opens as

namespace tmv {

// what this build writes as the file's version
constexpr int kSettingsVersion = 6;
// the version from which an `[audio] out` line is taken as a choice somebody made. It is
// kept apart from kSettingsVersion on purpose: a newer file version (relative favourites,
// 0.15.2) must not turn a chosen `out=1` back into the old default.
constexpr int kSynthSwitchVersion = 2;
// the version from which `[midi] vel` is the **ratio** the `Global vel` knob shows (1 = x100 %).
// Below it the line was an **amount** put on or taken off what the files write (0 = untouched),
// and parseSettingsText() converts such a line so the loudness a person dialled in survives.
constexpr int kVelRatioVersion = 6;

// A favourite of one of the user's own MIDI folders: which of those folders it stands in (the
// 1-based place among the [paths] user lines) and the path measured from that folder.
struct UserFavourite {
   int          folder = 1;
   std::wstring ref;
   bool operator==(const UserFavourite &o) const { return folder == o.folder && ref == o.ref; }
   bool operator!=(const UserFavourite &o) const { return !(*this == o); }
};

struct Settings {
   std::wstring root_folder;    // [paths] root
   std::wstring export_folder;  // [paths] export, empty = %TEMP%\EZ-MIDIViewer
   // [paths] user: the user's own MIDI folder / folders. Their patterns join the LIBRARY tree
   // as the last top level branches ("USER MIDI <n>", or the name given for one), with the
   // same naming rules inside. Since 0.15.3 several can be listed; `user_folder` stays the
   // first of them, because that is the spelling of an older file and of an older call.
   std::wstring              user_folder;
   std::vector<UserFolder>   user_folders;
   double       preview_bpm = 0.0; // [preview] bpm, 0 = follow the source / host
   bool         audio_out   = false; // [audio] out, off unless the ini asks for it

   // [look] scheme= / kit=: the names of the colour scheme and of the built-in kit this
   // user last worked with. Only the names are kept - the colours and the kit are
   // presets of their own (themes\<name>.tmtheme, synths\<name>.tmsynth) - and a project
   // state that carries its own names overrides them, like every other line here.
   std::wstring theme_scheme;
   std::wstring synth_kit;

   // [general] confirm_delete: does the x of a preset row (a note map, a built-in kit, a
   // colour scheme) ask first? Asked is the default - a preset is work somebody put in, and
   // one click should not be enough to lose it. Switched off, the row removes the file at
   // once, which is what a session of tidying up wants.
   bool confirm_delete = true;

   // [midi] vel= / pan=: the two knobs the plug-in puts in front of **every** note it hands
   // out - to its own sound source, to the note output and into the merged file of
   // EXPORT / DRAG / COPY. `vel` is the **ratio** of the `Global vel` knob (0 = x0 %, silence,
   // 1 = x100 % = the strength the file writes and where the knob starts, 4 = x400 %); a file of
   // version 5 or older carried an amount there instead (-2 = -200 %, 0 = untouched, +2 = +200 %),
   // and that line is read as `1 + amount`. `pan` is a spread around the middle of the kit
   // (0 .. 4, 1 = as the kit has it and the
   // middle of the dial, 4 = the far end since 0.16.2). Kept in
   // the ini rather than in the project, because they are how this person plays - not a
   // decision about one song.
   double midi_vel = 1.0; // 0 .. 4 as a ratio (x0 % .. x400 %); x100 % is where the knob starts
   double midi_pan = 1.0; // 0 .. 4   (the knob's middle is 1)

   // [library] fav=... : the patterns this user marked as favourites, one per line, in the
   // order they were marked. The LIBRARY pane lights their row with a star and can show
   // nothing but these. They live here rather than in the project: a favourite is a habit of
   // the person, not a decision about one song, and the same ten patterns are wanted in
   // every project of a session.
   // Since 0.15.2 the text is a path **measured from [paths] root** - the same star is found
   // again when the library is moved to another drive or folder. Older lines (a full path)
   // still read, and the next write spells them the short way.
   std::vector<std::wstring> favourites;
   // [library] fav_user=...: the favourites that stand inside one of the user's own MIDI
   // folders (the "USER MIDI" branches of the LIBRARY pane). Measured from that folder, and
   // since 0.15.3 saying which one of them it is: a folder may be added or taken away without
   // the stars of the others landing somewhere else.
   std::vector<UserFavourite> favourites_user;

   // [general] version: 0 = a file of a build that had no such line (its synth line
   // was the old default, not a decision), kSettingsVersion = written by this build
   int          version     = 0;
   bool         has_version = false;

   // Whether a file really carried these lines. Both knobs and the delete question have a
   // default that is **not** zero, so "the value is the default" cannot double as "nobody
   // wrote a line" - the same reason `has_audio_out` exists.
   bool         has_midi_vel       = false;
   bool         has_midi_pan       = false;
   bool         has_confirm_delete = false;

   std::wstring path; // the file a write goes to (filled by loadSettings)
   bool         valid = false; // at least one recognised key was read
   bool         has_audio_out = false; // the file really carried an [audio] out key
};

// candidate files, highest priority first (duplicates removed)
std::vector<std::wstring> settingsCandidates(const std::wstring &plugin_dir);
// the file saveSettings() writes into
std::wstring settingsWritePath(const std::wstring &plugin_dir);

// the folder the settings ini and the preset folders (note_maps, synths, themes) live in
std::wstring settingsDataFolder();

// text <-> struct, exposed so tmselftest can check them without touching the disk
bool         parseSettingsText(const std::wstring &text, Settings &out);
std::wstring settingsText(const Settings &s);

// ---- a favourite path and the folder it is measured from (0.15.2) -----------
// Is `path` somewhere inside `folder`? The windows spelling counts: the separators and the
// case do not matter, and a trailing separator on the folder is noise.
bool pathInsideFolder(const std::wstring &path, const std::wstring &folder);
// Is that path spelled as a place of its own (a drive letter or a UNC share)?
bool pathIsAbsolute(const std::wstring &path);
// one favourite as the ini writes it: the path measured from the folder it actually stands
// in - `user` for a pattern of the user's own MIDI folder, `root` for a pattern of the
// library. A path neither of them covers is written as it stands, because there is nothing
// to measure it from. `under_user` comes back true when the user folder was the one.
std::wstring favouriteRefOf(const std::wstring &path, const std::wstring &root,
                            const std::wstring &user, bool *under_user = nullptr);
// ... and the way back: the reference joined with the folder it was measured from. An
// absolute reference comes back as it is; a reference that has no folder to stand on
// answers empty, which is how a moved library simply shows no stars yet.
std::wstring favouritePathOf(const std::wstring &ref, const std::wstring &root,
                             const std::wstring &user, bool under_user);

// ---- the same over a list of the user's own folders (0.15.3) ---------------
// The folders a settings file names: the list when it carries one, otherwise the single path
// of an older line. An empty path never becomes an entry.
std::vector<UserFolder> effectiveUserFolders(const std::wstring &single,
                                             const std::vector<UserFolder> &list);
// one favourite, measured from the folder it really stands in. `user_index` comes back the
// 1-based place among the user folders (0 = a pattern of the library, -1 = a pattern of
// neither, which is written as a whole path because there is nothing to measure it from).
std::wstring favouriteRefOf(const std::wstring &path, const std::wstring &root,
                            const std::vector<UserFolder> &users, int *user_index = nullptr);
// ... and the way back. `user_index` 0 asks the library, 1.. the folder at that place. When
// that place is not in the list any more - a folder was taken away, the list was reordered -
// every user folder is tried in turn and the one the pattern is really found in wins, so a
// star does not silently land on another drive.
std::wstring favouritePathOf(const std::wstring &ref, const std::wstring &root,
                             const std::vector<UserFolder> &users, int user_index);

// reads every candidate into `out` (out.path becomes the write target)
bool loadSettings(Settings &out, const std::wstring &plugin_dir);
// writes `s` to s.path (or the write target when it is empty)
bool saveSettings(const Settings &s, std::wstring *error = nullptr);

} // namespace tmv
