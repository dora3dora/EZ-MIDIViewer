#include "core/settings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <vector>

#include "port/port.h" // Win32 file / shell calls, or their macOS stand-in

#include "core/midi.h"
#include "core/model.h"
#include "core/naming.h" // the name, the folder and the file this tool writes

namespace tmv {
namespace {

// The names are in core/naming.h: kSettingsFileName (ez_midiviewer.ini) inside
// kDataFolderName (%APPDATA%\EZ-MIDIViewer), with kEnvSettings as the override - one
// spelling, no fallback: see settingsCandidates().

std::wstring trimWs(const std::wstring &s) {
   size_t b = 0, e = s.size();
   while (b < e && (s[b] == L' ' || s[b] == L'\t' || s[b] == L'\r' || s[b] == L'\n'))
      ++b;
   while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t' || s[e - 1] == L'\r' || s[e - 1] == L'\n'))
      --e;
   return s.substr(b, e - b);
}

std::wstring stripQuotes(std::wstring s) {
   if (s.size() >= 2
       && ((s.front() == L'"' && s.back() == L'"') || (s.front() == L'\'' && s.back() == L'\'')))
      s = s.substr(1, s.size() - 2);
   return s;
}

std::wstring lowerAscii(std::wstring s) {
   for (wchar_t &c : s)
      if (c < 0x80)
         c = wchar_t(std::tolower(int(c)));
   return s;
}

bool toBool(const std::wstring &v, bool fallback) {
   const std::wstring s = lowerAscii(v);
   if (s == L"1" || s == L"on" || s == L"true" || s == L"yes" || s == L"y")
      return true;
   if (s == L"0" || s == L"off" || s == L"false" || s == L"no" || s == L"n")
      return false;
   return fallback;
}

double toReal(const std::wstring &v, double fallback) {
   const std::wstring s = trimWs(v);
   if (s.empty())
      return fallback;
   wchar_t *end = nullptr;
   const double d = std::wcstod(s.c_str(), &end);
   return (end == s.c_str()) ? fallback : d;
}

// utf-8 when it decodes cleanly, otherwise the machine ANSI code page: an ini that
// was edited in Notepad with a Japanese path still reads back correctly.
std::wstring decodeText(const std::vector<uint8_t> &bytes) {
   size_t off  = 0;
   bool   utf8 = false;
   if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
      utf8 = true;
      off  = 3;
   }
   const int n = int(bytes.size() - off);
   if (n <= 0)
      return std::wstring();

