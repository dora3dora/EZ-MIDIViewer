// The plug-in instance: host bridge, ports, parameters, state, transport mirror
// and the preview engine. The gui talks to this class only.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "port/port.h" // HWND / std::wstring plumbing of the host bridge

#include <clap/ext/audio-ports.h>
#include <clap/ext/gui.h>
#include <clap/ext/log.h>
#include <clap/ext/note-ports.h>
#include <clap/ext/params.h>
#include <clap/ext/state.h>
#include <clap/ext/timer-support.h>
#include <clap/host.h>
#include <clap/plugin.h>
#include <clap/process.h>
#include <clap/stream.h>

#include "audio/synth.h"
#include "core/midi.h"
#include "core/model.h"
#include "core/settings.h"
#include "core/state.h"
#include "core/theme.h"
#include "core/tree.h"

namespace tmv {

class Gui;

// Stable parameter ids.
enum : clap_id {
   PARAM_PREVIEW_LEVEL  = 1, // 0 .. 1
   PARAM_PREVIEW_LOOP   = 2, // 0 / 1
   PARAM_NOTE_OUT       = 3, // 0 / 1
   PARAM_SNAP           = 4, // 0 off, 1 bar, 2 1/2, 3 1/4, 4 1/8
   PARAM_PREVIEW_PLAY   = 5, // 0 / 1, the host may automate the preview
   PARAM_EXPAND_REPEATS = 6, // 0 / 1
   PARAM_AUDIO_OUT      = 7, // 0 / 1, the built-in drum synth on the audio output
   PARAM_PREVIEW_BPM    = 8, // 0 = follow the source / the host, else 20 .. 300
   PARAM_FOLLOW_HOST    = 9, // 0 / 1, the arrangement follows the DAW transport
};
constexpr uint32_t PARAM_COUNT = 9;

enum class PreviewSource { None = 0, File = 1, Arrangement = 2 };

// What the main thread asks the audio thread to do with the playhead when a fresh plan
// arrives. `kPreviewRewind` is the beginning of the subject (the ARRANGE cursor for an
// arrangement started by our own play button, the transport position while the DAW runs);
// `kPreviewKeep` leaves the head exactly on the beat it stands on - which is what an edit
// that only changes **what** sounds (a selection, a mute, a moved item, a turned velocity
// knob) has to do, or the arrangement would jump back every time the pointer is used.
constexpr int kPreviewRewind = 1;
constexpr int kPreviewKeep   = 2;

// audio-thread -> gui-thread, lock free
struct TransportMirror {
   std::atomic<double> beats{0.0}; // host song position in beats
   std::atomic<double> tempo{120.0};
   std::atomic<double> preview_beat{0.0};
   std::atomic<double> preview_length{0.0};
   std::atomic<uint32_t> rate{48000};
   std::atomic<uint32_t> flags{0}; // clap_transport_flags
   std::atomic<uint32_t> tsig{4 | (4 << 16)};
   std::atomic<uint32_t> bar{0};
   std::atomic<uint32_t> host_playing{0};
   std::atomic<uint32_t> voices{0};

   int  tsigNum() const { return int(tsig.load() & 0xFFFF); }
   int  tsigDenom() const { return int((tsig.load() >> 16) & 0xFFFF); }
   bool hostPlaying() const { return host_playing.load() != 0; }
};

// Host extensions we use; every pointer may be null.
struct HostBridge {
   const clap_host_t *host = nullptr;

   const clap_host_log_t *log = nullptr;
   const clap_host_timer_support_t *timer = nullptr;
   const clap_host_params_t *params = nullptr;
   const clap_host_state_t *state = nullptr;
   const clap_host_gui_t *gui = nullptr;
   const clap_host_note_ports_t *note_ports = nullptr;
   const clap_host_audio_ports_t *audio_ports = nullptr;

