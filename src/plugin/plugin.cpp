// Plug-in instance: life cycle, ports, process(), transport and preview engine.
#include "plugin/plugin.h"

#include <algorithm>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "port/port.h" // the file / folder calls of the temp and settings folders
#include "port/os.h"   // the current directory, and what the desktop can show

#include "gui/gui.h"
#include "core/naming.h" // the name, the folders, the environment overrides

namespace tmv {

// defined further down (it sits with the preset helpers): creates a folder when it is
// not there yet. init() needs it to register the "Default" / "Standard" presets.
static bool ensureDir(const std::wstring &dir);
namespace {

bool CLAP_ABI thInit(const clap_plugin_t *p) { return self(p)->init(); }
void CLAP_ABI thDestroy(const clap_plugin_t *p) {
   Plugin *plugin = self(p);
   if (plugin)
      delete plugin;
}

bool CLAP_ABI thActivate(const clap_plugin_t *p, double sr, uint32_t min_frames, uint32_t max_frames) {
   return self(p)->activate(sr, min_frames, max_frames);
}

void CLAP_ABI thDeactivate(const clap_plugin_t *p) { self(p)->deactivate(); }

bool CLAP_ABI thStartProcessing(const clap_plugin_t *p) { return self(p)->startProcessing(); }

void CLAP_ABI thStopProcessing(const clap_plugin_t *p) { self(p)->stopProcessing(); }

void CLAP_ABI thReset(const clap_plugin_t *p) { self(p)->reset(); }

clap_process_status CLAP_ABI thProcess(const clap_plugin_t *p, const clap_process_t *proc) {
   return self(p)->process(proc);
}

const void *CLAP_ABI thGetExtension(const clap_plugin_t *p, const char *id) { return self(p)->getExtension(id); }

void CLAP_ABI thOnMainThread(const clap_plugin_t *p) { self(p)->onMainThread(); }

// ---- audio ports -----------------------------------------------------------
uint32_t CLAP_ABI apCount(const clap_plugin_t *, bool is_input) { return is_input ? 0u : 1u; }

bool CLAP_ABI apGet(const clap_plugin_t *, uint32_t index, bool is_input, clap_audio_port_info_t *info) {
   if (is_input || index != 0 || !info)
      return false;
   std::memset(info, 0, sizeof(*info));
   info->id           = 1;
   info->flags        = CLAP_AUDIO_PORT_IS_MAIN;
   info->channel_count = 2;
   info->port_type    = CLAP_PORT_STEREO;
   info->in_place_pair = CLAP_INVALID_ID;
   std::strncpy(info->name, "Preview (stereo)", CLAP_NAME_SIZE - 1);
   return true;
}

// ---- note ports ------------------------------------------------------------
uint32_t CLAP_ABI npCount(const clap_plugin_t *, bool is_input) { return is_input ? 1u : 1u; }

bool CLAP_ABI npGet(const clap_plugin_t *, uint32_t index, bool is_input, clap_note_port_info_t *info) {
   if (index != 0 || !info)
      return false;
   std::memset(info, 0, sizeof(*info));
   info->id                = 1;
   info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
   info->preferred_dialect  = CLAP_NOTE_DIALECT_CLAP;
   std::strncpy(info->name, is_input ? "Notes in" : "Notes out (preview)", CLAP_NAME_SIZE - 1);
   return true;
}

// ---- timer -----------------------------------------------------------------
void CLAP_ABI thOnTimer(const clap_plugin_t *p, clap_id id) { self(p)->onTimer(id); }

} // namespace

const clap_plugin_audio_ports_t kAudioPortsExt = {&apCount, &apGet};
const clap_plugin_note_ports_t kNotePortsExt   = {&npCount, &npGet};
const clap_plugin_timer_support_t kTimerExt    = {&thOnTimer};

// ------------------------------------------------------------------ host glue
void HostBridge::bind(const clap_host_t *h) {
   host = h;
   if (!h)
      return;
   auto ext = [h](const char *id) { return h->get_extension ? h->get_extension(h, id) : nullptr; };

   log          = static_cast<const clap_host_log_t *>(ext(CLAP_EXT_LOG));
   timer        = static_cast<const clap_host_timer_support_t *>(ext(CLAP_EXT_TIMER_SUPPORT));
   params       = static_cast<const clap_host_params_t *>(ext(CLAP_EXT_PARAMS));
   state        = static_cast<const clap_host_state_t *>(ext(CLAP_EXT_STATE));
   gui          = static_cast<const clap_host_gui_t *>(ext(CLAP_EXT_GUI));
   note_ports   = static_cast<const clap_host_note_ports_t *>(ext(CLAP_EXT_NOTE_PORTS));
   audio_ports  = static_cast<const clap_host_audio_ports_t *>(ext(CLAP_EXT_AUDIO_PORTS));
}

void HostBridge::note(const char *msg) const {
   if (log && log->log)
      log->log(host, CLAP_LOG_INFO, msg);
   else
      OutputDebugStringA(msg);
}

void HostBridge::warn(const char *msg) const {
   if (log && log->log)
      log->log(host, CLAP_LOG_WARNING, msg);
   else
      OutputDebugStringA(msg);
}

// ------------------------------------------------------------------ instance
Plugin::Plugin(const clap_host_t *host) {
   _host.bind(host);

   _clap = new clap_plugin_t();
   std::memset(_clap, 0, sizeof(*_clap));
   _clap->desc             = pluginDescriptor();
   _clap->plugin_data      = this;
   _clap->init             = &thInit;
   _clap->destroy          = &thDestroy;
   _clap->activate         = &thActivate;
   _clap->deactivate       = &thDeactivate;
   _clap->start_processing = &thStartProcessing;
   _clap->stop_processing  = &thStopProcessing;
   _clap->reset            = &thReset;
   _clap->process          = &thProcess;
   _clap->get_extension    = &thGetExtension;
   _clap->on_main_thread   = &thOnMainThread;

   _st.setColorIndex(_st.color_index);
   _p_level.store(_st.preview_level);
   _p_loop.store(_st.preview_loop ? 1 : 0);
   _p_note_out.store(_st.note_out ? 1 : 0);
   _p_expand.store(_st.expand_repeats ? 1 : 0);
   _p_audio_out.store(_st.audio_out ? 1 : 0);
   _p_follow.store(_st.follow_host ? 1 : 0);
   _preview_bpm_override.store(_st.preview_bpm > 0.0 ? _st.preview_bpm : 0.0);
   _st.arrangement.snap_beats = snapBeats();
}

Plugin::~Plugin() {
   unregisterTimer();
   _scanner.wait();
   if (_gui) {
      Gui *gui = _gui;
      _gui     = nullptr;
      delete gui;
   }
   // The merged file DRAG / COPY wrote is not wanted after this instance is gone: the DAW
   // has read it during the drop, or the clipboard entry died with the process. Anything the
   // user wrote out with EXPORT on purpose stays where it was written.
   for (const std::wstring &f : _temp_files)
      DeleteFileW(f.c_str());
   _temp_files.clear();
   delete _clap;
   _clap = nullptr;
}

bool Plugin::init() {
   if (!_clap || !_host.host)
      return false;

   log(CLAP_LOG_INFO, "init, plug-in folder: %s", utf8FromWide(pluginDirectory()).c_str());

   // the ini file carries the settings that must survive a fresh plug-in instance:
   // the MIDI library folder, the export folder, the preview tempo and the switch
   // for the built-in synth. A project state loaded later overrides them.
   loadSettingsFile();

   // The merged file DRAG / COPY hand over to the DAW is a vehicle, not a keepsake. What an
   // earlier session of this tool left in its own temp folder goes away here, before a new
   // one can be written - which is what stops that folder from filling up over a year of
   // sessions. A folder the user picked as the export destination is never swept.
   purgeTempFiles();

   const std::wstring root = resolveRootFolder();
   if (root.empty())
      log(CLAP_LOG_WARNING, "no MIDI library folder was found, use the Browse button");
   else
      rescanRoot();

   // The colour scheme this build paints with and the kit it plays are written into
   // the preset folders when they are not there yet. That is what puts "Default" and
   // "Standard" in the lists of the settings pop-up and the SYNTH pop-up: both are a
   // preset like any other one, they can be looked at, copied and edited by hand.
   {
      std::wstring perr;
      if (!ensureDir(themePresetFolder()) && !ensureDir(themePresetDir()))
         log(CLAP_LOG_WARNING, "settings: the colour scheme folder could not be created");
      else if (ensureDefaultThemePreset(&perr))
         log(CLAP_LOG_INFO, "settings: the colour scheme folder holds \"Default\" (%s)",
             utf8FromWide(themePresetFolder()).c_str());
      else
         log(CLAP_LOG_WARNING, "settings: %s", utf8FromWide(perr).c_str());

      if (ensureDir(synthPresetFolder()) || ensureDir(synthPresetDir())) {
         perr.clear();
         if (ensureStandardSynthPreset(&perr))
            log(CLAP_LOG_INFO, "synth: the kit folder holds \"Standard\" (%s)",
                utf8FromWide(synthPresetFolder()).c_str());
         else
            log(CLAP_LOG_WARNING, "synth: %s", utf8FromWide(perr).c_str());
      }

      // The note map that ships with the tool: the keys a Toontrack library writes its
      // patterns with, laid onto General MIDI. It lands in the map folder as an ordinary
      // preset - the map list of the NOTE MAP tab picks it up, and a person can edit it,
      // keep it or delete it. Only a folder without that file gets it written, so nothing
      // of a hand made map is ever stepped on.
      if (ensureDir(noteMapPresetFolder()) || ensureDir(noteMapPresetDir())) {
         perr.clear();
         if (ensureFactoryNoteMapPresets(noteMapPresetFolder(), &perr))
            log(CLAP_LOG_INFO, "note map: the map folder holds the built-in maps (%s)",
                utf8FromWide(noteMapPresetFolder()).c_str());
         else
            log(CLAP_LOG_WARNING, "note map: %s", utf8FromWide(perr).c_str());
      }

      // The settings file asked for a kit of another name: read that preset now, when
      // its folder is known to exist. The standard kit needs nothing - the state
      // already holds it.
      if (!_ini_synth_kit.empty()) {
         perr.clear();
         if (loadSynthPreset(_ini_synth_kit, &perr))
            log(CLAP_LOG_INFO, "settings: the kit in use is \"%s\"", utf8FromWide(_st.synth_preset).c_str());
         else
            log(CLAP_LOG_WARNING, "settings: the kit \"%s\" could not be read: %s",
                utf8FromWide(_ini_synth_kit).c_str(), utf8FromWide(perr).c_str());
         _ini_synth_kit.clear();
      }
   }

   if (_host.params && _host.params->rescan)
      _host.params->rescan(_host.host, CLAP_PARAM_RESCAN_INFO | CLAP_PARAM_RESCAN_VALUES);
   return true;
}

bool Plugin::activate(double sample_rate, uint32_t min_frames, uint32_t max_frames) {
   (void)min_frames;
   if (sample_rate <= 0.0)
      sample_rate = 48000.0;
   if (max_frames < 16)
      max_frames = 16;
   _max_frames     = max_frames;
   _scratch.resize(size_t(max_frames) * 2, 0.0f);
   _pend.reserve(size_t(max_frames) + 512);

   _tr.rate.store(uint32_t(sample_rate + 0.5));
   _synth.setSampleRate(sample_rate);
   _synth.setLevel(float(_p_level.load()));
   // The kit: which note plays which sound, and how the whole kit is shaped. Not
   // activated yet means no audio, so this is the only place (besides the hand-off in
   // process()) where the synth is told what to play.
   _synth.setPatch(_st.synth);
   _play_beat   = 0.0;
   _play_cursor = 0;
   _active.store(true);
   return true;
}

void Plugin::deactivate() {
   _active.store(false);
   _processing.store(false);
   _playing.store(false);
   _p_play.store(0);
   _synth.allOff();
}

bool Plugin::startProcessing() {
   _processing.store(true);
   // the follow state has to be re-evaluated with the first process() call
   _host_was_playing.store(0);
   _follow_wanted.store(0);
   return true;
}

void Plugin::stopProcessing() {
   _processing.store(false);
   _playing.store(false);
   _p_play.store(0);
   _host_was_playing.store(0);
   _follow_wanted.store(0);
   _synth.allOff();
}

void Plugin::reset() {
   _synth.allOff();
   _play_cursor = 0;
   _play_beat   = 0.0;
}

const void *Plugin::getExtension(const char *id) {
   if (!id)
      return nullptr;
   if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0)
      return &kAudioPortsExt;
   if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0)
      return &kNotePortsExt;
   if (std::strcmp(id, CLAP_EXT_PARAMS) == 0)
      return &kParamsExt;
   if (std::strcmp(id, CLAP_EXT_STATE) == 0)
      return &kStateExt;
   if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0)
      return &kTimerExt;
   if (std::strcmp(id, CLAP_EXT_GUI) == 0)
      return &kGuiExt;
   return nullptr;
}

void Plugin::onMainThread() {
   // The host started playing while the arrangement plan was not the absolute one:
   // build it here (parsing files must not happen on the audio thread).
   if (_follow_wanted.exchange(0) != 0) {
      if (!_st.arrangement.clips.empty()) {
         setPreviewTarget(PreviewSource::Arrangement, std::wstring());
         if (!_playing.load())
            setPreviewPlaying(true);
      }
   }
   if (pollTreeScan())
      return; // pollTreeScan already repaints
   invalidate();
}

// ------------------------------------------------------------------ host info
void Plugin::log(int severity, const char *fmt, ...) {
   char buffer[1024];
   va_list ap;
   va_start(ap, fmt);
   std::vsnprintf(buffer, sizeof(buffer), fmt, ap);
   va_end(ap);

   if (_host.host && _host.log && _host.log->log)
      _host.log->log(_host.host, severity, buffer);
   else
      OutputDebugStringA(buffer);
}