   const char *p   = reinterpret_cast<const char *>(bytes.data() + off);
   int         cp  = CP_UTF8;
   int         wide = MultiByteToWideChar(CP_UTF8, utf8 ? 0 : MB_ERR_INVALID_CHARS, p, n, nullptr, 0);
   if (wide <= 0) { // not valid utf-8: read it as ANSI
      cp   = CP_ACP;
      wide = MultiByteToWideChar(cp, 0, p, n, nullptr, 0);
   }
   if (wide <= 0)
      return std::wstring();
   std::wstring s(size_t(wide), L'\0');
   MultiByteToWideChar(cp, 0, p, n, &s[0], wide);
   return s;
}

void applyKey(Settings &out, const std::wstring &section, const std::wstring &key, const std::wstring &value,
              int &found) {
   if (key == L"version" && (section.empty() || section == L"general")) {
      out.version     = int(toReal(value, double(out.version)));
      out.has_version = true;
      ++found;
      return;
   }
   if (key == L"root") {
      out.root_folder = value;
      ++found;
      return;
   }
   if (key == L"export" || key == L"export_dir" || key == L"exportfolder" || key == L"out_folder") {
      out.export_folder = value;
      ++found;
      return;
   }
   // The user's own MIDI folders: one `user=` line each, and a `user_name=` right behind a
   // line says what that branch is called in the LIBRARY pane (0.15.3). A file that knows only
   // one folder simply carries one line, and that is the first entry of the list - which is
   // also what `user_folder` mirrors, so an older caller keeps reading what it always read.
   if (key == L"user" || key == L"user_folder" || key == L"userfolder" || key == L"usermidi"
       || key == L"user_midi" || key == L"user_dir") {
      const std::wstring clean = trimWs(value);
      if (clean.empty())
         return;
      for (const UserFolder &seen : out.user_folders)
         if (_wcsicmp(seen.path.c_str(), clean.c_str()) == 0)
            return; // the same folder named twice is one branch, not two
      out.user_folders.push_back(UserFolder{clean, std::wstring()});
      if (out.user_folder.empty())
         out.user_folder = clean;
      ++found;
      return;
   }
   if (key == L"user_name" || key == L"username" || key == L"branch" || key == L"user_branch") {
      if (out.user_folders.empty())
         return; // a name with no folder of its own to hand to
      out.user_folders.back().name = trimWs(value);
      ++found;
      return;
   }
   if (key == L"bpm" || key == L"tempo" || key == L"preview_bpm") {
      out.preview_bpm = toReal(value, out.preview_bpm);
      ++found;
      return;
   }
   if (key == L"audio_out" || key == L"synth" || key == L"internal" || (key == L"out" && section == L"audio")) {
      out.audio_out     = toBool(value, out.audio_out);
      out.has_audio_out = true;
      ++found;
      return;
   }
   // The colour scheme and the built-in kit are named here - the colours and the kit
   // themselves are preset files of their own, so a hand written name is enough.
   if (key == L"scheme" || key == L"theme" || key == L"colours" || key == L"colors") {
      out.theme_scheme = value;
      ++found;
      return;
   }
   // The two ratios of the outgoing MIDI (0.16.1): the ratio every note this plug-in hands out
   // goes through, and - for as far as the ini keeps the line - how wide its panning was. The
   // untouched case is `vel=1` (x100 %, the strength the files write) and `pan=1` (the kit as
   // wide as it stands); both still count as written. A file of version 5 or older wrote an
   // **amount** for `vel` (-2 .. +2); parseSettingsText() reads that as `1 + amount`.
   if ((key == L"vel" || key == L"vel_scale" || key == L"velocity") && section == L"midi") {
      out.midi_vel     = toReal(value, out.midi_vel);
      out.has_midi_vel = true;
      ++found;
      return;
   }
   if ((key == L"pan" || key == L"pan_scale" || key == L"pan_spread") && section == L"midi") {
      out.midi_pan     = toReal(value, out.midi_pan);
      out.has_midi_pan = true;
      ++found;
      return;
   }
   // Does removing a preset ask first? A line is a choice, so it is remembered as one.
   if (key == L"confirm_delete" || key == L"confirm_preset_delete" || key == L"ask_delete") {
      out.confirm_delete     = toBool(value, out.confirm_delete);
      out.has_confirm_delete = true;
      ++found;
      return;
   }
   if (key == L"kit" || key == L"synth_kit" || key == L"synth_preset") {
      out.synth_kit = value;
      ++found;
      return;
   }
   // The favourite patterns of the library: one `fav=` line per file, in the order they were
   // marked. Since 0.15.2 the text is measured from [paths] root, so a library that moves to
   // another drive keeps its stars; a full path still reads and is spelled the short way the
   // next time the file is written. `fav_user=` is the very same thing for the user's own MIDI
   // folders, and since 0.15.3 it says **which** of them: `fav_user=<n>=<path>`, n being the
   // 1-based place of that folder among the `user=` lines. A line without the number (an older
   // file, which could only name one folder) belongs to the first one. The same file named
   // twice is one favourite, not two.
   const bool is_fav      = (key == L"fav" || key == L"favourite" || key == L"favorite");
   const bool is_fav_user = (key == L"fav_user" || key == L"favuser" || key == L"favourite_user"
                             || key == L"favorite_user");
   if (is_fav && !value.empty()) {
      for (const std::wstring &seen : out.favourites)
         if (_wcsicmp(seen.c_str(), value.c_str()) == 0)
            return;
      out.favourites.push_back(value);
      ++found;
      return;
   }
   if (is_fav_user && !value.empty()) {
      int          folder = 1;
      std::wstring ref    = value;
      const size_t eq     = value.find(L'=');
      bool         digits = eq != std::wstring::npos && eq > 0;
      for (size_t i = 0; i < eq && digits; ++i)
         if (value[i] < L'0' || value[i] > L'9')
            digits = false;
      if (digits) {
         folder = int(std::stoi(value.substr(0, eq)));
         ref    = value.substr(eq + 1);
      }
      if (folder <= 0 || ref.empty())
         return;
      for (const UserFavourite &seen : out.favourites_user)
         if (seen.folder == folder && _wcsicmp(seen.ref.c_str(), ref.c_str()) == 0)
            return;
      out.favourites_user.push_back(UserFavourite{folder, ref});
      ++found;
   }
}

// ---- paths, and the folder a stored path is measured from ------------------
// The separators are folded to '\', and the noise a hand-typed line carries (outer spaces,
// a trailing separator) is taken away. "D:\mididata\" and "D:/mididata" then mean one thing.
// The four functions that answer with a path (pathIsAbsolute, pathInsideFolder,
// favouriteRefOf, favouritePathOf) are part of the header and live below this block; they
// all measure through here.
std::wstring normPath(std::wstring s) {
   for (wchar_t &ch : s)
      if (ch == L'/')
         ch = L'\\';
   while (!s.empty() && s.front() == L' ')
      s.erase(s.begin());
   while (!s.empty() && s.back() == L' ')
      s.pop_back();
   while (s.size() > 3 && s.back() == L'\\')
      s.pop_back(); // a bare root ("D:\") keeps its slash, a folder does not need one
   return s;
}

// envValue() itself lives in core/naming.h: it takes the names to try, in order, which is
// what keeps the lookup of an override in one place.

std::wstring parentOf(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   return (sep == std::wstring::npos) ? std::wstring() : path.substr(0, sep);
}

// the folder the settings, the kits, the colour schemes and the note maps live in
std::wstring appDataRoot() {
   wchar_t *known = nullptr;
   if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &known)) && known) {
      const std::wstring folder = known;
      CoTaskMemFree(known);
      return folder;
   }
   return envValue({L"APPDATA"});
}

