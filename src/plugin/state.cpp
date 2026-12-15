// clap.state implementation: the byte layout lives in src/core/state.cpp so
// that tmselftest can check the round-trip without any host.
#include <algorithm>
#include <cstring>
#include <vector>

#include "plugin/plugin.h"

namespace tmv {
namespace {

constexpr size_t kChunk = 4096;

} // namespace

bool Plugin::saveState(const clap_ostream_t *stream) const {
   if (!stream || !stream->write)
      return false;

   PluginState snapshot = _st;

   // the parameters are the runtime truth, mirror them back into the snapshot
   snapshot.preview_level   = _p_level.load();
   snapshot.preview_loop    = _p_loop.load() != 0;
   snapshot.note_out        = _p_note_out.load() != 0;
   snapshot.expand_repeats  = _p_expand.load() != 0;
   snapshot.audio_out       = _p_audio_out.load() != 0;
   snapshot.follow_host     = _p_follow.load() != 0;
   snapshot.preview_bpm     = _preview_bpm_override.load();
   snapshot.arrangement.snap_beats = snapBeats();

   {
      std::lock_guard<std::mutex> lk(const_cast<std::mutex &>(_tree_mtx));
      snapshot.expanded.clear();
      collectExpanded(_tree, snapshot.expanded);
      if (!snapshot.selected_path.empty())
         snapshot.selected_path = _viewer_path;
   }

   BinWriter writer;
   writePluginState(snapshot, writer);

   const std::vector<uint8_t> &bytes = writer.data();
   size_t                      pos   = 0;
   while (pos < bytes.size()) {
      const size_t chunk = std::min(kChunk, bytes.size() - pos);
      const int64_t put  = stream->write(stream, bytes.data() + pos, uint64_t(chunk));
      if (put <= 0)
         return false;
      pos += size_t(put);
   }
   const_cast<Plugin *>(this)->log(CLAP_LOG_INFO, "state saved: %zu bytes, %zu clips", bytes.size(),
                                   snapshot.arrangement.clips.size());

   // save_state runs on the main thread: keep the user settings ini in step, so the
   // library folder, the export folder, the tempo and the synth switch survive even
   // in a host that does not store the project.
   const_cast<Plugin *>(this)->persistSettings();
   return true;
}

bool Plugin::loadState(const clap_istream_t *stream) {
   if (!stream || !stream->read)
      return false;

   std::vector<uint8_t> bytes;
   uint8_t              buffer[kChunk];

   // The host owns the payload; it may hand it out in short pieces.
   while (true) {
      const int64_t got = stream->read(stream, buffer, kChunk);
      if (got < 0)
         return false;
      if (got == 0)
         break;
      bytes.insert(bytes.end(), buffer, buffer + size_t(got));
      if (bytes.size() > (64u << 20))
         return false; // refuse insane payloads
   }

   if (bytes.empty())
      return false;

   PluginState loaded;
   BinReader reader(bytes.data(), bytes.size());
   if (!readPluginState(loaded, reader)) {
      log(CLAP_LOG_WARNING, "state: unknown or damaged payload (%zu bytes)", bytes.size());
      return false;
   }

   const std::wstring previous_root = _st.root_folder;
   _st = loaded;

   // A project of the host is a different arrangement than the one this window showed:
   // taking a change "back" to a state that belonged to the previous project would be a
   // surprise, so the undo / redo stacks start empty again.
   clearHistory();

   _p_level.store(_st.preview_level);
   _p_loop.store(_st.preview_loop ? 1 : 0);
   _p_note_out.store(_st.note_out ? 1 : 0);
   _p_expand.store(_st.expand_repeats ? 1 : 0);
   _p_audio_out.store(_st.audio_out ? 1 : 0);
   _p_follow.store(_st.follow_host ? 1 : 0);
   _preview_bpm_override.store(_st.preview_bpm > 0.0 ? _st.preview_bpm : 0.0);
   _params_dirty.fetch_or((1u << (PARAM_AUDIO_OUT - 1)) | (1u << (PARAM_PREVIEW_BPM - 1))
                          | (1u << (PARAM_FOLLOW_HOST - 1)));
   _synth.setLevel(float(_st.preview_level));
   _synth.setPatch(_st.synth); // the kit the project carries (which note, which sound)
   _st.arrangement.snap_beats = snapBeats();
   _arrange_clips.store(uint32_t(_st.arrangement.clips.size())); // the audio thread reads this, not the list

   {
      std::lock_guard<std::mutex> lk(_tree_mtx);
      applyExpanded(_tree, _st.expanded);
   }

   if (!_st.selected_path.empty())
      setViewerPath(_st.selected_path);
   else if (!_st.arrangement.clips.empty())
      setPreviewTarget(PreviewSource::Arrangement, std::wstring());

   if (_st.root_folder != previous_root || _tree.nodes.empty())
      rescanRoot();

   log(CLAP_LOG_INFO, "state loaded: %zu clips, root %s", _st.arrangement.clips.size(),
       utf8FromWide(_st.root_folder).c_str());
   persistSettings(); // what the project carries becomes the default for the next run
   if (_host.params && _host.params->rescan)
      _host.params->rescan(_host.host, CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT);
   invalidate();
   return true;
}

// ------------------------------------------------------------------ clap table
static bool CLAP_ABI stSave(const clap_plugin_t *p, const clap_ostream_t *stream) {
   return self(p)->saveState(stream);
}

static bool CLAP_ABI stLoad(const clap_plugin_t *p, const clap_istream_t *stream) {
   return self(p)->loadState(stream);
}

const clap_plugin_state_t kStateExt = {&stSave, &stLoad};

} // namespace tmv