void Plugin::logW(int severity, const std::wstring &text) {
   if (text.empty())
      return;
   log(severity, "%s", utf8FromWide(text).c_str());
}

void Plugin::markDirty() {
   if (_host.host && _host.state && _host.state->mark_dirty)
      _host.state->mark_dirty(_host.host);
}

void Plugin::requestCallback() {
   if (_host.host && _host.host->request_callback)
      _host.host->request_callback(_host.host);
}

void Plugin::requestProcess() {
   if (_host.host && _host.host->request_process)
      _host.host->request_process(_host.host);
}

// ------------------------------------------------------------------ gui / timer
void Plugin::attachGui(Gui *gui) {
   _gui = gui;
   if (gui) {
      registerTimer();
      if (_tree.nodes.empty() && !_scanner.running())
         rescanRoot();
   } else {
      // the host tears the gui down through attachGui(nullptr) first: release the
      // repaint timer here, otherwise it would be re-registered below
      unregisterTimer();
   }
   invalidate();
}

void Plugin::detachGui(Gui *gui) {
   if (_gui == gui)
      _gui = nullptr;
   unregisterTimer();
}

void Plugin::invalidate() {
   if (_gui)
      _gui->invalidate();
}

bool Plugin::requestHostGuiShow() {
   if (_host.host && _host.gui && _host.gui->request_show)
      return _host.gui->request_show(_host.host);
   return false;
}

void Plugin::requestHostGuiHide() {
   if (_host.host && _host.gui && _host.gui->request_hide)
      _host.gui->request_hide(_host.host);
}

void Plugin::registerTimer() {
   if (_timer_id != CLAP_INVALID_ID || !_host.host || !_host.timer || !_host.timer->register_timer)
      return;
   clap_id id = CLAP_INVALID_ID;
   if (_host.timer->register_timer(_host.host, 33, &id))
      _timer_id = id;
}

void Plugin::unregisterTimer() {
   if (_timer_id == CLAP_INVALID_ID)
      return;
   if (_host.host && _host.timer && _host.timer->unregister_timer)
      _host.timer->unregister_timer(_host.host, _timer_id);
   _timer_id = CLAP_INVALID_ID;
}

void Plugin::onTimer(clap_id id) {
   if (id != _timer_id)
      return;
   if (pollTreeScan())
      return;
   if (_request_stop) {
      _request_stop = false;
      setPreviewPlaying(false);
   }
   invalidate();
}

// ------------------------------------------------------------------ audio
void Plugin::readHostTransport(const clap_process_t *proc) {
   const clap_event_transport_t *t = proc->transport;
   if (!t) {
      _tr.host_playing.store(0);
      return;
   }
   _tr.flags.store(t->flags);
   if (t->flags & CLAP_TRANSPORT_HAS_TEMPO)
      _tr.tempo.store(t->tempo);
   if (t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE)
      _tr.beats.store(double(t->song_pos_beats) / double(CLAP_BEATTIME_FACTOR));
   if (t->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE)
      _tr.tsig.store(uint32_t(t->tsig_num) | (uint32_t(t->tsig_denom) << 16));
   _tr.bar.store(uint32_t(t->bar_number));
   _tr.host_playing.store((t->flags & CLAP_TRANSPORT_IS_PLAYING) ? 1u : 0u);
}