   void bind(const clap_host_t *h);
   void note(const char *msg) const;
   void warn(const char *msg) const;
};

// filled by the clap entry (src/plugin/entry.cpp)
const std::wstring &pluginDirectory();
const clap_plugin_descriptor_t *pluginDescriptor();

// One instance per plug-in created by the host.
struct PendingNote {
   uint32_t frame = 0;
   bool     on    = true;
   int      key   = 0;
   int      vel   = 100;
};

// One step of the undo / redo stack: everything the arrange area and the note editor can
// change, taken before the gesture. A clip carries its own notes through a shared_ptr, and
// an edit hands over a fresh copy instead of editing in place, so copying the clip list
// copies the notes of the moment - cheaply, and without a second parse of any file.
struct HistoryStep {
   std::vector<Clip> clips;
   uint64_t          next_id     = 0;
   double            loop_start  = 0.0;
   double            loop_end    = 0.0;
   bool              loop_active = false;
   std::wstring      what; // what the step was, so the status line can say it
};

class Plugin {
public:
   explicit Plugin(const clap_host_t *host);
   ~Plugin();

   // the heap allocated clap_plugin_t handed over to the host
   const clap_plugin_t *clap() const { return _clap; }

   // ---- clap life cycle -------------------------------------------------
   bool init();
   bool activate(double sample_rate, uint32_t min_frames, uint32_t max_frames);
   void deactivate();
   bool startProcessing();
   void stopProcessing();
   void reset();
   clap_process_status process(const clap_process_t *proc);
   void onMainThread();
   const void *getExtension(const char *id);

   // ---- host helpers ----------------------------------------------------
   const clap_host_t *host() const { return _host.host; }
   void  log(int severity, const char *fmt, ...);
   void  logW(int severity, const std::wstring &text);
   void  markDirty();
   void  requestCallback();
   void  requestProcess(); // asks the host to call process() soon (a key peek)
   bool  active() const { return _active.load(); }
   bool  processing() const { return _processing.load(); }
   bool  hasTimer() const { return _host.timer != nullptr; }

   // ---- parameters ------------------------------------------------------
   uint32_t paramCount() const { return PARAM_COUNT; }
   bool paramInfo(uint32_t index, clap_param_info_t *info) const;
   bool paramValue(clap_id id, double *out) const;
   bool paramToText(clap_id id, double value, char *out, uint32_t cap) const;
   bool paramFromText(clap_id id, const char *text, double *out) const;
   void paramsFlush(const clap_input_events_t *in, const clap_output_events_t *out);
   void setParamFromGui(clap_id id, double value); // notifies the host
   double snapBeats() const;
   void   setSnapBeats(double beats);
   bool   noteOutEnabled() const { return _p_note_out.load() != 0; }
   bool   audioOutEnabled() const { return _p_audio_out.load() != 0; }
   int    snapMode() const { return _p_snap.load(); }
   double previewLevel() const { return _p_level.load(); }
   bool   previewLoop() const { return _p_loop.load() != 0; }
   bool   expandRepeats() const { return _p_expand.load() != 0; }

   // Does the arrangement follow the DAW transport? While the host runs, the clips
   // are played at their arrange position - no need to press play here.
   bool followHost() const { return _p_follow.load() != 0; }
   void setFollowHost(bool on); // also rebuilds the plan and notifies the host

   // the tempo the preview runs at right now, plus what the user asked for
   // (an override of 0 means: follow the source file / the host transport)
   double previewTempo() const;
   double previewTempoOverride() const { return _preview_bpm_override.load(); }
   double previewSourceTempo() const { return _preview_bpm.load(); }

   // ---- transport mirror (read only, filled by the audio thread) --------
   const TransportMirror &transport() const { return _tr; }

   // ---- state -----------------------------------------------------------
   bool saveState(const clap_ostream_t *stream) const;
   bool loadState(const clap_istream_t *stream);
   PluginState       &stateRef() { return _st; }
   const PluginState &state() const { return _st; }

   // ---- gui -------------------------------------------------------------
   void attachGui(Gui *g);
   void detachGui(Gui *g);
   Gui *gui() const { return _gui; }
   void invalidate();
   bool requestHostGuiShow();
   void requestHostGuiHide();
   // the corner grip asks the host for a new client size (clap_host_gui)
   bool requestHostResize(uint32_t width, uint32_t height);

