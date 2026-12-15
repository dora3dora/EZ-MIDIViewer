// The colours the window is painted with. They used to be written into the paint
// code as literals, which meant a window that was hard to read on a bright screen
// stayed that way: a scheme is a set of named colour slots now, it travels with the
// project, and it can be saved and pulled back as a preset file.
//
//   <name>.tmtheme           one scheme per file, in themePresetDir()
//     name=Default
//     bg=23262e              RRGGBB, six hex digits per slot (see themeSlotKey)
//     panel=2c303a
//     ...
//
// "Default" is the scheme this build started with. It ships as a built-in (so a
// fresh install always has it) and it is also written into the preset folder on the
// first run, which is what makes it show up in the list like any other preset.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tmv {

enum ThemeSlot : int {
   TH_BG = 0,   // the window behind the panes
   TH_PANEL,    // a pane's own background
   TH_HEAD,     // the toolbar and the pane headers
   TH_LINE,    // the separators, the grid, the pane borders
   TH_TEXT,     // the labels and the button captions
   TH_DIM,      // the read-outs - and a button that cannot be pressed
   TH_ACCENT,   // the value / outline of a control that is switched on
   TH_PLAY,     // playing, and the arrange item the VIEWER shows
   TH_DANGER,   // the destructive commands (- del, x note, un-map)
   TH_ROLL_BG,  // the piano roll body
   TH_RULER_BG, // the arrange ruler
   TH_FIELD_BG, // a read-out box / a text field
   TH_BTN,      // a button that can be pressed, not switched on
   TH_BTN_ON,   // the same button switched on
   TH_BTN_EDGE, // the outline of a button that can be pressed
   TH_BTN_DIS,  // a button that cannot be pressed
   // new in 0.15.0 (appended, so every older scheme keeps its slot numbers): the colour of
   // the DRAG button, which is kept lit on purpose - it is the handle the merged file is
   // carried out by. It is red by default so it cannot be mistaken for EXPORT / COPY.
   TH_DRAG,
   // ---- new in 0.15.2 (appended for the same reason) -----------------------
   // The word of the pane whose content the play button arms - or is playing: the LIBRARY
   // pane's "LIBRARY", or the ARRANGE pane's "ARRANGE". Two panes hold something that can
   // be played, and the window has to say which one ▶ takes; the coloured header word is
   // that saying, and clicking the word is the hand that switches it.
   TH_SUBJECT,
   // The header row of the VIEWER while it edits notes: its own band, reddish by default,
   // so "this roll is being edited" reads from across the room instead of only from the
   // little "done" button.
   TH_EDIT_HEAD,
   // ---- new in 0.16.2 (appended for the same reason) -----------------------
   // The "done" button the VIEWER header wears while the roll is being edited. It is the way
   // out of the edit, so it stands out of the row of buttons around it - warm yellow by
   // default, which is neither the accent blue nor the red band it sits on.
   TH_DONE,
   // The ARRANGE cursor: the line down the lane area and the ▼ in the ruler that say which bar
   // the next clip lands on, where the next clip is cut and where ▶ starts. Red by default:
   // the play head travelling over it is green, and the two have to be told apart at a glance.
   TH_CURSOR,
   kThemeSlots
};

struct Theme {
   uint32_t     c[kThemeSlots] = {};
   std::wstring name           = L"Default";

   // the slots are read and written by name: the colour pop-up sets a slot to one of
   // the candidate colours, so the subscript has to be usable on both sides of an =
   uint32_t       &operator[](int slot) { return c[slot]; }
   uint32_t        operator[](int slot) const { return c[slot]; }
   bool            operator==(const Theme &o) const;
   bool            operator!=(const Theme &o) const { return !(*this == o); }
};

// the scheme this build was shipped with, as the standard every edit starts from
const Theme &standardTheme();
const char *themePresetDirName(); // the folder name inside %APPDATA%

int                themeSlotCount();
const char *const *themeSlotNames();       // the display name of every slot
const char *const *themeSlotKeys();        // the key of every slot in a .tmtheme
bool               themeSlotOf(const char *key, int &slot);
std::string        themeSlotKey(int slot);

// one colour, six hex digits (RRGGBB) - the way it is written in the file
std::wstring themeColourText(uint32_t rgba);
bool         parseThemeColourText(const std::wstring &text, uint32_t &rgba);

// ---- the system colour picker's spelling (0.15.3) --------------------------
// A scheme slot is 0xRRGGBBAA, while a COLORREF - what ChooseColorW answers with and what it
// wants to be seeded with - is 0x00BBGGRR. The two used to be read straight through each other,
// which is why a colour picked by hand showed up in the slot as something else entirely.
uint32_t themeColourFromRef(uint32_t rgb_ref); // 0x00BBGGRR -> 0xRRGGBBAA (opaque)
uint32_t themeRefFromColour(uint32_t rgba);    // ... and the way back, for the picker to start on

// the colours a slot may be set to by a click on its chip (curated, so a scheme
// stays readable instead of turning into a rainbow)
const std::vector<uint32_t> &themeCandidates(int slot);
// -1 .. 1: darker .. lighter, keeping the hue. Used by the - / + of a row.
uint32_t themeShiftLightness(uint32_t rgba, double amount);
// the text colour that stays readable on top of `back`
uint32_t themeTextColor(uint32_t back);

// a name that can be used as a file name (no \ / : * ? " < > | , no trailing dots);
// `fallback` is what an empty name becomes ("scheme" here, "sound" for a patch)
std::wstring sanitizePresetName(const std::wstring &name, const wchar_t *fallback);

// text <-> scheme, exposed so tmselftest can check them without touching the disk
std::wstring themeText(const std::wstring &name, const Theme &theme);
bool         parseThemeText(const std::wstring &text, Theme &theme, std::wstring &name);

// where the schemes live: %EZMV_THEMES% when set (the tests use that), otherwise the
// folder of the settings ini + "\themes"
std::wstring themePresetDir();
bool         saveThemePresetTo(const std::wstring &dir, const std::wstring &name, const Theme &theme,
                               std::wstring *error = nullptr);
bool         loadThemePresetFrom(const std::wstring &dir, const std::wstring &name, Theme &theme,
                                 std::wstring *error = nullptr);
bool         deleteThemePresetIn(const std::wstring &dir, const std::wstring &name,
                                 std::wstring *error = nullptr);
// is there a scheme file by that name? (the settings ini names one, and a name whose
// file is gone must not be taken for a choice the user made)
bool themePresetExists(const std::wstring &dir, const std::wstring &name);
std::vector<std::wstring> listThemePresetsIn(const std::wstring &dir);

// writes <dir>\Default.tmtheme when that file is not there yet, so the scheme this
// build started with can be found (and edited) like any other preset
bool ensureDefaultThemePreset(std::wstring *error = nullptr);

} // namespace tmv
