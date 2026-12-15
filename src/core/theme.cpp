// The colour schemes: the built-in "Default", the .tmtheme files, and the small
// colour maths the editor pop-up needs (cycle a slot, step its lightness).
#include "core/theme.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cwctype>
#include <string>

#include "port/port.h" // Win32 file / shell calls, or their macOS stand-in

#include "core/midi.h"
#include "core/model.h" // utf8FromWide / wideFromUtf8
#include "core/naming.h"  // the name, the folders, envValue
#include "core/settings.h" // settingsDataFolder

namespace tmv {
namespace {

// The scheme this build was painted with before colours became a setting: exactly the
// literals the paint code used, so pulling "Default" changes nothing at all.
constexpr uint32_t kStandard[kThemeSlots] = {
    0x23262EFF, // bg
    0x2C303AFF, // panel
    0x1B1E26FF, // head
    0x3C4252FF, // line
    0xE6E9F0FF, // text
    0x9AA3B5FF, // dim
    0x4FA3D9FF, // accent
    0x98C379FF, // play
    0xE06C75FF, // danger
    0x1E222CFF, // roll body
    0x262B36FF, // ruler
    0x242834FF, // read-out box
    0x333846FF, // button, off
    0x3B4557FF, // button, on
    0x444B5CFF, // button outline
    0x2A2E38FF, // button that cannot be pressed
    0xC4483FFF, // the DRAG button: red, and lit on purpose
    0xE0A96CFF, // the header word of the pane the play button arms: warm, and it stands out
    0x4A2A2CFF, // the VIEWER header while notes are being edited: a dark red band
    0xE5C17CFF, // the "done" button of that header: warm yellow, the way out of the edit
    0xD25548FF, // the ARRANGE cursor: a red line and a red ▼ in its ruler
};

const char *const kSlotNames[kThemeSlots] = {
    "background", "pane",         "header",  "separator", "label",     "secondary",
    "accent",     "playing",      "warning", "piano roll", "ruler",    "read-out box",
    "button",     "button on",    "button outline", "button off", "drag handle",
    "play subject", "editing header", "done button", "arrange cursor",
};

const char *const kSlotKeys[kThemeSlots] = {
    "bg",    "panel", "head",   "line",  "text", "dim",   "accent", "play",
    "danger", "roll", "ruler",  "field", "btn",  "btn_on", "btn_edge", "btn_dis", "drag",
    "subject", "edit-head", "done", "cursor",
};

// The ramps a slot may be set to by clicking its chip. Every entry of a ramp keeps
// the same role (a dark surface stays dark enough for the labels to read), so
// clicking around cannot turn the window into something unreadable - and each ramp
// carries the colour the built-in scheme uses for its slots, so "Default" can always
// be cycled back to.
const uint32_t kRampDark[] = {
    0x151520FF, 0x1B1E26FF, 0x1E222CFF, 0x202430FF, 0x23262EFF, 0x242834FF, 0x262B36FF,
    0x2A2E38FF, 0x2C303AFF, 0x333846FF, 0x343A46FF, 0x3A2E2EFF, 0x3B4557FF, 0x2E3630FF,
    0x332E3CFF, 0x3C3226FF,
};
const uint32_t kRampMid[] = {
    0x30363FFF, 0x3C4252FF, 0x444B5CFF, 0x475063FF, 0x54606FFF, 0x62463CFF, 0x44604CFF,
    0x4A4064FF, 0x5A5A44FF, 0x2E4A58FF, 0x6A4A58FF,
};
const uint32_t kRampText[] = {
    0x9AA3B5FF, 0xC8CEDAFF, 0xDDE2EAFF, 0xE6E9F0FF, 0xF2F5FAFF, 0xFFFFFFFF, 0xE8D9B5FF,
    0xC9E8C0FF, 0xF0C8C8FF, 0xBBD8EEFF,
};
const uint32_t kRampBright[] = {
    0x4FA3D9FF, 0x6FB4E8FF, 0x4FC1B2FF, 0x98C379FF, 0xC3D94FFF, 0xE5C17CFF, 0xE0A96CFF,
    0xE06C75FF, 0xD9719AFF, 0xB07FE0FF, 0xFF8040FF, 0x70B0FFFF,
};
// The reds the DRAG handle may be set to: it is the one button that has to stand out of
// the row, so the ramp stays warm and never wanders into the blue / green of the others.
const uint32_t kRampRed[] = {
    0x8E2F2FFF, 0xA03A32FF, 0xB54238FF, 0xC4483FFF, 0xD25548FF, 0xE06C75FF, 0xE5866CFF,
    0xC74B6BFF, 0x9E3B52FF, 0xB8541EFF, 0xD46A2AFF,
};
// The dark reds of the VIEWER header while it edits: a band the labels are painted on, so
// the ramp stays dark enough for the text to read and warm enough to say "editing".
const uint32_t kRampEditHead[] = {
    0x2E1E20FF, 0x382022FF, 0x422628FF, 0x4A2A2CFF, 0x552F32FF, 0x613638FF, 0x6E3E40FF,
    0x7C484AFF, 0x8A5250FF, 0x3A2E2EFF, 0x2C303AFF,
};
// The warms of the "done" button: it sits inside the editing band, which is already red, so
// its own colour has to be a step away from red without leaving the warm end of the wheel -
// ambers and yellows, and one green-yellow for anyone who wants the opposite of the band.
const uint32_t kRampDone[] = {
    0x8A6A2CFF, 0xA8802CFF, 0xC49A35FF, 0xE5C17CFF, 0xF0D08AFF, 0xFFE08AFF, 0xC3D94FFF,
    0xE0A96CFF, 0xD9B45CFF, 0xB5C96CFF, 0x98C379FF,
};

std::vector<uint32_t> rampOf(int slot) {
   switch (slot) {
      case TH_BG:
      case TH_PANEL:
      case TH_HEAD:
      case TH_ROLL_BG:
      case TH_RULER_BG:
      case TH_FIELD_BG:
      case TH_BTN:
      case TH_BTN_ON:
      case TH_BTN_DIS:
         return std::vector<uint32_t>(std::begin(kRampDark), std::end(kRampDark));
      case TH_EDIT_HEAD:
         return std::vector<uint32_t>(std::begin(kRampEditHead), std::end(kRampEditHead));
      case TH_LINE:
      case TH_BTN_EDGE:
         return std::vector<uint32_t>(std::begin(kRampMid), std::end(kRampMid));
      case TH_TEXT:
      case TH_DIM:
         return std::vector<uint32_t>(std::begin(kRampText), std::end(kRampText));
      case TH_DRAG:
      case TH_CURSOR: // the arrange cursor: red like the drag handle, never a blue
         return std::vector<uint32_t>(std::begin(kRampRed), std::end(kRampRed));
      case TH_DONE: // the way out of a note edit: warm, and a step away from the band
         return std::vector<uint32_t>(std::begin(kRampDone), std::end(kRampDone));
      default:
         return std::vector<uint32_t>(std::begin(kRampBright), std::end(kRampBright));
   }
}

std::wstring presetPathIn(const std::wstring &dir, const std::wstring &name) {
   const std::wstring clean = sanitizePresetName(name, L"scheme");
   if (dir.empty() || clean.empty())
      return std::wstring();
   std::wstring d = dir;
   while (!d.empty() && (d.back() == L'\\' || d.back() == L'/'))
      d.pop_back();
   return d + L"\\" + clean + L".tmtheme";
}

std::wstring presetWhy(const wchar_t *why, const std::wstring &file) {
   std::wstring out = why;
   out += L": ";
   out += file;
   return out;
}

// the slot tables are kept as narrow strings (they are ASCII keys and names), the
// file form needs them wide
std::wstring wideOf(const char *text) { return wideFromUtf8(std::string(text ? text : "")); }

// ...and the keys read back from a file go the other way. They are ASCII by design
// (see kSlotKeys), so a plain copy is enough - and it keeps the conversion honest
// instead of letting the compiler narrow a wchar_t into a char.
std::string narrowOf(const std::wstring &text) {
   std::string out;
   out.reserve(text.size());
   for (const wchar_t c : text)
      out.push_back(c < 0x80 ? char(c) : '?');
   return out;
}

} // namespace

bool Theme::operator==(const Theme &o) const {
   for (int i = 0; i < kThemeSlots; ++i)
      if (c[i] != o.c[i])
         return false;
   return true;
}

const Theme &standardTheme() {
   static const Theme t = [] {
      Theme out;
      for (int i = 0; i < kThemeSlots; ++i)
         out.c[i] = kStandard[i];
      out.name = L"Default";
      return out;
   }();
   return t;
}

const char *themePresetDirName() { return "themes"; }
int        themeSlotCount() { return kThemeSlots; }
const char *const *themeSlotNames() { return kSlotNames; }
const char *const *themeSlotKeys() { return kSlotKeys; }

bool themeSlotOf(const char *key, int &slot) {
   if (!key)
      return false;
   for (int i = 0; i < kThemeSlots; ++i)
      if (_stricmp(key, kSlotKeys[i]) == 0) {
         slot = i;
         return true;
      }
   return false;
}

std::string themeSlotKey(int slot) {
   return (slot >= 0 && slot < kThemeSlots) ? std::string(kSlotKeys[slot]) : std::string();
}

std::wstring themeColourText(uint32_t rgba) {
   wchar_t buf[16];
   ezSwprintf(buf, 16, L"%02X%02X%02X", unsigned((rgba >> 24) & 0xFF), unsigned((rgba >> 16) & 0xFF),
                 unsigned((rgba >> 8) & 0xFF));
   return buf;
}

bool parseThemeColourText(const std::wstring &text, uint32_t &rgba) {
   std::wstring t = text;
   while (!t.empty() && (t.front() == L'#' || t.front() == L' '))
      t.erase(t.begin());
   if (t.size() != 6)
      return false;
   uint32_t v = 0;
   for (const wchar_t ch : t) {
      const wchar_t lo = wchar_t(std::towlower(ch));
      int           d  = -1;
      if (lo >= L'0' && lo <= L'9')
         d = int(lo - L'0');
      else if (lo >= L'a' && lo <= L'f')
         d = 10 + int(lo - L'a');
      if (d < 0)
         return false;
      v = (v << 4) | uint32_t(d);
   }
   rgba = (v << 8) | 0xFF; // 0xRRGGBBAA: a scheme colour is always opaque
   return true;
}

// The picker's COLORREF is 0x00BBGGRR; a scheme slot is 0xRRGGBBAA. Both directions of that
// translation live here, so the editor, a test and any later caller read the same rule (0.15.3).
uint32_t themeColourFromRef(uint32_t ref) {
   const uint32_t r = ref & 0xFFu, g = (ref >> 8) & 0xFFu, b = (ref >> 16) & 0xFFu;
   return (r << 24) | (g << 16) | (b << 8) | 0xFFu;
}

uint32_t themeRefFromColour(uint32_t rgba) {
   return (((rgba >> 8) & 0xFFu) << 16) | (((rgba >> 16) & 0xFFu) << 8) | ((rgba >> 24) & 0xFFu);
}

const std::vector<uint32_t> &themeCandidates(int slot) {
   // one table per slot, built on demand: the caller takes a reference without copying
   static std::vector<std::vector<uint32_t>> cache;
   while (int(cache.size()) <= slot)
      cache.push_back(rampOf(int(cache.size())));
   return cache[size_t(slot)];
}

uint32_t themeShiftLightness(uint32_t rgba, double amount) {
   const int    r = int((rgba >> 24) & 0xFF), g = int((rgba >> 16) & 0xFF), b = int((rgba >> 8) & 0xFF);
   const double a = std::max(-1.0, std::min(1.0, amount));
   auto         step = [a](int v) {
      const double t = a >= 0.0 ? 255.0 : 0.0;
      return std::fabs(a) * (t - double(v)) + double(v);
   };
   auto clamp8 = [](double v) {
      return uint32_t(std::max(0.0, std::min(255.0, double(std::lround(v)))));
   };
   return (clamp8(step(r)) << 24) | (clamp8(step(g)) << 16) | (clamp8(step(b)) << 8) | 0xFFu;
}

uint32_t themeTextColor(uint32_t back) {
   const double lum = 0.299 * double((back >> 24) & 0xFF) + 0.587 * double((back >> 16) & 0xFF)
                    + 0.114 * double((back >> 8) & 0xFF);
   return lum > 150.0 ? 0x1B1E26FFu : 0xE6E9F0FFu;
}

std::wstring sanitizePresetName(const std::wstring &name, const wchar_t *fallback) {
   static const wchar_t kBad[] = L"\\/:*?\"<>|";
   std::wstring         out;
   bool                 space = false;
   for (const wchar_t c : name) {
      if (c < 32 || wcschr(kBad, c) != nullptr) // a file name cannot hold these
         continue;
      if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r') {
         if (!out.empty())
            space = true; // a run of them becomes exactly one space, later
         continue;
      }
      if (space) {
         out.push_back(L' '); // a name may hold spaces: "Warm room", not "Warm-room"
         space = false;
      }
      if (out.size() < 64)
         out.push_back(c);
   }
   while (!out.empty() && (out.back() == L' ' || out.back() == L'-' || out.back() == L'.'))
      out.pop_back();
   return out.empty() ? std::wstring(fallback ? fallback : L"preset") : out;
}