   // ---- timers ----------------------------------------------------------
   void registerTimer();
   void unregisterTimer();
   void onTimer(clap_id id);

   // ---- library / tree --------------------------------------------------
   std::wstring resolveRootFolder() const; // saved root, then the auto candidates
   std::wstring rootFolder() const { return _scanned_root; }
   void         setRootFolder(const std::wstring &path);
   void         rescanRoot();

   // the user's own MIDI folders: their patterns join the LIBRARY tree as the last branches
   // ("USER MIDI <n>", or the caption set for one). They are written to the settings ini as
   // well, like the library folder. Since 0.15.3 several can be set at once; `userFolder()`
   // answers with the first of them, which is what a single-folder caller works with.
   std::vector<UserFolder> resolveUserFolders() const; // the project's list, then the ini's
   std::vector<UserFolder> userFolders() const;        // the folders in use right now
   std::wstring            userFolder() const;         // the first of them, empty = none
   void setUserFolders(const std::vector<UserFolder> &list); // sets the whole list at once
   void setUserFolder(const std::wstring &path); // the single folder of before: replaces the list

   // ---- user settings (the ini file, src/core/settings.h) ---------------
   // Both of these touch the disk and must run on the main thread only: init(),
   // clap.state and the gui actions. Never call them from process().
   void           loadSettingsFile(); // read the ini, apply it to the plug-in state
   void           persistSettings();  // write the current setup back (skipped when unchanged)
   std::wstring   settingsPath() const { return _settings.path; }
   const Settings &settings() const { return _settings; }
   bool         scanRunning() const { return _scanner.running(); }
   bool         pollTreeScan(); // true when a new snapshot was taken
   const TreeSnapshot &tree() const { return _tree; }
   std::mutex        &treeMutex() { return _tree_mtx; }

   // ---- midi cache (main thread only) -----------------------------------
   // A library file, read once and kept in the cache. **Read-only**: the plug-in
   // never writes a library file back, so this is always what is on disk.
   std::shared_ptr<const MidiData> midiForPath(const std::wstring &path);
   std::wstring viewerPath() const { return _viewer_path; }
   bool         setViewerPath(const std::wstring &path); // parses + refreshes the plan

   // ---- the note data of an arrange clip (in memory, per clip) --------------
   // Only items placed in the ARRANGE area can be edited. Each clip owns its own
   // note data, so two clips of one library file are separate things and the file
   // itself is never touched. No copy means "play the library file as it is".
   // The copy is not saved with the project: it lives in this session, and
   // EXPORT / DRAG / COPY is how the edited notes leave the plug-in.
   std::shared_ptr<const MidiData> midiForClip(const Clip &c);      // what the clip plays
   std::shared_ptr<MidiData>       clipNotesForEditing(uint64_t clip_id); // makes the private copy
   bool setClipNotes(uint64_t clip_id, const MidiData &notes);      // stores an edit
   bool resetClipNotes(uint64_t clip_id);                          // back to the library file
   bool clipIsEdited(uint64_t clip_id) const;
   void clipNotesChanged();                                        // plan + repaint, no state save

   // ---- one note preview --------------------------------------------------
   // The gui thread asks for a single note (clicking a key name in the roll).
   // process() plays it on the built-in synth and, when NOTES OUT is on, hands it
   // to the host as well. Thread safe: an atomic request the audio thread eats.
   void peekNote(int key, int vel = 100, double seconds = 0.45);

   // ---- notes heard on the input -----------------------------------------
   // Every note-on that arrives from the host is remembered here so the VIEWER can light
   // the row it belongs to for a moment. The audio thread is the only writer and the gui
   // thread the only reader: a fixed ring with two atomic indices, no lock and nothing
   // dropped into a mutex on the way to the sound.
   void noteHeard(int key);                 // audio thread
   int  takeHeardKeys(int *keys, int max);  // gui thread: what it missed so far

