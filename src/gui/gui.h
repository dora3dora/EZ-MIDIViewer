// The plug-in window: one child HWND painted with Direct2D / DirectWrite.
// The layout is split in four: toolbar, library tree, viewer (piano roll +
// note list) and the arrange area. Draw calls record their geometry in
// `Gui::_elems`, the input code then hit tests that list.
#pragma once

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "port/port.h" // the OS this window stands on: hwnd + D2D, or their cocoa stand-in
#include "port/gfx.h"  // ID2D1RenderTarget / IDWriteTextFormat, or the CoreGraphics answer

#include <clap/ext/gui.h>

#include "core/midi.h"
#include "core/model.h"
#include "core/state.h" // the grid the roll's note editor snaps to (kRollSnapCount)
#include "core/sound.h" // the built-in synth patch the SYNTH pop-up edits
#include "core/theme.h" // the colours the window is painted with
#include "core/naming.h" // the tool's own name and version, on the top line

namespace tmv {

class Plugin;

enum ElemKind : int {
   EL_NONE = 0,
   EL_TREE_ROW,
   EL_TREE_TOGGLE,
   EL_FILTER,
   EL_FILTER_CLEAR,      // the cross inside the filter box: takes the typed word away
   EL_TREE_SCROLL,
   EL_VIEW_SCROLL,
   EL_VIEW_BODY,
   EL_ARR_RULER,
   EL_ARR_BODY,
   EL_ARR_CLIP,
   EL_ARR_EDGE,
   EL_ARR_DELETE,
   EL_ARR_REMOVE,   // the "x remove" button in the arrange header
   EL_ARR_SELALL,   // the "all" button in the arrange header
   EL_ARR_MUTE,     // the "mute" button in the arrange header
   EL_ARR_SCROLL,   // the vertical lane scroll bar of the arrange body
   EL_BTN_PLAY,
   EL_BTN_STOP,
   EL_BTN_SNAP,
   EL_BTN_LOOP,
   EL_BTN_OUT,
   EL_BTN_DRAG,            // the merged file leaves the window by a drag to a DAW track
   EL_BTN_BROWSE,
   EL_BTN_RESCAN,
   EL_BTN_COLOR,
   EL_BTN_AUDIO,         // the built-in synth switch: audio-out on / off
   EL_BTN_TEMPO_DOWN,    // preview tempo: - / the read-out / + / back to auto
   EL_TEMPO_VALUE,
   EL_BTN_TEMPO_UP,
   EL_BTN_TEMPO_AUTO,
   EL_BTN_EXPORT_PATH,   // the last exported file: a click reveals it
   EL_BTN_EXPORT_FOLDER, // pick the folder EXPORT / DRAG write into
   EL_BTN_COPY,          // the merged file -> clipboard (a drag the host refuses)
   EL_BTN_HOST,          // host transport follow: the arrangement plays with the DAW
   EL_MAP_TAB,           // the LIBRARY / NOTE MAP tabs of the left pane
   EL_MAP_ADD,           // add a mapping rule
   EL_MAP_CLEAR,         // remove every rule
   EL_MAP_ROW,           // one rule: a click switches it on / off
   EL_MAP_SRC_DOWN,      // - / + the source key of a rule
   EL_MAP_SRC_UP,
   EL_MAP_DST_DOWN,      // - / + the target key of a rule
   EL_MAP_DST_UP,
   EL_MAP_DEL,           // remove that rule
   EL_MAP_SRC_TEXT,      // the "from" key of a rule: click to type it in
   EL_MAP_DST_TEXT,      // the "to" key of a rule: click to type it in
   EL_MAP_NAME_FIELD,    // the preset name: click to type it in
   EL_MAP_SAVE,          // write the table to <name>.tmmap
   EL_MAP_PRESET,        // one preset row: click to pull it into the table
   EL_MAP_PRESET_DEL,    // remove that preset file
   EL_MAP_SWITCH,        // the on / off box at the head of a rule row
   EL_BTN_SETTINGS,      // the pop-up with the folder settings
   EL_SET_CLOSE,         // the settings pop-up: close it
   EL_SET_ROOT_FIELD,    // the MIDI library folder, as text
   EL_SET_ROOT_BROWSE,   // pick it with a folder dialog
   EL_SET_ROOT_CLEAR,    // back to automatic detection
   EL_SET_RESCAN,        // walk the folder again
   EL_SET_EXPORT_FIELD,  // the export folder, as text
   EL_SET_EXPORT_BROWSE, // pick it with a folder dialog
   EL_SET_EXPORT_CLEAR,  // back to the temp folder
   EL_SET_USER_FIELD,    // the user's own MIDI folder ("USER MIDI" in the LIBRARY pane)
   EL_SET_USER_BROWSE,   // pick it with a folder dialog
   EL_SET_PRESET_FOLDER, // show the note map preset folder in Explorer
   EL_SET_EXPORT_REVEAL, // show the export folder in Explorer
   EL_SET_PANEL,         // the body of the pop-up: a click here does nothing
   EL_SET_X,             // the close button inside the panel (above the body)
   EL_LIB_MENU_BACK,     // the library's own pop-up menu: outside it closes the menu
   EL_LIB_MENU_ITEM,     // one command of that menu
   EL_SPLIT_X,
   EL_SPLIT_Y,
   EL_WIN_GRIP,
   // New in 0.11.0. Kept at the end of the list so the names table below and the
   // ranks in elemRank() stay in the order they always were.
   EL_ARR_CUT,         // the "cut" button of the arrange header
   EL_ARR_EDGE_L,      // the left edge handle of a clip (stretch left, content loops)
   EL_VIEW_NOTE,       // one note of the piano roll
   EL_VIEW_KEYROW,     // the key name at the left of the roll: select + preview
   EL_VIEW_NOTE_DEL,   // "x note" in the viewer header
   EL_VIEW_NOTE_ADD,   // "+ note" in the viewer header
   EL_VIEW_ZOOM_OUT,   // the roll's horizontal zoom - / + / fit
   EL_VIEW_ZOOM_IN,
   EL_VIEW_ZOOM_FIT,
   EL_VIEW_HSCROLL,    // the horizontal bar of a zoomed roll
   EL_VIEW_EDIT,       // "edit" / "done": the roll edits the selected clip
   // Appended for the same reason: the placement buttons left the viewer header for
   // the arrange header, and the roll got buttons of its own for its vertical axis.
   EL_ARR_PLACE,           // "+ place" in the arrange header
   EL_ARR_COPY,            // "+ copy" in the arrange header
   EL_VIEW_KEY_ZOOM_OUT,   // "↕-": the key rows of the roll become shorter
   EL_VIEW_KEY_ZOOM_IN,    // "↕+": the key rows of the roll become taller
   // ---- new in 0.14.0 ------------------------------------------------------
   // The loop range of the ARRANGE view: a band in the ruler that can be dragged
   // (its middle moves the range, its two ends resize it), the on / off button and
   // the button that takes the range from the selection.
   EL_ARR_LOOP_TOGGLE,
   EL_ARR_LOOP_SET,
   EL_ARR_LOOP_CLEAR,
   EL_ARR_LOOP_BAND,
   EL_ARR_LOOP_EDGE_L,
   EL_ARR_LOOP_EDGE_R,
   // The built-in synth: its gain knob in the toolbar and its own pop-up.
   EL_BTN_SYNTH,
   EL_SYN_GAIN,            // the toolbar knob next to AUDIO OUT
   EL_SYN_BACK,            // the dimmed backdrop of the pop-up (a click closes it)
   EL_SYN_X,
   EL_SYN_PANEL,           // the body of the pop-up: a click here does nothing
   EL_SYN_KNOB,            // gain / tune / decay / tone (index = which one)
   EL_SYN_ADD,             // map one more key
   EL_SYN_RESET,           // back to the standard kit
   EL_SYN_ROW,             // one mapped key: a click selects it
   EL_SYN_ROW_DELETE,      // un-map that key
   EL_SYN_NOTE_DOWN,       // - / + the key of that row
   EL_SYN_NOTE_UP,
   EL_SYN_KIND_DOWN,       // - / + the sound of that row
   EL_SYN_KIND_UP,
   EL_SYN_LEVEL_DOWN,      // - / + the level of that row
   EL_SYN_LEVEL_UP,
   EL_SYN_NAME_FIELD,      // the preset name: click to type it in
   EL_SYN_SAVE,            // write the patch to <name>.tmsynth
   EL_SYN_PRESET,          // one preset row: click to pull it in
   EL_SYN_PRESET_DEL,      // remove that preset file
   EL_SYN_PRESET_FOLDER,   // show the preset folder in Explorer
   EL_SYN_SCROLL,          // the mapped key list scrolls
   // The `Clip vel` knob of the VIEWER: it scales the one arrange item the roll shows. It left
   // the screen in 0.16.1, when the knob of the outgoing MIDI moved into the toolbar, and came
   // back in 0.16.3. It is the item's own number, the toolbar's `Global vel` is the window's.
   // (The panning knob that stood beside it from 0.16.3 was taken away again for 0.16.5.)
   EL_VIEW_VEL_KNOB,
   // The colour scheme: the row in the settings pop-up and the editor pop-up.
   EL_SET_THEME_DOWN,      // "◀" / "▶" recall another scheme (and apply it at once)
   EL_SET_THEME_UP,
   EL_SET_THEME_NAME,      // the scheme name: click to type it in
   EL_SET_THEME_SAVE,      // write the colours to <name>.tmtheme
   EL_SET_THEME_EDIT,      // open the colour editor
   EL_COL_BACK,
   EL_COL_X,
   EL_COL_PANEL,
   EL_COL_CHIP,            // one colour slot: a click cycles it to the next colour
   EL_COL_DOWN,            // - / + its lightness
   EL_COL_UP,
   EL_COL_PRESET,          // one preset row: click to pull it in
   EL_COL_PRESET_DEL,
   EL_COL_SAVE,
   EL_COL_NAME_FIELD,
   EL_COL_RESET,
   EL_COL_PRESET_FOLDER,
   // ---- new in 0.14.3 (appended, so the names table and the ranks stay as they were) ----
   EL_MAP_LEARN,   // "learn": the next key played on the input fills that rule
   EL_COL_PICK,    // "any colour...": the system colour picker for one slot
   EL_SYN_SHAPE,   // - / + one parameter of the sound the selected key plays
   // ---- new in 0.14.8 (appended, so the names table and the ranks stay as they were) --
   EL_SYN_CLEAR_MAP,    // "clear map": every mapped key leaves the table at once
   EL_SYN_SCROLL_BAR,   // the scroll bar of the mapped key list (thumb and track)
   EL_SYN_SHAPE_NUMBER, // the number of a shape parameter: drag it up / down
   EL_SYN_LEVEL_NUMBER, // the level number of a mapped key: drag it up / down
   // ---- new in 0.15.0 (appended, so the names table and the ranks stay as they were) --
   EL_BTN_UNDO,      // take the last arrange / note change back
   EL_BTN_REDO,      // put that change in again
   EL_VIEW_SNAP,     // "snap": the grid of the roll switched on / off
   EL_VIEW_SNAP_DIV, // "1/16": which place on the beat that grid has
   EL_TREE_FAV,      // the star of a library pattern: marked as a favourite
   EL_LIB_FAV_FILTER, // the star beside the filter box: only favourites, or everything
   EL_ARR_START,     // "bar 1": the ARRANGE view and its cursor back to the beginning
   // ---- new in 0.15.2 (appended, so the names table and the ranks stay as they were) --
   EL_MAP_SCROLL,        // the scroll bar of the left pane's NOTE MAP column (rules + presets)
   EL_SYN_PRESET_SCROLL, // the scroll bar of the saved kits list
   EL_COL_PRESET_SCROLL, // the scroll bar of the saved colour schemes list
   EL_SYN_DEFAULT,       // the kit's answer for a key with nothing of its own: sound / level
   EL_PANE_HEAD,         // the header word of a pane ("LIBRARY" / "ARRANGE"): what ▶ arms
   // ---- new in 0.15.3 (appended, so the names table and the ranks stay as they were) --
   // The settings pop-up lists the user's own MIDI folders now: several can be set, each one
   // opening as its own "USER MIDI" branch, with a name of its own for that branch.
   EL_SET_USER_ADD,      // "add": the typed path joins the list
   EL_SET_USER_ROW_NAME, // the branch name of that row: a click types one
   EL_SET_USER_ROW_DEL,  // "x": that folder leaves the list
   EL_SET_USER_ROW_SHOW, // show that folder in Explorer
   EL_SET_USER_SCROLL,   // the scroll bar of that list (thumb and track)
   // ---- new in 0.16.0 (appended, so the names table and the ranks stay as they were) --
   // The ARRANGE header carries a transport group of its own now ("<<" "<" ▶ ">" ">>" "loop"),
   // the delete cross left the clips, and the view rides on a horizontal bar of its own.
   EL_ARR_STEP_LEFT,  // "<"  : the ARRANGE cursor one snap step back
   EL_ARR_STEP_RIGHT, // ">"  : the ARRANGE cursor one snap step on
   EL_ARR_PLAY,       // the ▶ of the ARRANGE header: that view plays / stops
   EL_ARR_GOTO_END,   // ">>" : view and cursor to the last place an item sits
   EL_ARR_HSCROLL,    // the horizontal scroll bar of the ARRANGE view
   // ---- new in 0.16.1 (appended, so the names table and the ranks stay as they were) --
   // The `Global vel` knob of the window stands at the top of the window now, at its right hand
   // edge: what this plug-in sends is not a property of one arrange item any more. The `pan`
   // dial that stood beside it (0.16.1 - 0.16.4) is gone.
   EL_MIDI_VEL_KNOB, // the velocity ratio of every note this plug-in sends out (`Global vel`)
   // A preset leaves only after the window asked. The switch of the settings pop-up that
   // decides whether the question is put, and the question itself.
   EL_SET_CONFIRM,   // the "ask first" switch in the settings pop-up
   EL_CONFIRM_BACK,  // outside the question: nothing is removed
   EL_CONFIRM_PANEL, // the body of the question: a click here does nothing
   EL_CONFIRM_OK,    // "OK"     : remove that preset
   EL_CONFIRM_CANCEL, // "Cancel" : keep it
   // ---- new in 0.16.3 (appended, so the names table and the ranks stay as they were) --
   // The VIEWER pane grew a bar ruler of its own, in step with the roll under it: the bars of
   // the pattern it shows, the beat that is sounding, and a press that starts the sound from
   // the place pointed at. The velocity knob of one arrange item (the kind `EL_VIEW_VEL_KNOB`,
   // drawn again after having been retired in 0.16.1) stands below the roll.
   EL_VIEW_RULER

};

// Shared layout metrics: paintTree / paintArrange record the geometry, the
// input code needs the very same numbers to turn a point into a row.
// The toolbar has four rows: transport / mix buttons, the library + tempo
// controls, the read-out line (export path, status, host transport) and the
// host sync / clipboard / note map line.
// The height carries the rows **as they are drawn**, not as their bare button boxes: every
// group wears a band that reaches 4 points above and below its buttons, every separator line
// reaches 4 further still, and the knob of the synth group stands taller than the row it
// belongs to. Spacing the rows by those bands (see kToolRow*Y / kToolRow*H below) is what
// keeps one row from being painted into the next one.
constexpr float kToolbarH = 150.0f;
constexpr float kHeaderH  = 22.0f;
constexpr float kFilterH  = 24.0f;
constexpr float kRowH     = 19.0f;
// The bar ruler of the ARRANGE view: **1.5 times** the height it carried until 0.15.4.
// Both of the things a press does there - putting the insert marker on a bar, and grabbing
// the loop band that lies along its lower edge - were aiming at an 18 point strip, which
// is barely a line of text. 27 points give the band room to be tall enough to catch.
constexpr float kRulerH   = 27.0f;
constexpr float kGAP      = 6.0f;
constexpr float kMinTreeW = 200.0f;
constexpr float kMinArrH  = 130.0f;
constexpr float kMinBodyH = 120.0f;  // the tree + viewer row never shrinks below this
constexpr float kMinViewW = 240.0f;  // the viewer keeps at least this much width
constexpr float kGripSz   = 16.0f;   // the corner window resize grip
constexpr float kSplitW   = 8.0f;    // the grab width of the pane splitters
// The piano roll's key rows: how far they can be squashed and stretched. The range
// is deliberately wide - a whole 128 key kit has to fit in a small pane (half a pixel per
// row shows every key at once as a line) and one key has to be able to fill most of
// the pane (72 px per row) so a note can be placed by hand on a single row.
constexpr float kRollKeyMin = 0.5f;
constexpr float kRollKeyMax = 72.0f;
// How much one gesture changes that height. The wheel (Alt + wheel, `Ctrl`+`Shift` as it has
// always been) moves a key row by one whole pixel, which is as fine as the eye follows and
// still reads as a step. The "↕-" / "↕+" buttons take the shape the beat axis has: they
// multiply the row height, so the far ends of the range are a few presses away instead of a
// hundred clicks. Every height stays a whole number of pixels.
constexpr float kRollKeyStep = 1.0f;
constexpr float kRollKeyStepFast = 4.0f; // with Alt+Shift: four pixels at a time
constexpr double kRollKeyButton = 1.2;   // "↕+" / "↕-": the same factor as the beat buttons
constexpr double kRollKeyButtonFast = 1.5; // with Shift held
// The beat axis of both the roll and the ARRANGE view: one notch / one press multiplies
// by this. It used to be 1.25 and 1.4, which threw whole bars off the screen at a time -
// now it is half the change.
constexpr double kBeatZoomNotch  = 1.125;
constexpr double kBeatZoomButton = 1.2;
constexpr double kBeatZoomButtonFast = 1.5; // with Shift held
// The velocity band of a note in the roll: the strip along its **top** edge (0.15.1: the
// bottom edge used to carry one as well, which read as a resize handle and moved nothing but
// the strength). Grabbing the band and dragging up / down changes how hard that hit was
// struck, not where it stands - the same gesture that resizes a note in a DAW, here reading as
// the force of the hit. A note has to be tall enough for its middle to stay grabbable, so the
// band only exists from kNoteVelMinRow on (the row height the velocity number is drawn into
// anyway), and it reaches kNoteVelBand deep into the note.
constexpr float kNoteVelBand   = 4.0f;
constexpr float kNoteVelMinRow = 12.0f;
// The strip at each end of a note that changes its length: the right end moves the end, the
// left end (new in 0.15.1) keeps the end where it is and moves the start. A note never becomes
// nothing but handles: the two zones together stay under kNoteLenZoneShare of its width, so the
// body in the middle can always still be grabbed and moved.
constexpr float kNoteLenZoneMin   = 4.0f;
constexpr float kNoteLenZoneShare = 0.35f;
// how deep the length handle at one end of a note reaches, from the width it was drawn with:
// a share of the note for a wide one, the whole note for a hair-wide one (a 3 px hit has to
// answer somewhere), and never more than half of it - the middle stays the body.
inline float noteLenZoneW(float w) {
   return std::min(std::max(kNoteLenZoneMin, w * kNoteLenZoneShare), std::max(1.5f, w * 0.5f));
}
// One pixel of that drag is this much velocity, out of the 127 steps MIDI has.
constexpr double kNoteVelPerPx = 1.0;
// A note the plug-in just heard from its host lights its row in the VIEWER roll for this
// long, then fades away again.
constexpr unsigned long long kHeardFlashMs = 500;
constexpr float kMinLaneH   = 16.0f; // arrange lanes never shrink below this
constexpr float kArrBtnH    = 18.0f; // tall enough for one line of the bold font
constexpr float kArrBtnGap  = 6.0f;
// The arrange header, one row at its LEFT end, in three groups:
//   <<   <   ▶   >   >>   loop   snap 1/8  |  + place  + copy  - del  / split  mute  |  select all
// The first group is the view's own transport: the cursor to the beginning ("<<", which used
// to be spelled "bar 1"), one step back and forth along the snap grid ("<" / ">"), the ARRANGE
// view playing and standing still (▶), the cursor to the last place an item sits (">>"), the
// loop range switched on and off ("loop") and - since 0.16.2 - the grid those drags land on
// ("snap"), which stands to the right of "loop" because both of them decide what the ruler and
// the lane area under it do. The second group is what the selection is done with, the third
// selects everything.
// Each button carries its own width: "select all" has to be readable, "- del" not wide.
// The paint code, the hit test and tmharness all take these numbers.
// "+ loop" and "x loop" are gone: "loop" takes the range from the selection when there is
// none, and dragging an end inside one step of the grid clears it again - so the one button
// holds both jobs. "/ cut" is "/ split": it cuts nothing out, it splits one item in two.
constexpr int   ARR_BTN_START  = 0;  // "<<": the view and the cursor back to bar 1
constexpr int   ARR_BTN_LEFT   = 1;  // "<" : the cursor one snap step back
constexpr int   ARR_BTN_PLAY   = 2;  // ▶   : the ARRANGE view plays / stops
constexpr int   ARR_BTN_RIGHT  = 3;  // ">" : the cursor one snap step on
constexpr int   ARR_BTN_END    = 4;  // ">>": the view and the cursor to the last item's end
constexpr int   ARR_BTN_LOOP   = 5;  // the loop range on / off (or taken from the selection)
constexpr int   ARR_BTN_SNAP   = 6;  // the snap grid of this view (right of "loop" since 0.16.2)
constexpr int   ARR_BTN_PLACE  = 7;  // the library file the VIEWER shows, at the marker
constexpr int   ARR_BTN_COPY   = 8;  // a copy of the arrange item the VIEWER shows
constexpr int   ARR_BTN_DEL    = 9;  // delete the selected clips (was "remove")
constexpr int   ARR_BTN_CUT    = 10; // split the selected clip at the insert marker ("/ split")
constexpr int   ARR_BTN_MUTE   = 11; // mute / unmute the selection
constexpr int   ARR_BTN_ALL    = 12; // select / deselect every clip (was "all")
constexpr int   ARR_BTN_COUNT  = 13;
// "snap 1/8" is the longest of the snap spellings; 66 points hold it in the header's font.
// The four arrow buttons are narrow on purpose: what they say is one character wide.
inline constexpr float kArrBtnW[ARR_BTN_COUNT] = {40.0f, 32.0f, 36.0f, 32.0f, 40.0f, 46.0f, 66.0f,
                                                  58.0f, 56.0f, 44.0f, 56.0f, 48.0f, 68.0f};
constexpr float kArrHeadX0 = 82.0f; // the "ARRANGE" label owns the first 82 points
constexpr float kArrGrpX   = 3.0f;  // extra room on each side of a group separator
constexpr float kMapRowH    = 24.0f; // the note map editor: one rule per row
constexpr float kMapPresetRowH = 19.0f; // the preset list under the rules
constexpr float kMapBtnW    = 18.0f; // the - / + buttons of a rule
constexpr float kMapSwitchW = 22.0f; // the on / off box at the head of a rule row
constexpr double kMinWinW   = 1024.0; // smallest usable window, physical pixels: row 1
                                      // of the toolbar needs this much (toolRow1Needed:
                                      // play, loop / host sync, notes / audio out,
                                      // drag / copy, undo / redo, settings)
constexpr double kMinWinH   = 500.0;

// Automation hook: WM_COPYDATA with dwData set to this magic and the body
// L"<file>\t<x>\t<y" asks the window to handle a file drop at a client point.
// See the WM_COPYDATA case in gui_window.cpp; tmharness uses it to cover the
// drag & drop code path without steering the real mouse.
constexpr uintptr_t kEzmvDropHook = 0x455A4452; // 'EZDR'
// The other half: L"<file>\t<x>\t<y" with dwData == kEzmvHandDropHook hands that file
// to the window standing under that client point (physical pixels, may be outside this
// window), the way a hand-carried drag does when the host cannot run OLE's drag loop.
constexpr uintptr_t kEzmvHandDropHook = 0x455A4844; // 'EZHD'

struct Rect {
   float x = 0.0f;
   float y = 0.0f;
   float w = 0.0f;
   float h = 0.0f;