std::wstring themeText(const std::wstring &name, const Theme &theme) {
   std::wstring out = L"# EZ-MIDIViewer - colour scheme\n";
   out += L"name=" + sanitizePresetName(name, L"scheme") + L"\n";
   for (int i = 0; i < kThemeSlots; ++i) {
      out += wideOf(kSlotKeys[i]) + L"=" + themeColourText(theme.c[i]) + L"\n";
      out += L"#   " + wideOf(kSlotNames[i]) + L"\n";
   }
   return out;
}

bool parseThemeText(const std::wstring &text, Theme &theme, std::wstring &name) {
   Theme  out  = standardTheme();
   bool   seen = false;
   size_t start = 0;
   name.clear();
   while (start <= text.size()) {
      const size_t     nl   = text.find(L'\n', start);
      std::wstring     line = text.substr(start, nl == std::wstring::npos ? std::wstring::npos : nl - start);
      while (!line.empty() && (line.back() == L'\r' || line.back() == L' '))
         line.pop_back();
      if (!line.empty() && line.front() == L'\uFEFF')
         line.erase(line.begin());
      if (!line.empty() && line.front() != L'#') {
         const size_t eq = line.find(L'=');
         if (eq != std::wstring::npos) {
            std::wstring key = line.substr(0, eq), val = line.substr(eq + 1);
            while (!key.empty() && key.back() == L' ')
               key.pop_back();
            while (!val.empty() && val.front() == L' ')
               val.erase(val.begin());
            if (key == L"name") {
               name = val;
            } else {
               int slot = -1;
               if (themeSlotOf(narrowOf(key).c_str(), slot)) {
                  uint32_t rgba = 0;
                  if (parseThemeColourText(val, rgba)) {
                     out.c[slot] = rgba;
                     seen        = true;
                  }
               }
            }
         }
      }
      if (nl == std::wstring::npos)
         break;
      start = nl + 1;
   }
   if (!seen)
      return false;
   theme = out;
   return true;
}