   // ---- preview ---------------------------------------------------------
   PreviewSource previewSource() const { return _preview_source.load(); }
   std::wstring  previewLabel() const;
   void          setPreviewTarget(PreviewSource src, const std::wstring &path);
   void          rebuildPreviewPlan(bool keep_play_position = false);
   bool          previewPlaying() const { return _playing.load() != 0; }
   void          setPreviewPlaying(bool on);
   void          togglePreviewPlaying();
   // Put the playhead of a running (or just armed) preview on one beat of the plan. This is
   // what a click on the VIEWER's bar ruler does (0.16.3): "play it from here" said by
   // pointing at the pattern instead of pressing play and waiting. The audio thread folds
   // the beat into the plan's length and into a loop range that may be switched on, and
   // re-anchors a relative plan so the move is not mistaken for a host seek.
   void          seekPreview(double beat);
   // Are the scheduled beats absolute song beats (the host transport drives them),
   // or relative to the start of the preview (our own play button)?
   bool          previewAbsolute() const { return _preview_absolute; }
   // Where an arrangement preview starts when our own play button arms it: the beat
   // the ARRANGE cursor (the insert marker) stands on. `setPreviewTarget()` resets it
   // to 0, so a preview of a library file always begins at its own beginning - unless the
   // VIEWER's ruler asked for a beat of its own.
   void          setPreviewStartBeat(double beat);
   double        previewStartBeat() const { return _preview_start_beat.load(); }

   // ---- note map ----------------------------------------------------------
   // "this key plays that key", applied to the preview, to the notes handed to the
   // host and to the merged file. Main thread only.
   const NoteMap &noteMap() const { return _st.note_map; }
   NoteMap       &noteMapRef() { return _st.note_map; }
   void           noteMapChanged(); // rebuilds the plan, marks the state dirty

   // ---- note map presets --------------------------------------------------
   // A map is a handful of key pairs, so it is kept as a plain text file per name
   // in one folder. That makes the same mapping reusable in another project, and
   // a human can edit or copy the files by hand.
   std::wstring noteMapPresetFolder() const;      // created on demand
   std::vector<std::wstring> noteMapPresetNames();// sorted, without the suffix
   std::wstring mapPresetName() const { return _st.map_preset; }
   void         setMapPresetName(const std::wstring &name); // remembers it in the project
   bool saveNoteMapPreset(const std::wstring &name, std::wstring *error = nullptr);
   bool loadNoteMapPreset(const std::wstring &name, std::wstring *error = nullptr);
   bool deleteNoteMapPreset(const std::wstring &name, std::wstring *error = nullptr);

   // ---- the loop range of the ARRANGE view ------------------------------
   // The range is kept in arrangement beats, which is what the merged plan uses too,
   // so the ruler, the playhead and the DAW all read the same numbers. While the range
   // is switched on the arrangement plays inside it: the plan only carries the events
   // of the window and a finished pass jumps back to its left end.
   double loopStart() const { return _st.loop_start_beat; }
   double loopEnd() const { return _st.loop_end_beat; }
   bool   loopActive() const { return _st.loop_active; }
   bool   hasLoopRange() const { return _st.loop_active && _st.loop_end_beat > _st.loop_start_beat + 1e-9; }
   void   setLoopRange(double from_beat, double to_beat); // snapped by the gui, clamped here
   void   setLoopActive(bool on);
   void   clearLoopRange(); // no range at all: the band leaves the ruler and playback is free

   // ---- the colour scheme of the window --------------------------------
   // Only the name travels with the project: the colours themselves are kept in one
   // text file per scheme (core/theme.h), so a scheme can be edited and shared without
   // touching any project, and an unknown name simply falls back to the colours this
   // build was shipped with.
   std::wstring themeName() const { return _st.theme_name; }
   void         setThemeName(const std::wstring &name); // remembers it in the project
   std::wstring themePresetFolder() const;              // created on demand
   std::vector<std::wstring> themePresetNames();        // sorted, without the suffix
   bool loadThemePreset(const std::wstring &name, Theme &out, std::wstring *error = nullptr);
   bool saveThemePreset(const std::wstring &name, const Theme &theme, std::wstring *error = nullptr);
   bool deleteThemePreset(const std::wstring &name, std::wstring *error = nullptr);