std::wstring appDataIni(const wchar_t *folder, const wchar_t *file) {
   const std::wstring appdata = appDataRoot();
   if (appdata.empty())
      return std::wstring();
   return appdata + L"\\" + folder + L"\\" + file;
}

} // namespace

// ------------------------------------------------------------------ a favourite and its folder
// A favourite is stored as a path measured from the folder it stands in, so moving the
// library (another drive, another folder, another machine) does not take the stars away:
// the same reference simply stands on the new place. A line that is a whole path - one an
// older build wrote, or one a person typed - is still read, and is spelled the short way
// again the next time the file is written.
bool pathIsAbsolute(const std::wstring &path) {
   const std::wstring p = normPath(path);
   if (p.size() >= 2 && p[1] == L':')
      return true; // "D:\..."
   return p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\'; // "\\server\share"
}

bool pathInsideFolder(const std::wstring &path, const std::wstring &folder) {
   const std::wstring f = normPath(folder);
   if (f.empty())
      return false;
   const std::wstring p = normPath(path);
   if (p.size() <= f.size() || p[f.size()] != L'\\')
      return false; // "D:\midi2\x" is not inside "D:\midi"
   return _wcsnicmp(p.c_str(), f.c_str(), f.size()) == 0;
}

std::wstring favouriteRefOf(const std::wstring &path, const std::wstring &root,
                            const std::wstring &user, bool *under_user) {
   if (under_user)
      *under_user = false;
   const std::wstring p = normPath(path);
   if (p.empty())
      return std::wstring();
   // The user's own folder is asked first: it may well stand inside the library, and a
   // pattern of one's own is a different thing from a pattern of the library.
   const std::wstring u = normPath(user);
   if (!u.empty() && pathInsideFolder(p, u)) {
      if (under_user)
         *under_user = true;
      return p.substr(u.size() + 1);
   }
   const std::wstring r = normPath(root);
   if (!r.empty() && pathInsideFolder(p, r))
      return p.substr(r.size() + 1);
   return p; // nothing to measure it from: the full path is what the file can carry
}