std::wstring themePresetDir() {
   // %EZMV_THEMES% wins (the tests use it), then the folder of the settings ini, then
   // %APPDATA%\EZ-MIDIViewer\themes - same order as the note maps.
   const std::wstring over = envValue({kEnvThemes});
   if (!over.empty())
      return over;
   const std::wstring ini = envValue({kEnvSettings});
   if (!ini.empty()) {
      const size_t sep = ini.find_last_of(L"\\/");
      if (sep != std::wstring::npos)
         return ini.substr(0, sep) + L"\\themes";
   }
   const std::wstring base = settingsDataFolder();
   if (!base.empty())
      return base + L"\\themes";
   return std::wstring(L".\\") + kDataFolderName + L"\\themes";
}


bool saveThemePresetTo(const std::wstring &dir, const std::wstring &name, const Theme &theme,
                       std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"the scheme needs a name";
      return false;
   }
   const size_t sep = file.find_last_of(L"\\/");
   if (sep != std::wstring::npos) {
      const std::wstring folder = file.substr(0, sep);
      DWORD              err    = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
      if (err != ERROR_SUCCESS && err != ERROR_ALREADY_EXISTS) {
         // the shell helper is not the only way: a plain create works for one level,
         // and that is all a preset folder ever is
         CreateDirectoryW(folder.c_str(), nullptr);
         err = GetFileAttributesW(folder.c_str());
         if (err == INVALID_FILE_ATTRIBUTES) {
            if (error)
               *error = presetWhy(L"the scheme folder could not be created", folder);
            return false;
         }
      }
   }
   // utf-8 with a BOM, the same shape as the settings ini: a scheme name written in
   // Japanese has to survive being opened in Notepad
   const std::string    utf8{utf8FromWide(themeText(name, theme))};
   std::vector<uint8_t> bytes{0xEF, 0xBB, 0xBF};
   bytes.insert(bytes.end(), utf8.begin(), utf8.end());
   if (!writeFileBytes(file, bytes.data(), bytes.size())) {
      if (error) {
         wchar_t why[96];
         ezSwprintf(why, 96, L"the scheme could not be written (errno %d)", errno);
         *error = presetWhy(why, file);
      }
      return false;
   }
   return true;
}