   // ---- the built-in sound source --------------------------------------
   // The patch says which note plays which sound and how the kit is shaped. It is
   // handed to the synth as a copy (the audio thread reads that copy), and it can be
   // kept as a named preset in the kit folder. The output gain of the kit multiplies
   // the preview level, which is what the knob in the toolbar turns.
   const SynthPatch &synthPatch() const { return _st.synth; }
   void              setSynthPatch(const SynthPatch &patch); // hands it to the synth
   double            synthGain() const { return _st.synth.gain; }
   void              setSynthGain(double gain);
   std::wstring      synthPresetName() const { return _st.synth_preset; }
   void              setSynthPresetName(const std::wstring &name);
   std::wstring      synthPresetFolder() const;
   std::vector<std::wstring> synthPresetNames();
   bool saveSynthPreset(const std::wstring &name, std::wstring *error = nullptr);
   bool loadSynthPreset(const std::wstring &name, std::wstring *error = nullptr);
   bool deleteSynthPreset(const std::wstring &name, std::wstring *error = nullptr);

   // ---- the velocity ratio of one arrange item -------------------------
   // A ratio that belongs to the item alone: two items made of the same file can be
   // played at different strengths, and the library file is never rewritten.
   // Since 0.16.1 the window's `Global vel` knob works on **every** note the plug-in sends out
   // (see midiVelRatio below); the item's own ratio is still carried and
   // still applied, so
   // a project saved with one keeps that item louder or softer than its neighbours. The ratio
   // of the item is what the VIEWER's own `Clip vel` knob sets (its vel knob came back in 0.16.3).
   bool   setClipVelScale(uint64_t id, double ratio);
   double clipVelScale(uint64_t id) const;

   // ---- the panning ratio of one arrange item (kept, unused since 0.16.5) ----
   // `Clip::pan_spread` is still read from and written back to the project state (v15), so a
   // project saved with a panning ratio keeps the number it had. Nothing applies it: the
   // VIEWER's `pan` knob (0.16.3) and the window's `pan` knob (0.16.1) are both gone, and no
   // note this plug-in plays, hands out, or writes into a merged file is widened.

   // ---- the `Global vel` knob of the outgoing MIDI (0.16.1) -------------
   // The velocity ratio this plug-in puts on **every** note it hands out: to its own sound
   // source, to the note output, and into the merged file of DRAG / COPY. It is not part of a
   // project - it is how this person plays, and the settings ini keeps it, like the favourite
   // marks.
   //   velocity: a ratio, 0 .. 4 (= x0 % .. x400 %). 1.0 is where the knob starts and is the
   //             velocity as the file holds it; a note leaves with `ratio` times what the file
   //             wrote, clamped into MIDI's 1 .. 127 - there is no quieter than 1.
   // The panning spread that stood beside it (0.16.1 - 0.16.4) is gone. Its ini line
   // `[midi] pan=` is still read and written so an older settings file survives untouched,
   // but nothing in this build applies it.
   double midiVelRatio() const { // what one note's velocity gets multiplied by
      const double r = _p_vel_out.load();
      return r < 0.0 ? 0.0 : r;
   }
   bool   setMidiVelRatio(double ratio); // false when nothing changed
   double midiPanSpread() const { return _p_pan_out.load(); } // the ini's number, unused

   // ---- asking before a preset is thrown away (0.16.1) -----------------
   // A preset - a note map, a built-in kit, a colour scheme - is work somebody put in, so
   // the x of its row asks first. Kept in the settings ini: whether a person wants to be
   // asked is a habit, not a decision about one song.
   bool confirmPresetDelete() const { return _confirm_delete.load() != 0; }
   void setConfirmPresetDelete(bool on);

   // ---- the favourite patterns of the library --------------------------
   // A star on a LIBRARY row: the pattern is one this user reaches for. The list lives in
   // the settings ini (not in the project), because it is a habit of the person rather than
   // a decision about one song, and the LIBRARY pane can show nothing but these. The ini
   // keeps each one as a path measured from [paths] root - or from [paths] user, for a
   // pattern of the user's own folder - so the marks survive a library that is moved (0.15.2).
   // `_favourites` is what those references come to with the folders in use right now.
   bool isFavourite(const std::wstring &path) const;
   bool toggleFavourite(const std::wstring &path); // true when the row is marked now
   void clearFavourites();
   // a folder of one's own left the list (0.15.3): the stars measured from the folders behind it
   // move up one place, and the stars of that folder itself go with it - ask **before** the new
   // list is set, while the folders in use are still the old ones
   void shiftUserFavourites(size_t removed_index);
   const std::vector<std::wstring> &favourites() const { return _favourites; }