std::wstring favouritePathOf(const std::wstring &ref, const std::wstring &root,
                             const std::wstring &user, bool under_user) {
   const std::wstring r = normPath(ref);
   if (r.empty())
      return std::wstring();
   if (pathIsAbsolute(r))
      return r; // an older line, or one typed in whole
   const std::wstring base = normPath(under_user ? user : root);
   if (base.empty())
      return std::wstring(); // the folder it was measured from is not known
   return base + L"\\" + r;
}

// ------------------------------------------------------------------ several folders of one's own
// (0.15.3) A settings file can name more than one of them, so a favourite of one has to say
// which: the reference is measured from that folder, and the place it has in the list is the
// way back to it. An empty path never becomes a branch.
std::vector<UserFolder> effectiveUserFolders(const std::wstring &single, const std::vector<UserFolder> &list) {
   if (!list.empty())
      return list;
   return userFoldersOf(single);
}

namespace {

// the folder of the list that a path really stands in (0 = the library, -1 = neither)
int userFolderHolding(const std::wstring &path, const std::vector<UserFolder> &users) {
   for (size_t i = 0; i < users.size(); ++i) {
      const std::wstring u = normPath(users[i].path);
      if (!u.empty() && pathInsideFolder(path, u))
         return int(i) + 1;
   }
   return 0;
}

bool folderHasFile(const std::wstring &folder, const std::wstring &ref) {
   const std::wstring base = normPath(folder);
   if (base.empty() || ref.empty())
      return false;
   const std::wstring full = base + L"\\" + ref;
   return GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES;
}

} // namespace

std::wstring favouriteRefOf(const std::wstring &path, const std::wstring &root,
                            const std::vector<UserFolder> &users, int *user_index) {
   if (user_index)
      *user_index = 0;
   const std::wstring p = normPath(path);
   if (p.empty())
      return std::wstring();
   // A folder of one's own is asked first: it may well stand inside the library, and a pattern
   // of one's own is a different thing from a pattern of the library.
   const int mine = userFolderHolding(p, users);
   if (mine > 0) {
      const std::wstring u = normPath(users[size_t(mine - 1)].path);
      if (user_index)
         *user_index = mine;
      return p.substr(u.size() + 1);
   }
   const std::wstring r = normPath(root);
   if (!r.empty() && pathInsideFolder(p, r))
      return p.substr(r.size() + 1);
   if (user_index)
      *user_index = -1; // nothing to measure it from: the whole path is what the file can carry
   return p;
}

std::wstring favouritePathOf(const std::wstring &ref, const std::wstring &root,
                             const std::vector<UserFolder> &users, int user_index) {
   const std::wstring r = normPath(ref);
   if (r.empty())
      return std::wstring();
   if (pathIsAbsolute(r))
      return r; // an older line, or one typed in whole

   if (user_index <= 0) {
      const std::wstring base = normPath(root);
      return base.empty() ? std::wstring() : base + L"\\" + r;
   }

   // the place the line names, when the list still has it
   if (user_index <= int(users.size())) {
      const std::wstring asked = normPath(users[size_t(user_index - 1)].path);
      if (!asked.empty() && folderHasFile(asked, r))
         return asked + L"\\" + r;
      // the list was reordered or a folder taken away: land on the folder the pattern is
      // really in, rather than on a place that means something else now
      for (const UserFolder &u : users)
         if (folderHasFile(u.path, r))
            return normPath(u.path) + L"\\" + r;
      // nothing on disk says where it is: keep the folder that was asked for, so a drive that
      // is simply away at the moment shows its stars again when it comes back
      return asked.empty() ? std::wstring() : asked + L"\\" + r;
   }

   for (const UserFolder &u : users)
      if (folderHasFile(u.path, r))
         return normPath(u.path) + L"\\" + r;
   return std::wstring(); // no folder of the list can carry this reference
}

// ------------------------------------------------------------------ the folders
std::wstring settingsDataFolder() {
   const std::wstring appdata = appDataRoot();
   if (appdata.empty())
      return std::wstring();
   return appdata + L"\\" + kDataFolderName;
}