// Is there a scheme file by that name? The plug-in asks this before the settings ini is
// allowed to choose a scheme: an interrupted session can leave a name behind whose file
// is gone, and then the window would carry a name nothing answers to.
bool themePresetExists(const std::wstring &dir, const std::wstring &name) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty())
      return false;
   const DWORD attr = GetFileAttributesW(file.c_str());
   return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool loadThemePresetFrom(const std::wstring &dir, const std::wstring &name, Theme &theme,
                         std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"that scheme has no name";
      return false;
   }
   std::vector<uint8_t> bytes;
   if (!readFileBytes(file, bytes)) {
      if (error)
         *error = presetWhy(L"the scheme could not be read", file);
      return false;
   }
   std::wstring text = wideFromUtf8(std::string(bytes.begin(), bytes.end()));
   if (!text.empty() && text.front() == L'\uFEFF')
      text.erase(text.begin());
   std::wstring read_name;
   if (!parseThemeText(text, theme, read_name)) {
      if (error)
         *error = presetWhy(L"the scheme file holds no colour", file);
      return false;
   }
   theme.name = read_name.empty() ? sanitizePresetName(name, L"scheme") : read_name;
   return true;
}

bool deleteThemePresetIn(const std::wstring &dir, const std::wstring &name, std::wstring *error) {
   const std::wstring file = presetPathIn(dir, name);
   if (file.empty()) {
      if (error)
         *error = L"that scheme has no name";
      return false;
   }
   // A file that was just read or written can still be held for a moment, so the
   // removal is tried a few times before it is reported.
   for (int tryn = 0; tryn < 20; ++tryn) {
      if (DeleteFileW(file.c_str()) != FALSE)
         return true;
      const DWORD why = GetLastError();
      if (why != ERROR_SHARING_VIOLATION && why != ERROR_LOCK_VIOLATION) {
         if (error)
            *error = presetWhy(L"the scheme could not be removed", file);
         return false;
      }
      Sleep(25);
   }
   if (error)
      *error = presetWhy(L"the scheme is held by another window", file);
   return false;
}

