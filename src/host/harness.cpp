// tmharness - a tiny self made CLAP host used to load, drive and verify the
// "EZ-MIDIViewer" plug-in without any DAW.
//
//   tmharness.exe [options] <plug-in.clap>
//     --gui <ms>           open a window embedding the plug-in gui for <ms> ms
//     --shot <file.bmp>    capture the plug-in window (needs --gui)
//     --keys               drive the gui with keyboard shortcuts (needs --gui)
//     --audio              feed the plug-in output to the default waveOut device
//     --mididata <folder>  set EZMV_MIDI_ROOT before loading the plug-in
//     --state <file>       write the saved state into this file
//     --verbose            print every plug-in log line
//
// Everything below goes through the CLAP ABI only, so each check is a real host
// side verification: entry + factory, extensions, ports, parameters, process(),
// note output, the state round trip and the gui protocol.
#include <algorithm>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

#include <windows.h>

#include <ole2.h>
#include <oleidl.h> // IDropTarget: this host plays a DAW with a drop target of its own
#include <shellapi.h>

#include <mmreg.h>
#include <mmsystem.h>

#include <clap/entry.h>
#include <clap/host.h>
#include <clap/plugin.h>
#include <clap/process.h>
#include <clap/stream.h>
#include <clap/audio-buffer.h>
#include <clap/events.h>
#include <clap/fixedpoint.h>
#include <clap/ext/audio-ports.h>
#include <clap/ext/gui.h>
#include <clap/ext/log.h>
#include <clap/ext/note-ports.h>
#include <clap/ext/params.h>
#include <clap/ext/state.h>
#include <clap/ext/timer-support.h>
#include <clap/factory/plugin-factory.h>
#include <clap/plugin-features.h>

#include "core/midi.h"
#include "core/model.h"
#include "core/state.h"
#include "core/tree.h"
#include "gui/gui.h" // the layout metrics + the drop automation hook

namespace {

// ------------------------------------------------------------------ options
struct Options {
   std::wstring plugin;
   std::wstring mididata;
   std::wstring shot;
   std::wstring state_file;
   std::wstring settings; // the settings ini of this run (EZMV_SETTINGS)
   std::wstring drop_file; // filled from the scanned library, used by the ui probes
   long         gui_ms  = 0;
   bool         keys    = false;
   bool         audio   = false;
   bool         verbose = false;
   uint32_t     width   = 1280;
   uint32_t     height  = 800;
};

// ------------------------------------------------------------------ checks
int                      g_pass    = 0;
int                      g_fail    = 0;
bool                     g_verbose = false;
std::vector<std::string> g_log;

void check(bool cond, const char *fmt, ...) {
   char buffer[768];
   va_list ap;
   va_start(ap, fmt);
   std::vsnprintf(buffer, sizeof(buffer), fmt, ap);
   va_end(ap);

   if (cond) {
      ++g_pass;
      std::printf("  ok    %s\n", buffer);
   } else {
      ++g_fail;
      std::printf("  FAIL  %s\n", buffer);
   }
}

bool logHas(const char *needle) {
   for (const auto &line : g_log)
      if (line.find(needle) != std::string::npos)
         return true;
   return false;
}

std::string logWith(const char *needle) {
   for (auto it = g_log.rbegin(); it != g_log.rend(); ++it)
      if (it->find(needle) != std::string::npos)
         return *it;
   return std::string();
}

// How many log lines carry `needle`: the way the harness notices something that
// happened once more (an in-memory note copy, a second drag, ...).
int logCount(const char *needle) {
   int n = 0;
   for (const auto &line : g_log)
      if (line.find(needle) != std::string::npos)
         ++n;
   return n;
}

// The last few log lines holding `needle`: handy when a click landed somewhere
// other than the intended control.
void logTail(const char *needle, int count = 5) {
   int shown = 0;
   for (auto it = g_log.rbegin(); it != g_log.rend() && shown < count; ++it)
      if (it->find(needle) != std::string::npos) {
         std::printf("    [log] %s\n", it->c_str());
         ++shown;
      }
}

// ------------------------------------------------------------------ host state
std::vector<clap_id> g_timers;
bool                 g_wake_process  = false;
bool                 g_wake_callback = false;
bool                 g_flush_request = false;
int                  g_mark_dirty    = 0;
int                  g_param_rescan  = 0;
HWND                 g_host_window   = nullptr;
HWND                 g_plug_window   = nullptr;

void CLAP_ABI hostLog(const clap_host_t *, int severity, const char *text) {
   if (!text)
      return;
   g_log.emplace_back(text);
   if (g_verbose || severity >= CLAP_LOG_WARNING)
      std::printf("  [plug-in %d] %s\n", severity, text);
}

bool CLAP_ABI hostRegisterTimer(const clap_host_t *, uint32_t period_ms, clap_id *timer_id) {
   (void)period_ms; // the plug-in decides the period, the host only drives it
   if (!timer_id)
      return false;
   static clap_id next_id = 1;
   *timer_id              = next_id++;
   g_timers.push_back(*timer_id);
   return true;
}

bool CLAP_ABI hostUnregisterTimer(const clap_host_t *, clap_id timer_id) {
   const auto it = std::find(g_timers.begin(), g_timers.end(), timer_id);
   if (it == g_timers.end())
      return false;
   g_timers.erase(it);
   return true;
}

void CLAP_ABI hostParamsRescan(const clap_host_t *, uint32_t) { ++g_param_rescan; }
void CLAP_ABI hostParamsClear(const clap_host_t *, clap_id, uint32_t) {}
void CLAP_ABI hostParamsRequestFlush(const clap_host_t *) { g_flush_request = true; }

void CLAP_ABI hostStateMarkDirty(const clap_host_t *) { ++g_mark_dirty; }

void CLAP_ABI hostGuiResizeHintsChanged(const clap_host_t *) {}

// plug-in initiated resize (the corner grip): like a real DAW we grow our own ui
// area so the embedded window gets a matching WM_SIZE
int g_resize_requests = 0;
uint32_t g_resize_w   = 0;
uint32_t g_resize_h   = 0;

bool CLAP_ABI hostGuiRequestResize(const clap_host_t *, uint32_t width, uint32_t height) {
   ++g_resize_requests;
   g_resize_w = width;
   g_resize_h = height;
   if (g_host_window) {
      RECT wr{};
      GetWindowRect(g_host_window, &wr);
      RECT want{0, 0, LONG(width), LONG(height)};
      AdjustWindowRectEx(&want, DWORD(GetWindowLongW(g_host_window, GWL_STYLE)), FALSE,
                         DWORD(GetWindowLongW(g_host_window, GWL_EXSTYLE)));
      SetWindowPos(g_host_window, nullptr, wr.left, wr.top, want.right - want.left, want.bottom - want.top,
                   SWP_NOZORDER);
      RECT rc{};
      GetClientRect(g_host_window, &rc);
      std::printf("  [host] resize request %ux%u -> client %ldx%ld\n", width, height, rc.right - rc.left,
                  rc.bottom - rc.top);
   }
   return true;
}

bool CLAP_ABI hostGuiRequestShow(const clap_host_t *) { return true; }
bool CLAP_ABI hostGuiRequestHide(const clap_host_t *) { return true; }

void CLAP_ABI hostGuiClosed(const clap_host_t *, bool was_destroyed) {
   std::printf("  [host] gui closed, destroyed=%d\n", was_destroyed ? 1 : 0);
}

bool CLAP_ABI hostAudioPortsFlagSupported(const clap_host_t *, uint32_t) { return true; }
void CLAP_ABI hostAudioPortsRescan(const clap_host_t *, uint32_t) {}

uint32_t CLAP_ABI hostNoteDialects(const clap_host_t *) {
   return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
}
void CLAP_ABI hostNotePortsRescan(const clap_host_t *, uint32_t) {}

const clap_host_log_t          kHostLog{&hostLog};
const clap_host_timer_support_t kHostTimer{&hostRegisterTimer, &hostUnregisterTimer};
const clap_host_params_t       kHostParams{&hostParamsRescan, &hostParamsClear, &hostParamsRequestFlush};
const clap_host_state_t        kHostState{&hostStateMarkDirty};
const clap_host_gui_t          kHostGui{&hostGuiResizeHintsChanged, &hostGuiRequestResize, &hostGuiRequestShow,
                               &hostGuiRequestHide, &hostGuiClosed};
const clap_host_audio_ports_t  kHostAudioPorts{&hostAudioPortsFlagSupported, &hostAudioPortsRescan};
const clap_host_note_ports_t   kHostNotePorts{&hostNoteDialects, &hostNotePortsRescan};

const void *CLAP_ABI hostGetExtension(const clap_host_t *, const char *id) {
   if (!id)
      return nullptr;
   if (std::strcmp(id, CLAP_EXT_LOG) == 0)
      return &kHostLog;
   if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0)
      return &kHostTimer;
   if (std::strcmp(id, CLAP_EXT_PARAMS) == 0)
      return &kHostParams;
   if (std::strcmp(id, CLAP_EXT_STATE) == 0)
      return &kHostState;
   if (std::strcmp(id, CLAP_EXT_GUI) == 0)
      return &kHostGui;
   if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0)
      return &kHostAudioPorts;
   if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0)
      return &kHostNotePorts;
   return nullptr;
}

void CLAP_ABI hostRequestRestart(const clap_host_t *) {}
void CLAP_ABI hostRequestProcess(const clap_host_t *) { g_wake_process = true; }
void CLAP_ABI hostRequestCallback(const clap_host_t *) { g_wake_callback = true; }

clap_host_t makeHost() {
   clap_host_t h;
   std::memset(&h, 0, sizeof(h));
   h.clap_version       = CLAP_VERSION_INIT;
   h.host_data          = nullptr;
   h.name               = "tmharness";
   h.vendor             = "dora3dora";
   h.url                = "local";
   h.version            = "0.6.0";
   h.get_extension      = &hostGetExtension;
   h.request_restart    = &hostRequestRestart;
   h.request_process    = &hostRequestProcess;
   h.request_callback   = &hostRequestCallback;
   return h;
}

// ------------------------------------------------------------------ event lists
// The plug-in pushes copies of its events into these lists, the harness reads
// them back after every process() call.
struct EventStore {
   struct Slot {
      alignas(16) unsigned char bytes[128];
   };
   std::deque<Slot> slots;

   void clear() { slots.clear(); }
   size_t count() const { return slots.size(); }

   const clap_event_header_t *at(size_t i) const {
      return reinterpret_cast<const clap_event_header_t *>(slots[i].bytes);
   }
};

uint32_t CLAP_ABI inSize(const clap_input_events_t *list) {
   return uint32_t(static_cast<EventStore *>(list->ctx)->count());
}

const clap_event_header_t *CLAP_ABI inGet(const clap_input_events_t *list, uint32_t index) {
   auto *store = static_cast<EventStore *>(list->ctx);
   return index < store->count() ? store->at(size_t(index)) : nullptr;
}

bool CLAP_ABI outPush(const clap_output_events_t *list, const clap_event_header_t *event) {
   auto *store = static_cast<EventStore *>(list->ctx);
   if (!event || event->size == 0 || event->size > 128)
      return false;
   EventStore::Slot slot;
   std::memcpy(slot.bytes, event, event->size);
   store->slots.push_back(slot);
   return true;
}

// ------------------------------------------------------------------ streams
struct MemOut {
   std::vector<uint8_t> data;
};

int64_t CLAP_ABI memWrite(const clap_ostream_t *s, const void *buf, uint64_t n) {
   auto      *m = static_cast<MemOut *>(s->ctx);
   const auto *p = static_cast<const uint8_t *>(buf);
   m->data.insert(m->data.end(), p, p + size_t(n));
   return int64_t(n);
}

struct MemIn {
   const std::vector<uint8_t> *data = nullptr;
   size_t                      pos  = 0;
};

int64_t CLAP_ABI memRead(const clap_istream_t *s, void *buf, uint64_t n) {
   auto *m = static_cast<MemIn *>(s->ctx);
   if (!m->data || m->pos >= m->data->size())
      return 0;
   const size_t take = std::min<size_t>(size_t(n), m->data->size() - m->pos);
   std::memcpy(buf, m->data->data() + m->pos, take);
   m->pos += take;
   return int64_t(take);
}

// ------------------------------------------------------------------ library
// Collects .mid paths through the same core scanner the plug-in uses so the
// harness can build a realistic arrangement without any DAW.
std::vector<std::wstring> collectMidiFiles(const std::wstring &root, size_t want) {
   std::vector<std::wstring> out;
   if (root.empty())
      return out;

   tmv::TreeSnapshot tree;
   std::wstring      err;
   if (!tmv::scanTree(root, tree, err))
      return out;

   for (size_t i = 0; i < tree.nodes.size() && out.size() < want; ++i) {
      const tmv::TNode &n = tree.nodes[i];
      if (!n.isMidi()) // the tree holds the library's entries too now: only .mid rows count
         continue;
      tmv::MidiData m;
      if (!tmv::parseMidiFile(n.path, m) || m.notes.size() < 12 || m.division <= 0)
         continue;
      if (m.lengthBeats() < 1.0)
         continue;
      out.push_back(n.path);
   }
   return out;
}

std::vector<uint8_t> buildStatePayload(const std::wstring &root, const std::vector<std::wstring> &files) {
   tmv::PluginState st;
   st.root_folder    = root;
   st.selected_path  = files.empty() ? std::wstring() : files.front();
   st.expanded       = {root};

   // open the first two folder levels as well: that gives the library tree more
   // rows than the pane can show, which the scroll tests need
   {
      tmv::TreeSnapshot tree;
      std::wstring      err;
      if (tmv::scanTree(root, tree, err)) {
         for (const tmv::TNode &n : tree.nodes)
            if (n.isFolder() && n.depth <= 1)
               st.expanded.push_back(n.path);
      }
   }
   st.color_index    = 2;
   st.preview_level  = 0.75;
   st.preview_loop   = true;
   st.note_out       = true;
   st.expand_repeats = true;
   // this project explicitly asks for the built-in synth: the audio-out checks below
   // measure it. A fresh instance keeps it off - see verifyPortsAndParams().
   st.audio_out      = true;
   st.ppq            = 9600;

   tmv::Arrangement &a = st.arrangement;
   a.snap_beats   = 4.0;
   a.px_per_beat  = 24.0;
   a.view_beat    = 0.0;
   a.bpm_fallback = 120.0;
   a.next_id      = 1;

   double at = 0.0;
   for (size_t i = 0; i < files.size(); ++i) {
      tmv::MidiData m;
      double        len = 4.0;
      if (tmv::parseMidiFile(files[i], m) && m.lengthBeats() > 1.0)
         len = std::min(4.0, std::floor(m.lengthBeats())); // short clips keep the test quick

      const size_t sep = files[i].find_last_of(L"\\/");
      tmv::Clip    c;
      c.id           = a.next_id++;
      c.path         = files[i];
      c.label        = tmv::displayFileName(files[i].substr(sep + 1));
      c.start_beat   = at;
      c.length_beats = len;
      c.rgba         = tmv::paletteColor(int(i) % 4);
      a.clips.push_back(c);
      at += len;
   }

   tmv::BinWriter w;
   tmv::writePluginState(st, w);
   return w.data();
}

// ------------------------------------------------------------------ runner
// Drives process() the way a DAW would: fixed blocks, a transport structure,
// planar 32 bit output buffers and both event lists.
struct Runner {
   static constexpr uint32_t kMaxFrames = 1024;

   const clap_plugin_t *plugin = nullptr;

   EventStore           in;
   EventStore           out;
   clap_input_events_t  in_list{};
   clap_output_events_t out_list{};

   float                  left[kMaxFrames]  = {0.0f};
   float                  right[kMaxFrames] = {0.0f};
   float                 *chan[2]           = {nullptr, nullptr};
   clap_audio_buffer_t    audio{};
   clap_event_transport_t tr{};

   int64_t steady = 0;
   double  sr     = 48000.0;
   double  bpm    = 120.0;
   double  beat   = 0.0;
   int     tsig_num = 4;
   int     tsig_den = 4;

   double peak = 0.0;
   int    note_ons = 0, note_offs = 0, param_events = 0, other_events = 0;
   int    pan_cc_events = 0; // CC10 on channel 9: where a hit this plug-in sends belongs (0.16.1)
   int    key_min = 999, key_max = -1;
   int    blocks_sleep = 0, blocks_run = 0;

   void init(const clap_plugin_t *p) {
      plugin         = p;
      in_list.ctx    = &in;
      in_list.size   = &inSize;
      in_list.get    = &inGet;
      out_list.ctx   = &out;
      out_list.try_push = &outPush;

      chan[0]            = left;
      chan[1]            = right;
      audio.data32       = chan;
      audio.data64       = nullptr;
      audio.channel_count = 2;
      audio.latency      = 0;
      audio.constant_mask = 0;
   }

   void setTransport(double tempo, double at_beat, bool playing) {
      bpm  = tempo > 1.0 ? tempo : 120.0;
      beat = at_beat;

      std::memset(&tr, 0, sizeof(tr));
      tr.header.size     = sizeof(tr);
      tr.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      tr.header.type     = CLAP_EVENT_TRANSPORT;
      tr.header.time     = 0;
      tr.flags           = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE
                    | CLAP_TRANSPORT_HAS_SECONDS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
      if (playing)
         tr.flags |= CLAP_TRANSPORT_IS_PLAYING;

      tr.song_pos_beats   = clap_beattime(std::llround(beat * double(CLAP_BEATTIME_FACTOR)));
      tr.song_pos_seconds = clap_sectime(std::llround(beat * 60.0 / bpm * double(CLAP_SECTIME_FACTOR)));
      tr.tempo            = bpm;
      tr.tempo_inc        = 0.0;
      tr.loop_start_beats = 0;
      tr.loop_end_beats   = clap_beattime(std::llround(128.0 * double(CLAP_BEATTIME_FACTOR)));
      tr.bar_start        = clap_beattime(std::llround(std::floor(beat / double(tsig_num))
                                                 * double(tsig_num) * double(CLAP_BEATTIME_FACTOR)));
      tr.bar_number       = int32_t(std::floor(beat / double(tsig_num)));
      tr.tsig_num         = uint16_t(tsig_num);
      tr.tsig_denom       = uint16_t(tsig_den);
   }

   void pushNoteOn(uint32_t frame, int key, double vel) {
      clap_event_note_t e;
      std::memset(&e, 0, sizeof(e));
      e.header.size     = sizeof(e);
      e.header.time     = frame;
      e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      e.header.type     = CLAP_EVENT_NOTE_ON;
      e.note_id         = -1;
      e.port_index      = 0;
      e.channel         = 9;
      e.key             = int16_t(key);
      e.velocity        = vel;
      in.slots.push_back(EventStore::Slot{});
      std::memcpy(in.slots.back().bytes, &e, sizeof(e));
   }

   void pushNoteOff(uint32_t frame, int key) {
      clap_event_note_t e;
      std::memset(&e, 0, sizeof(e));
      e.header.size     = sizeof(e);
      e.header.time     = frame;
      e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      e.header.type     = CLAP_EVENT_NOTE_OFF;
      e.note_id         = -1;
      e.port_index      = 0;
      e.channel         = 9;
      e.key             = int16_t(key);
      e.velocity        = 0.0;
      in.slots.push_back(EventStore::Slot{});
      std::memcpy(in.slots.back().bytes, &e, sizeof(e));
   }

   void pushParam(clap_id id, double value) {
      clap_event_param_value_t e;
      std::memset(&e, 0, sizeof(e));
      e.header.size     = sizeof(e);
      e.header.time     = 0;
      e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      e.header.type     = CLAP_EVENT_PARAM_VALUE;
      e.param_id        = id;
      e.note_id         = -1;
      e.port_index      = -1;
      e.channel         = -1;
      e.key             = -1;
      e.value           = value;
      in.slots.push_back(EventStore::Slot{});
      std::memcpy(in.slots.back().bytes, &e, sizeof(e));
   }

   void harvest() {
      for (size_t i = 0; i < out.count(); ++i) {
         const clap_event_header_t *h = out.at(i);
         switch (h->type) {
            case CLAP_EVENT_NOTE_ON: {
               const auto *n = reinterpret_cast<const clap_event_note_t *>(h);
               ++note_ons;
               key_min = std::min(key_min, int(n->key));
               key_max = std::max(key_max, int(n->key));
               break;
            }
            case CLAP_EVENT_NOTE_OFF:
            case CLAP_EVENT_NOTE_END:
            case CLAP_EVENT_NOTE_CHOKE:
               ++note_offs;
               break;
            case CLAP_EVENT_PARAM_VALUE:
            case CLAP_EVENT_PARAM_GESTURE_BEGIN:
            case CLAP_EVENT_PARAM_GESTURE_END:
               ++param_events;
               break;
            case CLAP_EVENT_MIDI: {
               // The note output speaks the place of a hit as a plain MIDI control change
               // (0.16.1), so the pan knob can be counted from what really left.
               const auto *m = reinterpret_cast<const clap_event_midi_t *>(h);
               if (m->data[0] == 0xB9 && m->data[1] == 10)
                  ++pan_cc_events;
               ++other_events;
               break;
            }
            default:
               ++other_events;
               break;
         }
      }
   }

   // runs `blocks` process() calls of `frames` frames, `host_playing` sets the
   // transport playing flag; the returned value is the number of blocks.
   int run(int blocks, uint32_t frames, bool host_playing) {
      if (frames > kMaxFrames)
         frames = kMaxFrames;

      for (int b = 0; b < blocks; ++b) {
         setTransport(bpm, beat, host_playing);
         for (uint32_t f = 0; f < frames; ++f)
            left[f] = right[f] = 0.0f;

         clap_process_t proc;
         std::memset(&proc, 0, sizeof(proc));
         proc.steady_time         = steady;
         proc.frames_count        = frames;
         proc.transport           = &tr;
         proc.audio_inputs        = nullptr;
         proc.audio_outputs       = &audio;
         proc.audio_inputs_count  = 0;
         proc.audio_outputs_count = 1;
         proc.in_events           = &in_list;
         proc.out_events          = &out_list;

         out.clear();
         const clap_process_status status = plugin->process(plugin, &proc);
         if (status == CLAP_PROCESS_SLEEP)
            ++blocks_sleep;
         else
            ++blocks_run;

         for (uint32_t f = 0; f < frames; ++f) {
            peak = std::max(peak, double(std::abs(left[f])));
            peak = std::max(peak, double(std::abs(right[f])));
         }
         harvest();

         steady += int64_t(frames);
         beat += double(frames) * bpm / (60.0 * sr);
         in.clear();
      }
      return blocks;
   }

   // one block, used by the gui loop so the plug-in keeps hearing its host
   void tick(uint32_t frames, bool host_playing) { run(1, frames, host_playing); }
};

// ------------------------------------------------------------------ audio out
// A plain waveOut playback so the preview can actually be heard while the
// harness runs. Optional: --audio.
struct WaveDevice {
   static constexpr uint32_t kFrames = 512;
   static constexpr int      kHeads  = 4;

   HWAVEOUT          dev = nullptr;
   WAVEHDR           hdrs[kHeads];
   std::vector<char> raw[kHeads];
   bool              opened = false;

   bool open(uint32_t sr) {
      WAVEFORMATEX fmt;
      std::memset(&fmt, 0, sizeof(fmt));
      fmt.wFormatTag      = WAVE_FORMAT_IEEE_FLOAT;
      fmt.nChannels       = 2;
      fmt.nSamplesPerSec  = sr;
      fmt.wBitsPerSample  = 32;
      fmt.nBlockAlign     = 8;
      fmt.nAvgBytesPerSec = sr * 8;

      const MMRESULT r = waveOutOpen(&dev, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL);
      if (r != MMSYSERR_NOERROR || !dev) {
         std::printf("  [host] waveOut is not available (%u)\n", unsigned(r));
         dev    = nullptr;
         opened = false;
         return false;
      }
      for (int i = 0; i < kHeads; ++i) {
         raw[i].assign(size_t(kFrames) * 8, 0);
         std::memset(&hdrs[i], 0, sizeof(WAVEHDR));
         hdrs[i].lpData          = raw[i].data();
         hdrs[i].dwBufferLength  = DWORD(raw[i].size());
         waveOutPrepareHeader(dev, &hdrs[i], sizeof(WAVEHDR));
      }
      opened = true;
      return true;
   }

   void close() {
      if (!dev)
         return;
      waveOutReset(dev);
      for (int i = 0; i < kHeads; ++i)
         if (raw[i].data())
            waveOutUnprepareHeader(dev, &hdrs[i], sizeof(WAVEHDR));
      waveOutClose(dev);
      dev    = nullptr;
      opened = false;
   }

   int freeHeader() const {
      for (int i = 0; i < kHeads; ++i)
         if ((hdrs[i].dwFlags & WHDR_DONE) != 0 || hdrs[i].dwFlags == 0)
            return i;
      return -1;
   }

   void submit(int index, const float *l, const float *r, uint32_t frames) {
      if (index < 0 || !opened)
         return;
      float *out = reinterpret_cast<float *>(hdrs[index].lpData);
      for (uint32_t f = 0; f < frames; ++f) {
         out[f * 2 + 0] = l[f];
         out[f * 2 + 1] = r[f];
      }
      hdrs[index].dwFlags         = 0;
      hdrs[index].dwBytesRecorded = 0;
      waveOutWrite(dev, &hdrs[index], sizeof(WAVEHDR));
   }
};

// ------------------------------------------------------------------ capture
struct Shot {
   int    width    = 0;
   int    height   = 0;
   int    distinct = 0;
   double dominant = 1.0; // share of the most used colour on the probe grid
   double black    = 1.0; // share of the pure black pixels: unpainted window area
   bool   saved    = false;
   // Whether the window itself handed back readable pixels (PrintWindow, not flat). When
   // it does not, the picture is whatever the display shows at that rectangle - another
   // program's window, on a session that composites this one on the GPU. Point-by-point
   // comparisons then say nothing, and the checks that rely on them say so instead of
   // calling a working plug-in broken.
   bool   printed  = false;
   // The luminance of every probed point, in scan order: two captures of the same window
   // can then be compared point by point (gridDiff). That is how a change that only lives
   // for a moment - a heard note lighting a row, a row height moving by 0.2 px - is
   // verified without a human eye on a screenshot.
   std::vector<unsigned char> grid;
    // The whole picture as 24 bit BGR, top down, `pitch` bytes per row: a check that asks
    // **what colour is painted at this control** - the ARRANGE cursor's line, the VIEWER's
    // way-out button - reads here (0.16.2, for the two colours that build added).
    std::vector<unsigned char> bits;
    int                        pitch = 0;

    uint32_t pixelAt(int x, int y) const {
       if (x < 0 || y < 0 || x >= width || y >= height || bits.empty())
          return 0u;
       const unsigned char *p = bits.data() + size_t(y) * size_t(pitch) + size_t(x) * 3;
       return (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[0]);
    }
    // how many pixels of the whole picture sit within `tol` of one colour
    long colourCount(uint32_t rgb, int tol = 0) const {
       const int cr = int((rgb >> 16) & 0xFF), cg = int((rgb >> 8) & 0xFF), cb = int(rgb & 0xFF);
       long      n  = 0;
       for (int y = 0; y < height; ++y)
          for (int x = 0; x < width; ++x) {
             const uint32_t c = pixelAt(x, y);
             if (std::abs(int((c >> 16) & 0xFF) - cr) <= tol && std::abs(int((c >> 8) & 0xFF) - cg) <= tol
                 && std::abs(int(c & 0xFF) - cb) <= tol)
                ++n;
          }
       return n;
    }

};

// How many probed points differ between two captures. Points within 2 of luminance count
// as the same, so the anti-aliased edge of a glyph does not invent differences.
int gridDiff(const Shot &a, const Shot &b) {
   if (a.grid.size() != b.grid.size())
      return int(a.grid.size() + b.grid.size());
   int n = 0;
   for (size_t i = 0; i < a.grid.size(); ++i) {
      const int d = int(a.grid[i]) - int(b.grid[i]);
      if (d > 2 || d < -2)
         ++n;
   }
   return n;
}

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

// Grabs the client area of a window (Direct2D content included) and writes a
// 24 bit bmp so the result can be looked at afterwards.
Shot captureWindow(HWND hwnd, const std::wstring &file, bool from_screen = false) {
   Shot shot;
   if (!hwnd)
      return shot;

   RECT rc{};
   GetClientRect(hwnd, &rc);
   const int w = int(rc.right - rc.left);
   const int h = int(rc.bottom - rc.top);
   if (w < 16 || h < 16)
      return shot;

   // PrintWindow asks the window itself. A Direct2D / DXGI window is composited by the
   // desktop, so in some sessions that route hands back a flat image (all white or all
   // black) while the screen itself clearly shows the plug-in. When the pixels come back
   // flat, the same rectangle is read from the screen as a second opinion - the checks
   // below then speak about what is really on the display.
   BITMAPINFO info;
   std::memset(&info, 0, sizeof(info));
   info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
   info.bmiHeader.biWidth       = w;
   info.bmiHeader.biHeight      = -h; // top down
   info.bmiHeader.biPlanes      = 1;
   info.bmiHeader.biBitCount    = 24;
   info.bmiHeader.biCompression = BI_RGB;

   std::vector<unsigned char> bits;
   int                        stride = 0;

   auto grab = [&](bool from_screen) -> bool {
      HDC     screen = from_screen ? GetDC(nullptr) : GetDC(hwnd);
      HDC     mem    = CreateCompatibleDC(screen);
      HBITMAP bmp    = CreateCompatibleBitmap(screen, w, h);
      HBITMAP old    = static_cast<HBITMAP>(SelectObject(mem, bmp));

      bool ok = false;
      if (from_screen) {
         POINT tl{0, 0};
         ClientToScreen(hwnd, &tl);
         ok = BitBlt(mem, 0, 0, w, h, screen, tl.x, tl.y, SRCCOPY) != FALSE;
      } else {
         ok = PrintWindow(hwnd, mem, PW_CLIENTONLY | PW_RENDERFULLCONTENT) != FALSE;
      }

      stride = ((w * 3 + 3) / 4) * 4;
      bits.assign(size_t(stride) * size_t(h), 0);
      const int got = GetDIBits(mem, bmp, 0, UINT(h), bits.data(), &info, DIB_RGB_COLORS);

      SelectObject(mem, old);
      DeleteDC(mem);
      DeleteObject(bmp);
      ReleaseDC(from_screen ? nullptr : hwnd, screen);
      return ok && got > 0;
   };

   auto flat = [&]() { // one colour over the whole probe grid?
      uint32_t first = 0;
      bool     have  = false;
      for (int y = 0; y < h; y += 7) {
         for (int x = 0; x < w; x += 7) {
            const unsigned char *p = bits.data() + size_t(y) * size_t(stride) + size_t(x) * 3;
            const uint32_t       c = (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[0]);
            if (!have) {
               first = c;
               have  = true;
            } else if (c != first)
               return false;
         }
      }
      return true;
   };

   auto onScreen = [&]() { // is that rectangle really showing this window?
      POINT c{w / 2, h / 2};
      ClientToScreen(hwnd, &c);
      HWND top = WindowFromPoint(c);
      if (top == hwnd)
         return true;
      // a child of ours would be fine as well, anything else is another program
      for (HWND p = top; p; p = GetParent(p))
         if (p == hwnd)
            return true;
      BringWindowToTop(hwnd);
      SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      top = WindowFromPoint(c);
      if (top == hwnd)
         return true;
      for (HWND p = top; p; p = GetParent(p))
         if (p == hwnd)
            return true;
      return false;
   };

   // Raised for the duration of the grab: with another program's window sitting on top
   // of ours, every pixel check below would speak about that program - and the screen
   // route would read its colours too. The root of the window is what is raised (a child
   // of the host must not be reordered inside its parent), and topmost is taken back
   // afterwards.
   HWND        root         = GetAncestor(hwnd, GA_ROOT);
   const HWND  raise_target = root ? root : hwnd;
   const bool  was_topmost  = (GetWindowLongPtrW(raise_target, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
   SetWindowPos(raise_target, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

   bool taken = false;
   if (from_screen) {
      // straight to the display: some sessions hand PrintWindow a stale or empty surface
      // for a Direct2D window, and the rectangle on the screen is the picture that is real
      if (onScreen())
         taken = grab(true);
      else
         taken = grab(false);
      shot.printed = false;
   } else {
      taken = grab(false);
      shot.printed = taken && !flat(); // the window itself answered, in more than one colour
      if (taken && flat() && onScreen()) {
         std::printf("capture: the window itself handed back one flat colour, reading the "
                     "same rectangle from the screen instead\n");
         grab(true);
      }
   }

   if (!was_topmost)
      SetWindowPos(raise_target, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

   shot.width  = w;
   shot.height = h;
   if (!taken)
      return shot;
   // the picture itself, for the checks that ask about a colour at a control
   shot.bits   = bits;
   shot.pitch  = stride;

   std::vector<uint32_t> seen, counts;
   seen.reserve(1024);
   shot.grid.reserve(size_t(h / 3 + 2) * size_t(w / 3 + 2));
   long best = 0, probed = 0, dark = 0;
   for (int y = 0; y < h; y += 3) {
      for (int x = 0; x < w; x += 3) {
         const unsigned char *p = bits.data() + size_t(y) * size_t(stride) + size_t(x) * 3;
         const uint32_t       c = (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[0]);
         ++probed;
         shot.grid.push_back(unsigned char((((c >> 16) & 0xFF) * 3 + ((c >> 8) & 0xFF) * 5 + (c & 0xFF) * 2) >> 3));
         if (c == 0u)
            ++dark; // pure black means nothing was painted there
         auto it = std::find(seen.begin(), seen.end(), c);
         if (it == seen.end()) {
            seen.push_back(c);
            counts.push_back(0);
            it = seen.end() - 1;
         }
         const size_t idx = size_t(it - seen.begin());
         ++counts[idx];
         best = std::max(best, long(counts[idx]));
      }
   }
   shot.distinct = int(seen.size());
   shot.dominant = probed ? double(best) / double(probed) : 1.0;
   shot.black    = probed ? double(dark) / double(probed) : 1.0;

   const uint32_t pixels = uint32_t(size_t(stride) * size_t(h));
   const uint32_t head   = uint32_t(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER));

   BITMAPFILEHEADER fh;
   std::memset(&fh, 0, sizeof(fh));
   fh.bfType    = 0x4D42; // 'BM'
   fh.bfOffBits = head;
   fh.bfSize    = head + pixels;

   BITMAPINFOHEADER bih;
   std::memset(&bih, 0, sizeof(bih));
   bih.biSize        = sizeof(BITMAPINFOHEADER);
   bih.biWidth       = w;
   bih.biHeight      = h; // bottom up
   bih.biPlanes      = 1;
   bih.biBitCount    = 24;
   bih.biCompression = BI_RGB;
   bih.biSizeImage   = pixels;

   std::vector<unsigned char> out(size_t(head) + size_t(pixels));
   std::memcpy(out.data(), &fh, sizeof(fh));
   std::memcpy(out.data() + sizeof(fh), &bih, sizeof(bih));
   unsigned char *dst = out.data() + head;
   for (int y = 0; y < h; ++y) {
      const unsigned char *src = bits.data() + size_t(h - 1 - y) * size_t(stride);
      std::memcpy(dst + size_t(y) * size_t(stride), src, size_t(stride));
   }

   // An empty name means "only the grid, no file": a check that compares two captures of
   // the same window does not need to leave two bitmaps behind.
   if (!file.empty())
      shot.saved = tmv::writeFileBytes(file, out.data(), out.size());
   return shot;
}

// ------------------------------------------------------------------ host window
const wchar_t *const kHostClass = tmv::kHostWindowClass;

LRESULT CALLBACK hostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
   switch (msg) {
      case WM_DESTROY:
         PostQuitMessage(0);
         return 0;
      case WM_SIZE:
         // a real DAW keeps the embedded window in sync with its own ui area
         if (g_plug_window)
            MoveWindow(g_plug_window, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
         return 0;
      case WM_ERASEBKGND:
         return 1;
      default:
         return DefWindowProcW(hwnd, msg, wp, lp);
   }
}

// A drop target of our own, standing in for the arrange view of a DAW: the plug-in
// hands a file straight to it when the host cannot run OLE's modal drag loop. The
// checks below read back what this window was asked to take.
class HostDropTarget final : public IDropTarget {
public:
   HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
      if (!ppv)
         return E_INVALIDARG;
      if (riid == IID_IUnknown || riid == IID_IDropTarget) {
         *ppv = static_cast<IDropTarget *>(this);
         AddRef();
         return S_OK;
      }
      *ppv = nullptr;
      return E_NOINTERFACE;
   }
   ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&_ref)); }
   ULONG STDMETHODCALLTYPE Release() override {
      const ULONG left = ULONG(InterlockedDecrement(&_ref));
      if (left == 0)
         delete this;
      return left;
   }

   HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *data, DWORD, POINTL pt, DWORD *effect) override {
      ++enters;
      point = pt;
      path  = firstFile(data);
      if (effect)
         *effect = path.empty() ? DWORD(DROPEFFECT_NONE) : DWORD(DROPEFFECT_COPY);
      return S_OK;
   }
   HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD *effect) override {
      ++overs;
      point = pt;
      if (effect)
         *effect = path.empty() ? DWORD(DROPEFFECT_NONE) : DWORD(DROPEFFECT_COPY);
      return S_OK;
   }
   HRESULT STDMETHODCALLTYPE DragLeave() override {
      ++leaves;
      return S_OK;
   }
   HRESULT STDMETHODCALLTYPE Drop(IDataObject *data, DWORD, POINTL pt, DWORD *effect) override {
      ++drops;
      point = pt;
      path  = firstFile(data);
      if (effect)
         *effect = path.empty() ? DWORD(DROPEFFECT_NONE) : DWORD(DROPEFFECT_COPY);
      return S_OK;
   }

   // the CF_HDROP list the object carries
   std::wstring firstFile(IDataObject *data) {
      if (!data)
         return std::wstring();
      FORMATETC f{};
      f.cfFormat = CLIPFORMAT(CF_HDROP);
      f.dwAspect = DVASPECT_CONTENT;
      f.lindex   = -1;
      f.tymed    = TYMED_HGLOBAL;
      STGMEDIUM m{};
      if (FAILED(data->GetData(&f, &m)) || m.tymed != TYMED_HGLOBAL || !m.hGlobal)
         return std::wstring();
      std::wstring out;
      if (HANDLE hd = GlobalLock(m.hGlobal)) {
         wchar_t p[MAX_PATH * 8] = {0};
         if (DragQueryFileW(static_cast<HDROP>(hd), 0, p, MAX_PATH * 8) > 0)
            out = p;
         files = DragQueryFileW(static_cast<HDROP>(hd), 0xFFFFFFFF, nullptr, 0);
         GlobalUnlock(m.hGlobal);
      }
      ReleaseStgMedium(&m);
      return out;
   }

   int          enters = 0, overs = 0, leaves = 0, drops = 0;
   ULONG        files  = 0;
   POINTL       point{};
   std::wstring path;

private:
   long _ref = 1;
};

HostDropTarget *g_host_target = nullptr;

HWND createHostWindow(const Options &opt) {
   WNDCLASSEXW wc;
   std::memset(&wc, 0, sizeof(wc));
   wc.cbSize        = sizeof(wc);
   wc.style         = CS_HREDRAW | CS_VREDRAW;
   wc.lpfnWndProc   = &hostProc;
   wc.hInstance     = GetModuleHandleW(nullptr);
   wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
   wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
   wc.lpszClassName = kHostClass;
   if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      return nullptr;

   const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
   RECT        rc{0, 0, LONG(opt.width), LONG(opt.height)};
   AdjustWindowRect(&rc, style, FALSE);

   HWND w = CreateWindowExW(0, kHostClass, L"tmharness - small CLAP host", style, CW_USEDEFAULT, CW_USEDEFAULT,
                            rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, GetModuleHandleW(nullptr),
                            nullptr);
   if (!w)
      return nullptr;
   ShowWindow(w, SW_SHOWNORMAL);
   UpdateWindow(w);
   g_host_window = w;

   // This host plays a DAW that has a drop target of its own (an arrange view). OLE
   // wants its library initialised before a target can be registered - the same trap
   // the plug-in itself ran into once (0x8007000e).
   if (SUCCEEDED(OleInitialize(nullptr))) {
      g_host_target = new HostDropTarget();
      if (FAILED(RegisterDragDrop(w, g_host_target))) {
         g_host_target->Release();
         g_host_target = nullptr;
      }
   }
   return w;
}

HWND findPlugInWindow(HWND parent) {
   HWND result = nullptr;
   EnumChildWindows(
       parent,
       [](HWND child, LPARAM lp) -> BOOL {
          wchar_t cls[128] = {0};
          GetClassNameW(child, cls, 127);
          if (std::wcsncmp(cls, tmv::kGuiWindowPrefix, 18) == 0) {
             *reinterpret_cast<HWND *>(lp) = child;
             return FALSE;
          }
          return TRUE;
       },
       reinterpret_cast<LPARAM>(&result));
   return result;
}

// ------------------------------------------------------------------ gui phase
const clap_plugin_params_t        *g_params = nullptr;
const clap_plugin_timer_support_t *g_timer  = nullptr;
const clap_plugin_state_t         *g_state  = nullptr;
const clap_plugin_gui_t           *g_gui    = nullptr;

std::vector<uint8_t> saveStateToMemory(const clap_plugin_t *p) {
   if (!g_state || !g_state->save)
      return {};
   MemOut           mo;
   clap_ostream_t   stream{&mo, &memWrite};
   if (!g_state->save(p, &stream))
      return {};
   return mo.data;
}

bool loadStateFromMemory(const clap_plugin_t *p, const std::vector<uint8_t> &bytes) {
   if (!g_state || !g_state->load)
      return false;
   MemIn            mi{&bytes, 0};
   clap_istream_t   stream{&mi, &memRead};
   return g_state->load(p, &stream);
}

// read back what the plug-in carries (defined with the ui probes below; the audio
// checks use it too, to hand the plug-in a project of their own)
tmv::PluginState savedState(const clap_plugin_t *p);

struct GuiResult {
   bool created = false;
   bool shown   = false;
   HWND window  = nullptr;
   Shot shot;
   Shot resized;  // captured after the corner grip grew the window
   Shot notemap;  // captured with the note map table in the left pane
   Shot settings; // captured with the settings pop-up open
};

struct PumpCtx {
   const clap_plugin_t *p    = nullptr;
   Runner              *r    = nullptr;
   WaveDevice          *wave = nullptr;
   HWND                 win  = nullptr;
   const Options       *opt  = nullptr;
   bool                 quit = false;
};

// the mouse driven checks (drop, splitters, corner grip, roll zoom), defined below
void verifyUiInteraction(const clap_plugin_t *p, HWND win, double scale, const Options &opt, PumpCtx &pc,
                         Shot &resized, Shot &notemap, Shot &settings);

// One host iteration: messages, host timers, plug-in callbacks, audio blocks.
// Wrapped by guardedPump so a plug-in fault is reported instead of killing the host.
void pumpWork(PumpCtx &c) {
   MSG msg;
   while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
         c.quit = true;
         break;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
   }
   if (c.quit)
      return;

   const std::vector<clap_id> timers = g_timers;
   if (g_timer)
      for (clap_id id : timers)
         g_timer->on_timer(c.p, id);

   if (g_wake_callback) {
      g_wake_callback = false;
      c.p->on_main_thread(c.p);
   }
   if (g_flush_request && g_params) {
      g_flush_request = false;
      c.r->in.clear();
      g_params->flush(c.p, &c.r->in_list, &c.r->out_list);
      c.r->harvest();
   }

   if (c.wave && c.wave->opened) {
      const int idx = c.wave->freeHeader();
      if (idx >= 0) {
         c.r->tick(WaveDevice::kFrames, false);
         c.wave->submit(idx, c.r->left, c.r->right, WaveDevice::kFrames);
      }
   } else {
      c.r->tick(256, false);
   }
}

void pumpStep(PumpCtx &c) {
   try {
      pumpWork(c);
   } catch (const std::exception &e) {
      std::printf("  [host] C++ exception while pumping (%s): %s\n", typeid(e).name(), e.what());
      std::fflush(stdout);
      c.quit = true;
   } catch (...) {
      std::printf("  [host] unknown C++ exception while pumping\n");
      std::fflush(stdout);
      c.quit = true;
   }
}

void guardedPump(PumpCtx &c) {
   __try {
      pumpStep(c);
   } __except (EXCEPTION_EXECUTE_HANDLER) {
      std::printf("  [host] fault %08X while pumping messages / painting\n", GetExceptionCode());
      std::fflush(stdout);
      c.quit = true;
   }
}

void pumpFor(PumpCtx &pc, long ms); // defined with the pump below

struct CaptureCtx {
   HWND         hwnd = nullptr;
   std::wstring file;
   Shot         shot;
   PumpCtx     *pc = nullptr; // the host's pump: the plug-in repaints on a host timer
   bool         screen = false; // read the display instead of asking the window
};

// The capture itself lives outside the __try: a Shot now carries a std::vector, and MSVC
// refuses __try in a function whose frame needs object unwinding (C2712). Same split as
// pumpWork / pumpStep / guardedPump above.
void captureStep(CaptureCtx &cc) {
   // The plug-in paints when the host's timer fires, so the pump has to run before a
   // single pixel is read: a grab taken straight after a click sees the previous frame.
   if (cc.pc)
      pumpFor(*cc.pc, 150);
   cc.shot = captureWindow(cc.hwnd, cc.file, cc.screen);

   // One colour over nearly the whole picture means the frame had not been drawn yet,
   // or another program stands on the window. Both answer to another pump.
   for (int try_no = 0; cc.shot.width > 0 && cc.shot.dominant > 0.75 && try_no < 3; ++try_no) {
      if (cc.pc)
         pumpFor(*cc.pc, 240);
      cc.shot = captureWindow(cc.hwnd, cc.file, cc.screen);
   }
   if (cc.shot.width > 0 && cc.shot.dominant > 0.97) {
      static bool warned = false;
      if (!warned) {
         warned = true;
         std::printf("capture: one colour covers the whole window after three tries - the "
                     "paint checks that follow say about the capture, not about the plug-in\n");
      }
   }
}

void guardedCapture(CaptureCtx &cc) {
   __try {
      captureStep(cc);
   } __except (EXCEPTION_EXECUTE_HANDLER) {
      std::printf("  [host] fault %08X inside captureWindow\n", GetExceptionCode());
      std::fflush(stdout);
   }
}

// How much of a capture is the plug-in's own surface: the toolbar and the four pane headers
// are painted with two colours of the scheme, so a frame that holds only a little of them
// was not handed back by this window (another program stands in front of it, or the
// compositor did not answer). A check that reads colours says so instead of failing.
// The scheme writes its colours as 0xRRGGBBAA while a picture reads as 0xRRGGBB, so the
// two are only comparable through this.
uint32_t rgbOfRgba(uint32_t rgba) { return (rgba >> 8) & 0x00FFFFFFu; }

long liveFrameSurface(const Shot &s) {
   return s.colourCount(rgbOfRgba(tmv::standardTheme()[tmv::TH_HEAD]))
        + s.colourCount(rgbOfRgba(tmv::standardTheme()[tmv::TH_PANEL]));
}

// the drag & drop / splitter / resize probes, defined further down
void verifyUiInteraction(const clap_plugin_t *p, HWND win, double scale, const Options &opt, PumpCtx &pc,
                         Shot &resized, Shot &notemap, Shot &settings);

// Embeds the plug-in window, pumps messages while feeding process(), and drives
// the gui with a few keystrokes: filter -> first file -> place -> export.
GuiResult runGui(const clap_plugin_t *p, Runner &r, WaveDevice &wave, const Options &opt) {
   GuiResult res;
   g_gui = static_cast<const clap_plugin_gui_t *>(p->get_extension(p, CLAP_EXT_GUI));
   if (!g_gui) {
      check(false, "the clap.gui extension is missing");
      return res;
   }

   HWND parent = createHostWindow(opt);
   check(parent != nullptr, "the host window exists");
   if (!parent)
      return res;

   std::printf("\n[gui protocol]\n");
   check(g_gui->is_api_supported && g_gui->is_api_supported(p, CLAP_WINDOW_API_WIN32, false),
         "win32 embedding is supported");
   res.created = g_gui->create(p, CLAP_WINDOW_API_WIN32, false);
   check(res.created, "gui create");
   if (!res.created) {
      DestroyWindow(parent);
      return res;
   }

   const double scale = double(GetDpiForWindow(parent)) / 96.0;
   if (g_gui->set_scale)
      check(g_gui->set_scale(p, scale), "set_scale with %g", scale);
   check(g_gui->can_resize && g_gui->can_resize(p), "the window can be resized");

   clap_gui_resize_hints_t hints;
   std::memset(&hints, 0, sizeof(hints));
   check(g_gui->get_resize_hints && g_gui->get_resize_hints(p, &hints), "get_resize_hints");
   check(hints.can_resize_horizontally && hints.can_resize_vertically, "both directions are resizable");

   uint32_t w = opt.width, h = opt.height;
   const bool adjusted = g_gui->adjust_size && g_gui->adjust_size(p, &w, &h);
   check(adjusted && w >= 700 && h >= 440, "adjust_size kept %ux%u", w, h);
   check(g_gui->set_size && g_gui->set_size(p, opt.width, opt.height), "set_size %ux%u", opt.width, opt.height);

   uint32_t gw = 0, gh = 0;
   const bool got_size = g_gui->get_size && g_gui->get_size(p, &gw, &gh);
   check(got_size && gw >= 700 && gh >= 440, "get_size -> %ux%u", gw, gh);

   clap_window_t win;
   std::memset(&win, 0, sizeof(win));
   win.api   = CLAP_WINDOW_API_WIN32;
   win.win32 = parent;
   check(g_gui->set_parent && g_gui->set_parent(p, &win), "set_parent embedded the plug-in window");
   res.shown = g_gui->show(p);
   check(res.shown, "gui show");

   res.window = findPlugInWindow(parent);
   check(res.window != nullptr, "the plug-in child window was found");
   check(!g_timers.empty(), "the plug-in registered a repaint timer once the gui exists");
   g_plug_window = res.window;
   if (res.window)
      SetFocus(res.window);

   const ULONGLONG start = GetTickCount64();
   const long      needed = opt.keys ? 6800L : 1400L;
   const ULONGLONG until = start + ULONGLONG(std::max(long(opt.gui_ms), needed));
   int             step  = 0;
   bool            shot_taken = false;

   PumpCtx pc;
   pc.p    = p;
   pc.r    = &r;
   pc.wave = &wave;
   pc.win  = res.window;
   pc.opt  = &opt;

   while (GetTickCount64() < until) {
      guardedPump(pc);
      if (pc.quit)
         break;

      const long elapsed = long(GetTickCount64() - start);
      if (opt.keys && res.window) {
         if (step == 0 && elapsed > 1600 && logHas("scan done")) {
            PostMessageW(res.window, WM_CHAR, WPARAM('f'), 0);
            for (wchar_t ch : std::wstring(L"intro"))
               PostMessageW(res.window, WM_CHAR, WPARAM(ch), 0);
            ++step;
         } else if (step == 1 && elapsed > 2000) {
            PostMessageW(res.window, WM_KEYDOWN, VK_RETURN, 0);
            ++step;
         } else if (step == 2 && elapsed > 2500) {
            PostMessageW(res.window, WM_CHAR, WPARAM('a'), 0);
            ++step;
         } else if (step == 3 && elapsed > 3100) {
            PostMessageW(res.window, WM_CHAR, WPARAM('a'), 0); // a second clip
            ++step;
         } else if (step == 4 && elapsed > 3500) {
            PostMessageW(res.window, WM_CHAR, WPARAM('c'), 0); // the merged file to the clipboard
            ++step;
         } else if (step == 5 && elapsed > 3900) {
            // the mouse driven checks: drop, drags, buttons, splitters, grip, roll zoom
            verifyUiInteraction(p, res.window, scale, opt, pc, res.resized, res.notemap, res.settings);
            ++step;
         }
      }

      if (!opt.shot.empty() && !shot_taken && res.window && elapsed > (opt.keys ? 3700 : 900)) {
         CaptureCtx cc;
         cc.hwnd = res.window;
         cc.file = opt.shot;

         cc.pc   = &pc;
         guardedCapture(cc);
         res.shot   = cc.shot;
         shot_taken = true;
      }

      Sleep(4);
   }

   if (g_gui->hide)
      g_gui->hide(p);
   if (g_gui->destroy)
      g_gui->destroy(p);
   check(g_timers.empty(), "the plug-in released its repaint timer with the gui");
   g_plug_window = nullptr;
   if (g_host_target) { // the stand-in drop target of this host goes with the window
      RevokeDragDrop(parent);
      g_host_target->Release();
      g_host_target = nullptr;
   }
   DestroyWindow(parent);
   g_host_window = nullptr;
   return res;
}

// ------------------------------------------------------------------ verification
std::string u8(const std::wstring &w) { return tmv::utf8FromWide(w); }

// the folder a file sits in (the harness builds its test paths from the ini path)
std::wstring parentPathOf(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   return sep == std::wstring::npos ? std::wstring(L".") : path.substr(0, sep);
}

// the stable parameter ids of the plug-in (see src/plugin/plugin.h)
enum : clap_id {
   kParamPreviewLevel  = 1,
   kParamPreviewLoop   = 2,
   kParamNoteOut       = 3,
   kParamSnap          = 4,
   kParamPreviewPlay   = 5,
   kParamExpandRepeats = 6,
   kParamAudioOut      = 7,
   kParamPreviewBpm    = 8,
   kParamFollowHost    = 9,
};

std::wstring findLibraryRoot(const Options &opt) {
   auto isDir = [](const std::wstring &p) {
      if (p.empty())
         return false;
      const DWORD a = GetFileAttributesW(p.c_str());
      return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
   };
   if (isDir(opt.mididata))
      return opt.mididata;

   const std::wstring env = tmv::envValue({tmv::kEnvMidiRoot});
   if (!env.empty() && isDir(env))
      return env;

   wchar_t file[MAX_PATH * 8] = {0};
   if (GetModuleFileNameW(nullptr, file, MAX_PATH * 8) > 0) {
      std::wstring dir(file);
      const size_t sep = dir.find_last_of(L"\\/");
      if (sep != std::wstring::npos)
         dir = dir.substr(0, sep);
      for (int up = 0; up < 4 && !dir.empty(); ++up) {
         for (const wchar_t *leaf : {L"mididata", L"library"}) {
            const std::wstring candidate = dir + L"\\" + leaf;
            if (isDir(candidate))
               return candidate;
         }
         const size_t s = dir.find_last_of(L"\\/");
         dir = (s == std::wstring::npos) ? std::wstring() : dir.substr(0, s);
      }
   }
   return std::wstring();
}

// note input, note output, the built-in drum synth and the transport mirror
void verifyAudio(const clap_plugin_t *p, Runner &r) {
   std::printf("\n[audio + notes]\n");

   r.peak = 0.0;
   r.note_ons = 0;
   r.note_offs = 0;
   r.key_min = 999;
   r.key_max = -1;
   r.blocks_run = 0;
   r.blocks_sleep = 0;

   r.pushNoteOn(10, 36, 1.0); // a GM kick coming from the host
   r.pushNoteOff(60, 36);
   r.run(8, 128, false);
   check(r.blocks_run >= 8, "process() kept the plug-in awake for %d blocks", r.blocks_run);
   check(r.peak > 0.02, "the built-in synth rendered the incoming note (peak %.3f)", r.peak);
   // The note the host played is not only lit up in the VIEWER and sounded here: it goes
   // back out through the note output, so a DAW that routes its keyboard through this
   // plug-in can drive another instrument with it. The key arrives as it stood.
   check(r.note_ons == 1, "a note the host played went back out as a note-on (%d)", r.note_ons);
   check(r.note_offs == 1, "and its note-off went out too (%d)", r.note_offs);
   check(r.key_min == 36 && r.key_max == 36, "the passed on note kept its key (%d..%d)", r.key_min, r.key_max);

   const int blocks_3s = int((3.0 * r.sr) / double(WaveDevice::kFrames));
   r.pushParam(kParamPreviewPlay, 1.0);
   r.run(1, 64, false);

   r.peak = 0.0;
   r.note_ons = 0;
   r.note_offs = 0;
   r.key_min = 999;
   r.key_max = -1;
   r.run(blocks_3s, WaveDevice::kFrames, true);

   check(r.note_ons > 8, "the arrangement preview sent %d note-on events to the host", r.note_ons);
   check(r.note_offs > 8, "and %d note-off events", r.note_offs);
   check(r.key_min >= 21 && r.key_max <= 89, "the previewed keys stay inside the GM drum map (%d..%d)", r.key_min,
         r.key_max);
   check(r.peak > 0.05, "the preview is audible on the audio output (peak %.3f)", r.peak);
   check(logHas("state loaded"), "the plug-in accepted the arrangement state");
   check(g_mark_dirty > 0, "the plug-in marked the host state dirty (%d times)", g_mark_dirty);

   // ---- the AUDIO OUT switch -------------------------------------------
   // OFF has to silence the plug-in's own audio-out port while the preview keeps
   // running: the note output is what feeds a downstream drum instrument.
   const int one_second = int(r.sr / double(WaveDevice::kFrames));
   r.pushParam(kParamAudioOut, 0.0);
   r.run(1, 64, false);
   r.peak     = 0.0;
   r.note_ons = 0;
   r.run(2 * one_second, WaveDevice::kFrames, false);
   check(r.peak < 0.001, "AUDIO OUT off keeps the audio output silent (peak %.6f)", r.peak);
   check(r.note_ons > 4, "AUDIO OUT off still streams %d note-ons over two seconds", r.note_ons);
   double audio_off = 1.0;
   if (g_params)
      g_params->get_value(p, kParamAudioOut, &audio_off);
   check(audio_off < 0.5, "the host reads AUDIO OUT back as off (%g)", audio_off);

   r.pushParam(kParamAudioOut, 1.0);
   r.run(1, 64, false);
   r.peak = 0.0;
   r.run(one_second / 2, WaveDevice::kFrames, false);
   check(r.peak > 0.004, "AUDIO OUT on again: the built-in synth is audible, at the strength the file "
                         "writes (peak %.3f)", r.peak);

   // ---- the preview tempo ------------------------------------------------
   // The same material at two fixed tempos: the fast one has to pack far more
   // events into the very same amount of audio time.
   r.pushParam(kParamPreviewBpm, 60.0);
   r.run(1, 64, false);
   r.note_ons = 0;
   r.run(one_second, WaveDevice::kFrames, false);
   const int slow = r.note_ons;

   r.pushParam(kParamPreviewBpm, 240.0);
   r.run(1, 64, false);
   r.note_ons = 0;
   r.run(one_second, WaveDevice::kFrames, false);
   const int fast = r.note_ons;
   std::printf("  [host] note density: %d on at 60 bpm, %d on at 240 bpm (one second each)\n", slow, fast);
   check(fast > slow * 2 && fast > 4, "the preview tempo drives the clock: %d note-ons at 60 bpm, %d at 240 bpm",
         slow, fast);

   double bpm_read = -1.0;
   if (g_params)
      g_params->get_value(p, kParamPreviewBpm, &bpm_read);
   check(bpm_read > 239.0 && bpm_read < 241.0, "the host reads the preview tempo back (%g bpm)", bpm_read);

   char bpm_text[64] = {0};
   if (g_params && g_params->value_to_text)
      g_params->value_to_text(p, kParamPreviewBpm, bpm_read, bpm_text, sizeof(bpm_text));
   check(std::strstr(bpm_text, "240") != nullptr, "the preview tempo prints as '%s'", bpm_text);

   r.pushParam(kParamPreviewBpm, 0.0); // back to the automatic tempo
   r.run(1, 64, false);
   if (g_params && g_params->value_to_text)
      g_params->value_to_text(p, kParamPreviewBpm, 0.0, bpm_text, sizeof(bpm_text));
   check(std::strcmp(bpm_text, "Auto") == 0, "a tempo of 0 is reported as '%s' (source / host tempo)", bpm_text);
   if (g_params && g_params->text_to_value) {
      double parsed    = -1.0;
      const bool converted = g_params->text_to_value(p, kParamPreviewBpm, "Auto", &parsed);
      check(converted, "the host can hand the text 'Auto' back for the preview tempo");
      check(parsed == 0.0, "'Auto' becomes the automatic tempo (%g)", parsed);
   }
   check(logWith("preview plan:").find("auto tempo") != std::string::npos,
         "the preview plan says the tempo is automatic");

   // Loop off, and one library file played through: that pass *is* the file, so it ends by
   // itself and the plug-in hands the stopped preview back to the host.
   r.pushParam(kParamPreviewLoop, 0.0);
   r.run(1, 64, false);
   r.pushParam(kParamPreviewPlay, 0.0);
   r.run(1, 64, false);
   r.pushParam(kParamPreviewPlay, 1.0);
   r.run(1, 64, false);

   r.param_events = 0;
   r.blocks_sleep = 0;

   const int per_second = int(r.sr / double(WaveDevice::kFrames));
   double    playing    = 1.0;
   int       seconds    = 0;
   for (; seconds < 45; ++seconds) {
      r.run(per_second, WaveDevice::kFrames, false);
      if (g_params)
         g_params->get_value(p, kParamPreviewPlay, &playing);
      if (playing < 0.5)
         break;
   }
   r.run(2 * per_second, WaveDevice::kFrames, false); // let the synth tail die

   check(playing < 0.5, "a preview of one library file ends by itself after %d s (Preview Playing = %g)", seconds,
         playing);
   check(r.param_events >= 3, "the plug-in reported the stopped preview back to the host (%d param events)",
         r.param_events);
   check(r.blocks_sleep > 0, "the plug-in asks to sleep once that preview ended (%d quiet blocks)", r.blocks_sleep);

   // The **ARRANGE view** played through is a different thing (0.16.0): it does not stop at the
   // end of its last item. The playhead parks there - silent, still armed - and it is the ▶
   // (or S / Esc, or the host writing the parameter) that ends the pass. For the DAW's own clock
   // this has always been the rule ("the follow stays armed past the end" in [host transport
   // follow]); the plug-in's clock now follows it too. A project that shows no file makes the
   // play button take the arrangement, so the payload is written back without one - and handed
   // back afterwards, for the checks that follow.
   {
      const std::vector<uint8_t> kept = saveStateToMemory(p);
      tmv::PluginState           sa   = savedState(p);
      sa.selected_path.clear();
      tmv::BinWriter ws;
      tmv::writePluginState(sa, ws);
      check(loadStateFromMemory(p, ws.data()),
            "a project that shows no file loads - the play button takes the arrangement then");

      r.pushParam(kParamPreviewLoop, 0.0);
      r.pushParam(kParamPreviewPlay, 0.0);
      r.run(1, 64, false);
      r.pushParam(kParamPreviewPlay, 1.0);
      r.run(1, 64, false);
      r.blocks_sleep = 0;

      double armed = 0.0;
      int    stilled = 0;
      for (; stilled < 25; ++stilled) {
         r.run(per_second, WaveDevice::kFrames, false);
         if (g_params)
            g_params->get_value(p, kParamPreviewPlay, &armed);
         if (armed < 0.5)
            break;
      }
      check(armed > 0.5, "the arrangement is still armed %d s past the end of its last item (Preview Playing = %g)",
            stilled, armed);

      // Silent, but not over: no note comes after the end, and the audio thread is still asked
      // to run - the plug-in never asks to sleep while a preview stands armed.
      r.note_ons     = 0;
      r.blocks_sleep = 0;
      r.run(3 * per_second, WaveDevice::kFrames, false);
      check(r.note_ons == 0, "and it waits there in silence rather than stopping (%d note-ons in the 3 s after)",
            r.note_ons);
      check(r.blocks_sleep == 0, "while it is armed the plug-in never asks the host to let it sleep (%d quiet blocks)",
            r.blocks_sleep);

      // Stopping is a press of its own: that is where the sleep comes back.
      r.pushParam(kParamPreviewPlay, 0.0);
      r.run(1, 64, false);
      r.blocks_sleep = 0;
      r.run(2 * per_second, WaveDevice::kFrames, false);
      check(r.blocks_sleep > 0, "a stopped preview lets the plug-in ask to sleep again (%d quiet blocks)",
            r.blocks_sleep);

      check(loadStateFromMemory(p, kept), "and the project is handed back as it was, with the file it shows");
   }
}

// ------------------------------------------------------------------ ui probes
// The mouse driven parts of the gui (drag a pattern into the arrange area, drag
// the pane splitters, drag the corner grip, zoom the piano roll) are driven with
// posted messages plus the window's WM_COPYDATA automation hook, so they are
// covered on every build without a human hand on the mouse.
tmv::PluginState savedState(const clap_plugin_t *p) {
   tmv::PluginState st;
   const std::vector<uint8_t> bytes = saveStateToMemory(p);
   if (!bytes.empty()) {
      tmv::BinReader reader(bytes.data(), bytes.size());
      tmv::readPluginState(st, reader);
   }
   return st;
}

// A real host answers request_callback() with on_main_thread() soon after: that
// is what lets the plug-in rebuild a plan off the audio thread.
void drainHostCallbacks(const clap_plugin_t *p) {
   if (g_wake_callback) {
      g_wake_callback = false;
      p->on_main_thread(p);
   }
   g_wake_process = false;
}

// how many blocks of the harness block size make one second of audio
int oneSecondBlocks(const Runner &r) {
   const int n = int(r.sr / double(WaveDevice::kFrames));
   return n > 0 ? n : 1;
}

// ------------------------------------------------------------------ host follow
// The arrangement has to play along when the DAW runs, at the position of the DAW
// transport. Nothing here presses the plug-in's own play button: the DAW is the
// one that starts, seeks, loops and stops.
void verifyHostFollow(const clap_plugin_t *p, Runner &r) {
   std::printf("\n[host transport follow]\n");

   double follow = -1.0;
   if (g_params)
      g_params->get_value(p, kParamFollowHost, &follow);
   check(g_params && follow > 0.5, "the plug-in offers Follow Host Transport and starts it on (%g)",
         follow);

   char ftext[64] = {0};
   if (g_params && g_params->value_to_text)
      g_params->value_to_text(p, kParamFollowHost, 1.0, ftext, sizeof(ftext));
   check(std::strcmp(ftext, "On") == 0, "the switch prints as '%s'", ftext);
   if (g_params && g_params->text_to_value) {
      double parsed = -1.0;
      check(g_params->text_to_value(p, kParamFollowHost, "Off", &parsed) && parsed == 0.0,
            "the host can ask for the switch being off by text (%g)", parsed);
   }

   // make sure nothing plays because of an earlier test
   r.pushParam(kParamPreviewPlay, 0.0);
   r.pushParam(kParamPreviewBpm, 0.0); // automatic tempo: the host tempo rules
   r.run(2, 64, false);
   drainHostCallbacks(p);

   const int one_second = oneSecondBlocks(r);

   // (a) the DAW starts at beat 0: the notes arrive on their own
   r.setTransport(120.0, 0.0, true);
   r.note_ons     = 0;
   r.note_offs    = 0;
   r.param_events = 0;
   r.key_min      = 999;
   r.key_max      = -1;
   r.run(one_second / 4, WaveDevice::kFrames, true); // the first blocks arm the plan
   drainHostCallbacks(p);
   r.note_ons = 0;
   r.run(one_second, WaveDevice::kFrames, true);
   const int at_home = r.note_ons;
   double    playing = 0.0;
   if (g_params)
      g_params->get_value(p, kParamPreviewPlay, &playing);
   check(at_home > 4, "the running DAW started the arrangement without a click here (%d note-ons)",
         at_home);
   check(playing > 0.5, "the plug-in reports Preview Playing = %g while the DAW runs", playing);
   check(r.param_events >= 1, "the plug-in told the host the preview had started (%d param events)",
         r.param_events);
   check(logHas("host transport took over the arrangement"), "the plug-in logged the takeover");

   // (b) the transport position is respected: parked far behind the end of the
   // arrangement, a running transport must not deliver the first bars
   r.setTransport(120.0, 400.0, true);
   r.run(1, 64, true);
   drainHostCallbacks(p);
   r.note_ons = 0;
   r.run(one_second, WaveDevice::kFrames, true);
   check(r.note_ons == 0, "at beat 400 the arrangement is over, so the DAW gets %d note-ons (0 expected)",
         r.note_ons);
   double still_playing = 0.0;
   if (g_params)
      g_params->get_value(p, kParamPreviewPlay, &still_playing);
   check(still_playing > 0.5, "the follow stays armed past the end of the arrangement (%g)", still_playing);

   // (c) a DAW loop back to beat 0 plays the arrangement again
   r.setTransport(120.0, 0.0, true);
   r.run(1, 64, true);
   drainHostCallbacks(p);
   r.note_ons = 0;
   r.run(one_second / 2, WaveDevice::kFrames, true);
   check(r.note_ons > 0, "the loop back into beat 0 plays again (%d note-ons)", r.note_ons);

   // (d) the DAW stops: the arrangement stops with it
   r.setTransport(120.0, 0.0, false);
   r.run(2, 64, false);
   drainHostCallbacks(p);
   double stopped = 1.0;
   if (g_params)
      g_params->get_value(p, kParamPreviewPlay, &stopped);
   check(stopped < 0.5, "the DAW stopping the transport stops the arrangement (%g)", stopped);

   // (e) the switch off: a running DAW leaves the arrangement alone
   r.pushParam(kParamFollowHost, 0.0);
   r.run(1, 64, false);
   drainHostCallbacks(p);
   r.setTransport(120.0, 0.0, true);
   r.note_ons = 0;
   r.run(one_second, WaveDevice::kFrames, true);
   const int off_count = r.note_ons;
   check(off_count == 0, "with the switch off the DAW transport stays silent (%d note-ons)", off_count);

   // the switch travels with the project state
   const tmv::PluginState st = savedState(p);
   check(!st.follow_host, "the saved state carries the host follow switch as off");

   // back to the default for the tests that follow
   r.pushParam(kParamFollowHost, 1.0);
   r.pushParam(kParamPreviewPlay, 0.0);
   r.setTransport(120.0, 0.0, false);
   r.run(2, 64, false);
   drainHostCallbacks(p);
}

// ------------------------------------------------------------------ the arrange loop range
// The loop range of the ARRANGE view is a region, so playback has to run over it again
// and again: with HOST SYNC on but the DAW standing still, ▶ used to stop dead at the
// right hand end of the range. A DAW that drives the timeline is the other half of the
// picture: its position is folded back into the band as well, so the arrangement keeps
// playing the range the user drew instead of running out into silence past it.
void verifyArrangeLoop(const clap_plugin_t *p, Runner &r) {
   std::printf("\n[arrange loop range]\n");

   // "preview plan: Arrangement (3 clips) - 84 events, 12.00 beats, ..." is the line that
   // says what would sound next: the harness reads the source, the event count and the
   // length out of it, because the loop range shows up there as a smaller event count.
   auto readPlan = [](const std::string &line, std::string &src, int &events, double &beats) {
      char what[128] = {0};
      int  clips     = 0;
      src.clear();
      events = -1;
      beats  = -1.0;
      if (std::sscanf(line.c_str(), "preview plan: %127[^ -] (%d clips) - %d events, %lf beats", what, &clips, &events,
                      &beats) != 4)
         return false;
      src = what;
      return true;
   };
   const auto planNow = [&](std::string &src, int &events, double &beats) {
      return readPlan(logWith("preview plan:"), src, events, beats);
   };

   // The arrangement has to be the preview source; the harness asks for that the way a
   // DAW does it, by running its transport while HOST SYNC is on.
   r.pushParam(kParamPreviewPlay, 0.0);
   r.pushParam(kParamPreviewLoop, 0.0); // the toolbar LOOP switch off: the range does the work
   r.pushParam(kParamFollowHost, 1.0);  // HOST SYNC on
   r.pushParam(kParamPreviewBpm, 120.0); // two beats a second, so the passes are predictable
   r.setTransport(120.0, 0.0, true);
   r.run(3, 64, true);
   drainHostCallbacks(p);
   std::string src_plain;
   int         events_plain = -1;
   double      beats_plain  = -1.0;
   // planNow() fills the three values, so its result is taken out of the check() call:
   // the order of the arguments of a function call is unspecified, and printing them from
   // the same call would read them before they were filled.
   const bool armed = planNow(src_plain, events_plain, beats_plain);
   check(armed && src_plain == "Arrangement", "a running DAW makes the arrangement the preview source (%s, %d events, %.2f beats)",
         src_plain.c_str(), events_plain, beats_plain);

   // a range of six beats in the middle of the arrangement: everything outside it must go
   tmv::PluginState st      = savedState(p);
   const double      end    = st.arrangement.endBeat();
   const double      from   = 4.0;
   const double      to     = std::min(10.0, end - 1.0);
   check(end >= to + 1.0, "the arrangement runs to %.2f beats, long enough to loop a piece of it", end);
   st.loop_start_beat = from;
   st.loop_end_beat   = to;
   st.loop_active     = true;
   tmv::BinWriter w;
   tmv::writePluginState(st, w);
   check(loadStateFromMemory(p, w.data()), "a project carrying the loop range %.2f .. %.2f loads", from, to);
   r.run(2, 64, false);
   drainHostCallbacks(p);

   const tmv::PluginState back = savedState(p);
   check(back.loop_active && std::fabs(back.loop_start_beat - from) < 1e-6 && std::fabs(back.loop_end_beat - to) < 1e-6,
         "the loop range round-trips through the plug-in (%.2f .. %.2f)", back.loop_start_beat, back.loop_end_beat);

   const int per_second = oneSecondBlocks(r); // one second of audio at this block size

   // The project state hands the VIEWER its file back as the preview source, so the
   // arrangement has to be armed once more - exactly what a DAW does when its transport
   // starts. That is also where the loop window shows up in the plan.
   r.setTransport(120.0, from, true);
   r.run(2, 64, true);
   drainHostCallbacks(p);
   std::string src_windowed;
   int         events_windowed = -1;
   double      beats_windowed  = -1.0;
   const bool windowed = planNow(src_windowed, events_windowed, beats_windowed);
   check(windowed && src_windowed == "Arrangement",
         "the arrangement is the source again with the range on (%s, %d events, %.2f beats)", src_windowed.c_str(),
         events_windowed, beats_windowed);
   check(events_windowed == events_plain,
         "and the plan keeps every event of the arrangement, so a DAW that drives can play "
         "outside the band as well (%d events, the same as without the range)", events_windowed);

   // ---- (a) our own clock: ▶ with the DAW standing still ---------------------
   r.setTransport(120.0, from, false);
   r.run(2, 64, false);
   drainHostCallbacks(p);
   r.pushParam(kParamPreviewPlay, 1.0);
   r.run(1, 64, false);
   drainHostCallbacks(p);

   r.blocks_sleep = 0; // a looping range never falls silent long enough to sleep
   // The band does not swallow the head of the arrangement: ▶ starts where the playhead
   // stands, plays what stands in front of the band, and only joins the band when it has
   // reached the band's right hand end.
   const int wraps_start = logCount("preview loop: the range repeats");
   r.note_ons = 0;
   r.run(per_second * 2, WaveDevice::kFrames, false); // the beats in front of the band
   const int head_leg = r.note_ons;
   check(head_leg > 0, "what stands in front of the band plays as well (%d note-ons over its first 4 beats)",
         head_leg);
   check(logCount("preview loop: the range repeats") == wraps_start,
         "and nothing wrapped, because the band was not reached yet (%d wrap lines)",
         logCount("preview loop: the range repeats") - wraps_start);
   r.note_ons = 0;
   r.run(per_second * 2, WaveDevice::kFrames, false); // into the range
   const int first_leg = r.note_ons;
   r.note_ons = 0;
   r.run(per_second * 2, WaveDevice::kFrames, false); // over its right end and back
   const int across_end = r.note_ons;
   r.note_ons = 0;
   r.run(per_second * 4, WaveDevice::kFrames, false); // a whole second pass worth of time
   const int second_leg = r.note_ons;

   double playing = 0.0;
   if (g_params)
      g_params->get_value(p, kParamPreviewPlay, &playing);
   check(first_leg > 0, "the switched on range plays inside its first pass (%d note-ons)", first_leg);
   check(across_end > 0, "notes keep coming over the right hand end of the range (%d note-ons)", across_end);
   check(second_leg > 0, "and the range plays again after the wrap (%d note-ons)", second_leg);
   check(second_leg * 2 >= first_leg, "the second pass carries the same notes as the first (%d vs %d)", second_leg,
         first_leg);
   check(playing > 0.5, "the preview is still switched on after all that (%g)", playing);
   check(r.blocks_sleep == 0, "and it never asked to sleep while the range was looping (%d quiet blocks)",
         r.blocks_sleep);

   // The wrap is logged, and it is logged at the ends of the range - not at the end of the
   // whole arrangement, which is what happened while the range was ignored.
   const std::string wrap = logWith("preview loop: the range repeats");
   double            pass_end = 0.0, pass_start = 0.0;
   const bool parsed =
      std::sscanf(wrap.c_str(), "preview loop: the range repeats at beat %lf, back to %lf", &pass_end, &pass_start) == 2;
   check(parsed, "the wrap of the range was logged: %s", wrap.c_str());
   check(parsed && std::fabs(pass_end - to) < 1e-6 && std::fabs(pass_start - from) < 1e-6,
         "and the wrap runs from %.2f back to %.2f, the range itself (%s)", pass_end, pass_start, wrap.c_str());
   check(logCount("preview loop: the range repeats") >= wraps_start + 1,
         "the wrap of the range was logged once for each pass that ended (%d wrap lines)",
         logCount("preview loop: the range repeats") - wraps_start);

   // ---- (b) the DAW drives: the band folds it, so the range keeps playing ----------
   // The range was drawn in this window, and the arrangement has to keep playing it on
   // whichever clock runs. With HOST SYNC on, the position the DAW reports is folded
   // back into the band (wrappedInto in schedulePreview): a pass that reaches the right
   // hand end starts again at the left one, and the plug-in does not run out past it
   // into silence while the DAW keeps going.
   r.pushParam(kParamPreviewPlay, 0.0);
   r.run(1, 64, false);
   const int wraps_now = logCount("preview loop: the range repeats");
   r.setTransport(120.0, from, true); // the DAW starts right at the left hand end of the band
   r.run(2, 64, true);
   drainHostCallbacks(p);
   r.note_ons = 0;
   r.blocks_sleep = 0;
   r.run(per_second * 3, WaveDevice::kFrames, true); // 6 beats: exactly one pass of the band
   const int host_pass = r.note_ons;
   r.note_ons = 0;
   r.run(per_second * 6, WaveDevice::kFrames, true); // 12 more beats: over the band end twice
   const int host_run   = r.note_ons;
   const int wraps_host = logCount("preview loop: the range repeats") - wraps_now;
   r.note_ons = 0;
   r.run(per_second * 2, WaveDevice::kFrames, true); // the DAW is far past the end of the arrangement
   const int host_tail = r.note_ons;

   check(host_pass > 0, "the DAW that drives hears one pass of the band (%d note-ons over its 6 beats)",
         host_pass);
   check(host_run >= host_pass,
         "and it keeps hearing the band as the DAW runs on (%d note-ons over the next 12 beats, one pass is %d)",
         host_run, host_pass);
   check(wraps_host >= 2, "the range repeats under the DAW's clock as well (%d wrap lines over those 12 beats)",
         wraps_host);
   check(host_tail > 0,
         "past the end of the arrangement the band plays again instead of falling silent (%d note-ons over the "
         "last 4 beats)", host_tail);
   check(r.blocks_sleep == 0,
         "it never asks the host to let it sleep while the range is looping (%d silent blocks)", r.blocks_sleep);

   // The DAW looping back into the band is followed: that jump is the DAW's, not a wrap
   // of ours, and the arrangement sounds again from the beat the DAW went back to.
   r.setTransport(120.0, from, true);
   r.run(1, 64, true);
   drainHostCallbacks(p);
   r.note_ons = 0;
   r.run(per_second * 2, WaveDevice::kFrames, true);
   check(r.note_ons > 0, "a DAW that loops back starts the arrangement again (%d note-ons)", r.note_ons);
   r.pushParam(kParamPreviewPlay, 0.0);
   r.run(1, 64, true);

   // ---- (c) the range switched off again: the whole arrangement is back ------
   r.pushParam(kParamPreviewPlay, 0.0);
   r.run(1, 64, false);
   r.pushParam(kParamPreviewBpm, 0.0);
   r.setTransport(120.0, 0.0, false);
   r.run(2, 64, false);

   // and the range is taken out again, so the tests after this see the old project
   st = savedState(p);
   st.loop_active     = false;
   st.loop_start_beat = 0.0;
   st.loop_end_beat   = 4.0;
   tmv::BinWriter cw;
   tmv::writePluginState(st, cw);
   check(loadStateFromMemory(p, cw.data()), "the loop range was switched off again for the tests that follow");
   r.setTransport(120.0, 0.0, true);
   r.run(2, 64, true);
   drainHostCallbacks(p);
   std::string   src_free;
   int           events_free = -1;
   double        beats_free  = -1.0;
   const bool again = planNow(src_free, events_free, beats_free);
   check(again && src_free == "Arrangement" && events_free == events_plain,
         "and without a range the whole arrangement is the plan again (%s, %d events, it was %d)", src_free.c_str(),
         events_free, events_plain);
   r.setTransport(120.0, 0.0, false);
   r.run(2, 64, false);
   drainHostCallbacks(p);
}

// ------------------------------------------------------------------ note map
// The map has to reach everything the plug-in plays or writes. Here it is checked
// on the notes the host receives: every key of the observed range is mapped onto
// the lowest one, so the host must hear that single key and nothing else.
void verifyNoteMap(const clap_plugin_t *p, Runner &r, int key_lo, int key_hi) {
   std::printf("\n[note map through the host]\n");
   if (key_hi <= key_lo || key_hi > 127) {
      check(false, "the observed key range is unusable for a map test (%d..%d)", key_lo, key_hi);
      return;
   }

   const int one_second = oneSecondBlocks(r);
   tmv::PluginState st  = savedState(p);
   int              added = 0;
   for (int k = key_lo + 1; k <= key_hi; ++k)
      if (st.note_map.addRule(k, key_lo) >= 0)
         ++added;
   check(added == key_hi - key_lo, "%d rules were built for the keys %d..%d", added, key_lo + 1, key_hi);

   tmv::BinWriter w;
   tmv::writePluginState(st, w);
   check(loadStateFromMemory(p, w.data()), "the host can load a state carrying %d map rules", added);

   // let the DAW transport run the arrangement again and watch the keys
   r.pushParam(kParamPreviewPlay, 0.0);
   r.run(1, 64, false);
   drainHostCallbacks(p);
   r.setTransport(120.0, 0.0, true);
   r.run(one_second / 4, WaveDevice::kFrames, true);
   drainHostCallbacks(p);
   r.key_min  = 999;
   r.key_max  = -1;
   r.note_ons = 0;
   r.run(one_second, WaveDevice::kFrames, true);
   check(r.note_ons > 4, "the mapped arrangement still streams %d note-ons to the host", r.note_ons);
   check(r.key_min == key_lo && r.key_max == key_lo,
         "every note arrives on key %d once the map is on (heard %d..%d)", key_lo, r.key_min, r.key_max);

   const tmv::PluginState back = savedState(p);
   check(back.note_map.count() == size_t(added), "the project state carries the map (%zu rules)",
         back.note_map.count());

   // and with the map gone the keyboard spreads out again
   tmv::PluginState clean = back;
   clean.note_map.clear();
   tmv::BinWriter cw;
   tmv::writePluginState(clean, cw);
   check(loadStateFromMemory(p, cw.data()), "the host can load the state without the map");
   r.pushParam(kParamPreviewPlay, 0.0);
   r.run(1, 64, false);
   drainHostCallbacks(p);
   r.setTransport(120.0, 0.0, true);
   r.run(one_second / 4, WaveDevice::kFrames, true);
   drainHostCallbacks(p);
   r.key_min  = 999;
   r.key_max  = -1;
   r.note_ons = 0;
   r.run(one_second, WaveDevice::kFrames, true);
   check(r.key_max > r.key_min, "with the rules removed the notes spread out again (%d..%d)", r.key_min,
         r.key_max);

   r.pushParam(kParamPreviewPlay, 0.0);
   r.setTransport(120.0, 0.0, false);
   r.run(2, 64, false);
   drainHostCallbacks(p);
}

// The plug-in paints the arrange clips straight from the state we can read back,
// so the harness can work out where a clip is on screen and grab it with the mouse.
struct ClipRect {
   bool   ok = false;
   double x = 0, y = 0, w = 0, h = 0; // logical pixels inside the plug-in window
};

// The arrange pane rect (logical pixels) for a given state and client size. The
// plug-in anchors the arrange pane to the bottom edge and clamps its height, and
// the harness mirrors that so the buttons and clips can be clicked blind.
tmv::Rect arrangePaneOnWindow(const tmv::PluginState &st, double lw, double lh) {
   const double tb     = double(tmv::kToolbarH);
   const double gap    = double(tmv::kGAP);
   const double usable = std::max(0.0, lh - tb - gap);
   const double max_arr = std::max(double(tmv::kMinArrH), usable - double(tmv::kMinBodyH));
   double       arr_h  = std::min(std::max(st.arrange_height, double(tmv::kMinArrH)), max_arr);
   arr_h               = std::min(arr_h, std::max(double(tmv::kMinArrH), usable));
   const double arr_y  = std::max(tb + double(tmv::kMinBodyH) + gap, lh - arr_h);
   return tmv::Rect{0.0f, float(arr_y), float(lw), float(std::max(0.0, lh - arr_y))};
}

// The viewer pane rect (logical pixels) for a given state and client size: the
// harness mirrors Gui::layout() so the "+ place" button can be clicked blind.
tmv::Rect viewerPaneOnWindow(const tmv::PluginState &st, double lw, double lh) {
   const double tree_w = std::min(std::max(st.tree_width, double(tmv::kMinTreeW)),
                                  std::max(double(tmv::kMinTreeW), lw - double(tmv::kMinViewW) - double(tmv::kGAP)));
   const double usable = std::max(0.0, lh - double(tmv::kToolbarH) - double(tmv::kGAP));
   const double max_arr = std::max(double(tmv::kMinArrH), usable - double(tmv::kMinBodyH));
   double       arr_h  = std::min(std::max(st.arrange_height, double(tmv::kMinArrH)), max_arr);
   arr_h               = std::min(arr_h, std::max(double(tmv::kMinArrH), usable));
   const double arr_y  = std::max(double(tmv::kToolbarH) + double(tmv::kMinBodyH) + double(tmv::kGAP), lh - arr_h);
   const double body_h = std::max(double(tmv::kMinBodyH), arr_y - double(tmv::kToolbarH) - double(tmv::kGAP));
   return tmv::Rect{float(tree_w + tmv::kGAP), tmv::kToolbarH,
                    float(std::max(60.0, lw - tree_w - double(tmv::kGAP))), float(body_h)};
}

// The library pane is the left hand one, and it holds the filter box with the cross that
// takes the typed word away - so its rect is needed to aim at that cross.
tmv::Rect treePaneOnWindow(const tmv::PluginState &st, double lw, double lh) {
   const tmv::Rect view = viewerPaneOnWindow(st, lw, lh);
   const double    tree_w = std::max(double(tmv::kMinTreeW), double(view.x) - double(tmv::kGAP));
   return tmv::Rect{0.0f, view.y, float(tree_w), view.h};
}

ClipRect clipRectOnWindow(const tmv::PluginState &st, double lw, double lh, uint64_t id) {
   ClipRect out;

   // The lane area is the plug-in's own formula (gui.h), so the harness cannot aim at a body
   // the painter does not use - and since 0.16.0 that area stops above the horizontal bar.
   const tmv::Rect arr_pane = arrangePaneOnWindow(st, lw, lh);
   const tmv::Rect arr_body = tmv::arrangeBodyRect(arr_pane);
   const double    body_y   = double(arr_body.y);
   const double    body_h   = double(arr_body.h);

   tmv::Arrangement a = st.arrangement;
   const int        lanes = a.assignLanes(float(lw));
   const int        lane  = a.laneOf(id);
   const tmv::Clip *c     = a.find(id);
   if (!c || lanes <= 0 || lane < 0)
      return out;

   // A clip stores 0 for "as long as its source": the plug-in paints the source
   // length, so the harness has to resolve it the same way to hit the right pixel.
   double len = c->length_beats;
   if (len <= 0.0) {
      tmv::MidiData src;
      if (tmv::parseMidiFile(c->path, src) && src.musicalLengthBeats() > 0.0)
         len = src.musicalLengthBeats();
   }
   if (len <= 0.0)
      return out;

   // the lanes never shrink below kMinLaneH (the plug-in scrolls them instead)
   const double lane_h = std::max(double(tmv::kMinLaneH), body_h / double(lanes));
   out.x = (c->start_beat - a.view_beat) * a.px_per_beat;
   out.y = body_y + double(lane) * lane_h + 1.0;
   out.h = std::max(9.0, lane_h - 3.0);
   out.w = len * a.px_per_beat;
   out.ok = out.x >= 0.0 && out.x + out.w <= lw && out.y >= body_y && out.y + out.h <= body_y + body_h;
   return out;
}

void pumpFor(PumpCtx &pc, long ms) {
   const ULONGLONG until = GetTickCount64() + ULONGLONG(ms);
   while (GetTickCount64() < until) {
      guardedPump(pc);
      Sleep(5);
   }
}

void postClick(HWND hwnd, UINT msg, int phys_x, int phys_y, WPARAM keys) {
   PostMessageW(hwnd, msg, keys, LPARAM((DWORD(WORD(phys_y)) << 16) | WORD(phys_x)));
}

// presses, moves in a straight line, releases - all in physical client pixels. `keys` carries
// the modifier flags of the pointer messages, which is how a held `Shift` reaches a drag (a
// host puts them in `wParam`, and the plug-in reads them there first).
void dragPointer(HWND hwnd, int x0, int y0, int x1, int y1, int steps = 12, UINT keys = 0) {
   postClick(hwnd, WM_MOUSEMOVE, x0, y0, keys);
   postClick(hwnd, WM_LBUTTONDOWN, x0, y0, MK_LBUTTON | keys);
   for (int i = 1; i <= steps; ++i)
      postClick(hwnd, WM_MOUSEMOVE, x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, MK_LBUTTON | keys);
   postClick(hwnd, WM_LBUTTONUP, x1, y1, keys);
}

// A double press at one point, in the order a real mouse produces it: press, let go, press
// again inside the double click window, let go. The plug-in reads the second press as "this
// place, twice" - which is how a turned control hands its default value back, and how a
// library row starts to sound (0.16.3).
void doubleClickAt(HWND hwnd, int phys_x, int phys_y) {
   postClick(hwnd, WM_MOUSEMOVE, phys_x, phys_y, 0);
   postClick(hwnd, WM_LBUTTONDOWN, phys_x, phys_y, MK_LBUTTON);
   postClick(hwnd, WM_LBUTTONUP, phys_x, phys_y, 0);
   postClick(hwnd, WM_LBUTTONDBLCLK, phys_x, phys_y, MK_LBUTTON);
   postClick(hwnd, WM_LBUTTONUP, phys_x, phys_y, 0);
}

// WM_MOUSEWHEEL carries screen coordinates, the plug-in converts them back
void wheelAt(HWND hwnd, int phys_x, int phys_y, int notches_top_to_bottom, bool ctrl, bool shift = false) {
   POINT p{phys_x, phys_y};
   ClientToScreen(hwnd, &p);
   const short  delta = short(-notches_top_to_bottom * WHEEL_DELTA);
   WPARAM       wp    = WPARAM(DWORD(WORD(delta)) << 16);
   if (ctrl)
      wp |= MK_CONTROL;
   if (shift)
      wp |= MK_SHIFT;
   PostMessageW(hwnd, WM_MOUSEWHEEL, wp, LPARAM((DWORD(WORD(p.y)) << 16) | WORD(p.x)));
}

// the plug-in window understands this as "that file was dropped at that point"
bool simulatedDrop(HWND hwnd, const std::wstring &file, int phys_x, int phys_y) {
   if (!hwnd || file.empty())
      return false;
   const std::wstring body = file + L"\t" + std::to_wstring(phys_x) + L"\t" + std::to_wstring(phys_y) + L'\0';

   COPYDATASTRUCT cds;
   std::memset(&cds, 0, sizeof(cds));
   cds.dwData = tmv::kEzmvDropHook;
   cds.cbData = uint32_t(body.size() * sizeof(wchar_t));
   cds.lpData = const_cast<wchar_t *>(body.c_str());

   DWORD_PTR res = 0;
   const LRESULT ok = SendMessageTimeoutW(hwnd, WM_COPYDATA, WPARAM(g_host_window), LPARAM(&cds),
                                          SMTO_ABORTIFHUNG | SMTO_BLOCK, 3000, &res);
   return ok != 0 && res != 0;
}

// A throwaway window with a drop target of its own: the stand-in arrange view of a
// DAW. It is raised just before the hand off so the hit test can only find it, and it
// is gone again right after (a point on some other window's caption would depend on
// what happens to be on screen).
HWND makeStandInDaW(HWND avoid) {
   static bool registered = false;
   if (!registered) {
      WNDCLASSEXW wc;
      std::memset(&wc, 0, sizeof(wc));
      wc.cbSize        = sizeof(wc);
      wc.lpfnWndProc   = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT { return DefWindowProcW(h, m, w, l); };
      wc.hInstance     = GetModuleHandleW(nullptr);
      wc.lpszClassName = tmv::kStandInDaWClass;
      if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
         return nullptr;
      registered = true;
   }
   HWND w = CreateWindowExW(WS_EX_TOPMOST, tmv::kStandInDaWClass, L"stand-in arrange view", WS_OVERLAPPEDWINDOW,
                            0, 0, 260, 140, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
   if (!w)
      return nullptr;
   ShowWindow(w, SW_SHOWNOACTIVATE);

   // Somewhere on the virtual desktop, and somewhere the hit test actually finds: a
   // point off the screen or under another window would make the check below fail for
   // reasons that have nothing to do with the plug-in. The middle of the window also has
   // to lie outside the plug-in's own rectangle - a point on that window would be taken
   // as a drop inside the plug-in (its arrange), which is not what is being tested here.
   const int vl = GetSystemMetrics(SM_XVIRTUALSCREEN);
   const int vt = GetSystemMetrics(SM_YVIRTUALSCREEN);
   const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
   const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
   RECT      avoid_rc{};
   if (avoid)
      GetWindowRect(avoid, &avoid_rc);
   struct Spot { int dx, dy; };
   // A grid over the whole virtual desktop rather than a handful of remembered places: a
   // screen shared with an editor, a terminal and a couple of trays leaves few points that
   // no other window owns, and the hit test has to answer with this window for the check
   // below to mean anything. Kept topmost above the ordinary windows while it is looked for.
   for (int fy = 1; fy <= 6; ++fy) {
      for (int fx = 1; fx <= 8; ++fx) {
         const int x = vl + vw * fx / 9 - 130;
         const int y = vt + vh * fy / 7 - 70;
         SetWindowPos(w, HWND_TOPMOST, x, y, 260, 140, SWP_NOACTIVATE);
         POINT mid{LONG(x + 130), LONG(y + 70)};
         if (avoid && PtInRect(&avoid_rc, mid))
            continue; // the plug-in itself would answer this drop, not the stand-in
         if (WindowFromPoint(mid) == w)
            return w;
      }
   }
   return w; // the checks below report what the hit test saw
}

HWND g_stand_in   = nullptr;
HostDropTarget *g_stand_in_target = nullptr;

// The drop of the hand carried file, as the plug-in performs it: the point is given in
// physical client pixels of the plug-in window (possibly outside it), and the window
// standing there is asked through its own drop target.
bool handOffDrop(HWND hwnd, const std::wstring &file, int phys_x, int phys_y) {
   if (!hwnd || file.empty())
      return false;
   const std::wstring body = file + L"\t" + std::to_wstring(phys_x) + L"\t" + std::to_wstring(phys_y) + L'\0';

   COPYDATASTRUCT cds;
   std::memset(&cds, 0, sizeof(cds));
   cds.dwData = tmv::kEzmvHandDropHook;
   cds.cbData = uint32_t(body.size() * sizeof(wchar_t));
   cds.lpData = const_cast<wchar_t *>(body.c_str());

   DWORD_PTR res = 0;
   const LRESULT ok = SendMessageTimeoutW(hwnd, WM_COPYDATA, WPARAM(g_host_window), LPARAM(&cds),
                                          SMTO_ABORTIFHUNG | SMTO_BLOCK, 3000, &res);
   return ok != 0 && res != 0;
}

std::wstring shotWithSuffix(const std::wstring &shot, const wchar_t *suffix) {
   size_t cut = shot.size();
   if (cut > 4 && shot.compare(cut - 4, 4, L".bmp") == 0)
      cut -= 4;
   return shot.substr(0, cut) + suffix + L".bmp";
}







void verifyUiInteraction(const clap_plugin_t *p, HWND win, double scale, const Options &opt, PumpCtx &pc,
                         Shot &resized, Shot &notemap, Shot &settings) {
   std::printf("\n[drag + resize]\n");
   if (!win || !p) {
      check(false, "the ui probes need the plug-in window");
      return;
   }

   uint32_t pw = 0, ph = 0;
   if (g_gui && g_gui->get_size)
      g_gui->get_size(p, &pw, &ph);
   const double sc = scale > 0.0 ? scale : 1.0;
   std::printf("  [host] client %ux%u at scale %g\n", pw, ph, sc);

   const tmv::PluginState st = savedState(p);
   const double l_h      = double(ph) / sc;
   const double tree_w   = st.tree_width;
   const double arr_top  = l_h - st.arrange_height; // the arrange pane hangs on the bottom edge
   const double rows_top = double(tmv::kToolbarH) + double(tmv::kHeaderH) + double(tmv::kTabH)
                         + double(tmv::kFilterH) + 10.0;

   // ---- drag from the library tree into the arrange area -------------------
   const size_t clips_before = st.arrangement.clips.size();
   const bool   placed       = simulatedDrop(win, opt.drop_file, int(pw * 0.45), int(ph - 14));
   pumpFor(pc, 300);
   const size_t clips_after = savedState(p).arrangement.clips.size();
   check(placed && clips_after == clips_before + 1, "dropping a library file into the arrange area placed a clip (%zu -> %zu)",
         clips_before, clips_after);
   check(logHas("this window accepts file drops"), "the plug-in window registered an OLE drop target");

   // ---- the library / viewer splitter --------------------------------------
   const int sx = int((tree_w + 4.0) * sc);
   const int sy = int((double(tmv::kToolbarH) + 60.0) * sc);
   dragPointer(win, sx, sy, sx + int(40.0 * sc), sy);
   pumpFor(pc, 260);
   const double tree_after = savedState(p).tree_width;
   check(tree_after > tree_w + 20.0 && tree_after < tree_w + 60.0,
         "dragging the splitter right widened the library %.0f -> %.0f px", tree_w, tree_after);

   // ---- the arrange splitter must follow the pointer, not fight it ---------
   const int hx = int(60.0 * sc);
   const int hy = int((arr_top - 3.0) * sc);
   dragPointer(win, hx, hy, hx, hy + int(40.0 * sc)); // the pointer travels down
   pumpFor(pc, 260);
   const tmv::PluginState st2 = savedState(p);
   check(st2.arrange_height < st.arrange_height - 20.0,
         "dragging the arrange handle down shrank the area %.0f -> %.0f px", st.arrange_height, st2.arrange_height);

   dragPointer(win, hx, hy + int(40.0 * sc), hx, hy); // ... and back up again
   pumpFor(pc, 240);
   const tmv::PluginState st3 = savedState(p);
   check(st3.arrange_height > st2.arrange_height + 20.0, "dragging it up grew the area again to %.0f px",
         st3.arrange_height);

   // ---- the tree must not jump back to the top -----------------------------
   const int tpx = int((tree_w * 0.4) * sc);
   const int tpy = int((rows_top + 40.0) * sc);
   wheelAt(win, tpx, tpy, 6, false);
   pumpFor(pc, 240);
   const double scrolled = savedState(p).tree_scroll;
   check(scrolled > 20.0, "the wheel scrolled the library tree to %.0f px", scrolled);

   const bool tree_drop = simulatedDrop(win, opt.drop_file, tpx, tpy);
   pumpFor(pc, 260);
   const tmv::PluginState st4 = savedState(p);
   check(tree_drop && std::fabs(st4.tree_scroll - scrolled) < std::max(30.0, scrolled * 0.5),
         "opening a file through the tree kept the scroll at %.0f px (was %.0f), no jump to the top",
         st4.tree_scroll, scrolled);

   // ---- the arrange items: drag in, move, resize, remove ------------------
   const tmv::PluginState st5 = savedState(p);
   const double           lay_w = double(pw) / sc;
   const double           lay_h = double(ph) / sc;

   // A pattern dragged out of the LIBRARY tree into the arrange area. The harness
   // scanned the same root, knows the filter the keystrokes typed and reads the
   // scroll offset back from the state, so it can point at a real tree row.
   {
      const std::wstring root = opt.mididata.empty() ? findLibraryRoot(opt) : opt.mididata;
      tmv::TreeSnapshot  tree;
      std::wstring       err;
      if (tmv::scanTree(root, tree, err)) {
         tmv::applyExpanded(tree, st5.expanded);
         const std::vector<int> rows = tmv::flattenTree(tree, L"intro");
         const double rows_y   = double(tmv::kToolbarH) + double(tmv::kHeaderH) + double(tmv::kTabH)
                               + double(tmv::kFilterH) + 10.0;
         const int    first    = st5.tree_scroll > 0.0 ? int(st5.tree_scroll / double(tmv::kRowH)) : 0;
         size_t       row      = rows.size();
         for (size_t i = size_t(first); i < rows.size(); ++i) {
            const size_t node = size_t(rows[i]);
            if (node < tree.nodes.size() && tree.nodes[node].isMidi()) {
               row = i;
               break;
            }
         }
         if (row < rows.size()) {
            const double y_logical = rows_y + double(row) * double(tmv::kRowH) - st5.tree_scroll
                                     + double(tmv::kRowH) * 0.5;
            const int    y         = int(y_logical * sc);
            const int    x         = int(st5.tree_width * 0.5 * sc);
            std::printf("  [host] dragging the tree row '%s' (row %zu, y %.0f logical) into the arrange area\n",
                        tmv::utf8FromWide(tree.nodes[size_t(rows[row])].name).c_str(), row, y_logical);
            const size_t before = st5.arrangement.clips.size();
            dragPointer(win, x, y, int(pw * 0.35), int(ph - 40));
            pumpFor(pc, 320);
            const size_t after = savedState(p).arrangement.clips.size();
            check(after == before + 1, "dragging a pattern out of the library tree placed it in the arrange area (%zu -> %zu)",
                  before, after);
         } else {
            check(false, "a library file row was visible for the tree drag test");
         }
      } else {
         check(false, "the harness could scan the library for the tree drag test");
      }
   }

   // A pattern dragged from the viewer roll into the arrange area never touches
   // OLE (the pointer stays inside), so no host can swallow it.
   const tmv::PluginState st5b   = savedState(p);
   const size_t before_roll_drag = st5b.arrangement.clips.size();
   // The press starts well below the pane's words and its bar strip (0.16.4: the strip moved
   // down under the words), so the roll is what the gesture grabs and not the strip that
   // answers a press by playing from there.
   dragPointer(win, int((st5b.tree_width + 100.0) * sc),
               int((double(tmv::kToolbarH) + 130.0) * sc), int(pw * 0.55),
               int(ph - 26));
   pumpFor(pc, 300);
   const size_t after_roll_drag = savedState(p).arrangement.clips.size();
   check(after_roll_drag == before_roll_drag + 1,
         "dragging a pattern out of the viewer into the arrange area placed it (%zu -> %zu)", before_roll_drag,
         after_roll_drag);

   // "+ place" now lives in the ARRANGE header - that is the area it changes. It is
   // still the click only path that keeps working when a host swallows a drag or
   // never hands over the keyboard focus.
   {
      const tmv::PluginState sv     = savedState(p);
      const tmv::Rect        apane  = arrangePaneOnWindow(sv, lay_w, lay_h);
      const tmv::Rect        place  = tmv::arrangePlaceRect(apane);
      const int              px     = int((place.x + place.w * 0.5) * sc);
      const int              py     = int((place.y + place.h * 0.5) * sc);
      const size_t           before_place = sv.arrangement.clips.size();
      postClick(win, WM_MOUSEMOVE, px, py, 0);
      pumpFor(pc, 90);
      postClick(win, WM_LBUTTONDOWN, px, py, MK_LBUTTON);
      pumpFor(pc, 80);
      postClick(win, WM_LBUTTONUP, px, py, 0);
      pumpFor(pc, 320);
      const size_t after_place = savedState(p).arrangement.clips.size();
      check(after_place == before_place + 1,
            "the \"+ place\" button of the ARRANGE header put the shown pattern in there (%zu -> %zu)",
            before_place, after_place);
   }

   // ---- what the ▶ button sounds: the area that was used last ----------------
   // A click in the library hands the play button to that file, a click in the
   // arrange area hands it to the arrangement - and there the ARRANGE cursor is
   // where playback begins. The plug-in reports both in its "preview plan:" line,
   // as `(source 1|2, starts at beat N)`.
   {
      const tmv::Rect bar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::Rect play = tmv::playBtnRect(bar);

      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      const auto clickPlay = [&]() { clickAt(double(play.x) + play.w * 0.5, double(play.y) + play.h * 0.5); };
      // the number that follows `needle` in the last "preview plan:" line
      const auto planNumber = [](const char *needle, double *out) -> bool {
         const std::string line = logWith("preview plan:");
         const size_t      at   = line.rfind(needle);
         if (at == std::string::npos)
            return false;
         *out = std::strtod(line.c_str() + at + std::strlen(needle), nullptr);
         return true;
      };
      const auto stopIfPlaying = [&]() {
         double playing = 0.0;
         if (g_params && g_params->get_value)
            g_params->get_value(p, kParamPreviewPlay, &playing);
         if (playing > 0.5)
            clickPlay();
      };

      // (a) a click on a library row, then ▶: that library file is what sounds
      const tmv::PluginState stl  = savedState(p);
      const std::wstring     root = opt.mididata.empty() ? findLibraryRoot(opt) : opt.mididata;
      tmv::TreeSnapshot      tree;
      std::wstring           terr;
      bool                   row_hit = false;
      if (tmv::scanTree(root, tree, terr)) {
         tmv::applyExpanded(tree, stl.expanded);
         const std::vector<int> rows = tmv::flattenTree(tree, L"intro");
         const double rows_y = double(tmv::kToolbarH) + double(tmv::kHeaderH) + double(tmv::kTabH)
                             + double(tmv::kFilterH) + 10.0;
         const int    first  = stl.tree_scroll > 0.0 ? int(stl.tree_scroll / double(tmv::kRowH)) : 0;
         size_t       pick   = rows.size();
         for (size_t i = size_t(first); i < rows.size(); ++i) {
            const size_t node = size_t(rows[i]);
            if (node < tree.nodes.size() && tree.nodes[node].isMidi()) {
               pick = i;
               break;
            }
         }
         if (pick < rows.size()) {
            const double y_logical = rows_y + double(pick) * double(tmv::kRowH) - stl.tree_scroll
                                   + double(tmv::kRowH) * 0.5;
            clickAt(double(stl.tree_width) * 0.5, y_logical);
            row_hit = true;
         }
      }
      stopIfPlaying();
      clickPlay();
      double source_file = -1.0;
      const bool got_file = row_hit && planNumber("(source ", &source_file);
      stopIfPlaying();
      check(got_file && std::fabs(source_file - 1.0) < 0.1,
            "a click in the library hands the play button to that file (source %g)", source_file);

      // (b) a click on the ARRANGE ruler, then ▶: the arrangement sounds, and it
      // starts right where that cursor was put
      const tmv::PluginState stp = savedState(p);
      const tmv::Rect        ap  = arrangePaneOnWindow(stp, lay_w, lay_h);
      const double ruler_y = double(ap.y) + double(tmv::kHeaderH) + double(tmv::kRulerH) * 0.5;
      const double want    = stp.arrangement.view_beat
                           + (lay_w * 0.5) / std::max(1.0, double(stp.arrangement.px_per_beat));
      const double snapped = stp.arrangement.snap_beats > 0.0
                                ? std::round(want / stp.arrangement.snap_beats) * stp.arrangement.snap_beats
                                : want;
      clickAt(lay_w * 0.5, ruler_y);
      stopIfPlaying();
      clickPlay();
      double source_arr = -1.0, start_beat = -1.0;
      const bool got_arr   = planNumber("(source ", &source_arr);
      const bool got_start = planNumber("starts at beat ", &start_beat);
      stopIfPlaying();
      check(got_arr && std::fabs(source_arr - 2.0) < 0.1,
            "a click in the arrange area hands the play button to the arrangement (source %g)", source_arr);
      check(got_start && std::fabs(start_beat - snapped) < 0.2,
            "the arrangement preview starts at the ARRANGE cursor (beat %.2f, the marker stood at %.2f)",
            start_beat, snapped);
   }

   // ---- what an edit does while the ARRANGE view is already sounding (0.15.4) ----
   // Selecting, muting, moving an item or turning one item's velocity changes **what** plays,
   // not where the listener stands: the plan is rebuilt with the playhead kept on its beat. An
   // arrangement whose clips are all muted is silent rather than over, so un-muting brings the
   // sound back at the very beat it was taken away from - no second press of ▶. And a click on
   // a LIBRARY row while the arrangement runs shows that pattern in the VIEWER only: it does
   // not take the preview over and start a file at its own beginning.
   {
      const tmv::PluginState sp = savedState(p);
      const tmv::Rect        ap = arrangePaneOnWindow(sp, lay_w, lay_h);
      const tmv::Rect        bar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::Rect        play = tmv::playBtnRect(bar);

      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };
      const auto playingNow = [&]() {
         double v = 0.0;
         if (g_params)
            g_params->get_value(p, kParamPreviewPlay, &v);
         return v > 0.5;
      };
      // the beat the last "preview keeps its head" line reported
      const auto keptBeat = []() {
         const std::string line = logWith("preview keeps its head");
         const size_t      at   = line.rfind("beat ");
         return (at == std::string::npos) ? -1.0 : std::strtod(line.c_str() + at + 5, nullptr);
      };

      const double ruler_y = double(ap.y) + double(tmv::kHeaderH) + double(tmv::kRulerH) * 0.5;
      clickAt(lay_w * 0.5, ruler_y); // the arrange pane owns the play button again
      if (!playingNow())
         clickRect(play);           // ▶, from the ARRANGE cursor
      pumpFor(pc, 1400);            // its own clock moves the playhead along
      check(playingNow(), "the arrangement plays on its own clock for the edits that follow");

      const int    kept_before       = logCount("preview keeps its head");
      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_ALL)); // select every clip
      const double beat_at_mute      = keptBeat();
      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_MUTE)); // every clip silent
      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_MUTE)); // ... audible again
      const double beat_after_unmute = keptBeat();
      check(logCount("preview keeps its head") >= kept_before + 3,
            "selecting, muting and un-muting each rebuilt the plan with no rewind (%d of them)",
            logCount("preview keeps its head") - kept_before);
      check(beat_at_mute > 0.5 && beat_after_unmute > 0.5,
            "and the playhead kept a beat of its own through them (%.2f at the mute, %.2f after the unmute)",
            beat_at_mute, beat_after_unmute);

      if (pc.r) {
         const int blocks = std::max(8, int(pc.r->sr / double(WaveDevice::kFrames))); // a second of audio
         pc.r->note_ons   = 0;
         pc.r->run(blocks, WaveDevice::kFrames, false);
         check(pc.r->note_ons > 0,
               "the arrangement sounds again after the mute / unmute pair, with no second ▶ (%d note-ons)",
               pc.r->note_ons);
      }

      // the LIBRARY pane cannot take the preview away from an arrangement that is running
      const tmv::PluginState sl        = savedState(p);
      const tmv::Rect        tp        = treePaneOnWindow(sl, lay_w, lay_h);
      const double           lib_rows  = double(tmv::treeRowsTop(tp));
      const int              row_logs  = logCount("library row:");
      bool                   have_row  = false;
      for (int k = 0; k < 24; ++k) {
         const double y = lib_rows + double(k) * double(tmv::kRowH) + double(tmv::kRowH) * 0.5;
         if (y > double(tp.bottom()) - 6.0)
            break;
         clickAt(double(tp.x) + 60.0, y);
         if (logCount("library row:") > row_logs) {
            have_row = true;
            break;
         }
      }
      check(have_row, "a library pattern row stood under the pointer while the arrangement played");
      check(logHas("the preview stays the arrangement"),
            "clicking it left the preview with the arrangement: %s",
            logWith("preview stays the arrangement").c_str());
      check(logWith("preview plan:").find("(source 2,") != std::string::npos,
            "the plan still names the arrangement as its subject: %s", logWith("preview plan:").c_str());
      check(playingNow(), "and the arrangement is still the one that sounds");

      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_ALL)); // the selection back to none
      if (playingNow())
         clickRect(play); // and stop again for the tests that follow
      pumpFor(pc, 300);

      // A browsing click in the LIBRARY pane hands the VIEWER that pattern, which is right but
      // not what the tests below were written for: put the roll back on one arrange item (a
      // plain click selects exactly one, and the roll follows it again). The item placed by the
      // "+ place" check is the newest one, so it is the item that was selected before.
      const tmv::PluginState se = savedState(p);
      uint64_t                 newest = 0;
      for (const tmv::Clip &c : se.arrangement.clips)
         if (c.id > newest)
            newest = c.id;
      const ClipRect crc = clipRectOnWindow(se, lay_w, lay_h, newest);
      if (crc.ok)
         clickAt(crc.x + crc.w * 0.5, crc.y + crc.h * 0.5);
      pumpFor(pc, 260);
   }

   // Grab an existing clip with the mouse and move it.
   const tmv::PluginState st6 = savedState(p);
   uint64_t                 picked = 0;
   for (const tmv::Clip &c : st6.arrangement.clips)
      if (c.length_beats > 1.0 && c.start_beat < 30.0) {
         picked = c.id;
         break;
      }
   const ClipRect cr = clipRectOnWindow(st6, lay_w, lay_h, picked);
   check(picked != 0 && cr.ok, "an arrange clip is reachable with the mouse (%.0f,%.0f %.0fx%.0f)", cr.x, cr.y, cr.w,
         cr.h);

   if (cr.ok) {
      const double start_before = st6.arrangement.find(picked)->start_beat;
      const int    gx           = int((cr.x + cr.w * 0.4) * sc);
      const int    gy           = int((cr.y + cr.h * 0.5) * sc);
      dragPointer(win, gx, gy, gx + int(120.0 * sc), gy);
      pumpFor(pc, 260);

      const tmv::PluginState st7 = savedState(p);
      const tmv::Clip       *mv  = st7.arrangement.find(picked);
      check(mv && mv->start_beat > start_before + 2.0, "dragging a clip moved it from beat %.2f to %.2f", start_before,
            mv ? mv->start_beat : -1.0);

      // its right edge changes the length
      const double   len_before = mv ? mv->length_beats : -1.0;
      const ClipRect cr2        = clipRectOnWindow(st7, lay_w, lay_h, picked);
      if (mv && cr2.ok) {
         const int ex = int((cr2.x + cr2.w - 4.0) * sc);
         const int ey = int((cr2.y + cr2.h * 0.5) * sc);
         dragPointer(win, ex, ey, ex + int(120.0 * sc), ey);
         pumpFor(pc, 260);
      }
      const tmv::PluginState st8 = savedState(p);
      const tmv::Clip       *rs  = st8.arrangement.find(picked);
      check(rs && rs->length_beats > len_before + 2.0, "dragging its right edge made it %.2f -> %.2f beats long",
            len_before, rs ? rs->length_beats : -1.0);

      // The cross that used to stand on every clip is gone (0.16.0): a clip is removed by
      // picking it and pressing "- del" in the header, the way a DAW does it. The place the
      // cross had is clip body now, so the first press here has to select and not remove.
      const ClipRect cr3        = clipRectOnWindow(st8, lay_w, lay_h, picked);
      const size_t   cnt_before = st8.arrangement.clips.size();
      const tmv::Rect ap3       = arrangePaneOnWindow(st8, lay_w, lay_h);
      auto clickLogical = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 120);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 260);
      };
      if (rs && cr3.ok) {
         clickLogical(cr3.x + cr3.w - 18.5, cr3.y + cr3.h * 0.5); // where the cross used to be
         check(savedState(p).arrangement.clips.size() == cnt_before,
               "a press at the place the cross had removes nothing any more - it selects (%zu clip(s) left)",
               cnt_before);
         const tmv::Rect del_r = tmv::arrangeButtonRect(ap3, tmv::ARR_BTN_DEL);
         clickLogical(double(del_r.x) + del_r.w * 0.5, double(del_r.y) + del_r.h * 0.5);
      }
      const size_t cnt_after = savedState(p).arrangement.clips.size();
      check(cnt_after + 1 == cnt_before, "\"- del\" took the selected clip away (%zu -> %zu)", cnt_before,
            cnt_after);

      // ---- the undo / redo group of the header ----------------------------
      // 0.15.0: every arrange edit takes a step of its own, and the two commands that walk
      // back and forth over those steps sit in one group at the top of the window, left of
      // SETTING. They are buttons rather than only Ctrl+Z because a DAW keeps the keyboard
      // focus in its own window: without them no edit here could ever be taken back. The
      // clip "- del" removed a moment ago is what has to come back.
      {
         const tmv::Rect hbar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
         const tmv::Rect un = tmv::undoBtnRect(hbar);
         const tmv::Rect re = tmv::redoBtnRect(hbar);
         const auto      clickTool = [&](const tmv::Rect &r) {
            const int cx = int((r.x + r.w * 0.5) * sc);
            const int cy = int((r.y + r.h * 0.5) * sc);
            postClick(win, WM_MOUSEMOVE, cx, cy, 0);
            pumpFor(pc, 90);
            postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
            pumpFor(pc, 80);
            postClick(win, WM_LBUTTONUP, cx, cy, 0);
            pumpFor(pc, 300);
         };
         check(re.x > un.right() && re.right() <= tmv::settingsBtnRect(hbar).x,
               "the two commands are one group - \"undo\" beside \"redo\", the pair left of SETTING "
               "(%.0f .. %.0f against %.0f)",
               double(un.x), double(re.right()), double(tmv::settingsBtnRect(hbar).x));

         const size_t gone = savedState(p).arrangement.clips.size();
         clickTool(un);
         pumpFor(pc, 340);
         const size_t back = savedState(p).arrangement.clips.size();
         check(back == gone + 1, "\"undo\" put the clip \"- del\" removed back (%zu -> %zu)", gone, back);
         check(logHas("undo: deleted clips"), "and named what was taken back: %s", logWith("undo: ").c_str());

         clickTool(re);
         pumpFor(pc, 340);
         const size_t again = savedState(p).arrangement.clips.size();
         check(again == gone, "\"redo\" took it away again (%zu -> %zu)", back, again);
         check(logHas("redo: deleted clips"), "and what was put back: %s", logWith("redo: ").c_str());

         // the same pair once more: the buttons stay answerable, and the state ends where it began
         clickTool(un);
         pumpFor(pc, 340);
         clickTool(re);
         pumpFor(pc, 340);
         check(savedState(p).arrangement.clips.size() == gone,
               "walking back and forth over the same step lands on the same arrangement (%zu clips)",
               savedState(p).arrangement.clips.size());
      }
   }

   // A host may take the mouse capture away from our window. The drag still has
   // to follow the pointer, otherwise no arrange item can be moved in a DAW.
   {
      const tmv::PluginState st9  = savedState(p);
      uint64_t               held = 0;
      for (const tmv::Clip &c : st9.arrangement.clips)
         if (c.length_beats > 1.0 && c.start_beat < 30.0) {
            held = c.id;
            break;
         }
      const ClipRect   cr4 = clipRectOnWindow(st9, lay_w, lay_h, held);
      const tmv::Clip *src = st9.arrangement.find(held);
      if (cr4.ok && src) {
         const double before = src->start_beat;
         const int    gx     = int((cr4.x + cr4.w * 0.4) * sc);
         const int    gy     = int((cr4.y + cr4.h * 0.5) * sc);
         const int    dx     = int(110.0 * sc);
         postClick(win, WM_MOUSEMOVE, gx, gy, 0);
         postClick(win, WM_LBUTTONDOWN, gx, gy, MK_LBUTTON);
         pumpFor(pc, 90);
         PostMessageW(win, WM_CAPTURECHANGED, 0, 0); // the host steals the capture
         pumpFor(pc, 90);
         for (int i = 1; i <= 8; ++i)
            postClick(win, WM_MOUSEMOVE, gx + dx * i / 8, gy, MK_LBUTTON);
         postClick(win, WM_LBUTTONUP, gx + dx, gy, 0);
         pumpFor(pc, 260);

         const tmv::PluginState st10 = savedState(p);
         const tmv::Clip       *kept = st10.arrangement.find(held);
         check(kept && kept->start_beat > before + 2.0,
               "a clip drag survives the host taking the mouse capture (beat %.2f -> %.2f)", before,
               kept ? kept->start_beat : -1.0);
      } else {
         check(false, "a clip was reachable for the lost capture drag test");
      }
   }

   // ---- the toolbar switches: AUDIO OUT and the preview tempo -------------
   // Both are pure click targets with fixed rectangles, and both have to reach the
   // host as parameters, the project state and the settings ini as well.
   {
      const tmv::Rect bar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const auto      clickTool = [&](const tmv::Rect &r) {
         const int bx = int((r.x + r.w * 0.5f) * sc);
         const int by = int((r.y + r.h * 0.5f) * sc);
         postClick(win, WM_MOUSEMOVE, bx, by, 0);
         pumpFor(pc, 70);
         postClick(win, WM_LBUTTONDOWN, bx, by, MK_LBUTTON);
         pumpFor(pc, 70);
         postClick(win, WM_LBUTTONUP, bx, by, 0);
         pumpFor(pc, 200);
      };
      const auto toolValue = [&](clap_id id, double *out) {
         if (g_params && g_params->get_value)
            g_params->get_value(p, id, out);
      };

      double audio = -1.0;
      toolValue(kParamAudioOut, &audio);
      clickTool(tmv::audioOutBtnRect(bar));
      double audio_off = -1.0;
      toolValue(kParamAudioOut, &audio_off);
      check(audio > 0.5 && audio_off < 0.5, "clicking AUDIO OUT silenced the built-in synth (%g -> %g)", audio,
            audio_off);
      clickTool(tmv::audioOutBtnRect(bar));
      double audio_back = -1.0;
      toolValue(kParamAudioOut, &audio_back);
      check(audio_back > 0.5, "clicking AUDIO OUT again made it audible again (%g)", audio_back);
      check(logHas("internal audio out"), "the synth switch is reported through the host log");

      double bpm_before = -1.0;
      toolValue(kParamPreviewBpm, &bpm_before);
      clickTool(tmv::tempoUpRect(bar));
      clickTool(tmv::tempoUpRect(bar));
      double bpm_fixed = -1.0;
      toolValue(kParamPreviewBpm, &bpm_fixed);
      check(bpm_before == 0.0 && bpm_fixed > 20.0, "the + button pinned a preview tempo that had been automatic (%g -> %.1f)",
            bpm_before, bpm_fixed);

      const tmv::PluginState stT = savedState(p);
      check(std::fabs(stT.preview_bpm - bpm_fixed) < 0.01, "the preview tempo is kept in the project state (%.1f bpm)",
            stT.preview_bpm);
      check(stT.audio_out, "the saved state still asks for the built-in synth to be audible");

      // the read-out itself can be scrubbed: 100 logical pixels are about 40 BPM
      const tmv::Rect tval = tmv::tempoValueRect(bar);
      const int       tcy  = int((tval.y + tval.h * 0.5f) * sc);
      dragPointer(win, int((tval.x + tval.w * 0.5f) * sc), tcy, int((tval.x + tval.w * 0.5f + 100.0) * sc), tcy);
      pumpFor(pc, 300);
      double bpm_scrub = 0.0;
      toolValue(kParamPreviewBpm, &bpm_scrub);
      check(bpm_scrub > bpm_fixed + 20.0, "dragging the tempo read-out raised it %.1f -> %.1f bpm", bpm_fixed,
            bpm_scrub);

      clickTool(tmv::tempoAutoRect(bar));
      double bpm_auto = 1.0;
      toolValue(kParamPreviewBpm, &bpm_auto);
      check(bpm_auto == 0.0, "the AUTO button gives the tempo back to the source / the host (%g)", bpm_auto);

      // ---- the settings ini has to carry what the gui decided -------------
      std::vector<uint8_t> ini_bytes;
      std::string          ini;
      if (tmv::readFileBytes(opt.settings, ini_bytes) && !ini_bytes.empty())
         ini.assign(ini_bytes.begin(), ini_bytes.end());
      check(!ini.empty(), "the plug-in wrote its settings ini at %s", u8(opt.settings).c_str());
      check(ini.find("[paths]") != std::string::npos && ini.find("[preview]") != std::string::npos
               && ini.find("[audio]") != std::string::npos && ini.find("[look]") != std::string::npos
               && ini.find("[midi]") != std::string::npos,
            "the settings ini carries the paths / preview / audio / look / midi sections");
      check(ini.find("scheme=") != std::string::npos && ini.find("kit=") != std::string::npos,
            "the settings ini names the colour scheme and the built-in kit to open with");
      // 0.16.1: the knob of the outgoing MIDI and the question a preset's x asks. The untouched
      // case of the `Global vel` dial is `vel=1` (x100 % - the strength the files write). The
      // `pan` line - the dial that stood beside it - is still read and written for 0.16.5 so an
      // older ini keeps its line, but nothing applies it any more.
      check(ini.find("vel=1.000") != std::string::npos && ini.find("pan=1.000") != std::string::npos,
            "the settings ini starts the MIDI dial at x100%% and keeps the retired pan line "
            "(vel=1.000 / pan=1.000)");
      check(ini.find("confirm_delete=1") != std::string::npos,
            "the settings ini asks before a preset is removed, by default");
      check(ini.find("mididata") != std::string::npos, "the settings ini remembered the MIDI library folder");
      check(ini.find("bpm=0.0") != std::string::npos, "the settings ini kept the automatic tempo for the next session");
      check(ini.find("out=1") != std::string::npos, "the settings ini kept the built-in synth audible");
      check(logHas("settings written:"), "the plug-in logged the settings write");
   }

   // ---- the arrange header buttons: commands a keyboard cannot reach -------
   // A DAW keeps the keyboard focus in its own window, so Del / Ctrl+A never
   // arrive here. These buttons are clicked exactly like a user would.
   {
      const tmv::PluginState sa   = savedState(p);
      const tmv::Rect        pane = arrangePaneOnWindow(sa, lay_w, lay_h);
      const auto             clickButton = [&](int index) {
         const tmv::Rect b = tmv::arrangeButtonRect(pane, index);
         const int       bx = int((b.x + b.w * 0.5) * sc);
         const int       by = int((b.y + b.h * 0.5) * sc);
         postClick(win, WM_MOUSEMOVE, bx, by, 0);
         pumpFor(pc, 90);
         postClick(win, WM_LBUTTONDOWN, bx, by, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, bx, by, 0);
         pumpFor(pc, 240);
      };

      // The selection itself is not part of the saved state, so the "all" button
      // is verified through the command that needs it: "mute" only changes clips
      // that are selected.
      const int n_all = int(sa.arrangement.clips.size());
      clickButton(tmv::ARR_BTN_ALL); // "select all"
      clickButton(tmv::ARR_BTN_MUTE); // "mute"
      const tmv::PluginState sb = savedState(p);
      int                    nm = 0;
      for (const tmv::Clip &c : sb.arrangement.clips)
         if (c.muted)
            ++nm;
      check(n_all > 0 && nm == n_all, "\"select all\" then \"mute\" by click silenced every clip (%d of %d), no keyboard focus needed", nm,
            n_all);

      clickButton(tmv::ARR_BTN_MUTE); // "mute" once more: the same clips play again
      const tmv::PluginState sd = savedState(p);
      int                      nl = 0;
      for (const tmv::Clip &c : sd.arrangement.clips)
         if (!c.muted)
            ++nl;
      check(nl == n_all, "the \"mute\" button a second time brought every clip back (%d of %d)", nl, n_all);

      clickButton(tmv::ARR_BTN_DEL); // "- del": every clip is still selected
      const tmv::PluginState se = savedState(p);
      check(se.arrangement.clips.empty(), "the \"- del\" button removed the selected clips (%d -> %zu)", n_all,
            se.arrangement.clips.size());

      // one pattern back, so the resized screenshot shows an arrangement again
      if (!opt.drop_file.empty() && simulatedDrop(win, opt.drop_file, int(pw * 0.30), int(ph - 40)))
         pumpFor(pc, 300);
      check(!savedState(p).arrangement.clips.empty(), "a pattern was placed again after the button removal test");

      // ---- the ARRANGE header's transport row: "<< < ▶ > >>" --------------
      // 0.15.0 brought "bar 1": the wheel and the arrow keys carried the view along the song
      // and the ruler put the marker anywhere, but nothing brought both back to the beginning -
      // after scrolling a few pages right that is the first thing a seat asks for. 0.16.0
      // spells that button "<<" and gives it neighbours: "<" / ">" step the marker one place
      // along the snap grid, ">>" takes the marker to the last item, and the ▶ standing in
      // this row plays this view - which the button says by where it stands, instead of
      // depending on what was clicked last. The view is part of the project, so it reads back.
      {
         const double rx = double(pane.x) + 200.0;
         const double ry = double(pane.y) + double(tmv::kHeaderH) + double(tmv::kRulerH) + 30.0;
         for (int i = 0; i < 10; ++i)
            wheelAt(win, int(rx * sc), int(ry * sc), 3, false); // the wheel pages the arrange view right
         pumpFor(pc, 420);
         const tmv::PluginState away = savedState(p);
         check(away.arrangement.view_beat > 0.5, "the wheel carried the arrange view to beat %.2f",
               away.arrangement.view_beat);

         clickButton(tmv::ARR_BTN_START);
         const tmv::PluginState home = savedState(p);
         check(home.arrangement.view_beat == 0.0, "\"<<\" put the view back at the beginning (%.2f -> %.2f)",
               away.arrangement.view_beat, home.arrangement.view_beat);
         check(logHas("went back to beat 0"), "and the marker went with it: %s", logWith("arrange view").c_str());
         check(away.arrangement.clips.size() == home.arrangement.clips.size() && !home.arrangement.clips.empty(),
               "and nothing about the arrangement itself moved (%zu clips before, %zu after)",
               away.arrangement.clips.size(), home.arrangement.clips.size());

         // the beat a step / end log reports: the number that follows the needle
         auto beatAfter = [](const std::string &line, const char *needle) -> double {
            const size_t at = line.find(needle);
            double       v  = -1.0;
            if (at != std::string::npos)
               std::sscanf(line.c_str() + at + std::strlen(needle), "%lf", &v);
            return v;
         };
         const int steps_before = logCount("the arrange cursor stepped");
         clickButton(tmv::ARR_BTN_RIGHT);
         const double step_on = beatAfter(logWith("the arrange cursor stepped"), "stepped to beat ");
         check(logCount("the arrange cursor stepped") == steps_before + 1 && step_on > 0.5,
               "\">\" stepped the ARRANGE cursor one grid step on (beat %.2f)", step_on);
         clickButton(tmv::ARR_BTN_LEFT);
         const double step_back = beatAfter(logWith("the arrange cursor stepped"), "stepped to beat ");
         check(step_back >= 0.0 && step_back < step_on - 0.5, "\"<\" brought the cursor back a step (beat %.2f)",
               step_back);

         clickButton(tmv::ARR_BTN_END);
         const tmv::PluginState at_end = savedState(p);
         double                 last   = 0.0;
         for (const tmv::Clip &c : at_end.arrangement.clips)
            last = std::max(last, c.start_beat + std::max(0.0, c.length_beats));
         const double end_beat = beatAfter(logWith("went to the end of the material"), "(beat ");
         check(end_beat > 0.0 && std::fabs(end_beat - last) < 0.02,
               "\">>\" put the cursor behind the last item (beat %.2f, last clip ends %.2f)", end_beat, last);

         // the ▶ of this row: the arrangement sounds, and the same press ends it. Whatever a
         // previous test left running is stopped by the first press here, which is itself the
         // behaviour under test.
         double playing_now = 0.0;
         auto   readPlaying = [&]() {
            if (g_params)
               g_params->get_value(p, kParamPreviewPlay, &playing_now);
            return playing_now;
         };
         if (readPlaying() > 0.5)
            clickButton(tmv::ARR_BTN_PLAY);
         check(readPlaying() < 0.5, "the ▶ standing in the ARRANGE header stops what is running");
         clickButton(tmv::ARR_BTN_PLAY);
         check(readPlaying() > 0.5, "and starts the arrangement when nothing runs");
         clickButton(tmv::ARR_BTN_PLAY);
         check(readPlaying() < 0.5, "and the same press stops it again");

         // ... and home again: the checks that follow aim at the arrange area with the view at
         // its beginning, which is what "<<" is for.
         clickButton(tmv::ARR_BTN_START);
         const tmv::PluginState gone_home = savedState(p);
         check(gone_home.arrangement.view_beat == 0.0, "\"<<\" leaves the view at the beginning again (beat %.2f)",
               gone_home.arrangement.view_beat);
      }
   }

   // ------------------------------------------------------------------ the new
   // mouse driven commands: the rectangle selection with its group move, the HOST
   // SYNC switch, typing a tempo, the note map table and the two ways in (drag /
   // clipboard). All of them are reached with clicks only: a DAW keeps the
   // keyboard focus, so the shortcuts alone would not prove they are usable.
   {
      const tmv::PluginState sf = savedState(p);
      const double           lw = double(pw) / sc;
      const double           lh = double(ph) / sc;
      const tmv::Rect        bar{0.0f, 0.0f, float(lw), tmv::kToolbarH};
      const tmv::Rect        arr = arrangePaneOnWindow(sf, lw, lh);
      const tmv::Rect        tree{0.0f, float(tmv::kToolbarH), float(sf.tree_width),
                                  float(arr.y - tmv::kToolbarH - tmv::kGAP)};

      auto clickOnce = [&](const tmv::Rect &r) {
         const int cx = int((r.x + r.w * 0.5) * sc);
         const int cy = int((r.y + r.h * 0.5) * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 70);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };

      // ---- a second clip, so the selection has something to catch ------------
      const size_t clips_before_two = savedState(p).arrangement.clips.size();
      if (!opt.drop_file.empty() && simulatedDrop(win, opt.drop_file, int(pw * 0.62), int(ph - 40)))
         pumpFor(pc, 300);
      const tmv::PluginState two = savedState(p);
      check(two.arrangement.clips.size() == clips_before_two + 1,
            "a second clip was placed for the rectangle test (%zu -> %zu)", clips_before_two,
            two.arrangement.clips.size());

      // ---- the rubber band: from the left edge of the body to the right one,
      // top to bottom, so every lane and every clip is crossed
      const double body_top = double(arr.y) + double(tmv::kHeaderH) + double(tmv::kRulerH);
      const double body_bot = double(tmv::arrangeBodyRect(arr).bottom()); // the bar and the hint stay out
      dragPointer(win, int((arr.x + 2.0) * sc), int((body_top + 2.0) * sc),
                  int((lw - 4.0) * sc), int((body_bot - 2.0) * sc));
      pumpFor(pc, 350);

      // "mute" only touches the selected clips, so the mute count is the proof of
      // what the band had caught: with two clips placed, both have to be muted.
      clickOnce(tmv::arrangeButtonRect(arr, tmv::ARR_BTN_MUTE)); // "mute"
      const tmv::PluginState muted_after_band = savedState(p);
      int                    n_muted = 0, n_clips = 0;
      for (const tmv::Clip &c : muted_after_band.arrangement.clips) {
         ++n_clips;
         if (c.muted)
            ++n_muted;
      }
      check(n_clips >= 2 && n_muted == n_clips,
            "the rectangle selected every clip in the arrange area (%d of %d muted by one click)", n_muted,
            n_clips);

      // and the group moves together: dragging one of the selected clips shifts
      // them all by the same amount, gaps included
      std::vector<std::pair<uint64_t, double>> before;
      for (const tmv::Clip &c : muted_after_band.arrangement.clips)
         before.push_back({c.id, c.start_beat});
      // the first clip of the selection that can be grabbed: the arrange view can be
      // scrolled or zoomed, and then a clip hangs over the edge of the pane. Only the
      // point the drag starts from has to lie on the clip and inside the body.
      const double grab_top = double(arr.y) + double(tmv::kHeaderH) + double(tmv::kRulerH);
      const double grab_bot = double(tmv::arrangeBodyRect(arr).bottom());
      double       grab_x   = 0.0;
      double       grab_y   = 0.0;
      bool         grabbable = false;
      for (size_t i = 0; i < before.size() && !grabbable; ++i) {
         const ClipRect r = clipRectOnWindow(muted_after_band, lw, lh, before[i].first);
         const double   x0 = std::max(r.x, double(arr.x) + 4.0);
         const double   x1 = std::min(r.x + r.w, lw - 4.0);
         const double   y0 = std::max(r.y, grab_top + 3.0);
         const double   y1 = std::min(r.y + r.h, grab_bot - 3.0);
         if (x1 - x0 < 8.0 || y1 - y0 < 8.0)
            continue;
         grab_x    = (x0 + x1) * 0.5;
         grab_y    = (y0 + y1) * 0.5;
         grabbable = true;
      }
      if (grabbable) {
         const int px0 = int(grab_x * sc);
         const int py0 = int(grab_y * sc);
         const int px1 = int((grab_x + 6.0 * muted_after_band.arrangement.px_per_beat) * sc);
         const int px2 = int((grab_x + 2.0 * muted_after_band.arrangement.px_per_beat) * sc);
         // One press, carried 6 beats to the right and walked back to 2 beats right of where it
         // started, `Shift` held so nothing snaps: the beats the pointer travelled are the beats
         // that are asked for. What this window used to do was add the gesture's delta to
         // wherever the clips stood by now - once for every pointer message - so the group ran
         // ahead of the hand, and pulling the hand back to the left kept dragging the clips
         // further right (0.16.5).
         postClick(win, WM_MOUSEMOVE, px0, py0, MK_SHIFT);
         postClick(win, WM_LBUTTONDOWN, px0, py0, MK_LBUTTON | MK_SHIFT);
         pumpFor(pc, 80);
         for (int i = 1; i <= 6; ++i) {
            postClick(win, WM_MOUSEMOVE, px0 + (px1 - px0) * i / 6, py0, MK_LBUTTON | MK_SHIFT);
            pumpFor(pc, 40);
         }
         for (int i = 1; i <= 4; ++i) {
            postClick(win, WM_MOUSEMOVE, px1 + (px2 - px1) * i / 4, py0, MK_LBUTTON | MK_SHIFT);
            pumpFor(pc, 40);
         }
         postClick(win, WM_LBUTTONUP, px2, py0, MK_SHIFT);
         pumpFor(pc, 400);

         const tmv::PluginState moved = savedState(p);
         double                 first_delta = 0.0;
         bool                   same_shift = true;
         bool                   any_moved  = false;
         for (size_t i = 0; i < before.size(); ++i) {
            const tmv::Clip *c = moved.arrangement.find(before[i].first);
            if (!c) {
               same_shift = false;
               break;
            }
            const double delta = c->start_beat - before[i].second;
            if (i == 0)
               first_delta = delta;
            else if (std::fabs(delta - first_delta) > 1e-6)
               same_shift = false;
            if (std::fabs(delta) > 1e-6)
               any_moved = true;
         }
         check(any_moved && std::fabs(first_delta - 2.0) < 0.35 && same_shift,
               "the whole selection rode with the pointer: 6 beats right, back to 2 - every clip "
               "moved by the same %.2f beats (%d clips)",
               first_delta, int(before.size()));
      } else {
         check(false, "a clip was reachable for the group move test (%zu clips)", before.size());
      }

      // the band worked, so the selection still exists: unmute through the same
      // button and check both clips came back
      clickOnce(tmv::arrangeButtonRect(arr, tmv::ARR_BTN_MUTE)); // "mute" again
      int back = 0;
      for (const tmv::Clip &c : savedState(p).arrangement.clips)
         if (!c.muted)
            ++back;
      check(back == n_clips, "the band selection survived the drag: every clip audible again (%d of %d)",
            back, n_clips);
   }

   // ------------------------------------------------------------------ the cut
   // Splitting a clip at the cursor, and stretching its left edge so that the
   // source loops under it. Both are reached by click / drag only, which is what a
   // DAW that keeps the keyboard focus makes necessary.
   {
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };

      // The clips of the earlier tests may have been dragged far to the right, so
      // this test starts from a clip of its own, placed at a known beat, and pulls
      // the arrange zoom out until a whole clip is on screen. A zoom step is small
      // now, so the number of presses is not fixed: the first three are the ones this
      // test has always made (they set the scale the later tests expect), and after
      // that it keeps going only as long as there is nothing to grab.
      simulatedDrop(win, opt.drop_file, int(pw * 0.22), int(ph - 40));
      pumpFor(pc, 320);
      for (int i = 0; i < 10; ++i) {
         PostMessageW(win, WM_KEYDOWN, VK_OEM_MINUS, 0);
         pumpFor(pc, 60);
         PostMessageW(win, WM_KEYUP, VK_OEM_MINUS, 0);
         pumpFor(pc, 120);
         if (i < 2)
            continue;
         bool room = false;
         for (const tmv::Clip &c : savedState(p).arrangement.clips)
            if (clipRectOnWindow(savedState(p), double(pw) / sc, double(ph) / sc, c.id).ok)
               room = true;
         if (room)
            break;
      }
      const tmv::PluginState s0 = savedState(p);
      const double           lw = double(pw) / sc;
      const double           lh = double(ph) / sc;
      const tmv::Rect        arr = arrangePaneOnWindow(s0, lw, lh);

      // the widest reachable clip: it has room for its own left handle
      uint64_t clip_id = 0;
      ClipRect best;
      for (const tmv::Clip &c : s0.arrangement.clips) {
         const ClipRect rcr = clipRectOnWindow(s0, lw, lh, c.id);
         if (rcr.ok && (!best.ok || rcr.w > best.w)) {
            best    = rcr;
            clip_id = c.id;
         }
      }
      const tmv::Clip *chosen = clip_id ? s0.arrangement.find(clip_id) : nullptr;
      check(chosen != nullptr, "a clip is reachable in the arrange area for the shape commands");
      if (chosen) {
         // the real length of that clip: 0 in the state means "as long as its file"
         double src_len = 0.0;
         {
            tmv::MidiData mm;
            if (tmv::parseMidiFile(chosen->path, mm))
               src_len = mm.musicalLengthBeats();
         }
         const double full         = chosen->playLen(src_len);
         const double before_start = chosen->start_beat;
         check(src_len > 4.0, "the clip's file is %.2f beats long, long enough to split", src_len);

         // a plain click selects exactly that one clip (the selection itself is not
         // part of the saved state, so the click is verified through the log)
         clickAt(best.x + best.w * 0.5, best.y + best.h * 0.5);
         const tmv::PluginState s1 = savedState(p);
         const tmv::Clip       *one = s1.arrangement.find(clip_id);
         check(one && logHas("pressed clip"), "a click landed on that clip (%s)",
               logWith("pressed").c_str());

         // the cursor into the middle of it, then the cut button
         const double cut_beat = before_start + full * 0.5;
         clickAt((cut_beat - s1.arrangement.view_beat) * s1.arrangement.px_per_beat,
                 double(arr.y) + double(tmv::kHeaderH) + double(tmv::kRulerH) * 0.5);
         clickRect(tmv::arrangeButtonRect(arr, tmv::ARR_BTN_CUT));

         const tmv::PluginState s2 = savedState(p);
         check(s2.arrangement.clips.size() == s1.arrangement.clips.size() + 1,
               "the \"cut\" button split the clip at the cursor (%zu -> %zu)", s1.arrangement.clips.size(),
               s2.arrangement.clips.size());

         // both halves together are still the same window of the source
         const tmv::Clip *left  = s2.arrangement.find(clip_id);
         uint64_t         right_id = 0;
         if (left) {
            for (const tmv::Clip &c : s2.arrangement.clips)
               if (c.id != clip_id && std::fabs(c.start_beat - (left->start_beat + left->length_beats)) < 0.05
                   && c.src_offset_beats > left->src_offset_beats)
                  right_id = c.id;
         }
         const tmv::Clip *right = right_id ? s2.arrangement.find(right_id) : nullptr;
         check(left && right, "the cut left its left half and a new right half");
         if (left && right) {
            check(std::fabs(left->length_beats + right->length_beats - full) < 0.05,
                  "the two halves add up to the original %.2f beats (%.2f + %.2f)", full, left->length_beats,
                  right->length_beats);
            check(std::fabs(right->src_offset_beats - (left->src_offset_beats + left->length_beats)) < 0.05,
                  "the right half carries on with the source where the left one stops (offset %.2f)",
                  right->src_offset_beats);
         }

         // ---- another clip's left handle: 4 beats left, the source loops under it
         uint64_t edge_id = 0;
         ClipRect er;
         for (const tmv::Clip &c : s2.arrangement.clips) {
            if (c.id == clip_id || c.start_beat < 4.0)
               continue;
            const ClipRect lcr = clipRectOnWindow(s2, lw, lh, c.id);
            if (lcr.ok && lcr.w > 30.0 && (!er.ok || lcr.w > er.w)) {
               er      = lcr;
               edge_id = c.id;
            }
         }
         const tmv::Clip *edge_before = edge_id ? s2.arrangement.find(edge_id) : nullptr;
         check(edge_before != nullptr, "a clip starting at beat 4 or later is reachable for the left handle");
         if (edge_before) {
            double edge_src = 0.0;
            {
               tmv::MidiData mm;
               if (tmv::parseMidiFile(edge_before->path, mm))
                  edge_src = mm.musicalLengthBeats();
            }
            const double start0 = edge_before->start_beat;
            const double len0   = edge_before->playLen(edge_src > 0.0 ? edge_src : 8.0);
            const double end0   = start0 + len0;
            const double off0   = edge_before->src_offset_beats;

            const int ehy = int((er.y + er.h * 0.5) * sc);
            const int x0 = int((er.x + 2.0) * sc);
            const int x1 = int((er.x + 2.0 - 4.0 * s2.arrangement.px_per_beat) * sc);
            // `Shift` so nothing snaps: the handle is asked for exactly the pixels the pointer
            // travelled. How far that is in beats is read back from the clip itself - the pane's
            // own zoom can differ a little from the state the rectangle was measured from, and
            // what this test is about is the *shape* of the gesture: the right end stays, the
            // source slides with the left end, the clip grows.
            dragPointer(win, x0, ehy, x1, ehy, 12, MK_SHIFT);
            pumpFor(pc, 420);

            const tmv::PluginState s3    = savedState(p);
            const tmv::Clip       *grown = s3.arrangement.find(edge_id);
            const double          slid = grown ? (start0 - grown->start_beat) : 0.0;
            check(grown && slid > 1.0 && slid < 8.0,
                  "dragging the left handle moved that end %.2f beats left (%.2f -> %.2f)", slid, start0,
                  grown ? grown->start_beat : 0.0);
            check(grown && std::fabs(grown->start_beat + grown->length_beats - end0) < 0.05,
                  "the right end stayed where it was (%.2f beats)", end0);
            check(grown && std::fabs(grown->src_offset_beats - (off0 - slid)) < 0.05,
                  "the source slid with it (offset %.2f -> %.2f, negative = the pattern loops)", off0,
                  grown ? grown->src_offset_beats : 0.0);
            check(grown && grown->length_beats > len0 + 1.0, "the clip became longer (%.2f -> %.2f)", len0,
                  grown ? grown->length_beats : 0.0);
         }
      }
   }

   // ------------------------------------------------------------------ the roll
   // The VIEWER piano roll edits the notes of one **arrange item**: select an item
   // there and press "edit" (or double-click it) and that item gets its own copy of
   // the notes, in memory. The library file on disk is never written to, the copy is
   // not carried by the project state, and another item of the same file keeps its
   // own, separate notes.

   // A clip wider than the pane cannot be grabbed blind, and the zoom step of a single
   // press got smaller: so this pulls the zoom out until the two items the section works
   // on (an arrange item, and a second one made from the very same file) are both on
   // screen. The zoom cannot run below its floor, hence the fixed number of presses.
   {
      const double           pw0 = double(pw) / sc, ph0 = double(ph) / sc;
      const tmv::PluginState pre = savedState(p);
      uint64_t               need_first = 0, need_sibling = 0;
      std::wstring           need_path;
      for (const tmv::Clip &c : pre.arrangement.clips) {
         if (!need_first) {
            need_first = c.id;
            need_path  = c.path;
         } else if (!need_sibling && c.path == need_path)
            need_sibling = c.id;
      }
      for (int i = 0; i < 14; ++i) {
         const tmv::PluginState now = savedState(p);
         const bool             fit_first = clipRectOnWindow(now, pw0, ph0, need_first).ok;
         const bool             fit_other = !need_sibling || clipRectOnWindow(now, pw0, ph0, need_sibling).ok;
         if (fit_first && fit_other)
            break;
         PostMessageW(win, WM_KEYDOWN, VK_OEM_MINUS, 0);
         pumpFor(pc, 60);
         PostMessageW(win, WM_KEYUP, VK_OEM_MINUS, 0);
         pumpFor(pc, 120);
      }
   }
   {
      const tmv::PluginState s0 = savedState(p);
      const double           lw = double(pw) / sc;
      const double           lh = double(ph) / sc;
      const tmv::Rect        view = viewerPaneOnWindow(s0, lw, lh);

      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };
      // the arrange item to edit, and the library file behind it
      uint64_t     clip_id = 0, other_id = 0;
      std::wstring shown;
      for (const tmv::Clip &c : s0.arrangement.clips) {
         if (!clip_id) {
            clip_id = c.id;
            shown   = c.path;
         } else if (!other_id && c.path == shown) {
            other_id = c.id; // a second item made from the very same file
         }
      }
      check(clip_id != 0, "there is an arrange item to edit (%zu items)", s0.arrangement.clips.size());

      tmv::MidiData file;
      const bool    readable = !shown.empty() && tmv::parseMidiFile(shown, file) && !file.notes.empty();
      check(readable, "the file behind that item can be read (%s, %d notes)", u8(shown).c_str(),
            int(file.notes.size()));
      const int       N      = int(file.notes.size());
      const std::string copied = "got its own notes: " + std::to_string(N);
      if (readable && clip_id) {
         const ClipRect cr0 = clipRectOnWindow(s0, lw, lh, clip_id);
         check(cr0.ok, "that item can be reached with the mouse (x %.0f, w %.0f)", cr0.x, cr0.w);

         // A click selects the item, "edit" then hands it its own copy of the
         // notes: the file stays as it is and no other item is involved.
         const int copied_before = logCount(copied.c_str());
         clickAt(double(cr0.x) + cr0.w * 0.5, double(cr0.y) + cr0.h * 0.5);
         clickRect(tmv::viewerEditRect(view)); // "edit"
         check(logCount(copied.c_str()) == copied_before + 1,
               "the item was given its own copy of the file's %d notes: %s", N,
               logWith("got its own notes").c_str());
         check(logHas("opened in the note editor"), "\"edit\" by click opened the note editor for that item");

         clickRect(tmv::viewerNoteAddRect(view)); // "+ note"
         check(logHas(("notes: " + std::to_string(N) + " -> " + std::to_string(N + 1)).c_str()),
               "\"+ note\" added one note inside that one item (%d -> %d): %s", N, N + 1,
               logWith(" and is never written").c_str());

          // ---- the grid the notes land on ---------------------------------
          // 0.15.0: the VIEWER header carries two buttons for the note editor. "snap" says
          // whether notes go on a grid at all, the division beside it says which one - bar,
          // halves, quarters, eighths, sixteenths, thirty-seconds, sixty-fourths. An arrow key
          // steps a note by exactly one grid place, so the step in the log is the proof of
          // what the buttons decided; and the two fields ride in the project, so a swing
          // pattern can be written free and kept that way.
          {
             auto gridStep = [&]() -> double {
                const std::string line = logWith("notes stepped by");
                double            st   = -1.0;
                int               cnt  = 0, keys = 0;
                if (std::sscanf(line.c_str(), "gui: %d notes stepped by %lf beats, %d keys", &cnt, &st, &keys) != 3)
                   return -1.0;
                return st;
             };
             auto pressRight = [&]() {
                PostMessageW(win, WM_KEYDOWN, VK_RIGHT, 0);
                pumpFor(pc, 150);
                PostMessageW(win, WM_KEYUP, VK_RIGHT, 0);
                pumpFor(pc, 300);
             };

             const tmv::PluginState g0 = savedState(p);
             check(g0.roll_snap_on && g0.roll_snap_div == tmv::kRollSnapDefault,
                   "the note editor starts snapping on the eighth grid (on %d, index %d)", g0.roll_snap_on ? 1 : 0,
                   g0.roll_snap_div);
             pressRight();
             const double eighth = gridStep();
             check(std::fabs(eighth - 0.5) < 1e-6, "one step is one eighth of a beat on that grid (%.4f)", eighth);

             clickRect(tmv::viewerSnapDivRect(view)); // the grid button: one place finer
             pumpFor(pc, 300);
             const tmv::PluginState g1 = savedState(p);
             check(g1.roll_snap_on && g1.roll_snap_div == tmv::kRollSnapDefault + 1,
                   "the grid button walked to the next place (index %d -> %d)", g0.roll_snap_div, g1.roll_snap_div);
             pressRight();
             const double sixteenth = gridStep();
             check(std::fabs(sixteenth - 0.25) < 1e-6, "and the step followed it (%.4f -> %.4f beats)", eighth,
                   sixteenth);

             clickRect(tmv::viewerSnapRect(view)); // "snap": the grid goes away
             pumpFor(pc, 300);
             check(!savedState(p).roll_snap_on, "the \"snap\" button puts the grid away");
             pressRight();
             const double free_step = gridStep();
             check(free_step >= 0.25, "with no grid a step is the division the roll happens to be zoomed at, not the "
                                      "place on the beat it just left (%.4f against %.4f)",
                   free_step, sixteenth);
             check(logHas("roll: the note grid is free"), "and the plug-in said the grid is off: %s",
                   logWith("roll: the note grid").c_str());

             clickRect(tmv::viewerSnapRect(view)); // ... and back on
             pumpFor(pc, 300);
             const tmv::PluginState g2 = savedState(p);
             check(g2.roll_snap_on && g2.roll_snap_div == g1.roll_snap_div,
                   "the same button brings the grid back (on %d, index %d)", g2.roll_snap_on ? 1 : 0, g2.roll_snap_div);
             pressRight();
             check(std::fabs(gridStep() - sixteenth) < 1e-9, "and the step is the grid again (%.4f)", gridStep());

             // The rest of the places, and the wrap at the fine end back to the bar - which
             // follows the time signature of the host, 4/4 in this harness.
             for (int i = 0; i < 2; ++i) {
                clickRect(tmv::viewerSnapDivRect(view));
                pumpFor(pc, 260);
             }
             pressRight();
             check(std::fabs(gridStep() - 0.0625) < 1e-9, "the grid walks on down to the sixty-fourth (%.4f beats)",
                   gridStep());
             clickRect(tmv::viewerSnapDivRect(view));
             pumpFor(pc, 260);
             const tmv::PluginState g3 = savedState(p);
             check(g3.roll_snap_div == 0, "and past the finest place it starts again at the bar (index %d)",
                   g3.roll_snap_div);
             pressRight();
             check(std::fabs(gridStep() - 4.0) < 1e-9,
                   "a step on the bar grid is a whole bar of this song (%.4f beats)", gridStep());
             for (int i = 0; i < 3; ++i) {
                clickRect(tmv::viewerSnapDivRect(view));
                pumpFor(pc, 260);
             }
             pressRight();
             check(std::fabs(gridStep() - 0.5) < 1e-9 && savedState(p).roll_snap_div == tmv::kRollSnapDefault,
                   "and the button walks back to the eighth the roll started on (%.4f beats)", gridStep());

             // ---- the right click of the roll's snap buttons (0.16.2) ----
             // Either of the two answers a right click with the whole list - "off" and every
             // place on the beat the note editor knows - so a division is landed on at once
             // instead of walked round. A press of a button is still the cycle it always was.
             {
                const tmv::Rect sn = tmv::viewerSnapRect(view);
                const double    mox = double(sn.x) + sn.w * 0.5;
                const double    moy = double(sn.y) + sn.h * 0.5;
                const auto      rightAt = [&](double rx, double ry) {
                   const int cx = int(rx * sc), cy = int(ry * sc);
                   postClick(win, WM_MOUSEMOVE, cx, cy, 0);
                   pumpFor(pc, 60);
                   postClick(win, WM_RBUTTONDOWN, cx, cy, MK_RBUTTON);
                   pumpFor(pc, 120);
                   postClick(win, WM_RBUTTONUP, cx, cy, 0);
                   pumpFor(pc, 260);
                };

                const int opened = logCount("the viewer snap menu opened");
                rightAt(mox, moy);
                check(logCount("the viewer snap menu opened") == opened + 1,
                      "a right click on the roll's \"snap\" opens its grid list: %s",
                      logWith("snap menu opened").c_str());
                const tmv::Rect win_rect{0.0f, 0.0f, float(lay_w), float(lay_h)};
                const tmv::Rect menu =
                    tmv::contextMenuRect(float(mox) + 3.0f, float(moy) + 3.0f, tmv::kViewSnapItemCount, win_rect);
                check(menu.h >= float(tmv::kViewSnapItemCount) * tmv::kMenuRowH,
                      "and that menu holds \"off\" and every one of the %d places on the beat (%.0fx%.0f)",
                      tmv::kRollSnapCount, double(menu.w), double(menu.h));
                const tmv::Rect fine  = tmv::contextMenuItemRect(menu, 5); // the "1/16" row
                const int       chose = logCount("the viewer snap menu chose");
                clickAt(double(fine.x) + fine.w * 0.5, double(fine.y) + fine.h * 0.5);
                check(logCount("the viewer snap menu chose") == chose + 1, "\"1/16\" is picked at once: %s",
                      logWith("snap menu chose").c_str());
                const tmv::PluginState gm = savedState(p);
                check(gm.roll_snap_on && gm.roll_snap_div == 4,
                      "and the roll's grid is the row that was picked (on %d, index %d)", gm.roll_snap_on ? 1 : 0,
                      gm.roll_snap_div);
                pressRight();
                check(std::fabs(gridStep() - 0.25) < 1e-9, "a step on that grid is a sixteenth (%.4f beats)",
                      gridStep());

                // "off" is the first row of the same menu
                rightAt(mox, moy);
                const tmv::Rect off = tmv::contextMenuItemRect(menu, 0);
                clickAt(double(off.x) + off.w * 0.5, double(off.y) + off.h * 0.5);
                check(!savedState(p).roll_snap_on, "and \"off\" in that menu puts the grid away");
                // the buttons themselves are untouched: one press walks the place finer and
                // switches the grid back on with it
                clickRect(tmv::viewerSnapDivRect(view));
                pumpFor(pc, 260);
                const tmv::PluginState gb = savedState(p);
                check(gb.roll_snap_on && gb.roll_snap_div == 5,
                      "pressing the division button still steps it on (on %d, index %d)", gb.roll_snap_on ? 1 : 0,
                      gb.roll_snap_div);
                for (int i = 0; i < tmv::kRollSnapCount; ++i) {
                   if (savedState(p).roll_snap_div == tmv::kRollSnapDefault)
                      break;
                   clickRect(tmv::viewerSnapDivRect(view));
                   pumpFor(pc, 240);
                }
                pressRight();
                check(std::fabs(gridStep() - 0.5) < 1e-9, "and the eighth grid stands again for what follows (%.4f)",
                      gridStep());
             }
          }

          // the added note is selected: an arrow key steps it
         PostMessageW(win, WM_KEYDOWN, VK_RIGHT, 0);
         pumpFor(pc, 140);
         PostMessageW(win, WM_KEYUP, VK_RIGHT, 0);
         pumpFor(pc, 300);
         check(logHas("notes stepped by"), "an arrow key moved the selected note");

         // the pitch it landed on is heard: stepping a note onto another drum has to
         // answer "does that sound right there" without starting a whole preview
         const int peek_before = logCount("notes: peek key");
         PostMessageW(win, WM_KEYDOWN, VK_UP, 0);
         pumpFor(pc, 140);
         PostMessageW(win, WM_KEYUP, VK_UP, 0);
         pumpFor(pc, 320);
         check(logCount("notes: peek key") > peek_before,
               "stepping that note up a semitone heard the key it arrived at: %s",
               logWith("notes: peek key").c_str());
         check(logHas("notes stepped by"), "the step to the new key was reported as well");

         // ---- taking a note edit back ---------------------------------
         // Every step the grid tests above made was a gesture of its own, so one press of
         // "undo" gives exactly one of them back - which is what makes trying a fill out
         // without fear possible. (The note selection starts over with it: what was selected
         // belongs to content that came and went.)
         {
            const tmv::Rect tbar{0.0f, 0.0f, float(lw), tmv::kToolbarH};
            clickRect(tmv::undoBtnRect(tbar));
            pumpFor(pc, 340);
            check(logHas("undo: notes stepped by key"), "one press of \"undo\" gave the last step back: %s",
                  logWith("undo: ").c_str());
            clickRect(tmv::redoBtnRect(tbar));
            pumpFor(pc, 340);
            check(logHas("redo: notes stepped by key"), "and \"redo\" took it away again: %s",
                  logWith("redo: ").c_str());
         }

         // the key names at the left of the roll: select that key, and hear it
         // (0.16.3: the VIEWER pane grew a bar strip between its header and the information
         // block, so every press meant for the roll is measured from the pane top plus that
         // strip - the offsets below carry kViewRulerH for exactly that reason)
         const int ons_before = pc.r ? pc.r->note_ons : 0;
         const double peak_before = pc.r ? pc.r->peak : 0.0;
         if (pc.r) {
            pc.r->note_ons = 0;
            pc.r->peak     = 0.0;
         }
         clickAt(double(view.x) + 30.0, double(view.y + tmv::kViewRulerH) + 110.0);
         pumpFor(pc, 500);
         const int    ons_after  = pc.r ? pc.r->note_ons : 0;
         const double peak_after = pc.r ? pc.r->peak : 0.0;
         check(logHas("roll key"), "clicking a key name selected that key and sounded it (last press: %s)",
               logWith("gui: pressed").c_str());
         check(ons_after > 0 || peak_after > 0.0001,
               "that click also sent the note out: %d note-ons, audio peak %.4f (before %d / %.4f)",
               ons_after, peak_after, ons_before, peak_before);

         // ... and holding the button while walking along the names hears every row
         // that is passed: one gesture to walk through the whole kit
         const int  scrub_before = logCount("scrubbed (sounded as");
         if (pc.r)
            pc.r->note_ons = 0;
         dragPointer(win, int((double(view.x) + 30.0) * sc), int((double(view.y + tmv::kViewRulerH) + 120.0) * sc),
                     int((double(view.x) + 30.0) * sc), int((double(view.y + tmv::kViewRulerH) + 210.0) * sc), 10);
         pumpFor(pc, 520);
         const int scrub_rows = logCount("scrubbed (sounded as") - scrub_before;
         check(scrub_rows >= 2,
               "dragging down the key names sounded every row passed (%d rows, %d note-ons since)",
               scrub_rows, pc.r ? pc.r->note_ons : 0);

         // ---- the row a pixel belongs to ------------------------------------
         // The painter draws one row per key, starting at the row's own top edge, so the
         // boundary between two keys is the line those rows share. Rounding the row
         // instead of flooring it answered one key too low: holding the middle of C2's
         // row heard B1, the highlight and the row selection were a row off, and a note
         // dragged by hand skipped a semitone the moment the pointer crossed the middle
         // of its own row. Every one of those asks the same question, so one number
         // decides all of them - and the roll reports it in the log ("roll row: ...").
         struct RollRow {
            double px = 0.0, py = 0.0, row_h = 0.0, top = 0.0, scroll = 0.0;
            double left = 0.0, ppb = 0.0, first = 0.0, wfrom = 0.0, wto = 0.0;
            int    key = -1, lo = 0, hi = 0;
         };
         auto readRow = [](const std::string &line, RollRow &g) {
            return std::sscanf(line.c_str(),
                               "roll row: the press at %lf,%lf stands on key %d (rows %lf px tall from y %lf, "
                               "keys %d..%d, scrolled %lf px, roll x %lf, %lf px per beat, first beat %lf, "
                               "window %lf .. %lf beats)",
                               &g.px, &g.py, &g.key, &g.row_h, &g.top, &g.lo, &g.hi, &g.scroll, &g.left, &g.ppb,
                               &g.first, &g.wfrom, &g.wto) == 13;
         };
         RollRow g;
         clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0);
         const bool geo_ok = readRow(logWith("roll row:"), g);
         check(geo_ok && g.row_h > 1.0,
               "a press on the key names reports the row geometry it used (%.2f px rows, keys %d..%d, top %.2f)",
               geo_ok ? g.row_h : 0.0, geo_ok ? g.lo : 0, geo_ok ? g.hi : 0, geo_ok ? g.top : 0.0);

         // The bar strip of the VIEWER took twenty points from the roll (0.16.3), and on a
         // short window the fitted rows come down to two pixels - too thin for a press to aim
         // at one row on purpose. Zooming the rows is the tool a user reaches for in exactly
         // that situation, so the row tests ask for it first and then work from the geometry
         // the roll reported - no assumption about how tall the pane happens to be.
         if (geo_ok) {
            for (int i = 0; i < 16 && g.row_h < 9.0; ++i) {
               wheelAt(win, int((double(view.x) + double(view.w) * 0.55) * sc),
                       int((double(view.y + tmv::kViewRulerH) + 130.0) * sc), 2, true, true);
               pumpFor(pc, 240);
               clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0);
               RollRow taller;
               if (readRow(logWith("roll row:"), taller))
                  g = taller;
            }
            check(g.row_h >= 6.0, "the rows were zoomed until a press can aim at one of them (%.2f px)",
                  g.row_h);
         }

         int rows_right = 0;
         if (geo_ok) {
            for (int step = 0; step < 3; ++step) {
               // the exact middle of one key's row, out of the numbers the painter uses
               const int    want = std::max(g.lo, std::min(g.hi, g.key + step - 1));
               const double y    = g.top - g.scroll + double(g.hi - want) * g.row_h + g.row_h * 0.5;
               clickAt(double(view.x) + 24.0, y);
               RollRow got;
               const bool again = readRow(logWith("roll row:"), got);
               if (again && got.key == want)
                  ++rows_right;
               check(again && got.key == want,
                     "the middle of the row of key %d (press at y %.2f) is heard as that key, not its neighbour "
                     "(heard %d)",
                     want, y, again ? got.key : -999);
            }
            check(rows_right == 3, "the middle, the top edge and the row below that all answer their own key (%d of 3)",
                  rows_right);
         }

         // The same for a note grabbed by hand: three row heights down is three semitones
         // down. The grabbed note and the key it lands on both come from the log, so the
         // check does not have to know which note the press happened to catch.
         bool note_row_right = false;
         int  tried = 0, got_grab_any = 0, got_land_any = 0;
         int  last_grab_key = -999, last_landed = -999, last_dkey = 0;
         if (geo_ok && readable) {
            // the hand edits need rows a pointer can land on: after the zoom tests of the
            // other checks the rows can be a couple of pixels tall, and then a press
            // between two rows catches nothing at all
            for (int i = 0; i < 12 && (g.row_h < 9.0 || g.ppb < 40.0); ++i) {
               wheelAt(win, int((double(view.x) + double(view.w) * 0.55) * sc), int((double(view.y + tmv::kViewRulerH) + 130.0) * sc), 2,
                       true, true); // Ctrl + Shift + wheel = the key rows
               wheelAt(win, int((double(view.x) + double(view.w) * 0.55) * sc), int((double(view.y + tmv::kViewRulerH) + 130.0) * sc), 2,
                       true, false); // Ctrl + wheel = the beats
               pumpFor(pc, 240);
               clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0); // that press reports its geometry
               RollRow taller;
               if (readRow(logWith("roll row:"), taller))
                  g = taller;
            }
            check(g.row_h >= 6.0 && g.ppb >= 30.0,
                  "the roll was zoomed until a note has a body to grab (%.2f px rows, %.2f px per beat)", g.row_h,
                  g.ppb);
         }
         if (geo_ok && readable) {
            // Every key of the pattern has to be on screen for a press to reach one of
            // them: at the tall rows of the previous check only the top of the kit's key
            // range is visible, and the notes of a drum pattern sit at its bottom. "fit"
            // puts the whole range in the roll, which is also what a user does to see a
            // pattern at a glance - and it does that at any height of the window. The bar
            // strip of the VIEWER took another twenty points from the roll (0.16.3), so on
            // a short window the rows of a 43 key pattern come down to two pixels: what
            // "fit" promises is the range, not the height.
            clickRect(tmv::viewerFitRect(view));
            pumpFor(pc, 280);
            clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0); // that press reports its geometry
            pumpFor(pc, 220);
            RollRow whole;
            if (readRow(logWith("roll row:"), whole))
               g = whole;
            int file_lo = 128, file_hi = 0;
            for (const tmv::Note &n : file.notes) {
               if (n.key < file_lo)
                  file_lo = n.key;
               if (n.key > file_hi)
                  file_hi = n.key;
            }
            check(g.row_h > 1.0 && g.lo <= std::max(0, file_lo - 1) && g.hi >= std::min(127, file_hi + 1),
                  "the whole key range of the pattern is in the roll (%.2f px rows, keys %d..%d shown, the "
                  "file plays %d..%d)",
                  g.row_h, g.lo, g.hi, file_lo, file_hi);

            // The hand edits below need rows a pointer can land on, so the roll is set up the
            // way a user sets it up: zoom the rows in, scroll down to the keys the pattern
            // actually plays, then zoom the beats in.
            const int rx = int((double(view.x) + double(view.w) * 0.55) * sc);
            const int ry = int((double(view.y + tmv::kViewRulerH) + 150.0) * sc);
            for (int i = 0; i < 16 && g.row_h < 9.0; ++i) {
               wheelAt(win, rx, ry, 2, true, true); // Ctrl + Shift + wheel = the key rows
               pumpFor(pc, 240);
               clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0);
               RollRow taller;
               if (readRow(logWith("roll row:"), taller))
                  g = taller;
            }
            for (int i = 0; i < 24; ++i) {
               const double was = savedState(p).viewer_scroll;
               wheelAt(win, rx, ry, 6, false); // the plain wheel pans the rows down the kit
               pumpFor(pc, 180);
               clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0);
               RollRow down;
               if (readRow(logWith("roll row:"), down))
                  g = down;
               if (savedState(p).viewer_scroll <= was + 0.01)
                  break; // the bottom of the view: its lowest keys stand at the top now
            }
            check(g.row_h >= 6.0 && g.lo <= file_lo && g.hi >= file_lo + 3,
                  "the roll was zoomed and scrolled onto the keys the pattern plays (%.2f px rows, keys "
                  "%d..%d of a %d..%d file)",
                  g.row_h, g.lo, g.hi, file_lo, file_hi);

            // "fit" fitted the beats as well, and then a note is a handful of pixels wide -
            // too narrow to grab in the middle. Zoom the beats in, but no further than that:
            // a roll that shows two beats of a long pattern leaves every note outside it.
            for (int i = 0; i < 24 && g.ppb < 135.0; ++i) {
               wheelAt(win, rx, ry, 1, true); // Ctrl + wheel = the beats
               pumpFor(pc, 200);
               clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0);
               RollRow wider;
               if (readRow(logWith("roll row:"), wider))
                  g = wider;
            }
            check(g.ppb >= 120.0, "the beats are zoomed in enough for a note to have a middle (%.1f px/beat)",
                  g.ppb);

            // The rows were scrolled to the keys the pattern plays, and the beats are wherever
            // the last anchor left them. `Shift` + wheel walks the beat window sideways (the
            // roll's own panning), so carry it until a hit of this item sits inside it: the
            // press below needs a note it can reach.
            const double div_for_scan = file.division > 0 ? double(file.division) : 9600.0;
            auto         noteInView   = [&](const RollRow &r) {
               for (const tmv::Note &n : file.notes) {
                  const double t    = n.tick / div_for_scan;
                  const double x    = r.left + (t + std::max(0.0, n.dur) / div_for_scan * 0.5 - r.first) * r.ppb;
                  const double wide = (std::max(0.0, n.dur) / div_for_scan) * r.ppb;
                  if (wide < 16.0)
                     continue;
                  if (x < double(view.x) + 80.0 || x > double(view.right()) - 50.0)
                     continue;
                  const float  vh = std::max(1.0f, float(r.row_h) - (r.row_h > 5.0f ? 2.0f : 0.0f));
                  const double y  = r.top - r.scroll + double(r.hi - n.key) * r.row_h + 1.0 + double(vh) * 0.5;
                  // the same band the drag below insists on: the note's own row and the three
                  // under it, all of them clear of the bar at the bottom of the roll
                  if (y < r.top + 8.0 || y + 3.0 * r.row_h > double(view.bottom()) - 44.0)
                     continue;
                  if (n.key - 3 < r.lo || n.key > r.hi)
                     continue;
                  return true;
               }
               return false;
            };
            // The roll has two bars of its own: the rows it shows and the beats it shows. One
            // hit is picked out of the pattern - the first with a body to grab and three rows
            // of room under it - and the two bars are walked until that hit stands in the
            // middle of the band, clear of the horizontal bar at the bottom of the roll.
            const double probe_y  = double(view.y + tmv::kViewRulerH) + 110.0;
            const double band_top = double(g.top) + 8.0;
            const double band_bot = double(view.bottom()) - 44.0;
            const double band_mid = 0.5 * (band_top + band_bot - 3.0 * double(g.row_h));
            const auto   beatOf   = [&](const tmv::Note &n) { return n.tick / div_for_scan; };
            const auto   rowOf    = [&](const tmv::Note &n, const RollRow &r) {
               const float vh = std::max(1.0f, float(r.row_h) - (r.row_h > 5.0f ? 2.0f : 0.0f));
               return r.top - r.scroll + double(r.hi - n.key) * r.row_h + 1.0 + double(vh) * 0.5;
            };
            int    cand      = -1;
            double cand_near = 1e30;
            // The hit to carry: a note with a body wide enough to grab in the middle, three
            // keys of room under it, and the beat nearest to what the roll already shows.
            for (size_t i = 0; i < file.notes.size(); ++i) {
               const tmv::Note &n = file.notes[i];
               if ((std::max(0.0, n.dur) / div_for_scan) * g.ppb < 16.0)
                  continue; // the middle of a narrow note sits on its end handle
               if (n.key - 3 < g.lo || n.key > g.hi)
                  continue; // three keys down would leave the range the roll shows
               const double how_near = std::fabs(beatOf(n) - 0.5 * (g.wfrom + g.wto));
               if (how_near < cand_near) {
                  cand      = int(i);
                  cand_near = how_near;
               }
            }
            for (int round = 0; round < 16 && cand >= 0 && !noteInView(g); ++round) {
               const tmv::Note &n  = file.notes[size_t(cand)];
               const double     xb = g.left + (beatOf(n) + std::max(0.0, n.dur) / div_for_scan * 0.5
                                              - g.first) * g.ppb;
               if (xb < double(view.x) + 90.0 || xb > double(view.right()) - 60.0) {
                  // carry the beat window until that hit stands a third of the way in from
                  // the left edge - clear of the key names and of the roll's right end
                  const double len   = std::max(0.05, g.wto - g.wfrom);
                  const double per   = std::max(0.05, 0.1 * len); // what one notch carries
                  const double want  = beatOf(n) - 0.35 * len;
                  int          slide = int(std::lround((want - g.first) / per));
                  if (slide == 0)
                     slide = want > g.first ? 1 : -1;
                  slide = std::max(-8, std::min(8, slide));
                  wheelAt(win, rx, ry, slide, false, true); // Shift + wheel: the beats sideways
                  pumpFor(pc, 220);
               } else {
                  const double dy      = rowOf(n, g) - band_mid; // positive: the row sits too low
                  int          notches = int(std::lround(dy / (3.0 * g.row_h))); // three rows a notch
                  if (notches == 0)
                     notches = dy > 0.0 ? 1 : -1;
                  notches = std::max(-8, std::min(8, notches));
                  wheelAt(win, rx, ry, notches, false); // the plain wheel pans the rows
                  pumpFor(pc, 200);
               }
               clickAt(double(view.x) + 24.0, probe_y); // and read the roll back
               pumpFor(pc, 180);
               RollRow now;
               if (!readRow(logWith("roll row:"), now))
                  break;
               g = now;
            }
            check(noteInView(g), "the roll was carried onto one of the item's own hits (%.1f px/beat, "
                                 "first beat %.2f, keys %d..%d, rows %.0f px)",
                  g.ppb, g.first, g.lo, g.hi, g.row_h);
            const double div = file.division > 0 ? double(file.division) : 9600.0;
            // Where the roll stands right now, asked of the roll itself. A press on the key
            // names answers with the key under it and the row height it used ("roll row:
            // ..."), which is the only honest way to aim at a row: the view can have scrolled
            // or taken in another key range since the last paint, and a row worked out from
            // numbers of a moment ago lands one row too high or too low.
            auto         aimRow  = [&](int key, double &y_out) {
               clickAt(double(view.x) + 24.0, probe_y);
               pumpFor(pc, 200);
               RollRow now;
               if (!readRow(logWith("roll row:"), now))
                  return false;
               g = now;
               if (key < now.lo || key > now.hi)
                  return false; // outside the range the roll shows at all
               y_out = probe_y + double(now.key - key) * g.row_h;
               // inside the roll's own band, and clear of the bar it rides on
               return y_out > double(view.y + tmv::kViewRulerH) + 50.0
                      && y_out < double(view.bottom()) - 44.0;
            };
            int skip_wide = 0, skip_x = 0, skip_y = 0, skip_key = 0;
            // `band_top` / `band_bot` above say which part of the band a row may be pressed
            // in: the roll's own body, clear of the horizontal bar it rides on.
            for (const tmv::Note &n : file.notes) {
               const double t    = n.tick / div;
               const double x    = g.left + (t + std::max(0.0, n.dur) / div * 0.5 - g.first) * g.ppb;
               const double wide = (std::max(0.0, n.dur) / div) * g.ppb;
               if (wide < 16.0) {
                  ++skip_wide;
                  continue; // the middle of a narrow note sits on its end handle
               }
               if (x < double(view.x) + 80.0 || x > double(view.right()) - 50.0) {
                  ++skip_x;
                  continue;
               }
               const float  vh = std::max(1.0f, float(g.row_h) - (g.row_h > 5.0 ? 2.0f : 0.0f));
               const double y  = g.top - g.scroll + double(g.hi - n.key) * g.row_h + 1.0 + double(vh) * 0.5;
               const double y_to = y + 3.0 * g.row_h;
               if (y < band_top || y > band_bot || y_to > band_bot) {
                  ++skip_y;
                  continue; // the row, or the three below it, is not where a press can reach
               }
               if (n.key - 3 < g.lo) {
                  ++skip_key;
                  continue;
               }
               const double dy = y_to - y; // three rows down, as the roll shows them
               ++tried;
               dragPointer(win, int(x * sc), int(y * sc), int(x * sc), int((y + dy) * sc), 8);
               pumpFor(pc, 380);
               int grab_index = -999, grab_key = -999, landed = -999, dkey = 0;
               const bool got_grab =
                   std::sscanf(logWith("grabbed for the drag").c_str(),
                               "gui: note %d of key %d grabbed for the drag", &grab_index, &grab_key) == 2;
               const bool got_land =
                   std::sscanf(logWith("the dragged note landed on key").c_str(),
                               "gui: the dragged note landed on key %d (%d keys off the row it was grabbed on)",
                               &landed, &dkey) == 2;
               if (!got_grab || !got_land)
                  continue; // that press caught nothing: try the next note
               ++got_grab_any;
               if (got_land_any == 0) {
                  last_grab_key = grab_key;
                  last_landed   = landed;
                  last_dkey     = dkey;
               }
               ++got_land_any;
               check(grab_key == n.key && dkey == -3 && landed == n.key - 3,
                     "carrying the note of key %d three row heights down grabbed that very note and moved it exactly "
                     "three keys (caught %d, landed %d, %+d)",
                     n.key, grab_key, landed, dkey);

               // ... and the way back: the note now stands three rows lower, so grab it
               // there and carry it up again. A delta of zero (the pointer over the row it
               // came from) used to be thrown away as "nothing happened", which made it
               // impossible to get a note back onto its own row. Both rows are aimed at
               // through the roll once more: the note that was moved is only where the roll
               // says it is, and the view can have shifted along with it.
               int    back_grab = -999, back_landed = -999, back_dkey = 0;
               bool   got_back  = false;
               double press_x   = x, press_y = y_to, y_up = 0.0;
               if (aimRow(n.key - 3, press_y) && aimRow(n.key, y_up)) {
                  const int lands = logCount("the dragged note landed on key");
                  dragPointer(win, int(press_x * sc), int(press_y * sc), int(press_x * sc),
                              int((press_y + (y_up - press_y)) * sc), 8);
                  pumpFor(pc, 380);
                  if (logCount("the dragged note landed on key") != lands) {
                     int note_index = -999;
                     const bool parsed =
                         std::sscanf(logWith("the dragged note landed on key").c_str(),
                                     "gui: the dragged note landed on key %d (%d keys off the row it was "
                                     "grabbed on)",
                                     &back_landed, &back_dkey)
                             == 2
                         && std::sscanf(logWith("grabbed for the drag").c_str(),
                                        "gui: note %d of key %d grabbed for the drag", &note_index, &back_grab)
                                == 2;
                     got_back = parsed && back_grab == n.key - 3 && back_landed == n.key && back_dkey == 3;
                  }
               }
               check(got_back,
                     "and the same note can be carried back onto the row it came from (caught %d, landed %d, "
                     "%+d; the press at %.0f,%.0f over rows %.0f px, keys %d..%d, %.1f px/beat)",
                     back_grab, back_landed, back_dkey, press_x, press_y, g.row_h, g.lo, g.hi, g.ppb);
               note_row_right = true;
               break;
            }
            check(note_row_right,
                  "one note of that item could be grabbed in the middle of its own row (%d presses made, %d "
                  "caught, last grab %d landed %d %+d; %d of %zu notes too narrow, %d off the beat window, %d "
                  "off the rows, %d below the kit; rows %.2f px, %.2f px/beat, left %.0f, first beat %.2f, "
                  "top %.0f, scroll %.0f, keys %d..%d, pane y %.0f..%.0f, x %.0f..%.0f)",
                  tried, got_grab_any, last_grab_key, last_landed, last_dkey, skip_wide, file.notes.size(),
                  skip_x, skip_y, skip_key, g.row_h, g.ppb, g.left, g.first,
                  g.top, g.scroll, g.lo, g.hi, double(view.y), double(view.bottom()), double(view.x),
                  double(view.right()));
         }

         // ---- the two zoom axes, then back to the fitted roll ---------------
         const int rx = int((double(view.x) + double(view.w) * 0.55) * sc);
         const int ry = int((double(view.y + tmv::kViewRulerH) + 130.0) * sc);
         wheelAt(win, rx, ry, 3, true);          // Ctrl = the beat axis
         pumpFor(pc, 260);
         check(logHas("the roll zoomed to"), "Ctrl + wheel zooms the beats of the roll");
         wheelAt(win, rx, ry, 4, true, true);    // Ctrl+Shift = the key rows
         pumpFor(pc, 300);
         wheelAt(win, rx, ry, 3, false);         // the plain wheel pans the zoomed rows
         pumpFor(pc, 320);
         check(savedState(p).viewer_scroll > 0.0, "the wheel pans the roll (%.0f px)",
               savedState(p).viewer_scroll);
         wheelAt(win, rx, ry, -2, true, true);
         pumpFor(pc, 260);
         clickRect(tmv::viewerZoomInRect(view)); // the buttons do the same thing
         pumpFor(pc, 200);
         clickRect(tmv::viewerZoomOutRect(view));
         pumpFor(pc, 200);
         clickRect(tmv::viewerFitRect(view));    // ... and "fit" puts it all back
         pumpFor(pc, 260);

         // the vertical axis has buttons of its own as well ("↕-" / "↕+"): a host may
         // swallow Ctrl+Shift, and the wheel alone is needed for panning
         const int rows_before = logCount("the roll zoomed its key rows");
         clickRect(tmv::viewerKeyZoomInRect(view));
         pumpFor(pc, 240);
         clickRect(tmv::viewerKeyZoomOutRect(view));
         pumpFor(pc, 240);
         const int rows_zoomed = logCount("the roll zoomed its key rows") - rows_before;
         clickRect(tmv::viewerFitRect(view));
         pumpFor(pc, 260);
         check(rows_zoomed == 2, "the two row zoom buttons of the VIEWER header zoomed the key rows (%d zoom lines)",
               rows_zoomed);

         // ---- the rectangle selection, and deleting what it caught ----------
         dragPointer(win, int((double(view.x) + 60.0) * sc), int((double(view.y + tmv::kViewRulerH) + 100.0) * sc),
                     int((double(view.x) + double(view.w) - 30.0) * sc), int((double(view.y + tmv::kViewRulerH) + 190.0) * sc));
         pumpFor(pc, 420);
         clickRect(tmv::viewerNoteDelRect(view)); // "x note"
         check(logHas(("notes: " + std::to_string(N + 1) + " -> ").c_str()),
               "the rectangle caught notes and \"x note\" removed some of the item's %d: %s", N + 1,
               logWith("notes: ").c_str());
         check(logHas("notes removed from"), "the removal was logged for this clip only");

         // The picture while an item is being edited: the roll shows this item's
         // own notes (40 of them), the arrange item carries its "own notes" badge,
         // and the library tree behind is untouched.
         if (!opt.shot.empty()) {
            CaptureCtx ec;
            ec.hwnd = win;
            ec.file = shotWithSuffix(opt.shot, L"_edit");
            guardedCapture(ec);
            check(!ec.file.empty(), "the note editor on this item was captured to %s", u8(ec.file).c_str());

            // The way out of the edit wears its own colour of the scheme (0.16.2): the header
            // band it sits in is already reddish (`edit-head`), so the button that ends the
            // edit is a warm yellow instead - read off this capture, because "which of these
            // buttons gets me out" is a thing only the picture can answer.
            const uint32_t  slot    = tmv::standardTheme()[tmv::TH_DONE];
            const uint32_t  face    = rgbOfRgba(tmv::themeShiftLightness(slot, -0.55));
            const tmv::Rect eb      = tmv::viewerEditRect(view);
            long            painted = 0, room = 0;
            for (int y = int(eb.y * sc); y < int((eb.y + eb.h) * sc); ++y)
               for (int x = int(eb.x * sc); x < int((eb.x + eb.w) * sc); ++x) {
                  ++room;
                  if (ec.shot.pixelAt(x, y) == face)
                     ++painted;
               }
            if (liveFrameSurface(ec.shot) < 12000)
               std::printf("  note  the window handed back a frame that is not its own (%ld px of its surface "
                           "colours) - the colour of the \"done\" button is not judged this time\n",
                           liveFrameSurface(ec.shot));
            else
               check(room > 0 && painted * 2 >= room,
                     "the \"done\" button is filled with the scheme's `done` colour, darkened for its label "
                     "(%d of %d px are %06X; the slot itself is %06X)",
                     int(painted), int(room), face, slot);
         }

         clickRect(tmv::viewerEditRect(view)); // "done"
         check(logHas("the note editor closed"), "\"done\" by click closed the note editor");

         // The library file itself is untouched: the edit only ever lived in the
         // arrange item, which is what makes trying things out safe. The parse and
         // the read-out are kept apart on purpose: the order in which the arguments
         // of a call are evaluated is not sequenced.
         tmv::MidiData again;
         const bool    again_ok = tmv::parseMidiFile(shown, again);
         const int     again_n  = int(again.notes.size());
         check(again_ok && again_n == N,
               "the file on disk still holds its %d notes (%d read back) - nothing was written", N, again_n);

         // A second item of the same file was never involved: opening it gives a
         // fresh copy at the file's own count, so the notes are per item.
         if (other_id) {
            const tmv::PluginState s1 = savedState(p);
            const ClipRect         ocr = clipRectOnWindow(s1, lw, lh, other_id);
            const int              before = logCount(copied.c_str());
            if (ocr.ok) {
               const int pair_before = logCount(("notes: " + std::to_string(N) + " -> "
                                                + std::to_string(N + 1)).c_str());
               clickAt(double(ocr.x) + ocr.w * 0.5, double(ocr.y) + ocr.h * 0.5);
               clickRect(tmv::viewerEditRect(view)); // "edit"
               check(logCount(copied.c_str()) == before + 1,
                     "the other item of that file has its own notes: the file's %d, not %d", N, N + 1);
               clickRect(tmv::viewerNoteAddRect(view)); // and it starts from the file's count
               check(logCount(("notes: " + std::to_string(N) + " -> " + std::to_string(N + 1)).c_str())
                         == pair_before + 1,
                     "the other item still started from the file's %d notes, not from the first item's %d", N,
                     N + 1);
               clickRect(tmv::viewerEditRect(view)); // "done"
            } else {
               check(false, "the other item of that file was reachable for the separation test");
            }
         }

         // ---- the VIEWER follows the ARRANGE selection ----------------------
         // Selecting exactly one item in the arrange area moves the VIEWER to that
         // item: the roll shows the item's own note data (40 here, while the file
         // behind it holds 55) and only the window of the file that item plays.
         // Clicking a row of the library hands the display back to a file.
         {
            const std::string item_word = "the viewer shows arrange item " + std::to_string(clip_id);
            auto shownNotesOfItem = [&](uint64_t id) -> int {
               const std::string line = logWith(("the viewer shows arrange item " + std::to_string(id)).c_str());
               const size_t      at   = line.rfind("notes ");
               return at == std::string::npos ? -1 : std::atoi(line.c_str() + at + 6);
            };

            const int lib_before = logCount("the viewer shows the library file");
            const tmv::PluginState stv  = savedState(p);
            const std::wstring     root = opt.mididata.empty() ? findLibraryRoot(opt) : opt.mididata;
            tmv::TreeSnapshot      tree;
            std::wstring           terr;
            bool                   row_clicked = false;
            if (tmv::scanTree(root, tree, terr)) {
               tmv::applyExpanded(tree, stv.expanded);
               const std::vector<int> rows = tmv::flattenTree(tree, L"intro");
               const double rows_y = double(tmv::kToolbarH) + double(tmv::kHeaderH) + double(tmv::kTabH)
                                   + double(tmv::kFilterH) + 10.0;
               const int    first  = stv.tree_scroll > 0.0 ? int(stv.tree_scroll / double(tmv::kRowH)) : 0;
               size_t       pick   = rows.size();
               for (size_t i = size_t(first); i < rows.size(); ++i) {
                  const size_t node = size_t(rows[i]);
                  if (node < tree.nodes.size() && tree.nodes[node].isMidi()) {
                     pick = i;
                     break;
                  }
               }
               if (pick < rows.size()) {
                  const double y_logical = rows_y + double(pick) * double(tmv::kRowH) - stv.tree_scroll
                                         + double(tmv::kRowH) * 0.5;
                  clickAt(double(stv.tree_width) * 0.5, y_logical);
                  row_clicked = true;
               }
            }
            const int lib_after = logCount("the viewer shows the library file");
            check(row_clicked && (lib_after > lib_before || lib_before > 0),
                  "a click in the library shows a file in the VIEWER again (%d -> %d such lines)",
                  lib_before, lib_after);

            const int        shown_before = logCount(item_word.c_str());
            const tmv::PluginState stw    = savedState(p);
            const ClipRect         vcr    = clipRectOnWindow(stw, lw, lh, clip_id);
            if (vcr.ok) {
               clickAt(double(vcr.x) + vcr.w * 0.5, double(vcr.y) + vcr.h * 0.5);
               check(logCount(item_word.c_str()) == shown_before + 1,
                     "selecting that arrange item moves the VIEWER to it (%s)",
                     logWith("the viewer shows").c_str());
               const int own = shownNotesOfItem(clip_id);
               check(own > 0 && own != N,
                     "the VIEWER shows what that item plays: %d notes of its own while the file holds %d",
                     own, N);

               // "+ copy": what the VIEWER shows lands in the arrange area, as a
               // separate item that plays the very same window of the same file.
               const tmv::PluginState sb  = savedState(p);
               const tmv::Clip       *it  = sb.arrangement.find(clip_id);
               const std::wstring  its_path = it ? it->path : std::wstring();
               const double        its_len  = it ? it->length_beats : -1.0;
               const double        its_off  = it ? it->src_offset_beats : 0.0;
               const size_t        clips_before_copy = sb.arrangement.clips.size();
               // "+ copy" is one of the two placement buttons of the ARRANGE header now
               clickRect(tmv::arrangeCopyRect(arrangePaneOnWindow(sb, lw, lh)));
               const tmv::PluginState sa2 = savedState(p);
               check(sa2.arrangement.clips.size() == clips_before_copy + 1,
                     "\"+ copy\" put a copy of the shown item into the arrange area (%zu -> %zu)",
                     clips_before_copy, sa2.arrangement.clips.size());
               bool found_copy = false;
               for (const tmv::Clip &c : sa2.arrangement.clips) {
                  if (sb.arrangement.find(c.id))
                     continue; // that one was there before
                  if (c.path == its_path && std::fabs(c.length_beats - its_len) < 1e-6
                      && std::fabs(c.src_offset_beats - its_off) < 1e-6)
                     found_copy = true;
               }
               check(found_copy,
                     "the copy plays the same window of the same file as the item that was shown "
                     "(len %.2f, offset %.2f)",
                     its_len, its_off);

               if (!opt.shot.empty()) {
                  CaptureCtx fc;
                  fc.hwnd = win;
                  fc.file = shotWithSuffix(opt.shot, L"_follow");
                  guardedCapture(fc);
                  check(!fc.file.empty(), "the VIEWER following the selection was captured to %s",
                        u8(fc.file).c_str());
               }
            } else {
               check(false, "the item was reachable for the VIEWER follows the selection test");
            }
         }

         // ---- what the DAW receives: the merged file carries the item's notes ---
         // The same project written twice - once while the item still held its
         // edited notes, once after the project was reloaded - has to differ by
         // exactly that edit: EXPORT / DRAG / COPY is the only way out.
         const tmv::Rect tbar{0.0f, 0.0f, float(lw), tmv::kToolbarH};
         // The merged file leaves this window by COPY (0.16.3: the EXPORT button is gone) -
         // the same file, and the log says where it was written, so the harness can read it
         // back and count what is inside.
         auto mergedFileOfCopy = [&](const tmv::Rect &bar) -> std::wstring {
            const int before = logCount("gui: copied to the clipboard: ");
            clickRect(tmv::copyBtnRect(bar));
            pumpFor(pc, 700);
            if (logCount("gui: copied to the clipboard: ") != before + 1)
               return std::wstring();
            const std::string line  = logWith("gui: copied to the clipboard: ");
            const size_t      at    = line.find("gui: copied to the clipboard: ");
            if (at == std::string::npos)
               return std::wstring();
            return tmv::wideFromUtf8(line.substr(at + 30));
         };
         auto exportMergedCount = [&](uint64_t clip) -> int {
            const tmv::PluginState st   = savedState(p);
            const ClipRect         ecr  = clipRectOnWindow(st, lw, lh, clip);
            if (!ecr.ok)
               return -1;
            clickAt(double(ecr.x) + ecr.w * 0.5, double(ecr.y) + ecr.h * 0.5); // only this item
            const std::wstring file = mergedFileOfCopy(tbar);
            if (file.empty())
               return -1;
            tmv::MidiData merged;
            if (!tmv::parseMidiFile(file, merged))
               return -1;
            return int(merged.notes.size());
         };
         const int merged_edited = exportMergedCount(clip_id);

         // And an edit does not survive the project state: the notes live in memory.
         // A state round trip puts every item back at the notes of the library file.
         const std::vector<uint8_t> payload = saveStateToMemory(p);
         check(payload.size() > 16, "the project was saved after the note edits (%zu bytes)", payload.size());
         check(loadStateFromMemory(p, payload), "the same project was read back");
         {
            const tmv::PluginState s2 = savedState(p);
            const ClipRect         tcr = clipRectOnWindow(s2, lw, lh, clip_id);
            const int              before = logCount(copied.c_str());
            if (tcr.ok) {
               clickAt(double(tcr.x) + tcr.w * 0.5, double(tcr.y) + tcr.h * 0.5);
               clickRect(tmv::viewerEditRect(view)); // "edit"
               check(logCount(copied.c_str()) == before + 1,
                     "the state round trip dropped the in-memory edit: the item plays the file's %d notes again",
                     N);
               clickRect(tmv::viewerEditRect(view)); // "done"
            } else {
               check(false, "the item was reachable for the state round trip check");
            }
         }

         const int merged_plain = exportMergedCount(clip_id);
         check(merged_edited > 0 && merged_plain > merged_edited,
               "the merged file a DAW receives follows the item's in-memory notes: %d while edited, %d after "
               "the project was reloaded (the edit leaves the plug-in through EXPORT / DRAG / COPY only)",
               merged_edited, merged_plain);
      }
   }

   // ------------------------------------------------------------------ host
   // switch, typed tempo, note map table and the two doors a merged file can go
   // through (a drag that works, and the clipboard for a host that refuses one).
   {
      const tmv::PluginState sf = savedState(p);
      const double           lw = double(pw) / sc;
      const double           lh = double(ph) / sc;
      const tmv::Rect        bar{0.0f, 0.0f, float(lw), tmv::kToolbarH};
      const tmv::Rect        arr = arrangePaneOnWindow(sf, lw, lh);
      const tmv::Rect        tree{0.0f, float(tmv::kToolbarH), float(sf.tree_width),
                                  float(arr.y - tmv::kToolbarH - tmv::kGAP)};

      auto clickOnce = [&](const tmv::Rect &r) {
         const int cx = int((r.x + r.w * 0.5) * sc);
         const int cy = int((r.y + r.h * 0.5) * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 70);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };

      // ---- (a) HOST SYNC by click: the host sees the parameter move ---------
      double follow_on = -1.0;
      if (g_params)
         g_params->get_value(p, kParamFollowHost, &follow_on);
      clickOnce(tmv::hostSyncBtnRect(bar));
      double follow_off = -1.0;
      if (g_params)
         g_params->get_value(p, kParamFollowHost, &follow_off);
      check(follow_on > 0.5 && follow_off < 0.5,
            "clicking HOST SYNC moved the parameter the host can see as well (%g -> %g)", follow_on,
            follow_off);
      clickOnce(tmv::hostSyncBtnRect(bar));
      double follow_back = 0.0;
      if (g_params)
         g_params->get_value(p, kParamFollowHost, &follow_back);
      check(follow_back > 0.5, "HOST SYNC is on again after the second click (%g)", follow_back);

      // ---- (b) the tempo read-out takes typed numbers ----------------------
      double bpm_before = -1.0;
      if (g_params)
         g_params->get_value(p, kParamPreviewBpm, &bpm_before);
      clickOnce(tmv::tempoValueRect(bar)); // a click without moving: not a scrub
      check(logHas("tempo field open"), "clicking the tempo read-out opened it for direct entry");
      PostMessageW(win, WM_CHAR, WPARAM('1'), 0);
      PostMessageW(win, WM_CHAR, WPARAM('3'), 0);
      PostMessageW(win, WM_CHAR, WPARAM('7'), 0);
      pumpFor(pc, 220);
      PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
      pumpFor(pc, 260);
      double bpm_typed = -1.0;
      if (g_params)
         g_params->get_value(p, kParamPreviewBpm, &bpm_typed);
      check(std::fabs(bpm_typed - 137.0) < 0.01,
            "typing 1 3 7 and Enter pinned the preview tempo at %g bpm (it was %g)", bpm_typed, bpm_before);
      check(logHas("preview tempo 137.0 bpm fixed"), "the typed tempo went through the plug-in log");
      clickOnce(tmv::tempoAutoRect(bar)); // back to automatic for the tests that follow
      double bpm_auto = 1.0;
      if (g_params)
         g_params->get_value(p, kParamPreviewBpm, &bpm_auto);
      check(bpm_auto < 0.5, "the AUTO button gives the tempo back to the source / the host (%g)", bpm_auto);

      // ---- (c) the note map table lives in the left pane -------------------
      clickOnce(tmv::treeTabRect(tree, 1)); // NOTE MAP
      clickOnce(tmv::mapAddRect(tree));     // + rule, three times
      clickOnce(tmv::mapAddRect(tree));
      clickOnce(tmv::mapAddRect(tree));
      const tmv::PluginState map1 = savedState(p);
      check(map1.note_map.count() == 3, "three presses of \"+ rule\" built three rules (%d)",
            map1.note_map.count());
      bool distinct_src = map1.note_map.count() == 3;
      for (size_t a = 0; a < map1.note_map.rules.size() && distinct_src; ++a)
         for (size_t b = a + 1; b < map1.note_map.rules.size(); ++b)
            if (map1.note_map.rules[a].from == map1.note_map.rules[b].from)
               distinct_src = false;
      check(distinct_src, "the three rules work on three different source keys");

      if (map1.note_map.count() == 3) {
         const int span_added = map1.note_map.rules[0].to - map1.note_map.rules[0].from;
         clickOnce(tmv::mapRowPartRect(tree, 0, 3)); // the target + button, twice
         clickOnce(tmv::mapRowPartRect(tree, 0, 3));
         const tmv::PluginState map2 = savedState(p);
         const int              span = map2.note_map.rules[0].to - map2.note_map.rules[0].from;
         check(map2.note_map.count() == 3 && span == span_added + 2,
               "the + button re-pitches the target of one rule (span %d -> %d), the others untouched (%d)",
               span_added, span, map2.note_map.count());

         clickOnce(tmv::mapRowSwitchRect(tree, 0)); // the on / off box of row 0
         const tmv::PluginState map3 = savedState(p);
         check(!map3.note_map.rules[0].enabled && map3.note_map.rules[1].enabled
                   && map3.note_map.rules[2].enabled,
               "the on/off box switched one rule off, the other two stay on");
         clickOnce(tmv::mapRowSwitchRect(tree, 0)); // and on again
         check(savedState(p).note_map.rules[0].enabled, "the same click brings the rule back");

         // a key typed straight in: G5 is key 79
         clickOnce(tmv::mapRowKeyRect(tree, 1, 0)); // the source key of row 1
         PostMessageW(win, WM_CHAR, WPARAM('G'), 0);
         PostMessageW(win, WM_CHAR, WPARAM('5'), 0);
         pumpFor(pc, 220);
         PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
         pumpFor(pc, 260);
         const tmv::PluginState map4 = savedState(p);
         check(map4.note_map.rules[1].from == 79, "typing G5 into a rule moved its source key to %d",
               map4.note_map.rules[1].from);
         check(logHas("source key open for typing"), "clicking the key box opened it for direct entry");

         clickOnce(tmv::mapRowPartRect(tree, 2, 4)); // the x of row 2
         check(savedState(p).note_map.count() == 2, "the x of a row removed that rule only");

         // ---- a preset: a name typed in, the table saved, read back --------
         clickOnce(tmv::mapNameRect(tree));
         for (WCHAR ch : std::wstring(L"tmharness map"))
            PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
         pumpFor(pc, 220);
         PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
         pumpFor(pc, 240);
         check(savedState(p).map_preset == L"tmharness map",
               "the preset name field took the typed name (%hs)", u8(savedState(p).map_preset).c_str());

         clickOnce(tmv::mapSaveRect(tree));
         const std::wstring map_dir     = parentPathOf(opt.settings) + L"\\note_maps";
         const std::wstring preset_file = map_dir + L"\\tmharness map.tmmap";
         check(GetFileAttributesW(preset_file.c_str()) != INVALID_FILE_ATTRIBUTES,
               "\"save\" wrote the preset file: %hs", u8(preset_file).c_str());
         check(logHas("note map preset saved"), "the preset save went through the plug-in log");

         // Which row of the list a preset stands in: the names come back sorted, so the place
         // of one of them is looked up rather than guessed at - the folder does not hold only
         // the maps this run wrote.
         auto mapPresetRow = [](const std::wstring &dir, const std::wstring &named) {
            const std::vector<std::wstring> all = tmv::listNoteMapPresetsIn(dir);
            for (size_t i = 0; i < all.size(); ++i)
               if (all[i] == named)
                  return int(i);
            return -1;
         };

         // ---- the map that ships with the plug-in ---------------------------
         // Written into the preset folder when the plug-in started, and an ordinary preset
         // file from then on: the keys of a Toontrack library onto the General MIDI kit.
         {
            const int factory_row = mapPresetRow(map_dir, tmv::factoryNoteMapName(0));
            check(tmv::kFactoryNoteMapCount >= 1 && factory_row >= 0,
                  "the built-in map \"%hs\" stands in the preset list (row %d)",
                  u8(tmv::factoryNoteMapName(0)).c_str(), factory_row);
            tmv::NoteMap factory;
            std::wstring why;
            check(tmv::loadNoteMapPresetFrom(map_dir, tmv::factoryNoteMapName(0), factory, &why),
                  "the built-in map reads back (%hs)", u8(why).c_str());
            check(factory.count() == 103, "the built-in map carries %d key pair(s)", factory.count());
            check(factory.remap(60) != 60, "and the built-in map really moves the keys (C4 -> %d)",
                  factory.remap(60));
         }
         const int saved_row = mapPresetRow(map_dir, L"tmharness map");
         check(saved_row >= 0, "the saved map joined the preset list (row %d)", saved_row);

         clickOnce(tmv::mapClearRect(tree));
         check(savedState(p).note_map.empty(), "clear emptied the table before the preset was read back");
         clickOnce(tmv::mapPresetRect(tree, 0, saved_row)); // no rules left: the list sits one row higher
         const tmv::PluginState back = savedState(p);
         check(back.note_map.count() == 2 && back.map_preset == L"tmharness map",
               "clicking the preset row pulled the saved map back into the table (%d rules)",
               back.note_map.count());

         // ---- 0.16.1: the x of a preset row asks first. OK is the only answer that
         // removes the file; Cancel, a click outside the question and Esc all keep it.
         {
            const tmv::Rect ask_panel = tmv::confirmPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h)});
            const tmv::Rect ok_r      = tmv::confirmOkRect(ask_panel);
            const tmv::Rect cancel_r  = tmv::confirmCancelRect(ask_panel);

            clickOnce(tmv::mapPresetDelRect(tree, back.note_map.count(), saved_row));
            check(logHas("the window asks before the note map preset"),
                  "\"x\" of a preset row put the question up instead of removing the file");
            check(GetFileAttributesW(preset_file.c_str()) != INVALID_FILE_ATTRIBUTES,
                  "and nothing went away while the question stands");
            check(ok_r.x < cancel_r.x && ask_panel.w > ok_r.w + cancel_r.w,
                  "the question offers OK and Cancel, both inside its panel");

            clickOnce(cancel_r);
            check(GetFileAttributesW(preset_file.c_str()) != INVALID_FILE_ATTRIBUTES,
                  "\"Cancel\" kept the preset file");
            check(logHas("removing the note map preset \"tmharness map\" was cancelled"),
                  "and the log says the answer was Cancel");

            clickOnce(tmv::mapPresetDelRect(tree, back.note_map.count(), saved_row));
            clickOnce(tmv::Rect{0.0f, 0.0f, 4.0f, 4.0f}); // outside the panel: the same answer
            check(GetFileAttributesW(preset_file.c_str()) != INVALID_FILE_ATTRIBUTES,
                  "a click outside the question keeps the file as well");

            clickOnce(tmv::mapPresetDelRect(tree, back.note_map.count(), saved_row));
            PostMessageW(win, WM_KEYDOWN, VK_ESCAPE, 0);
            pumpFor(pc, 260);
            check(GetFileAttributesW(preset_file.c_str()) != INVALID_FILE_ATTRIBUTES,
                  "Esc keeps it too");

            clickOnce(tmv::mapPresetDelRect(tree, back.note_map.count(), saved_row));
            clickOnce(ok_r);
            check(GetFileAttributesW(preset_file.c_str()) == INVALID_FILE_ATTRIBUTES,
                  "\"OK\" is what removes the file");
         }
         check(savedState(p).note_map.count() == back.note_map.count(),
               "removing a preset leaves the table in use alone (%d rules still there)",
               savedState(p).note_map.count());
      }
      // ---- the note map column can be held by its own bar (0.15.2) ----------
      // The column of rules and presets was drawn with a bar that said "there is more below",
      // but nothing could grab it: only the wheel moved. A long table therefore had to be
      // walked with the wheel, which a DAW window makes awkward. The bar answers to a press
      // and to a drag now.
      {
         const int rules_before = int(savedState(p).note_map.count());
         for (int i = 0; i < 26; ++i)
            clickOnce(tmv::mapAddRect(tree));
         const tmv::PluginState many = savedState(p);
         check(int(many.note_map.count()) >= rules_before + 26,
               "the table was filled with %d rules to overflow the pane", many.note_map.count());

         const tmv::Rect track = tmv::mapBarTrackRect(tree);
         check(track.w > 3.0f && track.h > 40.0f, "the note map column keeps a bar at its right edge (%.0fx%.0f)",
               double(track.w), double(track.h));
         check(track.y >= tmv::mapRowsTop(tree) - 1.0f && track.bottom() <= tree.bottom(),
               "and the bar stands over the rows, not over the buttons above them (%.0f .. %.0f)",
               double(track.y), double(track.bottom()));

         // carry the thumb from the top of the track to its bottom: the whole column moves up
         dragPointer(win, int((track.x + track.w * 0.5) * sc), int((track.y + 4.0) * sc),
                     int((track.x + track.w * 0.5) * sc), int((track.bottom() - 4.0) * sc), 12);
         pumpFor(pc, 360);

         // The row places of the view now hold rules from further down the table. Pressing the
         // delete cross at six places near the top of the view therefore takes rules out of the
         // bottom of the table, while the first rows of the table stay where they are. Six
         // places six points apart are used because a row stands 21 points tall on a 24 point
         // pitch: the three point gap can hide at most one of every four, and every hit removes
         // one rule (the list slides up under the pointer, which does not change the phase) - so
         // four of the six land, and three is what is asked of them here. The preset rows under
         // the rules are a good deal further down the column, so none of these six places can be
         // a preset of its own - the map that ships with the plug-in included.
         const int  rules_had   = int(many.note_map.count());
         const int  first_from  = many.note_map.rules[0].from;
         const int  second_from = many.note_map.rules[1].from;
         const tmv::Rect cross  = tmv::mapRowPartRect(tree, 0, 4);
         for (int k = 0; k < 6; ++k)
            clickOnce(tmv::Rect{cross.x, tmv::mapRowsTop(tree) + float(6 * k + 1), cross.w, cross.h});
         const tmv::PluginState cut = savedState(p);
         check(!cut.note_map.rules.empty() && cut.note_map.count() <= rules_had - 3
                   && cut.note_map.rules[0].from == first_from
                   && cut.note_map.rules[1].from == second_from,
               "the bar carried the column down: the delete crosses at the top of the view took %d rule(s) out of "
               "%d, and the first two of the table (keys %d and %d) are still there",
               rules_had - int(cut.note_map.count()), rules_had, first_from, second_from);
      }

      clickOnce(tmv::mapClearRect(tree)); // leave the table empty for the tests below
      clickOnce(tmv::treeTabRect(tree, 0)); // back to the library tree

      // ---- the two header words say whose content ▶ takes (0.15.2) -----------
      // Nothing on screen told a person whether the play button was about to sound the
      // library file the VIEWER shows or the ARRANGE view. The word of the pane that owns the
      // button is lit in the scheme's `play subject` colour, and pressing either word hands
      // the button to that pane.
      {
         const tmv::Rect lib = tree;
         const tmv::Rect arrp = arrangePaneOnWindow(savedState(p), lw, lh);
         const tmv::Rect wl  = tmv::paneHeadRect(lib);
         const tmv::Rect wa  = tmv::paneHeadRect(arrp);
         check(lib.contains(wl.x + 2.0f, wl.y + 2.0f) && wl.right() < lib.right(),
               "the LIBRARY word is a place of its own inside its pane (%.0fx%.0f)", double(wl.w), double(wl.h));
         check(arrp.contains(wa.x + 2.0f, wa.y + 2.0f) && wa.right() < arrp.x + tmv::kArrHeadX0,
               "and so is the ARRANGE word, inside the room its header keeps free (%.0fx%.0f)", double(wa.w),
               double(wa.h));
         check(tmv::treeTabRect(lib, 0).y > wl.bottom(),
               "the tab strip sits below the word, so the word can be hit (%.0f below %.0f)",
               double(tmv::treeTabRect(lib, 0).y), double(wl.bottom()));

         clickOnce(wa);
         check(logHas("the play subject was set to the arrange view"),
               "clicking the ARRANGE word handed the play button to the arrangement");
         clickOnce(wl);
         check(logHas("the play subject was set to the library pane"),
               "and clicking the LIBRARY word takes it back to the library file");
      }

      // ---- (e) the settings pop-up: the two folders as text boxes ----------
      clickOnce(tmv::settingsBtnRect(bar));
      check(logHas("the settings pop-up opened"), "SETTINGS opens the pop-up");
      const tmv::Rect panel = tmv::settingsPanelRect(tmv::Rect{0.0f, 0.0f, float(lw), float(lh)});
      check(tmv::settingsFieldRect(panel, 0).w > 120.0f && tmv::settingsFieldRect(panel, 1).w > 120.0f
                && tmv::settingsFieldRect(panel, 2).w > 120.0f,
            "the paths are wide text boxes (%.0f, %.0f and %.0f px)", double(tmv::settingsFieldRect(panel, 0).w),
            double(tmv::settingsFieldRect(panel, 1).w), double(tmv::settingsFieldRect(panel, 2).w));

      const std::wstring typed_out = parentPathOf(opt.settings) + L"\\exports";
      clickOnce(tmv::settingsFieldRect(panel, 1));
      for (WCHAR ch : typed_out)
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 300);
      PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
      pumpFor(pc, 320);
      const tmv::PluginState with_out = savedState(p);
      check(with_out.export_folder == typed_out, "the export folder was typed straight into the box (%hs)",
            u8(with_out.export_folder).c_str());
      check(logHas("the export folder was typed in"), "the typed path went through the plug-in log");

      // Esc in a path box leaves the folder as it was
      clickOnce(tmv::settingsFieldRect(panel, 1));
      PostMessageW(win, WM_CHAR, WPARAM('X'), 0);
      pumpFor(pc, 200);
      PostMessageW(win, WM_KEYDOWN, VK_ESCAPE, 0);
      pumpFor(pc, 260);
      check(savedState(p).export_folder == typed_out,
            "Esc in a path box leaves the folder alone (%hs)", u8(savedState(p).export_folder).c_str());

      // RESCAN inside the pop-up (row 0, slot 1)
      clickOnce(tmv::settingsBtnRect(panel, 0, 1));
      check(logHas("scan"), "the settings pop-up can rescan the library");

      // the pop-up offers its buttons per folder row (BROWSE / RESCAN or TEMP or ADD /
      // AUTO or SHOW) and they are all reachable: their rects sit inside the panel. The user
      // row has two of them only - a folder leaves with the "x" of its own row (0.15.3)
      for (int row = 0; row < 3; ++row)
         for (int slot = 0; slot < tmv::kSetRowButtons[row]; ++slot)
            check(panel.contains(tmv::settingsBtnRect(panel, row, slot).x + 2.0f,
                                  tmv::settingsBtnRect(panel, row, slot).y + 2.0f),
                  "the settings button row %d slot %d sits inside the panel", row, slot);
      check(tmv::kSetRowButtons[2] == 2, "the user midi row has no button past ADD (%d buttons)",
            int(tmv::kSetRowButtons[2]));
      const tmv::Rect pre_btn = tmv::settingsPresetBtnRect(panel);
      check(panel.contains(pre_btn.x + 2.0f, pre_btn.y + 2.0f) && pre_btn.w > 40.0f,
            "the preset folder has its own SHOW button inside the pop-up (%.0fx%.0f)",
            double(pre_btn.w), double(pre_btn.h));

      // while the pop-up is open the panes behind it do not answer
      {
         const tmv::PluginState before = savedState(p);
         const tmv::Clip        any    = before.arrangement.clips.empty()
                                             ? tmv::Clip{}
                                             : before.arrangement.clips.front();
         const ClipRect         acr     = clipRectOnWindow(before, lw, lh, any.id);
         if (acr.ok) {
            dragPointer(win, int((acr.x + acr.w * 0.5) * sc), int((acr.y + acr.h * 0.5) * sc),
                        int((acr.x + acr.w * 0.5 + 3.0 * before.arrangement.px_per_beat) * sc),
                        int((acr.y + acr.h * 0.5) * sc));
            pumpFor(pc, 320);
            check(savedState(p).arrangement.clips.size() == before.arrangement.clips.size()
                      && savedState(p).arrangement.clips.front().start_beat
                             == before.arrangement.clips.front().start_beat,
                  "a drag on the arrange area cannot reach the panes behind the open pop-up");
         }
      }
      clickOnce(tmv::settingsCloseRect(panel)); // the x of the pop-up
      check(logHas("the settings pop-up closed"), "the x closes the pop-up again");

      // ---- the two new surfaces, as pictures: the map table and the pop-up --
      if (!opt.shot.empty()) {
         clickOnce(tmv::treeTabRect(tree, 1)); // NOTE MAP
         clickOnce(tmv::mapAddRect(tree));
         clickOnce(tmv::mapAddRect(tree));
         clickOnce(tmv::mapRowPartRect(tree, 1, 1)); // shift the source of row 1 up
         pumpFor(pc, 300);

         CaptureCtx mc;
         mc.hwnd = win;
         mc.file = shotWithSuffix(opt.shot, L"_notemap");
         guardedCapture(mc);
         notemap = mc.shot;
         check(notemap.saved, "the note map table was captured to %s", u8(mc.file).c_str());
         check(notemap.distinct > 16 && notemap.black < 0.03,
               "the note map pane paints its table (%d colours, black share %.3f)", notemap.distinct,
               notemap.black);
         clickOnce(tmv::treeTabRect(tree, 0)); // the library tree back, for the next shot

         clickOnce(tmv::settingsBtnRect(bar));
         pumpFor(pc, 320);
         CaptureCtx kc;
         kc.hwnd   = win;
         kc.file   = shotWithSuffix(opt.shot, L"_settings");
         guardedCapture(kc);
         settings = kc.shot;
         check(settings.saved, "the settings pop-up was captured to %s", u8(kc.file).c_str());
         check(settings.distinct > 16 && settings.black < 0.03,
               "the pop-up covers the middle and is painted (%d colours, black share %.3f)",
               settings.distinct, settings.black);
         clickOnce(tmv::settingsCloseRect(panel));
         pumpFor(pc, 240);
      }

      // ---- (d) the merged file on its way to the DAW ----------------------
      // Pressing the DRAG icon without dragging it must not end in "the host or
      // the desktop refused the drag" any more: the file is written, the gesture
      // is explained, and the same file lands on the clipboard.
      clickOnce(tmv::dragBtnRect(bar));
      check(logHas("the DRAG icon holds"), "pressing DRAG writes the merged file and arms the drag");
      // what the drag will carry, in the log: CF_HDROP, both group descriptors, the
      // contents, the shell id list, the text forms and the drop effects.
      check(logHas("the drag offers: CF_HDROP"), "the armed drag offers the shell forms a host reads");
      check(logHas("the drag log:"), "the plug-in says where its own drag log file is");
      check(logHas("Shell IDList Array"), "the offer includes the shell identity of the file");
      check(logHas("FileContents"), "the offer includes the file contents by item");
      check(!logHas("refused the drag"), "a clicked DRAG icon no longer reports a refused drag");

      // 0.15.0: the merged file is the vehicle of the gesture, not something to keep. The
      // path this press wrote stands in the log. The file stays while the clipboard offers
      // it (a paste can still come, and the clipboard holds the path rather than the bytes),
      // and the very next DRAG / COPY takes it away again - which is what stops the temp
      // folder from filling up over a session of dragging.
      std::wstring handed;
      {
         const std::string holds = logWith("the DRAG icon holds");
         const size_t      at    = holds.find("holds ");
         const size_t      end   = holds.find(", drag it out", at);
         if (at != std::string::npos)
            handed = tmv::wideFromUtf8(holds.substr(at + 6, end == std::string::npos ? std::string::npos
                                                                                    : end - at - 6));
      }
      check(!handed.empty() && GetFileAttributesW(handed.c_str()) != INVALID_FILE_ATTRIBUTES,
            "the merged file of the DRAG press is on disk while the clipboard may still want it (%hs)",
            tmv::utf8FromWide(handed).c_str());

      clickOnce(tmv::copyBtnRect(bar));
      check(logHas("copied to the clipboard:"),
            "COPY hands the merged file to the clipboard, the way in for a host that refuses a drag");
      check(handed.empty() || GetFileAttributesW(handed.c_str()) == INVALID_FILE_ATTRIBUTES,
            "the next COPY took the file the DRAG press left behind (%hs)",
            tmv::utf8FromWide(handed).c_str());
      check(logHas("merged file(s) of the previous DRAG / COPY were removed"),
            "and said so: %s", logWith("previous DRAG").c_str());

      // The door for a host that cannot run OLE's modal drag loop at all (the helper
      // answers DRAGDROP_S_CONTINUE the moment it is entered): the plug-in hands the
      // file to the drop target of the window the pointer was let go over. This host
      // registered a target on its own window, so aiming at its caption reaches it.
      {
         tmv::MidiData song;
         song.division = 9600;
         song.bpm      = 120.0;
         for (int i = 0; i < 4; ++i) {
            tmv::Note n;
            n.tick = double(i * 9600);
            n.dur  = 4800.0;
            n.key  = 36 + i;
            n.vel  = 100;
            song.notes.push_back(n);
         }
         const std::vector<uint8_t> sbytes = tmv::buildMidi(song);
         wchar_t                    tmp[MAX_PATH] = {0};
         GetTempPathW(MAX_PATH, tmp);
         const std::wstring hand = std::wstring(tmp) + L"tmharness_hand.mid";
         check(tmv::writeFileBytes(hand, sbytes.data(), sbytes.size()), "a file to hand over was written");

         // a window of its own with a drop target: raised so the hit test can only
         // find it, placed clear of the plug-in's own window so the point really is
         // outside it, and destroyed again right after the checks
         HWND daw = makeStandInDaW(win);
         check(daw != nullptr, "the stand-in arrange window exists");
         g_stand_in          = daw;
         g_stand_in_target   = new HostDropTarget();
         const bool reg_ok   = daw && SUCCEEDED(RegisterDragDrop(daw, g_stand_in_target));
         check(reg_ok, "a drop target is registered on that window");
         RECT dr{};
         GetWindowRect(daw, &dr);
         POINT mid{LONG((dr.left + dr.right) / 2), LONG((dr.top + dr.bottom) / 2)}; // its middle
         HWND   at_mid  = WindowFromPoint(mid);
         char   at_cls[80];
         at_cls[0] = 0;
         if (at_mid)
            GetClassNameA(at_mid, at_cls, int(sizeof(at_cls)) - 1);
         check(at_mid == daw, "the hit test finds that window where its middle is (found class \"%s\")", at_cls);
         POINT sp = mid;
         ScreenToClient(win, &sp);                       // ... as the plug-in sees the point
         const bool took = handOffDrop(win, hand, int(sp.x), int(sp.y));
         check(took, "a file let go outside the plug-in window is handed to the window there");
         check(g_stand_in_target && g_stand_in_target->drops == 1,
               "its drop target was dropped on %d time(s), after %d DragEnter",
               g_stand_in_target ? g_stand_in_target->drops : -1,
               g_stand_in_target ? g_stand_in_target->enters : -1);
         check(g_stand_in_target && g_stand_in_target->path == hand, "and the drop carries the file (%hs)",
               g_stand_in_target ? u8(g_stand_in_target->path).c_str() : "");
         check(g_stand_in_target && g_stand_in_target->files == 1, "the drop list holds %u file(s)",
               g_stand_in_target ? unsigned(g_stand_in_target->files) : 0u);
         check(logHas("the file was handed to"), "the hand off went through the plug-in log");
         // the drag log file itself: the report a user can hand over without a debugger
         {
            // the log sits beside the ini this run pointed the plug-in at (EZMV_SETTINGS)
            const std::wstring log_path = parentPathOf(opt.settings) + L"\\dnd_debug.log";
            std::vector<uint8_t> raw;
            check(tmv::readFileBytes(log_path, raw) && !raw.empty(),
                  "the drag log file was written next to the settings ini (%hs, %zu bytes)",
                  u8(log_path).c_str(), raw.size());
            const std::string body(raw.begin(), raw.end());
            check(body.find("gui: DRAG pressed") != std::string::npos, "the log holds the gesture start");
            check(body.find("hand off") != std::string::npos, "the log holds the hand off");
            check(body.find("payload:") != std::string::npos, "the log holds what was on offer");
            check(body.find("host:") != std::string::npos, "the log says which host wrote it");
            check(body.find("leaf:") != std::string::npos, "the log names the window under the pointer");
            check(body.find("asked of us:") != std::string::npos, "the log says what the target asked for");
         }
         if (daw)
            RevokeDragDrop(daw);
         if (g_stand_in_target) {
            g_stand_in_target->Release();
            g_stand_in_target = nullptr;
         }
         if (daw)
            DestroyWindow(daw);
         g_stand_in = nullptr;
      }
   }

   // ---- the arrange header: its own transport, the commands, the loop range --
   // "<< < ▶ > >> loop | + place + copy - del / split mute | select all | snap 1/8": one row at
   // the LEFT end, in that order, every group set apart by a separator. The ruler carries the
   // loop range itself, as a band that can be dragged, and the header holds one button for it -
   // "+ loop" and "x loop" are gone (0.16.0): the first press of "loop" takes a range from the
   // selection, and a band end dragged inside one step of the grid lets the range go. The snap
   // button came down from the toolbar in 0.15.2 and stands the same height as its neighbours.
   {
      const tmv::PluginState sa = savedState(p);
      const tmv::Rect        ap = arrangePaneOnWindow(sa, lay_w, lay_h);

      bool in_order = true;
      for (int i = 0; i < tmv::ARR_BTN_COUNT; ++i) {
         const tmv::Rect r = tmv::arrangeButtonRect(ap, i);
         if (i > 0 && r.x <= tmv::arrangeButtonRect(ap, i - 1).x)
            in_order = false;
         if (r.x < ap.x + 1.0f || r.right() > ap.right())
            in_order = false;
         if (r.h != tmv::kArrBtnH) // every button of the row is the same height
            in_order = false;
      }
      check(in_order, "the thirteen arrange header commands sit in one row at the LEFT end of the header, in order");
      check(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_START).x <= ap.x + tmv::kArrHeadX0 + 1.0f,
            "the first of them is \"<<\", at the very left end behind the ARRANGE label (x %.0f)",
            double(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_START).x));
      const int  nav[] = {tmv::ARR_BTN_START, tmv::ARR_BTN_LEFT, tmv::ARR_BTN_PLAY, tmv::ARR_BTN_RIGHT,
                          tmv::ARR_BTN_END,   tmv::ARR_BTN_LOOP, tmv::ARR_BTN_SNAP};
      bool       nav_in_order = true;
      for (int n = 1; n < int(sizeof(nav) / sizeof(nav[0])); ++n)
         if (tmv::arrangeButtonRect(ap, nav[n]).x <= tmv::arrangeButtonRect(ap, nav[n - 1]).right())
            nav_in_order = false;
      check(nav_in_order, "the row runs \"<<\", \"<\", the \\u25b6, \">\", \">>\", \"loop\" in that order");
      const float inside_gap =
          tmv::arrangeButtonRect(ap, tmv::ARR_BTN_MUTE).x - tmv::arrangeButtonRect(ap, tmv::ARR_BTN_CUT).right();
      const float group_gap =
          tmv::arrangeButtonRect(ap, tmv::ARR_BTN_PLACE).x - tmv::arrangeButtonRect(ap, tmv::ARR_BTN_SNAP).right();
      check(group_gap > inside_gap + 1.0f,
            "the transport group is set apart from the commands (%.0f px against %.0f between buttons)", group_gap,
            inside_gap);
      const float all_gap =
          tmv::arrangeButtonRect(ap, tmv::ARR_BTN_ALL).x - tmv::arrangeButtonRect(ap, tmv::ARR_BTN_MUTE).right();
      check(all_gap > inside_gap + 1.0f, "'select all' is a group of its own as well (%.0f against %.0f)", all_gap,
            inside_gap);
      // 'snap' stands to the right of 'loop' since 0.16.2 - inside the transport group, with
      // no wider gap between them than between the buttons of that group.
      const float snap_gap =
          tmv::arrangeButtonRect(ap, tmv::ARR_BTN_SNAP).x - tmv::arrangeButtonRect(ap, tmv::ARR_BTN_LOOP).right();
      check(snap_gap > inside_gap - 1.0f && snap_gap < inside_gap + 1.0f,
            "and 'snap' sits next to 'loop', in the same group (%.0f px against %.0f between buttons)", snap_gap,
            inside_gap);

      // The bar ruler of this view is 1.5 times the height it had: putting the cursor on a bar
      // and grabbing the loop band are both done in that strip, and 18 points were too thin to
      // aim at. The band's grab area still has to lie inside the ruler it belongs to.
      check(tmv::kRulerH >= 27.0f - 1e-3f, "the bar ruler stands %.0f points tall (18 before 0.16.0)",
            double(tmv::kRulerH));
      const tmv::Rect ruler{ap.x, ap.y + tmv::kHeaderH, ap.w, tmv::kRulerH};
      const tmv::Rect band_grab = tmv::loopEdgeRect(ruler, float(ap.x) + 200.0f);
      check(band_grab.y >= ruler.y && band_grab.bottom() <= ruler.bottom() + 1.0f,
            "and a loop band end is grabbable inside it (%.0f .. %.0f of ruler %.0f .. %.0f)", double(band_grab.y),
            double(band_grab.bottom()), double(ruler.y), double(ruler.bottom()));
      // The band's grab area is what is painted, and no more (0.16.2). It used to reach 22
      // points up from the bottom of the ruler while the band itself is 11 points tall, so the
      // upper half of the ruler belonged to the loop: a press there to put the cursor on a bar
      // never reached the ruler, and a bar inside the range could not be selected at all.
      const tmv::Rect band_room = tmv::loopBandRect(ruler, float(ap.x) + 120.0f, float(ap.x) + 400.0f);
      check(std::fabs(band_room.y - (ruler.bottom() - tmv::kLoopBandH)) < 0.01f
                && std::fabs(band_room.h - tmv::kLoopBandH) < 0.01f,
            "the band answers a press only across the band that is drawn (%.0f .. %.0f of band %.0f .. %.0f)",
            double(band_room.y), double(band_room.bottom()), double(ruler.bottom() - tmv::kLoopBandH),
            double(ruler.bottom()));
      check(std::fabs(band_grab.h - (tmv::kLoopBandH + tmv::kLoopEdgeUp)) < 0.01f
                && std::fabs(band_grab.bottom() - ruler.bottom()) < 0.01f,
            "and so does one of its ends, down to the handle drawn over the band (%.0f px tall)",
            double(band_grab.h));
      // The cursor's mark in the ruler: bigger than the speck it was, and inside the strip.
      const tmv::Rect cursor_mark = tmv::rulerMarkRect(float(ap.x) + 200.0f, ruler);
      check(cursor_mark.w >= 14.0f && cursor_mark.h >= 20.0f && cursor_mark.y >= ruler.y
                && cursor_mark.bottom() <= ruler.bottom() + 1.0f,
            "the cursor's mark in the ruler is plainly sized and stays inside it (%.0fx%.0f)",
            double(cursor_mark.w), double(cursor_mark.h));
      // The horizontal bar has a strip of its own under the lane area, so a clip is never
      // painted under it and the bar never sits where a clip would be grabbed.
      const tmv::Rect arr_b = tmv::arrangeBodyRect(ap);
      const tmv::Rect arr_hb = tmv::arrangeHBarTrackRect(ap);
      check(arr_hb.y >= arr_b.bottom() && arr_hb.bottom() <= ap.bottom() && arr_hb.h >= 6.0f,
            "the view's horizontal bar lies under the lane area, clear of every clip (%.0f .. %.0f, body ends %.0f)",
            double(arr_hb.y), double(arr_hb.bottom()), double(arr_b.bottom()));

      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };
      auto clickButton = [&](int index) { clickRect(tmv::arrangeButtonRect(ap, index)); };

      // ---- the loop range: one button, and a band that lets go (0.16.0) --------------
      // Whatever an earlier section left on the ruler goes first, and the way to take it away
      // is the new one: dragging one end of the band inside a single step of the pane's grid
      // releases the loop setting - the job the "x loop" button used to do.
      PostMessageW(win, WM_KEYDOWN, VK_HOME, 0); // the ruler back to beat 0, so the band is on screen
      pumpFor(pc, 240);
      PostMessageW(win, WM_KEYUP, VK_HOME, 0);
      pumpFor(pc, 200);
      {
         const tmv::PluginState sl0 = savedState(p);
         if (sl0.loop_end_beat > sl0.loop_start_beat + 1e-9) {
            const double     pb0 = std::max(1.0, sl0.arrangement.px_per_beat);
            const double     xe0 = double(ap.x) + (sl0.loop_end_beat - sl0.arrangement.view_beat) * pb0;
            const tmv::Rect  er  = tmv::loopEdgeRect(ruler, float(xe0));
            dragPointer(win, int((er.x + er.w * 0.5) * sc), int((er.y + er.h * 0.5) * sc),
                        int((er.x + er.w * 0.5 - 400.0) * sc), int((er.y + er.h * 0.5) * sc), 12);
            pumpFor(pc, 360);
            const tmv::PluginState sl1 = savedState(p);
            check(sl1.loop_end_beat <= sl1.loop_start_beat + 1e-9 && !sl1.loop_active,
                  "an end dragged inside one step of the grid released the loop (%.2f .. %.2f, on = %d)",
                  sl1.loop_start_beat, sl1.loop_end_beat, int(sl1.loop_active));
            check(logHas("arrange loop: the range was cleared"), "and the plug-in logged that: %s",
                  logWith("the range was cleared").c_str());
         }
      }

      // "loop" over the whole selection: with no band on the ruler the press takes the range
      // the clips cover and switches it on - what the "+ loop" button used to be for.
      clickButton(tmv::ARR_BTN_ALL);
      clickButton(tmv::ARR_BTN_LOOP);
      const tmv::PluginState sl = savedState(p);
      double                 ca = 1e30, cb = -1e30;
      for (const tmv::Clip &c : sl.arrangement.clips) {
         ca = std::min(ca, c.start_beat);
         cb = std::max(cb, c.start_beat + c.length_beats);
      }
      // The range the press takes is the span of the selection **snapped to the pane's grid** -
      // the same rule every other arrange gesture follows, so the numbers compared here are the
      // snapped ones, not the raw clip ends.
      const double gsnap = sl.arrangement.snap_beats > 0.0 ? sl.arrangement.snap_beats : 1.0;
      const double want_a = std::floor(ca / gsnap + 0.5) * gsnap;
      const double want_b = std::floor(cb / gsnap + 0.5) * gsnap;
      check(sl.loop_end_beat > sl.loop_start_beat + 1e-9 && std::fabs(sl.loop_start_beat - want_a) < 0.05
                && std::fabs(sl.loop_end_beat - want_b) < 0.05,
            "\"loop\" took the range of the selected clips, snapped to the %.2f beat grid: %.2f .. %.2f "
            "(clips %.2f .. %.2f)",
            gsnap, sl.loop_start_beat, sl.loop_end_beat, ca, cb);
      check(sl.loop_active, "a range taken by that press is switched on right away");
      check(logHas("the loop range was taken from"), "the loop range went through the plug-in log");

      // ---- a bar inside the range is still reachable (0.16.2) ----------------
      // What was wrong: the band's grab area reached 22 points up from the bottom of the
      // ruler while the band is 11 points tall, so the strip of ruler above the band answered
      // as the band. Pressing there to put the ARRANGE cursor on a bar - the thing the ruler
      // is for - never reached the ruler, and a bar inside a loop range could not be picked.
      {
         const tmv::PluginState sl2 = savedState(p);
         const double           pb2 = std::max(1.0, sl2.arrangement.px_per_beat);
         const double mid = double(ap.x)
                          + ((sl2.loop_start_beat + sl2.loop_end_beat) * 0.5 - sl2.arrangement.view_beat) * pb2;
         clickAt(mid, double(ruler.y) + 3.0); // the upper part of the ruler, over the band's place
         check(logWith("pressed").find("pressed arrange ruler") != std::string::npos,
               "a press in the ruler above the band belongs to the ruler: %s", logWith("pressed").c_str());
         const tmv::PluginState sl3 = savedState(p);
         check(std::fabs(sl3.loop_start_beat - sl2.loop_start_beat) < 1e-9
                   && std::fabs(sl3.loop_end_beat - sl2.loop_end_beat) < 1e-9,
               "and it leaves the loop range exactly as it was (%.2f .. %.2f against %.2f .. %.2f)",
               sl3.loop_start_beat, sl3.loop_end_beat, sl2.loop_start_beat, sl2.loop_end_beat);
         const int band_presses = logCount("pressed loop range");
         clickAt(mid, double(ruler.bottom()) - tmv::kLoopBandH * 0.5); // across the band itself
         check(logCount("pressed loop range") == band_presses + 1,
               "while a press on the band drawn there still grabs the band: %s", logWith("loop band drag").c_str());
         clickButton(tmv::ARR_BTN_START); // the cursor home again for the checks that follow
         pumpFor(pc, 200);
      }
      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_loop");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the loop band of the ARRANGE ruler was captured to %s", u8(cc.file).c_str());
         check(cc.shot.distinct > 16 && cc.shot.black < 0.03,
               "the window with the loop range painted is whole (%d colours, black share %.3f)", cc.shot.distinct,
               cc.shot.black);

         // The ARRANGE cursor wears the scheme's own `cursor` colour (0.16.2): the line down
         // the lanes and the ▼ in the ruler. The play head that runs over the same lanes is
         // green, and the marker used to be a grey line that read as the same thing - which
         // bar is meant now says itself in colour, and the colour is one of the scheme's.
         const uint32_t want = rgbOfRgba(tmv::standardTheme()[tmv::TH_CURSOR]);
         if (liveFrameSurface(cc.shot) < 12000)
            std::printf("  note  the window handed back a frame that is not its own - the colour of the "
                        "ARRANGE cursor is not judged this time\n");
         else {
            check(cc.shot.colourCount(want) >= 20,
                  "the ARRANGE cursor is painted in the scheme's own `cursor` colour (%d px of %06X)",
                  int(cc.shot.colourCount(want)), want);
            long in_ruler = 0;
            for (int y = int(ruler.y * sc); y < int(ruler.bottom() * sc); ++y)
               for (int x = int(ruler.x * sc); x < int(ruler.right() * sc); ++x)
                  if (cc.shot.pixelAt(x, y) == want)
                     ++in_ruler;
            check(in_ruler >= 8, "and its mark is drawn inside the bar ruler (%d px of %06X in that strip)",
                  int(in_ruler), want);
         }
      }

      // the "loop" button of the header is the on / off switch of that range
      clickButton(tmv::ARR_BTN_LOOP);
      check(!savedState(p).loop_active, "the \"loop\" button switched the range off");
      clickButton(tmv::ARR_BTN_LOOP);
      check(savedState(p).loop_active, "and switched it on again");

      // the band in the ruler: grabbing its left end and pulling it right narrows it
      // The grid these drags land on has to be known here: a keystroke earlier in the run can
      // have turned it off, and then the numbers below measure something else entirely.
      if (pc.r)
         pc.r->pushParam(kParamSnap, 1.0); // "bar", the grid this section is written against
      pumpFor(pc, 240);
      PostMessageW(win, WM_KEYDOWN, VK_HOME, 0); // the ruler back to beat 0, so the band is on screen
      pumpFor(pc, 240);
      PostMessageW(win, WM_KEYUP, VK_HOME, 0);
      pumpFor(pc, 200);
      const tmv::PluginState sv = savedState(p);
      const double         ppb  = std::max(1.0, sv.arrangement.px_per_beat);
      const double         edge = double(ap.x) + (sv.loop_start_beat - sv.arrangement.view_beat) * ppb;
      const tmv::Rect      le   = tmv::loopEdgeRect(ruler, float(edge));
      const double         was  = sv.loop_start_beat;
      // The pane snaps its drags to its grid (the bar, here), so a short tug on an end does
      // nothing at all: the first drag has to travel past a step of that grid to be seen,
      // and the second one - a beat only - is checked to land back on the same value.
      dragPointer(win, int((le.x + le.w * 0.5) * sc), int((le.y + le.h * 0.5) * sc),
                  int((le.x + le.w * 0.5 + 6.0 * ppb) * sc), int((le.y + le.h * 0.5) * sc), 10);
      pumpFor(pc, 320);
      const tmv::PluginState sb = savedState(p);
      check(sb.loop_start_beat > was + 1.0 && std::fabs(sb.loop_end_beat - sv.loop_end_beat) < 0.51,
            "dragging the left end of the loop band moved that end only: %.2f -> %.2f (the right end stayed %.2f)", was,
            sb.loop_start_beat, sb.loop_end_beat);
      check(logHas("arrange loop: beat"), "the dragged range was written once, when the drag ended");
      check(logHas("the loop band grabbed"), "grabbing the band was reported too");

      // A drag shorter than one step of the grid cannot budge the end: the range stays put.
      const tmv::PluginState sg = savedState(p);
      const double           edge2 = double(ap.x) + (sg.loop_start_beat - sg.arrangement.view_beat) *
                                      std::max(1.0, sg.arrangement.px_per_beat);
      const tmv::Rect        le2   = tmv::loopEdgeRect(ruler, float(edge2));
      dragPointer(win, int((le2.x + le2.w * 0.5) * sc), int((le2.y + le2.h * 0.5) * sc),
                  int((le2.x + le2.w * 0.5 + 1.0 * std::max(1.0, sg.arrangement.px_per_beat)) * sc),
                  int((le2.y + le2.h * 0.5) * sc), 6);
      pumpFor(pc, 320);
      const tmv::PluginState sn = savedState(p);
      check(std::fabs(sn.loop_start_beat - sg.loop_start_beat) < 1e-6,
            "a one-beat tug stays on the pane's grid, so the end does not move (%.2f -> %.2f)", sg.loop_start_beat,
            sn.loop_start_beat);
      check(std::fabs(sn.loop_start_beat - std::round(sn.loop_start_beat)) < 0.02,
            "and the range it holds sits on whole beats (%.2f)", sn.loop_start_beat);

      // The range stays on the ruler but switched off, so the checks that follow play the whole
      // arrangement again. Taking the band away altogether is a drag of one end inside a single
      // step of the grid - covered by the check at the head of this section, which is how a
      // range is cleared now the header has no "x loop" button.
      clickButton(tmv::ARR_BTN_LOOP);
      const tmv::PluginState sc2 = savedState(p);
      check(!sc2.loop_active && sc2.loop_end_beat > sc2.loop_start_beat + 1e-9,
            "\"loop\" switched the range off for the checks that follow (%.2f .. %.2f, off)", sc2.loop_start_beat,
            sc2.loop_end_beat);

      // ---- the right click of "snap": the grid picked at once (0.16.2) -----------
      // A press of the button still steps one place along the circle (off / bar / 1/2 / 1/4 /
      // 1/8); a right click lays that whole circle out, marks the row in use, and lands on the
      // row that is picked - which is what walking four presses round the loop used to be.
      {
         double mode = 0.0;
         if (g_params)
            g_params->get_value(p, kParamSnap, &mode);
         const tmv::Rect snap_b = tmv::arrangeButtonRect(ap, tmv::ARR_BTN_SNAP);
         const double    mox = double(snap_b.x) + snap_b.w * 0.5;
         const double    moy = double(snap_b.y) + snap_b.h * 0.5;
         const auto      rightAt = [&](double rx, double ry) {
            const int cx = int(rx * sc), cy = int(ry * sc);
            postClick(win, WM_MOUSEMOVE, cx, cy, 0);
            pumpFor(pc, 60);
            postClick(win, WM_RBUTTONDOWN, cx, cy, MK_RBUTTON);
            pumpFor(pc, 120);
            postClick(win, WM_RBUTTONUP, cx, cy, 0);
            pumpFor(pc, 260);
         };

         const int opened = logCount("the arrange snap menu opened");
         rightAt(mox, moy);
         check(logCount("the arrange snap menu opened") == opened + 1,
               "a right click on \"snap\" opens its list of grids: %s", logWith("snap menu opened").c_str());
         const tmv::Rect win_rect{0.0f, 0.0f, float(lay_w), float(lay_h)};
         const tmv::Rect menu =
             tmv::contextMenuRect(float(mox) + 3.0f, float(moy) + 3.0f, tmv::kArrSnapItemCount, win_rect);
         const tmv::Rect item = tmv::contextMenuItemRect(menu, 3); // "1/4"
         check(menu.h >= float(tmv::kArrSnapItemCount) * tmv::kMenuRowH && item.h > 12.0f,
               "and that menu carries a row for each of the %d grids (%.0fx%.0f, the row %.0f px tall)",
               tmv::kArrSnapItemCount, double(menu.w), double(menu.h), double(item.h));
         const int chose = logCount("the arrange snap menu chose");
         clickAt(double(item.x) + item.w * 0.5, double(item.y) + item.h * 0.5);
         check(logCount("the arrange snap menu chose") == chose + 1, "picking \"1/4\" lands at once: %s",
               logWith("snap menu chose").c_str());
         double mode_quarter = mode;
         if (g_params)
            g_params->get_value(p, kParamSnap, &mode_quarter);
         check(mode_quarter == 3.0, "and the snap mode is the row that was clicked (%g, was %g)", mode_quarter, mode);
         check(savedState(p).arrangement.snap_beats > 0.0
                   && std::fabs(savedState(p).arrangement.snap_beats - sc2.arrangement.snap_beats) > 1e-9,
               "and the grid the view snaps to changed with it (%.4f beats against %.4f)",
               savedState(p).arrangement.snap_beats, sc2.arrangement.snap_beats);

         // Esc takes it away, and a press of the button is still the cycle it always was
         const int closed = logCount("the arrange snap menu closed (the menu was closed by Esc)");
         rightAt(mox, moy);
         PostMessageW(win, WM_KEYDOWN, VK_ESCAPE, 0);
         pumpFor(pc, 340);
         check(logCount("the arrange snap menu closed (the menu was closed by Esc)") == closed + 1,
               "Esc closes the grid list: %s", logWith("menu closed").c_str());
         clickButton(tmv::ARR_BTN_SNAP);
         double mode_cycled = mode_quarter;
         if (g_params)
            g_params->get_value(p, kParamSnap, &mode_cycled);
         check(mode_cycled == std::fmod(mode_quarter + 1.0, double(tmv::kArrSnapItemCount)),
               "a press of the button still steps one place along (%g, was %g)", mode_cycled, mode_quarter);
         // ... and round the circle back to where the rest of the run was written against
         for (int i = 0; i < tmv::kArrSnapItemCount && mode_cycled != mode; ++i) {
            clickButton(tmv::ARR_BTN_SNAP);
            if (g_params)
               g_params->get_value(p, kParamSnap, &mode_cycled);
         }
         pumpFor(pc, 220);
      }
      // ---- the view's own horizontal bar ---------------------------------
      // Until 0.15.4 this view could only be paged by the wheel, and nothing on screen said how
      // far the material reaches sideways. The bar under the lane area does both: it is drawn in
      // a strip of its own, so no clip is ever painted under it, and a press on it carries the
      // view along - a quarter as far with `Shift`, which is how a bar line is landed on.
      {
         const tmv::PluginState hb0   = savedState(p);
         const double           pb    = std::max(1.0, hb0.arrangement.px_per_beat);
         const double           vis   = double(ap.w) / pb;
         const double           reach = std::max(std::max(0.0, hb0.arrangement.endBeat() - vis * 0.25),
                                                 hb0.arrangement.view_beat);
         check(reach > 1.0, "the material runs past the screen, so there is a bar to show (%.2f beats of reach, %.2f on screen)",
               reach, vis);
         const tmv::Rect trk = tmv::arrangeHBarTrackRect(ap);
         const int       by  = int((trk.y + trk.h * 0.5) * sc);
         const int       x0  = int((trk.x + trk.w * 0.25) * sc);
         dragPointer(win, x0, by, x0 + int(220.0 * sc), by, 10);
         pumpFor(pc, 340);
         const double moved_plain = savedState(p).arrangement.view_beat - hb0.arrangement.view_beat;
         check(moved_plain > 1.0, "the bar under the lane area carries the view sideways (%.2f -> %.2f beats)",
               hb0.arrangement.view_beat, savedState(p).arrangement.view_beat);

         // the same pull with the key held: a quarter of the travel. The host carries a held
         // `Shift` on the pointer message, so that is how the harness holds it too.
         const double hb_home = savedState(p).arrangement.view_beat;
         dragPointer(win, x0, by, x0 + int(220.0 * sc), by, 10, MK_SHIFT);
         pumpFor(pc, 340);
         const double moved_shift = savedState(p).arrangement.view_beat - hb_home;
         check(moved_shift > 0.2 * moved_plain && moved_shift < 0.6 * moved_plain,
               "and the same pull with Shift held travels a quarter as far (%.2f beats against %.2f)",
               moved_shift, moved_plain);
         clickButton(tmv::ARR_BTN_START); // home again, for the checks that follow
      }
   }

   // ---- the SYNTH pop-up: which note plays which sound, and how it sounds ----
   {
      const tmv::Rect tbar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::Rect sp = tmv::synthPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h)});

      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 260);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };

      check(tmv::synthBtnRect(tbar).y < float(tmv::kToolbarH) && tmv::synthBtnRect(tbar).right() < float(lay_w),
            "the SYNTH button sits inside the toolbar (x %.0f, y %.0f)", double(tmv::synthBtnRect(tbar).x),
            double(tmv::synthBtnRect(tbar).y));

      const int opened_before = logCount("the synth pop-up opened");
      clickRect(tmv::synthBtnRect(tbar));
      check(logCount("the synth pop-up opened") == opened_before + 1,
            "the SYNTH button opened the pop-up of the built-in sound source");
      check(sp.w > 300.0f && sp.h > 300.0f, "the pop-up has room for the kit table (%.0fx%.0f)", double(sp.w),
            double(sp.h));
      // The pop-up takes the height the window offers, and every point it gains belongs to the
      // one part of it that scrolls: the mapped key list. What used to happen in a short panel
      // was that its lower half stood on itself - the "saved kits" line drawn across the button
      // row - so the room is measured here, part by part.
      {
         const tmv::Rect low  = tmv::synthPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h) - 180.0f});
         const tmv::Rect high = tmv::synthPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h)});
         check(high.h > low.h + 100.0f, "the pop-up grows with the window (%.0f against %.0f px tall)",
               double(high.h), double(low.h));
         const float gain = tmv::synthListArea(high).h - tmv::synthListArea(low).h;
         check(gain > high.h - low.h - 1.0f,
               "and the room it gains goes into the mapped key list, the part with a scroll bar (%.0f of %.0f px)",
               double(gain), double(high.h - low.h));
         check(tmv::synthPresetCaptionRect(high).y >= tmv::synthBtnRowY(high) + tmv::kSynBtnRowH
                   && tmv::synthPresetCaptionRect(high).bottom() <= tmv::synthPresetTop(high),
               "the \"saved kits\" line stands between the button row and the kit rows (%.0f .. %.0f below %.0f)",
               double(tmv::synthPresetCaptionRect(high).y), double(tmv::synthPresetCaptionRect(high).bottom()),
               double(tmv::synthBtnRowY(high) + tmv::kSynBtnRowH));
         // the upper half, part by part: label, knob, its number, the shape block, the header of
         // the key list and its rows - each keeps its own band of the panel
         check(tmv::synthKnobLabelRect(high, 0).bottom() <= tmv::synthKnobRect(high, 0).y,
               "the four knobs are named above the circles that answer them (%.0f against %.0f)",
               double(tmv::synthKnobLabelRect(high, 0).bottom()), double(tmv::synthKnobRect(high, 0).y));
         check(tmv::synthKnobValueRect(high, 0).y >= tmv::synthKnobRect(high, 0).bottom(),
               "and the number a knob carries stands below that knob (%.0f against %.0f)",
               double(tmv::synthKnobValueRect(high, 0).y), double(tmv::synthKnobRect(high, 0).bottom()));
         check(tmv::synthShapeTop(high) >= tmv::synthKnobValueRect(high, 3).bottom(),
               "the shape block starts below the knobs and their numbers (%.0f against %.0f)",
               double(tmv::synthShapeTop(high)), double(tmv::synthKnobValueRect(high, 3).bottom()));
         check(tmv::synthShapeCellRect(high, tmv::kSynShapeCount - 1).bottom() <= tmv::synthListTop(high),
               "the shape block ends above the mapped key list (%.0f against %.0f)",
               double(tmv::synthShapeCellRect(high, tmv::kSynShapeCount - 1).bottom()),
               double(tmv::synthListTop(high)));
         check(tmv::synthListTop(high) + 18.0f <= tmv::synthRowRect(high, 0).y,
               "the header line of the list ends above its first key row (%.0f against %.0f)",
               double(tmv::synthListTop(high) + 18.0f), double(tmv::synthRowRect(high, 0).y));
         check(tmv::synthPresetArea(high).bottom() <= tmv::synthPresetHintY(high),
               "the saved kit rows end above the hint line (%.0f against %.0f)",
               double(tmv::synthPresetArea(high).bottom()), double(tmv::synthPresetHintY(high)));
         check(tmv::synthListArea(high).bottom() <= tmv::synthBtnRowY(high),
               "the key list ends above the buttons under it (%.0f against %.0f)",
               double(tmv::synthListArea(high).bottom()), double(tmv::synthBtnRowY(high)));
         check(tmv::synthPresetTop(high) - tmv::synthBtnRowY(high) == tmv::synthPresetTop(low) - tmv::synthBtnRowY(low),
               "and the bottom block keeps its own height whatever the window looks like");
      }
      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_synth");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the SYNTH pop-up was captured to %s", u8(cc.file).c_str());
         check(cc.shot.distinct > 16 && cc.shot.black < 0.03,
               "the SYNTH pop-up covers the middle and is painted (%d colours, black share %.3f)", cc.shot.distinct,
               cc.shot.black);
      }

      // The standard kit of 0.15.2 spells only the drum keys as rows; every other key is
      // answered once, by the kit's own default. x at the end of a row takes that row away.
      const tmv::PluginState k0 = savedState(p);
      const int              kit_rows = tmv::SynthPatch::standard().mappedCount();
      check(k0.synth.mappedCount() == kit_rows, "the kit in use has a row for each of its %d drum keys (%d)",
            kit_rows, k0.synth.mappedCount());
      check(k0.synth.defaultSound() == tmv::DRUM_TONE, "and answers the rest of the keys with a tone");
      int first_row_key = -1;
      for (int k = 0; k < 128; ++k)
         if (k0.synth.mapped(k)) {
            first_row_key = k;
            break;
         }
      check(first_row_key >= 0, "the first row of the table is key %d", first_row_key);
      clickRect(tmv::synthRowPartRect(sp, 0, 6)); // the x of the first row
      const tmv::PluginState k1 = savedState(p);
      check(k1.synth.mappedCount() == k0.synth.mappedCount() - 1,
            "the x of a row took that key's own setting away (%d -> %d rows)", k0.synth.mappedCount(),
            k1.synth.mappedCount());
      check(k1.synth.soundOf(first_row_key) == k1.synth.defaultSound(),
            "and the key that lost its row plays the kit's answer now (%s)",
            tmv::synthSoundLabel(k1.synth.soundOf(first_row_key)));
      check(logHas("a synth key left the table"), "taking a row away went through the log");

      // "<" / ">" of a row pick another sound for that key
      const tmv::PluginState k2 = savedState(p);
      clickRect(tmv::synthRowPartRect(sp, 0, 3)); // ">"
      const tmv::PluginState k3 = savedState(p);
      check(k3.synth.mappedCount() == k2.synth.mappedCount(), "changing a sound keeps the key's row (%d)",
            k3.synth.mappedCount());
      check(!(k3.synth == k2.synth), "and the kit really took another sound");

      // "- / +" next to a key move it by a semitone, sound and level coming with it. The key
      // to ask about is the one the first row holds **now** - the row above was taken away, so
      // the table shifted up a key.
      int row_key = -1;
      for (int k = 0; k < 128; ++k)
         if (k3.synth.mapped(k)) {
            row_key = k;
            break;
         }
      check(row_key >= 0, "the table still has a first row (key %d)", row_key);
      clickRect(tmv::synthRowPartRect(sp, 0, 0)); // "key -", into the free slot below it
      const tmv::PluginState k4 = savedState(p);
      check(k4.synth.mapped(row_key - 1) && !k4.synth.mapped(row_key)
                && k4.synth.mappedCount() == k3.synth.mappedCount(),
            "the row's key moved down a semitone (key %d on, %d off, still %d rows)", row_key - 1, row_key,
            k4.synth.mappedCount());
      check(k4.synth.soundOf(row_key - 1) == k3.synth.soundOf(row_key)
                && std::fabs(k4.synth.levelOf(row_key - 1) - k3.synth.levelOf(row_key)) < 1e-9,
            "and the sound and its level came along with the key");

      // "map a key" takes the first key that has no row, walking up from the drum seat (36)
      // and around the end - the same way the pop-up reads its own table.
      int free_key = -1;
      for (int i = 0; i < 128; ++i) {
         const int k = (36 + i) % 128;
         if (!k4.synth.mapped(k)) {
            free_key = k;
            break;
         }
      }
      clickRect(tmv::synthAddRect(sp)); // "map a key"
      const tmv::PluginState k5 = savedState(p);
      check(free_key >= 0 && k5.synth.mappedCount() == k4.synth.mappedCount() + 1
                && k5.synth.mapped(free_key),
            "\"map a key\" gave the free key %d a row of its own again (%d)", free_key,
            k5.synth.mappedCount());
      check(logHas("the synth maps one more key"), "the new key was reported");

      // ---- the kit's own answer for a key that has no row (0.15.2) -------------
      // One line under the knobs names what every un-named key plays and how loud. It is
      // stepped the same way a row's sound is, and it is what a key left off the table hears.
      {
         const tmv::PluginState a0 = savedState(p);
         clickRect(tmv::synthDefaultBtnRect(sp, 1)); // "+" of the default sound
         const tmv::PluginState a1 = savedState(p);
         check(a1.synth.defaultSound() != a0.synth.defaultSound(),
               "\"next sound\" moved the kit's own answer ('%s' -> '%s')",
               tmv::synthSoundLabel(a0.synth.defaultSound()), tmv::synthSoundLabel(a1.synth.defaultSound()));
         check(a1.synth.mappedCount() == a0.synth.mappedCount(),
               "and the answer is not one of the rows: the table stayed as it was (%d)",
               a1.synth.mappedCount());
         int unrowed = -1;
         for (int k = 0; k < 128; ++k)
            if (!a1.synth.mapped(k)) {
               unrowed = k;
               break;
            }
         check(unrowed >= 0 && a1.synth.soundOf(unrowed) == a1.synth.defaultSound(),
               "a key with no row of its own plays that answer (key %d)", unrowed);
         check(logHas("the synth's own answer changed"), "the change went through the log");
         clickRect(tmv::synthDefaultBtnRect(sp, 0)); // "-" brings it back
         check(savedState(p).synth.defaultSound() == a0.synth.defaultSound(),
               "and one step the other way puts the answer back");
      }

      // the output gain knob: dragging it up turns the whole built-in source louder
      const double gain_was = savedState(p).synth.gain;
      const tmv::Rect gk = tmv::synthKnobRect(sp, 0);
      dragPointer(win, int((gk.x + gk.w * 0.5) * sc), int((gk.y + gk.h * 0.5) * sc), int((gk.x + gk.w * 0.5) * sc),
                  int((gk.y + gk.h * 0.5 - 60.0) * sc), 8);
      pumpFor(pc, 340);
      const double gain_now = savedState(p).synth.gain;
      check(gain_now > gain_was + 0.4, "dragging the output gain knob up took it %.2f -> %.2f", gain_was, gain_now);
      check(logHas("by a drag"), "the knob turn was reported once the drag ended");

      // the number under a knob answers to the same drag: fine setting without aiming at
      // the circle, and the other knobs stay where they were
      const double  tune_was = savedState(p).synth.tune;
      const tmv::Rect tv     = tmv::synthKnobValueRect(sp, 1);
      dragPointer(win, int((tv.x + tv.w * 0.5) * sc), int((tv.y + tv.h * 0.5) * sc),
                  int((tv.x + tv.w * 0.5) * sc), int((tv.y + tv.h * 0.5 - 30.0) * sc), 6);
      pumpFor(pc, 340);
      const double tune_now = savedState(p).synth.tune;
      check(tune_now > tune_was + 0.3, "dragging the read-out of the pitch knob up took it %.2f -> %.2f", tune_was,
            tune_now);
      check(std::fabs(savedState(p).synth.gain - gain_now) < 1e-6,
            "and the number drag took that knob only, the output gain stayed at %.2f", savedState(p).synth.gain);

      // ---- the shape of the sound one key plays (0.14.3) ------------------
      // The row that is selected decides which sound is shaped; every parameter is a
      // - / + pair, and the "source" cell cycles what the sound is built from.
      clickRect(tmv::synthRowTextRect(sp, 0, 0)); // select the first row of the kit
      pumpFor(pc, 200);
      const tmv::PluginState sh0 = savedState(p);
      int                    first_key = -1;
      for (int k = 0; k < 128; ++k)
         if (sh0.synth.mapped(k)) {
            first_key = k;
            break;
         }
      check(first_key >= 0, "the kit still has a key to shape (%d)", first_key);
      const int     shaped_sound = first_key >= 0 ? int(sh0.synth.soundOf(first_key)) : 0;
      const tmv::DrumShape before = sh0.synth.shapeOf(shaped_sound);
      const int     shaped_before = logCount("the shape of");
      clickRect(tmv::synthShapeBtnRect(sp, 0, 1)); // gain  +
      clickRect(tmv::synthShapeBtnRect(sp, 2, 1)); // pitch +
      clickRect(tmv::synthShapeBtnRect(sp, 4, 1)); // release +
      clickRect(tmv::synthShapeCellRect(sp, 1));   // source: cycle it
      pumpFor(pc, 320);
      const tmv::PluginState sh1 = savedState(p);
      const tmv::DrumShape   got = sh1.synth.shapeOf(shaped_sound);
      check(logCount("the shape of") >= shaped_before + 4,
            "every shape control answered (%d log lines)", logCount("the shape of") - shaped_before);
      check(got.gain > before.gain + 0.01, "the gain of that sound went up (%.2f -> %.2f)", before.gain,
            got.gain);
      check(got.pitch > before.pitch + 0.01, "and its pitch moved by a semitone (%.1f -> %+.1f)",
            before.pitch, got.pitch);
      check(got.release > before.release + 0.01, "its release too (%.2f -> %.2f)", before.release,
            got.release);
      check(got.source != before.source, "clicking \"source\" cycled what the sound is built from (%d -> %d)",
            before.source, got.source);
      bool others_left_alone = true;
      for (int k = 1; k <= tmv::DRUM_TONE; ++k)
         if (k != shaped_sound && !sh1.synth.shapeOf(k).untouched())
            others_left_alone = false;
      check(others_left_alone, "the other sounds of the kit kept their own shape");

      // save this edited, louder kit under a typed name ...
      clickRect(tmv::synthNameRect(sp));
      for (WCHAR ch : std::wstring(L"harness kit"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 320);
      PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
      pumpFor(pc, 460);
      check(logHas("synth kit saved: harness kit"), "the kit was saved under the typed name");
      check(savedState(p).synth_preset == L"harness kit", "the project names that kit now (%hs)",
            u8(savedState(p).synth_preset).c_str());

      // ... "standard kit" puts this build's own sounds back, the gain included
      clickRect(tmv::synthResetRect(sp));
      check(logHas("the synth kit went back to the standard one"), "\"standard kit\" reset the edits");
      check(savedState(p).synth == tmv::SynthPatch::standard(), "and the kit matches the standard one again");

      // ---- "clear map": every row leaves the table at once (0.14.8) -----
      // Un-mapping a key one row at a time is no way to start a kit from nothing. The button
      // takes the key -> sound table away and leaves the four knobs and the shapes of the
      // sounds where they were. What it does not take is the kit's own answer (0.15.2): a
      // cleared kit still sounds, and that is what "silent" is for.
      {
         const tmv::PluginState c0 = savedState(p);
         check(c0.synth.mappedCount() == kit_rows, "the kit in use has its %d rows again (%d)", kit_rows,
               c0.synth.mappedCount());
         const int cleared_before = logCount("the synth map was cleared");
         clickRect(tmv::synthClearMapRect(sp));
         check(logCount("the synth map was cleared") == cleared_before + 1, "\"clear map\" was answered");
         const tmv::PluginState c1 = savedState(p);
         check(c1.synth.mappedCount() == 0, "every row left the table at once (%d left)", c1.synth.mappedCount());
         check(c1.synth.gain == c0.synth.gain && c1.synth.tune == c0.synth.tune,
               "the kit's own knobs were left alone (%.2f, %.2f)", c1.synth.gain, c1.synth.tune);
         check(c1.synth.shapeOf(tmv::DRUM_KICK) == c0.synth.shapeOf(tmv::DRUM_KICK),
               "and so was the shape of every sound");
         check(c1.synth.defaultSound() == c0.synth.defaultSound(),
               "and the answer for a key with no row was left alone too ('%s')",
               tmv::synthSoundLabel(c1.synth.defaultSound()));
         check(logWith("the synth map was cleared").find(std::to_string(kit_rows) + " keys") != std::string::npos,
               "the log says how many keys left: %s", logWith("the synth map was cleared").c_str());
         const int again_before = logCount("the synth map was already empty");
         clickRect(tmv::synthClearMapRect(sp));
         check(logCount("the synth map was already empty") == again_before + 1,
               "an empty table is reported as empty, not as cleared");
         clickRect(tmv::synthResetRect(sp));
         check(savedState(p).synth.mappedCount() == kit_rows, "\"standard kit\" laid the rows out again");
      }

      // ---- the scroll bar of the mapped key list (0.14.8) ----------------------
      // The rows do not fit in the pop-up, so the list carries a bar of its own: a click in
      // the track brings that part of the table to the pointer, and the thumb can be carried
      // up and down.
      {
         const tmv::Rect track = tmv::synthBarTrackRect(sp);
         check(track.w > 4.0f && track.h > 40.0f, "the mapped key list reserves a column for its bar (%.0fx%.0f)",
               double(track.w), double(track.h));
         const tmv::Rect thumb = tmv::synthBarThumbRect(track, 0.0, 900.0, 128.0, 10.0);
         check(thumb.h > 12.0f && thumb.h < track.h,
               "a long kit gets a thumb shorter than its track (%.0f of %.0f)", double(thumb.h), double(track.h));
         check(tmv::synthBarThumbRect(track, 0.0, 0.0, 4.0, 10.0).h <= 0.0f,
               "a list that fits has nothing to scroll and shows no thumb");
         const tmv::Rect lower = tmv::synthBarThumbRect(track, 450.0, 900.0, 128.0, 10.0);
         check(lower.y > thumb.y && lower.bottom() <= track.bottom() + 1.0f,
               "the thumb stands lower once the list is scrolled (%.0f -> %.0f, the track ends at %.0f)",
               double(thumb.y), double(lower.y), double(track.bottom()));
         check(tmv::synthRowRect(sp, 0).right() <= track.x + 1.0f,
               "the rows stop where the bar begins, so the bar can be hit (%.0f / %.0f)",
               double(tmv::synthRowRect(sp, 0).right()), double(track.x));

         const int scrolled_before = logCount("the synth key list stands at row");
         clickAt(double(track.x) + track.w * 0.5, double(track.bottom()) - 6.0);
         check(logCount("the synth key list stands at row") == scrolled_before + 1,
               "a click low in the track scrolled the list: %s",
               logWith("the synth key list stands at row").c_str());
         check(logWith("the synth key list stands at row").find(" of " + std::to_string(kit_rows))
                   != std::string::npos,
               "and the report names the whole table: %s", logWith("the synth key list stands at row").c_str());
         check(logWith("the synth key list stands at row").find("row 1 of") == std::string::npos,
               "the click moved away from the first row: %s",
               logWith("the synth key list stands at row").c_str());

         // the thumb sits near the bottom of the track now: grab it and carry it up
         dragPointer(win, int((double(track.x) + track.w * 0.5) * sc), int((double(track.bottom()) - 6.0) * sc),
                     int((double(track.x) + track.w * 0.5) * sc), int((double(track.y) + 2.0) * sc), 10);
         pumpFor(pc, 340);
         check(logWith("the synth key list stands at row").find("row 1 of") != std::string::npos,
               "carrying the thumb to the top put the list back at its first row: %s",
               logWith("the synth key list stands at row").c_str());
      }

      // ---- a parameter's number can be dragged (0.14.8) ------------------------
      // The read-out of a shape parameter and the level of a row are numbers, and a
      // number answers to an up / down drag the way the knob next to it does. A press
      // that never moved stays the click it was before: on "source" that click cycles
      // what the sound is built from.
      {
         const tmv::PluginState n0 = savedState(p);
         int                    vis_key = -1;
         for (int k = 0; k < 128; ++k)
            if (n0.synth.mapped(k)) {
               vis_key = k;
               break;
            }
         check(vis_key >= 0, "the list has a first row to drag over (%d)", vis_key);
         const int vis_sound = vis_key >= 0 ? int(n0.synth.soundOf(vis_key)) : 0;
         clickRect(tmv::synthRowTextRect(sp, 0, 0)); // select that row: its sound gets shaped
         pumpFor(pc, 200);

         const double  gain_was = savedState(p).synth.shapeOf(vis_sound).gain;
         const tmv::Rect gn     = tmv::synthShapeNumberRect(sp, 0); // the "gain" read-out
         check(gn.w > 20.0f && gn.h > 8.0f, "a shape read-out is big enough to grab (%.0fx%.0f)", double(gn.w),
               double(gn.h));
         dragPointer(win, int((gn.x + gn.w * 0.5) * sc), int((gn.y + gn.h * 0.5) * sc),
                     int((gn.x + gn.w * 0.5) * sc), int((gn.y + gn.h * 0.5 - 40.0) * sc), 8);
         pumpFor(pc, 340);
         const double gain_now = savedState(p).synth.shapeOf(vis_sound).gain;
         check(gain_now > gain_was + 0.4, "dragging the gain number up took it %.2f -> %.2f", gain_was, gain_now);
         check(logHas("was dragged to"), "the shape drag was reported once the button came up");
         const tmv::DrumShape after = savedState(p).synth.shapeOf(vis_sound);
         check(std::fabs(after.tone - n0.synth.shapeOf(vis_sound).tone) < 1e-6
                   && std::fabs(after.length - n0.synth.shapeOf(vis_sound).length) < 1e-6,
               "the drag took the one parameter it stood over, no others");

         const double lvl_was = savedState(p).synth.levelOf(vis_key);
         const tmv::Rect ln   = tmv::synthLevelNumberRect(sp, 0);
         dragPointer(win, int((ln.x + ln.w * 0.5) * sc), int((ln.y + ln.h * 0.5) * sc),
                     int((ln.x + ln.w * 0.5) * sc), int((ln.y + ln.h * 0.5 + 25.0) * sc), 6);
         pumpFor(pc, 340);
         const double lvl_now = savedState(p).synth.levelOf(vis_key);
         check(lvl_now < lvl_was - 0.1, "dragging the level number down took it %.2f -> %.2f", lvl_was, lvl_now);
         check(savedState(p).synth.mappedCount() == kit_rows, "and the key kept its row (%d)",
               savedState(p).synth.mappedCount());

         // a click on a number (a press that never moved): the old answer still works
         const int src_before = int(savedState(p).synth.shapeOf(vis_sound).source);
         const double gain_before_click = savedState(p).synth.shapeOf(vis_sound).gain;
         clickRect(tmv::synthShapeNumberRect(sp, 1)); // the "source" read-out
         const tmv::DrumShape clicked = savedState(p).synth.shapeOf(vis_sound);
         check(int(clicked.source) != src_before, "a click on the \"source\" number still cycles it (%d -> %d)",
               src_before, int(clicked.source));
         check(std::fabs(clicked.gain - gain_before_click) < 1e-6,
               "and the click wrote no value of its own (%.2f)", clicked.gain);

         clickRect(tmv::synthResetRect(sp)); // the kit back to the standard one for what follows
         check(savedState(p).synth == tmv::SynthPatch::standard(), "and the kit was put back after the drags");
      }

      // a click on the saved kit pulls it back, its own gain and keys included
      const int loaded_before = logCount("synth kit loaded:");
      clickRect(tmv::synthPresetRect(sp, 1));
      check(logCount("synth kit loaded:") == loaded_before + 1, "a click on a saved kit pulled it back in");
      check(logHas("synth kit loaded: harness kit"), "and it was that kit the log names");
      check(std::fabs(savedState(p).synth.gain - gain_now) < 0.02, "the pulled-in kit brought its own gain back (%.2f)",
            savedState(p).synth.gain);

      // and the file can go again: nothing is left behind after the run - after the window
      // asked and OK was answered (0.16.1)
      const int kit_removed_before = logCount("synth kit removed:");
      clickRect(tmv::synthPresetDelRect(sp, 1));
      check(logHas("the window asks before the kit preset"), "\"x\" of a kit row asked first");
      check(logCount("synth kit removed:") == kit_removed_before, "and nothing was removed yet");
      clickRect(tmv::confirmCancelRect(tmv::confirmPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h)})));
      check(logCount("synth kit removed:") == kit_removed_before, "\"Cancel\" kept the kit file");
      clickRect(tmv::synthPresetDelRect(sp, 1));
      clickRect(tmv::confirmOkRect(tmv::confirmPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h)})));
      check(logCount("synth kit removed:") == kit_removed_before + 1, "\"OK\" removed that kit file");

      // ---- the saved kits list can be held by its own bar (0.15.2) -----------
      // A folder full of kits is longer than any pop-up, and a kit that cannot be reached
      // cannot be pulled in: the list used to be painted with a bar nobody could hold, and the
      // one wheel was spent on the key table above it. The bar answers to a press and a drag,
      // and the wheel follows the pointer - kits under the pointer, the table everywhere else.
      {
         const std::wstring              dir  = tmv::synthPresetDir();
         const size_t                    had  = tmv::listSynthPresetsIn(dir).size();
         std::vector<std::wstring>       made;
         for (int i = 0; i < 14; ++i) {
            wchar_t         nm[32];
            ezSwprintf(nm, 32, L"harness kit %02d", i);
            tmv::SynthPatch kit = tmv::SynthPatch::standard();
            kit.gain          = 0.20 + 0.05 * double(i);
            if (tmv::saveSynthPresetTo(dir, nm, kit))
               made.push_back(nm);
         }
         check(made.size() == 14, "fourteen saved kits were laid out in the kit folder (%zu)", made.size());
         clickRect(tmv::synthCloseRect(sp)); // the folder is read again as the pop-up opens
         pumpFor(pc, 220);
         clickRect(tmv::synthBtnRect(tbar));
         pumpFor(pc, 340);

         const tmv::Rect bar = tmv::synthPresetBarTrackRect(sp);
         check(bar.w > 3.0f && bar.h > 20.0f, "the saved kits list keeps a column for its bar (%.0fx%.0f)",
               double(bar.w), double(bar.h));
         check(tmv::synthPresetRect(sp, 0).right() <= bar.x + 1.0f,
               "a kit row stops where that bar begins, so the bar can be hit (%.0f / %.0f)",
               double(tmv::synthPresetRect(sp, 0).right()), double(bar.x));

         // carry the bar to the bottom: the first row of the view is one of the last kits, and
         // clicking it pulls that one in - which the kit's own gain tells us
         dragPointer(win, int((bar.x + bar.w * 0.5) * sc), int((bar.y + 2.0) * sc),
                     int((bar.x + bar.w * 0.5) * sc), int((bar.bottom() - 2.0) * sc), 10);
         pumpFor(pc, 340);
         clickRect(tmv::synthPresetRect(sp, 0));
         const std::wstring pulled = savedState(p).synth_preset;
         const double       pulled_gain = savedState(p).synth.gain;
         check(pulled.find(L"harness kit") != std::wstring::npos && pulled_gain > 0.60,
               "the bar carried the kit list down, and the top row of the view is \"%hs\" (gain %.2f)",
               u8(pulled).c_str(), pulled_gain);
         check(logHas("synth kit loaded:"), "and that row was answered as a load");

         clickRect(tmv::synthResetRect(sp)); // the standard kit back for what follows
         for (const std::wstring &nm : made)
            tmv::deleteSynthPresetIn(dir, nm);
         check(tmv::listSynthPresetsIn(dir).size() == had,
               "the extra kit files went away again (%zu of %zu left)",
               tmv::listSynthPresetsIn(dir).size(), had);
      }
      clickRect(tmv::synthCloseRect(sp));
      check(logHas("the synth pop-up closed"), "the x of the panel closed the pop-up");
      clickRect(tmv::synthBtnRect(tbar)); // the button is a switch: it opens again
      pumpFor(pc, 240);
      clickRect(tmv::synthCloseRect(sp));
      pumpFor(pc, 260);
   }

   // ---- the `Global vel` knob of the window, at the top (0.16.1) ----
   // The velocity dial left the bottom corner of the VIEWER for the toolbar, because what it
   // scales is no longer one arrange item but every note this plug-in sends out (the VIEWER keeps
   // its own `Clip vel` dial under the roll). It stands at the right hand end of toolbar row 2 -
   // right aligned, at the top of the window - and it starts at x100%: `Global vel x100%` is the
   // notes as the files hold them, and the dial reaches x0% .. x400%. What it does is checked
   // where it leaves: the settings ini carries the value (it is the person's habit, not the
   // song's), and the note output carries the place of every hit as a channel 10 control change.
   {
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 260);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };
      // what one of the two knobs stands at, read out of the settings ini
      auto iniNumber = [&](const char *key) -> double {
         std::vector<uint8_t> ib;
         std::string          txt;
         if (tmv::readFileBytes(opt.settings, ib))
            txt.assign(ib.begin(), ib.end());
         const size_t at = txt.find(key);
         return at == std::string::npos ? -999.0
                                        : std::strtod(txt.c_str() + at + std::strlen(key), nullptr);
      };

      const tmv::Rect bar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::Rect vk = tmv::outVelKnobRect(bar);
      check(vk.y > float(tmv::kToolRow1Y) && vk.y < float(tmv::kToolbarH) && vk.right() <= float(lay_w),
            "the velocity knob stands at the top of the window, inside the toolbar (%.0f, %.0f)",
            double(vk.x), double(vk.y));
      check(tmv::outVelTextRect(bar).right() <= vk.x
                && tmv::libraryReadoutRect(bar).right() <= tmv::outKnobsLeft(bar)
                && tmv::outKnobsBandRect(bar).w < 170.0f,
            "that row wears one dial's band now (%.0f pt wide), and the read-out stops before it",
            double(tmv::outKnobsBandRect(bar).w));
      const double vel_was = iniNumber("vel=");
      check(std::fabs(vel_was - tmv::kOutVelDefault) < 1e-6,
            "the Global vel knob starts at x100%%: vel %.3f (nothing changed)", vel_was);

      // Exactly one arrange item is picked before the dials are turned: the VIEWER has one
      // subject then, which is what the checks further down the run are written against.
      const tmv::PluginState s0 = savedState(p);
      clickRect(tmv::arrangeButtonRect(arrangePaneOnWindow(s0, lay_w, lay_h), tmv::ARR_BTN_ALL));
      uint64_t one = 0;
      for (const tmv::Clip &c : s0.arrangement.clips)
         one = c.id;
      const ClipRect kn_cr = clipRectOnWindow(s0, lay_w, lay_h, one);
      check(kn_cr.ok, "one arrange item can be picked while the knobs are turned (x %.0f, y %.0f)", kn_cr.x, kn_cr.y);
      clickAt(double(kn_cr.x) + kn_cr.w * 0.5, double(kn_cr.y) + kn_cr.h * 0.5);

      // The knob is turned while the arrangement sounds: how hard the notes leave is no
      // reason to send the listener back to the beginning (0.15.4 kept the head for this).
      const tmv::Rect play = tmv::playBtnRect(bar);
      const auto      playingNow = [&]() {
         double v = 0.0;
         if (g_params)
            g_params->get_value(p, kParamPreviewPlay, &v);
         return v > 0.5;
      };
      if (!playingNow())
         clickRect(play); // ▶: the arrangement, from its cursor
      pumpFor(pc, 700);
      const int kept_before = logCount("preview keeps its head");

      const double kKnobPx = (tmv::kOutVelHi - tmv::kOutVelLo) / 160.0; // the dial's own scale: 2.5 % a point
      const int    vkx     = int((vk.x + vk.w * 0.5) * sc);
      const int    vky     = int((vk.y + vk.h * 0.5) * sc);
      dragPointer(win, vkx, vky, vkx, int(vky - 40.0 * sc), 8); // 40 pt = +100 % of the ratio
      pumpFor(pc, 340);
      const double vel_now = iniNumber("vel=");
      check(vel_now > tmv::kOutVelDefault + 1.0 - 0.06 && vel_now <= tmv::kOutVelHi,
            "dragging the Global vel knob up took every note this plug-in sends to x%.0f%% (x%.2f as "
            "hard, ini vel=%.3f)",
            vel_now * 100.0, vel_now, vel_now);
      check(logHas("midi velocity: every note this plug-in sends is"),
            "and the ratio put on the outgoing notes went through the plug-in log");
      check(logCount("preview keeps its head") > kept_before,
            "turning that knob while the arrangement ran left the playhead where it was: %s",
            logWith("preview keeps its head").c_str());

      // the two ends of the dial: x400 % (four times as hard as written) and x0 % (nothing of
      // what this plug-in sends sounds at all). Neither can be passed.
      dragPointer(win, vkx, vky, vkx, int(vky - 60.0 * sc), 8);
      pumpFor(pc, 300);
      dragPointer(win, vkx, vky, vkx, int(vky - 60.0 * sc), 8);
      pumpFor(pc, 300);
      check(std::fabs(iniNumber("vel=") - tmv::kOutVelHi) < 1e-6,
            "the upper end of the Global vel dial is x400%% - four times as hard as written (ini vel=%.3f)",
            iniNumber("vel="));
      dragPointer(win, vkx, vky, vkx, int(vky + (tmv::kOutVelHi - tmv::kOutVelLo) / kKnobPx * sc), 12);
      pumpFor(pc, 300);
      dragPointer(win, vkx, vky, vkx, int(vky + 40.0 * sc), 8);
      pumpFor(pc, 300);
      check(std::fabs(iniNumber("vel=") - tmv::kOutVelLo) < 1e-6,
            "and the lower end is x0%% - nothing this plug-in sends is audible at all (ini vel=%.3f)",
            iniNumber("vel="));

      // back to where it started: the detent at x100 % catches it, which is where the checks
      // that follow hand the window over
      dragPointer(win, vkx, vky, vkx,
                  int(vky - (tmv::kOutVelDefault - tmv::kOutVelLo) / kKnobPx * sc), 10);
      pumpFor(pc, 340);
      check(std::fabs(iniNumber("vel=") - tmv::kOutVelDefault) < 1e-6,
            "and a pull up lands on x100%% again (ini vel=%.3f)", iniNumber("vel="));

      // 1 % steps, and `Shift` over the drag turns it a quarter as far. The key rides on the
      // pointer message, the way a host hands it over.
      const int vup = vky - int(3.0 * sc);
      dragPointer(win, vkx, vky, vkx, vup, 3);
      pumpFor(pc, 300);
      const double vel_plain = iniNumber("vel=");
      check(vel_plain > tmv::kOutVelDefault + 0.03 && vel_plain < tmv::kOutVelDefault + 0.10,
            "a short pull of the Global vel knob is a twentieth: x%.0f%%", vel_plain * 100.0);
      dragPointer(win, vkx, vky, vkx, vup, 3, MK_SHIFT);
      pumpFor(pc, 300);
      const double vel_shift = iniNumber("vel=");
      const double moved     = vel_shift - vel_plain;
      check(moved > 0.004 && moved < 0.045,
            "the same pull with Shift held travels a quarter: x%.0f%% after x%.0f%% (x%.0f%%)",
            vel_shift * 100.0, vel_plain * 100.0, moved * 100.0);
      dragPointer(win, vkx, vky, vkx, int(vky + (vel_shift - tmv::kOutVelDefault) / kKnobPx * sc), 8);
      pumpFor(pc, 300);
      check(std::fabs(iniNumber("vel=") - tmv::kOutVelDefault) < 1e-6,
            "and the knob came back to the strength its files write (vel=%.3f)", iniNumber("vel="));

      // ---- nothing this plug-in sends says where a hit sits (0.16.5) ----
      // The window used to own a `pan` dial on this row, and the VIEWER one for a single
      // arrange item (0.16.3). Both are off the screen, and the numbers they used to set are
      // not applied any more: no channel 10 control change leaves with a note, and a merged
      // file says nothing about panning. The ini line `[midi] pan=` is still read and written
      // back - that is all it does now, so an older settings file keeps its line.
      {
         // how many control changes for panning a merged file this run writes out
         // (0.16.3: COPY hands the same file over now that the EXPORT button is gone)
         auto mergedPanCc = [&]() -> int {
            const int before = logCount("gui: copied to the clipboard: ");
            clickRect(tmv::copyBtnRect(bar));
            pumpFor(pc, 700);
            if (logCount("gui: copied to the clipboard: ") != before + 1)
               return -1;
            const std::string line = logWith("gui: copied to the clipboard: ");
            const size_t      at   = line.find("gui: copied to the clipboard: ");
            if (at == std::string::npos)
               return -1;
            tmv::MidiData merged;
            if (!tmv::parseMidiFile(tmv::wideFromUtf8(line.substr(at + 30)), merged))
               return -1;
            int cc = 0;
            for (const tmv::MidiCtrl &c : merged.ctrls)
               if (c.kind == tmv::MC_CC && c.cc == 10)
                  ++cc;
            return cc;
         };

         check(mergedPanCc() == 0, "a merged file says nothing about panning, dial or no dial");

         // one hit heard on its own: the note still leaves, the place it belongs to does not
         {
            const int       pans_before = pc.r ? pc.r->pan_cc_events : 0;
            const tmv::Rect view        = viewerPaneOnWindow(savedState(p), lay_w, lay_h);
            const int       ons_before  = pc.r ? pc.r->note_ons : 0;
            clickAt(double(view.x) + 30.0, double(view.y + tmv::kViewRulerH) + 110.0); // a key name in the roll
            pumpFor(pc, 600);
            check(pc.r && pc.r->note_ons > ons_before, "that click still sounded one note: %d note-ons",
                  pc.r ? pc.r->note_ons - ons_before : -1);
            check(pc.r && pc.r->pan_cc_events == pans_before,
                  "and the note output says nothing about where it sits: %d CC10 events since the "
                  "click (was %d)",
                  pc.r ? pc.r->pan_cc_events : -1, pans_before);
         }
         check(mergedPanCc() == 0, "and a second merged file still carries no panning at all");
      }

      // ---- the velocity knob over a library pattern that is sounding (0.16.2) ----
      // What was wrong: only an arrangement was asked to keep its playhead when the plan was
      // rebuilt, so a notch of the velocity dial while a single library file ran started that
      // file from its beginning again. The knob changes how hard the notes leave - nothing
      // about the beat the listener stands on.
      {
         if (playingNow()) {
            clickRect(play); // whatever ran, it stops first: a row click cannot take the
            pumpFor(pc, 320); // preview away from an arrangement that is running
         }
         const tmv::PluginState k0 = savedState(p);
         const tmv::Rect        tp = treePaneOnWindow(k0, lay_w, lay_h);
         const double           rows_y = double(tmv::treeRowsTop(tp));
         const int              row_logs = logCount("library row:");
         bool                   have_file = false;
         for (int k = 0; k < 24; ++k) {
            const double y = rows_y + double(k) * double(tmv::kRowH) + double(tmv::kRowH) * 0.5;
            if (y > double(tp.bottom()) - 6.0)
               break;
            clickAt(double(tp.x) + 60.0, y);
            if (logCount("library row:") > row_logs) {
               have_file = true;
               break;
            }
         }
         check(have_file, "a library pattern row is picked, so ▶ takes that file");
         if (!playingNow())
            clickRect(play);
         pumpFor(pc, 900);
         check(logWith("preview plan:").find("(source 1,") != std::string::npos,
               "the preview runs on the library file: %s", logWith("preview plan:").c_str());
         const int keeps = logCount("preview keeps its head");
         dragPointer(win, vkx, vky, vkx, int(vky - 8.0 * sc), 4); // +20 % of the ratio
         pumpFor(pc, 320);
         check(logCount("preview keeps its head") > keeps,
               "turning the Global vel knob while that file ran left its playhead where it was: %s",
               logWith("preview keeps its head").c_str());
         check(logWith("preview plan:").find("(source 1,") != std::string::npos,
               "and the file is still the subject of the plan: %s", logWith("preview plan:").c_str());
         dragPointer(win, vkx, vky, vkx, int(vky + 8.0 * sc), 4); // the knob back onto its detent
         pumpFor(pc, 300);
         check(std::fabs(iniNumber("vel=") - tmv::kOutVelDefault) < 1e-6,
               "and the Global vel knob stands at x100%% again (vel=%.3f)", iniNumber("vel="));
         // the VIEWER back on one arrange item, as the checks further down are written against
         const tmv::PluginState k1 = savedState(p);
         uint64_t               newest = 0;
         for (const tmv::Clip &c : k1.arrangement.clips)
            if (c.id > newest)
               newest = c.id;
         const ClipRect kc = clipRectOnWindow(k1, lay_w, lay_h, newest);
         if (kc.ok)
            clickAt(kc.x + kc.w * 0.5, kc.y + kc.h * 0.5);
         pumpFor(pc, 260);
      }

      if (playingNow())
         clickRect(play); // ▶ once more: stopped, as the checks below expect
      pumpFor(pc, 300);
   }

   // ---- the VIEWER's own pair of dials, and the double press that hands a value
   //      back (both new in 0.16.3) -------------------------------------------------
   // The two dials under the roll work on the one arrange item the roll shows: the strength
   // of its hits and the width of their places. Nothing else in the arrange area moves with
   // them, and a double press on a control that is set by dragging gives back the value this
   // build started life with - x100% on a dial, "auto" on the tempo. Nothing here is judged
   // by pixels: the project state, the settings ini and the log decide.
   {
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 250);
      };
      auto dblAt = [&](const tmv::Rect &r) {
         doubleClickAt(win, int((double(r.x) + r.w * 0.5) * sc), int((double(r.y) + r.h * 0.5) * sc));
         pumpFor(pc, 320);
      };
      auto turnUp = [&](const tmv::Rect &k, double points) {
         const int cx = int((double(k.x) + k.w * 0.5) * sc);
         const int cy = int((double(k.y) + k.h * 0.5) * sc);
         dragPointer(win, cx, cy, cx, int(double(cy) - points * sc), 8);
         pumpFor(pc, 340);
      };
      const auto ratioOf = [&](uint64_t id, bool pan) -> double {
         const tmv::PluginState s = savedState(p);
         const tmv::Clip       *c = s.arrangement.find(id);
         return c ? (pan ? c->pan_spread : c->vel_scale) : -999.0;
      };
      // what one of the window's own knobs stands at, read out of the settings ini
      const auto iniOf = [&](const char *key) -> double {
         std::vector<uint8_t> ib;
         std::string          txt;
         if (tmv::readFileBytes(opt.settings, ib))
            txt.assign(ib.begin(), ib.end());
         const size_t at = txt.find(key);
         return at == std::string::npos ? -999.0
                                        : std::strtod(txt.c_str() + at + std::strlen(key), nullptr);
      };

      if (pc.r)
         pc.r->pushParam(kParamPreviewPlay, 0.0); // nothing may be sounding below
      pumpFor(pc, 300);

      const tmv::Rect        bar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::PluginState s6 = savedState(p);
      std::vector<uint64_t>  ids;
      for (const tmv::Clip &c : s6.arrangement.clips)
         ids.push_back(c.id);
      check(ids.size() >= 2, "there are %zu arrange items for the VIEWER's dials to work on", ids.size());
      if (ids.size() >= 2) {
         const uint64_t shown = ids.back();
         const uint64_t other = ids[ids.size() - 2];
         const ClipRect cr    = clipRectOnWindow(s6, lay_w, lay_h, shown);
         check(cr.ok, "the item the dials work on is reachable in the ARRANGE view");
         if (cr.ok)
            clickAt(double(cr.x) + cr.w * 0.5, double(cr.y) + cr.h * 0.5);

         const tmv::Rect view = viewerPaneOnWindow(savedState(p), lay_w, lay_h);
         const tmv::Rect vk   = tmv::viewerVelKnobRect(view);
         check(vk.w >= 12.0f && vk.h >= 12.0f && view.contains(vk.x, vk.y)
                   && view.contains(vk.right(), vk.bottom()),
               "the VIEWER carries a vel dial of its own inside the pane (%.0fx%.0f at %.0f,%.0f)", double(vk.w),
               double(vk.h), double(vk.x), double(vk.y));
         // The panning dial that stood to its left (0.16.3 - 0.16.4) is gone: this one dial owns
         // the corner of the pane by itself.
         check(view.right() - double(vk.right()) < 10.0,
               "and it stands alone at the pane's right hand end (%.0f pt from the edge)",
               view.right() - double(vk.right()));

         check(ratioOf(shown, false) == 1.0 && ratioOf(other, false) == 1.0,
               "both items play at the strength their files write (x%.2f / x%.2f)", ratioOf(shown, false),
               ratioOf(other, false));
         turnUp(vk, 30.0);
         check(ratioOf(shown, false) > 1.05, "turning that dial up took the shown item to x%.2f",
               ratioOf(shown, false));
         check(ratioOf(other, false) == 1.0, "while the other item kept its own strength (x%.2f)",
               ratioOf(other, false));
         check(logHas("clip velocity: item"), "the item's own strength was logged: %s",
               logWith("clip velocity:").c_str());
         // Nothing on screen asks for a panning ratio any more, so the number the project state
         // still carries for an item stays at the kit's own width (x1.00).
         check(ratioOf(shown, true) == 1.0 && ratioOf(other, true) == 1.0,
               "and neither item carries a panning ratio (x%.2f / x%.2f): no dial sets one",
               ratioOf(shown, true), ratioOf(other, true));

         dblAt(vk);
         check(ratioOf(shown, false) == 1.0, "a double press gave the item's untouched strength back (x%.2f)",
               ratioOf(shown, false));
         check(logCount("the arrange item went back to its default") >= 1,
               "and the VIEWER's dial said it went back (%d lines)",
               logCount("the arrange item went back to its default"));

         // 0.16.4: the same way back, asked of the control. A right click on a dial puts one
         // command on the screen, and that command hands the untouched value back - the way
         // that also works in a host which keeps the second press of a double click for itself.
         const auto rightAt = [&](double lx, double ly) {
            const int cx = int(lx * sc), cy = int(ly * sc);
            postClick(win, WM_MOUSEMOVE, cx, cy, 0);
            pumpFor(pc, 60);
            postClick(win, WM_RBUTTONDOWN, cx, cy, MK_RBUTTON);
            pumpFor(pc, 120);
            postClick(win, WM_RBUTTONUP, cx, cy, 0);
            pumpFor(pc, 260);
         };
         turnUp(vk, 30.0);
         check(ratioOf(shown, false) > 1.05, "that dial was turned away from its middle again (x%.2f)",
               ratioOf(shown, false));
         const int kn_logs = logCount("the knob menu opened for");
         rightAt(double(vk.x) + vk.w * 0.5, double(vk.y) + vk.h * 0.5);
         check(logCount("the knob menu opened for") == kn_logs + 1,
               "a right click on a knob opens a menu of its own: %s",
               logWith("the knob menu opened for").c_str());
         const tmv::Rect win_rect{0.0f, 0.0f, float(lay_w), float(lay_h)};
         const tmv::Rect kmenu =
             tmv::contextMenuRect(float(vk.x) + vk.w * 0.5f + 3.0f, float(vk.y) + vk.h * 0.5f + 3.0f,
                                  tmv::KNOB_MENU_COUNT, win_rect);
         const tmv::Rect krow = tmv::contextMenuItemRect(kmenu, tmv::KNOB_MENU_DEFAULT);
         check(krow.w > 100.0f && krow.h > 12.0f, "and that menu carries a row of its own (%.0fx%.0f at %.0f,%.0f)",
               double(krow.w), double(krow.h), double(krow.x), double(krow.y));
         const int back_logs = logCount("went back to its default");
         clickAt(double(krow.x) + krow.w * 0.5, double(krow.y) + krow.h * 0.5);
         pumpFor(pc, 460);
         check(ratioOf(shown, false) == 1.0, "\"Reset To Default\" gave the item's strength back (x%.2f)",
               ratioOf(shown, false));
         check(logCount("went back to its default") == back_logs + 1, "and the control said so: %s",
               logWith("went back to its default").c_str());
         check(logCount("the knob menu opened for") == kn_logs + 1,
               "the menu closed with its command, it did not open again (%d openings since)",
               logCount("the knob menu opened for") - kn_logs);
      }

      // the window's own pair at the top of the toolbar, and the tempo read-out
      {
         const double vel_was = iniOf("vel=");
         const double pan_was = iniOf("pan=");
         turnUp(tmv::outVelKnobRect(bar), 20.0);
         check(iniOf("vel=") > vel_was + 0.05,
               "the window's Global vel knob was turned away from x100%% (%.3f)", iniOf("vel="));
         check(std::fabs(iniOf("pan=") - pan_was) < 1e-9,
               "and the row has no panning dial to turn with it: the ini's number stands put (%.3f)",
               iniOf("pan="));
         dblAt(tmv::outVelKnobRect(bar));
         check(std::fabs(iniOf("vel=") - tmv::kOutVelDefault) < 1e-6,
               "and a double press put that dial back at x100%% (%.3f)", iniOf("vel="));
      }

      // ---- a library row heard with two presses (0.16.3): the row used to be
      //      pressed twice to place the pattern, which is what "+ place", the drag
      //      into the ARRANGE view and a double click inside the VIEWER still do
      {
         if (pc.r)
            pc.r->pushParam(kParamPreviewPlay, 0.0);
         pumpFor(pc, 320);
         const tmv::PluginState s7 = savedState(p);
         const tmv::Rect        tp = treePaneOnWindow(s7, lay_w, lay_h);
         const double           rows_y = double(tmv::treeRowsTop(tp));
         const size_t           clips_before = s7.arrangement.clips.size();
         const int              plays_before = logCount("a library pattern is played from its beginning");
         bool                   heard = false;
         for (int k = 0; k < 24 && !heard; ++k) {
            const double y = rows_y + double(k) * double(tmv::kRowH) + double(tmv::kRowH) * 0.5;
            if (y > double(tp.bottom()) - 6.0)
               break;
            const int cx = int((double(tp.x) + 60.0) * sc);
            const int cy = int(y * sc);
            postClick(win, WM_MOUSEMOVE, cx, cy, 0);
            pumpFor(pc, 60);
            doubleClickAt(win, cx, cy);
            pumpFor(pc, 420);
            heard = logCount("a library pattern is played from its beginning") > plays_before;
         }
         check(heard, "two presses on a row of the LIBRARY pane heard that pattern");
         if (heard) {
            check(logWith("preview plan:").find("(source 1,") != std::string::npos,
                  "and the plan runs on that one file: %s", logWith("preview plan:").c_str());
            double playing = 0.0;
            if (g_params)
               g_params->get_value(p, kParamPreviewPlay, &playing);
            check(playing > 0.5, "with the preview running (%.1f)", playing);
            const size_t clips_after = savedState(p).arrangement.clips.size();
            check(clips_after == clips_before,
                  "and the second press placed nothing in the arrange area (%zu items, was %zu)", clips_after,
                  clips_before);
         }
      }

      // ---- a host that never says the double word (0.16.4) ------------------
      // Two plain presses at one place, each let go without moving, inside the system's
      // double-click time: this window reads them as the double click the host kept for
      // itself, and the pattern sounds. This is the case that left a library row mute and a
      // knob's double press without an answer.
      {
         if (pc.r)
            pc.r->pushParam(kParamPreviewPlay, 0.0);
         pumpFor(pc, 340);
         const tmv::PluginState s7b    = savedState(p);
         const tmv::Rect        tp     = treePaneOnWindow(s7b, lay_w, lay_h);
         const double           rows_y = double(tmv::treeRowsTop(tp));
         const int              heard_b = logCount("a library pattern is played from its beginning");
         bool                   plain_twice = false;
         for (int k = 0; k < 24 && !plain_twice; ++k) {
            const double y = rows_y + double(k) * double(tmv::kRowH) + double(tmv::kRowH) * 0.5;
            if (y > double(tp.bottom()) - 6.0)
               break;
            const int cx = int((double(tp.x) + 60.0) * sc);
            const int cy = int(y * sc);
            postClick(win, WM_MOUSEMOVE, cx, cy, 0);
            pumpFor(pc, 40);
            postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
            pumpFor(pc, 40);
            postClick(win, WM_LBUTTONUP, cx, cy, 0);
            pumpFor(pc, 40); // far inside the double-click time, and no WM_LBUTTONDBLCLK
            postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
            pumpFor(pc, 40);
            postClick(win, WM_LBUTTONUP, cx, cy, 0);
            pumpFor(pc, 460);
            plain_twice = logCount("a library pattern is played from its beginning") > heard_b;
         }
         check(plain_twice, "two plain presses at a row hear it, with no double message sent: %s",
               logWith("a library pattern is played from its beginning").c_str());
         if (pc.r)
            pc.r->pushParam(kParamPreviewPlay, 0.0);
         pumpFor(pc, 320);
      }

      // ---- the strip above the roll: point at a bar, the pattern plays from there
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };
      {
         const tmv::PluginState s8  = savedState(p);
         const tmv::Rect        view  = viewerPaneOnWindow(s8, lay_w, lay_h);
         const float            ihem  = tmv::viewerInfoH(s8.note_map.count() > 0);
         const tmv::Rect        strip = tmv::viewerRulerRect(view, ihem);
         check(strip.w > 120.0f && strip.h >= 14.0f
                   && strip.y >= view.y + float(tmv::kHeaderH) + tmv::kViewInfoH - 1e-3f
                   && strip.bottom() <= view.bottom(),
               "the VIEWER carries a bar strip under its words, above the roll (%.0fx%.0f at %.0f,%.0f)",
               double(strip.w), double(strip.h), double(strip.x), double(strip.y));

         // "gui: the viewer ruler played from pattern beat 3.00 (arrange beat 11.00, item 7)"
         const auto seekBeat = [](const std::string &line) -> double {
            const size_t at = line.find("beat ");
            return at == std::string::npos ? -1.0 : std::strtod(line.c_str() + at + 5, nullptr);
         };
         const int ruler_logs = logCount("the viewer ruler played");
         clickAt(double(strip.x) + strip.w * 0.30, double(strip.y) + strip.h * 0.5);
         pumpFor(pc, 420);
         check(logCount("the viewer ruler played") == ruler_logs + 1,
               "a press in that strip asked for the pattern from the bar that was pointed at: %s",
               logWith("the viewer ruler played").c_str());
         const double beat_low = seekBeat(logWith("the viewer ruler played"));
         clickAt(double(strip.x) + strip.w * 0.70, double(strip.y) + strip.h * 0.5);
         pumpFor(pc, 420);
         const double beat_high = seekBeat(logWith("the viewer ruler played"));
         check(beat_low >= 0.0 && beat_high > beat_low,
               "further right in the strip is later in the pattern (beat %.2f, then %.2f)", beat_low, beat_high);
         check(logHas("preview: asked to play from beat"), "and the audio side was told where to start: %s",
               logWith("asked to play from beat").c_str());
         double playing = 0.0;
         if (g_params)
            g_params->get_value(p, kParamPreviewPlay, &playing);
         check(playing > 0.5, "the strip started what the roll shows (%.1f)", playing);

         // ---- the strip catches the press on the roll's grid, and that grid is
         //      switchable without an edit being open (0.16.4) -----------------
         const bool on_before = savedState(p).roll_snap_on;
         clickRect(tmv::viewerSnapRect(view));
         pumpFor(pc, 340);
         check(savedState(p).roll_snap_on != on_before,
               "the VIEWER's \"snap\" answers while nothing is being edited (on was %.0f, now %.0f)",
               on_before ? 1.0 : 0.0, savedState(p).roll_snap_on ? 1.0 : 0.0);
         for (int i = 0; i < 8 && savedState(p).roll_snap_div != 0; ++i) {
            clickRect(tmv::viewerSnapDivRect(view));
            pumpFor(pc, 220);
         }
         check(savedState(p).roll_snap_on && savedState(p).roll_snap_div == 0,
               "and the button beside it walks to the bar grid (on %.0f, div %d)",
               savedState(p).roll_snap_on ? 1.0 : 0.0, savedState(p).roll_snap_div);

         // Two presses a little apart inside the strip: on the bar grid both land on the same
         // place, with the grid off each lands where the pointer stood.
         const double strip_y = double(strip.y) + strip.h * 0.5;
         const double x_left  = double(strip.x) + strip.w * 0.30;
         const double x_near  = double(strip.x) + strip.w * 0.33;
         clickAt(x_left, strip_y);
         pumpFor(pc, 420);
         const double grid_a = seekBeat(logWith("the viewer ruler played"));
         clickAt(x_near, strip_y);
         pumpFor(pc, 420);
         const double grid_b = seekBeat(logWith("the viewer ruler played"));
         const double bar_a  = std::floor(grid_a / 4.0 + 0.5) * 4.0;
         const double bar_b  = std::floor(grid_b / 4.0 + 0.5) * 4.0;
         check(grid_a >= 0.0 && std::fabs(grid_a - bar_a) < 1e-6 && std::fabs(grid_b - bar_b) < 1e-6
                   && grid_b >= grid_a,
               "on the bar grid every press of the strip lands on a bar line (beats %.2f and %.2f)", grid_a, grid_b);

         clickRect(tmv::viewerSnapRect(view)); // the grid off, without an edit open
         pumpFor(pc, 340);
         check(!savedState(p).roll_snap_on, "\"snap\" answers a second press and lets go again");
         clickAt(x_left, strip_y);
         pumpFor(pc, 420);
         const double free_a = seekBeat(logWith("the viewer ruler played"));
         clickAt(x_near, strip_y);
         pumpFor(pc, 420);
         const double free_b = seekBeat(logWith("the viewer ruler played"));
         check(free_a >= 0.0 && free_b > free_a + 0.05,
               "with the grid off the strip answers exactly where it was pressed (%.2f -> %.2f)", free_a, free_b);
         clickRect(tmv::viewerSnapRect(view)); // the grid back on for the checks that follow
         pumpFor(pc, 300);
      }

      // ---- a mapping rule while a pattern sounds: the listener stays where it is
      // (0.16.3). The note map belongs to the sound, so a rule is applied by building the
      // plan again - and that rebuild used to send the playhead back to the start of the
      // file. Nothing about the beat the ear stands on changed.
      {
         const int              keeps_before = logCount("preview keeps its head");
         const tmv::PluginState s9           = savedState(p);
         const tmv::Rect        tree         = treePaneOnWindow(s9, lay_w, lay_h);
         clickRect(tmv::treeTabRect(tree, 1)); // the NOTE MAP tab
         pumpFor(pc, 320);
         const int rules_before = int(savedState(p).note_map.count());
         clickRect(tmv::mapAddRect(tree)); // one rule
         pumpFor(pc, 460);
         const int rules_after = int(savedState(p).note_map.count());
         check(rules_after == rules_before + 1, "one press of \"+ rule\" added a rule (%d, was %d)", rules_after,
               rules_before);
         check(logCount("preview keeps its head") > keeps_before,
               "while that pattern sounded, so the listener kept the beat it stood on: %s",
               logWith("preview keeps its head").c_str());
         clickRect(tmv::treeTabRect(tree, 0)); // the LIBRARY tab back
         if (pc.r)
            pc.r->pushParam(kParamPreviewPlay, 0.0);
         pumpFor(pc, 320);
      }
   }

   // ---- the toolbar rows keep their own room ---------------------------------
   // What was wrong: row 1 and row 2 were drawn into one another. A group wears a band that
   // reaches 4 points past its buttons, a separator line reaches as far, and the knob of the
   // built-in synth stands taller than the row it belongs to - so spacing the rows by their bare
   // button boxes left the band of row 2 over the buttons of row 1 and the read-out line under
   // the band. Every row is measured here by what it **occupies**, and none of it may reach the
   // next row's own band.
   {
      const tmv::Rect tbar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::Rect r1_band = tmv::toolGroupRect(tmv::playBtnRect(tbar), tmv::settingsBtnRect(tbar));
      const tmv::Rect r1_sep  = tmv::toolSepRect(tmv::playBtnRect(tbar));
      const tmv::Rect r2_knob = tmv::synthGainRect(tbar);
      const tmv::Rect r2_band = tmv::toolGroupRect(r2_knob, tmv::synthBtnRect(tbar));
      const tmv::Rect r2_sep  = tmv::toolRow2SepRect(tbar);
      const tmv::Rect r2_read = tmv::libraryReadoutRect(tbar);
      const tmv::Rect r3_box  = tmv::exportPathRect(tbar);

      check(tmv::toolTitleRuleRect(tbar).bottom() <= r1_band.y,
            "the hairline under the title line stays above the first row (rule %.0f, band %.0f)",
            double(tmv::toolTitleRuleRect(tbar).bottom()), double(r1_band.y));
      check(r1_band.bottom() <= r2_band.y && r1_sep.bottom() <= r2_band.y,
            "the bands and separators of row 1 stop above row 2 (row 1 ends %.0f, row 2 begins %.0f)",
            double(r1_band.bottom()), double(r2_band.y));
      check(tmv::tempoDownRect(tbar).y >= r1_band.bottom() && tmv::colorSwatchRect(tbar, 0).y >= r1_band.bottom(),
            "the tempo buttons and the clip colours of row 2 start below row 1 (%.0f / %.0f against %.0f)",
            double(tmv::tempoDownRect(tbar).y), double(tmv::colorSwatchRect(tbar, 0).y), double(r1_band.bottom()));
      check(r2_knob.bottom() <= r3_box.y && r2_band.bottom() <= r3_box.y && r2_sep.bottom() <= r3_box.y,
            "the knob, the band and the separator of the synth group stay above the read-out line "
            "(%.0f / %.0f / %.0f against %.0f)",
            double(r2_knob.bottom()), double(r2_band.bottom()), double(r2_sep.bottom()), double(r3_box.y));
      check(r2_read.y >= r2_band.y && r2_read.bottom() <= r2_band.bottom(),
            "the library read-out sits inside the room row 2 has (%.0f .. %.0f in %.0f .. %.0f)",
            double(r2_read.y), double(r2_read.bottom()), double(r2_band.y), double(r2_band.bottom()));
      check(r3_box.bottom() <= float(tmv::kToolRow4Y),
            "the read-out line ends above the guidance line (%.0f against %.0f)", double(r3_box.bottom()),
            double(tmv::kToolRow4Y));
      check(float(tmv::kToolRow4Y + tmv::kToolRow4H) <= tmv::kToolbarH,
            "the last row of the toolbar ends inside the toolbar itself (%.0f of %.0f)",
            double(tmv::kToolRow4Y + tmv::kToolRow4H), double(tmv::kToolbarH));
   }

   // ---- the colours of the window are a setting, and a named preset ---------
   {
      const tmv::Rect tbar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::Rect wrect{0.0f, 0.0f, float(lay_w), float(lay_h)};
      const tmv::Rect panel = tmv::settingsPanelRect(wrect);
      const tmv::Rect cp    = tmv::colourPanelRect(wrect);
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 260);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };

      // SETTINGS moved up out of the last row, and the groups of a row are set apart
      check(tmv::settingsBtnRect(tbar).bottom() <= float(tmv::kToolRow1Y + tmv::kToolRow1H) + 1.0f,
            "SETTINGS sits on the first toolbar row (y %.0f)", double(tmv::settingsBtnRect(tbar).y));
      check(tmv::kToolSepGap > 2.0f * tmv::kToolIntraGap,
            "the gap between two toolbar groups is wider than inside one (%.0f against %.0f)", double(tmv::kToolSepGap),
            double(tmv::kToolIntraGap));

      clickRect(tmv::settingsBtnRect(tbar));
      check(logHas("the settings pop-up opened"), "the SETTINGS button of row 1 opens the pop-up");
      clickRect(tmv::settingsBtnRect(panel, 3, 3)); // "colours..." (the scheme is row 3)
      check(logHas("the colour editor opened"), "\"colours...\" opens the colour editor on top of it");

      // What a click on a colour actually lands on, not only that something was logged:
      // the big chip walks its slot through the ramp, and every swatch takes the very
      // candidate it shows. The colour that came out is read back from the log line the
      // click writes, and compared with the ramp the editor itself paints from.
      auto lastColour = [] {
         const std::string line = logWith("gui: colour background set to ");
         const size_t      at   = line.find("set to ");
         if (at == std::string::npos)
            return std::string();
         std::string hex = line.substr(at + 7);
         const size_t cut = hex.find_first_of(" )");
         if (cut != std::string::npos)
            hex.resize(cut);
         return hex;
      };
      const std::vector<uint32_t> &ramp = tmv::themeCandidates(tmv::TH_BG);
      check(ramp.size() >= 5, "the background slot has a ramp of candidates to walk (%zu colours)", ramp.size());

      clickRect(tmv::colourChipRect(cp, tmv::TH_BG));
      const std::string c1 = lastColour();
      check(logHas("cycles the candidates"), "a click on a chip took that slot to its next candidate colour");
      clickRect(tmv::colourChipRect(cp, tmv::TH_BG));
      const std::string c2 = lastColour();
      int at1 = -1;
      for (size_t i = 0; i < ramp.size(); ++i)
         if (u8(tmv::themeColourText(ramp[i])) == c1)
            at1 = int(i);
      const std::string want2 = u8(tmv::themeColourText(ramp[size_t((at1 + 1) % int(ramp.size()))]));
      check(at1 >= 0 && !c2.empty() && c1 != c2 && c2 == want2,
            "the chip of a slot really moves it on to the next candidate (%s -> %s, expected %s)", c1.c_str(),
            c2.c_str(), want2.c_str());
      clickRect(tmv::colourSwatchRect(cp, tmv::TH_BG, 3));
      const std::string c3    = lastColour();
      const std::string want3 = u8(tmv::themeColourText(ramp[3]));
      check(c3 == want3, "and a click on a candidate swatch takes exactly that colour (%s, expected %s)", c3.c_str(),
            want3.c_str());

      // Not only the first seven: every candidate the row carries is painted and can be clicked
      // (0.15.3). The ramp of the background slot is the widest of them all, so the colours past
      // the seventh are what used to be missing from the editor.
      bool every_candidate = true;
      int  later_checked   = 0;
      for (size_t i = 4; i < ramp.size(); ++i) {
         clickRect(tmv::colourSwatchRect(cp, tmv::TH_BG, int(i)));
         if (lastColour() != u8(tmv::themeColourText(ramp[i])))
            every_candidate = false;
         ++later_checked;
      }
      check(every_candidate,
            "and each of the %d further candidates of that row takes exactly its own colour", later_checked);
      bool candidates_clear = true;
      for (int slot = 0; slot < tmv::themeSlotCount(); ++slot) {
         const std::vector<uint32_t> &row_ramp = tmv::themeCandidates(slot);
         for (size_t i = 0; i < row_ramp.size(); ++i) {
            const tmv::Rect sw = tmv::colourSwatchRect(cp, slot, int(i));
            if (sw.right() > tmv::colourPickRect(cp, slot).x || sw.x < tmv::colourSlotNameRect(cp, slot).right())
               candidates_clear = false;
         }
      }
      check(candidates_clear, "and every one of those swatches stays inside its row, clear of the buttons");

      // Not only the first row: the editor lies on top of the settings pop-up that opened
      // it, and the buttons of that pop-up hide underneath several of the colour rows. A
      // row that let one of those answer instead of its own chip could not be changed at
      // all - which is how "the colours cannot be picked" looks from the outside. So every
      // slot gets clicked, and the click has to land on the chip of that row.
      //
      // A short window is the other half of that: the panel shrinks with it, so the rows
      // do too. They may never shrink below what a click can aim at, and the hit boxes
      // (which the painter registers, not the painted chips) carry the whole row.
      const tmv::Rect short_win{0.0f, 0.0f, 700.0f, 420.0f};
      const tmv::Rect sp    = tmv::colourPanelRect(short_win);
      const float     pitch = tmv::colourRowPitch(sp);
      check(pitch >= 10.0f, "a short window still gives every colour row a pitch a click can land on (%.1f px)",
            double(pitch));
      check(tmv::colourRowRect(sp, tmv::themeSlotCount() - 1).bottom() <= tmv::colourPresetTop(sp) + 1.0f,
            "and those rows stop above the saved schemes instead of running into them (%.0f against %.0f)",
            double(tmv::colourRowRect(sp, tmv::themeSlotCount() - 1).bottom()), double(tmv::colourPresetTop(sp)));
      check(tmv::colourChipHitRect(sp, 3).h >= 10.0f && tmv::colourSwatchHitRect(sp, 3, 2).h >= 10.0f,
            "the chip and the candidates of such a row keep a row sized hit box (%.1f / %.1f px)",
            double(tmv::colourChipHitRect(sp, 3).h), double(tmv::colourSwatchHitRect(sp, 3, 2).h));

      // "any colour..." opens the system's picker for one row. It is not clicked here - a
      // modal dialog would stop the run - so what is checked is that every row carries the
      // button, that it is aimed at, and that it never lands on top of another control.
      auto overlaps = [](const tmv::Rect &a, const tmv::Rect &b) {
         return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
      };
      bool pick_fits = true, pick_clear = true;
      for (int slot = 0; slot < tmv::themeSlotCount(); ++slot) {
         const tmv::Rect pk = tmv::colourPickRect(sp, slot);
         if (pk.h < 8.0f || pk.w < 20.0f || pk.right() > sp.right())
            pick_fits = false;
         if (overlaps(pk, tmv::colourChipRect(sp, slot)) || overlaps(pk, tmv::colourSwatchRect(sp, slot, 6))
             || overlaps(pk, tmv::colourStepRect(sp, slot, 0)) || overlaps(pk, tmv::colourStepRect(sp, slot, 1)))
            pick_clear = false;
         if (tmv::colourPickHitRect(sp, slot).h < 8.0f)
            pick_fits = false;
      }
      check(pick_fits, "every colour row carries an \"any colour...\" button of a size one can aim at");
      check(pick_clear, "and it stands clear of the chip, the candidates and the - / + of its row");
      int rows_answered = 0, chips_hit = 0;
      for (int slot = 0; slot < tmv::themeSlotCount(); ++slot) {
         const std::string nm(tmv::themeSlotNames()[slot]);
         const std::string seen = "gui: colour " + nm + " set to";
         const int         was  = logCount(seen.c_str());
         clickRect(tmv::colourChipRect(cp, slot));
         if (logCount(seen.c_str()) > was)
            ++rows_answered;
         if (logWith("gui: pressed").find("pressed colour chip") != std::string::npos)
            ++chips_hit;
      }
      check(rows_answered == tmv::themeSlotCount(), "the chip of every colour row changes that row (%d of %d rows)",
            rows_answered, tmv::themeSlotCount());
      check(chips_hit == tmv::themeSlotCount(),
            "and every one of those clicks landed on the chip, not on a widget hiding under the panel (%d of %d)",
            chips_hit, tmv::themeSlotCount());

      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_colours");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the colour editor was captured to %s", u8(cc.file).c_str());
         check(cc.shot.distinct > 24 && cc.shot.black < 0.03,
               "the colour editor paints chips for every slot (%d colours, black share %.3f)", cc.shot.distinct,
               cc.shot.black);
      }
      clickRect(tmv::colourStepRect(cp, tmv::TH_BG, 1)); // and one step lighter by "- / +"
      clickRect(tmv::colourNameFieldRect(cp));
      for (WCHAR ch : std::wstring(L"harness scheme"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 320);
      PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
      pumpFor(pc, 480);
      check(logHas("colour scheme saved: harness scheme"), "the set of colours was saved under the typed name");
      check(savedState(p).theme_name == L"harness scheme", "the project names that scheme now (%hs)",
            u8(savedState(p).theme_name).c_str());

      clickRect(tmv::colourCloseRect(cp)); // the editor closes back onto the settings pop-up
      check(logHas("the colour editor closed"), "and the x of the editor closes it");
      clickRect(tmv::settingsBtnRect(panel, 3, 0)); // "Default"
      check(logHas("the colour scheme went back to the standard one"), "\"Default\" put the shipped colours back");
      check(savedState(p).theme_name == L"Default", "and the project says Default again (%hs)",
            u8(savedState(p).theme_name).c_str());

      // a saved scheme is called up by name, straight in the row's box
      clickRect(tmv::settingsFieldRect(panel, 3));
      for (WCHAR ch : std::wstring(L"harness scheme"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 320);
      PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
      pumpFor(pc, 480);
      check(logHas("the colour scheme \"harness scheme\" was pulled in"), "typing a saved name called that scheme up");
      check(savedState(p).theme_name == L"harness scheme", "and the window is painted with it (%hs)",
            u8(savedState(p).theme_name).c_str());

      // the ini keeps that name as well: a plug-in instance that is given no project
      // state opens looking the way the last session left it
      {
         std::vector<uint8_t> ib;
         std::string          txt;
         if (tmv::readFileBytes(opt.settings, ib) && !ib.empty())
            txt.assign(ib.begin(), ib.end());
         check(txt.find("scheme=harness scheme") != std::string::npos,
               "the settings ini holds the scheme this session picked (%d bytes in)", int(txt.size()));
      }

      // ... and the file goes away again, so the run leaves nothing behind - the question
      // answered OK, and the colour editor still standing behind it (0.16.1)
      clickRect(tmv::settingsBtnRect(panel, 3, 3));
      const int schemes_before = logCount("was removed");
      clickRect(tmv::colourPresetDelRect(cp, 1));
      check(logCount("was removed") == schemes_before, "\"x\" of a scheme row only asked - the file is still there");
      const tmv::Rect ask = tmv::confirmPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h)});
      clickRect(tmv::confirmOkRect(ask));
      check(logHas("the colour scheme \"harness scheme\" was removed"), "\"OK\" removed that scheme file");
      check(savedState(p).theme_name == L"Default", "and the colours fell back on Default (%hs)",
            u8(savedState(p).theme_name).c_str());

      // ---- the saved schemes list can be held by its own bar (0.15.2) ------
      // The scheme list of the colour editor sat below the colour rows with a bar painted
      // beside it and nothing behind that bar: a folder full of schemes was only as reachable
      // as the wheel happened to make it. The bar carries the list now.
      {
         const std::wstring              dir  = tmv::themePresetDir();
         const size_t                    had  = tmv::listThemePresetsIn(dir).size();
         std::vector<std::wstring>       made;
         for (int i = 0; i < 14; ++i) {
            wchar_t    nm[40];
            ezSwprintf(nm, 40, L"harness shade %02d", i);
            tmv::Theme t = tmv::standardTheme();
            t.c[tmv::TH_BG] = 0x101820FFu + uint32_t(i) * 0x00010100u;
            if (tmv::saveThemePresetTo(dir, nm, t))
               made.push_back(nm);
         }
         check(made.size() == 14, "fourteen saved schemes were laid out in the scheme folder (%zu)", made.size());
         clickRect(tmv::colourCloseRect(cp));
         pumpFor(pc, 220);
         clickRect(tmv::settingsBtnRect(panel, 3, 3)); // the editor again: the folder is read afresh
         pumpFor(pc, 360);

         const tmv::Rect bar = tmv::colourPresetBarTrackRect(cp);
         check(bar.w > 3.0f && bar.h > 20.0f, "the saved schemes list keeps a column for its bar (%.0fx%.0f)",
               double(bar.w), double(bar.h));
         check(tmv::colourPresetRect(cp, 0).right() <= bar.x + 1.0f,
               "a scheme row stops where that bar begins, so the bar can be hit (%.0f / %.0f)",
               double(tmv::colourPresetRect(cp, 0).right()), double(bar.x));

         dragPointer(win, int((bar.x + bar.w * 0.5) * sc), int((bar.y + 2.0) * sc),
                     int((bar.x + bar.w * 0.5) * sc), int((bar.bottom() - 2.0) * sc), 10);
         pumpFor(pc, 340);
         clickRect(tmv::colourPresetRect(cp, 0));
         const std::wstring pulled = savedState(p).theme_name;
         check(pulled.find(L"harness shade") != std::wstring::npos && pulled > L"harness shade 09",
               "the bar carried the scheme list down, and the top row of the view is \"%hs\"",
               u8(pulled).c_str());

         // the editor goes back onto the settings pop-up, whose "Default" then puts the shipped
         // colours back (the editor itself covers that row, so it is closed first)
         clickRect(tmv::colourCloseRect(cp));
         pumpFor(pc, 320);
         clickRect(tmv::settingsBtnRect(panel, 3, 0)); // the shipped colours back
         check(savedState(p).theme_name == L"Default", "and the scheme was put back (%hs)",
               u8(savedState(p).theme_name).c_str());
         for (const std::wstring &nm : made)
            tmv::deleteThemePresetIn(dir, nm);
         check(tmv::listThemePresetsIn(dir).size() == had, "the extra scheme files went away again (%zu of %zu)",
               tmv::listThemePresetsIn(dir).size(), had);
      }

      clickRect(tmv::colourCloseRect(cp));
      clickRect(tmv::settingsCloseRect(panel));
      pumpFor(pc, 300);
   }

   // ---- the roll's vertical zoom: 0.2 px steps, the pointer as the anchor ----
   // The row height used to move by 40 % per gesture, far too coarse to line a drum kit up
   // row by row. It moves in units of 0.2 px now, and the key the pointer stands on stays
   // under the pointer.
   {
      const tmv::PluginState s0 = savedState(p);
      const tmv::Rect        view = viewerPaneOnWindow(s0, lay_w, lay_h);
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 200);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };

      // "gui: the roll zoomed its key rows to 4.60 pixels per row (39 keys shown, 3.77
      //  fits, the key 75 under the pointer stayed at 74)"
      auto readRows = [](const std::string &line, double &px, int &keys, int &was, int &now) {
         double fits = 0.0;
         px = 0.0;
         keys = was = now = 0;
         return std::sscanf(line.c_str(),
                            "gui: the roll zoomed its key rows to %lf pixels per row (%d keys shown, "
                            "%lf fits, the key %d under the pointer stayed at %d)",
                            &px, &keys, &fits, &was, &now)
                == 5;
      };

      clickRect(tmv::viewerFitRect(view));
      pumpFor(pc, 220);

      const int zoom_before = logCount("the roll zoomed its key rows");
      const int rx = int((double(view.x) + double(view.w) * 0.6) * sc); // the anchor: over the roll
      const int ry = int((double(view.y + tmv::kViewRulerH) + 150.0) * sc);
      clickRect(tmv::viewerKeyZoomInRect(view));
      pumpFor(pc, 150);
      const std::string step1 = logWith("the roll zoomed its key rows");
      clickRect(tmv::viewerKeyZoomInRect(view));
      pumpFor(pc, 150);
      const std::string step2 = logWith("the roll zoomed its key rows");
      check(logCount("the roll zoomed its key rows") == zoom_before + 2, "each press of the row zoom zoomed once (%d lines)",
            logCount("the roll zoomed its key rows") - zoom_before);
      double a = 0.0, b = 0.0;
      int    ka = 0, kb = 0, was_a = 0, now_a = 0, was_b = 0, now_b = 0;
      const bool parsed = readRows(step1, a, ka, was_a, now_a) && readRows(step2, b, kb, was_b, now_b);
      check(parsed, "the row zoom reports its step and what it held: %s", step2.c_str());
      // 0.15.0: the "↕+" / "↕-" buttons multiply the row height, the way the beat zoom's
      // "-" / "+" do. Half a pixel per press could never reach either end of the range in a
      // handful of presses, which is what the buttons are for; the wheel is the fine tool.
      check(parsed && std::fabs(b - a * tmv::kRollKeyButton) < 1.01,
            "one press of the row zoom takes the same step as the beat buttons (x%.2f: %.2f -> %.2f)",
            tmv::kRollKeyButton, a, b);
      check(parsed && b > a + 0.5, "and one press is a change the eye can see (%.2f -> %.2f)", a, b);
      // A row is a whole key, and the scroll cannot run past the last row: with the pane
      // almost filled by the kit the anchor can only land within one row of the key the
      // pointer stood on.
      check(parsed && std::abs(was_b - now_b) <= 1, "and the key the pointer stands on stays there (key %d -> %d): %s",
            was_b, now_b, step2.c_str());

      // Both ends of the range are still reachable with the fine step: the wheel carries as
      // many notches as it likes, so the whole kit (0.6 px) and a single key (72 px) are one
      // gesture away.
      wheelAt(win, rx, ry, -200, true, true); // Ctrl+Shift = the key rows, downward
      pumpFor(pc, 340);
      const std::string kit_line = logWith("the roll zoomed its key rows");
      check(kit_line.find("128 keys shown") != std::string::npos,
            "zooming the rows out takes in the whole 128 key kit: %s", kit_line.c_str());
      double kpx = 0.0;
      int    kkeys = 0, kwas = 0, know = 0;
      check(readRows(kit_line, kpx, kkeys, kwas, know) && std::fabs(kpx - tmv::kRollKeyMin) < 0.02,
            "and squashes every row to the half pixel floor (%.2f px): %s", kpx, kit_line.c_str());

      wheelAt(win, rx, ry, 200, true, true);
      pumpFor(pc, 320);
      wheelAt(win, rx, ry, 200, true, true);
      pumpFor(pc, 320);
      const std::string tall_line = logWith("the roll zoomed its key rows");
      double            tall_px   = 0.0;
      int               tkeys     = 0, twas = 0, tnow = 0;
      check(readRows(tall_line, tall_px, tkeys, twas, tnow) && std::fabs(tall_px - 72.0) < 0.02,
            "zooming in stretches one key row to the 72 px ceiling (%.2f px): %s", tall_px, tall_line.c_str());

      // The reported symptom: "a zoom throws the scroll bar back to the very top". The
      // rows grew around the top edge of the pane, so the note that was in the middle of
      // the screen was gone after one press. It has to stay exactly where it is, and the
      // scroll bar has to stay down the kit where the view put it.
      const double deep_scroll = savedState(p).viewer_scroll;
      check(deep_scroll > 100.0, "a roll zoomed down to a few keys keeps its scroll bar down the kit (%.0f px)",
            deep_scroll);
      wheelAt(win, rx, ry, -1, true, true); // one notch back out, pointer over the roll
      pumpFor(pc, 320);
      const std::string back_line = logWith("the roll zoomed its key rows");
      double            bpx       = 0.0;
      int               bkeys     = 0, bwas = 0, bnow = 0;
      // the parse comes out first: a function call may read its arguments in any order,
      // and printing one that the condition fills would show the value it had before
      const bool back_ok = readRows(back_line, bpx, bkeys, bwas, bnow);
      check(back_ok && bpx < tall_px - 0.1, "one notch back out shrinks the rows again (%.2f -> %.2f): %s", tall_px,
            bpx, back_line.c_str());
      const double kept = savedState(p).viewer_scroll;
      check(kept > 0.0, "and the scroll bar stays where it was, not back at the top of the kit (%.0f px)", kept);
      check(std::abs(bwas - bnow) <= 1, "with the key the pointer stands on held through that zoom out (key %d -> %d)",
            bwas, bnow);

      clickRect(tmv::viewerFitRect(view));
      pumpFor(pc, 260);
   }

   // ---- the beat axis: half the change, around the pointer ------------------
   // Both horizontal zooms (the roll's beats and the ARRANGE view) jumped by 25 % a notch,
   // which threw several bars out of view at once. Half of that now, and the beat under the
   // pointer is the one that stays put.
   {
      const tmv::PluginState s0 = savedState(p);
      const tmv::Rect        view = viewerPaneOnWindow(s0, lay_w, lay_h);
      const tmv::Rect        ap   = arrangePaneOnWindow(s0, lay_w, lay_h);
      // Nothing may be playing here: a running preview moves the playhead and can change
      // what the roll shows, and the roll re-fits itself when its content changes - which
      // would eat the zoom this test is measuring.
      if (pc.r)
         pc.r->pushParam(kParamPreviewPlay, 0.0);
      pumpFor(pc, 300);

      // "gui: the roll zoomed to 5.10 pixels per beat, 4.00 of 12.00 beats shown (the beat
      //  3.20 under the pointer stayed at 3.20)"
      auto readRollX = [](const std::string &line, double &ppb, double &held, double &now) {
         double of = 0.0, shown = 0.0;
         ppb = held = now = 0.0;
         return std::sscanf(line.c_str(),
                            "gui: the roll zoomed to %lf pixels per beat, %lf of %lf beats shown "
                            "(the beat %lf under the pointer stayed at %lf)",
                            &ppb, &of, &shown, &held, &now)
                == 5;
      };
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };

      const int rx = int((double(view.x) + double(view.w) * 0.55) * sc);
      const int ry = int((double(view.y + tmv::kViewRulerH) + 140.0) * sc);
      // Start from a fitted roll: then one notch is one new log line, and a wheel message
      // swallowed by the host shows up as a missing line instead of a puzzling number.
      clickRect(tmv::viewerFitRect(view));
      pumpFor(pc, 260);
      const int notches_1 = logCount("the roll zoomed to");
      wheelAt(win, rx, ry, 1, true); // Ctrl + wheel: one notch on the beat axis
      pumpFor(pc, 320);
      const std::string one = logWith("the roll zoomed to");
      double ppb1 = 0.0, held1 = 0.0, now1 = 0.0;
      check(logCount("the roll zoomed to") == notches_1 + 1, "one Ctrl+wheel notch zoomed the beats once (%d new lines)",
            logCount("the roll zoomed to") - notches_1);
      check(readRollX(one, ppb1, held1, now1), "the roll's beat zoom reports the step and the anchor: %s", one.c_str());
      const int notches_2 = logCount("the roll zoomed to");
      wheelAt(win, rx, ry, 1, true);
      pumpFor(pc, 320);
      const std::string two = logWith("the roll zoomed to");
      double ppb2 = 0.0, held2 = 0.0, now2 = 0.0;
      check(logCount("the roll zoomed to") == notches_2 + 1, "and the next notch zoomed once more (%d new lines)",
            logCount("the roll zoomed to") - notches_2);
      check(readRollX(two, ppb2, held2, now2), "and once more: %s", two.c_str());
      check(ppb2 > ppb1 * 1.05 && ppb2 < ppb1 * 1.22, "one notch multiplies the beats by about 1.125 (%.2f -> %.2f)", ppb1,
            ppb2);
      check(std::fabs(held2 - now2) < 0.02, "and the beat under the pointer holds in the roll (%.2f -> %.2f)", held2, now2);

      // The ARRANGE view keeps its zoom in the project state, so the anchor of that axis is
      // read back from there instead of from the log.
      const double           x_ptr = double(ap.x) + double(ap.w) * 0.62;
      const double           y_ptr = double(ap.y) + double(ap.h) - 26.0;
      const tmv::PluginState before = savedState(p);
      const double          ppb0  = before.arrangement.px_per_beat;
      const double          beat0 = before.arrangement.view_beat + (x_ptr - double(ap.x)) / ppb0;
      wheelAt(win, int(x_ptr * sc), int(y_ptr * sc), 3, true); // Ctrl + wheel over the arrange area
      pumpFor(pc, 320);
      const tmv::PluginState after  = savedState(p);
      const double           ppb1a  = after.arrangement.px_per_beat;
      const double           beat1  = after.arrangement.view_beat + (x_ptr - double(ap.x)) / ppb1a;
      check(ppb1a > ppb0 * 1.35 && ppb1a < ppb0 * 1.48,
            "three notches on the arrange view multiply by about 1.125 each, half of before (%.2f -> %.2f px per beat)", ppb0,
            ppb1a);
      check(std::fabs(beat1 - beat0) < 0.05, "and its zoom holds the beat under the pointer (%.2f -> %.2f)", beat0, beat1);

      // The rest of the run works on the arrange view at its usual scale, so the zoom is
      // walked back (the same notches the other way) before leaving this test.
      wheelAt(win, int(x_ptr * sc), int(y_ptr * sc), -3, true);
      pumpFor(pc, 320);
      const double ppb_back = savedState(p).arrangement.px_per_beat;
      check(std::fabs(ppb_back - ppb0) < 0.6, "and the arrange view is back at its usual scale (%.2f px per beat)",
            ppb_back);

      clickRect(tmv::viewerFitRect(view)); // the roll fits again for the tests that follow
      pumpFor(pc, 260);
   }

   // ---- the cross in the LIBRARY filter box ---------------------------------
   // A host that keeps the keyboard focus makes `Esc` unreachable, so the filter box
   // carries a small "x": one click and the rows of the whole library stand there again.
   // The proof is functional: with a word in the box there is no row to hit at the top of
   // the tree, after the cross there is one again.
   {
      const tmv::PluginState s0 = savedState(p);
      const tmv::Rect        tp = treePaneOnWindow(s0, lay_w, lay_h);
      const tmv::Rect        fb = tmv::treeFilterRect(tp);
      const tmv::Rect        xb = tmv::treeFilterClearRect(tp);
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };

      clickAt(double(fb.x) + 24.0, double(fb.y) + fb.h * 0.5); // the filter box itself
      // Whatever a previous test left in the box goes away first: the word typed here is
      // the word the cross has to take away again.
      for (int i = 0; i < 16; ++i)
         PostMessageW(win, WM_KEYDOWN, VK_BACK, 0);
      pumpFor(pc, 260);
      for (WCHAR ch : std::wstring(L"zzq"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 520);
      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_filter");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the filter box holding a word (and its cross) was captured to %s", u8(cc.file).c_str());
         check(cc.shot.distinct > 16 && cc.shot.black < 0.03,
               "the LIBRARY pane is painted whole with a word in the filter box (%d colours, black share %.3f)",
               cc.shot.distinct, cc.shot.black);
      }

      const double row_y  = double(tmv::treeRowsTop(tp)) + 10.0;
      const int    hits0  = logCount("pressed tree row");
      clickAt(double(tp.x) + 40.0, row_y); // the first row used to be here
      const int hits1 = logCount("pressed tree row");
      check(hits1 == hits0, "a word in the filter box hides the rows, so there is nothing to hit at the top (%d presses)",
            hits1 - hits0);

      clickAt(double(xb.x) + xb.w * 0.5, double(xb.y) + xb.h * 0.5); // the cross in the box
      pumpFor(pc, 520);
      check(logHas("the library filter \"zzq\" was cleared"), "the cross took the word away: %s",
            logWith("the library filter").c_str());
      clickAt(double(tp.x) + 40.0, row_y);
      const int hits2 = logCount("pressed tree row");
      check(hits2 > hits1, "and the whole library tree shows again, with a row where it was (%d presses)", hits2 - hits1);
   }

   // ---- the star of a pattern, and the star beside the filter box ---------
   // 0.15.0: a pattern one reaches for again and again gets a star at the right end of its
   // row (its menu offers the same). The marks are not part of the project - they are a
   // habit of the person, so they live in the settings ini as one `fav=` line each. The
   // second star, beside the filter box, leaves nothing but the marked patterns in the tree.
   {
      const tmv::PluginState s0   = savedState(p);
      const tmv::Rect        tp   = treePaneOnWindow(s0, lay_w, lay_h);
      const std::wstring     root = opt.mididata.empty() ? findLibraryRoot(opt) : opt.mididata;
      auto                   clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 90);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 300);
      };

      // A section row - the library's own announcement of a set of patterns - has nothing to
      // open and carries no mark, so its word starts at the indent of its level. The blank that
      // used to stand in front of it was only the room a triangle would have taken (0.15.2).
      check(tmv::treeRowTextX(tp, 2, true) == tmv::treeRowIndent(tp, 2),
            "a section's word stands flush at its level's indent (x %.0f, the indent is %.0f)",
            double(tmv::treeRowTextX(tp, 2, true)), double(tmv::treeRowIndent(tp, 2)));
      check(tmv::treeRowTextX(tp, 2, false) > tmv::treeRowTextX(tp, 2, true) + 10.0f,
            "while a folder or a pattern keeps the room its mark stands in (x %.0f)",
            double(tmv::treeRowTextX(tp, 2, false)));
      check(tmv::treeRowIndent(tp, 2) > tmv::treeRowIndent(tp, 1) + 8.0f,
            "and a level deeper is still indented from the one above (%.0f against %.0f)",
            double(tmv::treeRowIndent(tp, 2)), double(tmv::treeRowIndent(tp, 1)));

      // A word in the filter box makes the list of rows short and known: the very same word
      // in the harness's own scan gives the very same rows, so the star at the end of a
      // pattern row can be aimed at without guessing where the tree happens to be scrolled.
      const tmv::Rect fb = tmv::treeFilterRect(tp);
      clickAt(double(fb.x) + 24.0, double(fb.y) + fb.h * 0.5);
      for (int i = 0; i < 16; ++i)
         PostMessageW(win, WM_KEYDOWN, VK_BACK, 0);
      pumpFor(pc, 260);
      for (WCHAR ch : std::wstring(L"intro"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 620);
      const double top = double(tmv::treeRowsTop(tp));

      tmv::TreeSnapshot tree;
      std::wstring      terr;
      std::wstring      starred;
      int               want_row = -1;
      if (tmv::scanTree(root, tree, terr)) {
         tmv::applyExpanded(tree, s0.expanded);
         const std::vector<int> rows = tmv::flattenTree(tree, L"intro");
         for (int i = 0; i < int(rows.size()) && starred.empty(); ++i) {
            const size_t node = size_t(rows[size_t(i)]);
            if (node >= tree.nodes.size() || !tree.nodes[node].isMidi())
               continue;
            const double    y    = top + double(i) * double(tmv::kRowH);
            const tmv::Rect star = tmv::treeRowFavRect(tp.right(), float(y), tmv::kRowH);
            const int       was  = logCount("is a favourite now");
            clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5);
            if (logCount("is a favourite now") == was + 1) {
               starred  = tree.nodes[node].path;
               want_row = i;
            }
         }
      }
      check(!starred.empty(),
            "the star at the end of a pattern row marked that pattern (row %d of the \"%s\" list, star at the end of "
            "%.0f..%.0f: %s)",
            want_row, "intro", double(tp.x), double(tp.right()), logWith("is a favourite now").c_str());

      // 0.15.1: clicking a star leaves the tree where it was. The rows used to be laid out again
      // on every mark (a marked pattern enters or leaves the filtered list), and a rebuild with a
      // changed favourite count threw the whole tree back to its top - the row the pointer had
      // just pressed disappeared from under it, and the next row to mark was somewhere else.
      if (tmv::scanTree(root, tree, terr)) {
         tmv::applyExpanded(tree, s0.expanded);
         const std::vector<int> rows = tmv::flattenTree(tree, L"intro");
         wheelAt(win, int((double(tp.x) + 40.0) * sc), int((top + 60.0) * sc), 8, false, false);
         pumpFor(pc, 460);
         const double was_scroll = savedState(p).tree_scroll;
         const int    first      = int(was_scroll / double(tmv::kRowH));
         int          row        = -1;
         for (int i = first; i < int(rows.size()); ++i) {
            const size_t node = size_t(rows[size_t(i)]);
            if (node < tree.nodes.size() && tree.nodes[node].isMidi()) {
               row = i;
               break;
            }
         }
         bool marked = false, kept = false;
         if (row >= 0 && was_scroll > 0.0) {
            const double    row_y = top + double(row) * double(tmv::kRowH) - was_scroll;
            const tmv::Rect star  = tmv::treeRowFavRect(tp.right(), float(row_y), tmv::kRowH);
            const int       was_cnt = logCount("is a favourite now") + logCount("was un-marked");
            clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5);
            marked = logCount("is a favourite now") + logCount("was un-marked") == was_cnt + 1;
            kept   = std::fabs(savedState(p).tree_scroll - was_scroll) < 1.0;
            // and the mark goes back as it came, so the checks after this one see the same store
            clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5);
         }
         check(row >= 0 && was_scroll > 0.0, "the filtered tree is long enough to be scrolled (%.0f px down, row %d)",
               was_scroll, row);
         check(marked && kept,
               "a star pressed %.0f px down the tree marks that pattern and leaves the view at the very same place "
               "(scroll %.0f -> %.0f)",
               was_scroll, was_scroll, savedState(p).tree_scroll);
      }

      // the store is the ini, not the project
      std::vector<uint8_t> ib;
      std::string          itxt;
      if (tmv::readFileBytes(opt.settings, ib) && !ib.empty())
         itxt.assign(ib.begin(), ib.end());
      check(itxt.find("[library]") != std::string::npos && itxt.find("fav=") != std::string::npos,
            "the settings ini carries the starred patterns (%zu bytes read)", itxt.size());

      // ... and since 0.15.2 the line spells that pattern as a path **measured from** the
      // library folder, not as a whole path: a library that moves to another drive or folder
      // keeps every star where the person put it, instead of leaving a list of marks that point
      // at nothing.
      {
         bool        rel  = false;
         std::string line;
         for (size_t at = itxt.find("fav="); at != std::string::npos; at = itxt.find("fav=", at + 1)) {
            const size_t end = itxt.find('\n', at);
            line             = itxt.substr(at + 4, (end == std::string::npos ? itxt.size() : end) - (at + 4));
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
               line.pop_back();
            if (line.empty())
               continue;
            if (line.find(':') == std::string::npos && line.rfind("\\\\", 0) != 0)
               rel = true;
         }
         check(rel, "the starred pattern is written as a path inside the library, not as a whole path (\"%s\")",
               line.c_str());
      }

      const tmv::Rect fs = tmv::libFavFilterRect(tp);
      clickAt(double(fs.x) + fs.w * 0.5, double(fs.y) + fs.h * 0.5);
      pumpFor(pc, 420);
      check(logHas("the tree shows the starred pattern(s) only"), "the star beside the filter box was pressed: %s",
            logWith("the tree shows").c_str());

      // The filtered list holds the path to the marked pattern and the pattern itself. One
      // click exactly where the pattern has to stand says which of the two it is: the log
      // names the file that row carries.
      bool found_star = false;
      int  only_row   = -1;
      {
         const std::vector<int> only = tmv::flattenTree(tree, L"intro", true, {starred});
         for (size_t i = 0; i < only.size(); ++i) {
            const size_t node = size_t(only[i]);
            if (node < tree.nodes.size() && tree.nodes[node].isMidi()) {
               only_row = int(i);
               break;
            }
         }
         if (only_row >= 0) {
            const double y = top + (double(only_row) + 0.5) * double(tmv::kRowH);
            clickAt(double(tp.x) + 40.0, y);
            found_star = logWith("library row:").find(u8(starred)) != std::string::npos;
         }
      }
      check(found_star, "and the filtered tree leads to the starred pattern and nothing else (row %d: %s)", only_row,
            logWith("library row:").c_str());

      // 0.15.1: the filter is applied when its own star is pressed - not on every mark. Taking the
      // mark off the pattern that stands here leaves the filtered list exactly as it was drawn:
      // the row stays at its place and still names that pattern, and putting the mark back adds
      // nothing to the list until the filter star is pressed again.
      if (only_row >= 0 && !starred.empty()) {
         const double    row_y = top + double(only_row) * double(tmv::kRowH);
         const tmv::Rect star  = tmv::treeRowFavRect(tp.right(), float(row_y), tmv::kRowH);
         const int       was_un = logCount("was un-marked");
         clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5);
         check(logCount("was un-marked") == was_un + 1, "the star takes the mark off while the filter is on: %s",
               logWith("was un-marked").c_str());
         clickAt(double(tp.x) + 40.0, row_y + double(tmv::kRowH) * 0.5);
         check(logWith("library row:").find(u8(starred)) != std::string::npos,
               "the filtered list was not rebuilt under the star: that row still stands there and names the pattern it "
               "always did (%s)",
               logWith("library row:").c_str());
         clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5); // the mark comes back
         pumpFor(pc, 320);
      }

      clickAt(double(fs.x) + fs.w * 0.5, double(fs.y) + fs.h * 0.5);
      pumpFor(pc, 420);
      check(logHas("the whole tree shows again"), "the star once more shows the whole library: %s",
            logWith("the whole tree shows again").c_str());

      // and the mark goes away again the same way it came: the same row, the same star
      {
         const int was = logCount("was un-marked");
         if (!starred.empty() && want_row >= 0) {
            const double    y    = top + double(want_row) * double(tmv::kRowH);
            const tmv::Rect star = tmv::treeRowFavRect(tp.right(), float(y), tmv::kRowH);
            clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5);
         }
         check(logCount("was un-marked") == was + 1, "the same star takes the mark away again: %s",
               logWith("was un-marked").c_str());
      }

      // the word in the filter box is taken away for the tests that follow
      {
         const tmv::Rect xb = tmv::treeFilterClearRect(tp);
         clickAt(double(xb.x) + xb.w * 0.5, double(xb.y) + xb.h * 0.5);
         pumpFor(pc, 420);
      }
   }

   // ---- the library tree: patterns, folders and sections, nothing else -----
   // A Toontrack library carries more than patterns: a `header` file in every section and
   // `midiDB` / `kitpieces` / `Aversion` in every bundle. The LIBRARY pane shows the .mid
   // patterns, the folders that lead to them and - as a leaf row of its own, in the accent
   // colour - every folder that holds nothing but a `header`. No other file becomes a row,
   // and a folder name shows only its description: "<sort key>@<description>" stands in the
   // order of its key, which the filter can still reach.
   {
      const std::wstring root = opt.mididata.empty() ? findLibraryRoot(opt) : opt.mididata;
      tmv::TreeSnapshot  tree;
      std::wstring       terr;
      const bool         scanned = tmv::scanTree(root, tree, terr);
      int                section_rows = 0, file_rows = 0, midi_rows = 0;
      if (scanned) {
         for (const auto &n : tree.nodes) {
            if (n.isSection())
               ++section_rows;
            if (n.is_file) {
               ++file_rows;
               if (n.isMidi())
                  ++midi_rows;
            }
         }
      }
      check(scanned && section_rows > 0, "the %d header-only folders of the library are section rows", section_rows);
      check(file_rows == midi_rows, "every file row of the tree is a .mid (%d rows, %d of them patterns)", file_rows,
            midi_rows);

      // A description left empty on purpose ("<key>@-" / "<key>@_") shows an empty line:
      // the naming rule was followed, there is simply nothing written after the '@'. The
      // key keeps its place in the order, and the filter box still reaches the row.
      int          blank_rows  = 0;
      bool         blank_named = false, blank_keyless = false;
      std::wstring blank_probe, blank_path;
      for (const auto &n : tree.nodes) {
         // a folder or a section row: the naming rule is the same for both, and a
         // header-only folder ("102@_") is exactly the case at hand
         if (!n.isDir() || !tmv::splitFolderName(n.raw).blank)
            continue;
         ++blank_rows;
         if (!n.name.empty())
            blank_named = true;
         if (n.sort_key.empty())
            blank_keyless = true;
         if (blank_probe.empty()) {
            blank_probe = n.sort_key;
            blank_path  = n.path;
         }
      }
      check(blank_rows > 0, "the library holds folders whose description is only a dash (%d)", blank_rows);
      check(!blank_named, "and every such row is shown as an empty line");
      check(!blank_keyless, "while each of them keeps the sort key it orders by");
      bool blank_found = false;
      for (int idx : tmv::flattenTree(tree, blank_probe))
         if (tree.nodes[size_t(idx)].path == blank_path)
            blank_found = true;
      check(blank_found, "typing the key '%s' brings the empty row back into the view", u8(blank_probe).c_str());

      // a section is a leaf, and its label hides the sort key of the folder name
      bool         leaf  = true;
      std::wstring probe; // the key of a section: not on screen, but searchable
      for (const auto &n : tree.nodes) {
         if (!n.isSection())
            continue;
         if (!n.children.empty() || n.midi_count != 0)
            leaf = false;
         if (probe.empty() && !n.sort_key.empty() && n.sort_key != n.raw)
            probe = n.sort_key;
      }
      check(leaf, "a section row has no children and no .mid of its own");
      check(!probe.empty(), "a section carries the sort key of its folder name ('%s')", u8(probe).c_str());

      const tmv::PluginState s1 = savedState(p);
      const tmv::Rect        tp = treePaneOnWindow(s1, lay_w, lay_h);
      const tmv::Rect        fb = tmv::treeFilterRect(tp);
      const tmv::Rect        xb = tmv::treeFilterClearRect(tp);
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };

      clickAt(double(fb.x) + 24.0, double(fb.y) + fb.h * 0.5); // the filter box
      for (int i = 0; i < 20; ++i)
         PostMessageW(win, WM_KEYDOWN, VK_BACK, 0); // whatever a previous test left behind
      pumpFor(pc, 260);
      for (WCHAR ch : probe)
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 620);
      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_sections");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the tree with the library's sections was captured to %s", u8(cc.file).c_str());
         check(cc.shot.distinct > 16 && cc.shot.black < 0.03,
               "and that pane is painted whole (%d colours, black share %.3f)", cc.shot.distinct, cc.shot.black);
      }

      // the rows as the pane lays them out: with a word in the box every branch that
      // leads to a match is open, which is exactly what flattenTree does
      const tmv::PluginState s2 = savedState(p);
      const std::vector<int> rows = tmv::flattenTree(tree, probe);
      const double           rows_y = double(tmv::treeRowsTop(tp));
      const double           pane_h = std::max(0.0, double(tp.bottom()) - rows_y);
      const int              first  = s2.tree_scroll > 0.0 ? int(s2.tree_scroll / double(tmv::kRowH)) : 0;
      const int              shown  = int(pane_h / double(tmv::kRowH));
      bool                   section_shown = false;
      for (int i = 0; i < int(rows.size()); ++i) {
         const tmv::TNode &n = tree.nodes[size_t(rows[size_t(i)])];
         if (n.isSection())
            section_shown = true; // the section itself stands in the view, as a leaf
      }
      check(section_shown, "a folder that holds nothing but a header is shown for the key '%s' (%d rows)",
            u8(probe).c_str(), int(rows.size()));

      const size_t entry_clips_before = s2.arrangement.clips.size();
      const size_t selected_was = s2.selected_path.size();
      const int    entry_logs   = logCount("library section row:");

      // Walk the rows that are on screen and stop at the first one the plug-in answers
      // with "this is a library section": that row has no triangle and nothing to play.
      bool clicked = false;
      for (int i = first; i < first + shown && i < int(rows.size()); ++i) {
         const double y_logical = rows_y + double(i) * double(tmv::kRowH) - s2.tree_scroll
                                  + double(tmv::kRowH) * 0.5;
         clickAt(double(tp.x) + 40.0, y_logical);
         if (logCount("library section row:") > entry_logs) {
            clicked = true;
            break;
         }
      }
      check(clicked, "one of the %d rows on screen is a section the click can reach", shown);
      check(logCount("library section row:") == entry_logs + 1, "clicking it names the section instead of playing it: %s",
            logWith("library section row:").c_str());
      const tmv::PluginState s3 = savedState(p);
      check(s3.arrangement.clips.size() == entry_clips_before, "and nothing was placed or dragged (%zu clips, was %zu)",
            s3.arrangement.clips.size(), entry_clips_before);
      check(s3.selected_path.size() == selected_was, "the selected pattern is left where it was");

      clickAt(double(xb.x) + xb.w * 0.5, double(xb.y) + xb.h * 0.5); // the cross again
      pumpFor(pc, 520);
      check(logWith("the library filter").find("was cleared") != std::string::npos,
            "the word is taken away for the tests that follow: %s", logWith("the library filter").c_str());
   }

   // ---- the user's own MIDI folder, the last branch of the library ---------
   // The settings pop-up carries a third path: the folder holding the user's own patterns.
   // Whatever stands in it joins the LIBRARY tree under "USER MIDI" - .mid files only,
   // sections for the header-only folders, and the same "<key>@<description>" naming.
   {
      const std::wstring user = parentPathOf(opt.settings) + L"\\my own midi";
      const std::wstring sub  = user + L"\\010@MY OWN";
      const std::wstring sec  = user + L"\\020@MY SECTIONS";
      CreateDirectoryW(user.c_str(), nullptr);
      CreateDirectoryW(sub.c_str(), nullptr);
      CreateDirectoryW(sec.c_str(), nullptr);

      tmv::MidiData mine;
      mine.division = 9600;
      mine.bpm      = 120.0;
      for (int i = 0; i < 16; ++i)
         mine.notes.push_back(tmv::Note{double(i * 4800), 2400.0, 36 + (i % 6), 100, 0});
      const std::vector<uint8_t> bytes = tmv::buildMidi(mine);
      check(tmv::writeFileBytes(sub + L"\\Mine_01.mid", bytes.data(), bytes.size()),
            "the harness wrote a pattern of its own into the user folder");
      const std::vector<uint8_t> head(12, uint8_t('h'));
      check(tmv::writeFileBytes(sec + L"\\header", head.data(), head.size()), "and a header for its own section");

      const auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };

      const tmv::Rect tbar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};
      const tmv::Rect panel = tmv::settingsPanelRect(tmv::Rect{0.0f, 0.0f, float(lay_w), float(lay_h)});
      check(tmv::kSetRows >= 5, "the settings pop-up carries a row for the user midi folder and the ask-first switch (%d rows)",
            int(tmv::kSetRows));
      check(tmv::settingsFieldRect(panel, 2).w > 120.0f
                && panel.contains(tmv::settingsBtnRect(panel, 2, tmv::kSetRowButtons[2] - 1).x + 2.0f,
                                  tmv::settingsBtnRect(panel, 2, tmv::kSetRowButtons[2] - 1).y + 2.0f),
            "with its own box and buttons inside the panel (%.0f px wide)",
            double(tmv::settingsFieldRect(panel, 2).w));
      // 0.15.3: the pop-up takes 1.5 times the width it used to, and the user row has no button
      // that empties the list - only the "x" of a row takes a folder away
      check(tmv::kSetW >= 900.0f && panel.w >= std::min(tmv::kSetW, float(lay_w) - 24.0f),
            "the settings pop-up is the wide one (%.0f px of a %.0f px window)",
            double(panel.w), double(lay_w));
      check(tmv::kSetRowButtons[2] == 2,
            "the user midi row answers BROWSE and ADD only (%d button(s))", int(tmv::kSetRowButtons[2]));

      // ---- 0.16.1: the ask-first switch of the last row ------------------
      // Whether removing a preset asks at all is a setting, kept in the ini like the
      // folders are. The geometry is measured here (the pop-up is laid out the same whether
      // it stands open or not); the presses come later, once it does.
      {
         const tmv::Rect sw = tmv::settingsAskSwitchRect(panel);
         check(panel.contains(sw.x + 2.0f, sw.y + 2.0f) && panel.contains(sw.right() - 2.0f, sw.bottom() - 2.0f),
               "the ask-first switch of row 4 stands inside the panel (%.0f, %.0f)", double(sw.x), double(sw.y));
         check(tmv::settingsRowY(panel, 4) > tmv::settingsRowY(panel, 3)
                   && tmv::settingsInfoRect(panel, 0).y > sw.bottom(),
               "under the colour scheme row and above the read-out lines of the pop-up");
      }

      const auto iniText = [&]() {
         std::vector<uint8_t> ib;
         std::string          txt;
         if (tmv::readFileBytes(opt.settings, ib))
            txt.assign(ib.begin(), ib.end());
         return txt;
      };

      // there is no NONE: a folder leaves with the "x" of its own row, so emptying the list
      // means taking the rows out one at a time
      const auto clearUserFolders = [&]() {
         for (int guard = 0; guard < 12 && !savedState(p).user_folders.empty(); ++guard) {
            clickAt(double(tmv::settingsUserRowDelRect(panel, 0).x) + 8.0,
                    double(tmv::settingsUserRowDelRect(panel, 0).y) + 8.0);
            pumpFor(pc, 260);
         }
      };

      clickAt(double(tmv::settingsBtnRect(tbar).x) + 8.0, double(tmv::settingsBtnRect(tbar).y) + 8.0); // SETTINGS
      check(logHas("the settings pop-up opened"), "SETTINGS opens the pop-up");
      // the ini of an earlier run may already name folders of one's own: start from none
      clearUserFolders();
      pumpFor(pc, 620);
      check(savedState(p).user_folders.empty(), "the rows taken out one by one leave nothing (%zu folder(s))",
            savedState(p).user_folders.size());
      clickAt(double(tmv::settingsFieldRect(panel, 2).x) + 20.0, double(tmv::settingsFieldRect(panel, 2).y) + 10.0);
      const int scans_before = logCount("scan done"); // the rescan runs on its own thread
      for (WCHAR ch : user)
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 320);
      PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
      pumpFor(pc, 460);
      for (int i = 0; i < 80 && logCount("scan done") == scans_before; ++i)
         pumpFor(pc, 100); // a whole library takes a moment to walk
      check(logCount("scan done") > scans_before, "the rescan with the user folder finished: %s",
            logWith("scan done").c_str());
      const tmv::PluginState su = savedState(p);
      check(su.user_folder == user, "the path was typed straight into the box (%s)", u8(su.user_folder).c_str());
      check(logHas("the user midi folder was added"), "and the folder joined the list of one's own");
      check(su.user_folders.size() == 1, "the list holds that one folder (%zu)", su.user_folders.size());
      check(logHas("(+ user midi"), "the library was rescanned with the user folder along: %s",
            logWith("scanning").c_str());

      // the settings ini keeps the path for the next session as well
      std::string ini;
      {
         std::vector<uint8_t> ib;
         if (tmv::readFileBytes(opt.settings, ib))
            ini.assign(ib.begin(), ib.end());
      }
      check(ini.find("user=" + tmv::utf8FromWide(user)) != std::string::npos,
            "the settings ini carries the user midi folder as well (%zu bytes)", ini.size());

      // ---- the ask-first switch itself, now that the pop-up stands open (0.16.1) ----
      // One press puts the question off, another puts it back; the ini keeps the answer, and
      // the plug-in says which way it stands.
      {
         const tmv::Rect sw           = tmv::settingsAskSwitchRect(panel);
         const int       asked_before = logCount("asked for first");
         clickAt(double(sw.x) + sw.w * 0.5, double(sw.y) + sw.h * 0.5);
         pumpFor(pc, 420);
         check(iniText().find("confirm_delete=0") != std::string::npos,
               "one press put the question off (the ini says confirm_delete=0)");
         clickAt(double(sw.x) + sw.w * 0.5, double(sw.y) + sw.h * 0.5);
         pumpFor(pc, 420);
         check(iniText().find("confirm_delete=1") != std::string::npos,
               "another press put it back (the ini says confirm_delete=1)");
         check(logCount("asked for first") >= asked_before + 2,
               "and both answers went through the plug-in log (%d new line(s))",
               logCount("asked for first") - asked_before);
      }

      // the branch itself: the last top level row, under the same rules
      const std::wstring root = opt.mididata.empty() ? findLibraryRoot(opt) : opt.mididata;
      tmv::TreeSnapshot  tree;
      std::wstring       terr;
      const bool         scanned = tmv::scanTree(root, user, tree, terr);
      check(scanned && tree.roots.size() == 2 && tree.user_count >= 1,
            "the scan found %d pattern(s) under the user folder (%zu top level rows)", tree.user_count,
            tree.roots.size());
      check(!tree.nodes.empty() && tree.nodes[size_t(tree.roots.front())].name == L"Main Library",
            "the library row reads '%s' whatever its folder is called on disk",
            tree.nodes.empty() ? "?" : u8(tree.nodes[size_t(tree.roots.front())].name).c_str());
      check(!tree.nodes.empty() && tree.nodes[size_t(tree.roots.back())].name == L"USER MIDI 1",
            "and an unnamed branch of one's own is named by its place ('%s')",
            tree.nodes.empty() ? "?" : u8(tree.nodes[size_t(tree.roots.back())].name).c_str());
      bool user_section = false;
      for (const auto &n : tree.nodes)
         if (n.path == sec && n.isSection())
            user_section = true;
      check(user_section, "a header-only folder inside the user branch is a section as well");

      clickAt(double(tmv::settingsCloseRect(panel).x) + 8.0, double(tmv::settingsCloseRect(panel).y) + 8.0);
      pumpFor(pc, 360);
      check(logHas("the settings pop-up closed"), "and the pop-up closes again");

      // the branch shows up in the pane: the filter keeps it alone, and one click on its
      // row says what it holds
      const tmv::PluginState s1 = savedState(p);
      const tmv::Rect        tp = treePaneOnWindow(s1, lay_w, lay_h);
      const tmv::Rect        fb = tmv::treeFilterRect(tp);
      const tmv::Rect        xb = tmv::treeFilterClearRect(tp);
      clickAt(double(fb.x) + 24.0, double(fb.y) + fb.h * 0.5);
      for (int i = 0; i < 20; ++i)
         PostMessageW(win, WM_KEYDOWN, VK_BACK, 0);
      pumpFor(pc, 260);
      for (WCHAR ch : std::wstring(L"user"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 700);
      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_usermidi");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the tree with the USER MIDI branch was captured to %s", u8(cc.file).c_str());
         check(cc.shot.distinct > 16 && cc.shot.black < 0.03,
               "and that pane is painted whole (%d colours, black share %.3f)", cc.shot.distinct, cc.shot.black);
      }

      const tmv::PluginState s2   = savedState(p);
      const std::vector<int> rows = tmv::flattenTree(tree, L"user");
      const double           rows_y = double(tmv::treeRowsTop(tp));
      const std::string      branch_tag = "library folder " + u8(user) + ":";
      const int              branch_logs = logCount(branch_tag.c_str());

      // walk the rows the pane actually shows, from its top down: the scroll position of
      // the plug-in is its own, so the row index in a fresh scan is no help here
      bool clicked = false;
      for (int k = 0; k < 30; ++k) {
         const double y_logical = rows_y + double(k) * double(tmv::kRowH) + double(tmv::kRowH) * 0.5;
         if (y_logical > double(tp.bottom()) - 4.0)
            break;
         clickAt(double(tp.x) + 40.0, y_logical);
         if (logCount(branch_tag.c_str()) > branch_logs) {
            clicked = true;
            break;
         }
      }
      check(!rows.empty(), "the word 'user' leaves %d row(s) of the tree standing", int(rows.size()));
      check(clicked, "the USER MIDI row answers a click with what its branch holds: %s",
            logWith(branch_tag.c_str()).c_str());
      check(logWith(branch_tag.c_str()).find("1 .mid, 1 section") != std::string::npos,
            "and it counts the pattern and the section the harness wrote: %s",
            logWith(branch_tag.c_str()).c_str());

      // a star on a pattern of one's own has to reach the settings ini, and say **which** of the
      // folders it stands in (0.15.3): several of them can carry marks at the same time, and a
      // mark of one must not be read back under another one's folder.
      {
         clickAt(double(fb.x) + 24.0, double(fb.y) + fb.h * 0.5);
         for (int i = 0; i < 20; ++i)
            PostMessageW(win, WM_KEYDOWN, VK_BACK, 0);
         pumpFor(pc, 260);
         for (WCHAR ch : std::wstring(L"mine"))
            PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
         pumpFor(pc, 700);

         const std::vector<tmv::UserFolder> ulist{tmv::UserFolder{user, std::wstring()}};
         tmv::TreeSnapshot                  utree;
         std::wstring                       uerr;
         std::vector<int>                   urows;
         if (tmv::scanTree(root, ulist, utree, uerr))
            urows = tmv::flattenTree(utree, L"mine");
         int pat_row = -1;
         for (int i = 0; i < int(urows.size()); ++i) {
            const size_t node = size_t(urows[size_t(i)]);
            if (node < utree.nodes.size() && utree.nodes[node].isMidi()) {
               pat_row = i;
               break;
            }
         }
         bool starred = false;
         if (pat_row >= 0) {
            const double    y    = double(tmv::treeRowsTop(tp)) + double(pat_row) * double(tmv::kRowH);
            const tmv::Rect star = tmv::treeRowFavRect(tp.right(), float(y), tmv::kRowH);
            const int       was  = logCount("is a favourite now");
            clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5);
            starred = logCount("is a favourite now") == was + 1;
         }
         check(starred, "a pattern of the user branch takes a star (row %d of the \"mine\" list): %s", pat_row,
               logWith("is a favourite now").c_str());
         std::vector<uint8_t> ub;
         std::string          utxt;
         if (tmv::readFileBytes(opt.settings, ub))
            utxt.assign(ub.begin(), ub.end());
         check(utxt.find("fav_user=1=010@MY OWN\\Mine_01.mid") != std::string::npos,
               "and the ini says which folder of one's own that star stands in (%zu bytes)", utxt.size());
         if (pat_row >= 0) { // the mark goes back off, so the run leaves the store as it found it
            const double    y    = double(tmv::treeRowsTop(tp)) + double(pat_row) * double(tmv::kRowH);
            const tmv::Rect star = tmv::treeRowFavRect(tp.right(), float(y), tmv::kRowH);
            clickAt(double(star.x) + star.w * 0.5, double(star.y) + star.h * 0.5);
            pumpFor(pc, 360);
         }
      }

      clickAt(double(xb.x) + xb.w * 0.5, double(xb.y) + xb.h * 0.5); // the filter away again
      pumpFor(pc, 520);
      check(logHas("scan done"), "the plug-in reported the scan of both trees: %s", logWith("scan done").c_str());

      // ---- several folders of one's own at once (0.15.3) -------------------
      // The pop-up lists them: the line above adds one, and the list under it carries every
      // folder with its branch name, an "x" and a "show" - plus a bar when there are more of
      // them than the pop-up has room for.
      const tmv::Rect list = tmv::settingsUserListRect(panel);
      const tmv::Rect r0   = tmv::settingsUserRowRect(panel, 0);
      const tmv::Rect rbar = tmv::settingsUserBarTrackRect(panel);
      check(panel.contains(r0.x + 2.0f, r0.y + 2.0f) && panel.contains(r0.right() - 2.0f, r0.bottom() - 2.0f),
            "the pop-up lists one's own folders inside itself (%.0f x %.0f px of list)", double(list.w),
            double(list.h));
      check(list.y >= tmv::settingsFieldRect(panel, 2).bottom()
                && list.bottom() <= tmv::settingsRowY(panel, 3) + 1.0f,
            "that list sits under the line which adds a folder and above the colour scheme row");
      check(tmv::settingsUserRowNameRect(panel, 0).x >= tmv::settingsUserRowDelRect(panel, 0).right()
                && tmv::settingsUserRowPathRect(panel, 0).x >= tmv::settingsUserRowNameRect(panel, 0).right()
                && tmv::settingsUserRowShowRect(panel, 0).right() <= r0.right() + 0.5f,
            "and a row carries its x, its branch name, its path and its show in that order");
      check(rbar.x >= r0.right() && rbar.h >= list.h - 1.5f,
            "with the scroll bar standing in a column of its own (%.0f px wide)", double(rbar.w));

      // a second folder of one's own, typed into the same line: it joins the list
      clickAt(double(tmv::settingsBtnRect(tbar).x) + 8.0, double(tmv::settingsBtnRect(tbar).y) + 8.0);
      pumpFor(pc, 320);
      check(logHas("the settings pop-up opened"), "SETTINGS opens the pop-up again for the list");
      const std::wstring user2 = parentPathOf(opt.settings) + L"\\my other midi";
      CreateDirectoryW(user2.c_str(), nullptr);
      {
         const int scans_then = logCount("scan done");
         clickAt(double(tmv::settingsFieldRect(panel, 2).x) + 20.0,
                 double(tmv::settingsFieldRect(panel, 2).y) + 10.0);
         for (WCHAR ch : user2)
            PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
         pumpFor(pc, 320);
         PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
         pumpFor(pc, 460);
         for (int i = 0; i < 80 && logCount("scan done") == scans_then; ++i)
            pumpFor(pc, 100);
      }
      const tmv::PluginState two = savedState(p);
      check(two.user_folders.size() == 2, "the list holds two folders now (%zu)", two.user_folders.size());
      check(two.user_folders.size() == 2 && two.user_folders[1].path == user2,
            "the typed path joined the list behind the first one (%s)",
            two.user_folders.size() == 2 ? u8(two.user_folders[1].path).c_str() : "-");
      check(logHas("the user midi folder was added"), "and the log says a folder was added: %s",
            logWith("user midi folder").c_str());
      {
         std::vector<tmv::UserFolder> users;
         for (const tmv::UserFolder &u : two.user_folders)
            users.push_back(u);
         tmv::TreeSnapshot both;
         std::wstring      berr;
         const bool        both_ok = tmv::scanTree(root, users, both, berr);
         check(both_ok && both.roots.size() == 3, "the tree opens a branch for every folder (%zu top level rows)",
               both.roots.size());
         check(both.roots.size() == 3 && both.nodes[size_t(both.roots[2])].name == L"USER MIDI 2",
               "the second branch reads '%s'",
               both.roots.size() == 3 ? u8(both.nodes[size_t(both.roots[2])].name).c_str() : "-");
      }
      {
         std::vector<uint8_t> ib;
         std::string          text;
         if (tmv::readFileBytes(opt.settings, ib))
            text.assign(ib.begin(), ib.end());
         check(text.find("user=" + tmv::utf8FromWide(user)) != std::string::npos
                  && text.find("user=" + tmv::utf8FromWide(user2)) != std::string::npos,
               "the settings ini lists both folders of one's own, one line each (%zu bytes)", text.size());
      }

      // the path of a listed folder is not edited in place: a click on it changes nothing at all
      {
         const tmv::PluginState before = savedState(p);
         clickAt(double(tmv::settingsUserRowPathRect(panel, 0).x) + 20.0,
                 double(tmv::settingsUserRowPathRect(panel, 0).y) + 8.0);
         pumpFor(pc, 360);
         const tmv::PluginState after = savedState(p);
         check(after.user_folders.size() == before.user_folders.size() && after.user_folders == before.user_folders,
               "a click on the path of a listed folder changes nothing (%zu folder(s) before and after)",
               after.user_folders.size());
      }

      // the branch name of a row: click its name cell, type, Enter
      clickAt(double(tmv::settingsUserRowNameRect(panel, 0).x) + 20.0,
              double(tmv::settingsUserRowNameRect(panel, 0).y) + 8.0);
      for (WCHAR ch : std::wstring(L"harness takes"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 320);
      PostMessageW(win, WM_KEYDOWN, VK_RETURN, 0);
      pumpFor(pc, 520);
      const tmv::PluginState named = savedState(p);
      check(!named.user_folders.empty() && named.user_folders[0].name == L"harness takes",
            "the first folder's branch took the typed name ('%s')",
            named.user_folders.empty() ? "-" : u8(named.user_folders[0].name).c_str());
      check(logHas("the user midi branch 1 was named"), "and the log carries that branch name: %s",
            logWith("user midi branch").c_str());
      {
         std::vector<tmv::UserFolder> users;
         for (const tmv::UserFolder &u : named.user_folders)
            users.push_back(u);
         tmv::TreeSnapshot got;
         std::wstring      gerr;
         const bool        ok = tmv::scanTree(root, users, got, gerr);
         check(ok && got.roots.size() == 3 && got.nodes[size_t(got.roots[1])].name == L"harness takes",
               "the LIBRARY tree shows that branch under its own name ('%s')",
               got.roots.size() == 3 ? u8(got.nodes[size_t(got.roots[1])].name).c_str() : "-");
      }

      // the pop-up with two folders listed and one of them named: what the pane paints there is
      // what a person sees - the list, its branch names and its bar
      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_userlist");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the settings pop-up with two folders of one's own was captured to %s",
               u8(cc.file).c_str());
         check(cc.shot.distinct > 16 && cc.shot.black < 0.03,
               "and that pop-up is painted whole (%d colours, black share %.3f)", cc.shot.distinct, cc.shot.black);
      }

      // the "x" of a row takes that folder away, and there is no button for the whole list:
      // the last row leaves the same way
      clickAt(double(tmv::settingsUserRowDelRect(panel, 1).x) + 8.0,
              double(tmv::settingsUserRowDelRect(panel, 1).y) + 8.0);
      pumpFor(pc, 620);
      const tmv::PluginState one = savedState(p);
      check(one.user_folders.size() == 1 && one.user_folders[0].path == user,
            "the x of a row takes that folder out of the list (%zu left)", one.user_folders.size());
      clearUserFolders();
      pumpFor(pc, 620);
      check(logHas("was taken away (0 left)"), "and the last row leaves the same way: %s",
            logWith("user midi folder").c_str());
      check(savedState(p).user_folder.empty() && savedState(p).user_folders.empty(),
            "so the project no longer names a folder of one's own (%s)",
            u8(savedState(p).user_folder).c_str());
      clickAt(double(tmv::settingsCloseRect(panel).x) + 8.0, double(tmv::settingsCloseRect(panel).y) + 8.0);
      pumpFor(pc, 460);
      RemoveDirectoryW(user2.c_str());

      DeleteFileW((sub + L"\\Mine_01.mid").c_str());
      DeleteFileW((sec + L"\\header").c_str());
      RemoveDirectoryW(sub.c_str());
      RemoveDirectoryW(sec.c_str());
      RemoveDirectoryW(user.c_str());
   }

   // ---- the menu of a library row ------------------------------------------
   // Right-clicking a .mid row of the LIBRARY pane opens a small menu at the pointer.
   // "Open In Explorer" shows that file in the folder holding it; the click that closes the
   // menu must not reach the pane behind it, and Esc works as well.
   {
      const auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      const auto rightAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_RBUTTONDOWN, cx, cy, MK_RBUTTON);
         pumpFor(pc, 120);
         postClick(win, WM_RBUTTONUP, cx, cy, 0);
         pumpFor(pc, 260);
      };

      const tmv::PluginState s0 = savedState(p);
      const tmv::Rect        tp = treePaneOnWindow(s0, lay_w, lay_h);
      const double          rows_y = double(tmv::treeRowsTop(tp));

      // a folded library shows folders at its top, and a folder has no menu of its own:
      // a word in the filter box brings the patterns themselves on screen
      const tmv::Rect fb = tmv::treeFilterRect(tp);
      const tmv::Rect xb = tmv::treeFilterClearRect(tp);
      clickAt(double(fb.x) + 24.0, double(fb.y) + fb.h * 0.5);
      for (int i = 0; i < 20; ++i)
         PostMessageW(win, WM_KEYDOWN, VK_BACK, 0);
      pumpFor(pc, 260);
      for (WCHAR ch : std::wstring(L"intro"))
         PostMessageW(win, WM_CHAR, WPARAM(ch), 0);
      pumpFor(pc, 620);

      const tmv::PluginState s1 = savedState(p);
      (void)s1;

      // walk the rows the pane shows, from its top down, until one answers as a pattern:
      // only a .mid row has a menu of its own, and the plug-in keeps its scroll to itself
      const double pick_x   = double(tp.x) + 60.0;
      const int    row_logs = logCount("library row:");
      double       ly_pick  = 0.0;
      bool         have_row = false;
      for (int k = 0; k < 30; ++k) {
         const double y = rows_y + double(k) * double(tmv::kRowH) + double(tmv::kRowH) * 0.5;
         if (y > double(tp.bottom()) - 6.0)
            break;
         clickAt(pick_x, y);
         if (logCount("library row:") > row_logs) {
            ly_pick  = y;
            have_row = true;
            break;
         }
      }
      check(have_row, "a .mid row of the library stands on screen (y=%.0f)", ly_pick);

      const int menu_logs = logCount("library menu opened for");
      rightAt(pick_x, ly_pick);
      check(logCount("library menu opened for") == menu_logs + 1, "a right click on a pattern opens its menu: %s",
            logWith("library menu opened for").c_str());
      const std::string opened = logWith("library menu opened for");
      if (!opt.shot.empty()) {
         CaptureCtx cc;
         cc.hwnd = win;
         cc.file = shotWithSuffix(opt.shot, L"_menu");

         cc.pc   = &pc;
         guardedCapture(cc);
         check(cc.shot.saved, "the open menu of a library row was captured to %s", u8(cc.file).c_str());
         check(cc.shot.distinct > 16 && cc.shot.black < 0.03,
               "and the window is painted whole with the menu up (%d colours, black share %.3f)", cc.shot.distinct,
               cc.shot.black);
      }

      // where the menu stands is shared geometry: the painter and the harness agree on it
      const tmv::Rect win_rect{0.0f, 0.0f, float(lay_w), float(lay_h)};
      const tmv::Rect menu = tmv::contextMenuRect(float(pick_x) + 3.0f, float(ly_pick) + 3.0f, tmv::LIB_MENU_COUNT,
                                                  win_rect);
      const tmv::Rect item = tmv::contextMenuItemRect(menu, tmv::LIB_MENU_REVEAL);
      check(menu.w > 120.0f && menu.h >= float(tmv::LIB_MENU_COUNT) * tmv::kMenuRowH && item.h > 12.0f,
            "the menu is a panel with a row of its own (%.0fx%.0f, the row %.0f px tall)", double(menu.w),
            double(menu.h), double(item.h));

      // the one command: Explorer shows the folder, the file itself selected
      const int reveal_logs = logCount("library menu open in explorer:");
      clickAt(double(item.x) + item.w * 0.5, double(item.y) + item.h * 0.5);
      pumpFor(pc, 460);
      check(logCount("library menu open in explorer:") == reveal_logs + 1,
            "Open In Explorer asks the shell for the file: %s", logWith("library menu open in explorer:").c_str());
      const size_t      at    = opened.find("library menu opened for ");
      const std::string file8 = (at == std::string::npos) ? std::string() : opened.substr(at + 24);
      check(!file8.empty() && logWith("library menu open in explorer:").find(file8) != std::string::npos,
            "and it worked on the very file that was clicked (%zu characters of path)", file8.size());

      // the command closed the menu: the next plain click selects, it does not run again
      const int cmd_logs = logCount("library menu command");
      clickAt(pick_x, ly_pick + 1.0);
      check(logCount("library menu command") == cmd_logs, "the menu went away with its command: %s",
            logWith("library menu command").c_str());

      // Esc takes it away as well
      const int esc_logs = logCount("library menu closed (the menu was closed by Esc)");
      rightAt(pick_x, ly_pick);
      PostMessageW(win, WM_KEYDOWN, VK_ESCAPE, 0);
      pumpFor(pc, 360);
      check(logCount("library menu closed (the menu was closed by Esc)") == esc_logs + 1, "Esc closes the menu: %s",
            logWith("library menu closed").c_str());

      // and a click outside only closes it: nothing behind the menu is touched
      const tmv::PluginState before   = savedState(p);
      const int              out_logs = logCount("the library menu was closed by a click on");
      rightAt(pick_x, ly_pick);
      const tmv::Clip any = before.arrangement.clips.empty() ? tmv::Clip{} : before.arrangement.clips.front();
      const ClipRect  acr = clipRectOnWindow(before, lay_w, lay_h, any.id);
      if (acr.ok)
         clickAt(acr.x + acr.w * 0.5, acr.y + acr.h * 0.5);
      else
         clickAt(lay_w * 0.75, lay_h * 0.92);
      pumpFor(pc, 460);
      check(logCount("the library menu was closed by a click on") == out_logs + 1,
            "a click outside closes the menu: %s", logWith("the library menu was closed by a click on").c_str());
      const tmv::PluginState after = savedState(p);
      check(after.arrangement.clips.size() == before.arrangement.clips.size(),
            "and the click never reached the pane behind it (%zu clips, was %zu)", after.arrangement.clips.size(),
            before.arrangement.clips.size());

      // 0.16.4: the first command of that menu hears the pattern. This is the way that works in
      // every host - a seat does not have to hit the same pixel twice inside the double-click
      // time, and a host that keeps the second press for itself still gets the sound.
      const int              play_logs = logCount("a library pattern is played from its beginning");
      const tmv::Rect        play_menu =
          tmv::contextMenuRect(float(pick_x) + 3.0f, float(ly_pick) + 3.0f, tmv::LIB_MENU_COUNT, win_rect);
      const tmv::Rect play_row = tmv::contextMenuItemRect(play_menu, tmv::LIB_MENU_PLAY);
      rightAt(pick_x, ly_pick);
      clickAt(double(play_row.x) + play_row.w * 0.5, double(play_row.y) + play_row.h * 0.5);
      pumpFor(pc, 520);
      check(logCount("a library pattern is played from its beginning") == play_logs + 1,
            "\"Preview Play\" in that menu hears the pattern of the row: %s",
            logWith("a library pattern is played from its beginning").c_str());
      double menu_playing = 0.0;
      if (g_params)
         g_params->get_value(p, kParamPreviewPlay, &menu_playing);
      check(menu_playing > 0.5, "and the preview runs on it (%.1f)", menu_playing);
      if (pc.r)
         pc.r->pushParam(kParamPreviewPlay, 0.0);
      pumpFor(pc, 300);

      clickAt(double(xb.x) + xb.w * 0.5, double(xb.y) + xb.h * 0.5); // the filter away again
      pumpFor(pc, 520);
   }

   // ---- the VIEWER lights the notes the host plays --------------------------
   // A note-on arriving on the input (a DAW keyboard, an upstream MIDI effect) lights that
   // key's row in the roll for about half a second and fades out again: the plug-in hears
   // it, the user sees where it is, without a preview running or a click anywhere.
   {
      const tmv::PluginState s0 = savedState(p);
      const tmv::Rect        view = viewerPaneOnWindow(s0, lay_w, lay_h);

      // nothing may be playing: a moving playhead would change the picture as well
      if (pc.r)
         pc.r->pushParam(kParamPreviewPlay, 0.0);
      pumpFor(pc, 400);
      postClick(win, WM_MOUSEMOVE, int((double(view.x) + double(view.w) * 0.5) * sc),
                int((double(view.y) + tmv::kHeaderH + tmv::kViewRulerH + 10.0) * sc),
                0); // a fixed hover in the information block, away from any control
      pumpFor(pc, 800); // let the light of an earlier note die out completely

      const Shot quiet = captureWindow(win, L"");
      check(!quiet.grid.empty(), "the roll was captured with nothing heard (%d samples)", int(quiet.grid.size()));

      if (pc.r) {
         pc.r->pushNoteOn(4, 36, 1.0); // the host plays the kick key
         pc.r->tick(WaveDevice::kFrames, false);
      }
      pumpFor(pc, 150); // the timer drains the heard ring and paints the light
      const Shot lit =
          captureWindow(win, opt.shot.empty() ? std::wstring() : shotWithSuffix(opt.shot, L"_heard"));
      if (!opt.shot.empty())
         check(lit.saved, "the roll with a heard note lighting a row was captured to %s",
               u8(shotWithSuffix(opt.shot, L"_heard")).c_str());
      const int  lit_diff = gridDiff(quiet, lit);
      // The light is reported by the plug-in as well, which is the check that works no
      // matter what the desktop does with this window's pixels.
      check(logHas("light their row in the roll"), "the plug-in says it lit the row of the note the host played: %s",
            logWith("light their row in the roll").c_str());
      check(logWith("light their row in the roll").find("key 36") != std::string::npos,
            "and it names the key that was heard: %s", logWith("light their row in the roll").c_str());
      if (quiet.printed && lit.printed)
         check(lit_diff > 120, "the row of a note the host just played lights up in the roll (%d points differ)",
               lit_diff);
      else
         std::printf("  note  the light is not compared point by point: this window hands back no readable "
                     "pixels in this session (%d colours in the lit capture)\n", lit.distinct);

      pumpFor(pc, 900); // longer than the light lasts
      const Shot faded = captureWindow(win, L"");
      check(gridDiff(quiet, faded) <= 12, "and that light is gone again by itself (%d points differ)",
            gridDiff(quiet, faded));
      if (quiet.printed && lit.printed && faded.printed)
         check(gridDiff(lit, faded) > 120, "the picture moved back from the lit one (%d points differ)",
               gridDiff(lit, faded));
   }

   // ---- what the mouse pointer promises -------------------------------------
   // A note one can move is a cross, the right end of a note a left / right arrow, a key
   // name an up / down arrow, a knob an up / down arrow, the loop band a four-way arrow
   // with left / right ends, and a button that answers gets the hand.
   {
      const tmv::PluginState s0 = savedState(p);
      const tmv::Rect        view  = viewerPaneOnWindow(s0, lay_w, lay_h);
      const tmv::Rect        ap    = arrangePaneOnWindow(s0, lay_w, lay_h);
      const tmv::Rect        ruler{ap.x, ap.y + tmv::kHeaderH, ap.w, tmv::kRulerH};
      const tmv::Rect        tbar{0.0f, 0.0f, float(lay_w), float(tmv::kToolbarH)};

      auto cursorName = [&](double lx, double ly) -> std::string {
         // SendMessage keeps the probe synchronous: the hover and the cursor are settled
         // when it returns, so no pumping is needed and a fine grid is cheap.
         const int cx = int(lx * sc), cy = int(ly * sc);
         SendMessageW(win, WM_MOUSEMOVE, 0, LPARAM((DWORD(WORD(cy)) << 16) | WORD(cx)));
         SendMessageW(win, WM_SETCURSOR, WPARAM(win), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
         const HCURSOR c = GetCursor();
         if (c == LoadCursorW(nullptr, IDC_CROSS))
            return "cross";
         if (c == LoadCursorW(nullptr, IDC_SIZEWE))
            return "lr";
         if (c == LoadCursorW(nullptr, IDC_SIZENS))
            return "updown";
         if (c == LoadCursorW(nullptr, IDC_SIZEALL))
            return "move";
         if (c == LoadCursorW(nullptr, IDC_HAND))
            return "hand";
         return "arrow";
      };
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };

      const tmv::Rect gk = tmv::synthGainRect(tbar);
      check(cursorName(double(gk.x) + gk.w * 0.5, double(gk.y) + gk.h * 0.5) == "updown",
            "over the gain knob of the built-in source the pointer is an up / down arrow");
      const tmv::Rect vk = tmv::outVelKnobRect(tbar);
      check(cursorName(double(vk.x) + vk.w * 0.5, double(vk.y) + vk.h * 0.5) == "updown",
            "the same over the velocity knob of the outgoing MIDI, at the top of the window");
      const tmv::Rect vw = tmv::viewerVelKnobRect(viewerPaneOnWindow(s0, lay_w, lay_h));
      check(cursorName(double(vw.x) + vw.w * 0.5, double(vw.y) + vw.h * 0.5) == "updown",
            "and over the one dial the VIEWER keeps under its roll (0.16.5: its pan dial is gone)");
      const tmv::Rect sb = tmv::synthBtnRect(tbar);
      check(cursorName(double(sb.x) + sb.w * 0.5, double(sb.y) + sb.h * 0.5) == "hand",
            "a button that can be pressed gets the hand");

      // ---- the two ends of an arrange clip --------------------------------
      // 0.15.0: both can be pulled. The hatched left one used to keep the plain arrow, so
      // nobody ever tried it: the pointer now says "left / right" there too.
      uint64_t wide_id = 0; // the widest item on screen: what the roll edits below are for
      ClipRect wide;
      {
         for (const tmv::Clip &c : s0.arrangement.clips) {
            const ClipRect rcr = clipRectOnWindow(s0, lay_w, lay_h, c.id);
            if (rcr.ok && (!wide.ok || rcr.w > wide.w)) {
               wide    = rcr;
               wide_id = c.id;
            }
         }
         check(wide_id != 0, "an arrange item is on screen to hover its left end");
         if (wide_id) {
            check(cursorName(double(wide.x) + 3.0, double(wide.y) + wide.h * 0.5) == "lr",
                  "over the left end of a clip the pointer is a left / right arrow - a drag makes the clip longer "
                  "the other way (at %.0f,%.0f)",
                  double(wide.x) + 3.0, double(wide.y) + wide.h * 0.5);
            check(cursorName(double(wide.x + wide.w) - 3.0, double(wide.y) + wide.h * 0.5) == "lr",
                  "and the same over its right end, which changes the length");
         }
      }

      // the loop band: switch the range of the ruler on, hover its middle and one of its ends
      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_ALL));
      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_LOOP));
      const tmv::PluginState sl = savedState(p);
      const double            ppb = std::max(1.0, sl.arrangement.px_per_beat);
      const double xa = double(ap.x) + (sl.loop_start_beat - sl.arrangement.view_beat) * ppb;
      const double xb = double(ap.x) + (sl.loop_end_beat - sl.arrangement.view_beat) * ppb;
      const tmv::Rect le = tmv::loopEdgeRect(ruler, float(xa));
      check(cursorName(double(le.x) + le.w * 0.5, double(le.y) + le.h * 0.5) == "lr",
            "over an end of the loop band the pointer is a left / right arrow");
      const tmv::Rect band = tmv::loopBandRect(ruler, float(xa) + tmv::kLoopEdgeW, float(xb) - tmv::kLoopEdgeW);
      check(cursorName(double(band.x) + band.w * 0.5, double(band.y) + band.h * 0.5) == "move",
            "over the band itself it is a four-way arrow (the whole range follows)");
      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_LOOP)); // off again for the checks below

      // the roll, while its notes are being edited: exactly one item has to be picked
      clickRect(tmv::arrangeButtonRect(ap, tmv::ARR_BTN_ALL)); // every clip is selected: this clears it
      {
        // A press on the empty arrange background - one that never moved - is what takes the
        // selection away. Any spot the clips do not cover will do: the point is to start from
        // nothing selected, so that the click on one clip below leaves **exactly one** (with
        // several still lit the VIEWER keeps showing the library file, and "edit" has nothing
        // to edit - the note cursors below would then be looking for notes that are not there).
         const tmv::PluginState sc0 = savedState(p);
         const tmv::Rect        body = tmv::arrangeBodyRect(ap);
         bool                   cleared = false;
         for (double py = double(body.y) + 4.0; py < double(body.bottom()) - 4.0 && !cleared; py += 12.0) {
            for (double px = double(body.x) + 6.0; px < double(body.right()) - 6.0 && !cleared; px += 24.0) {
               bool on_clip = false;
               for (const tmv::Clip &c : sc0.arrangement.clips) {
                  const ClipRect r0 = clipRectOnWindow(sc0, lay_w, lay_h, c.id);
                  if (r0.ok && px >= r0.x - 2.0 && px <= r0.x + r0.w + 2.0 && py >= r0.y - 2.0
                      && py <= r0.y + r0.h + 2.0) {
                     on_clip = true;
                     break;
                  }
               }
               if (on_clip)
                  continue;
               clickAt(px, py);
               cleared = true;
            }
         }
      }
      // The item this section edits is the widest one that stands on the arrange area - the same
      // one the two ends were hovered on just above. Whatever was selected before is gone with
      // the click on the empty background, so the click below leaves **exactly one** lit, which
      // is the only case "edit" accepts.
      const uint64_t one = wide_id ? wide_id : [&]() {
         for (const tmv::Clip &c : savedState(p).arrangement.clips)
            return c.id;
         return uint64_t(0);
      }();
      const ClipRect cr2 = wide.ok ? wide : clipRectOnWindow(savedState(p), lay_w, lay_h, one);
      check(cr2.ok, "that item can be reached in the arrange area (%.0fx%.0f at %.0f,%.0f)", cr2.w, cr2.h, cr2.x,
            cr2.y);
      clickAt(double(cr2.x) + cr2.w * 0.5, double(cr2.y) + cr2.h * 0.5); // one item selected
      clickRect(tmv::viewerEditRect(view));                          // "edit"
      // What the two checks that follow depend on, said out loud: this item is the one the roll
      // edits, and how many notes it brought with it.
      check(logHas("opened in the note editor"), "\"edit\" took that item into the note editor: %s",
            logWith("opened in the note editor").c_str());
      const double wheel_x = (double(view.x) + double(view.w) * 0.55) * sc;
      const double wheel_y = (double(view.y + tmv::kViewRulerH) + 130.0) * sc;
      // The zoom this section needs is asked for, not assumed. A note promises three things to
      // the pointer - a body that moves it, two ends that lengthen it, a band along its top edge
      // that takes the strength up or down - and all three have to be somewhere the pointer can
      // stand: rows tall enough for the band (twelve points) while still showing a good piece of
      // the kit, and beats wide enough for a hit to keep a body between its two handles. The roll
      // says what it stands at ("roll row: …"), so the two axes are walked to those ranges.
      struct Geo {
         double px = 0.0, py = 0.0, row_h = 0.0, top = 0.0, scroll = 0.0;
         double left = 0.0, ppb = 0.0, first = 0.0, wfrom = 0.0, wto = 0.0;
         int    key = -1, lo = 0, hi = 0;
      };
      auto readGeo = [](const std::string &line, Geo &g) {
         return std::sscanf(line.c_str(),
                            "roll row: the press at %lf,%lf stands on key %d (rows %lf px tall from y %lf, "
                            "keys %d..%d, scrolled %lf px, roll x %lf, %lf px per beat, first beat %lf, "
                            "window %lf .. %lf beats)",
                            &g.px, &g.py, &g.key, &g.row_h, &g.top, &g.lo, &g.hi, &g.scroll, &g.left, &g.ppb,
                            &g.first, &g.wfrom, &g.wto) == 13;
      };
      auto geoNow = [&]() {
         clickAt(double(view.x) + 24.0, double(view.y + tmv::kViewRulerH) + 150.0); // the key names answer
         Geo g;
         if (readGeo(logWith("roll row:"), g))
            return g;
         return Geo{};
      };
      auto zoomRows = [&](int notches) {
         wheelAt(win, int(wheel_x), int(wheel_y), notches, true, true);
         pumpFor(pc, 240);
      };
      auto zoomBeats = [&](int notches) {
         wheelAt(win, int(wheel_x), int(wheel_y), notches, true, false);
         pumpFor(pc, 240);
      };
      bool geo_known = false;
      Geo  gg; // what the roll answered last: the numbers a failing probe is reported with
      for (int i = 0; i < 20; ++i) {
         Geo g = geoNow();
         if (g.row_h <= 0.0)
            break;
         geo_known = true;
         gg        = g;
         if (g.row_h < 16.0) { zoomRows(2); continue; }
         if (g.row_h > 30.0) { zoomRows(-2); continue; }
         if (g.ppb < 26.0) { zoomBeats(2); continue; }
         if (g.ppb > 60.0) { zoomBeats(-2); continue; }
         break;
      }
      if (!geo_known) {
         // no answer to ask: the notches this section has always used
         for (int i = 0; i < 8; ++i)
            zoomBeats(2);
         for (int i = 0; i < 6; ++i)
            zoomRows(2);
      }
      bool saw_cross = false, saw_lr = false, saw_band = false, saw_lr_left = false;
      double band_x = 0.0, band_y = 0.0; // the first place a note's velocity band was found
      double left_x = 0.0, left_y = 0.0; // ... and a note's left end (new in 0.15.1)
      const double roll_x0 = double(view.x) + 56.0;  // past the key-name gutter
      const double roll_x1 = double(view.right()) - 26.0; // and clear of the velocity knob
      const double roll_y0 = double(view.y + tmv::kViewRulerH) + 70.0;  // below the header and the info lines
      const double roll_y1 = double(view.bottom()) - 34.0;
      // the left end gets pulled sideways below, so the hit aimed at stands far enough from the
      // right hand end of the roll for that pull to have room
      const double pull_room = 170.0;
      // Which of the two ends of a note a `lr` point sits on. The note's own body - the cross,
      // or its top band - lies inside it: to the right of the left end, to the left of the right
      // end. The couple of pixels beside the handle is what decides, because a drum fill is a row
      // of hits standing a breath apart: the hit before this one must not count, only the note the
      // handle belongs to. A long note keeps its body further off, so the reach to the right is
      // longer than the one to the left.
      auto bodyNear = [&](double qx, double qy) {
         const std::string c = cursorName(qx, qy);
         return c == "cross" || c == "updown";
      };
      auto leftEndHere = [&](double px, double py) {
         for (double s = 2.0; s <= 14.0; s += 2.0)
            if (bodyNear(px - s, py))
               return false; // a body this close to the left: the handle belongs to its right end
         for (double s = 2.0; s <= 44.0; s += 2.0)
            if (bodyNear(px + s, py))
               return true; // the note goes on to the right: this end is its start
         return false;      // nothing of the sort to be found on either side
      };
      // Where the pointer is asked what it promises: at the notes themselves, out of the item's
      // own file and the geometry the roll reports painting them with. Walking the whole pane in
      // two-pixel steps used to be the way (13,100 questions), and it missed every time the view
      // happened to stand on a part of the pattern with nothing in it.
      tmv::MidiData probe_file;
      const tmv::PluginState probed = savedState(p); // the state lives as long as the clip below
      const tmv::Clip       *edited = probed.arrangement.find(one);
      const bool   have_hits = edited && tmv::parseMidiFile(edited->path, probe_file);
      const double probe_div = (have_hits && probe_file.division > 0) ? double(probe_file.division) : 9600.0;
      check(have_hits && !probe_file.notes.empty(), "the item under the pointer brings its %zu hits along",
            have_hits ? probe_file.notes.size() : size_t(0));
      struct Aim {
         double x_mid = 0.0, y_mid = 0.0, x_l = 0.0, x_r = 0.0, y_top = 0.0, wide = 0.0;
      };
      // the four places of one hit, in window coordinates: its middle (a body to move), its two
      // ends (which lengthen it) and the edge its strength is struck on
      auto aimAt = [&](const tmv::Note &n, const Geo &r) {
         Aim  a;
         const double beat = double(n.tick) / probe_div;
         a.wide  = (std::max(0.0, n.dur) / probe_div) * r.ppb;
         a.x_l   = r.left + (beat - r.first) * r.ppb;
         a.x_r   = a.x_l + a.wide;
         a.x_mid = a.x_l + a.wide * 0.5;
         const float vh = std::max(1.0f, float(r.row_h) - (r.row_h > 5.0 ? 2.0f : 0.0f));
         a.y_top = r.top - r.scroll + double(r.hi - n.key) * r.row_h + 1.0;
         a.y_mid = a.y_top + double(vh) * 0.5;
         return a;
      };
      Geo g = gg;
      // The hits are looked at widest first: a long one keeps a body between its two handles, so
      // the gestures below can be made on it without pushing one end past the other. The beat
      // axis is walked in until that widest hit is comfortably wide on the screen.
      std::vector<size_t> order;
      for (size_t i = 0; have_hits && i < probe_file.notes.size(); ++i)
         order.push_back(i);
      std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
         return probe_file.notes[a].dur > probe_file.notes[b].dur;
      });
      for (int i = 0; have_hits && i < 10; ++i) {
         bool wide_enough = false;
         for (const tmv::Note &n : probe_file.notes)
            if ((std::max(0.0, n.dur) / probe_div) * g.ppb >= 26.0) {
               wide_enough = true;
               break;
            }
         if (wide_enough)
            break;
         zoomBeats(2);
         const Geo now = geoNow();
         if (now.row_h <= 0.0)
            break;
         g = gg = now;
      }
      int   hits_aimed = 0;
      int   skip_thin = 0, skip_key = 0, skip_x = 0, skip_y = 0;
      double left_wide = 0.0; // how wide the hit whose left end was found really is
      const auto aimInside = [&](const Aim &a) {
         return a.x_l > roll_x0 + 8.0 && a.x_r + pull_room < roll_x1 - 8.0 && a.y_top > roll_y0
                && a.y_mid + 2.0 < roll_y1;
      };
      for (size_t oi = 0; have_hits && oi < order.size() && !(saw_cross && saw_lr && saw_band && saw_lr_left); ++oi) {
         const tmv::Note &n = probe_file.notes[order[oi]];
         if ((std::max(0.0, n.dur) / probe_div) * g.ppb < 26.0) {
            ++skip_thin;
            continue; // too thin to hold a body between its two handles
         }
         if (n.key < g.lo || n.key > g.hi) {
            ++skip_key;
            continue; // a row the roll does not show at all
         }
         for (int round = 0; round < 8; ++round) {
            const Aim  a    = aimAt(n, g);
            const bool x_ok = a.x_l > roll_x0 + 8.0 && a.x_r + pull_room < roll_x1 - 8.0;
            const bool y_ok = a.y_top > roll_y0 && a.y_mid + 2.0 < roll_y1;
            if (x_ok && y_ok)
               break;
            if (!x_ok) {
               // the beats sideways (Shift + wheel): that hit a third of the way in from the left
               const double len   = std::max(0.05, g.wto - g.wfrom);
               const double per   = std::max(0.05, 0.1 * len);
               const double want  = double(n.tick) / probe_div - 0.35 * len;
               int          slide = int(std::lround((want - g.first) / per));
               if (slide == 0)
                  slide = want > g.first ? 1 : -1;
               wheelAt(win, int(wheel_x), int(wheel_y), std::max(-8, std::min(8, slide)), false, true);
            } else {
               // the rows up / down (the plain wheel): that hit into the middle of the band
               const double dy    = aimAt(n, g).y_mid - 0.5 * (roll_y0 + roll_y1);
               int          notch = int(std::lround(dy / (3.0 * std::max(1.0, g.row_h))));
               if (notch == 0)
                  notch = dy > 0.0 ? 1 : -1;
               wheelAt(win, int(wheel_x), int(wheel_y), std::max(-8, std::min(8, notch)), false, false);
            }
            pumpFor(pc, 220);
            const Geo now = geoNow();
            if (now.row_h <= 0.0)
               break;
            g = gg = now;
         }
         const Aim a = aimAt(n, g);
         if (!aimInside(a)) {
            if (a.x_l <= roll_x0 + 8.0 || a.x_r + pull_room >= roll_x1 - 8.0)
               ++skip_x;
            else
               ++skip_y;
            continue;
         }
         ++hits_aimed;
         if (!saw_cross && cursorName(a.x_mid, a.y_mid) == "cross")
            saw_cross = true;
         if (!saw_lr && cursorName(a.x_r - 3.0, a.y_mid) == "lr")
            saw_lr = true;
         if (!saw_lr_left && cursorName(a.x_l + 3.0, a.y_mid) == "lr" && leftEndHere(a.x_l + 3.0, a.y_mid)) {
            saw_lr_left = true;
            left_x      = a.x_l + 3.0;
            left_y      = a.y_mid;
            left_wide   = a.wide;
         }
         if (!saw_band && cursorName(a.x_mid, a.y_top + 1.5) == "updown") {
            saw_band = true;
            band_x   = a.x_mid;
            band_y   = a.y_top + 1.5;
         }
      }
      check(hits_aimed > 0, "the roll was aimed at %d of its %zu hits (%d too thin, %d off the rows, %d off "
                            "the beats, %d where the pointer could not rest: rows %.1f px, keys %d..%d, %.1f "
                            "px per beat, first beat %.2f, window %.2f .. %.2f)",
            hits_aimed, have_hits ? probe_file.notes.size() : size_t(0), skip_thin, skip_key, skip_x, skip_y,
            g.row_h, g.lo, g.hi, g.ppb, g.first, g.wfrom, g.wto);
      check(saw_cross, "over a note in the roll the pointer is a cross - a drag moves it");
      check(saw_lr, "over the right end of a note it is a left / right arrow - a drag lengthens it");
      // 0.15.1: the left end answers the same way. Without it the only way to change where a hit
      // starts was to move the whole note and lose the place its end lands on.
      check(saw_lr_left, "over the left end of a note it is a left / right arrow too - a drag moves its start "
                         "(at %.0f,%.0f; rows %.1f px, keys %d..%d, %.1f px per beat)",
            left_x, left_y, gg.row_h, gg.lo, gg.hi, gg.ppb);
      // 0.15.0: the band along the top edge of a note turns the pointer into an up / down arrow,
      // and dragging there moves the strength of the hit instead of its place. 0.15.1: the bottom
      // edge lost its band - it is the edge of the note again, and the pointer stays a cross there.
      check(saw_band, "over the top band of a note it is an up / down arrow - a drag sets its strength "
                      "(%d of the item's %zu hits stood where the pointer could be put on them)",
            hits_aimed, have_hits ? probe_file.notes.size() : size_t(0));
      if (saw_band) {
         // Straight down from that band the pointer must never promise another grip: a second
         // up / down strip along the bottom edge was the old band, and it changed the very same
         // strength the top one already changes.
         bool band_below = false;
         for (double dy = tmv::kNoteVelBand + 2.0; dy < 28.0; dy += 2.0) {
            const std::string c = cursorName(band_x, band_y + dy);
            if (c == "arrow")
               break; // the pointer left the note: there is nothing of the sort under it
            if (c == "updown") {
               band_below = true;
               break;
            }
         }
         check(!band_below, "down the note the pointer stays a cross - only its top edge carries the band");
      }
      if (saw_band) {
         // ... and the gesture that cursor promises: grab the band, carry the pointer up, the
         // note ends louder. One "undo" gives the old number back, which is what makes trying
         // the strength out on a whole fill safe.
         const int was = logCount("grabbed for the drag (its velocity band");
         dragPointer(win, int(band_x * sc), int(band_y * sc), int(band_x * sc), int((band_y - 14.0) * sc), 8);
         pumpFor(pc, 420);
         check(logCount("grabbed for the drag (its velocity band") == was + 1,
               "a press on that band grabbed the note for a strength drag: %s",
               logWith("grabbed for the drag").c_str());
         check(logHas("notes set to velocity"), "and the drag ended with the force written: %s",
               logWith("by the band drag").c_str());
         clickRect(tmv::undoBtnRect(tbar));
         pumpFor(pc, 360);
         check(logHas("undo: the velocity of a note"), "\"undo\" gave the old force back: %s",
               logWith("undo: ").c_str());
      }
      if (saw_lr_left) {
         // The gesture the left end promises: the note's start rides with the pointer and the
         // end that other handle owns stays exactly where it was. The pull goes to the right
         // (shortening the note) because a drum pattern's first hit starts at beat 0 and cannot
         // be pulled further back, and far enough to pass one step of the roll's grid - a tug
         // shorter than that stays on the grid and moves nothing at all. The span the plug-in
         // writes when the drag ends carries both numbers, so this is measured and not merely
         // logged as "something was edited".
         const int    was     = logCount("grabbed for the drag (its left end");
         // A tug shorter than one step of the roll's grid stays on the grid and moves nothing, and
         // one longer than the hit itself would push the start past the end the other handle owns -
         // and the hits of a fill are shorter than a step of that grid, so `Shift` holds the grid
         // off for this one and the pointer's own number is what the note gets.
         const double pull    = std::min(150.0, std::max(10.0, left_wide * 0.4));
         const double to_x    = std::min(left_x + pull, roll_x1 - 8.0);
         dragPointer(win, int(left_x * sc), int(left_y * sc), int(to_x * sc), int(left_y * sc), 12, MK_SHIFT);
         pumpFor(pc, 420);
         check(logCount("grabbed for the drag (its left end") == was + 1,
               "a press on the left end grabbed the note for a length drag: %s",
               logWith("grabbed for the drag").c_str());
         double a0 = 0.0, b0 = 0.0, a1 = 0.0, b1 = 0.0;
         const bool parsed =
             std::sscanf(logWith("the length drag from the left end took the selection").c_str(),
                         "gui: the length drag from the left end took the selection %lf .. %lf beats to "
                         "%lf .. %lf beats",
                         &a0, &b0, &a1, &b1) == 4;
         check(parsed && std::fabs(b1 - b0) < 1e-3 && a1 > a0 + 1e-6,
               "and that drag moved the note's start %.3f -> %.3f beats while its end stayed put at %.3f: %s",
               a0, a1, b0, logWith("the length drag").c_str());
         clickRect(tmv::undoBtnRect(tbar));
         pumpFor(pc, 360);
         check(logHas("undo: the length of a note"), "\"undo\" gave the old length back: %s",
               logWith("undo: ").c_str());
      }
      check(cursorName(double(view.x) + 30.0, double(view.y + tmv::kViewRulerH) + 120.0) == "updown",
            "over a key name it is an up / down arrow - the rows run that way");
      clickRect(tmv::viewerEditRect(view)); // "done"
      clickRect(tmv::viewerFitRect(view));  // ... and the roll is back at its usual scale
      pumpFor(pc, 320);
   }



   // ---- the corner grip asks the host to resize, the painting follows ------
   const int gx = int(pw - 4.0);
   const int gy = int(ph - 4.0);
   dragPointer(win, gx, gy, gx + int(80.0 * sc), gy + int(60.0 * sc));
   pumpFor(pc, 500);

   uint32_t nw = 0, nh = 0;
   if (g_gui && g_gui->get_size)
      g_gui->get_size(p, &nw, &nh);
   check(g_resize_requests > 0, "the corner grip asked the host for a new size (%d requests)", g_resize_requests);
   check(nw + 8 >= pw + 100u && nh + 8 >= ph + 75u, "the window followed the grip: %ux%u (was %ux%u)", nw, nh, pw, ph);

   // ---- the piano roll took the note list's place: it zooms and pans -------
   const double tree_now = savedState(p).tree_width;
   const int    vpx      = int((tree_now + 60.0) * sc);
   const int    vpy      = int((double(tmv::kToolbarH) + 120.0) * sc);
   wheelAt(win, vpx, vpy, 4, true, true); // Ctrl+Shift = zoom the key rows in
   pumpFor(pc, 260);
   wheelAt(win, vpx, vpy, 3, false); // the plain wheel pans the zoomed roll
   pumpFor(pc, 260);
   const double roll_scroll = savedState(p).viewer_scroll;
   check(roll_scroll > 4.0, "the piano roll zooms and pans (offset %.0f px), the note list is gone", roll_scroll);

   // ---- what the VIEWER reports about the file, and how the rows step -------
   {
      // the plug-in says what every pattern it reads really holds: the force the file
      // writes its notes with (what the preview plays with), and the counts of the control
      // messages, the texts and the tempo marks it carries
      const std::string seen = logWith("notes, force ");
      int lo = 0, hi = 0, notes = 0;
      const bool parsed =
         std::sscanf(seen.c_str(), "midi: %*[^-] - %d notes, force %d..%d", &notes, &lo, &hi) == 3;
      check(parsed, "the plug-in reports what a pattern holds: %s", seen.c_str());
      check(parsed && hi > 0 && lo <= hi, "including the force it was written with (%d..%d)", lo, hi);
      check(parsed && hi > lo, "and the library really varies that force (%d..%d)", lo, hi);
      check(logHas("tempo mark"), "and the count of the tempo marks of that file");

      // the key rows move in half pixel steps, never a third of a pixel here and there
      const tmv::PluginState s0 = savedState(p);
      const tmv::Rect        view = viewerPaneOnWindow(s0, lay_w, lay_h);
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 220);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };
      clickRect(tmv::viewerFitRect(view)); // start from a fitted roll
      bool halves = true;
      int  moved  = 0;
      for (int i = 0; i < 6; ++i) {
         clickRect(tmv::viewerKeyZoomInRect(view));
         const std::string line = logWith("the roll zoomed its key rows");
         double px = 0.0;
         int    keys = 0, was = 0, now = 0;
         if (std::sscanf(line.c_str(),
                         "gui: the roll zoomed its key rows to %lf pixels per row (%d keys shown, "
                         "%*lf fits, the key %d under the pointer stayed at %d)",
                         &px, &keys, &was, &now) == 4) {
            ++moved;
            if (std::fabs(px - std::round(px)) > 1e-6)
               halves = false;
         }
      }
      check(moved >= 4, "the row zoom buttons answered (%d of 6 presses reported a new height)", moved);
      check(halves, "a key row changes height in whole pixels (never a third of a pixel here and there)");
      clickRect(tmv::viewerFitRect(view)); // the roll is fitted again for what follows
      pumpFor(pc, 240);
   }

   // ---- the note map table leaves room for its own caption ------------------
   {
      const tmv::PluginState s1 = savedState(p);
      const tmv::Rect        tp = treePaneOnWindow(s1, lay_w, lay_h);
      const tmv::Rect        head = tmv::mapHeadRect(tp);
      auto overlaps = [](const tmv::Rect &a, const tmv::Rect &b) {
         return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
      };
      check(!overlaps(head, tmv::mapAddRect(tp)) && !overlaps(head, tmv::mapClearRect(tp))
                && !overlaps(head, tmv::mapSaveRect(tp)) && !overlaps(head, tmv::mapNameRect(tp)),
            "the \"N rule(s), N on\" line has a band of its own, clear of the buttons (y %.0f, h %.0f)",
            double(head.y), double(head.h));
      check(double(tmv::mapRowsTop(tp)) >= double(head.bottom()) - 0.5,
            "and the rules start below that band instead of under it (%.0f against %.0f)",
            double(tmv::mapRowsTop(tp)), double(head.bottom()));
      const tmv::Rect learn = tmv::mapLearnRect(tp);
      check(learn.w > 20.0f && learn.h > 8.0f && learn.right() <= tp.right() && learn.x >= head.x,
            "the table carries a \"learn\" button in that band (%.0fx%.0f)", double(learn.w), double(learn.h));

      // and a rule can take its two keys from what is played on the input: `learn`, then
      // the key as it stands in the files, then the key it should sound as
      auto clickAt = [&](double lx, double ly) {
         const int cx = int(lx * sc), cy = int(ly * sc);
         postClick(win, WM_MOUSEMOVE, cx, cy, 0);
         pumpFor(pc, 60);
         postClick(win, WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
         pumpFor(pc, 80);
         postClick(win, WM_LBUTTONUP, cx, cy, 0);
         pumpFor(pc, 240);
      };
      auto clickRect = [&](const tmv::Rect &r) { clickAt(double(r.x) + r.w * 0.5, double(r.y) + r.h * 0.5); };

      clickRect(tmv::treeTabRect(tp, 1)); // the NOTE MAP tab
      const int rules_before = savedState(p).note_map.count();
      const int listening    = logCount("waits for a key from the input");
      clickRect(tmv::mapLearnRect(tp));
      check(logCount("waits for a key from the input") == listening + 1,
            "\"learn\" put the table in listening state");
      check(savedState(p).note_map.count() == rules_before,
            "and the press alone added nothing - a rule waits for a key that really arrives (%d rules, was %d)",
            savedState(p).note_map.count(), rules_before);
      if (pc.r) {
         pc.r->pushNoteOn(8, 40, 1.0); // E2 arrives on the plug-in's note input
         pc.r->run(1, 64, false);
         pumpFor(pc, 600);
         check(logHas("took its source from the input"), "the key played on the input became the source");
         check(savedState(p).note_map.count() == rules_before + 1,
               "and that detected key is what made the rule (%d rules, was %d)", savedState(p).note_map.count(),
               rules_before);
         pc.r->pushNoteOn(8, 52, 1.0); // and the key it should answer with
         pc.r->run(1, 64, false);
         pumpFor(pc, 600);
         check(logHas("learned from the input"), "the second played key became its target");
         const tmv::PluginState m1 = savedState(p);
         check(m1.note_map.remap(40) == 52, "the rule now maps the two keys that were played (%d -> %d)", 40,
               m1.note_map.remap(40));
      }

      // ---- the right click of the learn button: "multiple learn" (0.15.4) ----------------
      // The button answers a right click with the two ways it can listen. `multiple learn` does
      // not stop when a rule is complete: every further pair of keys played on the input makes
      // another rule, and pressing the button - which says "listening" - is what ends it.
      {
         const tmv::Rect   learn = tmv::mapLearnRect(tp);
         const double      lx    = double(learn.x) + learn.w * 0.5;
         const double      ly    = double(learn.y) + learn.h * 0.5;
         const auto        rightAt = [&](double rx, double ry) {
            const int cx = int(rx * sc), cy = int(ry * sc);
            postClick(win, WM_MOUSEMOVE, cx, cy, 0);
            pumpFor(pc, 60);
            postClick(win, WM_RBUTTONDOWN, cx, cy, MK_RBUTTON);
            pumpFor(pc, 120);
            postClick(win, WM_RBUTTONUP, cx, cy, 0);
            pumpFor(pc, 260);
         };

         const int menu_logs = logCount("the note map learn menu opened");
         rightAt(lx, ly);
         check(logCount("the note map learn menu opened") == menu_logs + 1,
               "a right click on \"learn\" opens its own menu: %s", logWith("learn menu opened").c_str());

         const tmv::Rect win_rect{0.0f, 0.0f, float(lay_w), float(lay_h)};
         const tmv::Rect menu = tmv::contextMenuRect(float(lx) + 3.0f, float(ly) + 3.0f, int(tmv::MAP_MENU_COUNT),
                                                     win_rect);
         const tmv::Rect item = tmv::contextMenuItemRect(menu, tmv::MAP_MENU_MULTI);
         check(menu.h >= float(tmv::MAP_MENU_COUNT) * tmv::kMenuRowH && item.w > 40.0f,
               "and that menu carries a row of its own for \"multiple learn\" (%.0fx%.0f)", double(menu.w),
               double(menu.h));

         const int chosen = logCount("the note map learn menu chose multiple learn");
         clickAt(double(item.x) + item.w * 0.5, double(item.y) + item.h * 0.5);
         check(logCount("the note map learn menu chose multiple learn") == chosen + 1,
               "\"multiple learn\" starts the listening: %s", logWith("chose multiple learn").c_str());

         if (pc.r) {
            const int rules_multi = savedState(p).note_map.count();
            pc.r->pushNoteOn(8, 41, 1.0);
            pc.r->run(1, 64, false);
            pumpFor(pc, 600);
            pc.r->pushNoteOn(8, 53, 1.0);
            pc.r->run(1, 64, false);
            pumpFor(pc, 600);
            check(savedState(p).note_map.count() == rules_multi + 1,
                  "the first pair of played keys made a rule (%d rules, was %d)", savedState(p).note_map.count(),
                  rules_multi);
            const int goes_on = logCount("learned from the input, listening goes on");
            check(goes_on >= 1, "and the table says it keeps listening: %s", logWith("listening goes on").c_str());

            pc.r->pushNoteOn(8, 42, 1.0);
            pc.r->run(1, 64, false);
            pumpFor(pc, 600);
            pc.r->pushNoteOn(8, 54, 1.0);
            pc.r->run(1, 64, false);
            pumpFor(pc, 600);
            check(logCount("learned from the input, listening goes on") >= goes_on + 1,
                  "the second pair made another rule with no further press of the button");
            check(savedState(p).note_map.count() == rules_multi + 2, "%d rules now, was %d",
                  savedState(p).note_map.count(), rules_multi);

            // the listening button is what ends it
            const int stopped = logCount("stopped listening for a key");
            clickRect(learn);
            check(logCount("stopped listening for a key") == stopped + 1,
                  "pressing the \"listening\" button ends multiple learn: %s", logWith("stopped listening").c_str());
            const int rules_end = savedState(p).note_map.count();
            pc.r->pushNoteOn(8, 43, 1.0);
            pc.r->run(1, 64, false);
            pumpFor(pc, 600);
            check(savedState(p).note_map.count() == rules_end, "and a key after that adds nothing any more (%d rules)",
                  savedState(p).note_map.count());
         }
      }
      clickRect(tmv::mapClearRect(tp)); // the table is empty again for what follows
      clickRect(tmv::treeTabRect(tp, 0)); // and the left pane shows the library again
      pumpFor(pc, 300);
   }

   if (!opt.shot.empty()) {
      CaptureCtx cc;
      cc.hwnd = win;
      cc.file = shotWithSuffix(opt.shot, L"_resized");

      cc.pc   = &pc;
      guardedCapture(cc);
      resized = cc.shot;
      check(resized.saved, "the resized window was captured to %s", tmv::utf8FromWide(cc.file).c_str());
      check(resized.width == int(nw) && resized.height == int(nh),
            "the render target matches the new client size (%dx%d)", resized.width, resized.height);
      check(resized.distinct > 16 && resized.dominant < 0.9, "the resized window repainted (%d colours, largest %.2f)",
            resized.distinct, resized.dominant);
      check(resized.black < 0.03, "no stripe of unpainted window left after the resize (black share %.3f)",
            resized.black);
   }
}

// save -> parse with the core reader -> load again, plus a corrupted payload
void verifyState(const clap_plugin_t *p, const Options &opt, size_t expect_clips) {
   std::printf("\n[state]\n");

   const std::vector<uint8_t> bytes = saveStateToMemory(p);
   check(!bytes.empty(), "state save produced %zu bytes", bytes.size());

   tmv::PluginState back;
   tmv::BinReader   reader(bytes.data(), bytes.size());
   check(tmv::readPluginState(back, reader), "the payload is readable by the core state reader");
   check(back.arrangement.clips.size() == expect_clips, "the payload holds %zu clips",
         back.arrangement.clips.size());
   check(!back.root_folder.empty(), "the root folder survived: %s", u8(back.root_folder).c_str());
   check(back.ppq == 9600, "the merged file ppq is %d", back.ppq);

   if (!opt.state_file.empty())
      check(tmv::writeFileBytes(opt.state_file, bytes.data(), bytes.size()), "the state was written to %s",
            u8(opt.state_file).c_str());

   std::vector<uint8_t> broken = bytes;
   if (broken.size() > 8)
      broken[1] = uint8_t(broken[1] ^ 0xA5); // damage the magic
   check(!loadStateFromMemory(p, broken), "a corrupted payload is refused");
   check(loadStateFromMemory(p, bytes), "the same payload can be loaded again");
}

// ports + parameters, the bookkeeping every DAW does before loading a project
void verifyPortsAndParams(const clap_plugin_t *p) {
   std::printf("\n[ports + parameters]\n");

   const auto *ap = static_cast<const clap_plugin_audio_ports_t *>(p->get_extension(p, CLAP_EXT_AUDIO_PORTS));
   const auto *np = static_cast<const clap_plugin_note_ports_t *>(p->get_extension(p, CLAP_EXT_NOTE_PORTS));
   g_params       = static_cast<const clap_plugin_params_t *>(p->get_extension(p, CLAP_EXT_PARAMS));

   check(ap && ap->count && ap->count(p, false) == 1, "one main audio output is advertised");
   clap_audio_port_info_t ai;
   std::memset(&ai, 0, sizeof(ai));
   check(ap && ap->get && ap->get(p, 0, false, &ai), "audio port 0 details");
   check(ai.channel_count == 2 && (ai.flags & CLAP_AUDIO_PORT_IS_MAIN), "stereo main output, id %u", ai.id);
   check(ai.port_type && std::strcmp(ai.port_type, CLAP_PORT_STEREO) == 0, "the port type is stereo");

   check(np && np->count && np->count(p, true) == 1, "one note input");
   check(np && np->count(p, false) == 1, "one note output so a downstream drum instrument can be fed");
   clap_note_port_info_t ni;
   std::memset(&ni, 0, sizeof(ni));
   check(np && np->get && np->get(p, 0, false, &ni), "note output details");
   check((ni.supported_dialects & CLAP_NOTE_DIALECT_CLAP) != 0, "the note output speaks the clap note dialect");

   check(g_params && g_params->count, "clap.params is present");
   const uint32_t count = g_params->count(p);
   check(count == 9, "%u parameters (the synth switch, the preview tempo and the host follow included)",
         count);
   bool has_audio_out = false;
   bool audio_default_off = false; // the built-in synth is off until asked for
   bool has_tempo     = false;
   bool has_follow    = false;
   for (uint32_t i = 0; i < count; ++i) {
      clap_param_info_t info;
      std::memset(&info, 0, sizeof(info));
      if (!g_params->get_info(p, i, &info))
         continue;
      if (info.name && std::strcmp(info.name, "Internal Audio Out") == 0) {
         has_audio_out = true;
         // The declared default is off: a project that says nothing keeps its
         // audio-out silent, and the DAW's own drum instrument makes the sound.
         // (The live value may still read On - the user's settings ini is allowed to
         // ask for the built-in synth, and this run shares that file.)
         audio_default_off = info.default_value < 0.5;
      }
      if (info.name && std::strcmp(info.name, "Preview Tempo") == 0)
         has_tempo = true;
      if (info.name && std::strcmp(info.name, "Follow Host Transport") == 0)
         has_follow = true;

      double value = 0.0;
      char   text[64] = {0};
      // read first, then report: the order of evaluation inside a call is not
      // sequenced, so &value and value must not share one expression
      const bool got = g_params->get_value(p, info.id, &value);
      check(got, "param '%s' has the value %g", info.name, value);
      if (g_params->value_to_text && g_params->value_to_text(p, info.id, value, text, sizeof(text)))
         std::printf("         %-22s = %-12s (%s)\n", info.name, text, info.module);

      if (g_params->value_to_text && g_params->text_to_value) {
         char   again[64] = {0};
         double parsed    = -1.0;
         if (g_params->value_to_text(p, info.id, info.default_value, again, sizeof(again))
             && g_params->text_to_value(p, info.id, again, &parsed))
            check(parsed == info.default_value, "the text '%s' converts back to the default", again);
      }
   }
   check(has_audio_out, "'Internal Audio Out' is offered so a DAW can automate the built-in synth");
   check(audio_default_off, "AUDIO OUT is declared off by default: a project with no opinion stays silent");
   {
      const tmv::PluginState fresh_project;
      check(!fresh_project.audio_out, "a new project state asks for the built-in synth to be off");
   }
   check(has_tempo, "'Preview Tempo' is offered so a DAW can automate the preview tempo");
   check(has_follow, "'Follow Host Transport' is offered so a DAW can automate the arrangement follow");
}


} // namespace

// ------------------------------------------------------------------ main
void printUsage() {
   std::printf(
       "usage: tmharness.exe [options] <plug-in.clap>\n"
       "  --gui <ms>          embed the plug-in gui in a host window for <ms> ms\n"
       "  --shot <file.bmp>   capture the plug-in window (requires --gui)\n"
       "  --keys              drive the gui with keystrokes (requires --gui)\n"
       "  --audio             play the plug-in output on the default device\n"
       "  --mididata <dir>    the MIDI library handed to the plug-in\n"
       "  --settings <file>   the settings ini this run uses (default: beside the harness)\n"
       "  --state <file>      write the saved state into this file\n"
       "  --size <w> <h>      the requested host window size\n"
       "  --verbose           print every plug-in log line\n");
}

int wmain(int argc, wchar_t **argv) {
   Options opt;
   for (int i = 1; i < argc; ++i) {
      std::wstring a = argv[i];
      auto next = [&](std::wstring &dst) {
         if (i + 1 < argc)
            dst = argv[++i];
      };
      auto nextNum = [&]() -> long {
         if (i + 1 < argc)
            return std::wcstol(argv[++i], nullptr, 10);
         return 0;
      };

      if (a == L"--gui")
         opt.gui_ms = nextNum();
      else if (a == L"--shot")
         next(opt.shot);
      else if (a == L"--state")
         next(opt.state_file);
      else if (a == L"--mididata")
         next(opt.mididata);
      else if (a == L"--settings")
         next(opt.settings);
      else if (a == L"--size") {
         opt.width  = uint32_t(nextNum());
         opt.height = uint32_t(nextNum());
      } else if (a == L"--keys")
         opt.keys = true;
      else if (a == L"--audio")
         opt.audio = true;
      else if (a == L"--verbose")
         opt.verbose = true;
      else if (a == L"--help" || a == L"-h") {
         printUsage();
         return 0;
      } else
         opt.plugin = a;
   }

   if (opt.plugin.empty()) {
      printUsage();
      return 2;
   }

   g_verbose = opt.verbose;
   setvbuf(stdout, nullptr, _IONBF, 0); // keep the progress visible even if the plug-in faults
   SetProcessDPIAware();
   if (!opt.mididata.empty())
      SetEnvironmentVariableW(L"EZMV_MIDI_ROOT", opt.mididata.c_str());

   // A run of the harness must not touch the user's real settings file, and it has
   // to start from a clean one: EZMV_SETTINGS points the plug-in at our own ini.
   if (opt.settings.empty()) {
      wchar_t     exe[MAX_PATH * 8] = {0};
      GetModuleFileNameW(nullptr, exe, MAX_PATH * 8);
      std::wstring file = exe;
      const size_t sep  = file.find_last_of(L"\\/");
      file              = (sep == std::wstring::npos) ? std::wstring() : file.substr(0, sep);
      opt.settings      = file + L"\\tmharness_settings.ini";
   }
   DeleteFileW(opt.settings.c_str()); // always start with no settings at all
   // ... and write the few lines this run reads back, so a settings file the person
   // really uses (the per-user APPDATA one, which the loader still consults for any key
   // this file leaves out) cannot quietly answer a key this run is checking. The two knobs
   // of the outgoing MIDI and the delete question are exactly that kind of key.
   {
      const std::string seed = "; tmharness - the settings ini of this run\r\n"
                               "[general]\r\n"
                               "version=6\r\n"
                               "confirm_delete=1\r\n"
                               "[midi]\r\n"
                               "vel=1.000\r\n"
                               "pan=1.000\r\n";
      tmv::writeFileBytes(opt.settings, reinterpret_cast<const uint8_t *>(seed.data()), seed.size());
   }
   SetEnvironmentVariableW(L"EZMV_SETTINGS", opt.settings.c_str());
   std::printf("settings ini: %s\n", u8(opt.settings).c_str());

   std::printf("tmharness - a small CLAP host\n");
   std::printf("plug-in: %s\n", u8(opt.plugin).c_str());

   // ------------------------------------------------------------------ entry
   std::printf("\n[entry]\n");
   HMODULE mod = LoadLibraryW(opt.plugin.c_str());
   check(mod != nullptr, "LoadLibraryW of the .clap");
   if (!mod)
      return 1;

   const auto *entry = reinterpret_cast<const clap_plugin_entry_t *>(GetProcAddress(mod, "clap_entry"));
   check(entry != nullptr, "clap_entry is exported");
   if (!entry)
      return 1;
   check(entry->clap_version.major == CLAP_VERSION_MAJOR, "built for clap v%u.%u.%u",
         entry->clap_version.major, entry->clap_version.minor, entry->clap_version.revision);

   const std::string utf8_path = u8(opt.plugin);
   check(entry->init(utf8_path.c_str()), "clap_entry->init");
   check(entry->get_factory("clap.plugin-factory") != nullptr, "the plug-in factory is offered");

   const auto *factory =
       reinterpret_cast<const clap_plugin_factory_t *>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
   check(factory != nullptr, "factory pointer");
   if (!factory)
      return 1;
   check(factory->get_plugin_count(factory) >= 1, "the factory exposes %u plug-in(s)",
         factory->get_plugin_count(factory));

   const clap_plugin_descriptor_t *desc = factory->get_plugin_descriptor(factory, 0);
   check(desc != nullptr, "the descriptor of plug-in 0");
   if (!desc)
      return 1;
   check(desc->id && *desc->id, "id '%s'", desc->id ? desc->id : "");
   check(desc->name && *desc->name, "name '%s'", desc->name ? desc->name : "");
   bool is_instrument = false;
   for (const char *const *f = desc->features; f && *f; ++f)
      if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0)
         is_instrument = true;
   check(is_instrument, "the features list contains 'instrument'");

   // ------------------------------------------------------------------ instance
   std::printf("\n[instance]\n");
   static clap_host host = makeHost();
   const clap_plugin_t *p = factory->create_plugin(factory, &host, desc->id);
   check(p != nullptr, "create_plugin");
   if (!p)
      return 1;
   check(p->desc == desc, "the instance reports the same descriptor");
   check(p->init(p), "plugin->init");

   g_state = static_cast<const clap_plugin_state_t *>(p->get_extension(p, CLAP_EXT_STATE));
   g_timer = static_cast<const clap_plugin_timer_support_t *>(p->get_extension(p, CLAP_EXT_TIMER_SUPPORT));
   check(g_state && g_state->save && g_state->load, "clap.state is implemented");
   check(g_timer && g_timer->on_timer, "clap.timer-support is implemented");
   check(p->get_extension(p, "clap.no-such-extension") == nullptr, "an unknown extension returns null");
   check(p->activate(p, 48000.0, 64, 1024), "plugin->activate");
   check(p->start_processing(p), "plugin->start_processing");
   check(g_timers.empty(), "no repaint timer is running while no gui exists");

   // ------------------------------------------------------------------ ports
   verifyPortsAndParams(p);

   // ------------------------------------------------------------------ library
   std::printf("\n[library + state]\n");
   const std::wstring root = findLibraryRoot(opt);
   check(!root.empty(), "a MIDI library folder was found: %s", u8(root).c_str());

   const std::vector<std::wstring> files = collectMidiFiles(root, 3);
   check(files.size() == 3, "the core scanner picked %zu library files", files.size());
   opt.drop_file = files.empty() ? std::wstring() : files.front();

   const std::vector<uint8_t> payload = buildStatePayload(root, files);
   check(payload.size() > 16, "the harness built a %zu byte state payload", payload.size());
   check(loadStateFromMemory(p, payload), "plugin->state->load accepted the arrangement");

   Runner r;
   r.init(p);
   r.run(4, 256, false);

   Sleep(150);
   for (clap_id id : std::vector<clap_id>(g_timers))
      if (g_timer)
         g_timer->on_timer(p, id);
   p->on_main_thread(p);
   check(logHas("scan done") || logHas("scanning"), "the plug-in looked at the library");

   verifyAudio(p, r);

   // the key span the arrangement plays, then the DAW transport follow and the
   // note map - both are checked on what the host actually receives
   {
      r.pushParam(kParamPreviewPlay, 1.0);
      r.run(1, 64, false);
      r.key_min = 999;
      r.key_max = -1;
      r.run(oneSecondBlocks(r), WaveDevice::kFrames, false);
      const int lo = r.key_min;
      const int hi = r.key_max;
      std::printf("  [host] the arrangement plays keys %d..%d\n", lo, hi);
      r.pushParam(kParamPreviewPlay, 0.0);
      r.run(1, 64, false);
      drainHostCallbacks(p);

      verifyHostFollow(p, r);
      verifyArrangeLoop(p, r);
      verifyNoteMap(p, r, lo, hi);
   }

   verifyState(p, opt, files.size());

   // ------------------------------------------------------------------ gui
   WaveDevice wave;
   if (opt.audio && !wave.open(48000))
      std::printf("  [host] continuing without the audio device\n");

   GuiResult gres;
   if (opt.gui_ms > 0 || opt.keys || !opt.shot.empty()) {
      if (opt.gui_ms <= 0)
         opt.gui_ms = 4600;
      gres = runGui(p, r, wave, opt);
      check(gres.created && gres.shown, "the gui was created, embedded and shown");

      if (!opt.shot.empty()) {
         check(gres.shot.saved, "the screenshot was written to %s", u8(opt.shot).c_str());
         check(gres.shot.width > 400 && gres.shot.height > 300, "the capture is %dx%d", gres.shot.width,
               gres.shot.height);
         check(gres.shot.distinct > 16, "the window painted %d distinct colours", gres.shot.distinct);
         check(gres.shot.dominant < 0.9, "the window is not blank, the largest colour covers %.2f",
               gres.shot.dominant);
         check(gres.shot.black < 0.03, "every pixel of the window is painted, pure black covers %.3f",
               gres.shot.black);
         if (opt.keys) {
            check(gres.resized.width > 0 && gres.resized.height > 0,
                  "the corner grip resize was captured (%dx%d)", gres.resized.width, gres.resized.height);
            check(gres.resized.black < 0.03, "the resized window repaints fully, pure black covers %.3f",
                  gres.resized.black);
            check(gres.notemap.width > 0 && gres.notemap.height > 0,
                  "the note map table was captured (%dx%d)", gres.notemap.width, gres.notemap.height);
            check(gres.settings.width > 0 && gres.settings.height > 0,
                  "the settings pop-up was captured (%dx%d)", gres.settings.width, gres.settings.height);
         }
      }

      if (opt.keys) {
         check(logHas("clip added"), "the gui placed a clip on a key press");
         // The merged file leaves this window through DRAG / COPY (0.16.3: the EXPORT button
         // is gone), so the keystroke above is `C` and the log names the file it wrote.
         const std::string line = logWith("copied to the clipboard");
         check(!line.empty(), "the gui wrote the merged file for the clipboard");

         // the full destination of that file is pinned on the read-out and logged
         const std::string shown      = logWith("gui: copied to the clipboard: ");
         const size_t      at         = shown.find("gui: copied to the clipboard: ");
         const std::string shown_path = (at == std::string::npos) ? std::string() : shown.substr(at + 30);
         check(!shown_path.empty(), "the gui reported where the merged file was written");
         check(shown_path.find(".mid") != std::string::npos && shown_path.find(':') != std::string::npos
                  && shown_path.find('\\') != std::string::npos,
               "the destination of the merged file shown on screen is a full path: %s", shown_path.c_str());
         const size_t pos = line.find("clipboard: ");
         if (pos != std::string::npos) {
            std::string path = line.substr(pos + 11);
            while (!path.empty() && (path.back() == '\r' || path.back() == '\n' || path.back() == ' '))
               path.pop_back();
            tmv::MidiData merged;
            const bool  parsed = tmv::parseMidiFile(tmv::wideFromUtf8(path), merged);
            check(parsed && !merged.notes.empty(), "the merged .mid parses back with %d notes",
                  int(merged.notes.size()));
            std::printf("  [host] merged file: %s (%d notes, %.2f beats)\n", path.c_str(),
                        int(merged.notes.size()), merged.lengthBeats());
         }
      }
   }

   wave.close();

   // ------------------------------------------------------------------ shutdown
   std::printf("\n[shutdown]\n");
   p->stop_processing(p);
   p->reset(p);
   p->deactivate(p);
   p->destroy(p);
   entry->deinit();
   check(true, "the instance was destroyed without a crash");
   FreeLibrary(mod);

   std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
   return g_fail == 0 ? 0 : 1;
}