   // ---- the grid the VIEWER's note editor snaps to --------------------
   // Kept with the project: the grid a pattern was written on belongs to that song.
   bool rollSnapOn() const { return _st.roll_snap_on; }
   int  rollSnapDiv() const { return _st.roll_snap_div; }
   void setRollSnap(bool on, int div); // marks the project dirty

   // ---- undo / redo ----------------------------------------------------
   // One step back is the whole arrangement as it stood before the gesture: the clips with
   // the notes they carry, the ids still to hand out and the loop range of the ruler. A note
   // edit hands over a fresh copy (setClipNotes never edits in place), so the clip list
   // really is a snapshot of the notes too. Main thread only, and empty again the moment the
   // host loads a project of its own.
   void pushHistory(const wchar_t *what); // call this **before** the change
   bool undoArrange();                    // false when there is nothing to take back
   bool redoArrange();
   void clearHistory();
   size_t       undoDepth() const { return _undo.size(); }
   size_t       redoDepth() const { return _redo.size(); }
   std::wstring undoLabel() const; // what the next undo would take back
   std::wstring redoLabel() const;

   // ---- the merged file DRAG / COPY hand over --------------------------
   // These two do not want a file to keep: they only need one long enough for the DAW to
   // read it. exportArrangement() remembers every such file, and it goes away as soon as
   // nothing needs it any more - the next hand-over, a drag that ended, or this instance
   // being destroyed. A file written by EXPORT into a folder the user picked is never
   // touched by any of this.
   bool forgetTempFile(const std::wstring &path);
   int  purgeTempFiles(); // what this instance wrote, plus the leftovers of older runs

   // ---- arrangement -----------------------------------------------------
   Arrangement &arrangement() { return _st.arrangement; }
   void arrangementChanged(); // rebuilds the plan + marks the state dirty
   // normalize = false keeps the clip positions as absolute song beats, which is
   // what the host synced playback and the DAW drop need
   bool buildMergedMidi(bool selected_only, MidiData &out, bool normalize = true);
   // writes a merged .mid next to the plug-in data, returns "" on failure
   // `hand_off` = the file is only the vehicle of DRAG / COPY: it is remembered as a
   // temporary file and deleted again once nothing needs it (see forgetTempFile).
   std::wstring exportArrangement(bool selected_only, std::wstring *error = nullptr,
                                  bool hand_off = false);
   std::wstring lastExportPath() const;
   std::wstring exportFolder() const;
   void         setExportFolder(const std::wstring &path); // "" = the default folder

private:
   void applyParamValue(clap_id id, double value);
   // the library root and the folders of one's own a favourite path is measured from, as they
   // are in use, and the ini's references laid out on them
   void favouriteFolders(std::wstring &root, std::vector<UserFolder> &users) const;
   void resolveFavourites();
   // the two halves of an undo / redo step (see HistoryStep above)
   HistoryStep makeHistoryStep() const;
   void        applyHistoryStep(const HistoryStep &step);
   void emitDirtyParams(const clap_output_events_t *out);
   void readHostTransport(const clap_process_t *proc);
   void schedulePreview(uint32_t frames, const clap_output_events_t *out, std::vector<PendingNote> &pend);
   void applyHostEvents(const clap_process_t *proc, std::vector<PendingNote> &pend);
   void flushPending(const clap_audio_buffer_t *buf, std::vector<PendingNote> &pend, uint32_t frames);
   void pushNoteOut(const clap_output_events_t *out, uint32_t frame, int key, int vel, bool on);
   // a single note the gui asked for (clicking a key name in the VIEWER roll)
   void consumePeek(uint32_t frames, const clap_output_events_t *out, std::vector<PendingNote> &pend);
   void setPreviewLabel(const std::wstring &text);
   void stopPreviewNoLock();
   // Should a fresh plan keep the playhead on the beat it stands on? True whenever a preview
   // is sounding at all: moving, muting, selecting, re-typing or turning a velocity of an
   // item, re-pitching a mapping rule, or turning a knob changes **what** plays, not where
   // the listener is. Only taking a new subject (▶ on another pane, a new file) or a fresh
   // press of play starts again from the top (0.15.4 for the arrangement, 0.16.2 for one
   // library pattern, 0.16.3 for the note map: a rule moved while a pattern ran used to send
   // the listener back to its beginning).
   bool previewKeepsPosition() const;