std::vector<std::wstring> listThemePresetsIn(const std::wstring &dir) {
   std::vector<std::wstring> out;
   if (dir.empty())
      return out;
   std::wstring d = dir;
   while (!d.empty() && (d.back() == L'\\' || d.back() == L'/'))
      d.pop_back();
   WIN32_FIND_DATAW fd{};
   const std::wstring mask = d + L"\\*.tmtheme";
   const HANDLE       h    = FindFirstFileW(mask.c_str(), &fd);
   if (h == INVALID_HANDLE_VALUE)
      return out;
   do {
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
         continue;
      std::wstring n = fd.cFileName;
      const size_t dot = n.find_last_of(L'.');
      if (dot != std::wstring::npos)
         n.erase(dot);
      out.push_back(n);
   } while (FindNextFileW(h, &fd));
   FindClose(h);
   std::sort(out.begin(), out.end());
   return out;
}

// "Default" is written into the preset folder once, so the scheme this build started
// with shows up in the list like any other preset and can be copied from.
bool ensureDefaultThemePreset(std::wstring *error) {
   const std::wstring dir  = themePresetDir();
   const std::wstring file = presetPathIn(dir, L"Default");
   if (file.empty()) {
      if (error)
         *error = L"the scheme folder is not known";
      return false;
   }
   if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES)
      return true;
   return saveThemePresetTo(dir, L"Default", standardTheme(), error);
}

} // namespace tmv