// ------------------------------------------------------------------ locations
std::vector<std::wstring> settingsCandidates(const std::wstring &plugin_dir) {
   std::vector<std::wstring> out;
   auto add = [&out](const std::wstring &p) {
      if (p.empty())
         return;
      for (const std::wstring &seen : out)
         if (_wcsicmp(seen.c_str(), p.c_str()) == 0)
            return;
      out.push_back(p);
   };

   add(envValue({kEnvSettings}));
   add(appDataIni(kDataFolderName, kSettingsFileName));
   if (!plugin_dir.empty())
      add(plugin_dir + L"\\" + kSettingsFileName);
   return out;
}

std::wstring settingsWritePath(const std::wstring &plugin_dir) {
   const std::vector<std::wstring> all = settingsCandidates(plugin_dir);
   return all.empty() ? std::wstring() : all.front();
}

// ------------------------------------------------------------------ text form
bool parseSettingsText(const std::wstring &text, Settings &out) {
   int          found   = 0;
   std::wstring section;

   size_t pos = 0;
   while (pos < text.size()) {
      const size_t nl   = text.find(L'\n', pos);
      const size_t stop = (nl == std::wstring::npos) ? text.size() : nl;
      std::wstring line = trimWs(text.substr(pos, stop - pos));
      pos               = (nl == std::wstring::npos) ? text.size() : nl + 1;

      if (line.empty() || line.front() == L';' || line.front() == L'#')
         continue;
      if (line.front() == L'[') {
         const size_t cl = line.find(L']');
         if (cl != std::wstring::npos && cl > 1)
            section = lowerAscii(line.substr(1, cl - 1));
         continue;
      }
      const size_t eq = line.find(L'=');
      if (eq == std::wstring::npos || eq == 0)
         continue;

      const std::wstring key = lowerAscii(trimWs(line.substr(0, eq)));
      const std::wstring val = stripQuotes(trimWs(line.substr(eq + 1)));
      applyKey(out, section, key, val, found);
   }

   // The `Global vel` knob of the window shows a ratio now (x0 % .. x400 %, x100 % = the strength
   // the files write), and version 6 of the file spells that ratio. A `vel` line of an older file
   // was an **amount** put on or taken off what the files write (-2 .. +2, and the old code
   // multiplied by `1 + amount`), so it is carried across in that spelling: the end of the old
   // dial lands on the same loudness as the end of the new one, and the middle of the old dial
   // (`vel=0`) is exactly where the new one starts.
   if (out.has_midi_vel && out.version < kVelRatioVersion) {
      const double amount = std::max(-2.0, std::min(2.0, out.midi_vel));
      const double ratio  = 1.0 + amount;
      out.midi_vel        = std::max(0.0, std::min(4.0, ratio));
   }
   return found > 0;
}