   // the host transport just started or stopped: start / stop the arrangement
   void followHostTransport(const clap_process_t *proc);

   clap_plugin_t *_clap = nullptr;

   HostBridge  _host;
   PluginState _st;

   clap_id _timer_id = CLAP_INVALID_ID;

   std::atomic<bool> _active{false};
   std::atomic<bool> _processing{false};
   std::atomic<bool> _playing{false};
   std::atomic<PreviewSource> _preview_source{PreviewSource::None};
   std::atomic<uint32_t> _params_dirty{0}; // one bit per parameter id

   std::atomic<double> _p_level{0.8};
   std::atomic<int>    _p_loop{1};
   std::atomic<int>    _p_note_out{1};
   std::atomic<int>    _p_snap{1};
   std::atomic<int>    _p_play{0};
   std::atomic<int>    _p_expand{1};
   std::atomic<int>    _p_audio_out{0}; // off by default: the notes leave, not the drums
   std::atomic<int>    _p_follow{1}; // the arrangement follows the DAW transport
   // The knob of the outgoing MIDI (0.16.1), read by the audio thread and written by
   // the gui: the velocity ratio of every note this plug-in sends. It is kept in the
   // settings ini, not in the project. `_p_pan_out` is the ini's old `[midi] pan=` number
   // (0.16.1 - 0.16.4): it is read and written back so an older settings file survives, and
   // nothing applies it any more.
   std::atomic<double> _p_vel_out{1.0};   // 0 .. 4: the ratio on every outgoing note (x100 % starts it)
   std::atomic<double> _p_pan_out{1.0};
   // Does the x of a preset row ask first? (the settings ini's `[general] confirm_delete`)
   std::atomic<int>    _confirm_delete{1};
   std::atomic<double> _preview_bpm_override{0.0};

   TransportMirror _tr;

   // preview plan, swapped between the main thread and the audio thread
   std::mutex                         _plan_mtx;
   std::shared_ptr<const PreviewPlan> _plan_pending;
   std::shared_ptr<const PreviewPlan> _plan_active;
   bool                               _plan_dirty = false;
   std::atomic<double>                _preview_bpm{120.0};
   mutable std::mutex                 _label_mtx;
   std::wstring                       _preview_label;

   // audio thread playhead
   double _play_beat = 0.0;
   size_t _play_cursor = 0;
   double _play_anchor = 0.0;
   std::atomic<int> _reset_beat{0}; // main thread asks the audio thread to rewind (1) or keep its beat (2)
   // ... or to put the head on one beat of the plan (-1 = nobody asked). The VIEWER's bar
   // ruler writes it when a press there says 'play it from here' (0.16.3).
   std::atomic<double> _seek_beat{-1.0};
   // How many clips the arrangement holds, read by the audio thread (it must not touch the
   // clip list itself). An arrangement that has clips but no notes to play - every item
   // muted - is silent, not over: the preview stays armed and starts again where it stood.
   std::atomic<uint32_t> _arrange_clips{0};

   // the beat an arrangement preview starts at (the ARRANGE cursor when the play
   // button was pressed after the arrange area was used), 0 = from its beginning
   std::atomic<double> _preview_start_beat{0.0};
   // true while the host transport drives the playhead: the scheduled beats are
   // then absolute song beats, and a seek (or a DAW loop) simply moves the cursor
   std::atomic<bool> _preview_absolute{false};
   std::atomic<uint32_t> _host_was_playing{0};
   std::atomic<uint32_t> _follow_wanted{0}; // the audio thread asks the main thread
                                            // for an arrangement plan

