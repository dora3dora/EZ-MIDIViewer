#include "core/state.h"

#include "port/port.h" // ezSwprintf: the wide sprintf of both desks

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tmv {

std::wstring PluginState::arrangementLabel() const {
   wchar_t buf[128];
   ezSwprintf(buf, 128, L"Arrangement (%d clip%s)", int(arrangement.clips.size()),
                 arrangement.clips.size() == 1 ? L"" : L"s");
   return std::wstring(buf);
}

void PluginState::setColorIndex(int index) {
   const int n = paletteCount();
   if (n <= 0) {
      color_index = 0;
      return;
   }
   color_index = ((index % n) + n) % n;
}

uint32_t PluginState::currentColor() const { return paletteColor(color_index); }

// The user's own MIDI folders this state works with. A project that only ever named one (a
// payload of v11..v13) has that path in `user_folder` and no list: it reads as one branch
// without a caption of its own, which is what the pane showed for it.
std::vector<UserFolder> PluginState::userFolderList() const {
   if (!user_folders.empty())
      return user_folders;
   return userFoldersOf(user_folder);
}

// ---------------------------------------------------------------- arrangement
void writeArrangement(const Arrangement &a, BinWriter &w) {
   w.u32(uint32_t(a.clips.size()));
   w.f64(a.snap_beats);
   w.f64(a.px_per_beat);
   w.f64(a.view_beat);
   w.f64(a.bpm_fallback);
   w.u64(a.next_id);
   for (const Clip &c : a.clips) {
      w.u64(c.id);
      w.str(c.path);
      w.str(c.label);
      w.f64(c.start_beat);
      w.f64(c.length_beats);
      w.u32(c.rgba);
      w.u8(c.muted ? 1 : 0);
   }
}

bool readArrangement(Arrangement &a, BinReader &r) {
   uint32_t count = 0;
   if (!r.u32(count) || count > 4096)
      return false;

   a.clips.clear();
   if (!r.f64(a.snap_beats) || !r.f64(a.px_per_beat) || !r.f64(a.view_beat) || !r.f64(a.bpm_fallback)
       || !r.u64(a.next_id))
      return false;

   for (uint32_t i = 0; i < count; ++i) {
      Clip c;
      uint8_t muted = 0;
      if (!r.u64(c.id) || !r.str(c.path) || !r.str(c.label) || !r.f64(c.start_beat)
          || !r.f64(c.length_beats) || !r.u32(c.rgba) || !r.u8(muted))
         return false;
      c.muted = muted != 0;
      a.clips.push_back(std::move(c));
   }
   a.lanes.clear();
   return true;
}

// ---------------------------------------------------------------- plug-in state
void writePluginState(const PluginState &s, BinWriter &w) {
   w.u32(EZMV_STATE_MAGIC);
   w.u32(EZMV_STATE_VERSION);

   w.str(s.root_folder);
   w.str(s.selected_path);

   w.u32(uint32_t(s.expanded.size()));
   for (const auto &e : s.expanded)
      w.str(e);

   writeArrangement(s.arrangement, w);

   w.i32(s.color_index);
   w.f64(s.preview_level);
   w.u8(s.preview_loop ? 1 : 0);
   w.u8(s.note_out ? 1 : 0);
   w.u8(s.expand_repeats ? 1 : 0);
   w.i32(s.ppq);

   w.f64(s.tree_width);
   w.f64(s.arrange_height);
   w.f64(s.tree_scroll);
   w.f64(s.viewer_scroll);
   w.f64(s.window_width);
   w.f64(s.window_height);

   // version 5 adds the built-in synth switch, the preview tempo override and the
   // export folder. They sit at the very end so an older payload still reads.
   w.u8(s.audio_out ? 1 : 0);
   w.f64(s.preview_bpm);
   w.str(s.export_folder);

   // version 6 adds the host transport follow and the note map table
   w.u8(s.follow_host ? 1 : 0);
   w.u32(uint32_t(s.note_map.rules.size()));
   for (const NoteMapRule &r : s.note_map.rules) {
      w.i32(r.from);
      w.i32(r.to);
      w.u8(r.enabled ? 1 : 0);
   }

   // version 7 adds the name of the note map preset that is loaded
   w.str(s.map_preset);

   // version 8a adds where inside the source each clip starts to play (set by
   // `cut` and by stretching a clip to the left), keyed by clip id. A clip's own
   // note data is deliberately NOT saved: it lives in memory for this session
   // only, and EXPORT / DRAG / COPY is how it leaves the plug-in.
   std::vector<std::pair<uint64_t, double>> offsets;
   for (const Clip &c : s.arrangement.clips)
      if (c.src_offset_beats != 0.0)
         offsets.emplace_back(c.id, c.src_offset_beats);
   w.u32(uint32_t(offsets.size()));
   for (const auto &o : offsets) {
      w.u64(o.first);
      w.f64(o.second);
   }

   // version 10 adds the loop range of the ARRANGE view, the name of the colour
   // scheme, the built-in synth patch and the velocity ratio of the clips that have
   // one. Everything sits at the very end, so a v9 payload reads exactly as before.
   w.f64(s.loop_start_beat);
   w.f64(s.loop_end_beat);
   w.u8(s.loop_active ? 1 : 0);
   w.str(s.theme_name);
   w.str(s.synth_preset);
   w.f64(s.synth.gain);
   w.f64(s.synth.tune);
   w.f64(s.synth.decay);
   w.f64(s.synth.tone);
   for (int k = 0; k < 128; ++k)
      w.u8(s.synth.kind[k]);
   for (int k = 0; k < 128; ++k)
      w.u8(uint8_t(std::max(0.0, std::min(100.0, std::round(s.synth.level[k] * 100.0)))));
   std::vector<std::pair<uint64_t, double>> scales;
   for (const Clip &c : s.arrangement.clips)
      if (c.vel_scale != 1.0)
         scales.emplace_back(c.id, c.vel_scale);
   w.u32(uint32_t(scales.size()));
   for (const auto &v : scales) {
      w.u64(v.first);
      w.f64(v.second);
   }

   // version 11 adds the user's own MIDI folder: the branch the LIBRARY pane shows as
   // "USER MIDI" under the library. A payload of v10 or older stops before this line. Since
   // 0.15.3 several folders can be named (the tail below), and this line keeps mirroring the
   // first of them, so the byte layout stays where it always was.
   w.str(s.user_folder.empty() && !s.user_folders.empty() ? s.user_folders.front().path : s.user_folder);

   // ... and the shape of every sound of the kit (gain, source, pitch, attack, release,
   // pitch envelope, brightness, length). A v11 payload written before this carries no
   // shapes: the reader then keeps the sounds exactly as this build plays them.
   w.u32(uint32_t(SynthPatch::kShapeCount));
   for (int i = 0; i < SynthPatch::kShapeCount; ++i) {
      const DrumShape &sh = s.synth.shapeOf(i);
      w.u8(uint8_t(sh.source));
      w.f64(sh.gain);
      w.f64(sh.pitch);
      w.f64(sh.attack);
      w.f64(sh.release);
      w.f64(sh.pitch_env);
      w.f64(sh.tone);
      w.f64(sh.length);
   }

   // version 12: the grid the VIEWER's note editor snaps to. It sits at the very end, so a
   // v11 payload reads exactly as before and keeps this build's own grid.
   w.u8(s.roll_snap_on ? 1 : 0);
   w.i32(s.roll_snap_div);

   // version 13: what the kit answers for a key that has nothing of its own, and which keys
   // were silenced against that answer. Last again, so every older payload reads as it did.
   w.u8(s.synth.default_kind);
   w.u8(uint8_t(std::max(0.0, std::min(100.0, std::round(s.synth.default_level * 100.0)))));
   for (int k = 0; k < 128; ++k)
      w.u8(s.synth.mute[k] ? 1 : 0);

   // version 14: every folder of one's own, each with the caption of the branch it opens in
   // the LIBRARY pane. The single path above keeps mirroring the first of them, so a payload
   // of v13 or older reads exactly as it did.
   const std::vector<UserFolder> users = s.userFolderList();
   w.u32(uint32_t(users.size()));
   for (const UserFolder &u : users) {
      w.str(u.path);
      w.str(u.name);
   }

   // version 15: the panning ratio of the clips that have one, keyed by clip id - the same
   // shape the velocity ratios above take. Behind everything else, so a v14 payload reads
   // exactly as it did and every item of it keeps the kit's own places.
   std::vector<std::pair<uint64_t, double>> pans;
   for (const Clip &c : s.arrangement.clips)
      if (c.pan_spread != 1.0)
         pans.emplace_back(c.id, c.pan_spread);
   w.u32(uint32_t(pans.size()));
   for (const auto &v : pans) {
      w.u64(v.first);
      w.f64(v.second);
   }
}

bool readPluginState(PluginState &s, BinReader &r) {
   PluginState fresh;
   uint32_t magic = 0, version = 0;
   if (!r.u32(magic) || magic != EZMV_STATE_MAGIC)
      return false;
   if (!r.u32(version) || version == 0 || version > EZMV_STATE_VERSION)
      return false;

   if (!r.str(fresh.root_folder) || !r.str(fresh.selected_path))
      return false;

   uint32_t exp = 0;
   if (!r.u32(exp) || exp > 65536)
      return false;
   for (uint32_t i = 0; i < exp; ++i) {
      std::wstring p;
      if (!r.str(p))
         return false;
      fresh.expanded.push_back(std::move(p));
   }

   if (!readArrangement(fresh.arrangement, r))
      return false;

   if (!r.i32(fresh.color_index) || !r.f64(fresh.preview_level))
      return false;
   uint8_t b = 0;
   if (!r.u8(b))
      return false;
   fresh.preview_loop = b != 0;
   if (!r.u8(b))
      return false;
   fresh.note_out = b != 0;
   if (!r.u8(b))
      return false;
   fresh.expand_repeats = b != 0;
   if (!r.i32(fresh.ppq))
      return false;

   // v2 and later carry the view geometry, older blobs simply stop here.
   if (!r.f64(fresh.tree_width))
      fresh.tree_width = 340.0;
   if (!r.f64(fresh.arrange_height))
      fresh.arrange_height = 260.0;
   if (!r.f64(fresh.tree_scroll))
      fresh.tree_scroll = 0.0;
   if (!r.f64(fresh.viewer_scroll))
      fresh.viewer_scroll = 0.0;
   if (!r.f64(fresh.window_width))
      fresh.window_width = 0.0;
   if (!r.f64(fresh.window_height))
      fresh.window_height = 0.0;
   if (fresh.window_width < 0.0)
      fresh.window_width = 0.0;
   if (fresh.window_height < 0.0)
      fresh.window_height = 0.0;

   // version 5: a missing tail simply keeps the defaults, so a payload written by
   // an older build (v1 .. v4) loads exactly as before.
   uint8_t audio = 1;
   if (!r.u8(audio))
      audio = 1;
   fresh.audio_out = audio != 0;
   if (!r.f64(fresh.preview_bpm))
      fresh.preview_bpm = 0.0;
   if (!r.str(fresh.export_folder))
      fresh.export_folder.clear();

   // version 6: the host transport follow and the note map table. A missing tail
   // simply keeps the defaults, so a payload of v5 or older loads as it used to.
   uint8_t follow = 1;
   if (!r.u8(follow))
      follow = 1;
   fresh.follow_host = follow != 0;

   uint32_t rules = 0;
   if (r.u32(rules) && rules <= 4096) {
      for (uint32_t i = 0; i < rules; ++i) {
         NoteMapRule rule;
         uint8_t     on = 1;
         if (!r.i32(rule.from) || !r.i32(rule.to) || !r.u8(on))
            break;
         rule.from    = std::max(0, std::min(127, rule.from));
         rule.to      = std::max(0, std::min(127, rule.to));
         rule.enabled = on != 0;
         if (rule.from != rule.to)
            fresh.note_map.rules.push_back(rule);
      }
   }

   // version 7: the name of the loaded note map preset. A payload of v6 or older
   // simply stops here, and the name stays empty.
   if (!r.str(fresh.map_preset))
      fresh.map_preset.clear();

   // version 8a: the source offset of the clips that have one (cut / stretched
   // left). A v7 payload stops here, and every clip keeps offset 0.
   uint32_t offs = 0;
   if (r.u32(offs) && offs <= 65536) {
      for (uint32_t i = 0; i < offs; ++i) {
         uint64_t id   = 0;
         double   at   = 0.0;
         if (!r.u64(id) || !r.f64(at))
            break;
         if (Clip *c = fresh.arrangement.find(id))
            c->src_offset_beats = at;
      }
   }

   // version 8b carried note edits keyed by file. Version 9 dropped them (notes
   // belong to the arrange clips now, in memory), so for an older payload the tail
   // is read, checked and thrown away - it must not leak into the arrangement.
   if (version == 8) {
      uint32_t edits = 0;
      if (r.u32(edits) && edits <= 4096) {
         for (uint32_t i = 0; i < edits; ++i) {
            std::wstring path;
            int32_t      format = 0, division = 0, tsig_num = 0, tsig_denom = 0;
            double       bpm    = 0.0;
            uint8_t      tsig   = 0;
            if (!r.str(path) || !r.i32(format) || !r.i32(division) || !r.f64(bpm) || !r.i32(tsig_num)
                || !r.i32(tsig_denom) || !r.u8(tsig))
               break;
            uint32_t n = 0;
            if (!r.u32(n) || n > 200000)
               break;
            for (uint32_t k = 0; k < n; ++k) {
               double d1 = 0.0, d2 = 0.0;
               int32_t k1 = 0, k2 = 0, k3 = 0;
               if (!r.f64(d1) || !r.f64(d2) || !r.i32(k1) || !r.i32(k2) || !r.i32(k3)) {
                  n = 0;
                  break;
               }
            }
         }
      }
   }

   // version 10: the loop range, the colour scheme, the built-in synth patch and the
   // velocity ratios. A payload of v9 or older stops before this, and the defaults of
   // PluginState stand in: no loop, the "Default" scheme, the standard kit and every
   // note at the strength the file gives it. A payload that stops in the middle keeps
   // whatever was read so far - that is what the defaults are for.
   if (version >= 10) {
      uint8_t      loopy = 0;
      std::wstring scheme, kit;
      double       g = 1.0, t = 1.0, d = 1.0, o = 1.0;
      uint8_t      kinds[128] = {}, levels[128] = {};
      bool         tail       = r.f64(fresh.loop_start_beat) && r.f64(fresh.loop_end_beat)
                             && r.u8(loopy) && r.str(scheme) && r.str(kit)
                             && r.f64(g) && r.f64(t) && r.f64(d) && r.f64(o);
      for (int k = 0; k < 128 && tail; ++k)
         tail = r.u8(kinds[k]);
      for (int k = 0; k < 128 && tail; ++k)
         tail = r.u8(levels[k]);
      uint32_t nscale = 0;
      if (tail && !(r.u32(nscale) && nscale <= 65536))
         tail = false;
      if (!tail)
         return false; // a payload that says v10 has to carry the whole tail

      fresh.loop_active      = loopy != 0;
      fresh.theme_name       = scheme.empty() ? std::wstring(L"Default") : scheme;
      fresh.synth_preset     = kit.empty() ? std::wstring(L"Standard") : kit;
      fresh.synth.gain       = g;
      fresh.synth.tune       = t;
      fresh.synth.decay      = d;
      fresh.synth.tone       = o;
      for (int k = 0; k < 128; ++k) {
         fresh.synth.kind[k]  = kinds[k];
         fresh.synth.level[k] = double(levels[k]) / 100.0;
      }
      if (version < 13) {
         // A kit of v10..v12 had no answer for a key it did not name: "no sound" was that
         // key's own silence. Spell it the same way, so the project sounds as it did - the
         // v13 tail is what carries the answer itself.
         fresh.synth.default_kind  = uint8_t(DRUM_NONE);
         fresh.synth.default_level = 0.9;
         for (int k = 0; k < 128; ++k)
            fresh.synth.mute[k] = (kinds[k] == uint8_t(DRUM_NONE)) ? 1 : 0;
      }
      fresh.synth.clampValues();
      for (uint32_t i = 0; i < nscale; ++i) {
         uint64_t id = 0;
         double   v  = 1.0;
         if (!r.u64(id) || !r.f64(v))
            return false;
         if (Clip *c = fresh.arrangement.find(id))
            c->vel_scale = std::max(0.0, std::min(8.0, v));
      }
   }

   // version 11: the user's own MIDI folder. A payload of v10 or older stops before it,
   // and then no user folder is set - which is what the older projects meant.
   if (version >= 11 && !r.str(fresh.user_folder))
      return false;

   // ... and, at the very end, the shape of every sound of the kit. A v11 payload written
   // before the shapes existed stops here: every sound then keeps what this build gives it
   // by default, which is what that project heard at the time.
   if (version >= 11) {
      uint32_t nshape = 0;
      if (r.u32(nshape) && nshape <= uint32_t(SynthPatch::kShapeCount)) {
         for (uint32_t i = 0; i < nshape; ++i) {
            uint8_t    src = 0;
            DrumShape  sh;
            if (!r.u8(src) || !r.f64(sh.gain) || !r.f64(sh.pitch) || !r.f64(sh.attack)
                || !r.f64(sh.release) || !r.f64(sh.pitch_env) || !r.f64(sh.tone) || !r.f64(sh.length))
               break;
            sh.source = int(src);
            sh.clampValues();
            if (i > 0) // slot 0 is "no sound": nothing to shape there
               fresh.synth.shapeRef(int(i)) = sh;
         }
      }
   }

   // version 12: the note grid of the VIEWER. A payload of v11 or older stops before it,
   // and the grid then is this build's own (on, eighths).
   if (version >= 12) {
      uint8_t snap_on = 1;
      int     div     = 3;
      if (!r.u8(snap_on) || !r.i32(div))
         return false; // a payload that says v12 has to carry this tail
      fresh.roll_snap_on  = snap_on != 0;
      fresh.roll_snap_div = div;
   }

   // version 13: the kit's own answer for a key with nothing of its own, and the keys that
   // were silenced against it. A payload of v12 or older stopped before this, and its
   // silence was already spelled out above - the kit of such a project says nothing.
   if (version >= 13) {
      uint8_t dkind = 0, dlevel = 0;
      if (!r.u8(dkind) || !r.u8(dlevel))
         return false; // a payload that says v13 has to carry this tail
      fresh.synth.default_kind  = dkind;
      fresh.synth.default_level = double(dlevel) / 100.0;
      for (int k = 0; k < 128; ++k) {
         uint8_t m = 0;
         if (!r.u8(m))
            return false;
         fresh.synth.mute[k] = m ? 1 : 0;
      }
      fresh.synth.clampValues();
   }

   // version 14: the list of the user's own MIDI folders, each with the caption of the branch
   // it opens in the LIBRARY pane. A payload of v13 stopped before this, and the single path it
   // named becomes the first entry of the list - unnamed, which is the "USER MIDI" branch that
   // project showed.
   if (version >= 14) {
      uint32_t nuser = 0;
      if (!r.u32(nuser) || nuser > 4096)
         return false; // a payload that says v14 has to carry this tail
      for (uint32_t i = 0; i < nuser; ++i) {
         UserFolder u;
         if (!r.str(u.path) || !r.str(u.name))
            return false;
         if (!u.path.empty())
            fresh.user_folders.push_back(u);
      }
   } else if (!fresh.user_folder.empty()) {
      fresh.user_folders = userFoldersOf(fresh.user_folder);
   }
   if (fresh.user_folder.empty() && !fresh.user_folders.empty())
      fresh.user_folder = fresh.user_folders.front().path;

   // version 15: the panning ratio of the items that have one. A payload of v14 stopped
   // before this, and every item of such a project plays at the places the kit gives its
   // sounds - which is exactly what those projects were heard at.
   if (version >= 15) {
      uint32_t npans = 0;
      if (!r.u32(npans) || npans > 65536)
         return false; // a payload that says v15 has to carry this tail
      for (uint32_t i = 0; i < npans; ++i) {
         uint64_t id = 0;
         double   v  = 1.0;
         if (!r.u64(id) || !r.f64(v))
            return false;
         if (Clip *c = fresh.arrangement.find(id))
            c->pan_spread = std::max(0.0, std::min(8.0, v));
      }
   }

   fresh.setColorIndex(fresh.color_index);
   fresh.preview_level = std::min(1.0, std::max(0.0, fresh.preview_level));
   if (fresh.preview_bpm < 0.0)
      fresh.preview_bpm = 0.0;
   if (fresh.preview_bpm > 0.0 && fresh.preview_bpm < 20.0)
      fresh.preview_bpm = 20.0;
   if (fresh.preview_bpm > 300.0)
      fresh.preview_bpm = 300.0;
   if (fresh.ppq < 24 || fresh.ppq > 65536)
      fresh.ppq = 9600;
   if (fresh.arrangement.snap_beats < 0.0)
      fresh.arrangement.snap_beats = 0.0;
   if (fresh.arrangement.px_per_beat < 4.0)
      fresh.arrangement.px_per_beat = 24.0;
   if (fresh.arrangement.bpm_fallback <= 0.0)
      fresh.arrangement.bpm_fallback = 120.0;
   if (fresh.roll_snap_div < 0 || fresh.roll_snap_div >= kRollSnapCount)
      fresh.roll_snap_div = 3;

   fresh.valid = true;
   s         = fresh;
   return true;
}

} // namespace tmv