// HOST SYNC: the DAW transport starts and stops the arrangement. The beats of the
// absolute plan are song beats, so the arrange playhead and the DAW playhead are
// the same position - which is what makes the two views agree while the DAW runs.
void Plugin::followHostTransport(const clap_process_t *proc) {
   const clap_event_transport_t *t = proc ? proc->transport : nullptr;
   const bool playing   = t && (t->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
   const bool has_beats = t && (t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0;

   const uint32_t now = playing ? 1u : 0u;
   const uint32_t was = _host_was_playing.exchange(now);
   if (was == now || !_st.follow_host)
      return;

   if (!playing) {
      // The DAW stopped: stop the host driven preview with it. A preview that was
      // started by hand is left alone.
      if (_preview_absolute.load() && _playing.load()) {
         _playing.store(false);
         _p_play.store(0);
         _params_dirty.fetch_or(1u << (PARAM_PREVIEW_PLAY - 1));
         invalidate();
      }
      return;
   }

   if (_st.arrangement.clips.empty() || !has_beats)
      return;

   std::shared_ptr<const PreviewPlan> plan;
   {
      std::lock_guard<std::mutex> lk(_plan_mtx);
      plan = _plan_active ? _plan_active : _plan_pending;
   }
   const bool ready = plan && !plan->events.empty() && _preview_absolute.load()
                      && _preview_source.load() == PreviewSource::Arrangement;
   if (ready) {
      _reset_beat.store(1);
      _playing.store(true);
      _p_play.store(1);
      _params_dirty.fetch_or(1u << (PARAM_PREVIEW_PLAY - 1));
      log(CLAP_LOG_DEBUG, "host transport took over the arrangement at beat %.2f", _tr.beats.load());
      if (_host.host && _host.host->request_process)
         _host.host->request_process(_host.host);
      return;
   }

   // The plan has to be rebuilt (a file was shown, or HOST SYNC was just turned
   // on): do it on the main thread, the audio thread must not touch the disk.
   _follow_wanted.store(1);
   if (_host.host && _host.host->request_callback)
      _host.host->request_callback(_host.host);
}

void Plugin::applyHostEvents(const clap_process_t *proc, std::vector<PendingNote> &pend) {
   const clap_input_events_t *in = proc->in_events;
   if (!in || !in->size || !in->get)
      return;

   // A note the host plays is heard: it lights its row in the VIEWER and it sounds on
   // the built-in synth. It also goes back out through the note output, so a DAW that
   // routes its keyboard through this plug-in can drive another instrument with it -
   // the same NOTES OUT switch the preview notes obey, and the key stays as it arrived
   // (a note map shapes what this plug-in plays itself, not what passes through).
   const clap_output_events_t *out = proc->out_events;
   const bool                  thru = out != nullptr && noteOutEnabled();

   const uint32_t count  = in->size(in);
   const uint32_t frames = proc->frames_count;
   for (uint32_t i = 0; i < count; ++i) {
      const clap_event_header_t *h = in->get(in, i);
      if (!h)
         continue;
      const uint32_t frame = h->time < frames ? h->time : (frames ? frames - 1 : 0);
      if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
         continue;

      switch (h->type) {
         case CLAP_EVENT_NOTE_ON: {
            const clap_event_note_t *e = reinterpret_cast<const clap_event_note_t *>(h);
            if (e->key < 0)
               break;
            const int vel = std::max(1, std::min(127, int(e->velocity * 127.0 + 0.5)));
            pend.push_back(PendingNote{frame, true, int(e->key), vel});
            noteHeard(int(e->key)); // the VIEWER lights the row this key belongs to
            if (thru)
               pushNoteOut(out, frame, int(e->key), vel, true);
            break;
         }
         case CLAP_EVENT_NOTE_OFF:
         case CLAP_EVENT_NOTE_CHOKE:
         case CLAP_EVENT_NOTE_END: {
            const clap_event_note_t *e = reinterpret_cast<const clap_event_note_t *>(h);
            if (e->key < 0)
               break;
            pend.push_back(PendingNote{frame, false, int(e->key), 0});
            if (thru)
               pushNoteOut(out, frame, int(e->key), 0, false);
            break;
         }
         case CLAP_EVENT_MIDI: {
            const clap_event_midi_t *m = reinterpret_cast<const clap_event_midi_t *>(h);
            const uint8_t            hi = m->data[0] & 0xF0;
            if (hi == 0x90 && m->data[2] > 0) {
               pend.push_back(PendingNote{frame, true, int(m->data[1]), int(m->data[2])});
               noteHeard(int(m->data[1]));
               if (thru)
                  pushNoteOut(out, frame, int(m->data[1]), int(m->data[2]), true);
            }
            else if (hi == 0x80 || (hi == 0x90 && m->data[2] == 0)) {
               pend.push_back(PendingNote{frame, false, int(m->data[1]), 0});
               if (thru)
                  pushNoteOut(out, frame, int(m->data[1]), 0, false);
            }
            break;
         }
         case CLAP_EVENT_PARAM_VALUE: {
            const clap_event_param_value_t *v = reinterpret_cast<const clap_event_param_value_t *>(h);
            applyParamValue(v->param_id, v->value);
            break;
         }
         case CLAP_EVENT_TRANSPORT: {
            const clap_event_transport_t *t = reinterpret_cast<const clap_event_transport_t *>(h);
            _tr.flags.store(t->flags);
            if (t->flags & CLAP_TRANSPORT_HAS_TEMPO)
               _tr.tempo.store(t->tempo);
            if (t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE)
               _tr.beats.store(double(t->song_pos_beats) / double(CLAP_BEATTIME_FACTOR));
            _tr.host_playing.store((t->flags & CLAP_TRANSPORT_IS_PLAYING) ? 1u : 0u);
            break;
         }
         default:
            break;
      }
   }
}

// A key the host just played. The audio thread leaves nothing behind but a byte in a ring:
// the gui picks it up on its next timer tick and lights the VIEWER row of that key.
void Plugin::noteHeard(int key) {
   if (key < 0 || key > 127)
      return;
   const uint32_t head = _heard_head.load(std::memory_order_relaxed);
   const uint32_t tail = _heard_tail.load(std::memory_order_acquire);
   if (head - tail >= kHeardRing)
      return; // the gui has not looked for 256 notes' worth: this one is not flashed
   _heard_ring[head & (kHeardRing - 1)] = uint8_t(key);
   _heard_head.store(head + 1, std::memory_order_release);
}

// The keys heard since the last call, oldest first. Returns how many were taken.
int Plugin::takeHeardKeys(int *keys, int max) {
   if (!keys || max <= 0)
      return 0;
   const uint32_t head = _heard_head.load(std::memory_order_acquire);
   uint32_t       tail = _heard_tail.load(std::memory_order_relaxed);
   int            n    = 0;
   while (tail != head && n < max) {
      keys[n++] = int(_heard_ring[tail & (kHeardRing - 1)]);
      ++tail;
   }
   _heard_tail.store(tail, std::memory_order_release);
   return n;
}

void Plugin::pushNoteOut(const clap_output_events_t *out, uint32_t frame, int key, int vel, bool on) {
   if (!out || !out->try_push)
      return;
   clap_event_note_t e;
   std::memset(&e, 0, sizeof(e));
   e.header.size     = sizeof(e);
   e.header.time     = frame;
   e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
   e.header.type     = uint16_t(on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF);
   e.note_id         = -1;
   e.port_index      = 0;
   e.channel         = 9; // GM percussion map, the library is drum material
   e.key             = int16_t(std::max(0, std::min(127, key)));
   e.velocity        = on ? std::max(1, std::min(127, vel)) / 127.0 : 0.0;
   out->try_push(out, &e.header);
}

// A beat position measured from the beginning of a repeating span, folded back into that
// span (0 .. span). The loop range of the ARRANGE view is such a span: a DAW position that
// has run past the right hand end of the band comes back at its left one.
static double wrappedInto(double x, double span) {
   if (!(span > 0.0))
      return 0.0;
   double v = std::fmod(x, span);
   if (v < 0.0)
      v += span;
   return v;
}

// The loop band of the ARRANGE view is a cycle the arrangement joins **after** it has played
// what stands before it: a position in front of the band is taken as it is, and only a
// position past the right hand end comes back at the left one. Folding every position into
// the band (what wrappedInto alone does) throws the head of the arrangement away - pressing
// ▶ with the band on would then play the band and nothing else.
static double bandPass(double x, double lfrom, double lto) {
   if (!(lto > lfrom) || x < lto)
      return x;
   return lfrom + wrappedInto(x - lfrom, lto - lfrom);
}

// One note's force as it leaves the plug-in (0.16.1): the velocity the file holds, times the
// ratio of the window's velocity knob. MIDI has no silence in a note-on - a 0 reads as a
// note-off - so the bottom stays at 1 however far the knob is turned down.
static int scaledVelocity(int vel, double ratio) {
   const int base = std::max(0, std::min(127, vel));
   if (ratio == 1.0)
      return std::max(1, base);
   return std::max(1, std::min(127, int(double(base) * ratio + 0.5)));
}

void Plugin::schedulePreview(uint32_t frames, const clap_output_events_t *out, std::vector<PendingNote> &pend) {
   std::shared_ptr<const PreviewPlan> plan;
   {
      std::lock_guard<std::mutex> lk(_plan_mtx);
      plan = _plan_active;
   }
   if (!plan || plan->events.empty() || plan->length_beats <= 0.0) {
      // An arrangement whose clips are all muted holds no note at all, which is silence and
      // not the end of a pass: the preview stays armed and the playhead stays on its beat, so
      // un-muting puts the sound back at the very place it was taken away from instead of
      // leaving the arrangement unplayable until ▶ is pressed a second time.
      if (_preview_source.load() == PreviewSource::Arrangement && _arrange_clips.load() > 0)
         return;
      _playing.store(false);
      _p_play.store(0);
      return;
   }

   const double   len   = plan->length_beats;
   const double   sr    = _tr.rate.load() > 0 ? double(_tr.rate.load()) : 48000.0;
   const uint32_t flags = _tr.flags.load();

   // Whose clock moves the playhead. A DAW that runs with HOST SYNC on hands over its
   // own absolute song position: that position is the DAW's, together with its loops,
   // its seeks and its bar ends, and the beats of the plan are song beats.
   const bool follow_host = (flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0 && _tr.hostPlaying();

   // The loop window of the plan: the loop range of the ARRANGE view, switched on.
   // Playback then wraps at the right hand end of the range and starts over at its left
   // one, while the beats of the plan stay arrange beats - so the playhead on screen
   // stays where the range is drawn. Without a window the whole plan is the loop, which
   // is what a single library file has always done.
   //
   // This holds for **both** clocks: the band was drawn in this window, and the
   // arrangement has to keep playing it. So a DAW that runs the transport with HOST SYNC
   // on is folded into the band as well (wrappedInto below) instead of being followed
   // out past its right hand end into silence. A DAW loop or a seek that lands inside
   // the band is read as the jump it is and followed from there; the plug-in never asks
   // to sleep while a range is looping.
   const bool     windowed_raw = plan->hasLoop();
   const double   lfrom        = windowed_raw ? std::max(0.0, plan->loop_from_beat) : 0.0;
   const double   lto          = windowed_raw ? std::min(len, plan->loop_to_beat) : len;
   // A range that the arrangement cannot fill (its left end past the end of the material)
   // is no window at all: taking it as one would make the pass shorter than the wrap point
   // and the playhead would never get anywhere.
   const bool     windowed     = windowed_raw && (lto > lfrom + 1e-9);

   // The tempo the preview runs at: an explicit user override always wins, else the
   // host tempo while the host is playing, else the tempo of the material itself.
   const double over = _preview_bpm_override.load();
   double       bpm  = over > 1.0 ? over : _preview_bpm.load();
   if (over <= 1.0 && follow_host && (flags & CLAP_TRANSPORT_HAS_TEMPO) && _tr.tempo.load() > 1.0)
      bpm = _tr.tempo.load();
   if (bpm <= 1.0)
      bpm = _st.arrangement.bpm_fallback > 1.0 ? _st.arrangement.bpm_fallback : 120.0;

   const double beats_per_frame = (bpm / 60.0) / sr;
   if (beats_per_frame <= 0.0)
      return;

   if (const int reset = _reset_beat.exchange(0); reset != 0) {
      _play_anchor = _tr.beats.load();

      // Where the playhead starts. The host transport drives it while the DAW runs;
      // when our own play button armed the preview it starts at the beat the gui
      // handed over - the ARRANGE cursor. A preview of a single library file keeps
      // its start beat at 0, so it still begins at its own beginning. A switched on
      // loop range does not move the start: the arrangement plays from where it stands
      // and joins the band when it reaches the band's right hand end.
      double start = std::max(0.0, std::min(len, _preview_start_beat.load()));
      if (reset == kPreviewKeep) {
         // The plan was rebuilt under a playhead that was already running: an item was moved,
         // muted, selected, cut, re-typed, its velocity turned, the loop band dragged. None of
         // that says "begin again", so the beat stays the one the head stands on - only clamped
         // into a plan that may have become shorter, and folded into a loop window that may have
         // been switched on or resized under it. The cursor into the (new) event list is looked
         // up below, exactly like a rewind does.
         double at = std::max(0.0, std::min(len, _play_beat));
         if (windowed)
            at = bandPass(at, lfrom, lto);
         _play_beat = at;
         // A relative plan is still read off the host's position, so the anchor moves with the
         // kept beat: the next block sees the same beat and does not treat it as a seek.
         if (!_preview_absolute)
            _play_anchor = _tr.beats.load() - at;
      } else if (_preview_absolute && _tr.hostPlaying()) {
         // the host drives the playhead: start at the transport position. With a band
         // switched on, a position that has run past the band comes back at its left end
         // - the range the arrangement loops in, whichever clock is running
         // (see windowed above) - while a position in front of the band is played.
         double hb = windowed ? bandPass(std::max(0.0, _tr.beats.load()), lfrom, lto)
                              : std::max(0.0, std::min(len, _tr.beats.load()));
         _play_beat = hb;
      } else if (_tr.hostPlaying()) {
         // relative beats and the DAW running: the position folds into the plan, so
         // the playhead is taken from the transport instead of a fixed start
         _play_beat = 0.0;
      } else {
         _play_beat = start;
      }
      _play_cursor = 0;
      while (_play_cursor < plan->events.size() && plan->events[_play_cursor].beat < _play_beat)
         ++_play_cursor;

      _tr.preview_beat.store(_play_beat);
   }

   // The gui asked for one beat of the plan (0.16.3: a press on the VIEWER's bar ruler says
   // 'play it from here'). That is neither a rewind nor a rebuild - it says where the
   // listener stands now - so it is applied after the reset above and wins over it. A loop
   // range that is switched on folds the asked beat into the band, exactly as a rewind does,
   // and a relative plan re-anchors so the following block reads that beat instead of taking
   // it for a seek of the DAW.
   if (const double want = _seek_beat.exchange(-1.0); want >= 0.0) {
      double at = std::max(0.0, std::min(len, want));
      if (windowed)
         at = bandPass(at, lfrom, lto);
      _play_beat = at;
      _play_cursor = 0;
      while (_play_cursor < plan->events.size() && plan->events[_play_cursor].beat < _play_beat)
         ++_play_cursor;
      if (!_preview_absolute)
         _play_anchor = _tr.beats.load() - at;
      _tr.preview_beat.store(_play_beat);
      log(CLAP_LOG_INFO, "preview seek: the playhead stands on beat %.2f now", at);
   }

   double advance = 0.0;
   if (follow_host) {
      // absolute mode: the beats of the plan ARE the song beats, so the host
      // position is used as it is (clamped at the end of the arrangement).
      // relative mode: the host position is folded into the preview length, the
      // preview then loops with the host.
      // A switched on loop range folds one step further, but only **past the band**: a
      // position in front of the band is played as it is (the head of the arrangement
      // first), and only one that has run past the band's right hand end comes back at its
      // left one. The fold makes the step from the right hand end of the band back to its
      // left one look like the end of a pass rather than a seek, while a DAW loop or seek
      // that lands inside the band stays a jump.
      // The fold happens on the **raw** position: a DAW that runs on past the end of the
      // arrangement keeps travelling inside the band that way. Folding a position that was
      // clamped to the end of the arrangement first would park the playhead there and
      // leave the range silent - which is the very thing this is meant to prevent.
      double hb = 0.0;
      if (windowed)
         hb = bandPass(_preview_absolute ? std::max(0.0, _tr.beats.load())
                                         : std::fmod(_tr.beats.load() - _play_anchor, len),
                       lfrom, lto);
      else if (_preview_absolute)
         hb = std::max(0.0, std::min(len, _tr.beats.load()));
      else
         hb = std::fmod(std::fmod(_tr.beats.load() - _play_anchor, len) + len, len);
      // The cycle this pass runs on: the range when there is one, the plan otherwise.
      const double cycle = windowed ? (lto - lfrom) : len;
      double       delta = hb - _play_beat;
      if (delta < 0.0 && (windowed || !_preview_absolute))
         delta += cycle; // the fold of a pass that just ended, not a seek

      const double slack = beats_per_frame * double(frames) + 0.5;
      if (delta >= -1e-9 && delta <= slack) {
         advance = std::max(0.0, delta);
      } else {
         // the host seeked, or a DAW loop jumped back: reposition the cursor, do
         // not replay (or swallow) everything in between
         _play_cursor = 0;
         while (_play_cursor < plan->events.size() && plan->events[_play_cursor].beat < hb)
            ++_play_cursor;
         _play_beat = hb;
         _tr.preview_beat.store(_play_beat);
         return;
      }
   } else {
      advance = beats_per_frame * double(frames);
   }

   _tr.preview_length.store(len);

   const double vstart = _play_beat; // beat of the first sample of this block
   double       vbase  = 0.0;        // added once per loop
   double       from   = _play_beat;
   size_t       cur    = _play_cursor;
   // Repeating. With a loop range switched on the range is the cycle: a pass that
   // reaches its right hand end jumps back to the left one - on either clock, since a
   // DAW that drives the transport with HOST SYNC on is folded into the band above.
   // Without a range, what decides is **whose clock is moving the playhead**, not which
   // switch happens to be on: with HOST SYNC switched on but the DAW standing still, ▶
   // runs our own clock over arrange coordinates - and a plan that stopped at its end
   // would not be a loop at all. Only a DAW that actually drives the timeline in
   // absolute beats, with no range switched on, is left to run out by itself.
   const bool   absolute     = _preview_absolute;      // plan beats are song beats
   const bool   our_clock    = !follow_host;           // our clock moved the playhead
   const bool   ours_to_wrap = our_clock || !absolute; // and it is ours to wrap
   const bool   range_loops  = windowed;               // the range is the cycle
   const bool   looping      = windowed || (ours_to_wrap && _p_loop.load() != 0);
   const double wrap         = range_loops ? lfrom : 0.0; // where a finished pass starts again
   const double pass         = range_loops ? lto : len;   // where a pass ends
   const bool   send   = out != nullptr && noteOutEnabled();
   const size_t evcount = plan->events.size();

   auto emitRange = [&](double lo, double hi) {
      const std::vector<PreviewEvent> &evs = plan->events;
      // The plan holds the whole arrangement - a DAW that drives the transport has to
      // be able to play outside the band - so the band is applied here: a pass that
      // starts over at its left end must not carry the material that lies before it.
      // Without a band the first emission may still reach back before the start beat,
      // which is how the note-off of a note the host itself began gets sent.
      const double lower = (cur == 0 && !windowed) ? -1e30 : lo - 1e-9;
      while (cur < evcount && evs[cur].beat <= lower)
         ++cur;
      for (; cur < evcount && evs[cur].beat <= hi + 1e-9; ++cur) {
         const PreviewEvent &e = evs[cur];
         // a note starting at the right hand end of the band is the next bar's material
         if (windowed && e.on && e.beat >= lto - 1e-9)
            continue;
         double f = (vbase + e.beat - vstart) / beats_per_frame;
         f        = std::max(0.0, std::min(double(frames > 0 ? frames - 1 : 0), f));
         const uint32_t frame = uint32_t(f);
         const int      vel   = std::max(1, std::min(127, e.vel));
         pend.push_back(PendingNote{frame, e.on, e.key, vel});
         if (send) {
            // The plan already carries the velocity ratio of the window's knob (it is put on
            // the notes when the plan is built). The place of a hit is not spoken about at
            // all: the panning knobs of 0.16.1 / 0.16.3 are gone since 0.16.5, so no channel
            // 10 control change leaves with a note.
            pushNoteOut(out, frame, e.key, vel, e.on);
         }
      }
   };

   int guard = 0;
   while (advance > 1e-9 && guard++ < 16) {
      double to       = from + advance;
      const bool tail = to >= pass - 1e-9;
      if (tail)
         to = pass;
      emitRange(from, to);
      advance -= (to - from);
      if (!tail) {
         from = to;
         break;
      }
      if (!looping) {
         if (absolute && follow_host) {
            // The host ran past the end of the arrangement: park the playhead and
            // wait instead of stopping. A DAW loop or a seek back re-arms the
            // playback through the jump path above, so the follow stays alive.
            from         = len;
            _play_beat   = from;
            _play_cursor = cur;
            break;
         }
         if (_preview_source.load() == PreviewSource::Arrangement) {
            // 0.16.0: an arrangement played on our own clock does not stop by itself at the
            // end of its last item either. The playhead parks there - silent, still armed -
            // so placing another item, switching the loop range on, or pressing ▶ once more
            // all work from where the head stands, and the ARRANGE view keeps showing the
            // head at the end instead of going blank in the middle of a session. Stopping is
            // a press of ▶ (or S / Esc), exactly as while the DAW drives.
            // A preview of a single library file still ends by itself: there the pass *is*
            // the file, and the next one has to begin at its beginning.
            from         = len;
            _play_beat   = from;
            _play_cursor = cur;
            break;
         }
         from                = len;
         _play_beat          = from;
         _play_cursor        = cur;
         _playing.store(false);
         _p_play.store(0);
         _params_dirty.fetch_or(1u << (PARAM_PREVIEW_PLAY - 1));
         _request_stop.store(true);
         break;
      }
      // A pass is over: start again at the left hand end of the loop (the left hand
      // end of the range when there is one, the start of the plan otherwise).
      // The band first gets to silence what it leaves sounding: a note that started
      // inside the range and ends past its right hand edge would otherwise ring through
      // every following pass, because the plan keeps that note-off for the DAW's sake.
      if (range_loops && !plan->loop_open_keys.empty()) {
         const double   fo    = (vbase + pass - vstart) / beats_per_frame;
         const double   lim   = double(frames > 0 ? frames - 1 : 0);
         const uint32_t frame = uint32_t(std::max(0.0, std::min(lim, fo)));
         for (const int key : plan->loop_open_keys) {
            pend.push_back(PendingNote{frame, false, key, 0});
            if (send)
               pushNoteOut(out, frame, key, 0, false);
         }
      }
      vbase += pass - wrap;
      from   = wrap;
      cur    = 0;
      if (range_loops)
         log(CLAP_LOG_INFO, "preview loop: the range repeats at beat %.2f, back to %.2f", pass, wrap);
   }

   _play_beat   = from;
   _play_cursor = cur;
   _tr.preview_beat.store(_play_beat);
}

// A single note asked for by the gui (clicking a key name in the VIEWER roll, or
// an added note). It sounds on the built-in synth, and goes to the host when
// NOTES OUT is on - exactly like a preview note, but without starting a playback.
void Plugin::consumePeek(uint32_t frames, const clap_output_events_t *out, std::vector<PendingNote> &pend) {
   const bool note_out_on = _p_note_out.load() != 0;

   if (const uint32_t seq = _peek_seq.load(); seq != _peek_seen) {
      _peek_seen = seq;
      // the note map was already applied by the gui thread (peekNote): the audio
      // thread never reads the map itself
      const int key  = std::max(0, std::min(127, _peek_key.load()));
      const int vel  = scaledVelocity(std::max(1, std::min(127, _peek_vel.load())),
                                      midiVelRatio()); // the window's velocity knob
      const uint32_t rate = _tr.rate.load() ? _tr.rate.load() : 48000u;
      uint32_t       dur  = uint32_t(double(_peek_frames.load()) * 0.001 * double(rate));
      if (dur < 1)
         dur = 1;

      pend.push_back(PendingNote{0, true, key, vel});
      if (note_out_on)
         pushNoteOut(out, 0, key, vel, true);

      if (dur < frames) {
         pend.push_back(PendingNote{dur, false, key, vel});
         if (note_out_on)
            pushNoteOut(out, dur, key, vel, false);
         _peek_off_left = 0;
      } else {
         _peek_off_left = dur - frames; // the off lands in a later block
         _peek_off_key  = key;
         _peek_off_vel  = vel;
      }
      return;
   }

   if (_peek_off_left == 0)
      return;

   if (_peek_off_left > frames) {
      _peek_off_left -= frames;
      return;
   }
   const uint32_t at = frames > 0 ? frames - 1 : 0;
   pend.push_back(PendingNote{at, false, _peek_off_key, _peek_off_vel});
   if (note_out_on)
      pushNoteOut(out, at, _peek_off_key, _peek_off_vel, false);
   _peek_off_left = 0;
}

void Plugin::flushPending(const clap_audio_buffer_t *buf, std::vector<PendingNote> &pend, uint32_t frames) {
   if (_scratch.empty())
      return;
   if (frames > _max_frames)
      frames = _max_frames;

   float *sl = _scratch.data();
   float *sr = _scratch.data() + _max_frames;

   uint32_t done = 0;
   size_t   i    = 0;
   while (i < pend.size()) {
      const uint32_t key = pend[i].frame;
      const uint32_t at  = key < frames ? key : frames;
      if (at > done) {
         _synth.render(sl + done, sr + done, at - done);
         done = at;
      }
      while (i < pend.size() && pend[i].frame == key) {
         const PendingNote &n = pend[i];
         if (n.on)
            _synth.noteOn(n.key, n.vel);
         else
            _synth.noteOff(n.key);
         ++i;
      }
   }
   if (done < frames)
      _synth.render(sl + done, sr + done, frames - done);

   _tr.voices.store(uint32_t(_synth.activeVoices()));

   if (!buf || !buf->data32)
      return;

   // AUDIO OUT off: the built-in synth still runs (its voices have to age so the
   // preview ends normally and the note output keeps flowing), but the audio out
   // port stays silent.
   const bool     audible  = _p_audio_out.load() != 0;
   const uint32_t channels = std::min<uint32_t>(buf->channel_count, 2u);
   for (uint32_t c = 0; c < channels; ++c) {
      if (!buf->data32[c])
         continue;
      if (audible)
         std::memcpy(buf->data32[c], c == 0 ? sl : sr, size_t(frames) * sizeof(float));
      else
         std::memset(buf->data32[c], 0, size_t(frames) * sizeof(float));
   }
}

clap_process_status Plugin::process(const clap_process_t *proc) {
   if (!proc || proc->frames_count == 0 || !_active.load())
      return CLAP_PROCESS_CONTINUE;

   const uint32_t frames = std::min(proc->frames_count, _max_frames);

   readHostTransport(proc);

   // A DAW that starts playing starts our arrangement as well (HOST SYNC): the
   // clips land at their arrange position, so the two playheads stay together.
   followHostTransport(proc);

   {
      std::lock_guard<std::mutex> lk(_plan_mtx);
      if (_plan_dirty) {
         _plan_active = std::move(_plan_pending);
         _plan_pending.reset();
         _plan_dirty  = false;
         _play_cursor = 0;
      }
   }

   // A kit the gui edited (or loaded from a preset) is picked up here: the audio
   // thread never reads the plug-in state, so this is the one point where the two
   // meet. Voices that are already running keep the sound they started with.
   if (_synth_pending_set.exchange(false)) {
      std::lock_guard<std::mutex> lk(_synth_mtx);
      _synth.setPatch(_synth_pending);
   }

   _synth.setLevel(float(_p_level.load()));
   // The kit's own places are the places that are heard: there is no panning spread put on
   // top of them any more (the window's `pan` knob of 0.16.1 went away in 0.16.5).
   emitDirtyParams(proc->out_events);

   _pend.clear();
   applyHostEvents(proc, _pend);
   consumePeek(frames, proc->out_events, _pend);
   if (_playing.load())
      schedulePreview(frames, proc->out_events, _pend);
   std::stable_sort(_pend.begin(), _pend.end(),
                    [](const PendingNote &a, const PendingNote &b) { return a.frame < b.frame; });

   const clap_audio_buffer_t *out_buf =
      (proc->audio_outputs_count > 0 && proc->audio_outputs) ? &proc->audio_outputs[0] : nullptr;
   flushPending(out_buf, _pend, frames);

   if (_playing.load() || _synth.activeVoices() > 0 || _peek_off_left > 0 || _peek_seq.load() != _peek_seen)
      return CLAP_PROCESS_CONTINUE;
   return CLAP_PROCESS_SLEEP;
}

// ------------------------------------------------------------------ library
static bool dirExists(const std::wstring &path) {
   if (path.empty())
      return false;
   const DWORD attr = GetFileAttributesW(path.c_str());
   return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static std::wstring joinPath(const std::wstring &base, const std::wstring &leaf) {
   if (base.empty())
      return leaf;
   if (!base.empty() && (base.back() == L'\\' || base.back() == L'/'))
      return base + leaf;
   return base + L"\\" + leaf;
}

static std::wstring parentDir(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   if (sep == std::wstring::npos)
      return std::wstring();
   return path.substr(0, sep);
}

static std::wstring envRoot() {
   return envValue({kEnvMidiRoot});
}

static std::wstring iniRoot() {
   const std::wstring ini = joinPath(pluginDirectory(), kSettingsFileName);
   if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES)
      return std::wstring();
   wchar_t value[MAX_PATH * 8] = {0};
   const DWORD n = GetPrivateProfileStringW(L"paths", L"root", L"", value, MAX_PATH * 8, ini.c_str());
   return (n > 0) ? std::wstring(value) : std::wstring();
}

std::wstring Plugin::resolveRootFolder() const {
   const std::wstring saved = _st.root_folder;
   if (dirExists(saved))
      return saved;

   const std::wstring env = envRoot();
   if (dirExists(env))
      return env;

   const std::wstring ini = _settings.root_folder.empty() ? iniRoot() : _settings.root_folder;
   if (dirExists(ini))
      return ini;

   const std::wstring dir = pluginDirectory();
   std::wstring       up  = dir;
   for (int i = 0; i < 4; ++i) {
      const std::wstring candidate = joinPath(up, L"mididata");
      if (dirExists(candidate))
         return candidate;
      up = parentDir(up);
      if (up.empty())
         break;
   }

   wchar_t cwd[MAX_PATH * 8] = {0};
   if (GetCurrentDirectoryW(MAX_PATH * 8, cwd)) {
      std::wstring here = cwd;
      for (int i = 0; i < 3; ++i) {
         const std::wstring candidate = joinPath(here, L"mididata");
         if (dirExists(candidate))
            return candidate;
         here = parentDir(here);
         if (here.empty())
            break;
      }
   }
   return saved; // keep what the user picked even if it is currently missing
}

void Plugin::setRootFolder(const std::wstring &path) {
   _st.root_folder = path;
   markDirty();
   rescanRoot();
   persistSettings(); // the picked folder is kept for the next session as well
}

// The user's own MIDI folders. Unlike the library root they are never guessed at: an empty
// list means "no such branch", and a folder that cannot be opened stays visible as an empty
// "USER MIDI" row so the user can see that the setting itself took. Since 0.15.3 several can
// be named, each opening as its own branch.
std::vector<UserFolder> Plugin::resolveUserFolders() const {
   const std::vector<UserFolder> saved = _st.userFolderList();
   std::vector<UserFolder>       out;
   for (const UserFolder &u : saved)
      if (dirExists(u.path))
         out.push_back(u);
   if (!out.empty())
      return out;

   std::vector<UserFolder> ini;
   for (const UserFolder &u : effectiveUserFolders(_settings.user_folder, _settings.user_folders))
      if (dirExists(u.path))
         ini.push_back(u);
   if (!ini.empty())
      return ini;

   return saved; // keep what the user picked even if it is currently missing
}

std::vector<UserFolder> Plugin::userFolders() const {
   if (!_scanned_users.empty())
      return _scanned_users;
   const std::vector<UserFolder> saved = _st.userFolderList();
   if (!saved.empty())
      return saved;
   return effectiveUserFolders(_settings.user_folder, _settings.user_folders);
}

std::wstring Plugin::userFolder() const {
   const std::vector<UserFolder> list = userFolders();
   return list.empty() ? std::wstring() : list.front().path;
}

void Plugin::setUserFolders(const std::vector<UserFolder> &list) {
   _st.user_folders = list;
   _st.user_folder  = list.empty() ? std::wstring() : list.front().path;
   // The ini mirror moves with it at once: an emptied list must not read back as "the folders
   // the file names" the moment the scan asks which ones to walk.
   _settings.user_folders = list;
   _settings.user_folder  = _st.user_folder;
   markDirty();
   rescanRoot();
   persistSettings();
}

void Plugin::setUserFolder(const std::wstring &path) {
   setUserFolders(path.empty() ? std::vector<UserFolder>() : std::vector<UserFolder>{UserFolder{path, std::wstring()}});
}

// ------------------------------------------------------------------ user settings
// The ini file is the settings store for everything that has to survive without a
// DAW project. It is only touched on the main thread (init, clap.state, gui).
void Plugin::loadSettingsFile() {
   Settings fresh;
   const bool found = loadSettings(fresh, pluginDirectory());
   _settings        = fresh;
   // the favourite patterns of the LIBRARY pane: the ini is their store, and what this
   // instance works with is those references laid out on the folders in use. A project never
   // carries them - what one reaches for is a habit - and because they are stored as paths
   // measured from [paths] root / [paths] user, a library that moved keeps every star.
   resolveFavourites();
   if (_settings.path.empty())
      _settings.path = settingsWritePath(pluginDirectory());

   if (!found) {
      log(CLAP_LOG_INFO, "settings: no ini file (%s), using the auto detected library",
          utf8FromWide(_settings.path).c_str());
      return;
   }

   log(CLAP_LOG_INFO, "settings read: %s", utf8FromWide(_settings.path).c_str());
   if (!_settings.root_folder.empty())
      log(CLAP_LOG_INFO, "settings: library root = %s", utf8FromWide(_settings.root_folder).c_str());
   if (!_settings.export_folder.empty())
      log(CLAP_LOG_INFO, "settings: export folder = %s", utf8FromWide(_settings.export_folder).c_str());
   if (!_settings.user_folders.empty())
      log(CLAP_LOG_INFO, "settings: %zu user midi folder(s)", _settings.user_folders.size());
   else if (!_settings.user_folder.empty())
      log(CLAP_LOG_INFO, "settings: user midi folder = %s", utf8FromWide(_settings.user_folder).c_str());
   if (!_favourites.empty())
      log(CLAP_LOG_INFO, "settings: %zu favourite pattern(s) of the library", _favourites.size());

   // A plug-in that has not received a project state yet starts from the ini. Once
   // a project is loaded its own values win (loadState runs after this).
   if (_st.root_folder.empty())
      _st.root_folder = _settings.root_folder;
   if (_st.export_folder.empty())
      _st.export_folder = _settings.export_folder;
   if (_st.user_folder.empty() && !effectiveUserFolders(_settings.user_folder, _settings.user_folders).empty()) {
      _st.user_folders = effectiveUserFolders(_settings.user_folder, _settings.user_folders);
      _st.user_folder  = _st.user_folders.front().path;
   }
   if (_st.preview_bpm <= 0.0 && _settings.preview_bpm > 0.0) {
      _st.preview_bpm  = _settings.preview_bpm;
      _preview_bpm_override.store(_st.preview_bpm);
      _params_dirty.fetch_or(1u << (PARAM_PREVIEW_BPM - 1));
   }
   // A settings file of an older build carries `out=1` because that used to be the
   // default - nobody chose it. Silence is the default now, so such a line does not
   // get to start the built-in synth. Once this build has written the file (it stamps
   // `[general] version`), what the file says IS the choice and is honoured again.
   // The rule asks for kSynthSwitchVersion, not for this build's version: a newer file
   // (relative favourites, 0.15.2) must not make somebody's chosen `out=1` look unasked.
   if (_settings.has_audio_out && _settings.audio_out && _settings.version < kSynthSwitchVersion) {
      log(CLAP_LOG_INFO,
          "settings: an older ini asks for the built-in synth (out=1) - that was the old default, "
          "so the new one (off) wins");
      _settings.audio_out = false;
      _settings.version   = kSettingsVersion; // the next write remembers the choice
   }
   if (!_st.audio_out && _settings.audio_out) {
      // the ini (of this build) asks for the built-in synth: a project that did not
      // decide yet - a fresh state starts with the switch off - takes it
      _st.audio_out = true;
      _p_audio_out.store(1);
   } else if (_st.audio_out && !_settings.audio_out) {
      // the ini explicitly asks for silence: only honoured while the project did
      // not ask for the synth itself (a saved project carries its own choice)
      _st.audio_out        = false;
      _p_audio_out.store(0);
      _params_dirty.fetch_or(1u << (PARAM_AUDIO_OUT - 1));
   }
   // The `Global vel` knob of the window, the old panning number, and whether removing a preset asks
   // first (0.16.1). A project carries none of these: they are the habits of the person, so the
   // ini is the only thing with a say about them.
   _confirm_delete.store(_settings.confirm_delete ? 1 : 0);
   if (_settings.has_midi_vel) {
      // Since version 6 of the ini this line **is** the ratio the knob shows (1.0 = x100 %, the
      // strength the files write). A line of a version 5 file was an amount (-2 .. +2), and
      // parseSettingsText() already handed it over in the new spelling.
      const double v = std::max(0.0, std::min(4.0, _settings.midi_vel));
      _p_vel_out.store(v);
      if (v != 1.0)
         log(CLAP_LOG_INFO, "settings: every note this plug-in sends is x%.0f%% as strong", v * 100.0);
   }
   if (_settings.has_midi_pan) {
      // The number the `pan` dial of 0.16.1 - 0.16.4 stood at. Both of those dials are gone,
      // so this is carried (the ini line survives an update) and never applied to a note.
      const double p = std::max(0.0, std::min(4.0, _settings.midi_pan));
      _p_pan_out.store(p);
      if (p != 1.0)
         log(CLAP_LOG_INFO, "settings: the old panning number x%.2f is kept in the ini, no dial uses it", p);
   }
   _settings_signature = settingsText(_settings);

   // The colour scheme and the kit are named here as well. A scheme is nothing but a
   // name (the colours live in themes\<name>.tmtheme), so a fresh instance opens looking
   // the way the last session did. The kit has to be read from its file, which waits
   // for the preset folder to be prepared in init(). A project state carries its own
   // names and wins, since it is loaded after this.
   if (!_settings.theme_scheme.empty() && _settings.theme_scheme != L"Default"
       && _st.theme_name == L"Default" && themePresetExists(themePresetFolder(), _settings.theme_scheme)) {
      _st.theme_name = _settings.theme_scheme;
      log(CLAP_LOG_INFO, "settings: the colour scheme in use is \"%s\"",
          utf8FromWide(_st.theme_name).c_str());
   }
   if (!_settings.synth_kit.empty() && _settings.synth_kit != L"Standard" && _st.synth_preset == L"Standard")
      _ini_synth_kit = _settings.synth_kit;
}

void Plugin::persistSettings() {
   Settings s;
   s.path          = _settings.path.empty() ? settingsWritePath(pluginDirectory()) : _settings.path;
   s.root_folder   = _st.root_folder.empty() ? _scanned_root : _st.root_folder;
   s.export_folder = _st.export_folder;
   s.user_folders  = _st.userFolderList();
   s.user_folder   = s.user_folders.empty() ? _st.user_folder : s.user_folders.front().path;
   s.preview_bpm   = _preview_bpm_override.load();
   s.audio_out     = _p_audio_out.load() != 0;
   // The `Global vel` knob of the window, the old panning number and the delete question (0.16.1):
   // read straight from the plug-in, because they live in the ini and not in the project. The
   // panning number is written back untouched - no dial changes it any more, but an older
   // settings file should not lose its line.
   s.midi_vel       = _p_vel_out.load(); // the ratio: 1.0 = x100 % = the strength the files write
   s.midi_pan       = _p_pan_out.load();
   s.confirm_delete = _confirm_delete.load() != 0;

   // The names of the colour scheme and of the kit: what the next plug-in instance of
   // this user looks and sounds like before any project state has spoken.
   s.theme_scheme  = _st.theme_name;
   s.synth_kit     = _st.synth_preset;
   // ... and the favourite patterns of the LIBRARY pane, marked with a star. Since 0.15.2 they
   // are written as paths measured from the folders this file names, so a library that moved to
   // another drive keeps its stars. Since 0.15.3 a pattern of one's own folders says **which**
   // of them it stands in (`fav_user=<n>=<path>`), so a folder can be added or taken away
   // without the stars of the others landing somewhere else. A pattern that stands in neither
   // is written whole: there is nothing to measure it from.
   s.favourites.clear();
   s.favourites_user.clear();
   {
      std::wstring            froot;
      std::vector<UserFolder> fusers;
      favouriteFolders(froot, fusers);
      for (const std::wstring &p : _favourites) {
         int                idx = 0;
         const std::wstring ref = favouriteRefOf(p, froot, fusers, &idx);
         if (ref.empty())
            continue;
         if (idx > 0)
            s.favourites_user.push_back(UserFavourite{idx, ref});
         else
            s.favourites.push_back(ref);
      }
   }

   const std::wstring text = settingsText(s);
   if (text == _settings_signature)
      return; // nothing changed: do not touch the disk

   std::wstring error;
   if (!saveSettings(s, &error)) {
      if (!_settings_failed)
         logW(CLAP_LOG_WARNING, L"settings: " + error);
      _settings_failed = true;
      return;
   }
   _settings_failed   = false;
   _settings          = s;
   _settings_signature = text;
   log(CLAP_LOG_INFO, "settings written: %s", utf8FromWide(s.path).c_str());
}

// ------------------------------------------------------------------ preview tempo
double Plugin::previewTempo() const {
   const double over = _preview_bpm_override.load();
   if (over > 0.0)
      return over;
   const double src = _preview_bpm.load();
   if (src > 1.0)
      return src;
   return _st.arrangement.bpm_fallback > 1.0 ? _st.arrangement.bpm_fallback : 120.0;
}

void Plugin::rescanRoot() {
   const std::wstring root = resolveRootFolder();
   if (root.empty()) {
      log(CLAP_LOG_WARNING, "no MIDI library folder");
      return;
   }
   const std::vector<UserFolder> users = resolveUserFolders();
   _scanned_root  = root;
   _st.root_folder = root;
   _scanned_users = users;
   // (the project's own list is left alone here: a project that names no folder of its own still
   // gets the folders of the settings ini, and a list the person emptied stays empty)
   // The favourite marks are kept as paths measured from these folders (0.15.2), so a library
   // that moved to another drive shows its stars again: every rescan lays the references out on
   // the folders that are being walked now - and since 0.15.3, on every folder of one's own.
   resolveFavourites();
   if (users.empty()) {
      log(CLAP_LOG_INFO, "scanning %s", utf8FromWide(root).c_str());
   } else {
      std::wstring listed;
      for (const UserFolder &u : users) {
         if (!listed.empty())
            listed += L", ";
         listed += u.path;
      }
      log(CLAP_LOG_INFO, "scanning %s (+ user midi %zu: %s)", utf8FromWide(root).c_str(), users.size(),
          utf8FromWide(listed).c_str());
   }
   _scanner.start(root, users);
   if (_host.host && _host.host->request_callback)
      _host.host->request_callback(_host.host);
}

bool Plugin::pollTreeScan() {
   TreeSnapshot fresh;
   if (!_scanner.poll(fresh))
      return false;

   {
      std::lock_guard<std::mutex> lk(_tree_mtx);
      _tree = std::move(fresh);
      applyExpanded(_tree, _st.expanded);
      if (!_tree.error.empty())
         logW(CLAP_LOG_WARNING, L"scan: " + _tree.error);
      else
         log(CLAP_LOG_INFO, "scan done: %d midi (%d library, %d user), %d section, %d nodes", _tree.midi_count,
             _tree.library_count, _tree.user_count, _tree.section_count, int(_tree.nodes.size()));
   }
   invalidate();
   return true;
}

// ------------------------------------------------------------------ midi cache
// A library file, parsed once and kept in the cache. This is **read-only** data:
// the plug-in never writes a library file, and it never lays notes over one.
// What an arrange clip plays is resolved through midiForClip() below, so a clip
// can hold its own (edited) notes without affecting the file or the other clips.
std::shared_ptr<const MidiData> Plugin::midiForPath(const std::wstring &path) {
   if (path.empty())
      return nullptr;
   auto it = _midi_cache.find(path);
   if (it != _midi_cache.end())
      return it->second;

   if (_midi_cache.size() > 400)
      _midi_cache.clear();

   auto data = std::make_shared<MidiData>();
   if (!parseMidiFile(path, *data))
      data->error = "cannot read the file";
   else
      data->sortNotes();
   if (!data->error.empty())
      log(CLAP_LOG_WARNING, "midi: %s (%s)", data->error.c_str(), utf8FromWide(path).c_str());
   else
      // what the file turned out to hold. The force range is the one the preview plays
      // with, and the counts say what else the pattern carries (control messages, its own
      // text, a tempo map) - the VIEWER shows the same line.
      log(CLAP_LOG_INFO,
          "midi: %s - %d notes, force %d..%d, %d message, %d text, %d tempo mark, %.1f bpm, %d/%d",
          utf8FromWide(path.substr(path.find_last_of(L"\\/") + 1)).c_str(), int(data->notes.size()),
          data->velMin(), data->velMax(), int(data->ctrls.size()), int(data->texts.size()),
          int(data->tempos.size()), data->bpm, data->tsig_num, data->tsig_denom);

   _midi_cache[path] = data;
   return data;
}

// ------------------------------------------------- the note data of one clip
// What this clip plays: its own notes when it has any (edited in the piano roll),
// otherwise the notes of the library file. Nothing in here writes to disk.
std::shared_ptr<const MidiData> Plugin::midiForClip(const Clip &c) {
   if (c.notes)
      return c.notes;
   return midiForPath(c.path);
}

// The private copy for editing, made once per clip. From then on this clip's notes
// are its own: the library file, and every other clip made from it, stay as they are.
std::shared_ptr<MidiData> Plugin::clipNotesForEditing(uint64_t clip_id) {
   Clip *c = _st.arrangement.find(clip_id);
   if (!c)
      return nullptr;
   if (c->notes)
      return c->notes;

   const std::shared_ptr<const MidiData> src = midiForPath(c->path);
   if (!src)
      return nullptr;
   if (!src->error.empty()) {
      log(CLAP_LOG_WARNING, "clip notes: the file cannot be read (%s): %s",
          utf8FromWide(c->path).c_str(), src->error.c_str());
      return nullptr;
   }
   c->notes = std::make_shared<MidiData>(*src); // a copy: an edit never reaches the file
   c->notes->sortNotes();
   log(CLAP_LOG_INFO, "clip %llu got its own notes: %d from %s (the library file stays as it is)",
       static_cast<unsigned long long>(clip_id), int(c->notes->notes.size()), utf8FromWide(c->path).c_str());
   return c->notes;
}

bool Plugin::setClipNotes(uint64_t clip_id, const MidiData &notes) {
   Clip *c = _st.arrangement.find(clip_id);
   if (!c)
      return false;

   const std::shared_ptr<const MidiData> src    = midiForPath(c->path);
   const size_t                          before = c->notes ? c->notes->notes.size()
                                             : (src ? src->notes.size() : 0);
   MidiData edited = notes;
   edited.sortNotes();

   // Come back to exactly what the file holds and the clip needs no own copy any
   // more: the library data is shared again and nothing is remembered anywhere.
   const bool same_as_file =
       src && src->notes.size() == edited.notes.size()
       && [&]() {
            for (size_t i = 0; i < edited.notes.size(); ++i) {
               const Note &a = edited.notes[i];
               const Note &b = src->notes[i];
               if (a.tick != b.tick || a.dur != b.dur || a.key != b.key || a.vel != b.vel
                   || a.chan != b.chan)
                  return false;
            }
            return true;
         }();

   if (same_as_file) {
      if (!c->notes)
         return false; // the clip was not edited and still is not
      c->notes.reset();
      log(CLAP_LOG_INFO, "clip %llu notes back to the library file: %d (%d before)",
          static_cast<unsigned long long>(clip_id), int(src->notes.size()), int(before));
      clipNotesChanged();
      return true;
   }

   const bool changed = !c->notes || !(c->notes->notes == edited.notes);
   c->notes = std::make_shared<MidiData>(std::move(edited));
   log(CLAP_LOG_INFO, "clip %llu notes: %d -> %d (the file holds %d and is never written)",
       static_cast<unsigned long long>(clip_id), int(before), int(c->notes->notes.size()),
       src ? int(src->notes.size()) : 0);
   if (changed)
      clipNotesChanged();
   return true;
}

bool Plugin::resetClipNotes(uint64_t clip_id) {
   Clip *c = _st.arrangement.find(clip_id);
   if (!c || !c->notes)
      return false;
   const size_t dropped = c->notes->notes.size();
   c->notes.reset();
   clipNotesChanged();
   log(CLAP_LOG_INFO, "clip %llu: its own %d notes dropped, the library file is played again",
       static_cast<unsigned long long>(clip_id), int(dropped));
   return true;
}

bool Plugin::clipIsEdited(uint64_t clip_id) const {
   const Clip *c = _st.arrangement.find(clip_id);
   return c && c->edited();
}

void Plugin::clipNotesChanged() {
   // The notes of a clip are memory only, so the project state is not marked dirty
   // here. The preview plan and the painting do follow the edit - and a clip that is
   // being edited while its arrangement sounds keeps the playhead where it stands.
   rebuildPreviewPlan(previewKeepsPosition());
   invalidate();
}


// ---------------------------------------------------------------- one note peek
void Plugin::peekNote(int key, int vel, double seconds) {
   // the note map is applied here (main thread): process() must not touch it
   const int mapped = _st.note_map.remap(std::max(0, std::min(127, key)));
   vel                = std::max(1, std::min(127, vel));
   _peek_key.store(mapped);
   _peek_vel.store(vel);
   _peek_frames.store(uint32_t(std::max(0.02, seconds) * 1000.0)); // ms
   _peek_seq.fetch_add(1);
   log(CLAP_LOG_INFO, "notes: peek key %d -> %d (vel %d)", key, mapped, vel);
   // the audio thread has to run to hear it
   if (processing())
      requestProcess();
   else
      log(CLAP_LOG_INFO, "notes: processing is stopped, the key could not sound");
}


bool Plugin::setViewerPath(const std::wstring &path) {
   // Only a pattern can become the viewer's subject and the preview target. The tree also
   // holds folders and library sections (a folder carrying its `header` file only), and
   // none of those has anything to play.
   if (!path.empty() && !isMidiFile(path)) {
      log(CLAP_LOG_INFO, "viewer: %s is a library entry, not a .mid - nothing to show",
          utf8FromWide(path).c_str());
      return false;
   }
   _viewer_path      = path;
   _st.selected_path = path;
   markDirty();
   // While the ARRANGE view sounds, a click in the LIBRARY pane only says what the VIEWER
   // has to show: handing the preview to that file would silence the arrangement and start
   // the pattern at its own beginning, which is not what a browsing click asks for. The
   // subject is handed over by ▶, by a pane's header word, or once the arrangement stopped.
   if (_playing.load() && _preview_source.load() == PreviewSource::Arrangement) {
      // The subject stays, but the plan is built again all the same: a project with other
      // clips, another mapping or other velocities may have been loaded a moment ago, and the
      // arrangement that sounds has to follow that. The playhead keeps its beat.
      rebuildPreviewPlan(previewKeepsPosition());
      log(CLAP_LOG_INFO, "viewer: %s is shown while the arrangement plays - the preview stays the arrangement",
          utf8FromWide(path).c_str());
      invalidate();
      return true;
   }
   setPreviewTarget(PreviewSource::File, path);
   invalidate();
   return true;
}

// ------------------------------------------------------------------ preview
std::wstring Plugin::previewLabel() const {
   std::lock_guard<std::mutex> lk(_label_mtx);
   return _preview_label;
}

void Plugin::setPreviewLabel(const std::wstring &text) {
   std::lock_guard<std::mutex> lk(_label_mtx);
   _preview_label = text;
}

void Plugin::setPreviewTarget(PreviewSource src, const std::wstring &path) {
   _preview_source.store(src);
   // a new subject starts at its own beginning again; the gui sets the arrange
   // cursor as the start beat right after this when the play button arms it
   _preview_start_beat.store(0.0);
   if (src == PreviewSource::File && !path.empty()) {
      _viewer_path      = path;
      _st.selected_path = path;
   }

   std::wstring label;
   switch (src) {
      case PreviewSource::None:
         label = L"no preview source";
         break;
      case PreviewSource::File: {
         const size_t sep = path.find_last_of(L"\\/");
         label            = (sep == std::wstring::npos) ? path : path.substr(sep + 1);
         if (label.size() > 4 && label.compare(label.size() - 4, 4, L".mid") == 0)
            label.erase(label.size() - 4);
         break;
      }
      case PreviewSource::Arrangement:
         label = _st.arrangementLabel();
         break;
   }
   setPreviewLabel(label);
   rebuildPreviewPlan();
   markDirty();
}

// An edit that only changes **what** the subject sounds like - a selection, a mute, a moved
// or resized item, a cut, a note edit, a turned knob, a mapping rule - must not send a
// listener back to the beginning while something is already running. A fresh subject (another
// library file, ▶ handed to another pane) starts over, and so does a fresh press of ▶
// (setPreviewPlaying asks for the rewind again after this rebuild). Until 0.16.3 a mapping
// rule moved while a single library pattern ran was the one case that still did rewind - the
// answer here is simply "is anything sounding?", whichever subject it is.
bool Plugin::previewKeepsPosition() const {
   return _playing.load();
}

void Plugin::rebuildPreviewPlan(bool keep_play_position) {
   std::shared_ptr<PreviewPlan> plan;
   double bpm = _st.arrangement.bpm_fallback > 1.0 ? _st.arrangement.bpm_fallback : 120.0;

   const PreviewSource src = _preview_source.load();
   if (src == PreviewSource::File) {
      const std::shared_ptr<const MidiData> m = midiForPath(_viewer_path);
      if (m && !m->notes.empty()) {
         MidiData mapped = *m; // the note map belongs to the sound, not to the file
         _st.note_map.apply(mapped);
         // The window's velocity knob works on every note this plug-in sends (0.16.1), and a
         // single library file reaches the plan through this copy - the file on the disk
         // keeps the velocities it was written with.
         if (const double over = midiVelRatio(); over != 1.0)
            for (Note &n : mapped.notes)
               n.vel = scaledVelocity(n.vel, over);
         plan = std::make_shared<PreviewPlan>(buildPlanFromMidi(mapped, 0.0));
         bpm  = m->bpm > 1.0 ? m->bpm : bpm;
      }
   } else if (src == PreviewSource::Arrangement) {
      MidiData merged;
      // The beats of the arrangement plan are always ARRANGE beats: with HOST SYNC
      // on they are the DAW's song beats, and a preview started by our own play
      // button begins at the ARRANGE cursor. Both need the very same coordinates, so
      // the merged material is never shifted to beat 0 here.
      if (buildMergedMidi(false, merged, false) && !merged.notes.empty()) {
         plan = std::make_shared<PreviewPlan>(buildPlanFromMidi(merged, 0.0));
         bpm  = merged.bpm > 1.0 ? merged.bpm : bpm;

         // The loop range of the ARRANGE view, when it is switched on. The plan keeps
         // its arrange beats - the playhead therefore still lines up with the ruler
         // right where the range is drawn - and it keeps **every** event of the
         // arrangement: the range is applied while scheduling, so switching it on and
         // off needs no new plan, and a plan trimmed to the band could not follow a DAW
         // that runs with HOST SYNC on from a position outside the range. Only the
         // window itself and the keys it leaves open are recorded here; folding the
         // position back into the window happens while scheduling.
         if (hasLoopRange()) {
            const double a = _st.loop_start_beat;
            const double b = _st.loop_end_beat;
            plan->loop_from_beat = a;
            plan->loop_to_beat   = b;

            bool open[128] = {};
            for (const PreviewEvent &e : plan->events) {
               if (e.beat > b + 1e-9)
                  break; // the events are sorted by beat
               if (e.beat < a - 1e-9)
                  continue;
               const int k = (e.key >= 0 && e.key < 128) ? e.key : 0;
               open[k] = e.on;
            }
            for (int k = 0; k < 128; ++k)
               if (open[k])
                  plan->loop_open_keys.push_back(k);
         }
      }
   }

   _arrange_clips.store(uint32_t(_st.arrangement.clips.size()));
   _preview_absolute.store(src == PreviewSource::Arrangement && _st.follow_host);

   {
      std::lock_guard<std::mutex> lk(_plan_mtx);
      _plan_pending = plan;
      _plan_dirty   = true;
   }
   _preview_bpm.store(bpm);
   _reset_beat.store(keep_play_position ? kPreviewKeep : kPreviewRewind);
   _tr.preview_length.store(plan ? plan->length_beats : 0.0);
   log(CLAP_LOG_INFO,
       "preview plan: %s - %d events, %.2f beats, source %.1f bpm, plays at %.1f bpm %s (source %d, starts at beat %.2f)",
       utf8FromWide(previewLabel()).c_str(), plan ? int(plan->events.size()) : 0,
       plan ? plan->length_beats : 0.0, bpm, previewTempo(),
       _preview_bpm_override.load() > 1.0 ? "(user tempo)" : "(auto tempo)", int(_preview_source.load()),
       _preview_start_beat.load());
   if (keep_play_position)
      log(CLAP_LOG_INFO, "preview keeps its head: the subject changed while it ran (beat %.2f)",
          _tr.preview_beat.load());
}

// Where an arrangement preview begins: the gui hands the ARRANGE cursor over here
// when its play button arms the arrangement. 0 = from the very beginning of it.
void Plugin::setPreviewStartBeat(double beat) {
   _preview_start_beat.store(beat > 0.0 ? beat : 0.0);
}

// The gui put a beat on the screen and asked for it to sound: the VIEWER's bar ruler
// (0.16.3). The number is a beat of the **plan** - an arrange beat while the arrangement
// plays, the pattern's own beat while one library file does. Nothing about the subject
// changed, so the audio thread only moves its head; -1 says 'nobody asked'.
void Plugin::seekPreview(double beat) {
   _seek_beat.store(beat >= 0.0 ? beat : -1.0);
   if (processing())
      requestProcess();
   log(CLAP_LOG_INFO, "preview: asked to play from beat %.2f (source %d)", beat,
       int(_preview_source.load()));
}

void Plugin::stopPreviewNoLock() {
   _playing.store(false);
   _p_play.store(0);
   _params_dirty.fetch_or(1u << (PARAM_PREVIEW_PLAY - 1));
}

void Plugin::setPreviewPlaying(bool on) {
   if (on) {
      if (_preview_source.load() == PreviewSource::None)
         setPreviewTarget(!_viewer_path.empty() ? PreviewSource::File : PreviewSource::Arrangement, _viewer_path);
      rebuildPreviewPlan();

      std::lock_guard<std::mutex> lk(_plan_mtx);
      bool has_plan = bool(_plan_pending) || bool(_plan_active);
      if (!has_plan) {
         _playing.store(false);
         _p_play.store(0);
      } else {
         _reset_beat.store(1);
         _playing.store(true);
         _p_play.store(1);
         _params_dirty.fetch_or(1u << (PARAM_PREVIEW_PLAY - 1));
         if (_host.host && _host.host->request_process)
            _host.host->request_process(_host.host);
      }
   } else {
      _playing.store(false);
      _p_play.store(0);
      _params_dirty.fetch_or(1u << (PARAM_PREVIEW_PLAY - 1));
   }
   invalidate();
}

void Plugin::togglePreviewPlaying() { setPreviewPlaying(!previewPlaying()); }

// ------------------------------------------------------------------ arrangement
void Plugin::arrangementChanged() {
   _st.arrangement.snap_beats = snapBeats();
   if (_preview_source.load() == PreviewSource::Arrangement)
      rebuildPreviewPlan(previewKeepsPosition());
   else if (_preview_source.load() == PreviewSource::None && !_st.arrangement.clips.empty())
      setPreviewTarget(PreviewSource::Arrangement, std::wstring());
   markDirty();
   invalidate();
}

// The "HOST SYNC" switch of the toolbar (and the host automating the parameter).
void Plugin::setFollowHost(bool on) {
   setParamFromGui(PARAM_FOLLOW_HOST, on ? 1.0 : 0.0);
   _host_was_playing.store(0); // re-evaluate the transport with the next block
   rebuildPreviewPlan(previewKeepsPosition()); // relative <-> absolute beats
   if (on && _tr.hostPlaying() && !_st.arrangement.clips.empty()) {
      setPreviewTarget(PreviewSource::Arrangement, std::wstring());
      setPreviewPlaying(true);
   }
   markDirty();
   invalidate();
}

// A rule was added, removed, switched or re-pitched: everything that plays or
// writes notes has to follow it.
void Plugin::noteMapChanged() {
   rebuildPreviewPlan(previewKeepsPosition());
   markDirty();
   invalidate();
}

// ---------------------------------------------------------------- note map presets
static bool ensureDir(const std::wstring &dir); // defined a little further down

// The preset files sit next to the settings ini (%APPDATA%\EZ-MIDIViewer\
// note_maps by default), so they outlive a project and can be copied by hand.
// %EZMV_PRESETS% overrides the folder, which is what the tests use.
std::wstring Plugin::noteMapPresetFolder() const {
   const std::wstring from_env = noteMapPresetDir(); // the env override is inside
   if (!envValue({kEnvPresets}).empty())
      return from_env;

   std::wstring base = _settings.path;
   if (base.empty())
      base = settingsWritePath(pluginDirectory());
   const size_t sep = base.find_last_of(L"\\/");
   if (sep == std::wstring::npos || sep == 0)
      return from_env;
   return base.substr(0, sep) + L"\\note_maps";
}

std::vector<std::wstring> Plugin::noteMapPresetNames() {
   const std::wstring dir = noteMapPresetFolder();
   ensureDir(dir); // the folder shows up in Explorer as soon as the map tab opens
   return listNoteMapPresetsIn(dir);
}

void Plugin::setMapPresetName(const std::wstring &name) {
   const std::wstring clean = sanitizeMapPresetName(name);
   if (_st.map_preset == clean)
      return;
   _st.map_preset = clean;
   markDirty();
   invalidate();
}

bool Plugin::saveNoteMapPreset(const std::wstring &name, std::wstring *error) {
   const std::wstring clean = sanitizeMapPresetName(name);
   if (clean.empty() || name.empty()) {
      if (error)
         *error = L"a preset needs a name";
      return false;
   }
   if (!saveNoteMapPresetTo(noteMapPresetFolder(), clean, _st.note_map, error))
      return false;

   _st.map_preset = clean;
   markDirty();
   log(CLAP_LOG_INFO, "note map preset saved: %s (%d rules)", utf8FromWide(clean).c_str(),
       _st.note_map.count());
   return true;
}

bool Plugin::loadNoteMapPreset(const std::wstring &name, std::wstring *error) {
   NoteMap loaded;
   if (!loadNoteMapPresetFrom(noteMapPresetFolder(), name, loaded, error))
      return false;

   _st.note_map   = loaded;
   _st.map_preset = sanitizeMapPresetName(name);
   noteMapChanged();
   log(CLAP_LOG_INFO, "note map preset loaded: %s (%d rules)", utf8FromWide(_st.map_preset).c_str(),
       _st.note_map.count());
   return true;
}

bool Plugin::deleteNoteMapPreset(const std::wstring &name, std::wstring *error) {
   if (!deleteNoteMapPresetIn(noteMapPresetFolder(), name, error))
      return false;
   if (_st.map_preset == sanitizeMapPresetName(name))
      _st.map_preset.clear();
   markDirty();
   log(CLAP_LOG_INFO, "note map preset removed: %s", utf8FromWide(name).c_str());
   return true;
}

// ------------------------------------------------------------------ loop range
// The range is kept in arrangement beats, the same numbers the merged plan and the
// ARRANGE ruler use, so a playhead wrapped at the right end of the range lines up
// with what is on screen.
void Plugin::setLoopRange(double from_beat, double to_beat) {
   double a = std::max(0.0, from_beat);
   double b = std::max(0.0, to_beat);
   if (b < a)
      std::swap(a, b);
   if (b - a < 1e-9)
      return; // an empty range is not a range: keep what there was
   if (std::abs(a - _st.loop_start_beat) < 1e-12 && std::abs(b - _st.loop_end_beat) < 1e-12)
      return;

   _st.loop_start_beat = a;
   _st.loop_end_beat   = b;
   rebuildPreviewPlan(previewKeepsPosition());
   markDirty();
   invalidate();
   log(CLAP_LOG_INFO, "arrange loop: beat %.2f .. %.2f (%.2f beats, %s)", a, b, b - a,
       _st.loop_active ? "switched on" : "switched off, so playback ignores it");
}

void Plugin::setLoopActive(bool on) {
   if (_st.loop_active == on)
      return;
   _st.loop_active = on;
   rebuildPreviewPlan(previewKeepsPosition());
   markDirty();
   invalidate();
   log(CLAP_LOG_INFO, "arrange loop %s: beat %.2f .. %.2f", on ? "on" : "off",
       _st.loop_start_beat, _st.loop_end_beat);
}

// No range at all: the band leaves the ruler, and the playhead runs to the end of the
// arrangement again. This is what the "x loop" button of the arrange header does.
void Plugin::clearLoopRange() {
   if (!_st.loop_active && _st.loop_end_beat <= _st.loop_start_beat + 1e-9)
      return;
   _st.loop_start_beat = 0.0;
   _st.loop_end_beat   = 0.0;
   _st.loop_active     = false;
   rebuildPreviewPlan(previewKeepsPosition());
   markDirty();
   invalidate();
   log(CLAP_LOG_INFO, "arrange loop: the range was cleared");
}

// ---------------------------------------------------------------- colour scheme
// Only the name of the scheme belongs to the project; the colours live in one text
// file each (%APPDATA%\EZ-MIDIViewer\themes\<name>.tmtheme), next to the note map
// and kit presets. %EZMV_THEMES% overrides the folder, which is what the tests use.
std::wstring Plugin::themePresetFolder() const {
   const std::wstring from_env = themePresetDir(); // the env override is inside
   if (!envValue({kEnvThemes}).empty())
      return from_env;

   std::wstring base = _settings.path;
   if (base.empty())
      base = settingsWritePath(pluginDirectory());
   const size_t sep = base.find_last_of(L"\\/");
   if (sep == std::wstring::npos || sep == 0)
      return from_env;
   return base.substr(0, sep) + L"\\themes";
}

std::vector<std::wstring> Plugin::themePresetNames() {
   const std::wstring dir = themePresetFolder();
   ensureDir(dir); // the folder shows up in Explorer as soon as the row is opened
   return listThemePresetsIn(dir);
}

void Plugin::setThemeName(const std::wstring &name) {
   const std::wstring clean = name.empty() ? std::wstring(L"Default") : sanitizePresetName(name, L"Default");
   if (_st.theme_name == clean)
      return;
   _st.theme_name = clean;
   markDirty();
   persistSettings(); // the next plug-in instance opens with this scheme as well
   invalidate();
}

bool Plugin::loadThemePreset(const std::wstring &name, Theme &out, std::wstring *error) {
   return loadThemePresetFrom(themePresetFolder(), name, out, error);
}

bool Plugin::saveThemePreset(const std::wstring &name, const Theme &theme, std::wstring *error) {
   const std::wstring clean = sanitizePresetName(name, L"scheme");
   if (clean.empty() || name.empty()) {
      if (error)
         *error = L"a colour scheme needs a name";
      return false;
   }
   if (!saveThemePresetTo(themePresetFolder(), clean, theme, error))
      return false;
   _st.theme_name = clean;
   markDirty();
   log(CLAP_LOG_INFO, "colour scheme saved: %s (%d colours)", utf8FromWide(clean).c_str(), themeSlotCount());
   persistSettings(); // the name goes to the ini: the next instance opens this way
   return true;
}

bool Plugin::deleteThemePreset(const std::wstring &name, std::wstring *error) {
   if (!deleteThemePresetIn(themePresetFolder(), name, error))
      return false;
   if (_st.theme_name == sanitizePresetName(name, L"scheme"))
      _st.theme_name = L"Default"; // the standard colours are always there to fall back on
   markDirty();
   log(CLAP_LOG_INFO, "colour scheme removed: %s", utf8FromWide(name).c_str());
   persistSettings();
   return true;
}

// ------------------------------------------------------------- the built-in synth
// The kit says which note plays which sound. Editing it hands a copy to the synth
// through the hand-off slot, which the audio thread picks up at the top of its next
// block - so a kit can be edited while the preview runs.
void Plugin::setSynthPatch(const SynthPatch &patch) {
   SynthPatch clean = patch;
   clean.clampValues();
   _st.synth = clean;
   {
      std::lock_guard<std::mutex> lk(_synth_mtx);
      _synth_pending = clean;
   }
   _synth_pending_set.store(true);
   markDirty();
   invalidate();
}

void Plugin::setSynthGain(double gain) {
   SynthPatch p = _st.synth;
   p.gain       = gain;
   setSynthPatch(p);
}

std::wstring Plugin::synthPresetFolder() const {
   const std::wstring from_env = synthPresetDir(); // the env override is inside
   if (!envValue({kEnvSynth}).empty())
      return from_env;

   std::wstring base = _settings.path;
   if (base.empty())
      base = settingsWritePath(pluginDirectory());
   const size_t sep = base.find_last_of(L"\\/");
   if (sep == std::wstring::npos || sep == 0)
      return from_env;
   return base.substr(0, sep) + L"\\synths";
}

std::vector<std::wstring> Plugin::synthPresetNames() {
   const std::wstring dir = synthPresetFolder();
   ensureDir(dir);
   return listSynthPresetsIn(dir);
}

void Plugin::setSynthPresetName(const std::wstring &name) {
   const std::wstring clean = name.empty() ? std::wstring() : sanitizePresetName(name, L"kit");
   if (_st.synth_preset == clean)
      return;
   _st.synth_preset = clean;
   markDirty();
   persistSettings(); // and the kit the next instance starts from
   invalidate();
}

bool Plugin::saveSynthPreset(const std::wstring &name, std::wstring *error) {
   const std::wstring clean = sanitizePresetName(name, L"kit");
   if (clean.empty() || name.empty()) {
      if (error)
         *error = L"a kit needs a name";
      return false;
   }
   if (!saveSynthPresetTo(synthPresetFolder(), clean, _st.synth, error))
      return false;
   _st.synth_preset = clean;
   markDirty();
   log(CLAP_LOG_INFO, "synth kit saved: %s (%d keys mapped)", utf8FromWide(clean).c_str(),
       _st.synth.mappedCount());
   persistSettings(); // the next instance of the plug-in starts from this kit
   return true;
}

bool Plugin::loadSynthPreset(const std::wstring &name, std::wstring *error) {
   SynthPatch loaded = SynthPatch::silent();
   if (!loadSynthPresetFrom(synthPresetFolder(), name, loaded, error))
      return false;

   setSynthPatch(loaded);
   _st.synth_preset = sanitizePresetName(name, L"kit");
   markDirty();
   log(CLAP_LOG_INFO, "synth kit loaded: %s (%d keys mapped, gain %.0f%%)",
       utf8FromWide(_st.synth_preset).c_str(), _st.synth.mappedCount(), _st.synth.gain * 100.0);
   persistSettings(); // ... and the next one too
   return true;
}

bool Plugin::deleteSynthPreset(const std::wstring &name, std::wstring *error) {
   if (!deleteSynthPresetIn(synthPresetFolder(), name, error))
      return false;
   if (_st.synth_preset == sanitizePresetName(name, L"kit"))
      _st.synth_preset.clear();
   markDirty();
   log(CLAP_LOG_INFO, "synth kit removed: %s", utf8FromWide(name).c_str());
   persistSettings();
   return true;
}

// ------------------------------------------- the velocity ratio of one arrange item
// The velocity ratio of the item (0.14.0) belongs to the item alone: two items made of one
// file can be played at different strengths. It multiplies with the window's own knob on the
// way out, and the library file behind them is never rewritten.
// (The item's panning ratio of 0.16.3 - `Clip::pan_spread` - has no knob any more and is not
// applied: the number is still carried by the project state, that is all.)
bool Plugin::setClipVelScale(uint64_t id, double ratio) {
   Clip *c = _st.arrangement.find(id);
   if (!c)
      return false;
   ratio = std::max(0.0, std::min(8.0, ratio));
   if (std::abs(c->vel_scale - ratio) < 1e-9)
      return true;
   c->vel_scale = ratio;
   arrangementChanged(); // the plan and the merged file both carry the ratio
   markDirty();
   invalidate();
   log(CLAP_LOG_INFO, "clip velocity: item %llu plays at x%.2f", (unsigned long long)id, ratio);
   return true;
}

double Plugin::clipVelScale(uint64_t id) const {
   const Clip *c = _st.arrangement.find(id);
   return c ? c->vel_scale : 1.0;
}

// ---------------------------------------------- the `Global vel` knob of the window
// It works on what this plug-in **sends**, never on what a library file holds: the .mid on
// disk keeps its notes and its own places, and the knob sits in front of the note output, the
// built-in sound source and the merged file of DRAG / COPY.
//   velocity: a **ratio** every note goes through - x0 % is silence, x100 % is the strength the
//             file writes and where the knob starts, x400 % is four times as hard. A note leaves
//             with `ratio` times what the file wrote, clamped into MIDI's 1 .. 127 (a note-on
//             cannot be quieter than 1, so the last bit towards x0 % stops having an effect once
//             every note is already as soft as it can be). It stacks on the ratio of the
//             individual arrange item - the VIEWER's `Clip vel` dial, which reaches exactly as
//             far and turns exactly the same way.
bool Plugin::setMidiVelRatio(double ratio) {
   ratio = std::max(0.0, std::min(4.0, ratio));
   if (std::abs(_p_vel_out.load() - ratio) < 1e-9)
      return false;
   _p_vel_out.store(ratio);
   // The knob changes the **strength** of what is sounding, nothing else: whichever subject is
   // running - an arrangement or one library pattern - keeps the beat it stands on (0.16.2).
   rebuildPreviewPlan(previewKeepsPosition()); // what sounds now follows the knob
   invalidate();
   log(CLAP_LOG_INFO, "midi velocity: every note this plug-in sends is x%.0f%% now", ratio * 100.0);
   return true;
}

void Plugin::setConfirmPresetDelete(bool on) {
   const int want = on ? 1 : 0;
   if (_confirm_delete.load() == want)
      return;
   _confirm_delete.store(want);
   _settings.confirm_delete = on;
   persistSettings();
   log(CLAP_LOG_INFO, "settings: removing a preset %s asked for first", on ? "is" : "is not");
   invalidate();
}

// Where one key of the kit sits between the two speakers is the built-in sound source's own
// business (kick centre, hats right, crash left, the toms walked across). Since 0.16.5 nothing
// moves that place: the panning knobs are gone, and the note output says nothing about panning
// - the kit's own places are what a downstream drum module answers with.

// ------------------------------------------------------------------ favourite patterns
// A star on a LIBRARY row. The list is kept in the settings ini, not in the project: what
// one reaches for again and again is a habit of the person, and it should be there in the
// next project of the same session just the same. Since 0.15.2 the ini holds each pattern as
// a path **measured from** the library root or the user's own MIDI folder, so moving the
// library somewhere else - another drive, another folder - keeps every mark where it was
// put: this instance lays the references out on the folders it is actually walking.
void Plugin::favouriteFolders(std::wstring &root, std::vector<UserFolder> &users) const {
   // what is being scanned wins; before a scan has run, what the project or the ini named
   root = !_scanned_root.empty() ? _scanned_root : (!_st.root_folder.empty() ? _st.root_folder
                                                                            : _settings.root_folder);
   if (!_scanned_users.empty()) {
      users = _scanned_users;
      return;
   }
   users = _st.userFolderList();
   if (users.empty())
      users = effectiveUserFolders(_settings.user_folder, _settings.user_folders);
}

void Plugin::resolveFavourites() {
   std::wstring            root;
   std::vector<UserFolder> users;
   favouriteFolders(root, users);
   _favourites.clear();
   for (const std::wstring &ref : _settings.favourites) {
      const std::wstring p = favouritePathOf(ref, root, users, 0);
      if (!p.empty())
         _favourites.push_back(p);
   }
   // a star of one's own folders: the line says which of them, so several folders can be
   // listed without their marks ever landing in another one's place
   for (const UserFavourite &f : _settings.favourites_user) {
      const std::wstring p = favouritePathOf(f.ref, root, users, f.folder);
      if (!p.empty())
         _favourites.push_back(p);
   }
}

bool Plugin::isFavourite(const std::wstring &path) const {
   if (path.empty())
      return false;
   for (const std::wstring &f : _favourites)
      if (_wcsicmp(f.c_str(), path.c_str()) == 0)
         return true;
   return false;
}

bool Plugin::toggleFavourite(const std::wstring &path) {
   if (path.empty())
      return false;
   for (size_t i = 0; i < _favourites.size(); ++i) {
      if (_wcsicmp(_favourites[i].c_str(), path.c_str()) != 0)
         continue;
      _favourites.erase(_favourites.begin() + long(i));
      persistSettings();
      log(CLAP_LOG_INFO, "library: the favourite %s was un-marked (%zu left)", utf8FromWide(path).c_str(),
          _favourites.size());
      invalidate();
      return false;
   }
   _favourites.push_back(path);
   persistSettings();
   log(CLAP_LOG_INFO, "library: %s is a favourite now (%zu marked)", utf8FromWide(path).c_str(),
       _favourites.size());
   invalidate();
   return true;
}

void Plugin::clearFavourites() {
   if (_favourites.empty())
      return;
   const size_t was = _favourites.size();
   _favourites.clear();
   persistSettings();
   log(CLAP_LOG_INFO, "library: %zu favourite mark(s) were taken away", was);
   invalidate();
}

// A folder of one's own left the list. Its own stars go with it - a pattern of a folder that is
// out of the tree cannot be starred in it any more - and every star measured from a folder behind
// it moves up a place, because the ini names those folders by their place in the list (0.15.3).
// Without this, taking the first folder away would quietly re-point the stars of the others at
// the wrong folder.
void Plugin::shiftUserFavourites(size_t removed_index) {
   const std::vector<UserFolder> users = userFolders();
   if (removed_index >= users.size())
      return;
   const std::wstring gone = users[removed_index].path;

   bool changed = false;
   for (size_t i = _settings.favourites_user.size(); i-- > 0;) {
      const UserFavourite &f = _settings.favourites_user[i];
      if (size_t(f.folder) == removed_index + 1) {
         _settings.favourites_user.erase(_settings.favourites_user.begin() + long(i));
         changed = true;
      } else if (size_t(f.folder) > removed_index + 1) {
         _settings.favourites_user[i].folder--;
         changed = true;
      }
   }
   // a star that stood inside the folder itself leaves too: it would otherwise be written back
   // as a whole path, which is not what an ini of this build carries
   for (size_t i = _favourites.size(); i-- > 0;)
      if (pathInsideFolder(_favourites[i], gone))
         _favourites.erase(_favourites.begin() + long(i));
   resolveFavourites();
   if (changed)
      persistSettings();
   log(CLAP_LOG_INFO, "library: the marks of the user midi folder %zu were re-laid (%zu left)",
       removed_index + 1, _settings.favourites_user.size());
}

// -------------------------------------------------- the grid of the VIEWER's note editor
// The roll snaps its notes to one of a handful of places on the beat, and the choice belongs
// to the song: a metal fill is written on sixteenths, a swing pattern is not.
void Plugin::setRollSnap(bool on, int div) {
   if (div < 0)
      div = 0;
   if (div >= kRollSnapCount)
      div = kRollSnapCount - 1;
   if (_st.roll_snap_on == on && _st.roll_snap_div == div)
      return;
   _st.roll_snap_on  = on;
   _st.roll_snap_div = div;
   markDirty();
   invalidate();
   log(CLAP_LOG_INFO, "roll: the note grid is %s (%s = %.4f beats per step)", on ? "snapping" : "free",
       kRollSnapNames[div], rollSnapBeats(div, 4.0));
}

// ------------------------------------------------------------------ undo / redo
// A step is taken **before** the gesture, so an undo goes back to what was on screen when
// the pointer went down - not to the middle of the drag that follows it.
HistoryStep Plugin::makeHistoryStep() const {
   HistoryStep s;
   s.clips       = _st.arrangement.clips; // the note copies ride along as shared_ptr
   s.next_id     = _st.arrangement.next_id;
   s.loop_start  = _st.loop_start_beat;
   s.loop_end    = _st.loop_end_beat;
   s.loop_active = _st.loop_active;
   return s;
}

void Plugin::applyHistoryStep(const HistoryStep &step) {
   Arrangement &arr = _st.arrangement;
   arr.clips        = step.clips;
   arr.next_id      = step.next_id;
   arr.lanes.clear(); // the lanes are packed from the clips: they follow at once
   _st.loop_start_beat = step.loop_start;
   _st.loop_end_beat   = step.loop_end;
   _st.loop_active     = step.loop_active;
   arrangementChanged(); // plan + dirty + repaint
}

void Plugin::pushHistory(const wchar_t *what) {
   HistoryStep s    = makeHistoryStep();
   s.what           = what ? std::wstring(what) : std::wstring();
   _undo.push_back(std::move(s));
   if (_undo.size() > kHistoryDepth)
      _undo.erase(_undo.begin());
   _redo.clear(); // what was taken back is not reachable twice
}

bool Plugin::undoArrange() {
   if (_undo.empty())
      return false;
   HistoryStep before = _undo.back();
   _undo.pop_back();
   HistoryStep now    = makeHistoryStep();
   now.what           = before.what;
   _redo.push_back(std::move(now));
   applyHistoryStep(before);
   log(CLAP_LOG_INFO, "undo: %s (%zu clips now)",
       utf8FromWide(before.what.empty() ? std::wstring(L"the last change") : before.what).c_str(),
       _st.arrangement.clips.size());
   return true;
}

bool Plugin::redoArrange() {
   if (_redo.empty())
      return false;
   HistoryStep after  = _redo.back();
   _redo.pop_back();
   HistoryStep now    = makeHistoryStep();
   now.what           = after.what;
   _undo.push_back(std::move(now));
   applyHistoryStep(after);
   log(CLAP_LOG_INFO, "redo: %s (%zu clips now)",
       utf8FromWide(after.what.empty() ? std::wstring(L"that change again") : after.what).c_str(),
       _st.arrangement.clips.size());
   return true;
}

void Plugin::clearHistory() {
   _undo.clear();
   _redo.clear();
}

std::wstring Plugin::undoLabel() const {
   if (_undo.empty())
      return std::wstring();
   const std::wstring &what = _undo.back().what;
   return what.empty() ? std::wstring(L"the last change") : what;
}

std::wstring Plugin::redoLabel() const {
   if (_redo.empty())
      return std::wstring();
   const std::wstring &what = _redo.back().what;
   return what.empty() ? std::wstring(L"that change again") : what;
}

bool Plugin::buildMergedMidi(bool selected_only, MidiData &out, bool normalize) {
   std::vector<std::shared_ptr<const MidiData>> keep;
   std::vector<MergeClip>                       clips;

   for (const Clip &c : _st.arrangement.clips) {
      if (selected_only && !c.selected)
         continue;
      if (c.muted)
         continue; // a muted clip never reaches the merged file either
      // each clip brings its own note data: an edited clip plays its own notes,
      // an untouched one plays the library file (which is never written to)
      const std::shared_ptr<const MidiData> m = midiForClip(c);
      if (!m || m->notes.empty())
         continue;
      keep.push_back(m);
      MergeClip mc;
      mc.src              = keep.back().get();
      mc.start_beat       = c.start_beat;
      mc.length_beats     = c.length_beats;
      mc.src_offset_beats = c.src_offset_beats; // a cut or left-stretched clip
      mc.vel_scale        = c.vel_scale * midiVelRatio(); // the item's own ratio, and the
                                                             // window's knob on top of it
      clips.push_back(mc);
   }
   if (clips.empty())
      return false;

   out = mergeMidi(clips, _st.ppq, normalize, _st.expand_repeats);
   _st.note_map.apply(out); // "this key plays that key", everywhere the same way

   // Nothing is said about panning in a file that leaves this plug-in: the `pan` knob of the
   // window (0.16.1) and the one of a single item (0.16.3) are gone since 0.16.5, so no
   // channel 10 control change is added at the notes' ticks. What the source files hold stays
   // what they hold.
   return !out.notes.empty();
}

static bool ensureDir(const std::wstring &dir) {
   if (dir.empty())
      return false;
   if (dirExists(dir))
      return true;
   const DWORD err = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
   return err == ERROR_SUCCESS || err == ERROR_ALREADY_EXISTS;
}

std::wstring Plugin::exportFolder() const {
   // 1. the folder picked in the gui (also kept in the ini), 2. the ini of an
   // earlier session, 3. %TEMP%\EZ-MIDIViewer as the last resort.
   const std::wstring picked = _st.export_folder.empty() ? _settings.export_folder : _st.export_folder;
   if (!picked.empty() && ensureDir(picked))
      return picked;

   wchar_t tmp[MAX_PATH * 4] = {0};
   const DWORD n = GetTempPathW(MAX_PATH * 4 - 4, tmp);
   if (n == 0)
      return std::wstring();

   std::wstring dir = std::wstring(tmp, n) + kTempFolderName;
   if (!ensureDir(dir))
      return std::wstring();
   return dir;
}

void Plugin::setExportFolder(const std::wstring &path) {
   if (path == _st.export_folder)
      return;
   _st.export_folder = path;
   markDirty();
   log(CLAP_LOG_INFO, "export folder: %s",
       utf8FromWide(path.empty() ? std::wstring(L"(the default temp folder)") : path).c_str());
   persistSettings();
}

// The folder a merged file lands in when the user never picked one: %TEMP%\EZ-MIDIViewer.
// It is the tool's own folder, which is what makes it safe to clean up again (see
// purgeTempFiles) - a folder the user chose is never swept.
static std::wstring defaultTempFolder() {
   wchar_t tmp[MAX_PATH * 4] = {0};
   const DWORD n = GetTempPathW(MAX_PATH * 4 - 4, tmp);
   if (n == 0)
      return std::wstring();
   return std::wstring(tmp, n) + kTempFolderName;
}

// Every merged .mid this tool wrote into one folder, by its leaf stem. A folder of our own,
// so nothing else in it is touched - and a file the DAW still holds open simply survives
// the attempt, which is the right answer.
static int sweepTempFolder(const std::wstring &dir) {
   if (dir.empty())
      return 0;
   const std::wstring pattern = dir + L"\\*.mid";
   WIN32_FIND_DATAW   fd      = {};
   const HANDLE       h       = FindFirstFileW(pattern.c_str(), &fd);
   if (h == INVALID_HANDLE_VALUE)
      return 0;
   int removed = 0;
   do {
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
         continue;
      const std::wstring leaf(fd.cFileName);
      if (leaf.rfind(kExportLeafStem, 0) != 0)
         continue;
      if (DeleteFileW((dir + L"\\" + leaf).c_str()))
         ++removed;
   } while (FindNextFileW(h, &fd));
   FindClose(h);
   return removed;
}

bool Plugin::forgetTempFile(const std::wstring &path) {
   if (path.empty())
      return false;
   const bool gone = DeleteFileW(path.c_str()) != FALSE;
   for (size_t i = 0; i < _temp_files.size(); ++i) {
      if (_wcsicmp(_temp_files[i].c_str(), path.c_str()) == 0) {
         _temp_files.erase(_temp_files.begin() + long(i));
         break;
      }
   }
   if (gone)
      log(CLAP_LOG_INFO, "temp: the merged file %s was removed", utf8FromWide(path).c_str());
   return gone;
}

// What this instance wrote for DRAG / COPY, plus whatever an older run of this tool left in
// its own temp folder. The gui calls this when a drag came to an end; init() calls it once,
// so a folder that filled up over a hundred sessions starts empty again.
int Plugin::purgeTempFiles() {
   int removed = 0;
   const std::vector<std::wstring> tracked = _temp_files;
   for (const std::wstring &f : tracked)
      if (DeleteFileW(f.c_str()))
         ++removed;
   _temp_files.clear();

   removed += sweepTempFolder(defaultTempFolder());

   if (removed > 0)
      log(CLAP_LOG_INFO, "temp: %d merged file(s) were removed from the temp folders", removed);
   return removed;
}

std::wstring Plugin::exportArrangement(bool selected_only, std::wstring *error, bool hand_off) {
   MidiData merged;
   if (!buildMergedMidi(selected_only, merged)) {
      if (error)
         *error = L"nothing to export: add some clips first";
      return std::wstring();
   }

   const std::wstring dir = exportFolder();
   if (dir.empty()) {
      if (error)
         *error = L"cannot reach the export folder";
      return std::wstring();
   }

   SYSTEMTIME now;
   GetLocalTime(&now);
   // The leaf carries the name of the tool, so a .mid lying in the temp folder says
   // where it came from: ez_midiviewer_20261123_110623.mid
   wchar_t stamp[48] = {0};
   ezSwprintf(stamp, 48, L"%04d%02d%02d_%02d%02d%02d", now.wYear, now.wMonth, now.wDay, now.wHour,
                 now.wMinute, now.wSecond);
   const std::wstring stem = std::wstring(kExportLeafStem) + stamp;
   std::wstring       path = joinPath(dir, stem + L".mid");
   for (int n = 2; n < 1000 && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; ++n)
      path = joinPath(dir, stem + L"_" + std::to_wstring(n) + L".mid");

   const std::vector<uint8_t> bytes = buildMidi(merged);
   if (!writeFileBytes(path, bytes.data(), bytes.size())) {
      if (error)
         *error = L"cannot write " + path;
      return std::wstring();
   }

   _last_export = path;
   _drag_file   = path;

   // DRAG / COPY only ever need the file for as long as the DAW reads it. It is remembered
   // here so it can go again; the file that was handed over a moment ago is superseded by
   // this one, so it is taken away right now (a folder the user picked as the export
   // destination is not swept at start-up - only the tool's own temp folder is).
   if (hand_off) {
      // Every file an earlier DRAG / COPY handed over is superseded by this one: the window
      // it was aimed at has read it during the drop, or the user never came back with a
      // paste. A file some program still holds open survives the attempt, which is the right
      // answer - it goes at the next export, at the end of a drag, or with the instance.
      int superseded = 0;
      for (const std::wstring &f : _temp_files)
         if (_wcsicmp(f.c_str(), path.c_str()) != 0 && DeleteFileW(f.c_str()))
            ++superseded;
      if (superseded)
         log(CLAP_LOG_INFO, "temp: %d merged file(s) of the previous DRAG / COPY were removed", superseded);
      _temp_files.clear();
      _temp_files.push_back(path);
   }

   log(CLAP_LOG_INFO, "exported %d notes -> %s", int(merged.notes.size()), utf8FromWide(path).c_str());
   invalidate();
   return path;
}

std::wstring Plugin::lastExportPath() const { return _last_export; }

// The gui corner grip wants a different client size. Asks the host first: only
// an embedded window belongs to the host, a floating one is ours to resize.
bool Plugin::requestHostResize(uint32_t width, uint32_t height) {
   if (width < 320 || height < 240)
      return false;
   if (!_host.host || !_host.gui || !_host.gui->request_resize)
      return false;
   const bool accepted = _host.gui->request_resize(_host.host, width, height) != false;
   log(CLAP_LOG_DEBUG, "gui: resize request %ux%u -> %s", width, height, accepted ? "accepted" : "refused");
   return accepted;
}









} // namespace tmv