   DrumSynth _synth;

   // The kit the synth has to play, handed over by the gui thread. The audio thread
   // picks it up at the top of a process() block (it never reads _st.synth itself), so
   // editing the kit while the preview runs cannot race with a render pass.
   std::mutex      _synth_mtx;
   SynthPatch      _synth_pending{};
   std::atomic<bool> _synth_pending_set{false};

   // audio-thread scratch buffers, sized in activate()
   std::vector<PendingNote> _pend;
   std::vector<float>       _scratch;
   uint32_t                 _max_frames     = 1024;
   std::atomic<bool>        _request_stop{false}; // audio thread -> main thread

   // library
   TreeSnapshot _tree;
   std::mutex   _tree_mtx;
   TreeScanner  _scanner;
   std::wstring _scanned_root; // the library folder this scan walked
   // the folders of one's own this scan walked, in the order of the branches (0.15.3). Empty =
   // none was set.
   std::vector<UserFolder> _scanned_users;

   // the user settings ini (root folder, export folder, tempo, synth switch)
   Settings     _settings;
   std::wstring _settings_signature; // what was written last: no needless rewrites
   std::wstring _ini_synth_kit;      // a kit named by the ini, read once its folder is ready
   bool         _settings_failed = false;
   // the favourite patterns of the LIBRARY pane (the `fav=` lines of that ini). Kept apart
   // from _settings so a toggle has one place to write, and the ini stays the store.
   std::vector<std::wstring> _favourites;

   std::unordered_map<std::wstring, std::shared_ptr<const MidiData>> _midi_cache;
   std::wstring _viewer_path;

   // A single note the gui thread asked for (clicking a key name in the roll).
   // The audio thread consumes the sequence number, so nothing is locked here.
   std::atomic<uint32_t> _peek_seq{0};
   std::atomic<int>      _peek_key{0};
   std::atomic<int>      _peek_vel{0};
   std::atomic<uint32_t> _peek_frames{0}; // how long the note may sound (ms)
   uint32_t              _peek_seen  = 0;  // audio thread: the last seq it ate
   // audio thread: the note-off of a peek that did not fit into this block
   uint32_t              _peek_off_left = 0;
   int                   _peek_off_key  = 0;
   int                   _peek_off_vel  = 0;

   // The keys heard on the input, oldest first. The audio thread only ever moves
   // _heard_head, the gui thread only _heard_tail, so the ring needs no lock. A note that
   // does not fit (the gui has not looked for 256 notes' worth) is simply not flashed.
   static constexpr uint32_t kHeardRing = 256; // a power of two
   uint8_t               _heard_ring[kHeardRing] = {};
   std::atomic<uint32_t> _heard_head{0};
   std::atomic<uint32_t> _heard_tail{0};

   Gui        *_gui         = nullptr;
   std::wstring _last_export;
   std::wstring _drag_file;

   // The undo / redo stacks, oldest first. How deep they go is a matter of memory: a step
   // is a clip list with shared note data, not a copy of every note, so a long session of
   // edits costs little and 80 steps is more than a gesture can need.
   static constexpr size_t kHistoryDepth = 80;
   std::vector<HistoryStep> _undo;
   std::vector<HistoryStep> _redo;

   // The merged files this instance wrote for DRAG / COPY. They are deleted as soon as
   // nothing reads them any more; the list is what makes that possible without guessing
   // which file the DAW was handed last.
   std::vector<std::wstring> _temp_files;
};

// every clap thunk recovers its instance through this helper
inline Plugin *self(const clap_plugin_t *p) { return static_cast<Plugin *>(p->plugin_data); }

// extension tables, defined in the plug-in translation units
extern const clap_plugin_audio_ports_t   kAudioPortsExt;
extern const clap_plugin_note_ports_t    kNotePortsExt;
extern const clap_plugin_params_t        kParamsExt;
extern const clap_plugin_state_t         kStateExt;
extern const clap_plugin_timer_support_t kTimerExt;
extern const clap_plugin_gui_t           kGuiExt;



} // namespace tmv