std::wstring settingsText(const Settings &s) {
   std::wstring t;
   t += L"; EZ-MIDIViewer - user settings\r\n";
   t += L"; The plug-in rewrites this file when the MIDI library folder, the export\r\n";
   t += L"; folder, the preview tempo, the built-in synth output, the colour scheme or\r\n";
   t += L"; the built-in kit change.\r\n";
   t += L"; Values may be quoted. An empty key keeps the built-in default.\r\n"
        L"; version: what this file is - an older file without this line asked for the\r\n"
        L"; built-in synth as a default, not as a choice, so that line is not kept.\r\n\r\n";

   t += L"[general]\r\n";
   t += L"version=" + std::to_wstring(kSettingsVersion) + L"\r\n";
   // Whether the x of a preset row asks first. Asked is the default, and the line says so
   // rather than leaving the file quiet about it.
   t += L"confirm_delete=" + std::wstring(s.confirm_delete ? L"1" : L"0") + L"\r\n\r\n";

   t += L"[paths]\r\n";
   t += L"root=" + s.root_folder + L"\r\n";
   t += L"export=" + s.export_folder + L"\r\n";
   // The user's own MIDI folders: one `user=` line each, with a `user_name=` behind the one it
   // belongs to when the branch was given a name of its own. A file that only ever had one
   // folder keeps the single line it always had.
   for (const UserFolder &u : effectiveUserFolders(s.user_folder, s.user_folders)) {
      t += L"user=" + u.path + L"\r\n";
      if (!u.name.empty())
         t += L"user_name=" + u.name + L"\r\n";
   }
   t += L"\r\n";

   wchar_t bpm[32] = {0};
   ezSwprintf(bpm, 32, L"%.1f", s.preview_bpm);
   t += L"[preview]\r\n";
   t += L"bpm=" + std::wstring(bpm) + L"\r\n\r\n";

   t += L"[audio]\r\n";
   t += L"out=" + std::wstring(s.audio_out ? L"1" : L"0") + L"\r\n\r\n";

   t += L"[look]\r\n";
   t += L"scheme=" + s.theme_scheme + L"\r\n";
   t += L"kit=" + s.synth_kit + L"\r\n";

   // The two knobs of the outgoing MIDI (0.16.1). `vel` is the ratio of the `Global vel` dial
   // (0 .. 4 of what the files write, 1 = nothing changed = where the knob starts), `pan` a spread
   // (0 .. 4, 1 = the kit as it stands and the middle of the dial, 4 = the far end of it since
   // 0.16.2). A file of version 5 or older wrote `vel` as an amount instead; the reader turns such
   // a line into this spelling, and the line comes back here.
   wchar_t vr[32] = {0};
   wchar_t pr[32] = {0};
   ezSwprintf(vr, 32, L"%.3f", s.midi_vel);
   ezSwprintf(pr, 32, L"%.3f", s.midi_pan);
   t += L"\r\n[midi]\r\n";
   t += L"vel=" + std::wstring(vr) + L"\r\n";
   t += L"pan=" + std::wstring(pr) + L"\r\n";

   // The favourite patterns: one line each, in the order they were marked, measured from the
   // folder they stand in ([paths] user for a pattern of one's own, [paths] root for one of
   // the library). A library file that is gone simply never gets picked again - the line is
   // kept, because the folder may come back (an external drive, a moved library).
   t += L"\r\n; favourites, measured from [paths] root / [paths] user\r\n[library]\r\n";
   for (const std::wstring &f : s.favourites)
      t += L"fav=" + f + L"\r\n";
   for (const UserFavourite &f : s.favourites_user)
      t += L"fav_user=" + std::to_wstring(f.folder) + L"=" + f.ref + L"\r\n";
   return t;
}

