// Parameter definition, text conversion, host notification and automation flush.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "plugin/plugin.h"

namespace tmv {
namespace {

struct ParamDef {
   clap_id     id;
   const char *name;
   double      min_value;
   double      max_value;
   double      default_value;
   uint32_t    flags;
};

const ParamDef kParams[PARAM_COUNT] = {
    {PARAM_PREVIEW_LEVEL, "Preview Level", 0.0, 1.0, 0.8, CLAP_PARAM_IS_AUTOMATABLE},
    {PARAM_PREVIEW_LOOP, "Preview Loop", 0.0, 1.0, 1.0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE},
    {PARAM_NOTE_OUT, "Notes Out To Host", 0.0, 1.0, 1.0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE},
    {PARAM_SNAP, "Snap", 0.0, 4.0, 1.0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE},
    {PARAM_PREVIEW_PLAY, "Preview Playing", 0.0, 1.0, 0.0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE},
    {PARAM_EXPAND_REPEATS, "Clip Repeats", 0.0, 1.0, 1.0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE},
    // the built-in drum synth on the plug-in's own audio output: off by default, so
    // a fresh instance only hands its notes to the host
    {PARAM_AUDIO_OUT, "Internal Audio Out", 0.0, 1.0, 0.0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE},
    // 0 means "follow the source file / the host transport", anything else is a
    // fixed preview tempo in BPM
    {PARAM_PREVIEW_BPM, "Preview Tempo", 0.0, 300.0, 0.0, CLAP_PARAM_IS_AUTOMATABLE},
    // while this is on the arrangement starts by itself as soon as the DAW runs,
    // at the position of the DAW transport
    {PARAM_FOLLOW_HOST, "Follow Host Transport", 0.0, 1.0, 1.0,
     CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE},
};

const char *const kSnapNames[5] = {"Off", "Bar", "1/2", "1/4", "1/8"};

const ParamDef *findDef(clap_id id) {
   for (const ParamDef &d : kParams)
      if (d.id == id)
         return &d;
   return nullptr;
}

} // namespace

// ------------------------------------------------------------------ infos
bool Plugin::paramInfo(uint32_t index, clap_param_info_t *info) const {
   if (index >= PARAM_COUNT || !info)
      return false;
   const ParamDef &d = kParams[index];

   std::memset(info, 0, sizeof(*info));
   info->id            = d.id;
   info->flags         = d.flags;
   info->cookie        = nullptr;
   info->min_value     = d.min_value;
   info->max_value     = d.max_value;
   info->default_value = d.default_value;
   std::strncpy(info->name, d.name, CLAP_NAME_SIZE - 1);
   std::strncpy(info->module, "Preview", CLAP_PATH_SIZE - 1);
   return true;
}

bool Plugin::paramValue(clap_id id, double *out) const {
   if (!out)
      return false;
   switch (id) {
      case PARAM_PREVIEW_LEVEL:
         *out = _p_level.load();
         return true;
      case PARAM_PREVIEW_LOOP:
         *out = double(_p_loop.load());
         return true;
      case PARAM_NOTE_OUT:
         *out = double(_p_note_out.load());
         return true;
      case PARAM_SNAP:
         *out = double(_p_snap.load());
         return true;
      case PARAM_PREVIEW_PLAY:
         *out = double(_p_play.load());
         return true;
      case PARAM_EXPAND_REPEATS:
         *out = double(_p_expand.load());
         return true;
      case PARAM_AUDIO_OUT:
         *out = double(_p_audio_out.load());
         return true;
      case PARAM_PREVIEW_BPM:
         *out = _preview_bpm_override.load();
         return true;
      case PARAM_FOLLOW_HOST:
         *out = double(_p_follow.load());
         return true;
      default:
         return false;
   }
}

bool Plugin::paramToText(clap_id id, double value, char *out, uint32_t cap) const {
   if (!out || cap == 0)
      return false;
   switch (id) {
      case PARAM_PREVIEW_LEVEL:
         std::snprintf(out, cap, "%d %%", int(value * 100.0 + 0.5));
         return true;
      case PARAM_SNAP: {
         const int s = std::max(0, std::min(4, int(value)));
         std::snprintf(out, cap, "%s", kSnapNames[s]);
         return true;
      }
      case PARAM_PREVIEW_BPM:
         if (value < 0.5)
            std::snprintf(out, cap, "Auto");
         else
            std::snprintf(out, cap, "%.1f BPM", value);
         return true;
      case PARAM_PREVIEW_LOOP:
      case PARAM_NOTE_OUT:
      case PARAM_PREVIEW_PLAY:
      case PARAM_EXPAND_REPEATS:
      case PARAM_AUDIO_OUT:
      case PARAM_FOLLOW_HOST:
         std::snprintf(out, cap, "%s", value >= 0.5 ? "On" : "Off");
         return true;
      default:
         return false;
   }
}

bool Plugin::paramFromText(clap_id id, const char *text, double *out) const {
   if (!text || !out)
      return false;
   if (id == PARAM_PREVIEW_BPM
       && (std::strcmp(text, "Auto") == 0 || std::strcmp(text, "auto") == 0)) {
      *out = 0.0; // 0 = follow the source file / the host transport
      return true;
   }
   if (id == PARAM_SNAP) {
      for (int i = 0; i <= 4; ++i) {
         if (std::strcmp(text, kSnapNames[i]) == 0) {
            *out = double(i);
            return true;
         }
      }
   }
   if (std::strcmp(text, "On") == 0 || std::strcmp(text, "on") == 0) {
      *out = 1.0;
      return true;
   }
   if (std::strcmp(text, "Off") == 0 || std::strcmp(text, "off") == 0) {
      *out = 0.0;
      return true;
   }

   char        *end = nullptr;
   const double v   = std::strtod(text, &end);
   if (end == text)
      return false;
   const ParamDef *d = findDef(id);
   if (!d)
      return false;
   double value = v;
   if (id == PARAM_PREVIEW_LEVEL && v > 1.0) // accepts "80" as 80 %
      value = v / 100.0;
   *out = std::max(d->min_value, std::min(d->max_value, value));
   return true;
}

// ------------------------------------------------------------------ values
double Plugin::snapBeats() const {
   const int mode = _p_snap.load();
   if (mode <= 0)
      return 0.0;
   const int num = _tr.tsigNum();
   const int den = _tr.tsigDenom();
   double    bar = (num > 0 && den > 0) ? double(num) * 4.0 / double(den) : 4.0;
   if (bar <= 0.0)
      bar = 4.0;
   return bar / double(mode);
}

void Plugin::setSnapBeats(double beats) {
   if (beats <= 0.0) {
      setParamFromGui(PARAM_SNAP, 0.0);
      return;
   }
   const double current = snapBeats();
   const double bar     = current > 0.0 ? current * double(std::max(1, _p_snap.load())) : 4.0;
   int          mode    = int(bar / beats + 0.5);
   mode                 = std::max(1, std::min(4, mode));
   setParamFromGui(PARAM_SNAP, double(mode));
}

void Plugin::applyParamValue(clap_id id, double value) {
   switch (id) {
      case PARAM_PREVIEW_LEVEL:
         value = std::max(0.0, std::min(1.0, value));
         _p_level.store(value);
         _st.preview_level = value;
         _synth.setLevel(float(value));
         break;
      case PARAM_PREVIEW_LOOP:
         _p_loop.store(value >= 0.5 ? 1 : 0);
         _st.preview_loop = value >= 0.5;
         break;
      case PARAM_NOTE_OUT:
         _p_note_out.store(value >= 0.5 ? 1 : 0);
         _st.note_out = value >= 0.5;
         break;
      case PARAM_SNAP: {
         const int mode = std::max(0, std::min(4, int(value)));
         _p_snap.store(mode);
         _st.arrangement.snap_beats = snapBeats();
         break;
      }
      case PARAM_PREVIEW_PLAY: {
         const bool on = value >= 0.5;
         if (on == (_p_play.load() != 0))
            break;
         if (!on) {
            _playing.store(false);
            _p_play.store(0);
            break;
         }
         // starting the preview through automation must not touch the disk, so
         // the play button only works when a plan has already been built.
         bool have_plan = false;
         {
            std::lock_guard<std::mutex> lk(_plan_mtx);
            have_plan = bool(_plan_pending) || bool(_plan_active);
         }
         if (!have_plan)
            break;
         _reset_beat.store(1);
         _playing.store(true);
         _p_play.store(1);
         break;
      }
      case PARAM_EXPAND_REPEATS:
         _p_expand.store(value >= 0.5 ? 1 : 0);
         _st.expand_repeats = value >= 0.5;
         if (_preview_source.load() == PreviewSource::Arrangement)
            rebuildPreviewPlan();
         break;
      case PARAM_FOLLOW_HOST: {
         const bool on = value >= 0.5;
         _p_follow.store(on ? 1 : 0);
         _st.follow_host = on;
         // the plan switches between "relative to the preview start" and "absolute
         // song beats", so it has to be rebuilt and the playhead rewound
         if (_preview_source.load() == PreviewSource::Arrangement)
            rebuildPreviewPlan();
         _reset_beat.store(1);
         break;
      }
      case PARAM_AUDIO_OUT:
         _p_audio_out.store(value >= 0.5 ? 1 : 0);
         _st.audio_out = value >= 0.5;
         break;
      case PARAM_PREVIEW_BPM: {
         // 0 = follow the source file / the host, anything else is a fixed BPM
         double v = value;
         if (v < 0.5) {
            v = 0.0;
         } else {
            if (v < 20.0)
               v = 20.0;
            if (v > 300.0)
               v = 300.0;
         }
         _preview_bpm_override.store(v);
         _st.preview_bpm = v;
         _reset_beat.store(1); // restart the playhead so the new tempo is audible
         break;
      }
      default:
         break;
   }
}

void Plugin::setParamFromGui(clap_id id, double value) {
   const ParamDef *d = findDef(id);
   if (!d)
      return;
   value = std::max(d->min_value, std::min(d->max_value, value));
   applyParamValue(id, value);
   _params_dirty.fetch_or(1u << (id - 1));

   if (_host.host) {
      if (_processing.load() && _host.host->request_process)
         _host.host->request_process(_host.host);
      else if (_host.params && _host.params->request_flush)
         _host.params->request_flush(_host.host);
   }
   markDirty();
   invalidate();
}

void Plugin::emitDirtyParams(const clap_output_events_t *out) {
   const uint32_t mask = _params_dirty.exchange(0);
   if (!mask || !out || !out->try_push)
      return;

   for (uint32_t i = 0; i < PARAM_COUNT; ++i) {
      const uint32_t bit = 1u << i;
      if ((mask & bit) == 0)
         continue;
      const clap_id id = i + 1;

      clap_event_param_gesture_t begin;
      std::memset(&begin, 0, sizeof(begin));
      begin.header.size     = sizeof(begin);
      begin.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      begin.header.type     = CLAP_EVENT_PARAM_GESTURE_BEGIN;
      begin.header.time     = 0;
      begin.param_id        = id;
      out->try_push(out, &begin.header);

      clap_event_param_value_t evt;
      std::memset(&evt, 0, sizeof(evt));
      evt.header.size     = sizeof(evt);
      evt.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      evt.header.type     = CLAP_EVENT_PARAM_VALUE;
      evt.header.time     = 0;
      evt.param_id        = id;
      evt.cookie          = nullptr;
      evt.note_id         = -1;
      evt.port_index      = -1;
      evt.channel         = -1;
      evt.key             = -1;
      paramValue(id, &evt.value);
      out->try_push(out, &evt.header);

      clap_event_param_gesture_t end;
      std::memset(&end, 0, sizeof(end));
      end.header.size     = sizeof(end);
      end.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      end.header.type     = CLAP_EVENT_PARAM_GESTURE_END;
      end.header.time     = 0;
      end.param_id        = id;
      out->try_push(out, &end.header);
   }
}

void Plugin::paramsFlush(const clap_input_events_t *in, const clap_output_events_t *out) {
   if (in && in->size && in->get) {
      const uint32_t count = in->size(in);
      for (uint32_t i = 0; i < count; ++i) {
         const clap_event_header_t *h = in->get(in, i);
         if (!h || h->space_id != CLAP_CORE_EVENT_SPACE_ID)
            continue;
         if (h->type == CLAP_EVENT_PARAM_VALUE) {
            const clap_event_param_value_t *v = reinterpret_cast<const clap_event_param_value_t *>(h);
            applyParamValue(v->param_id, v->value);
         }
      }
   }
   emitDirtyParams(out);
}

// ------------------------------------------------------------------ clap table
static uint32_t CLAP_ABI pCount(const clap_plugin_t *p) { return self(p)->paramCount(); }

static bool CLAP_ABI pInfo(const clap_plugin_t *p, uint32_t index, clap_param_info_t *info) {
   return self(p)->paramInfo(index, info);
}

static bool CLAP_ABI pGetValue(const clap_plugin_t *p, clap_id id, double *out) {
   return self(p)->paramValue(id, out);
}

static bool CLAP_ABI pToText(const clap_plugin_t *p, clap_id id, double value, char *buffer, uint32_t cap) {
   return self(p)->paramToText(id, value, buffer, cap);
}

static bool CLAP_ABI pFromText(const clap_plugin_t *p, clap_id id, const char *text, double *out) {
   return self(p)->paramFromText(id, text, out);
}

static void CLAP_ABI pFlush(const clap_plugin_t *p, const clap_input_events_t *in,
                            const clap_output_events_t *out) {
   self(p)->paramsFlush(in, out);
}

const clap_plugin_params_t kParamsExt = {&pCount, &pInfo, &pGetValue, &pToText, &pFromText, &pFlush};


} // namespace tmv