   float right() const { return x + w; }
   float bottom() const { return y + h; }
   bool  contains(float px, float py) const { return px >= x && px < right() && py >= y && py < bottom(); }
   Rect  inset(float dx, float dy) const { return Rect{x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
   Rect  withX(float nx, float nw) const { return Rect{nx, y, nw, h}; }
};

struct Elem {
   ElemKind kind = EL_NONE;
   Rect     r;
   int      index = -1;   // tree row index, colour index ...
   uint64_t id    = 0;    // clip id
   double   value = 0.0;  // beat position when relevant
};

// The geometry of that row, shared by the painter, the hit test and tmharness so a
// hit area cannot drift apart from what is on screen. The buttons sit left to right in the
// order above; a group begins with a wider gap and a 1 px separator in it.
// Which indices begin a group: the clip commands and "select all". The snap grid does not
// any more - it belongs to the transport group now, standing right of "loop" (0.16.2).
inline bool arrangeGroupStart(int index) {
   return index == ARR_BTN_PLACE || index == ARR_BTN_ALL;
}
inline float arrangeBtnX(const Rect &pane, int index) {
   float x = pane.x + kArrHeadX0;
   for (int i = 0; i < index && i < ARR_BTN_COUNT; ++i) {
      x += kArrBtnW[i] + kArrBtnGap;
      if (arrangeGroupStart(i + 1))
         x += kArrGrpX * 2.0f; // the separator's room between the two groups
   }
   return x;
}
// The 1 px line that stands in the gap of a group: it belongs to the button that opens it.
inline float arrangeSepX(const Rect &pane, int index) {
   return arrangeBtnX(pane, index) - kArrGrpX - kArrBtnGap * 0.5f;
}
inline Rect arrangeButtonRect(const Rect &pane, int index) {
   if (index < 0 || index >= ARR_BTN_COUNT)
      return Rect{};
   return Rect{arrangeBtnX(pane, index), pane.y + (kHeaderH - kArrBtnH) * 0.5f, kArrBtnW[index], kArrBtnH};
}
// "+ place" / "+ copy" are just two of the row; the names stay because the
// placement commands are what the harness and the drag code reach for most
inline Rect arrangePlaceRect(const Rect &pane) { return arrangeButtonRect(pane, ARR_BTN_PLACE); }
inline Rect arrangeCopyRect(const Rect &pane) { return arrangeButtonRect(pane, ARR_BTN_COPY); }
// where a group of the row ends, and where the whole drawn row ends: the read-out of the
// header has to start behind it
inline float arrangeButtonsEnd(const Rect &pane, int last) {
   if (last < 0 || last >= ARR_BTN_COUNT)
      return pane.x + kArrHeadX0;
   return arrangeBtnX(pane, last) + kArrBtnW[last];
}
// the header text of the arrange pane starts behind the whole row
inline float arrangeHeadTextX(const Rect &pane) { return arrangeButtonsEnd(pane, ARR_BTN_ALL) + 14.0f; }
// Does the pane have room for these? A narrow arrange pane gives up the buttons at the right
// hand end first - "select all", then the clip commands, then the snap grid - because the
// transport of the view itself is what a drum seat presses with the window that small. The
// loop range can still be dragged in the ruler when its button had to go. The snap grid stands
// inside the transport group now (0.16.2), so a pane with no room for it has no room for the
// groups behind it either: they are placed by index and cannot slide left.
inline bool arrangeNavFits(const Rect &pane) {
   return arrangeButtonsEnd(pane, ARR_BTN_LOOP) + 12.0f <= pane.right();
}
inline bool arrangeSnapFits(const Rect &pane) {
   return arrangeNavFits(pane) && arrangeButtonsEnd(pane, ARR_BTN_SNAP) + 12.0f <= pane.right();
}
inline bool arrangeCommandsFit(const Rect &pane) {
   return arrangeSnapFits(pane) && arrangeButtonsEnd(pane, ARR_BTN_ALL) + 12.0f <= pane.right();
}

// ---- the header word of a pane, and what it says about playback -------------
// "LIBRARY" and "ARRANGE" are not decoration (0.15.2): the word lit in the scheme's
// `play subject` colour is the content the play button arms - or is playing right now - and
// clicking either word hands the button to that pane. The painter, the hit test and tmharness
// all read these boxes, and they stay inside the room the word owns at the pane's left end.
constexpr float kHeadWordW = 74.0f;
inline Rect     paneHeadRect(const Rect &pane) {
   return Rect{pane.x + 4.0f, pane.y + 3.0f, kHeadWordW, kHeaderH - 5};
}
// which pane a header word belongs to (the index of an EL_PANE_HEAD element)
constexpr int kHeadLibrary = 0;
constexpr int kHeadArrange = 1;

// The viewer header, laid out from its right end to the left: the roll's groups
// ("fit" | "up/down -" "up/down +" for the key rows | "-" "+" for the beats) and the
// note editing group ("+ note" / "x note" / "edit").
// The painter, the hit test and tmharness all read these helpers.
constexpr float kViewZoomW    = 28.0f; // the "-" and "+" of the roll (the beats)
constexpr float kViewKeyZoomW = 34.0f; // the "↕-" / "↕+" of the roll (the key rows)
constexpr float kViewFitW     = 40.0f; // "fit"
constexpr float kViewNoteW    = 56.0f; // "+ note" / "x note"
constexpr float kViewEditW    = 54.0f; // "edit" / "done"
constexpr float kViewBtnGap   = 6.0f;  // inside a group
constexpr float kViewGrpGap   = 12.0f; // between the groups

inline Rect viewerFitRect(const Rect &pane) {
   return Rect{pane.right() - kViewFitW - 4.0f, pane.y + (kHeaderH - kArrBtnH) * 0.5f, kViewFitW, kArrBtnH};
}
inline Rect viewerKeyZoomOutRect(const Rect &pane) {
   const Rect f = viewerFitRect(pane);
   return Rect{f.x - kViewBtnGap - kViewKeyZoomW, f.y, kViewKeyZoomW, f.h};
}
inline Rect viewerKeyZoomInRect(const Rect &pane) {
   const Rect k = viewerKeyZoomOutRect(pane);
   return Rect{k.x - kViewBtnGap - kViewKeyZoomW, k.y, kViewKeyZoomW, k.h};
}
inline Rect viewerZoomInRect(const Rect &pane) {
   const Rect k = viewerKeyZoomInRect(pane);
   return Rect{k.x - kViewGrpGap - kViewZoomW, k.y, kViewZoomW, k.h};
}
inline Rect viewerZoomOutRect(const Rect &pane) {
   const Rect z = viewerZoomInRect(pane);
   return Rect{z.x - kViewBtnGap - kViewZoomW, z.y, kViewZoomW, z.h};
}
inline Rect viewerNoteDelRect(const Rect &pane) {
   const Rect z = viewerZoomOutRect(pane);
   return Rect{z.x - kViewGrpGap - kViewNoteW, z.y, kViewNoteW, z.h};
}
inline Rect viewerNoteAddRect(const Rect &pane) {
   const Rect d = viewerNoteDelRect(pane);
   return Rect{d.x - kViewBtnGap - kViewNoteW, d.y, kViewNoteW, d.h};
}
inline Rect viewerEditRect(const Rect &pane) {
   const Rect a = viewerNoteAddRect(pane);
   return Rect{a.x - kViewGrpGap - kViewEditW, a.y, kViewEditW, a.h};
}
// ---- the grid of the roll's note editor (0.15.0) -------------------------
// Two buttons of their own, one group further left: "snap" switches the grid the notes land
// on off and on, and the button next to it names that grid and cycles through the places on
// the beat ("bar", "1/2" ... "1/64"). The pair is left out when the pane is too narrow for
// it - the same rule as the loop group of the ARRANGE header: what does not fit is not hit
// tested either.
constexpr float kViewSnapW   = 52.0f; // "snap"
constexpr float kViewSnapDivW = 46.0f; // "1/16"
inline Rect viewerSnapDivRect(const Rect &pane) {
   const Rect e = viewerEditRect(pane);
   return Rect{e.x - kViewBtnGap - kViewSnapDivW, e.y, kViewSnapDivW, e.h};
}
inline Rect viewerSnapRect(const Rect &pane) {
   const Rect d = viewerSnapDivRect(pane);
   return Rect{d.x - kViewGrpGap - kViewSnapW, d.y, kViewSnapW, d.h};
}
// is there room for the pair? The "VIEWER" caption owns the first 84 points of the header
inline bool viewerSnapFits(const Rect &pane) { return viewerSnapRect(pane).x >= pane.x + 88.0f; }
// the left edge of the viewer header buttons (the file name has to stop there)
inline float viewerBtnLeft(const Rect &pane) {
   const float edit = viewerEditRect(pane).x;
   return viewerSnapFits(pane) ? std::min(edit, viewerSnapRect(pane).x) : edit;
}

// ---- the bar ruler of the VIEWER (0.16.3, moved 0.16.4) --------------------
// The ARRANGE view has carried one since the beginning; the VIEWER only showed its bars in
// the grid lines of the roll, and there was nowhere to see which bar is sounding or to point
// at the place one wants to hear. The strip stands **directly above the roll**, under the
// lines that spell out what the file holds, because it belongs to the same material: it is
// drawn in step with the roll under it - the same beats per pixel, the same first beat - so a
// bar line of the ruler stands over the same bar line of the roll. A press there puts the
// cursor on that beat (the roll's grid catches it, as it catches a dragged note) and plays the
// pattern from there.
constexpr float kViewRulerH = 20.0f;
// the block of words between the pane's header and the strip: the file's own lines, plus one
// more line while a note map is in use. Both the painter and the hit test of the strip work
// from these, and so does tmharness - the strip is only where it is once this is known.
constexpr float kViewInfoH    = 65.0f;
constexpr float kViewInfoMapH = 15.0f;
inline float    viewerInfoH(bool has_map) { return kViewInfoH + (has_map ? kViewInfoMapH : 0.0f); }
inline Rect     viewerRulerRect(const Rect &pane, float info_h = kViewInfoH) {
   return Rect{pane.x, pane.y + kHeaderH + info_h, pane.w, kViewRulerH};
}
// the strip's room for a read-out: the roll's own key-name gutter, so the numbers of the
// bars and the beat read-out cannot stand on each other
constexpr float kViewRulerTextW = 42.0f;

// ---- the knob of the one arrange item the VIEWER shows (0.16.3) ------------
// Below the roll, at its right hand end: `Clip vel` is the strength of that item's hits, as a ratio
// (x100% = as the file writes it). It answers to the shown item alone - two items made of one
// file can be turned differently - which is what sets it apart from the knob of the outgoing
// MIDI at the top of the window. It is disabled while the roll shows a library file, which no
// item is. (A panning knob stood to its left from 0.16.3 until 0.16.5; it is gone.)
constexpr float kViewItemKnobW    = 22.0f;  // as tall as the row it stands in
constexpr float kViewItemKnobTextW = 88.0f; // "Clip vel x105%"
constexpr float kViewItemKnobGap   = 4.0f;  // a read-out to its own knob
constexpr float kViewItemKnobRowH  = 26.0f; // the strip at the bottom of the pane
inline Rect viewerVelKnobRect(const Rect &pane) {
   return Rect{pane.right() - 6.0f - kViewItemKnobW, pane.bottom() - kViewItemKnobRowH,
               kViewItemKnobW, kViewItemKnobW};
}
inline Rect viewerVelTextRect(const Rect &pane) {
   const Rect k = viewerVelKnobRect(pane);
   return Rect{k.x - kViewItemKnobGap - kViewItemKnobTextW, k.y + 4.0f, kViewItemKnobTextW, 15.0f};
}
// where the hint line of the pane has to stop: the knob owns the right hand end
inline float viewerKnobsLeft(const Rect &pane) { return viewerVelTextRect(pane).x - 12.0f; }
// Is there room for the knob? A VIEWER pane that thin loses it - and a knob that is
// not drawn is not hit tested either.
inline bool viewerKnobsFit(const Rect &pane) {
   return viewerVelTextRect(pane).x >= pane.x + 24.0f;
}

// The ratio of one arrange item and the range its knob reaches, centred on 1.00 = untouched:
// the strength the file writes. The velocity of an item reaches to x400% (the project state
// carries up to x800 of an older build, the knob only dials this far).
constexpr double kItemVelLo = 0.0; // x0%
constexpr double kItemVelHi = 4.0; // x400%

// ---- the knob of the outgoing MIDI ----------------------------------------
// Its geometry lives with the rest of the toolbar (just past `libraryReadoutRect`, the
// read-out it cuts short), because it belongs to the top of the window: the row
// that already carries the built-in sound source's output gain.

// ---- the loop range of the ARRANGE view -----------------------------------
// The range is part of the ruler: a band along its lower edge that can be dragged
// by its middle (moves the whole range) and by its two ends (resize it). The ends
// are carried down through the arrange body as guides, so the range can be read
// against the clips. `loop_active` decides whether playback stops at the right end
// and jumps back to the left one.
// The room a press answers in is **the room that is painted** and no more (0.16.2). It used
// to reach 22 points up from the bottom of the ruler while the band itself is 11 points tall,
// so the upper half of the ruler belonged to the band: pressing there to put the cursor on a
// bar selected nothing but the loop instead, and a bar inside the range could not be reached
// at all. The band's grab box is its own rectangle now; the two ends keep the small handle
// that is drawn over the band's top edge.
constexpr float kLoopBandH  = 11.0f; // the band drawn in the ruler (taller with the ruler, 0.16.0)
constexpr float kLoopEdgeW  = 9.0f;  // the two ends: a drag resizes the range
constexpr float kLoopEdgeUp = 3.0f;  // how far a drawn end handle stands above the band
inline float loopBandY(const Rect &ruler) { return ruler.bottom() - kLoopBandH; }
inline Rect  loopBandRect(const Rect &ruler, float x0, float x1) {
   const float lo = std::min(x0, x1), hi = std::max(x0, x1);
   return Rect{lo, loopBandY(ruler), hi - lo, kLoopBandH};
}
inline Rect loopEdgeRect(const Rect &ruler, float x) {
   return Rect{x - kLoopEdgeW * 0.5f, loopBandY(ruler) - kLoopEdgeUp, kLoopEdgeW,
               kLoopBandH + kLoopEdgeUp};
}
// ---- the mark the ruler wears at a beat ------------------------------------
// The ARRANGE cursor puts a ▼ in the ruler and a line down the lane area. It used to be a
// 10 x 23 point box whose triangle came out a speck (0.16.2: a wider box and a larger drawn
// triangle), and it is painted in the scheme's `cursor` colour so it can be told from the
// play head at a glance.
constexpr float kRulerMarkW   = 16.0f;
constexpr float kRulerMarkTip = 0.48f; // how big the drawn triangle is of its box
inline Rect rulerMarkRect(float x, const Rect &ruler) {
   return Rect{x - kRulerMarkW * 0.5f, ruler.y + 1.0f, kRulerMarkW, ruler.h - 2.0f};
}
// ---- the ARRANGE view's own room, in one place -----------------------------
// The lane area, the horizontal bar the view rides on, and the hint line under them. The
// painter, the hit test and tmharness all take these boxes, so a clip can never be painted
// under the bar and the harness can never aim at a place the plug-in does not use.
// Until 0.15.4 the arrange body simply ran to the hint line, and a view that was zoomed in
// had no bar saying how far its material reaches sideways.
constexpr float kArrHintH = 20.0f; // the hint line at the bottom of the pane
constexpr float kArrHBarH = 12.0f; // the horizontal scroll bar strip
inline Rect     arrangeBodyRect(const Rect &pane) {
   const float top = pane.y + kHeaderH + kRulerH;
   return Rect{pane.x, top, pane.w, std::max(28.0f, pane.bottom() - top - kArrHintH - kArrHBarH)};
}
inline Rect arrangeHBarTrackRect(const Rect &pane) {
   const Rect b = arrangeBodyRect(pane);
   return Rect{b.x + 1.0f, b.bottom() + 2.0f, std::max(10.0f, b.w - 2.0f), kArrHBarH - 4.0f};
}
inline Rect arrangeHintRect(const Rect &pane) {
   return Rect{pane.x + 6.0f, pane.bottom() - kArrHintH + 3.0f, std::max(40.0f, pane.w - 12.0f - kGripSz),
               kArrHintH - 5};
}

// A click & drag that sets a value answers the `Shift` key: the change takes a quarter of
// its usual size, so the value can be landed on instead of jumped over. Every drag of that
// kind uses this - the knobs, the numbers of the SYNTH pop-up, the tempo scrub, the velocity
// band of a note, the pane splitters, the window grip and the scroll bars. (The drags inside
// the ARRANGE view and the piano roll keep their own meaning for `Shift`: there it turns the
// snap grid off, which is the fine adjustment of a place rather than of a value.)
constexpr double kFineDragScale = 0.25;
inline double    fineDrag(bool shift) { return shift ? kFineDragScale : 1.0; }



// The key rows of the roll, in one place: the painter, the hit test and the anchor of
// a row zoom all read the same numbers, so they cannot drift apart. The row of the
// highest key `hi` begins at `top` and every key below it comes one `row_h` further
// down, the whole stack carried up by `scroll` pixels.
inline double rollRowY(int key, double top, double scroll, double row_h, int hi) {
   return top - scroll + double(hi - key) * row_h;
}
// The (fractional) row a pixel stands on: row 0 is the row of key `hi`.
inline double rollRowAtY(double py, double top, double scroll, double row_h) {
   return (py - top + scroll) / row_h;
}
// The key that owns the row under that pixel. The row is found by **flooring**: a row
// begins at its own top edge, so the boundary between two keys is the line they share.
// Rounding instead (`floor(row + 0.5)`) moves every boundary half a row up, which is
// what made a click in the middle of a key's row hear the key underneath it - and
// dragged a note one semitone too far the same moment the pointer crossed that middle.
inline int rollKeyAtY(double py, double top, double scroll, double row_h, int lo, int hi) {
   if (!(row_h > 0.0))
      return -1;
   const int key = hi - int(std::floor(rollRowAtY(py, top, scroll, row_h)));
   return (key < lo || key > hi) ? -1 : key;
}
// ...and the same without the floor: the fractional key standing at a pixel, which is
// what a zoom keeps in place so the view does not jump when the rows change height.
inline double rollKeyFractionAtY(double py, double top, double scroll, double row_h, int hi) {
   return double(hi) - rollRowAtY(py, top, scroll, row_h);
}

// The piano roll's geometry as the painter computed it. The input code reads it
// back to turn a point into (beat, key) and to hit the notes themselves, so both
// sides agree on where every note sits without recomputing it twice.
struct RollGeo {
   bool   ok  = false;
   Rect   body;             // the clipped roll area
   float  left = 0.0f;      // x of beat (scroll_beats)
   float  right = 0.0f;     // x of the last visible beat
   float  top  = 0.0f;      // y of the row of key `hi`
   float  ppb  = 0.0f;      // pixels per beat
   float  row_h = 0.0f;     // pixels per key row
   int    lo = 0, hi = 127; // the visible key range
   double div = 9600.0;     // ticks per beat of the shown file
   double beats = 0.0;      // the musical length of the shown file
   double scroll_beats = 0.0; // the first beat drawn at `left`
   double scroll_px    = 0.0; // the vertical (key) scroll
   double window_from  = 0.0; // the clip window being edited (beats in the file)
   double window_len   = 0.0; // 0 = the whole file
   bool   editing      = false;

   // the row of one key, the key that owns a pixel, and the fractional key at it -
   // all through the free helpers above, so painter and input code agree
   double rowY(int key) const { return rollRowY(key, double(top), scroll_px, double(row_h), hi); }
   int    keyAt(double py) const { return rollKeyAtY(py, double(top), scroll_px, double(row_h), lo, hi); }
   double keyFractionAt(double py) const {
      return rollKeyFractionAtY(py, double(top), scroll_px, double(row_h), hi);
   }
};

// ---- toolbar rows ---------------------------------------------------------
// Every toolbar widget has a fixed rectangle here. The painter, the hit tests and
// tmharness all take the same numbers, so a click cannot drift away from the pixel
// it was aimed at.
constexpr float kToolPad   = 8.0f;
// The toolbar carries the name of the tool on its own top line (0.14.9), which is why
// every row below sits 18 points lower than before: inside a DAW nothing but this window
// says which tool is open, and a plug-in whose own name is nowhere to be read is hard to
// tell apart in a long FX list.
constexpr float kToolTitleY = 4.0f;   // the name at the left, the version at the right
constexpr float kToolTitleH = 18.0f;
// The rows are spaced by what they **occupy**: the band a group wears (+4 above and below the
// buttons), the separator lines (4 further) and - on row 2 - the synth knob, which stands
// taller than the buttons it belongs to. Between one row's lowest pixel and the next row's
// highest there is always room left, so nothing of one row is drawn over another.
constexpr float kToolRow1Y = 29.0f;  // transport / mix / file buttons
constexpr float kToolRow1H = 27.0f;  // band 25..60, separators 25..60
constexpr float kToolRow2Y = 68.0f; // tempo, colours, library buttons
constexpr float kToolRow2H = 24.0f; // band 62..94 (the knob reaches 66..94), separators 62..94
constexpr float kToolRow3Y = 104.0f; // read-out: export path, status, transport
constexpr float kToolRow3H = 17.0f;

constexpr float kTempoStepW   = 26.0f;
constexpr float kTempoValW    = 84.0f;
constexpr float kTempoAutoW   = 54.0f;
constexpr float kSwatchW      = 17.0f;
constexpr float kSwatchGap    = 3.0f;
constexpr float kBrowseW      = 72.0f;
constexpr float kRescanW      = 66.0f;
constexpr float kOutFolderW   = 88.0f;
constexpr float kExportPathW  = 42.0f; // the read-out takes 42 % of the bar width
constexpr float kToolRow4Y   = 126.0f; // the guidance line (the buttons moved up)
constexpr float kToolRow4H   = 18.0f;
constexpr float kSettingsBtnW = 82.0f; // the SETTINGS button of the toolbar
constexpr float kSynthBtnW    = 60.0f; // the SYNTH button (the built-in sound source)
constexpr float kSynthKnobW   = 24.0f; // its output gain knob

// Row 1 is read as several groups, and a clear separator stands between them:
//   ▶  |  LOOP  HOST SYNC  |  NOTES OUT  AUDIO OUT  |  DRAG  COPY  |  UNDO REDO  |  SETTINGS
// (transport) (how the arrangement behaves) (what is sent where) (the merged file) (the plug-in)
// (the "SNAP BAR" button left this row for the ARRANGE header in 0.15.2, where the drags it
// steers actually happen; the EXPORT button of the merged file left the row entirely in 0.16.3
// - DRAG and COPY hand the very same file over, and its folder is picked in SETTINGS)
// The separators are part of the layout: the painter draws them and tmharness can
// check that a group really sits next to its own separator. They are deliberately
// wider than the gap inside a group (6 points), so the eye can see where one group
// stops and the next begins: the group bands behind them (see paintToolbar) plus the
// separator line make the grouping read at a glance.
constexpr float kToolIntraGap = 6.0f;  // a button to its neighbour in the same group
constexpr float kToolSepGap   = 14.0f; // button edge -> separator -> next button edge

// The transport of this window is one button: "play" starts the preview and takes it back
// when it is already running, and `Esc` / `s` stop it. The separate stop square did the same
// thing one click further away, so it is gone (0.15.0) and what room it had went to the play
// button - the one control of this row that is pressed with a drum stick in mind.
inline Rect playBtnRect(const Rect &bar) {
   return Rect{bar.x + kToolPad, bar.y + kToolRow1Y, 68.0f, kToolRow1H};
}
// where the separator after a group sits (1 px wide, drawn by the painter). It reaches 4
// points above and below the buttons it belongs to - exactly as far as that group's band - so
// it never crosses into the row above or below.
inline float toolSepAfter(const Rect &r) { return r.right() + kToolSepGap; }
inline Rect toolSepRect(const Rect &r) {
   return Rect{toolSepAfter(r), r.y - 4.0f, 1.0f, r.h + 8.0f};
}
// the band behind one group: a slightly lighter strip than the toolbar, so the
// grouping of the buttons can be seen without reading the labels
inline Rect toolGroupRect(const Rect &first, const Rect &last) {
   return Rect{first.x - 5.0f, first.y - 4.0f, last.right() - first.x + 10.0f, last.h + 8.0f};
}
// The "SNAP BAR" button is not on this row any more (0.15.2): it belongs to the ARRANGE view
// whose drags it steers, and it sits at the head of that header now - so the behaviour group
// of row 1 starts with LOOP.
inline Rect loopBtnRect(const Rect &bar) {
   const Rect p = playBtnRect(bar);
   return Rect{toolSepAfter(p) + kToolSepGap, p.y, 54.0f, p.h};
}
// the third button of the behaviour group: the arrangement follows the DAW or not
inline Rect hostSyncBtnRect(const Rect &bar) {
   const Rect p = loopBtnRect(bar);
   return Rect{p.right() + kToolIntraGap, p.y, 88.0f, p.h};
}
inline Rect notesOutBtnRect(const Rect &bar) {
   const Rect p = hostSyncBtnRect(bar);
   return Rect{toolSepAfter(p) + kToolSepGap, p.y, 80.0f, p.h};
}
inline Rect audioOutBtnRect(const Rect &bar) {
   const Rect p = notesOutBtnRect(bar);
   return Rect{p.right() + kToolIntraGap, p.y, 82.0f, p.h};
}
// the two ways of handing the merged file to the DAW, side by side
inline Rect dragBtnRect(const Rect &bar) {
   const Rect p = audioOutBtnRect(bar);
   return Rect{toolSepAfter(p) + kToolSepGap, p.y, 58.0f, p.h};
}
inline Rect copyBtnRect(const Rect &bar) {
   const Rect p = dragBtnRect(bar);
   return Rect{p.right() + kToolIntraGap, p.y, 58.0f, p.h};
}
// The `EXPORT` button is gone (0.16.3): the merged file leaves this window by DRAG or by COPY,
// and the folder it is written into is picked in SETTINGS. The element kind and its name stay
// so the logs of older builds still line up with the table in `gui_input.cpp`; nothing
// registers a rectangle for it any more.
// The undo / redo pair of the ARRANGE and VIEWER edits: a group of its own, right before
// SETTINGS, because the two belong to what the user changed in the panes below - not to the
// plug-in itself. Both are sunk into the background while there is nothing to take back, so
// the row says what the stacks hold without a word being read.
constexpr float kUndoBtnW = 50.0f;
inline Rect undoBtnRect(const Rect &bar) {
   const Rect p = copyBtnRect(bar);
   return Rect{toolSepAfter(p) + kToolSepGap, p.y, kUndoBtnW, p.h};
}
inline Rect redoBtnRect(const Rect &bar) {
   const Rect u = undoBtnRect(bar);
   return Rect{u.right() + kToolIntraGap, u.y, kUndoBtnW, u.h};
}
// SETTINGS used to sit on the last row of the toolbar; it belongs with the buttons
// that are always needed, so it closes row 1 behind its own separator.
inline Rect settingsBtnRect(const Rect &bar) {
   const Rect p = redoBtnRect(bar);
   return Rect{toolSepAfter(p) + kToolSepGap, p.y, kSettingsBtnW, p.h};
}
// the right end of row 1 (used for the read-outs on the rows below)
inline float toolRow1End(const Rect &bar) { return settingsBtnRect(bar).right(); }

// ---- the title line -------------------------------------------------------
// The name of the tool, at the very top left of the window, with its version at the
// right end of the same line. Read-out only: no element is registered for either, so a
// click there does nothing at all.
inline Rect toolTitleRect(const Rect &bar) {
   return Rect{bar.x + kToolPad, bar.y + kToolTitleY, 320.0f, kToolTitleH};
}
// the right hand half of the same line, where the version and the library go
inline Rect toolVersionRect(const Rect &bar) {
   const Rect t = toolTitleRect(bar);
   return Rect{bar.right() - kToolPad - 360.0f, t.y, 360.0f, t.h};
}
// the hairline under the title line
inline Rect toolTitleRuleRect(const Rect &bar) {
   const Rect t = toolTitleRect(bar);
   return Rect{bar.x + kToolPad, t.bottom() + 1.0f, bar.w - 2.0f * kToolPad, 1.0f};
}

// how much width row 1 needs when every button is drawn: that is what the smallest
// window is measured against (see kMinWinW)
inline float toolRow1Needed() {
   const Rect zero{0.0f, 0.0f, 0.0f, 0.0f};
   return settingsBtnRect(zero).right() + kToolPad;
}

inline Rect tempoDownRect(const Rect &bar) {
   return Rect{bar.x + kToolPad, bar.y + kToolRow2Y, kTempoStepW, kToolRow2H};
}
inline Rect tempoValueRect(const Rect &bar) {
   const Rect d = tempoDownRect(bar);
   return Rect{d.right() + 5.0f, d.y, kTempoValW, d.h};
}
inline Rect tempoUpRect(const Rect &bar) {
   const Rect v = tempoValueRect(bar);
   return Rect{v.right() + 5.0f, v.y, kTempoStepW, v.h};
}
inline Rect tempoAutoRect(const Rect &bar) {
   const Rect u = tempoUpRect(bar);
   return Rect{u.right() + 8.0f, u.y, kTempoAutoW, u.h};
}
inline float paletteStartX(const Rect &bar) { return tempoAutoRect(bar).right() + 14.0f; }
inline Rect colorSwatchRect(const Rect &bar, int index) {
   return Rect{paletteStartX(bar) + float(index) * (kSwatchW + kSwatchGap), bar.y + kToolRow2Y + 3.0f, kSwatchW,
               kToolRow2H - 6.0f};
}
// the separator between the clip colours and the built-in synth group of row 2: it stands
// exactly as tall as that group's band (the knob is the tallest element of this row), so it
// stops short of the read-out line below. The painter and tmharness read it from here.
inline Rect toolRow2SepRect(const Rect &bar) {
   return Rect{toolSepAfter(colorSwatchRect(bar, paletteCount() - 1)), bar.y + kToolRow2Y - 6.0f, 1.0f,
               kToolRow2H + 8.0f};
}
// BROWSE / RESCAN / OUT FOLDER are not in the toolbar any more: they live in the
// settings pop-up (see below). Row 2 keeps the tempo group and the colours, and it
// carries the built-in synth: its output gain knob and the button that opens the
// pop-up where the sound and the mapped keys are set.
inline float synthGroupX(const Rect &bar) {
   return paletteStartX(bar) + float(paletteCount()) * (kSwatchW + kSwatchGap) + kToolSepGap * 2.0f;
}
inline Rect synthGainRect(const Rect &bar) { // the knob itself (drag it up / down)
   // two points above and four below the row's buttons: the knob is the tallest thing on this
   // row, and its band (see paintToolbar) is drawn around this box - the row underneath starts
   // below that band, so the read-out line never runs under the knob
   return Rect{synthGroupX(bar), bar.y + kToolRow2Y - 2.0f, kSynthKnobW, kToolRow2H + 4.0f};
}
inline float synthGainTextX(const Rect &bar) { return synthGainRect(bar).right() + 5.0f; }
inline float synthGroupTextW(const Rect & /*bar*/) { return 40.0f; } // the read-out beside the knob
inline Rect synthBtnRect(const Rect &bar) {
   const float x = synthGainTextX(bar) + synthGroupTextW(bar) + 8.0f;
   return Rect{x, bar.y + kToolRow2Y, kSynthBtnW, kToolRow2H};
}
// ---- the knob of the outgoing MIDI (0.16.1) ------------------------------
// Right aligned at the end of toolbar row 2, the row that already carries the built-in
// sound source's output gain, with its read-out to its own left. What this plug-in sends is
// one thing for the whole window, which is why it sits at the top rather than beside one pane
// - and why the velocity knob left the VIEWER's corner. (A `pan` dial stood to its left from
// 0.16.1 until 0.16.5; it is gone.)
constexpr float kOutKnobW     = 24.0f; // as tall as the synth's gain knob
constexpr float kOutKnobTextW = 104.0f; // "Global vel x100%"
constexpr float kOutKnobGap   = 4.0f;  // a read-out to its own knob

// the velocity knob: the very right hand end of the row
inline Rect outVelKnobRect(const Rect &bar) {
   return Rect{bar.right() - kToolPad - kOutKnobW, bar.y + kToolRow2Y - 2.0f, kOutKnobW, kOutKnobW};
}
inline Rect outVelTextRect(const Rect &bar) {
   const Rect k = outVelKnobRect(bar);
   return Rect{k.x - kOutKnobGap - kOutKnobTextW, k.y + 4.0f, kOutKnobTextW, 15.0f};
}
// the band the knob wears: as tall as the group of the built-in synth beside it
inline Rect outKnobsBandRect(const Rect &bar) {
   const float x0 = outVelTextRect(bar).x;
   const float x1 = outVelKnobRect(bar).right();
   return Rect{x0 - 5.0f, bar.y + kToolRow2Y - 6.0f, x1 - x0 + 10.0f, kOutKnobW + 12.0f};
}
// where the folder read-out of this row has to stop: the knob owns the right hand edge
inline float outKnobsLeft(const Rect &bar) { return outVelTextRect(bar).x - 12.0f; }

inline Rect libraryReadoutRect(const Rect &bar) {
   const float x = synthBtnRect(bar).right() + kToolSepGap * 2.0f;
   return Rect{x, bar.y + kToolRow2Y + 2.0f, std::max(60.0f, outKnobsLeft(bar) - x), kToolRow2H - 4.0f};
}
inline Rect exportPathRect(const Rect &bar) {
   const float w = std::min(560.0f, std::max(180.0f, bar.w * (kExportPathW * 0.01f)));
   return Rect{bar.x + kToolPad, bar.y + kToolRow3Y, w, kToolRow3H};
}

// ---- toolbar row 4: the guidance line --------------------------------------
// The MAP button is gone (the LIBRARY pane has its own NOTE MAP tab, so the toolbar
// button did nothing the tab did not already do) and SETTINGS moved up into row 1.
// What is left on this row is the line that explains the current state.
inline float mapReadoutX(const Rect &bar) { return bar.x + kToolPad; }

// ---- the settings pop-up --------------------------------------------------
// The two folders the plug-in works with, as text boxes that can be typed into,
// plus BROWSE / RESCAN / OUT FOLDER, plus the colour scheme of the window. Painted
// over everything else; the geometry lives here so the painter, the hit tests and
// tmharness agree on it.
constexpr float kSetW      = 930.0f; // 1.5x the room of 0.15.2: the paths and the list of one's own folders want it
constexpr float kSetH      = 500.0f; // the list of one's own folders asked for the room (0.15.3), and the
                                     // "ask before a preset goes" switch for one row more (0.16.1)
constexpr float kSetPad    = 14.0f;
constexpr float kSetRowY0  = 40.0f; // the first row inside the panel
constexpr float kSetRowPitch = 50.0f;
constexpr float kSetLineH  = 22.0f;
constexpr float kSetBtnW   = 74.0f;
constexpr int   kSetRows   = 5;     // 0 library, 1 export, 2 the user's own folders,
                                    // 3 the scheme, 4 asking before a preset is removed

// ---- the user's own MIDI folders (row 2 is a block of its own) -------------
// One line to add a folder (a text box like the other rows, with BROWSE / ADD), and
// under it a list of the folders already set: one row each, showing the branch name and the
// path, with an "x" to take it away and "show" to open it. The list has a scroll bar of its
// own, because a person can have as many of these folders as they like. There is no button
// that empties the whole list: a folder leaves with the "x" of its own row (0.15.3).
constexpr float kSetUserBlockH = 150.0f; // the room row 2 takes, row 3 is measured from it
constexpr float kSetUserFixed  = 61.0f;  // its label, the line that adds one, and the list caption
constexpr float kSetUserBelowH = 2.0f * kSetRowPitch + 40.0f + 44.0f; // rows 3 and 4, the read-outs, the hints
constexpr float kUserRowH      = 21.0f;  // one folder in the list
constexpr float kUserBtnSz     = 17.0f;  // the "x" of a row
constexpr float kUserShowW     = 46.0f;  // the "show" of a row
constexpr float kUserNameW     = 200.0f; // the branch name cell of a row (the wider panel of 0.15.3)
constexpr int   kUserListRows  = 4;      // how many of them are on screen at once
constexpr float kSetBarW       = 11.0f;  // the scroll bar column of a list in this pop-up

// A short window cannot hold four rows of the list and everything else, so the list is the part
// that gives: the block keeps at least one row, and a tall panel does not hand the block more
// than its own four.
inline float settingsUserBlockH(const Rect &p) {
   const float room = p.h - (kSetRowY0 + 2.0f * kSetRowPitch) - kSetUserBelowH;
   return std::max(kSetUserFixed + kUserRowH, std::min(kSetUserBlockH, room));
}

inline Rect settingsPanelRect(const Rect &win) {
   const float w = std::min(kSetW, win.w - 24.0f);
   const float h = std::min(kSetH, win.h - 24.0f);
   return Rect{(win.w - w) * 0.5f, (win.h - h) * 0.5f, w, h};
}
inline Rect settingsCloseRect(const Rect &p) {
   return Rect{p.right() - 28.0f, p.y + 10.0f, 20.0f, 16.0f};
}
// row 0 = the MIDI library folder, row 1 = the export folder, row 2 = the user's own
// MIDI folders (a block, and the row the block starts at), row 3 = the colour scheme,
// row 4 = whether removing a preset asks first (0.16.1)
inline float settingsRowY(const Rect &p, int row) {
   if (row <= 1)
      return p.y + kSetRowY0 + float(row) * kSetRowPitch;
   if (row == 2)
      return p.y + kSetRowY0 + 2.0f * kSetRowPitch;
   const float below_user = p.y + kSetRowY0 + 2.0f * kSetRowPitch + settingsUserBlockH(p);
   return below_user + (row >= 4 ? kSetRowPitch : 0.0f);
}
inline Rect settingsLabelRect(const Rect &p, int row) {
   return Rect{p.x + kSetPad, settingsRowY(p, row), p.w - 2.0f * kSetPad - 4.0f * (kSetBtnW + 6.0f), 14.0f};
}
// `buttons` is how many of kSetBtnW sit to the right of the field
constexpr int kSetRowButtons[5] = {3, 3, 2, 4, 0}; // the user row lost NONE, the scheme row has one button
                                                   // more, the ask-first row has none at all
inline Rect settingsFieldRect(const Rect &p, int row, int buttons) {
   const float b = float(buttons) * kSetBtnW + float(buttons - 1) * 6.0f;
   return Rect{p.x + kSetPad, settingsRowY(p, row) + 17.0f,
               std::max(140.0f, p.w - 2.0f * kSetPad - b - 10.0f), kSetLineH};
}
inline Rect settingsFieldRect(const Rect &p, int row) {
   return settingsFieldRect(p, row, kSetRowButtons[row < 0 ? 0 : (row > 3 ? 3 : row)]);
}
// rows 0/1/2: slot 0 = BROWSE, 1 = RESCAN / TEMP / ADD, 2 = AUTO / SHOW
// (the user's own folders have only two: a folder leaves with the "x" of its row, 0.15.3);
// row 3 (the colour scheme): 0 = the standard scheme, 1 = the step back, 2 = the step
// forward, 3 = "colours..."
inline Rect settingsBtnRect(const Rect &p, int row, int slot) {
   const int  n = kSetRowButtons[row < 0 ? 0 : (row > 3 ? 3 : row)];
   const Rect f = settingsFieldRect(p, row, n);
   return Rect{f.right() + 6.0f + float(slot) * (kSetBtnW + 6.0f), f.y, kSetBtnW, kSetLineH};
}
// ---- the list of one's own folders, under the line that adds one -------------
inline Rect settingsUserCaptionRect(const Rect &p) {
   return Rect{p.x + kSetPad, settingsRowY(p, 2) + 44.0f, p.w - 2.0f * kSetPad - kSetBarW - 8.0f, 13.0f};
}
inline Rect settingsUserListRect(const Rect &p) {
   const Rect   top{p.x + kSetPad, settingsRowY(p, 2) + kSetUserFixed, p.w - 2.0f * kSetPad, 0.0f};
   const float  room = settingsUserBlockH(p) - kSetUserFixed - 4.0f;
   return Rect{top.x, top.y, top.w, std::max(kUserRowH, std::min(float(kUserListRows) * kUserRowH, room))};
}
// one folder of the list: the band it paints in (`shown` counts from the top of the visible
// part, `scroll` is how far the list has been pushed up). The bar owns a column at the right.
inline Rect settingsUserRowRect(const Rect &p, int shown, double scroll = 0.0) {
   const Rect a = settingsUserListRect(p);
   return Rect{a.x, a.y + float(shown) * kUserRowH - float(scroll), a.w - kSetBarW - 4.0f, kUserRowH - 2.0f};
}
inline Rect settingsUserRowDelRect(const Rect &p, int shown, double scroll = 0.0) {
   const Rect r = settingsUserRowRect(p, shown, scroll);
   return Rect{r.x, r.y + (r.h - kUserBtnSz) * 0.5f, kUserBtnSz, kUserBtnSz};
}
inline Rect settingsUserRowShowRect(const Rect &p, int shown, double scroll = 0.0) {
   const Rect r = settingsUserRowRect(p, shown, scroll);
   return Rect{r.right() - kUserShowW, r.y + (r.h - kUserBtnSz) * 0.5f, kUserShowW, kUserBtnSz};
}
// the branch name of that row, and the path beside it: both are painted in the row, and the
// name is what a click types into
inline Rect settingsUserRowNameRect(const Rect &p, int shown, double scroll = 0.0) {
   const Rect d = settingsUserRowDelRect(p, shown, scroll);
   const Rect r = settingsUserRowRect(p, shown, scroll);
   return Rect{d.right() + 6.0f, r.y, kUserNameW, r.h};
}
inline Rect settingsUserRowPathRect(const Rect &p, int shown, double scroll = 0.0) {
   const Rect n = settingsUserRowNameRect(p, shown, scroll);
   const Rect s = settingsUserRowShowRect(p, shown, scroll);
   return Rect{n.right() + 8.0f, n.y, std::max(40.0f, s.x - 8.0f - n.right()), n.h};
}
// the bar of that list, in the column at its right end
inline Rect settingsUserBarTrackRect(const Rect &p) {
   const Rect a = settingsUserListRect(p);
   return Rect{a.right() - kSetBarW, a.y, kSetBarW - 2.0f, a.h};
}
// the two read-only lines under the rows (the preset folder, the settings ini);
// a small button at the right of the first one opens the preset folder. They follow the
// **last** row of the pop-up, which is the ask-first row since 0.16.1.
inline Rect settingsInfoRect(const Rect &p, int line) {
   return Rect{p.x + kSetPad, settingsRowY(p, kSetRows - 1) + kSetRowPitch + float(line) * 20.0f,
               p.w - 2.0f * kSetPad, 17.0f};
}
inline Rect settingsPresetBtnRect(const Rect &p) {
   const Rect info = settingsInfoRect(p, 0);
   return Rect{info.right() - kSetBtnW, info.y - 2.0f, kSetBtnW, kSetLineH - 4.0f};
}
inline float settingsHintY(const Rect &p) { return p.bottom() - 24.0f; }

// ---- the ask-first row of the settings pop-up (0.16.1) --------------------
// A preset - a note map, a built-in kit, a colour scheme - is work somebody put in, so its
// "x" asks before it removes. The switch of this row puts the question off; the row is a
// label, the explanation and one button that reads as the switch.
constexpr float kSetAskBtnW = 96.0f; // "ask first" / "remove at once"
inline Rect settingsAskSwitchRect(const Rect &p) {
   return Rect{p.right() - kSetPad - kSetAskBtnW, settingsRowY(p, 4) + 17.0f, kSetAskBtnW, kSetLineH};
}
inline Rect settingsAskTextRect(const Rect &p) {
   const Rect s = settingsAskSwitchRect(p);
   return Rect{p.x + kSetPad, s.y, std::max(60.0f, s.x - kSetPad * 2.0f - p.x - kSetPad), kSetLineH};
}

// ---- the "are you sure?" pop-up (0.16.1) ----------------------------------
// The question a preset's x puts in front of the window: the name of the preset, what
// removing it means, and the two ways out - OK and Cancel. A click outside the panel means
// the same as Cancel, and so does Esc; `Enter` is OK, which is what a dialog does
// everywhere else on Windows. Painted over every other pop-up, because it is the one that
// has to be answered.
constexpr float kAskW    = 520.0f;
constexpr float kAskH    = 164.0f;
constexpr float kAskBtnW = 130.0f;
constexpr float kAskBtnH = 28.0f;
constexpr float kAskPad  = 16.0f;

inline Rect confirmPanelRect(const Rect &win) {
   const float w = std::min(kAskW, win.w - 24.0f);
   const float h = std::min(kAskH, win.h - 24.0f);
   return Rect{(win.w - w) * 0.5f, (win.h - h) * 0.5f, w, h};
}
inline Rect confirmTitleRect(const Rect &p) {
   return Rect{p.x + kAskPad, p.y + 12.0f, p.w - 2.0f * kAskPad, 22.0f};
}
inline Rect confirmTextRect(const Rect &p) {
   return Rect{p.x + kAskPad, p.y + 40.0f, p.w - 2.0f * kAskPad, p.h - 40.0f - kAskBtnH - 40.0f};
}
// OK at the left, Cancel beside it: the two answers, both reachable, neither a surprise
inline Rect confirmOkRect(const Rect &p) {
   return Rect{p.x + kAskPad, p.bottom() - kAskPad - kAskBtnH, kAskBtnW, kAskBtnH};
}
inline Rect confirmCancelRect(const Rect &p) {
   const Rect o = confirmOkRect(p);
   return Rect{o.right() + 10.0f, o.y, kAskBtnW, o.h};
}
inline Rect confirmHintRect(const Rect &p) {
   return Rect{p.right() - kAskPad - 220.0f, p.bottom() - 20.0f, 220.0f, 15.0f};
}

// The three kinds of preset this window keeps files for, in the order the pop-up names them.
// The x of a row of any one of them asks before the file goes.
enum PresetKind : int {
   PRESET_MAP = 0,    // note_maps\<name>.tmmap
   PRESET_KIT,        // synths\<name>.tmsynth
   PRESET_SCHEME,     // themes\<name>.tmtheme
   PRESET_KIND_COUNT
};

// The suffix a preset of that kind is written under, so a question can name the very file.
inline const wchar_t *presetKindSuffix(int kind) {
   switch (kind) {
      case PRESET_KIT:    return L".tmsynth";
      case PRESET_SCHEME: return L".tmtheme";
      default:            return L".tmmap";
   }
}

// ---- the pop-up menu of a library item --------------------------------------
// Right-clicking a .mid row of the LIBRARY pane opens a small menu at the pointer. Its
// geometry lives here so the painter, the hit test and tmharness agree on it: the menu
// turns itself round when it would hang over the edge of the window.
constexpr float kMenuRowH  = 24.0f; // one command
constexpr float kMenuPadV  = 4.0f;  // the strip above the first / below the last command
constexpr float kMenuMinW  = 190.0f;
constexpr float kMenuGuessW = 240.0f; // wide enough for the commands this build offers

// the commands of that menu, in the order they are drawn
enum LibraryMenuItem {
   LIB_MENU_PLAY = 0, // hear this pattern in the VIEWER (0.16.4)
   LIB_MENU_REVEAL,   // show the file in Explorer
   LIB_MENU_FAV,      // mark / un-mark this pattern as a favourite
   LIB_MENU_COUNT
};

inline std::wstring libraryMenuLabel(int item, bool favourite = false) {
   if (item == LIB_MENU_PLAY)
      return std::wstring(L"Preview Play");
   if (item == LIB_MENU_REVEAL)
      return std::wstring(L"Open In Explorer");
   if (item == LIB_MENU_FAV)
      return favourite ? std::wstring(L"Remove From Favourites")
                       : std::wstring(L"Add To Favourites");
   return std::wstring();
}

// ---- the menu of a turned control (0.16.4) ---------------------------------
// Every knob of this window can be set back to the value it shipped with. Dragging a dial
// onto exactly that number is luck, so the control is asked: a **right click** on a knob puts
// one command on the screen, and that command hands the untouched value back. This is also
// the way that works in a host which never passes a second press on to the plug-in window.
enum KnobMenuItem {
   KNOB_MENU_DEFAULT = 0, // back to the value this build started life with
   KNOB_MENU_COUNT
};

inline std::wstring knobMenuLabel(int item) {
   return item == KNOB_MENU_DEFAULT ? std::wstring(L"Reset To Default") : std::wstring();
}

// The menus this window can put on top of everything else: the commands of one library
// row, the two ways the NOTE MAP's "learn" button can listen, the grid one of the "snap"
// buttons works on (0.16.2), and - since 0.16.4 - the one command of a turned knob. Same
// geometry, same topmost layer, same way out (a command, Esc, a click anywhere else).
enum ContextMenuKind : int {
   MENU_LIBRARY = 0, // one .mid pattern: play it / Open In Explorer / the star
   MENU_MAP_LEARN,   // single learn / multiple learn
   MENU_ARR_SNAP,    // the ARRANGE header's "snap": off / bar / 1/2 / 1/4 / 1/8
   MENU_VIEW_SNAP,   // the VIEWER's "snap": off, then every place on the beat the roll knows
   MENU_KNOB,        // a knob: the way back to its untouched value
   MENU_KIND_COUNT
};

// The "learn" button of the note map table answers a right click with this menu. `multiple
// learn` does not stop when a rule is complete: the next played key opens the next one, so a
// whole kit is mapped by playing it through. Pressing the button again ("listening") ends it.
enum MapLearnMenuItem {
   MAP_MENU_MULTI = 0,
   MAP_MENU_SINGLE,
   MAP_MENU_COUNT
};

inline std::wstring mapLearnMenuLabel(int item) {
   if (item == MAP_MENU_MULTI)
      return std::wstring(L"multiple learn");
   if (item == MAP_MENU_SINGLE)
      return std::wstring(L"single learn");
   return std::wstring();
}

// ---- the grid a "snap" button works on, named in one place -----------------
// Right-clicking a "snap" button puts the list that button cycles through on the screen, so
// the place to snap to can be picked at once instead of walked around one press at a time.
// The ARRANGE header's button knows five grids (its item number is the plug-in's snap mode);
// the VIEWER's pair knows the note editor's whole row of divisions, with "off" first.
constexpr int kArrSnapItemNameCount = 5;                  // off / bar / 1/2 / 1/4 / 1/8
constexpr int kArrSnapItemCount     = kArrSnapItemNameCount;
constexpr int kViewSnapItemCount    = 1 + kRollSnapCount; // off, then bar .. 1/64

inline const wchar_t *arrangeSnapName(int mode) {
   static const wchar_t *const names[kArrSnapItemNameCount] = {L"off", L"bar", L"1/2", L"1/4",
                                                               L"1/8"};
   return (mode >= 0 && mode < kArrSnapItemNameCount) ? names[mode] : names[0];
}
// one place on the beat the roll's notes can land on, spelled the way the buttons say it
inline std::wstring rollSnapName(int div) {
   if (div < 0 || div >= kRollSnapCount)
      div = kRollSnapDefault;
   std::wstring out;
   for (const char ch : std::string(kRollSnapNames[div]))
      out.push_back(wchar_t(ch));
   return out;
}
// one row of one of the two snap menus
inline std::wstring snapMenuLabel(int kind, int item) {
   if (kind == MENU_ARR_SNAP)
      return std::wstring(arrangeSnapName(item));
   if (item <= 0)
      return std::wstring(L"off");
   return rollSnapName(item - 1);
}
// the row of that menu the setting on screen stands at
inline int snapMenuItemOf(int kind, int snap_mode, bool roll_on, int roll_div) {
   if (kind == MENU_ARR_SNAP)
      return snap_mode;
   return roll_on ? (roll_div + 1) : 0;
}
// One width for the painter, the hit test and tmharness: a menu that sized itself to its
// text would answer a click somewhere the harness cannot predict.
inline Rect contextMenuRect(float at_x, float at_y, int items, const Rect &win, float width = kMenuGuessW) {
   const float h = kMenuPadV * 2.0f + kMenuRowH * float(std::max(1, items));
   float       x = at_x;
   float       y = at_y;
   if (x + width > win.right() - 2.0f)
      x = std::max(2.0f, win.right() - 2.0f - width);
   if (y + h > win.bottom() - 2.0f)
      y = std::max(2.0f, win.bottom() - 2.0f - h);
   return Rect{x, y, width, h};
}
inline Rect contextMenuItemRect(const Rect &menu, int item) {
   return Rect{menu.x + 2.0f, menu.y + kMenuPadV + float(item) * kMenuRowH, menu.w - 4.0f, kMenuRowH - 2.0f};
}

// ---- the built-in synth pop-up -------------------------------------------
// The output gain of the built-in sound source, the shape of its sound, and the
// table that says which MIDI note plays which sound. Everything here can be kept as
// a named preset (one <name>.tmsynth file each in the preset folder).
constexpr float kSynW          = 660.0f;
// The pop-up takes the height the parent window offers: kSynH is the tallest it ever gets,
// kSynMinH the shortest it can be without its parts standing on each other. Everything the
// window gives beyond that goes into the mapped key list - the one part of the pop-up with a
// scroll bar (its top is measured from the panel's own top edge, its bottom from the button
// row that closes it), so a taller window means more keys on screen, not more empty space.
constexpr float kSynH          = 900.0f;
constexpr float kSynMinH       = 430.0f;
constexpr float kSynPad        = 14.0f;
constexpr float kSynKnobRowH   = 84.0f; // the four knobs: gain / tune / decay / tone
constexpr float kSynKnobSz     = 34.0f;
constexpr float kSynRowH       = 21.0f; // one mapped key
constexpr float kSynBtnSz      = 17.0f; // the - / + / x of a row
constexpr float kSynPresetRowH = 18.0f;
constexpr float kSynBtnRowH    = 20.0f; // "map a key" / "standard kit" / name / save
constexpr float kSynBottomH    = 136.0f; // the button row, the "saved kits" line and its list
constexpr float kSynBarW       = 11.0f;  // the scroll bar column of a list in this pop-up
// The kit's own answer for a key that was never given one (0.15.2): a line of its own
// between the shape block and the table, with the sound and its level to step.
constexpr float kSynDefaultH   = 24.0f;

// The ranges of the four knobs of the pop-up: 0 = output gain, 1 = pitch, 2 = length,
// 3 = brightness. The painter, the drag code and the hit tests read these, so a knob
// cannot answer outside the range it shows.
constexpr double kSynKnobLo[4] = {0.0, 0.25, 0.2, 0.2};
constexpr double kSynKnobHi[4] = {2.0, 4.0, 5.0, 5.0};
// The `Global vel` knob of the outgoing MIDI (0.16.1): the **ratio** every note this plug-in
// sends goes through - x0% is silence, x100% is the strength the file writes and where the knob
// starts, x400% is four times as hard. That is the very range and the very gesture of the
// VIEWER's `Clip vel` dial under its roll, so the two read alike: what leaves is the item's own
// ratio multiplied by this one of the window. (Until 0.16.5 this dial carried an *amount*
// -2 .. +2 and multiplied by `1 + offset`; the settings ini line `[midi] vel` was re-spelled as
// the ratio with version 6 of the file, and an older line is still converted.)
constexpr double kOutVelLo      = 0.0;  // x0 %
constexpr double kOutVelHi      = 4.0;  // x400 %
constexpr double kOutVelDefault = 1.0;  // x100 %: every note as the file writes it
constexpr double kKnobDragPx    = 160.0; // one knob's whole travel, in logical points

// the keys that play a sound, ascending - the very order the pop-up lists them in, so
// a row index means the same thing to the painter, the click and the wheel
inline std::vector<int> synthMappedKeys(const SynthPatch &kit) {
   std::vector<int> out;
   for (int k = 0; k < 128; ++k)
      if (kit.mapped(k))
         out.push_back(k);
   return out;
}


inline Rect synthPanelRect(const Rect &win) {
   const float w = std::min(kSynW, win.w - 24.0f);
   // as tall as the window allows (kSynH being the ceiling), and never shorter than the height
   // its fixed parts need - a window that small gets a pop-up that hangs over it rather than
   // one whose rows stand on top of each other
   float h = win.h - 24.0f;
   if (h > kSynH)
      h = kSynH;
   if (h < kSynMinH)
      h = kSynMinH;
   return Rect{(win.w - w) * 0.5f, (win.h - h) * 0.5f, w, h};
}
inline Rect synthCloseRect(const Rect &p) {
   return Rect{p.right() - 28.0f, p.y + 10.0f, 20.0f, 16.0f};
}
// the four knobs, left to right: 0 = output gain, 1 = tune, 2 = decay, 3 = tone
inline Rect synthKnobRect(const Rect &p, int index) {
   const float x = p.x + kSynPad + 24.0f + float(index) * 112.0f;
   return Rect{x, p.y + 40.0f + kSynKnobRowH - kSynKnobSz - 18.0f, kSynKnobSz, kSynKnobSz};
}
inline Rect synthKnobLabelRect(const Rect &p, int index) {
   const Rect k = synthKnobRect(p, index);
   return Rect{k.x - 24.0f, p.y + 38.0f, k.w + 48.0f, 14.0f};
}
inline Rect synthKnobValueRect(const Rect &p, int index) {
   const Rect k = synthKnobRect(p, index);
   return Rect{k.x - 24.0f, k.bottom() + 2.0f, k.w + 48.0f, 14.0f};
}
// ---- the shape of one sound, inside the synth pop-up ----------------------
// The sound the selected row plays (kick, snare, hat...) is shaped here: its own output
// gain, what it is built from (pitch, noise, both), its pitch, the way up (attack) and
// the way down (release), how far the pitch travels while it sounds, its brightness and
// its length. The painter, the click code and the tests all read these rects, so a
// control cannot answer outside the cell it shows.
constexpr float kSynShapeH     = 58.0f; // the header line plus two rows of four
constexpr int   kSynShapeCount = 8;
inline float    synthShapeTop(const Rect &p) { return p.y + 40.0f + kSynKnobRowH + 4.0f; }
inline const wchar_t *synthShapeLabel(int param) {
   static const wchar_t *names[kSynShapeCount] = {L"gain", L"source", L"pitch", L"attack",
                                                  L"release", L"pitch env", L"brightness",
                                                  L"length"};
   return (param >= 0 && param < kSynShapeCount) ? names[param] : L"?";
}
// one step of a parameter: what the - / + buttons move it by, and where it stops
inline void synthShapeStep(int param, double &step, double &lo, double &hi) {
   switch (param) {
      case 0: step = 0.05; lo = 0.0; hi = 2.0; break; // gain
      case 1: step = 1.0;  lo = 0.0; hi = 3.0; break; // source (as is / pitch / noise / both)
      case 2: step = 1.0;  lo = -24.0; hi = 24.0; break; // pitch, semitones
      case 3: step = 0.002; lo = -1.0; hi = 0.20; break; // attack, seconds (-1 = as is)
      case 4: step = 0.1;  lo = 0.2; hi = 5.0; break;  // release
      case 5: step = 1.0;  lo = -24.0; hi = 48.0; break; // pitch envelope, semitones
      case 6: step = 0.1;  lo = 0.2; hi = 5.0; break;  // brightness
      default: step = 0.1; lo = 0.2; hi = 5.0; break;   // length
   }
}
// the value as the pop-up shows it
inline std::wstring synthShapeValueText(const DrumShape &sh, int param) {
   wchar_t buf[32];
   switch (param) {
      case 0: ezSwprintf(buf, 32, L"%.2f", sh.gain); return buf;
      case 1: return (sh.source == DS_TONE) ? L"pitch"
                        : (sh.source == DS_NOISE) ? L"noise"
                        : (sh.source == DS_BOTH) ? L"both"
                                                 : L"as is";
      case 2: ezSwprintf(buf, 32, L"%+.1f", sh.pitch); return buf;
      case 3: if (sh.attack < 0.0) return L"as is";
              ezSwprintf(buf, 32, L"%d ms", int(sh.attack * 1000.0)); return buf;
      case 4: ezSwprintf(buf, 32, L"%.2f", sh.release); return buf;
      case 5: ezSwprintf(buf, 32, L"%+.1f", sh.pitch_env); return buf;
      case 6: ezSwprintf(buf, 32, L"%.2f", sh.tone); return buf;
      default: ezSwprintf(buf, 32, L"%.2f", sh.length); return buf;
   }
}
// the same value as a number, for the drag over the read-out (the "source" parameter
// answers with its index in the four choices)
inline double synthShapeValue(const DrumShape &sh, int param) {
   switch (param) {
      case 0:  return sh.gain;
      case 1:  return double(sh.source);
      case 2:  return sh.pitch;
      case 3:  return sh.attack;
      case 4:  return sh.release;
      case 5:  return sh.pitch_env;
      case 6:  return sh.tone;
      default: return sh.length;
   }
}
inline Rect synthShapeCellRect(const Rect &p, int param) {
   const float w = (p.w - 2.0f * kSynPad) / 4.0f;
   const float col = float(param % 4), row = float(param / 4);
   return Rect{p.x + kSynPad + col * w, synthShapeTop(p) + 16.0f + row * 21.0f, w - 4.0f, 19.0f};
}
// part 0 = the darker / smaller step, 1 = the other one
inline Rect synthShapeBtnRect(const Rect &p, int param, int part) {
   const Rect  c = synthShapeCellRect(p, param);
   const float y = c.y + (c.h - kSynBtnSz) * 0.5f;
   return (part == 0) ? Rect{c.right() - 2.0f * kSynBtnSz - 6.0f, y, kSynBtnSz, kSynBtnSz}
                      : Rect{c.right() - kSynBtnSz, y, kSynBtnSz, kSynBtnSz};
}

// the kit's own answer, between the shape block and the table (0.15.2): the line says what a
// key plays when the table has nothing about it, and the four boxes step that sound and level
inline float synthDefaultTop(const Rect &p) { return synthShapeTop(p) + kSynShapeH; }
inline Rect  synthDefaultLabelRect(const Rect &p) {
   return Rect{p.x + kSynPad, synthDefaultTop(p) + 4.0f,
               std::max(60.0f, p.w - 2.0f * kSynPad - 230.0f), 16.0f};
}
// the parts of that line: 0 = sound -, 1 = sound +, 2 = level -, 3 = level +
inline Rect synthDefaultBtnRect(const Rect &p, int part) {
   const float y = synthDefaultTop(p) + (kSynDefaultH - kSynBtnSz) * 0.5f;
   const float r = p.right() - kSynPad;
   switch (part) {
      case 0:   return Rect{r - 218.0f, y, kSynBtnSz, kSynBtnSz};
      case 1:   return Rect{r - 112.0f, y, kSynBtnSz, kSynBtnSz};
      case 2:   return Rect{r - 66.0f, y, kSynBtnSz, kSynBtnSz};
      default:  return Rect{r - kSynBtnSz, y, kSynBtnSz, kSynBtnSz};
   }
}
// the two read-outs it carries: 0 = the sound's name, 1 = its level. Each sits in the room
// between its own two buttons - the level's number starts to the RIGHT of its "-", because
// the buttons are painted after the text and a number starting under one would be eaten.
inline Rect synthDefaultTextRect(const Rect &p, int part) {
   const float y = synthDefaultTop(p) + 4.0f;
   const float r = p.right() - kSynPad;
   return (part == 0) ? Rect{r - 198.0f, y, 84.0f, 16.0f} : Rect{r - 44.0f, y, 26.0f, 16.0f};
}

// the mapped key list: a column header line, then the rows (scrollable). The rows give
// way to the scroll bar column on their right, so the bar never sits over a row's `x`.
inline float synthBtnRowY(const Rect &p) { return p.bottom() - kSynBottomH; }
inline float synthListTop(const Rect &p) {
   return p.y + 40.0f + kSynKnobRowH + kSynShapeH + kSynDefaultH + 8.0f;
}
inline Rect  synthListArea(const Rect &p) {
   return Rect{p.x + kSynPad, synthListTop(p), p.w - 2.0f * kSynPad,
               std::max(40.0f, synthBtnRowY(p) - 8.0f - synthListTop(p))};
}
inline Rect synthRowRect(const Rect &p, int visible) {
   const Rect a = synthListArea(p);
   return Rect{a.x, a.y + 18.0f + float(visible) * kSynRowH, a.w - kSynBarW, kSynRowH - 2.0f};
}
// the scroll bar of the list: a track along the whole list, and a thumb that stands
// for the part of the table that is on screen. The thumb only appears when the rows
// do not fit - a short list has nothing to scroll.
inline Rect synthBarTrackRect(const Rect &p) {
   const Rect a = synthListArea(p);
   return Rect{a.right() - kSynBarW, a.y + 18.0f, kSynBarW - 2.0f,
               std::max(12.0f, a.h - 18.0f)};
}
inline Rect synthBarThumbRect(const Rect &track, double scroll, double max_scroll,
                              double rows, double rows_shown) {
   if (max_scroll <= 0.0 || rows <= 0.0 || rows_shown <= 0.0 || rows <= rows_shown)
      return Rect{};
   const float frac = float(rows_shown / rows);
   const float h    = std::max(20.0f, float(track.h) * frac);
   const float pos  = float(scroll / max_scroll) * (float(track.h) - h);
   return Rect{track.x, track.y + pos, track.w, h};
}
// the number a shape cell shows: a drag over it changes that parameter
inline Rect synthShapeNumberRect(const Rect &p, int param) {
   const Rect c = synthShapeCellRect(p, param);
   return Rect{c.right() - 2.0f * kSynBtnSz - 52.0f, c.y + 2.0f, 44.0f, c.h - 4.0f};
}
// the parts of a row: 0 = key -, 1 = key +, 2 = sound -, 3 = sound +,
// 4 = level -, 5 = level +, 6 = un-map that key
inline Rect synthRowPartRect(const Rect &p, int visible, int part) {
   const Rect  r = synthRowRect(p, visible);
   const float y = r.y + (r.h - kSynBtnSz) * 0.5f;
   switch (part) {
      case 0:   return Rect{r.x + 2.0f, y, kSynBtnSz, kSynBtnSz};
      case 1:   return Rect{r.x + 21.0f, y, kSynBtnSz, kSynBtnSz};
      case 2:   return Rect{r.x + 100.0f, y, kSynBtnSz, kSynBtnSz};
      case 3:   return Rect{r.x + 214.0f, y, kSynBtnSz, kSynBtnSz};
      case 4:   return Rect{r.x + 272.0f, y, kSynBtnSz, kSynBtnSz};
      case 5:   return Rect{r.x + 336.0f, y, kSynBtnSz, kSynBtnSz};
      default:  return Rect{r.right() - kSynBtnSz - 2.0f, y, kSynBtnSz, kSynBtnSz};
   }
}
// the wide parts of a row: 0 = the key name, 1 = the sound name, 2 = the level
inline Rect synthRowTextRect(const Rect &p, int visible, int part) {
   const Rect r = synthRowRect(p, visible);
   switch (part) {
      case 0:  return Rect{r.x + 40.0f, r.y, 58.0f, r.h};
      case 1:  return Rect{r.x + 119.0f, r.y, 93.0f, r.h};
      default: return Rect{r.x + 291.0f, r.y, 43.0f, r.h};
   }
}
// the number a row shows for that key's level: a drag over it changes the level
inline Rect synthLevelNumberRect(const Rect &p, int visible) {
   return synthRowTextRect(p, visible, 2);
}
// the button row under the list, then the preset list at the very bottom
inline Rect synthAddRect(const Rect &p) {
   return Rect{p.x + kSynPad, synthBtnRowY(p), 66.0f, kSynBtnRowH};
}
inline Rect synthResetRect(const Rect &p) {
   const Rect a = synthAddRect(p);
   return Rect{a.right() + 6.0f, a.y, 96.0f, a.h};
}
// every mapped key leaves the table at once: the kit keeps its knobs and its shapes,
// only the key -> sound mappings go, which is how a kit is cleared before a new one
// is laid out
inline Rect synthClearMapRect(const Rect &p) {
   const Rect r = synthResetRect(p);
   return Rect{r.right() + 6.0f, r.y, 78.0f, r.h};
}
inline Rect synthSaveRect(const Rect &p) {
   return Rect{p.right() - kSynPad - 58.0f, synthBtnRowY(p), 58.0f, kSynBtnRowH};
}
// the kit folder, right before "save": the folder the .tmsynth files live in
inline Rect synthFolderBtnRect(const Rect &p) {
   const Rect s = synthSaveRect(p);
   return Rect{s.x - 6.0f - 84.0f, s.y, 84.0f, s.h};
}
inline Rect synthNameRect(const Rect &p) {
   const Rect c = synthClearMapRect(p);
   const Rect s = synthFolderBtnRect(p);
   return Rect{c.right() + 8.0f, c.y, std::max(40.0f, s.x - 8.0f - c.right()), c.h};
}
// The saved kits start below a line of their own ("saved kits ..."), and that line belongs to
// the bottom block, not to the button row above it: 22 points of room under the buttons is what
// keeps the caption from being drawn across "map a key" / "save". The painter, the hit tests and
// tmharness read the caption's own rect from here.
inline float synthPresetTop(const Rect &p) { return synthBtnRowY(p) + kSynBtnRowH + 22.0f; }
inline Rect  synthPresetCaptionRect(const Rect &p) {
   return Rect{p.x + kSynPad, synthPresetTop(p) - 16.0f, p.w - 2.0f * kSynPad, 14.0f};
}
inline Rect  synthPresetArea(const Rect &p) {
   return Rect{p.x + kSynPad, synthPresetTop(p), p.w - 2.0f * kSynPad,
               std::max(20.0f, p.bottom() - kSynPad - 22.0f - synthPresetTop(p))};
}
// The saved kits scroll on their own now (0.15.2): a folder full of kits is longer than any
// window, and a preset that cannot be reached cannot be pulled in. `scroll` is how far the
// list has been pushed up, and the bar stands in the column at the area's right end - the
// same shape `synthBarThumbRect` draws for the key table.
inline Rect synthPresetBarTrackRect(const Rect &p) {
   const Rect a = synthPresetArea(p);
   return Rect{a.right() - kSynBarW, a.y, kSynBarW - 2.0f, a.h};
}
inline Rect synthPresetRect(const Rect &p, int index, double scroll = 0.0) {
   const Rect a = synthPresetArea(p);
   return Rect{a.x, a.y + float(index) * kSynPresetRowH - float(scroll), a.w - 44.0f - kSynBarW,
               kSynPresetRowH - 2.0f};
}
inline Rect synthPresetDelRect(const Rect &p, int index, double scroll = 0.0) {
   const Rect r = synthPresetRect(p, index, scroll);
   return Rect{r.right() + 4.0f, r.y + (r.h - kSynBtnSz) * 0.5f, kSynBtnSz, kSynBtnSz};
}
inline float synthPresetHintY(const Rect &p) { return p.bottom() - 20.0f; }


// ---- the colour scheme pop-up -------------------------------------------
// Every colour the window is painted with, one row each: the chip cycles through the
// candidate colours, - / + step its lightness. The whole set is a scheme that can be
// saved under a name and pulled back (one <name>.tmtheme file each), and "Default" is
// the scheme this build started with.
constexpr float kColW         = 620.0f;
constexpr float kColH         = 620.0f; // room for every slot, if the window is tall enough
constexpr float kColPad       = 14.0f;
constexpr float kColRowH      = 25.0f;  // the roomy pitch, the ceiling of what fits
constexpr float kColBtnSz     = 18.0f;
constexpr float kColChipW     = 46.0f;
constexpr float kColBottomH   = 140.0f; // the preset list + the name / save row

inline Rect colourPanelRect(const Rect &win) {
   const float w = std::min(kColW, win.w - 24.0f);
   const float h = std::min(kColH, win.h - 24.0f);
   return Rect{(win.w - w) * 0.5f, (win.h - h) * 0.5f, w, h};
}
inline Rect colourCloseRect(const Rect &p) {
   return Rect{p.right() - 28.0f, p.y + 10.0f, 20.0f, 16.0f};
}
inline float colourRowsTop(const Rect &p) { return p.y + 42.0f; }
// Every colour slot gets a row, and a small window cannot hold them at the roomy
// pitch: the pitch shrinks with the panel instead, so the rows never run into the
// preset list at the bottom.
inline float colourRowPitch(const Rect &p) {
   const double avail = double(p.h) - 42.0 - double(kColBottomH) - double(kColPad);
   const double each  = avail / double(kThemeSlots);
   // never below ten pixels: that is what keeps every row of the scheme - there are more of
   // them with each build, twenty-one as of 0.16.2 - clear of the preset list even in a short
   // window, and the hit boxes below are row sized (never shorter than ten), so a ten pixel
   // row is still a row a click can land on
   return float(std::max(10.0, std::min(double(kColRowH), each)));
}
inline Rect  colourRowRect(const Rect &p, int slot) {
   const float pitch = colourRowPitch(p);
   // never taller than the pitch: the rows (and their hit boxes) must tile, so two
   // neighbouring rows cannot steal each other's click
   return Rect{p.x + kColPad, colourRowsTop(p) + float(slot) * pitch, p.w - 2.0f * kColPad,
               std::max(10.0f, pitch - 3.0f)};
}
inline Rect  colourChipRect(const Rect &p, int slot) {
   const Rect r = colourRowRect(p, slot);
   return Rect{r.x, r.y + 2.0f, kColChipW, r.h - 4.0f};
}
inline Rect  colourSlotNameRect(const Rect &p, int slot) {
   const Rect c = colourChipRect(p, slot);
   return Rect{c.right() + 10.0f, c.y, 150.0f, c.h};
}
// The candidate colours of that row: clicking one takes it. **Every** candidate is painted
// (0.15.3: the ramps hold up to kColMaxCandidates colours, and a row that showed only seven of
// them looked like the rest did not exist). The pitch is therefore measured from the room the
// row has between the slot name and the "any colour..." button, and it is the same for every
// row so the swatches of all rows stand in one column. Never thinner than four pixels: a short
// window squeezes the rows, and a two pixel candidate cannot be aimed at (the hit box below is
// row sized, but the thing has to be visible to be picked).
constexpr float kColMaxCandidates = 16.0f; // the widest ramp of them all (theme.cpp: kRampDark)
constexpr float kColSwatchPitch   = 20.0f; // the roomy pitch, the ceiling of what fits
inline float colourSwatchAreaX(const Rect &p, int slot) {
   const Rect c = colourChipRect(p, slot);
   return c.right() + 166.0f;
}
// the room a row's candidates have: from the end of the slot name to the "..." of that row
// (which is `p.right() - kColPad - 2 buttons - the picker`, as colourPickRect lays it out)
inline float colourSwatchPitch(const Rect &p, int slot) {
   const float room = (p.right() - kColPad - 2.0f * kColBtnSz - 8.0f - (kColBtnSz + 4.0f) - 10.0f)
                    - colourSwatchAreaX(p, slot);
   return std::min(kColSwatchPitch, std::max(5.0f, room / kColMaxCandidates));
}
inline Rect colourSwatchRect(const Rect &p, int slot, int nth) {
   const Rect  c     = colourChipRect(p, slot);
   const float pitch = colourSwatchPitch(p, slot);
   const float sh    = std::max(4.0f, c.h - 6.0f);
   return Rect{colourSwatchAreaX(p, slot) + float(nth) * pitch, c.y + (c.h - sh) * 0.5f,
               std::max(4.0f, pitch - 3.0f), sh};
}
// What a click on a colour is measured against. A row can be squeezed down to a 13 pixel
// pitch by a short window, and a hit box the size of the painted chip is then impossible
// to land on: the whole row pitch becomes the hit box instead, so every chip and every
// candidate of every slot answers at any window height. The boxes of two neighbouring
// rows tile (the row height is never larger than the pitch), so they cannot steal each
// other's click.
inline Rect colourChipHitRect(const Rect &p, int slot) {
   const Rect c = colourChipRect(p, slot);
   const Rect r = colourRowRect(p, slot);
   return Rect{c.x, r.y, c.w, r.h};
}
inline Rect colourSwatchHitRect(const Rect &p, int slot, int nth) {
   const Rect s = colourSwatchRect(p, slot, nth);
   const Rect r = colourRowRect(p, slot);
   return Rect{s.x - 1.5f, r.y, s.w + 3.0f, r.h};
}
// part 0 = darker, 1 = lighter. Both stay inside the panel: the lighter one ends at
// the right hand padding, the darker one a button width to its left. A squeezed row
// takes a smaller pair so two neighbouring rows cannot steal each other's click.
inline Rect colourPickRect(const Rect &p, int slot) {
   const Rect  r   = colourRowRect(p, slot);
   const float sz  = std::min(kColBtnSz, r.h);
   const float pw  = kColBtnSz + 4.0f;
   // the two lightness buttons stand at the right hand edge of the row; the picker of a
   // row ("...") sits just to their left, clear of the candidate swatches as well
   const float right = p.right() - kColPad - 2.0f * kColBtnSz - 8.0f;
   return Rect{right - pw, r.y + (r.h - sz) * 0.5f, pw, sz};
}
// the picker is aimed by the whole row height as well (see colourChipHitRect)
inline Rect colourPickHitRect(const Rect &p, int slot) {
   const Rect b = colourPickRect(p, slot);
   const Rect r = colourRowRect(p, slot);
   return Rect{b.x, r.y, b.w, r.h};
}
inline Rect colourStepRect(const Rect &p, int slot, int part) {
   const Rect r  = colourRowRect(p, slot);
   const float sz = std::min(kColBtnSz, r.h);
   const float x = p.right() - kColPad - kColBtnSz
                 - (part == 0 ? (kColBtnSz + 4.0f) : 0.0f);
   return Rect{x, r.y + (r.h - sz) * 0.5f, sz, sz};
}
inline float colourPresetTop(const Rect &p) { return p.bottom() - kColBottomH; }
// the row with the name box, "save", "Default" and the scheme folder: it sits under the
// preset list and always ends inside the panel, whatever the window looks like
inline float colourBtnRowY(const Rect &p) { return p.bottom() - 62.0f; }
inline Rect  colourPresetArea(const Rect &p) {
   return Rect{p.x + kColPad, colourPresetTop(p), p.w - 2.0f * kColPad,
               std::max(20.0f, colourBtnRowY(p) - 6.0f - colourPresetTop(p))};
}
// The saved schemes scroll on their own (0.15.2), exactly like the kits of the SYNTH pop-up:
// more schemes than the panel has room for used to simply leave the last ones out of reach.
constexpr float kColBarW        = 11.0f;
constexpr float kColPresetRowH  = 19.0f;
inline Rect colourPresetBarTrackRect(const Rect &p) {
   const Rect a = colourPresetArea(p);
   return Rect{a.right() - kColBarW, a.y, kColBarW - 2.0f, a.h};
}
inline Rect colourPresetRect(const Rect &p, int index, double scroll = 0.0) {
   const Rect a = colourPresetArea(p);
   return Rect{a.x, a.y + float(index) * kColPresetRowH - float(scroll), a.w - 44.0f - kColBarW,
               kColPresetRowH - 2.0f};
}
inline Rect colourPresetDelRect(const Rect &p, int index, double scroll = 0.0) {
   const Rect r = colourPresetRect(p, index, scroll);
   return Rect{r.right() + 4.0f, r.y + (r.h - kColBtnSz) * 0.5f, kColBtnSz, kColBtnSz};
}
inline Rect colourNameFieldRect(const Rect &p) {
   return Rect{p.x + kColPad, colourBtnRowY(p), std::max(60.0f, p.w - 2.0f * kColPad - 274.0f), 21.0f};
}
inline Rect colourSaveRect(const Rect &p) {
   const Rect n = colourNameFieldRect(p);
   return Rect{n.right() + 6.0f, n.y, 56.0f, n.h};
}
inline Rect colourResetRect(const Rect &p) {
   const Rect s = colourSaveRect(p);
   return Rect{s.right() + 6.0f, s.y, 92.0f, s.h};
}
inline Rect colourFolderRect(const Rect &p) {
   const Rect r = colourResetRect(p);
   return Rect{r.right() + 6.0f, r.y, 106.0f, r.h};
}
inline float colourHintY(const Rect &p) { return p.bottom() - 34.0f; }


// ---- the left pane: tabs, tree rows, note map rows ------------------------
// The pane carries two tabs (the library tree and the note map table) under its
// header. The geometry lives here so the painter, the hit tests and tmharness
// all read the same numbers.
constexpr float kTabH = 18.0f;
inline float treeTabsY(const Rect &pane) { return pane.y + kHeaderH; }
inline Rect treeTabRect(const Rect &pane, int index) { // 0 = LIBRARY, 1 = NOTE MAP
   const float w = (pane.w - 12.0f) * 0.5f;
   return Rect{pane.x + 6.0f + float(index) * (w + 4.0f), treeTabsY(pane) + 1.0f, w, kTabH - 3.0f};
}
inline float treeRowsTop(const Rect &pane) {
   return pane.y + kHeaderH + kTabH + kFilterH + 10.0f;
}
// The filter box itself, and the small cross at its right end that takes the typed word
// away (the box gives up the room the favourite filter needs beside it, so the two tabs
// above stay the same size).
constexpr float kLibFavBtnW = 34.0f; // the "all / favourites" star beside the filter box
inline Rect libFavFilterRect(const Rect &pane) {
   return Rect{pane.right() - 6.0f - kLibFavBtnW, pane.y + kHeaderH + kTabH + 5.0f, kLibFavBtnW,
               kFilterH - 6.0f};
}
inline Rect treeFilterRect(const Rect &pane) {
   const Rect fav = libFavFilterRect(pane);
   return Rect{pane.x + 6.0f, pane.y + kHeaderH + kTabH + 2.0f, fav.x - 8.0f - (pane.x + 6.0f),
               kFilterH};
}
inline Rect treeFilterClearRect(const Rect &pane) {
   const Rect f = treeFilterRect(pane);
   const float s = kFilterH - 8.0f;
   return Rect{f.right() - s - 3.0f, f.y + 4.0f, s, s};
}
// The star at the right end of a .mid row: that pattern is one this user reaches for, and
// one click marks it or takes the mark away. A folder or a section has a count there instead,
// so it carries no star.
inline Rect treeRowFavRect(float pane_right, float y, float row_h) {
   const float s = std::max(9.0f, row_h - 3.0f);
   return Rect{pane_right - 8.0f - s - 2.0f, y + (row_h - s) * 0.5f, s + 4.0f, s};
}
// ---- where a tree row's word starts (0.15.2) --------------------------------
// A folder sits behind its triangle, and a pattern keeps the same room so the names of a
// level line up. A section - the library's own announcement of a set of patterns - has
// nothing to open and carries no mark of its own, so there is nothing to stand in front of
// it: its word starts at the indent, flush with the left of its level. The blank that used
// to be there was only the room a triangle would have taken.
constexpr float kTreePad   = 8.0f;  // the pane edge to the indent of level 0
constexpr float kTreeStep  = 13.0f; // one level deeper
constexpr float kTreeMarkW = 15.0f; // the room a triangle (or its absence) keeps
inline float treeRowIndent(const Rect &pane, int depth) {
   return pane.x + kTreePad + float(depth) * kTreeStep;
}
inline float treeRowTextX(const Rect &pane, int depth, bool section) {
   const float indent = treeRowIndent(pane, depth);
   return section ? indent : indent + kTreeMarkW;
}
inline Rect mapAddRect(const Rect &pane) {
   return Rect{pane.x + 6, pane.y + kHeaderH + kTabH + 3.0f, 62.0f, kFilterH - 8.0f};
}
inline Rect mapClearRect(const Rect &pane) {
   const Rect a = mapAddRect(pane);
   return Rect{a.right() + 5.0f, a.y, 52.0f, a.h};
}
inline Rect mapSaveRect(const Rect &pane) {
   const Rect c = mapClearRect(pane);
   return Rect{c.right() + 5.0f, c.y, 50.0f, c.h};
}
// the preset name sits next to the buttons: it is what `save` writes the file as
inline Rect mapNameRect(const Rect &pane) {
   const Rect s = mapSaveRect(pane);
   return Rect{s.right() + 6.0f, s.y, std::max(30.0f, pane.right() - s.right() - 14.0f), s.h};
}
// the note map carries a small caption line under its buttons ("1 rule(s), 1 on"), so the
// rows start below that band instead of underneath the buttons themselves
constexpr float kMapHeadH = 16.0f;
inline float mapRowsTop(const Rect &pane) {
   return pane.y + kHeaderH + kTabH + kFilterH + kMapHeadH;
}
// the caption line itself, and the button that stands at its right hand end
inline Rect mapHeadRect(const Rect &pane) {
   return Rect{pane.x + 6, mapRowsTop(pane) - kMapHeadH + 1.0f, pane.w - 12, kMapHeadH - 3.0f};
}
inline Rect mapLearnRect(const Rect &pane) {
   const Rect h = mapHeadRect(pane);
   return Rect{h.right() - 84.0f, h.y, 84.0f, h.h};
}
inline Rect mapRowRect(const Rect &pane, int row) {
   return Rect{pane.x + 4, mapRowsTop(pane) + float(row) * kMapRowH, pane.w - 10, kMapRowH - 3.0f};
}
// The five buttons of a rule: the two keys of the mapping in the middle, each
// with its own - / + pair, the delete cross at the far right. The key names get
// the wide part of the row, so "C2 (36) -> D2 (38)" fits instead of being cut.
// the on / off box at the head of a rule row (the row itself is mostly keys now,
// so the switch needs its own place)
inline Rect mapRowSwitchRect(const Rect &pane, int row) {
   const Rect  r   = mapRowRect(pane, row);
   const float bw  = kMapBtnW;
   const float y0  = r.y + (r.h - bw) * 0.5f;
   return Rect{r.x + 2.0f, y0, kMapSwitchW, bw};
}
// the five small controls of a rule, behind the switch box
// part: 0 = source -, 1 = source +, 2 = target -, 3 = target +, 4 = delete
inline Rect mapRowPartRect(const Rect &pane, int row, int part) {
   const Rect  r   = mapRowRect(pane, row);
   const float bw  = kMapBtnW;
   const float x0  = mapRowSwitchRect(pane, row).right() + 3.0f;
   const float y0  = r.y + (r.h - bw) * 0.5f;
   switch (part) {
      case 0: return Rect{x0, y0, bw, bw};
      case 1: return Rect{x0 + bw + 2.0f, y0, bw, bw};
      case 2: return Rect{r.right() - 3.0f * (bw + 2.0f), y0, bw, bw};
      case 3: return Rect{r.right() - 2.0f * (bw + 2.0f), y0, bw, bw};
      default: return Rect{r.right() - bw - 2.0f, y0, bw, bw};
   }
}
// the typed key of a rule: 0 = the source half, 1 = the target half
inline Rect mapRowKeyRect(const Rect &pane, int row, int half) {
   const Rect r   = mapRowRect(pane, row);
   const Rect src = mapRowPartRect(pane, row, 1);
   const Rect dst = mapRowPartRect(pane, row, 2);
   const float gap   = 10.0f; // the arrow between the two keys
   const float left  = src.right() + 4.0f;
   const float right = dst.x - 4.0f;
   const float wide  = std::max(20.0f, (right - left - gap) * 0.5f);
   return half == 0 ? Rect{left, r.y, wide, r.h} : Rect{right - wide, r.y, wide, r.h};
}
// the preset list, right below the rules (the whole column scrolls together):
// mapPresetsTop is the little "presets" header line, the rows start 16 below it
inline float mapPresetsTop(const Rect &pane, int rule_rows) {
   return mapRowsTop(pane) + float(rule_rows) * kMapRowH + 20.0f;
}
inline Rect mapPresetRect(const Rect &pane, int rule_rows, int index) {
   return Rect{pane.x + 4, mapPresetsTop(pane, rule_rows) + 16.0f + float(index) * kMapPresetRowH,
               pane.w - 10, kMapPresetRowH - 3.0f};
}
inline Rect mapPresetDelRect(const Rect &pane, int rule_rows, int index) {
   const Rect  r  = mapPresetRect(pane, rule_rows, index);
   const float bw = kMapBtnW;
   return Rect{r.right() - bw - 2.0f, r.y + (r.h - bw) * 0.5f, bw, bw};
}
// The NOTE MAP column - the rules first, the presets underneath - scrolls as one, and since
// 0.15.2 the bar that says so is something the pointer can **hold**: a table longer than the
// pane used to show its own bar while only the wheel could move it. The painter and the hit
// test read this box, and the thumb is drawn inside it.
inline float mapScrollTop(const Rect &pane) { return mapRowsTop(pane); }
inline float mapScrollH(const Rect &pane) {
   return std::max(0.0f, pane.bottom() - mapScrollTop(pane) - 20.0f);
}
inline Rect  mapBarTrackRect(const Rect &pane) {
   return Rect{pane.right() - 8.0f, mapScrollTop(pane), 6.0f, mapScrollH(pane)};
}

// Which element wins when several contain the same point. The painting code pushes
// the pane background (EL_ARR_BODY / EL_VIEW_BODY) over a wide area, so relying on
// the push order alone made every arrange clip un-hittable: the body shadowed them.
// Higher rank wins; equal rank means the element recorded later wins.
int elemRank(ElemKind kind);

enum DragMode : int {
   DRAG_NONE = 0,
   DRAG_MOVE_CLIP,   // one clip, or the whole selection when it was a group
   DRAG_SIZE_CLIP,
   DRAG_SPLIT_X,
   DRAG_SPLIT_Y,
   DRAG_TREE_BAR,
   DRAG_VIEW_BAR,
   DRAG_ARR_BAR,
   DRAG_TEMPO,    // dragging the tempo read-out of the toolbar
   DRAG_FILE_IN,  // a library pattern carried inside this window
   DRAG_FILE_OUT, // the merged file carried out to the DAW (press, drag, release)
   DRAG_MARQUEE,  // the rubber band selection of the arrange area
   DRAG_NOTE_MOVE, // a note (or the selected notes) inside the VIEWER roll
   DRAG_NOTE_SIZE, // the right end of one note inside the VIEWER roll
   DRAG_NOTE_BAND, // the rubber band inside the VIEWER roll
   DRAG_VIEW_HBAR, // the horizontal scroll bar of a zoomed roll
   DRAG_KEYROW,    // held on a key name of the roll: scrub the keys, hear every one
   DRAG_SIZE_CLIP_L, // the left edge of an arrange clip: content loops under it
   DRAG_WIN_SIZE,
   // New in 0.14.0: the loop range of the ARRANGE view can be dragged (its middle
   // moves the range, its two ends resize it), and the knobs of the window are
   // turned by dragging up / down.
   DRAG_ARR_LOOP_BAND,
   DRAG_ARR_LOOP_EDGE,
   DRAG_VELOCITY,  // the velocity ratio knob: every note this plug-in sends
   DRAG_GAIN,      // the output gain knob of the built-in synth
   DRAG_SYN_BAR,   // the thumb of the mapped key list's scroll bar
   DRAG_SYN_SHAPE, // one shape parameter, grabbed at its number
   DRAG_SYN_LEVEL, // the level of one mapped key, grabbed at its number
   // new in 0.15.0: the band along the top edge of a note in the roll. Dragging it up or
   // down changes how hard that hit was struck - the resize gesture, reading as force.
   DRAG_NOTE_VEL,
   // new in 0.15.1: the left end of a note in the roll. Its right end stays where it is and
   // the start follows the pointer, so the same handle shape as the clip's left end.
   DRAG_NOTE_SIZE_L,
   // new in 0.15.2: the lists that got a scroll bar of their own - the NOTE MAP column
   // (rules first, presets underneath), the saved kits and the saved colour schemes. A bar
   // that only says "there is more below" without being holdable was no use at all.
   DRAG_MAP_BAR,
   DRAG_SYN_PRESET_BAR,
   DRAG_COL_PRESET_BAR,
   // new in 0.15.3: the list of one's own MIDI folders in the settings pop-up can grow longer
   // than the pop-up, so its bar is holdable like the others.
   DRAG_USER_BAR,
   // new in 0.16.0: the horizontal bar of the ARRANGE view. The view had a wheel gesture and
   // the END key, but no bar - so how far the material reached sideways was not on screen.
   DRAG_ARR_HBAR,
   // new in 0.16.3: the knob of the VIEWER. It works on the one arrange item the roll shows -
   // its velocity ratio - which is a different thing from the window's own knob above
   // (DRAG_VELOCITY), so it has a mode of its own. (The panning ratio of that item had a knob
   // and a mode of its own until 0.16.5.)
   DRAG_ITEM_VEL,

};

// What part of a note of the roll a point stands on. The body moves the note, its right end
// lengthens it, its left end (0.15.1) takes the start of the note along while the end stays
// put, and the band along its top edge takes it up / down in velocity.
enum NoteZone : int { NZ_NONE = 0, NZ_BODY, NZ_LEN, NZ_LEN_L, NZ_VEL_UP };

class Gui {
public:
   explicit Gui(Plugin *plugin);
   ~Gui();

   // ---- clap gui protocol -----------------------------------------------
   bool create(const char *api, bool is_floating);
   void destroy();
   bool setScale(double scale);
   bool getSize(uint32_t *width, uint32_t *height) const;
   bool canResize() const { return true; }
   bool getResizeHints(clap_gui_resize_hints_t *hints) const;
   bool adjustSize(uint32_t *width, uint32_t *height) const;
   bool setSize(uint32_t width, uint32_t height);
   bool setParent(void *parent_hwnd);
   bool setTransient(void *owner_hwnd);
   void suggestTitle(const char *title);
   bool show();
   bool hide();

   void invalidate();
   HWND hwnd() const { return _hwnd; }
   bool visible() const { return _hwnd != nullptr && IsWindowVisible(_hwnd) != FALSE; }

#if !defined(_WIN32)
   // ---- the hooks of the cocoa window layer (src/gui/gui_cocoa.mm) --------
   // The view AppKit draws is not part of this class, so the few things it has to ask for
   // are spelled out here: paint this frame, follow a new size, run one tick of the repaint
   // timer, say what the pointer should look like, and take or refuse a dropped file.
   void          platformPaint(void *cg_context, uint32_t px_w, uint32_t px_h);
   void          platformFrameChanged(double px_w, double px_h);
   void          platformTick();
   const wchar_t *platformCursor();
   bool          platformDrop(const std::wstring &file, POINT client_pt);
   DWORD         platformDropProbe(const std::wstring &file, POINT client_pt);
   // the pointer and the keyboard, as the view reports them
   void          platformMouseDown(POINT p, bool double_click);
   void          platformMouseMove(POINT p);
   void          platformMouseUp(POINT p);
   void          platformRightClick(POINT p);
   void          platformWheel(POINT p, short delta, UINT key_state);
   void          platformChar(WCHAR ch);
   void          platformKey(WPARAM key);
   // the pointer of a drag this view runs, and the button state of a live gesture
   POINT         platformLogicalOf(POINT physical) const { return toLogical(physical); }
#endif

private:
   // ---- window ----------------------------------------------------------
#if defined(_WIN32)
   static bool registerClass();
   static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
   LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
   void onCreate();
   void onDestroy();
#endif
   void onSize(int pw, int ph);
   // the pane sizes / scrolls / window size out of the project state, when a window is built
   bool prepareGeometry();
   // the client area of our window in the pixels of the platform (points on a Mac)
   bool clientPx(UINT *w, UINT *h) const;
   // one turn of the repaint timer: the hwnd timer and the cocoa one both end here
   void onRepaintTick();
   // the pointer that fits what is under it, spelled as a name the platform layer knows
   const wchar_t *cursorToken() const;
   bool ensureTarget();
   // the eight well known brushes of the scheme in use: paintAll() refuses to draw while
   // _c_bg is missing, so they have to be rebuilt whenever the colours change
   void makeWellKnownBrushes();
   void releaseTarget();
   void refreshDpi();
   void syncClientSize();     // adopt the real client rect of our window
   void rememberWindowSize(); // hand the size over to the plug-in state
   // the pane sizes and the window size into the project state, when the window goes away
   void rememberGeometryForState();
   bool ensureDropTarget();   // register the OLE drop target once we have a hwnd
   void layout();
   void paintAll();
   // the colours in use changed: the cached brushes belong to the old scheme
   void applyTheme();
   // which mouse pointer fits the element under it (a note that can be moved shows a
   // cross, the right end of one a left/right arrow, a row name an up/down arrow);
   // `fall_back` is what the caller had decided and what is kept for anything this
   // does not know about
   LPCWSTR cursorFor(const Elem &hit, POINT p, LPCWSTR fall_back) const;
   // the corner grip and the CLAP protocol both end up here
   bool requestWindowSize(double phys_w, double phys_h);
   void clampScrolls();

   // ---- panes (gui_panes.cpp) -------------------------------------------
   void paintToolbar(ID2D1RenderTarget *rt);
   void paintTree(ID2D1RenderTarget *rt);
   void drawNoteMap(ID2D1RenderTarget *rt); // the left pane in NOTE MAP mode
   void paintViewer(ID2D1RenderTarget *rt);
   void paintArrange(ID2D1RenderTarget *rt);
   void drawInfoLines(ID2D1RenderTarget *rt, const Rect &area, const MidiData &m, const std::wstring &path);
   void drawPianoRoll(ID2D1RenderTarget *rt, const Rect &area, const MidiData &m);
   // The VIEWER's bar ruler (0.16.3) and the knob of the one arrange item the roll
   // shows. The ruler is painted after the roll because it takes the roll's own mapping, and
   // `viewerPlayHeadBeat` answers with the beat of that axis that is sounding right now
   // (-1 = nothing of this pattern is).
   void   drawViewerRuler(ID2D1RenderTarget *rt, const Rect &ruler, const MidiData &m);
   void   drawViewerItemKnobs(ID2D1RenderTarget *rt, const Rect &area, const Clip *sc);
   double viewerPlayHeadBeat() const;
   void drawSplitHandles(ID2D1RenderTarget *rt);
   void drawSizeGrip(ID2D1RenderTarget *rt);
   void drawDragGhost(ID2D1RenderTarget *rt);
   // `tint` is the colour of a button that is lit on purpose instead of switched on: the
   // DRAG handle, which has to read as "press this and carry the file out of here". 0 keeps
   // the usual button colours (and the usual look of a button that cannot be pressed).
   void drawButton(ID2D1RenderTarget *rt, const Rect &r, const std::wstring &label, bool active,
                   bool enabled = true, uint32_t tint = 0);
   // the button row, the name field and the saved kits of the SYNTH pop-up (the upper
   // half is its knobs and its mapped key list)
   void drawSynthLowerHalf(ID2D1RenderTarget *rt, const Rect &p, const SynthPatch &kit);
   // A rotary control: the pointer is a line from the middle to the value, the arc
   // shows the range. Dragged up / down (the pointer goes the way the value does).
   void drawKnob(ID2D1RenderTarget *rt, const Rect &r, double value, double lo, double hi, bool enabled);
   void drawTriangle(ID2D1RenderTarget *rt, const Rect &r, bool filled, bool right = true,
                     float scale = 0.34f, ID2D1SolidColorBrush *ink = nullptr);

   void fillRect(ID2D1RenderTarget *rt, const Rect &r, ID2D1SolidColorBrush *b);
   void frameRect(ID2D1RenderTarget *rt, const Rect &r, ID2D1SolidColorBrush *b, float width = 1.0f);
   void text(ID2D1RenderTarget *rt, const std::wstring &s, IDWriteTextFormat *fmt, const Rect &r,
             ID2D1SolidColorBrush *brush);
   ID2D1SolidColorBrush *brushFor(ID2D1RenderTarget *rt, uint32_t rgba);
   void clearBrushCache();

   // ---- input (gui_input.cpp) -------------------------------------------
   const Elem *hitTest(int px, int py) const;
   POINT toLogical(POINT p) const;
   void onMouseDown(POINT p, bool double_click);
   void onMouseMove(POINT p);
   void onMouseUp(POINT p);
   void onWheel(POINT p, short delta, UINT key_state);
   void onChar(WCHAR ch);
   void onKey(WPARAM key);
   void addClipAtView(const std::wstring &path, const std::wstring &label);
   void browseForFolder();
   std::wstring pickFolderDialog(const wchar_t *title); // the shared folder browser
   void startDragOut();
   // A pinned status line (the full export path) stays on screen until the next
   // action replaces it; the ordinary notes expire after a few seconds.
   void setStatus(const std::wstring &status, bool pin = false);
   void toggleTreeNode(int node_index);
   void selectTreeRow(int node_index, bool open_viewer);
   void rememberExpanded();
   int  rowAt(float py) const;
    // actions bound to the toolbar buttons and to the keyboard shortcuts
    void actPlayStop();
    void actStop();
    void actSnapCycle();
    // the grid at one place of that circle: what a press of "snap" steps through, and what
    // its right-click menu lands on at once (0.16.2)
    void setSnapGridTo(int mode);
    void actLoopToggle();
    void actNoteOutToggle();
    void actAudioOutToggle();   // the built-in synth on / off (audio-out switch)
    void actTempoStep(double delta); // preview tempo: - / + (with the shift key x10)
    void actTempoSet(double bpm);    // 0 = follow the source file / the host
    void actTempoAuto();
    void actColor(int index);
    void actExportFolder();     // pick where DRAG / COPY write, kept in the ini
    void actRevealExport();     // show the last exported file in Explorer
    void actAddViewerClip();
    // the two placement buttons of the ARRANGE header: the library file the VIEWER
    // shows ("+ place") and a copy of the arrange item it shows ("+ copy")
    void actPlaceLibraryClip();
    void actCopyShownClip();
    // which content the play button arms: the pane the user clicked last
    void armPreviewSubject();
    // a double click on a .mid row of the LIBRARY pane hears that pattern (0.16.3)
    void actPlayLibraryPattern();
    // hearing one named pattern: the row's double click and the "Preview Play" command of
    // its menu both end here (0.16.4)
    void actPlayPath(const std::wstring &path, const std::wstring &label);
    // ---- what the play button arms, said out loud (0.15.2) ----------------
    // Two panes hold something that can be played, and pressing ▶ used to be the only moment
    // that said which one it took. The header word of the pane that owns the sound is now lit
    // in the scheme's `play subject` colour, and pressing either word hands the button to
    // that pane. -1 = follow the pane the pointer last touched (the way it has always been).
    int  playSubject() const; // 0 = the library file, 1 = the arrange view, -1 = nothing
    void actPlaySubject(int which); // a press on a pane's header word
    int  _play_pinned = -1; // -1 free, 0 = library, 1 = arrange
    void actDeleteSelected();
    void actSelectAll();
    void actMuteSelected();
    void actCutAtCursor(); // split the one selected clip at the insert marker
    void actNormalize();
   // ---- undo / redo of everything the ARRANGE area and the note editor change ----
   // A step is taken **before** a gesture (a drag, a delete, a placed item, a note edit), so
   // one press of "undo" gives back the picture the pointer went down on. The stacks live in
   // the plug-in: the arrangement is its data, and a project the host loads empties them.
   void pushArrangeHistory(const wchar_t *what);
   void actUndo();
   void actRedo();
   // the ARRANGE header's "bar 1", spelled "<<" since 0.16.0: the view and the insert marker
   // back to the beginning of the song
   void actGotoStart();
   // ... and the rest of that group: the cursor walking the snap grid one step at a time
   // ("<" / ">"), the view and the cursor carried to the last place an item sits (">>"), and
   // the ▶ that plays this view (the toolbar's ▶ plays whatever its subject is; this one is
   // the arrange view, said out loud).
   void actCursorStep(int dir); // -1 = "<", +1 = ">"
   void actGotoEnd();
   void actPlayArrange();
   // the grid step the ARRANGE view works on: one step of "<" / ">", and the width a loop
   // range has to keep before it means anything at all (0.16.0: a range thinner than that is
   // no range, and the loop setting goes off)
   double snapStep() const;
   // where a scroll bar drag puts the value (`want` is where the pointer stands), with `Shift`
   // travelling a quarter as far: the thumb walks from where the drag last left it instead of
   // jumping under the pointer
   double barTarget(double want, double room);

   // ---- the favourite patterns of the LIBRARY pane -----------------------
   // The star on a .mid row marks that pattern (kept in the settings ini), the star beside
   // the filter box shows nothing but the marked ones.
   void actFavToggle(int node);
   void actFavFilter();
    void actZoom(double factor);
    void actScrollTree(double delta);
    void actFilterClear(); // the cross in the filter box: the typed word goes away
    void selectFirstFileRow();
    double arrangeBeatAt(float px) const;
    float  arrangeXOfBeat(double beat) const;
    double barBeats() const;
    bool   ctrlDown() const;
    bool   shiftDown() const;

   // ---- library drag & drop (gui_input.cpp) -----------------------------
   // A press on a library file row (or on the viewer's piano roll) may become a
   // drag. While the pointer stays inside this window the drag is handled here by
   // ourselves, without OLE: that is what makes LIBRARY -> ARRANGE work in every
   // host. Only when the pointer leaves the window do we hand an OLE drag
   // (CF_HDROP) to the shell, which the DAW can then accept on its own track.
   bool dropFileAt(const std::wstring &path, const std::wstring &label, POINT logical_pt);
   bool acceptDropAt(POINT logical_pt) const;      // would a drop be taken here?
   DWORD dropProbe(const std::wstring &file, POINT client_pt); // may the drag land here?
   static bool dropThunk(void *ctx, const std::wstring &file, POINT client_pt);
   static DWORD dropProbeThunk(void *ctx, const std::wstring &file, POINT client_pt);
   void armDrag(POINT p, const std::wstring &path, const std::wstring &label);
   bool passedDragThreshold(POINT p) const;        // dpi aware
   bool insideWindow(POINT p) const;               // logical point inside our client
   void beginOleDrag();                            // hand the file to the shell
   // the DRAG icon: press arms it, the merged file is written once, then the
   // pointer carries it out (press, drag over the DAW, release there)
   void armDragOut(POINT p);
   void beginOleDragOut();
   // A host that cannot run OLE's modal drag loop (the loop is left at once, with
   // DRAGDROP_S_CONTINUE): the file rides with us, and the drop target of the window
   // the pointer came up over is asked directly.
   bool handOffFile(const std::wstring &file, POINT logical_pt, POINT screen_pt);
   void finishHandDragOut(POINT logical_pt);
   // Nothing took the file through OLE, so try the door a host has even with no OLE
   // drop target at all: the plain file message (WM_DROPFILES) at the window the
   // pointer came up over. `why` gets the sentence for the status line. Only called
   // when nothing took the file, so a working drop is never done twice.
   bool tryFileMessageDrop(POINT screen_pt, const std::wstring &file, std::wstring *why);
   // Who the drag is talking to: the CLAP host's name and vendor, the class of this
   // window, the dpi. The first lines of the drag log, so a report says where it came
   // from without the reader having to ask.
   std::wstring hostDescription() const;
   // a drag that did not reach the DAW still deserves a way in: the clipboard
   void offerClipboardFallback(const std::wstring &file, const std::wstring &why,
                               const char *why_kind = "refused");
   // the one line that says how the gesture ended (route, OLE code, effect, the window
   // that took the file, how many formats were asked for, the point handed) - the drag
   // log holds the same line, so a report can quote one line instead of a block
   void logDragResult();
   void endInternalDrag(POINT p);                  // the button came up in our window
   void clearDragState();
   void actDeleteClip(uint64_t id);

   // ---- clipboard, host sync, note map (gui_input.cpp) --------------------
   // The merged file goes to the clipboard: a host that refuses the drag can
   // still be pasted into, and this is the same file with the same formats.
   void actCopyMerged();
   void actHostToggle();      // HOST SYNC on / off
   void actMapTab(bool on);   // the left pane shows the tree or the map table
   void actMapAdd();
   void actMapClear();
   void actMapToggle(int row);
   void actMapDelete(int row);
   void actMapShift(int row, bool source_key, int semitones);
   std::wstring mapRuleLabel(int row) const;
   // typing a key straight into a rule (the wide middle of the row)
   void actMapKeyEdit(int row, int half); // half: 0 = source, 1 = target
   // "learn": the rule takes its keys from what is played on the input (the source first,
   // then the key it should sound as). A key that arrives while one of the two fields is
   // open is used the same way, without pressing anything.
   // Since 0.15.4 pressing the button only starts the listening - the rule itself is added
   // once a key has actually been detected on the input, so a learn press that never hears
   // a note leaves the table alone. A right click on the button offers "multiple learn",
   // which keeps listening after every rule; pressing the listening button ends that.
   void actMapLearn();
   void armMapLearn(bool multi);   // the same listening, with one mode chosen
   void stopMapLearn(const wchar_t *why);
   void openMapLearnMenu(float x, float y);
   void actMapLearnMenu(int item);
   void applyMapLearnedKey(int row, int half, int key);
   bool editMapKeyChar(WCHAR ch);
   void commitMapKeyEdit(bool cancel);
   // the presets: named map files in the preset folder
   void refreshMapPresets();
   void actMapNameEdit(bool on);
   bool editMapNameChar(WCHAR ch);
   void commitMapNameEdit(bool cancel);
   void actMapSavePreset();
   void actMapLoadPreset(int index);
   void actMapDeletePreset(int index);

   // ---- settings pop-up (gui_panes.cpp paints it, gui_input.cpp drives it) --
   // The folder commands (BROWSE / RESCAN / OUT FOLDER) and the two paths live
   // here; the paths are text boxes, so a folder can be typed in as well.
   void actSettings(bool on);
   void drawSettings(ID2D1RenderTarget *rt);
   void actSettingsField(int which); // 0 = library, 1 = export, 2 = user midi, 3 = scheme
   bool editSettingsChar(WCHAR ch);
   void commitSettingsField(bool cancel);
   void actSetRootBrowse();
   void actSetRootAuto();
   void actSetRescan();
   void actSetExportBrowse();
   void actSetExportTemp();
   void actSetExportReveal(); // show the export folder in Explorer
   void actSetUserBrowse();   // the user's own MIDI folders: BROWSE / ADD, one folder at a time
   void actSetUserAdd();      // the typed path joins the list of one's own folders
   void actSetUserRowDelete(int index);  // "x": that folder leaves the list
   void actSetUserRowShow(int index);    // that folder in Explorer
   void actSetUserRowName(int index);    // the branch name of that row: type one
   bool editUserChar(WCHAR ch);          // the name box of a row takes what is typed
   void commitUserNameEdit(bool cancel);
   void setUserFoldersEdit(const std::vector<UserFolder> &list); // one step of the list
   void addUserFolder(const std::wstring &path); // the path line appends one folder
   void actSetPresetReveal();
   void revealFolder(const std::wstring &dir, const wchar_t *what);

   // ---- the pop-up menus of this window (right click) ----------------------
   // Right-clicking a .mid row of the LIBRARY pane opens the commands of that one file;
   // right-clicking the "learn" button of the NOTE MAP table opens the ways it can listen;
   // right-clicking either "snap" button opens the grid it works on (0.16.2).
   // All of them are the same topmost layer: a click outside, Esc, or running one of the
   // commands takes the menu away again.
   void onRightClick(POINT p);
   void openContextMenu(int kind, int items, float x, float y);
   void closeContextMenu(const wchar_t *why);
   void actContextMenu(int item); // the command the press landed on
   void drawContextMenu(ID2D1RenderTarget *rt);
   std::wstring contextMenuLabel(int item) const;
   bool contextMenuOpen() const { return _menu_open; }
   // the library row's menu is one kind of that: it names the file it works on
   void openLibraryMenu(float x, float y, const std::wstring &path, const std::wstring &label, int node);
   void closeLibraryMenu(const wchar_t *why); // closes whatever is up, with the library's wording
   void actLibraryMenu(int item);
   bool libraryMenuOpen() const { return _menu_open && _menu_kind == MENU_LIBRARY; }
   // A knob answers a right click with its one command back to the untouched value (0.16.4).
   // `kind` / `index` say which control was asked - the same pair resetKnobToDefault works on.
   void openKnobMenu(int kind, int index, float x, float y);
   void actKnobMenu(int item);
   bool knobMenuOpen() const { return _menu_open && _menu_kind == MENU_KNOB; }
   // the words that name one turned control of this window, for a status line or a menu
   std::wstring knobName(int kind, int index) const;
   // A "snap" button answers a right click with the list that button cycles through, so the
   // grid can be picked at once. Pressing the button itself is untouched: it still steps one
   // place along the circle every time.
   void openSnapMenu(int kind, float x, float y);
   void actSnapMenu(int item);

   // ---- the colour scheme of the window (settings row + editor pop-up) ------
   // The scheme is a set of named colour slots (core/theme.h). The row in the
   // settings pop-up recalls one of the saved schemes; "colours..." opens the editor
   // where each slot can be cycled or stepped. The name of the scheme in use travels
   // with the project, the colours themselves stay in <name>.tmtheme.
   const Theme &theme() const { return _theme; }
   void        loadTheme();          // pull the scheme the project names into _theme
   void        applyThemeName(const std::wstring &name, bool announce);
   void        actThemeStep(int dir);      // "◀" / "▶": another saved scheme
   void        actThemeSave();             // write what is on screen as <name>.tmtheme
   void        actThemeReset();            // back to the built-in colours
   void        actThemeEdit(bool on);      // the colour editor pop-up
   void        actColourChipStep(int slot, int nth); // a chip: take that candidate (-1 = cycle)
   void        actColourStep(int slot, int dir);
   // "any colour...": the system colour picker for one slot, so the scheme is not limited
   // to the candidates this build suggests. The custom row of the picker is kept between
   // openings, so a chosen colour can be found again.
   void        actColourPick(int slot);
   void        actColourPreset(int index);
   void        actColourPresetDelete(int index);
   void        refreshThemePresets();      // re-read the scheme folder
   void        actThemePresetFolder();     // show the scheme folder in Explorer
   void        drawColours(ID2D1RenderTarget *rt);
   void        actThemeNameEdit(bool on);
   bool        editThemeNameChar(WCHAR ch);
   void        commitThemeNameEdit(bool cancel);

   // ---- the built-in synth (its knob in the toolbar, its pop-up) -----------
   void        actSynth(bool on);
   void        drawSynth(ID2D1RenderTarget *rt);
   void        actSynthKnob(int which, double value); // 0 gain, 1 tune, 2 decay, 3 tone
   void        actSynthAdd();                         // map one more key
   void        actSynthReset();                       // back to the standard kit
   void        actSynthRow(int index);                // select that mapped key
   void        actSynthStep(int index, int part);     // 0 key-, 1 key+, 2 sound-, 3 sound+, 4 lvl-, 5 lvl+
   // one parameter of the **sound** the selected key plays: gain, source (pitch / noise /
   // both), pitch, attack, release, pitch envelope, brightness, length. `dir` is -1 / +1;
   // 0 asks for the source to be cycled (only the "source" cell answers that).
   void        actSynthShape(int param, int dir);
   // the same parameters, taken by dragging their number: the value arrives as it is
   // on screen, so a drag can land anywhere in the range instead of stepping
   void        actSynthShapeSet(int param, double value);
   void        actSynthLevelSet(int index, double value);
   void        actSynthClearMap();              // every mapped key leaves the table
   // the kit's own answer for a key that was never given one (0.15.2): 0 / 1 step the sound,
   // 2 / 3 its level
   void        actSynthDefault(int part);
   void        actSynthRowDelete(int index);          // leave that key silent
   void        actSynthSavePreset();
   void        actSynthLoadPreset(int index);
   void        actSynthDeletePreset(int index);
   void        refreshSynthPresets();
   void        actSynthPresetFolder();
   void        actSynthNameEdit(bool on);
   bool        editSynthNameChar(WCHAR ch);
   void        commitSynthNameEdit(bool cancel);
   void        synthChanged();   // hand the edited patch to the plug-in / the synth
   double      synthGain() const;                     // the toolbar knob
   void        actSynthGain(double value);

   // ---- the `Global vel` knob of the outgoing MIDI (0.16.1) ---------------
   // The ratio this plug-in puts on **every** note it sends out. It is the window's, not one
   // item's: the sound source, the note output and the merged file of DRAG / COPY all answer to
   // it, and the settings ini remembers it for the next project. x100 % - what the files write -
   // is where it starts, and it reaches x0 % .. x400 % exactly as the VIEWER's own dial under its
   // roll does. (The panning dial that stood beside it until 0.16.5 is gone.)
   double      midiVelRatio() const;   // 0 .. 4 (x0 % .. x400 %), x100 % is the untouched value
   void        actMidiVel(double ratio);

   // ---- the `Clip vel` knob of the VIEWER: one arrange item (0.16.3) ------
   // What the roll shows, one item at a time: the strength of its hits, as a ratio centred on
   // 1.00 = untouched. It never reaches the library file, and it multiplies with the window's
   // own knob above - the item of a project saved with a ratio keeps it.
   double      itemVelScale() const;   // the shown item's velocity ratio
   void        actItemVel(double ratio);

   // ---- the bar ruler of the VIEWER (0.16.3) ------------------------------
   // The strip says which bar of the pattern is sounding, and a press there says 'play it
   // from here': the subject of the preview becomes what the roll shows, and its playhead goes
   // to the beat pointed at. `beat` is a beat of the roll's own axis - the pattern's beats -
   // and the arrange beat of an item is worked out from where that item stands.
   void        actViewerRulerPress(float px);
   // the beat the VIEWER's cursor stands on (its ruler), in the pattern's own beats
   double      viewerBeat() const;

   // ---- a double press takes a value back to its default (0.16.3) ---------
   // Every control whose value is set by a click & drag answers a double press with the value
   // it started life with: the middle of a dial (the velocity the file writes, the kit as wide
   // as it stands), the kit's own number for a shaped parameter, "auto" for the preview tempo.
   // The kind is what was pressed, `index` which knob of a group it was (-1 where it makes no
   // difference).
   void        resetKnobToDefault(ElemKind kind, int index);

   // ---- asking before a preset goes away (0.16.1) ------------------------
   // The x of a preset row - a note map, a built-in kit, a colour scheme - puts the question
   // in front of the window and waits for OK or Cancel, unless the settings row switched the
   // question off. Which preset is being asked about is remembered here, so the answer can
   // find the very row the pointer came from.
   void        askPresetDelete(int kind, int index); // a PresetKind, and the row of the list
   void        removePreset(int kind, int index);    // the removal itself, asked or not
   void        answerPresetDelete(bool ok);          // OK removes it, Cancel leaves it be
   void        drawConfirm(ID2D1RenderTarget *rt);
   std::wstring presetKindWord(int kind) const;      // "note map" / "kit" / "colour scheme"
   std::wstring presetNameOf(int kind, int index) const;

   // ---- the loop range of the ARRANGE view -------------------------------
   double      loopStart() const;
   double      loopEnd() const;
   bool        loopOn() const;
   // the arrange loop range (the toolbar LOOP switch keeps its own actLoopToggle)
   void        actArrangeLoopToggle();
   void        actLoopFromSelection();  // the range = the selected clips
   void        actLoopClear();
   void        setLoopRange(double from_beat, double to_beat, bool announce = true);
   // One step of a band drag: the pointer's beat, turned into the range relative to
   // where the drag was grabbed. Both the move and the release run through this, so a
   // host that swallows a move still ends with the range the pointer is standing on.
   void        applyLoopDrag(double beat_now);

   // ---- marquee selection / group move (gui_input.cpp) --------------------
   // Selects every clip whose painted rect crosses the rubber band.
   void marqueeSelect(bool keep_existing);

   // ---- the tempo read-out: scrub, and direct text entry ------------------
   void beginTempoEdit();
   void commitTempoEdit();
   void cancelTempoEdit();
   bool editTempoChar(WCHAR ch); // true when the character was taken

   // ---- the VIEWER piano roll: zoom, selection, note editing ---------------
   // The roll takes the whole pane; the note list it used to share it with is gone.
   // The key rows move in units of kRollKeyStep: the argument is how much row height to
   // add (negative = shorter), and the key the pointer stands on stays under the pointer.
   void rollZoom(double delta_px);      // the key rows: one pixel at a time (Alt + wheel)
   void rollZoomRowsBy(double factor);  // the key rows multiplied ("↕-" / "↕+" buttons)
   void rollRowsTo(double want_px);     // ... and the row height both of them land on
   double rollRowHeight() const;        // what one key row is worth right now, in pixels
   void rollZoomX(double factor);     // the beat axis up / down (buttons, Ctrl+wheel)
   // ---- the grid the notes snap to (the roll's own, see core/state.h) -----
   // On / off and which place on the beat. `rollGridStep()` is the width of one step in
   // beats: 0 when the grid is switched off, which is how a note can be placed anywhere.
   bool   rollSnapActive() const;
   double rollGridStep() const;
   void   actRollSnapToggle();  // "snap": the grid on / off
   void   actRollSnapStep(int dir); // "1/16": the next / previous place on the beat
   void actViewerFit();               // both axes back to "fits the pane"
   // ---- the notes the plug-in just heard on its input ----------------------
   // A key the host played (a DAW keyboard, an upstream MIDI effect) lights its row in the
   // VIEWER roll for about half a second and fades again: the roll shows what is sounding
   // right now, without a track view anywhere near it.
   void     drainHeardNotes(); // take what the plug-in heard since the last call
   bool     heardAlive() const;      // anything still lit: the window keeps repainting
   uint32_t heardTint(int key, unsigned long long now) const; // 0 = nothing lit
   // "edit" / "done". With a clip id the roll shows that clip's window of its
   // source (double-click a clip in the arrange area), otherwise the shown file.
   // Only an item placed in the ARRANGE area can be edited: the roll then shows
   // that clip's own note data (a private copy in memory). A library file is
   // never editable and never written to.
   void actViewerEdit(bool on, uint64_t clip_id = 0); // clip_id 0 = the one selected clip
   bool rollEditing() const { return _edit_clip != 0; }
   // ---- what the VIEWER shows -------------------------------------------
   // Selecting exactly one item in the ARRANGE area shows **that item** in the
   // VIEWER: the note data of that item (its own copy once it has one, and only
   // the window of the file the item actually plays). The library tree keeps its
   // own selection, and a press in the tree or in the roll says "show me this
   // file" again - so the display follows the place you last touched.
   const Clip *shownClip() const;      // null = the roll shows a library file
   void        viewerFollowsArrange(bool follow); // which pane a press landed in
   bool        viewerFollowsArrange() const { return _follow_arrange; }
   void actNoteAdd();                 // "+ note" at the insert position
   void actNoteDelete();              // "x note" for the selected notes
   void actKeyRow(int key);           // the key name: select that key + sound it
   // pressed on a key name and carried across the gutter: every row it passes sounds,
   // so a whole kit can be walked through without lifting the button
   void scrubKeyRow(POINT p);
   // The row geometry behind a press, in one log line: which key that pixel stands on,
   // how tall a row is and where the roll begins. The painter and the hit test read the
   // same numbers (RollGeo), so "the middle of that row belongs to that key" can be
   // checked from the outside - by tmharness, or by a log line in a real host -
   // instead of being taken on trust.
   void logRollRow(POINT p, int key);
   // one note heard on its own (the built-in synth + note-out, like a preview note)
   void soundKey(int key, int vel = 110, double seconds = 0.45);
   int  keyAtPoint(float py) const;   // the roll row at y, -1 outside
   // the beat under a point of the roll (0 when the roll is not painted)
   double rollBeatAt(float px) const;
   // the note under a point: -1 = none. `edge` comes back true when the point is
   // on one of the ends of the note (that drag changes its length, not its place).
   int  noteIndexAt(float px, float py, bool *edge = nullptr) const;
   // the same question with the answer spelled out: which part of that note the point stands
   // on - its body, its right end, its left end, or the velocity band along its top edge. That
   // band is only there when the note is tall enough to keep a grabbable middle (see
   // kNoteVelMinRow); the two length ends only when the note keeps a grabbable body.
   int  noteZoneAt(float px, float py, NoteZone *zone) const;
   void selectNotesInRect(float x0, float y0, float x1, float y1, bool add);
   void selectAllNotes();
   void clearNoteSelection();
   int  selectedNoteCount() const;
   // moves / re-lengthens the selection inside the shown content, then hands the
   // result to the plug-in (the file on disk is never written to).
   void moveNotesBy(double beats, int keys);
   void lengthenNotesBy(double beats);
   // ... or from the other end: the note keeps the end it has, its start follows the pointer.
   void trimNotesFromLeftBy(double beats);
   // ... and the force of the selected notes, taken from dragging the band along the top edge
   // of a note up / down. The step is in MIDI velocity (0 .. 127), the drag is in pixels.
   void setNotesVelocityBy(int dvel);
   void deleteSelectedNotes();
   void addNoteAt(double beat, int key);
   // what the roll shows: the shown file, or the clip window of it
   std::wstring rollPath() const;
   // the note data behind the roll: the clip's own copy while editing, else the
   // library file (read-only)
   std::shared_ptr<const MidiData> rollShownMidi() const;
   // an edit goes to the edited clip, never to the library file
   bool commitClipNotes(const MidiData &notes);
   // keeps the selection pointing at the same notes across a re-sort
   void remapSelection(const std::vector<Note> &wanted);
   void noteEditFailed(const std::wstring &why);




   // ---- data ------------------------------------------------------------
   Plugin *_plugin = nullptr;

   HWND _hwnd   = nullptr;
   HWND _parent = nullptr;
   // on Windows this stays empty; the cocoa build keeps the NSWindow of a floating panel
   // here (the view itself is what _hwnd points at)
   void *_platform = nullptr;
   bool _floating = false;
   bool _created  = false;
   std::wstring _title;

   ID2D1Factory          *_factory = nullptr;
   ID2D1HwndRenderTarget *_rt      = nullptr;
   IDWriteFactory        *_dwrite  = nullptr;
   IDWriteTextFormat     *_f_norm  = nullptr;
   IDWriteTextFormat     *_f_title = nullptr; // the tool's own name, top left
   IDWriteTextFormat     *_f_small = nullptr;
   IDWriteTextFormat     *_f_bold  = nullptr;
   IDWriteTextFormat     *_f_mono  = nullptr;

   double _scale = 1.0;
   UINT   _dpi   = 96;
   float  _w     = 1100.0f;
   float  _h     = 700.0f;

   Rect _rc_toolbar;
   Rect _rc_tree;
   Rect _rc_view;
   Rect _rc_arrange;

   float _tree_width     = 340.0f;
   float _arrange_height = 260.0f;

   std::vector<Elem> _elems;
   Elem     _hover;
   Elem     _pressed;
   DragMode _drag = DRAG_NONE;
   POINT    _press_pt{};
   POINT    _last_pt{};
   UINT     _mouse_keys = 0; // the key flags of the newest pointer message (`Shift` over a drag)
   double   _drag_orig_start = 0.0;
   double   _drag_orig_len   = 0.0;
   double   _drag_orig_beat  = 0.0;
   double   _drag_orig_size  = 0.0;
   double _drag_bar_max  = 0.0; // scroll bar dragging: reachable range
   double _drag_bar_grab = 0.0; // offset between the click and the thumb
   double _drag_bar_last = 0.0; // the value a bar drag stands at
   double _drag_bar_press = 0.0; // the value the press found: `Shift` walks a quarter from here

   double _insert_beat   = 0.0; // where the next clip lands
   bool   _rows_dirty    = true; // the tree rows must be recomputed
   unsigned long long _status_until = 0; // the status line expires

   // library drag & drop state
   std::wstring _drag_src_path;  // the library file under the drag
   std::wstring _drag_src_label; // its display name
   bool         _drag_pending = false; // the press may become a drag
   bool         _drag_moved   = false; // the drag threshold has been passed
   bool         _drag_out     = false; // the drag left the window (OLE took over)
   bool         _ole_drag     = false; // inside DoDragDrop right now
   POINT        _drag_start{};
   POINT        _drag_pt{};    // where the ghost is painted (logical)
   bool         _drop_hot   = false; // an OLE drag may be accepted at _drop_pt
   POINT        _drop_pt{};    // the OLE drag point (logical client)
   std::wstring _drop_file;    // the file path the running OLE drag offers
   double       _drop_beat    = 0.0; // the arrange beat under the OLE drag

   // the merged file the DRAG icon carries out to the DAW (press, drag, release).
   // The file is written when the button goes down so the drag can start the
   // moment the pointer passes the shell's drag threshold.
   std::wstring _drag_arm_file;
   // whether that file also went to the clipboard: while it is sitting there for a Ctrl+V,
   // the file has to stay on disk (see Plugin::forgetTempFile)
   bool         _drag_arm_on_clip = false;
   // true when OLE's modal drag loop could not run in this host: the file is carried
   // by hand and handed to the drop target of the window the pointer is let go over.
   bool _drag_manual = false;

   // marquee selection of the arrange area (logical client coordinates)
   bool  _marquee_active = false;
   POINT _marquee_from{};
   POINT _marquee_to{};
   bool  _marquee_add = false; // shift held: the band adds to the selection

   // group move: the clips that move together, with the beat each had at the press
   std::vector<uint64_t> _drag_ids;
   std::vector<double>   _drag_starts;
   bool                  _drag_group = false;

   // the left pane: false = the library tree, true = the note map editor
   bool   _map_tab       = false;
   double _map_scroll    = 0.0; // the note map table scrolls on its own
   double _map_max_scroll = 0.0; // filled while painting
   // ... and its bar can be held now (0.15.2): the bar was painted but carried
   // nothing, so a long column of rules and presets was only reachable with the wheel
   double _map_bar_grab  = 0.0;

   // a rule being re-typed (direct key entry), and the preset name field
   int          _map_edit_row   = -1; // -1 = no rule is being typed into
   int          _map_edit_half  = 0;  // 0 = the source key, 1 = the target key
   std::wstring _map_edit_text;
   // "learn": a rule that takes its keys from what is played on the input. `_map_listen` is
   // the state the button shows ("listening"); the row it fills and which half is wanted next
   // live beside it, with -1 meaning "no rule yet" - the rule of a listening press is only
   // made once a key has actually arrived (0.15.4). `_map_multi` is the "multiple learn"
   // answer: keep listening, and every further pair of keys makes another rule.
   // A typed-in field is armed the same way: while one of the two keys of a rule is open,
   // an incoming note fills it.
   bool         _map_listen     = false;
   bool         _map_multi      = false;
   int          _map_learn_row  = -1;
   int          _map_learn_half = 0;
   bool         _map_name_edit = false;
   std::wstring _map_name_text;      // the name typed for `save`
   std::vector<std::wstring> _map_presets; // the preset folder's contents
   bool                      _map_presets_known = false;

   // the settings pop-up: the folders, with the path of one of them being typed
   bool         _settings_open = false;
   int          _set_field     = -1; // 0 library, 1 export, 2 user midi, 3 scheme, -1 neither
   std::wstring _set_text;
   // ---- the list of one's own MIDI folders (0.15.3) -----------------------
   // The pop-up shows every folder the settings name, one row each: its branch name, its path,
   // an "x" and a "show". `_user_name_edit` is the row whose branch name is being typed
   // (a row index, -1 = none). The list scrolls on its own bar, like the saved kits and the
   // saved schemes do; a folder's path is not edited in place - take the row out and add the
   // other one.
   int          _user_name_edit = -1;
   std::wstring _user_name_text;
   double       _user_scroll     = 0.0;
   double       _user_max_scroll = 0.0;
   double       _user_rows_shown = 0.0;
   double       _user_bar_grab   = 0.0;
   bool         _set_scrubbed  = false; // the press was a drag, not a click

   // the pop-up menu on screen: which kind, how many commands, where it stands, and what
   // it works on (a library row's file / label / node for the library menu)
   bool         _menu_open = false;
   int          _menu_kind  = MENU_LIBRARY;
   int          _menu_items = 0;
   float        _menu_x    = 0.0f;
   float        _menu_y    = 0.0f;
   std::wstring _menu_path;
   std::wstring _menu_label;
   int          _menu_node = -1;
   int          _menu_elem = 0;  // the control a knob menu was opened for (an ElemKind)
   int          _menu_idx  = -1; // and which one of them (the SYNTH pop-up's knob number)

   // Two presses on the very same place, timed by this window itself. A host is free to hand
   // the second press over as a plain one and never send WM_LBUTTONDBLCLK, and then every
   // double-click feature of this plug-in would be dead inside that host (0.16.4) - the play
   // of a library row and the way back to a knob's untouched value above all. The pair is
   // noticed when the hand lets go, because a press that turns into a drag was never meant as
   // a second tap on the same thing.
   POINT _dbl_pt{};                    // the press before the one that is down
   DWORD _dbl_tick  = 0;
   POINT _down_pt{};                   // the press that is down
   DWORD _down_tick = 0;
   bool  _down_moved = false;
   bool  _dbl_pending = false;         // this press may still turn into a double click

   // the colour scheme in use, and the editor pop-up on top of the settings one
   Theme  _theme = standardTheme();
   // which scheme name _theme was built from: a project can name another one without the
   // window being touched (a host loaded a project), and the next paint notices
   std::wstring _theme_applied = L"Default";
   bool   _col_open          = false;
   bool   _col_name_edit     = false;
   std::wstring _col_name_text;
   std::vector<std::wstring> _col_presets; // the saved schemes
   bool                        _col_presets_known = false;
   // the "Define custom colors" row of the colour picker, kept for the life of the window
   COLORREF                    _col_custom[16] = {};
   // the saved schemes list scrolls on its own (0.15.2): as many schemes as a person collects
   // no longer leave the last ones out of reach
   double _col_preset_scroll     = 0.0;
   double _col_preset_max_scroll = 0.0;
   double _col_preset_rows_shown = 0.0;
   double _col_preset_bar_grab   = 0.0;

   // the built-in synth pop-up: the patch being edited, the selected key row and the
   // presets in the kit folder
   bool   _syn_open          = false;
   int    _syn_sel           = -1;   // the row (index into the mapped keys) that is lit
   double _syn_scroll        = 0.0;  // the mapped key list scrolls
   double _syn_max_scroll    = 0.0;  // filled while painting
   double _syn_rows_shown    = 0.0;  // how many rows fit: filled while painting
   // the scroll bar thumb, grabbed by the pointer: how far inside the thumb the press
   // landed, so the thumb does not jump away under it
   double _syn_bar_grab      = 0.0;
   // the saved kits list scrolls on its own (0.15.2): more kits than the panel has room for
   // used to leave the last ones out of reach altogether
   double _syn_preset_scroll     = 0.0;
   double _syn_preset_max_scroll = 0.0;
   double _syn_preset_rows_shown = 0.0;
   double _syn_preset_bar_grab   = 0.0;
   // a parameter grabbed at its number: which one, what it was worth, and where the
   // pointer was. The value comes back from the pixels, the way a knob's does.
   int    _syn_scrub_param   = -1;   // 0..7 = a shape parameter, -1 = none
   int    _syn_scrub_row     = -1;   // the row whose level is being dragged
   double _syn_scrub_value   = 0.0;
   double _syn_scrub_y       = 0.0;
   // Whether such a grab ever moved: a press that stays where it was landed is a click,
   // and a click on one of these numbers must still do what it did before the number
   // could be dragged (cycling "source", selecting the row).
   bool   _syn_scrub_moved   = false;
   bool   _syn_name_edit     = false;
   std::wstring _syn_name_text;
   std::vector<std::wstring> _syn_presets;
   bool                        _syn_presets_known = false;
   bool   _drag_gain         = false; // the gain knob of the toolbar was grabbed
   double _drag_gain_value   = 1.0;   // the value when the drag began
   double _drag_gain_y       = 0.0;

   // the velocity ratio knob of the toolbar (every note this plug-in sends)
   bool   _drag_vel          = false;
   double _drag_vel_value    = 1.0;
   double _drag_vel_y        = 0.0;

   // The knob of the VIEWER (0.16.3): the velocity ratio of the one
   // arrange item the roll shows. The id is taken at the press, so a long turn cannot end up
   // writing into another item if the selection changed underneath it.
   bool     _drag_item       = false; // the item's knob is being turned
   uint64_t _drag_item_id    = 0;
   double   _drag_item_value = 1.0;
   double   _drag_item_y     = 0.0;

   // Where the VIEWER's bar ruler was pressed (0.16.3), in the pattern's own beats: the mark
   // the strip draws, and the beat a ▶ there starts from. -1 = nobody pressed it yet, in
   // which case the strip marks the beginning of what the roll shows.
   double   _view_beat       = -1.0;

   // The question about a preset (0.16.1): which kind, which row, and the name as it was
   // read when the question was put - the list may be re-read while the panel stands.
   bool         _ask_open   = false;
   int          _ask_kind   = PRESET_MAP;
   int          _ask_index  = -1;
   std::wstring _ask_name;

   // the loop range of the ARRANGE view: what a drag grabbed and where it began
   int    _drag_loop         = 0; // 0 none, 1 the band, 2 the left end, 3 the right end
   double _drag_loop_a       = 0.0;
   double _drag_loop_b       = 0.0;
   bool   _loop_too_narrow   = false; // a band drag came under the grid step: the range goes off

   double _drag_loop_beat    = 0.0; // the beat the press was at
   bool   _loop_dirty        = false; // a drag moved the range: it has to be written

   // Where the last click landed: 0 = the library / map pane, 1 = the viewer,
   // 2 = the arrange area. The keyboard works on that pane, which is what makes
   // `Del` mean "the note I am looking at" while the roll is being edited.
   int _focus_pane = 2;

   // the tempo read-out is being typed into (direct text entry)
   bool         _tempo_edit = false;
   std::wstring _tempo_text;
   bool         _tempo_scrubbed = false; // the press turned into a scrub, not an edit

   double       _orig_w = 0.0; // window size when the grip drag started
   double       _orig_h = 0.0;
   double       _phys_w = 0.0; // last known client size, physical pixels
   double       _phys_h = 0.0;
   bool         _size_from_host  = false; // the host called set_size()
   bool         _scale_from_host = false; // the host called set_scale()


   std::wstring _filter;
   bool         _filter_active = false;
   // The favourite filter of the LIBRARY pane: the star beside the filter box. On means the
   // tree shows nothing but the patterns this user starred (the stars themselves live in the
   // settings ini, see core/settings.h).
   bool         _fav_only      = false;
   double       _tree_scroll   = 0.0;
   double       _view_scroll   = 0.0; // piano roll offset in logical pixels
   double       _view_max_scroll = 0.0;
   double       _view_key_px   = 0.0; // pixels per key row, 0 = fit the key range
   // Zooming out past "the file's own key range fits" widens what the roll shows to
   // the whole 128 key kit, and from there the rows can be squashed further (down to
   // kRollKeyMin). Without this the file's range was the floor: the roll could not
   // zoom out at all once every row of the pattern was on screen.
   bool         _view_all_keys = false;
   // The roll has two axes now: the beat axis can be zoomed as well, and a zoomed
   // roll scrolls sideways. 0 = "fit the pane", which is what a fresh file shows.
   double       _view_ppb        = 0.0; // pixels per beat, 0 = fit the shown content
   double       _view_hscroll    = 0.0; // the first beat drawn at the left edge
   double       _view_max_hscroll = 0.0; // filled while painting
   // ---- VIEWER roll: what is shown, what is selected, what is being edited --
   RollGeo                _roll{};   // filled by the painter, read by the input
   std::shared_ptr<const MidiData> _roll_midi; // the content the roll painted
   std::vector<uint8_t>   _note_sel; // one flag per note of _roll_midi
   uint64_t               _edit_clip = 0; // the arrange clip being edited (0 = none)
   std::wstring           _roll_key; // the path _note_sel was built for
   // The subject the VIEWER is showing right now: an arrange item (its id) or a
   // library file (id 0). `_follow_arrange` is set by a press inside the arrange
   // area and cleared by one in the library / the roll, and the roll starts fitted
   // whenever the subject changes.
   bool                   _follow_arrange = false;
   uint64_t               _shown_id   = 0;
   std::wstring           _shown_path;
   bool                   _band_active = false; // rubber band inside the roll
   POINT                  _band_from{};
   POINT                  _band_to{};
   bool                   _band_add = false; // shift held: the band adds
   int                    _drag_note   = -1; // the note a drag started on
   bool                   _drag_note_edge = false; // that drag lengthens it
   double                 _drag_note_beat = 0.0; // beat of the press
   int                    _drag_note_key  = 0;   // key of the press
   // a drag over the top / bottom band of a note: where the pointer went down, and what the
   // note was worth in velocity there. Every move is measured against those two.
   double                 _drag_note_y    = 0.0;
   int                    _drag_note_vel  = 0;
   // the velocity step a running drag already applied (a pointer that creeps by a pixel does
   // not ask for a new value, nor for a new note to sound)
   int                    _drag_last_vel  = 0;
   // a press on a key name that became a drag: the row it last sounded, so every
   // row it passes is heard exactly once
   int                    _drag_key_last  = -1;
   // the key a note move last sounded (a drag speaks only when the note arrives at
   // a new pitch, not on every pixel it travels)
   int                    _speak_key      = -1;
   // The content and the selection as they were when the drag began: every move
   // is applied to that snapshot, so a drag never accumulates its own steps.
   MidiData               _drag_base;
   std::vector<uint8_t>   _drag_base_sel;
   // how far the note(s) of a running move were pushed off that snapshot. Without it the
   // way back was lost: a delta of zero (the pointer is over the note's old place again)
   // used to be treated as "nothing happened" and threw the move away, so a note dragged up
   // could never be dragged back down onto its own row.
   double                 _drag_last_beat = 0.0;
   int                    _drag_last_key  = 0;
   bool                   _drag_stepped   = false;
   int                    _peek_key    = -1; // the key a click just sounded
   unsigned long long     _peek_until  = 0;
   // Every key the plug-in heard on its input, with the tick its light ends on: the VIEWER
   // row of a note the host played fades out again over kHeardFlashMs.
   unsigned long long     _heard_at[128] = {0};
   double       _arrange_scroll     = 0.0; // lane offset of the arrange body
   double       _arrange_max_scroll = 0.0; // filled while painting
   // the ARRANGE view's sideways reach: the largest view_beat the material allows with the
   // zoom on screen, filled while painting (0.16.0: the horizontal bar shows it and carries it)
   double       _arrange_max_hscroll = 0.0;

   std::vector<int> _rows;          // node indices of the visible tree rows
   std::wstring     _rows_filter;   // filter used for _rows
   // ... and the favourite filter those rows were built with. Only the **filter** rebuilds the
   // rows (pressing the star beside the filter box): marking or un-marking one pattern with the
   // filter on leaves the list as it stands, and with it off the list never depended on the
   // marks in the first place. That is what keeps the tree at its scroll position when a star
   // is clicked.
   bool             _rows_fav_only  = false;
   // ... and the marked patterns that filtered set was built with. Any other reason to lay the
   // rows out again (a selection, an expansion, a rescan) re-uses them, so a pattern starred or
   // un-starred after the filter was pressed cannot appear or disappear from under the pointer.
   std::vector<std::wstring> _rows_favs;
   size_t           _rows_tree_size = 0;
   int              _keep_node = -1; // keep this node on screen across a row rebuild
   double           _keep_off  = 0.0; // its offset inside the scroll area
   std::wstring _selected_path;
   std::wstring _status;

   bool  _need_paint   = true;
   bool  _paint_bailed = false; // the last paint could not draw at all (logged once)
   bool  _timer_on     = false;
   bool  _captured     = false;
   bool  _drop_ok      = false; // our IDropTarget is registered
   int   _drop_tries   = 0;
   POINT _last_mouse{};

   struct BrushEntry {
      uint32_t             rgba  = 0;
      ID2D1SolidColorBrush *brush = nullptr;
   };
   std::vector<BrushEntry> _brushes;

   ID2D1SolidColorBrush *_c_bg     = nullptr;
   ID2D1SolidColorBrush *_c_panel  = nullptr;
   ID2D1SolidColorBrush *_c_line   = nullptr;
   ID2D1SolidColorBrush *_c_text   = nullptr;
   ID2D1SolidColorBrush *_c_dim    = nullptr;
   ID2D1SolidColorBrush *_c_accent = nullptr;
   ID2D1SolidColorBrush *_c_play   = nullptr;
   ID2D1SolidColorBrush *_c_head   = nullptr;
};

} // namespace tmv