// ------------------------------------------------------------------ files
bool loadSettings(Settings &out, const std::wstring &plugin_dir) {
   out.path = settingsWritePath(plugin_dir);

   int      seen  = 0;
   Settings fresh;
   for (const std::wstring &file : settingsCandidates(plugin_dir)) {
      std::vector<uint8_t> bytes;
      if (!readFileBytes(file, bytes) || bytes.empty())
         continue;
      Settings one;
      if (!parseSettingsText(decodeText(bytes), one))
         continue;

      // the first file carrying a key wins: the candidates are priority ordered
      if (!one.root_folder.empty() && fresh.root_folder.empty())
         fresh.root_folder = one.root_folder;
      if (!one.export_folder.empty() && fresh.export_folder.empty())
         fresh.export_folder = one.export_folder;
      if (!one.user_folder.empty() && fresh.user_folder.empty())
         fresh.user_folder = one.user_folder;
      // ... and the list of them: several `user=` lines are one list, so mixing two files'
      // lists would name folders nobody picked. The single line of an older file already came
      // in as the first entry of that list.
      if (fresh.user_folders.empty() && !one.user_folders.empty())
         fresh.user_folders = one.user_folders;
      // the colour scheme and the built-in kit are kept by name: a fresh instance of
      // this build looks and sounds like the last one this user worked with
      if (!one.theme_scheme.empty() && fresh.theme_scheme.empty())
         fresh.theme_scheme = one.theme_scheme;
      if (!one.synth_kit.empty() && fresh.synth_kit.empty())
         fresh.synth_kit = one.synth_kit;
      // the favourite patterns come with the first file that carries any: they are a list,
      // so mixing two files' lists would invent marks nobody made. The library's own and the
      // user's own folder are one list each, and both are measured from [paths] above.
      if (fresh.favourites.empty() && !one.favourites.empty())
         fresh.favourites = one.favourites;
      if (fresh.favourites_user.empty() && !one.favourites_user.empty())
         fresh.favourites_user = one.favourites_user;
      if (one.preview_bpm > 0.0 && fresh.preview_bpm <= 0.0)
         fresh.preview_bpm = one.preview_bpm;
      if (one.has_audio_out && !fresh.has_audio_out) {
         fresh.audio_out     = one.audio_out;
         fresh.has_audio_out = true;
      }
      // The two MIDI knobs and the delete question: a file that says nothing keeps the default
      // (the velocity ratio at x100 %, the panning spread at the middle of the kit, the question
      // asked), and the highest priority file that does say something wins, like every other line
      // here. A `vel` line of a file older than version 6 was an amount, and parseSettingsText()
      // already handed it over as the ratio this build uses.
      if (one.has_midi_vel && !fresh.has_midi_vel) {
         fresh.midi_vel     = one.midi_vel;
         fresh.has_midi_vel = true;
      }
      if (one.has_midi_pan && !fresh.has_midi_pan) {
         fresh.midi_pan     = one.midi_pan;
         fresh.has_midi_pan = true;
      }
      if (one.has_confirm_delete && !fresh.has_confirm_delete) {
         fresh.confirm_delete     = one.confirm_delete;
         fresh.has_confirm_delete = true;
      }
      if (one.has_version && !fresh.has_version) {
         fresh.version     = one.version;
         fresh.has_version = true;
      }
      ++seen;
   }

   if (!seen)
      return false;

   out.root_folder   = fresh.root_folder;
   out.export_folder = fresh.export_folder;
   out.user_folder   = fresh.user_folder;
   out.user_folders  = fresh.user_folders;
   // a file that only carried the single `user=` line: the list is that one folder, unnamed, so
   // everything downstream works with the list alone
   if (out.user_folders.empty() && !out.user_folder.empty())
      out.user_folders = userFoldersOf(out.user_folder);
   if (out.user_folder.empty() && !out.user_folders.empty())
      out.user_folder = out.user_folders.front().path;
   out.theme_scheme  = fresh.theme_scheme;
   out.synth_kit     = fresh.synth_kit;
   out.favourites    = fresh.favourites;
   out.favourites_user = fresh.favourites_user;
   out.preview_bpm   = fresh.preview_bpm;
   out.audio_out     = fresh.audio_out;
   out.has_audio_out = fresh.has_audio_out;
   out.midi_vel      = fresh.midi_vel;
   out.midi_pan      = fresh.midi_pan;
   out.confirm_delete = fresh.confirm_delete;
   out.has_midi_vel  = fresh.has_midi_vel;
   out.has_midi_pan  = fresh.has_midi_pan;
   out.has_confirm_delete = fresh.has_confirm_delete;
   out.version       = fresh.version;
   out.has_version   = fresh.has_version;
   out.valid         = true;
   return true;
}

bool saveSettings(const Settings &s, std::wstring *error) {
   const std::wstring file = s.path.empty() ? settingsWritePath(std::wstring()) : s.path;
   if (file.empty()) {
      if (error)
         *error = L"no settings file is reachable";
      return false;
   }

   const std::wstring folder = parentOf(file);
   if (!folder.empty() && GetFileAttributesW(folder.c_str()) == INVALID_FILE_ATTRIBUTES) {
      const DWORD err = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
      if (err != ERROR_SUCCESS && err != ERROR_ALREADY_EXISTS) {
         if (error)
            *error = L"cannot create " + folder;
         return false;
      }
   }

   const std::string             utf8  = utf8FromWide(settingsText(s));
   const std::vector<uint8_t>    bytes(utf8.begin(), utf8.end());
   if (!writeFileBytes(file, bytes.data(), bytes.size())) {
      if (error)
         *error = L"cannot write " + file;
      return false;
   }
   return true;
}

} // namespace tmv

