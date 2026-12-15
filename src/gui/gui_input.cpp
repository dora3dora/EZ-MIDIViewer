// Mouse / keyboard handling. The painting code records the geometry of every
// widget into Gui::_elems while drawing; this file turns a point back into an
// action: hit test, click, drag, wheel and the keyboard shortcuts.
#include "gui/gui.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <commdlg.h> // ChooseColorW: any colour, not only the candidates of a slot
#include <windowsx.h>
#include "dnd/dnd.h"
#else
#include "dnd/dnd_cocoa.h" // the same door on a Mac: a dragging session and the pasteboard
#endif

#include "core/tree.h"
#include "plugin/plugin.h"
#include "port/os.h" // the folder panel, the colour panel, the file manager

namespace tmv {

// defined further down with the names of the elements: it says what a click landed on
const char *elemKindName(ElemKind kind);

// defined with the export commands: Explorer opens with this path, a file with its
// folder shown and the file itself selected
bool revealInExplorer(HWND owner, const std::wstring &target, std::wstring *error);

namespace {

std::wstring leafNameOf(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   return (sep == std::wstring::npos) ? path : path.substr(sep + 1);
}

std::wstring parentPathOf(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   return (sep == std::wstring::npos) ? std::wstring() : path.substr(0, sep);
}

// trims a typed path: the outer spaces and a trailing separator are noise, and an
// empty result means "leave the folder as it is"
std::wstring trimPathCopy(const std::wstring &in) {
   size_t a = 0, b = in.size();
   while (a < b && in[a] == L' ')
      ++a;
   while (b > a && in[b - 1] == L' ')
      --b;
   std::wstring out = in.substr(a, b - a);
   while (out.size() > 3 && (out.back() == L'\\' || out.back() == L'/'))
      out.pop_back(); // "D:\mididata\" -> "D:\mididata" (a bare root keeps its slash)
   return out;
}

std::wstring beatToString(double beat) {
   wchar_t buf[48];
   ezSwprintf(buf, 48, L"%.2f", beat);
   return buf;
}

} // namespace

// ------------------------------------------------------------------ geometry
// Priority of an element when several of them contain the same point. Without
// this, a pane background pushed after its children (the arrange body, the viewer
// roll) would shadow every widget inside it. The three pop-ups are ranked above the
// panes: the settings pop-up over the window, and the colour editor over the settings
// pop-up that opened it - while each is open, its elements are the only ones that can
// answer a click.
int elemRank(ElemKind kind) {
   switch (kind) {
      case EL_ARR_BODY:
      case EL_VIEW_BODY:
         return 0;
      case EL_TREE_ROW:
         return 1;
      case EL_ARR_RULER:
      case EL_VIEW_RULER:  // the VIEWER's bar strip (0.16.3): the press puts the cursor there
      case EL_FILTER:
         return 2;
      case EL_ARR_CLIP:
      case EL_TREE_TOGGLE:
         return 3;
      case EL_TREE_SCROLL:
      case EL_VIEW_SCROLL:
      case EL_ARR_SCROLL:
      case EL_ARR_HSCROLL: // the horizontal bar of the ARRANGE view (0.16.0)
      case EL_ARR_REMOVE:
      case EL_ARR_PLACE:   // the two placement buttons of the arrange header
      case EL_ARR_COPY:
      case EL_ARR_SELALL:
      case EL_ARR_MUTE:
      case EL_ARR_LOOP_TOGGLE: // the loop group of the same header
      case EL_ARR_LOOP_SET:
      case EL_ARR_LOOP_CLEAR:
      case EL_BTN_SYNTH:   // the synth group of the toolbar
      case EL_SYN_GAIN:
      case EL_MIDI_VEL_KNOB: // the knob of the outgoing MIDI, at the right hand edge of
                             // toolbar row 2 (0.16.1)
      case EL_VIEW_VEL_KNOB: // and the knob of the one arrange item the VIEWER shows (0.16.3)
      case EL_BTN_PLAY:
      case EL_BTN_STOP:
      case EL_BTN_SNAP:
      case EL_BTN_LOOP:
      case EL_BTN_OUT:
      case EL_BTN_DRAG:
      case EL_BTN_BROWSE:
      case EL_BTN_RESCAN:
      case EL_BTN_COLOR:
      case EL_BTN_AUDIO:
      case EL_BTN_TEMPO_DOWN:
      case EL_TEMPO_VALUE:
      case EL_BTN_TEMPO_UP:
      case EL_BTN_TEMPO_AUTO:
      case EL_BTN_EXPORT_PATH:
      case EL_BTN_EXPORT_FOLDER:
      case EL_BTN_COPY:
      case EL_BTN_HOST:
      case EL_BTN_SETTINGS:
      case EL_MAP_TAB:
      case EL_MAP_ADD:
      case EL_MAP_CLEAR:
      case EL_VIEW_HSCROLL:
      case EL_VIEW_KEYROW:
      case EL_VIEW_ZOOM_FIT:
      case EL_VIEW_ZOOM_IN:
      case EL_VIEW_ZOOM_OUT:
      case EL_VIEW_NOTE_ADD:
      case EL_VIEW_NOTE_DEL:
      case EL_VIEW_EDIT:
      case EL_VIEW_KEY_ZOOM_IN:  // the roll's own buttons for its vertical axis
      case EL_VIEW_KEY_ZOOM_OUT:
      // the toolbar's undo / redo pair, the grid buttons of the roll header, the ARRANGE
      // header's "bar 1", the star that filters the library and the header word of a pane:
      // all of them plain controls
      case EL_BTN_UNDO:
      case EL_BTN_REDO:
      case EL_ARR_START:
      // the transport row of the ARRANGE header (0.16.0): "<" / ">" step the cursor, ▶ plays
      // this view, ">>" carries the view to the end of the material
      case EL_ARR_STEP_LEFT:
      case EL_ARR_STEP_RIGHT:
      case EL_ARR_PLAY:
      case EL_ARR_GOTO_END:
      case EL_VIEW_SNAP:
      case EL_VIEW_SNAP_DIV:
      case EL_LIB_FAV_FILTER:
      case EL_PANE_HEAD: // "LIBRARY" / "ARRANGE": the press says what ▶ arms
         return 4;
      // The star at the end of a library row sits on top of that row: a click there marks
      // the pattern, it does not select or open it.
      case EL_TREE_FAV:
         return 5;
      case EL_MAP_ROW:
         return 2; // the row is the on / off switch: its buttons win over it
      case EL_MAP_SRC_DOWN:
      case EL_MAP_SRC_UP:
      case EL_MAP_DST_DOWN:
      case EL_MAP_DST_UP:
      case EL_MAP_DEL:
      case EL_MAP_SRC_TEXT:
      case EL_MAP_DST_TEXT:
      case EL_MAP_NAME_FIELD:
      case EL_MAP_SAVE:
      case EL_MAP_PRESET:
      case EL_MAP_PRESET_DEL:
      case EL_MAP_SWITCH:
      case EL_MAP_LEARN:
         return 5;
      // The bar of the note map column stands over the rows at the pane's right edge: it is
      // the one thing there the pointer is meant to hold (0.15.2).
      case EL_MAP_SCROLL:
         return 6;
      case EL_ARR_EDGE:
      case EL_ARR_CUT:
      case EL_ARR_EDGE_L:
      // The loop range sits in the ruler (rank 2) and is drawn over it: its band and
      // its two ends have to win over the ruler, the clips and the play head.
      case EL_ARR_LOOP_BAND:
      case EL_ARR_LOOP_EDGE_L:
      case EL_ARR_LOOP_EDGE_R:
         return 5;
      case EL_ARR_DELETE:
         return 6;
      // The notes of the roll and its key names sit above the pane background,
      // which covers the whole pane (rank 0) and would otherwise eat every click
      // that belongs to a note.
      case EL_VIEW_NOTE:
         return 3;
      case EL_SPLIT_X:
      case EL_SPLIT_Y:
         return 7;
      case EL_WIN_GRIP:
         return 8;
      // The settings pop-up lies over everything: while it is open its elements
      // are the only ones that may answer. The backdrop closes the pop-up, the
      // panel body swallows the clicks that are not on a control, and the controls
      // themselves win over both.
      case EL_SET_CLOSE:
      case EL_SYN_BACK:
         return 9;
      case EL_SET_PANEL:
      case EL_SYN_PANEL:
         return 10;
      case EL_SET_ROOT_FIELD:
      case EL_SET_EXPORT_FIELD:
      case EL_SET_USER_FIELD:
      case EL_SET_ROOT_BROWSE:
      case EL_SET_ROOT_CLEAR:
      case EL_SET_RESCAN:
      case EL_SET_EXPORT_BROWSE:
      case EL_SET_EXPORT_CLEAR:
      case EL_SET_USER_BROWSE:
      case EL_SET_PRESET_FOLDER:
      case EL_SET_EXPORT_REVEAL:
      case EL_SET_X:
      case EL_SET_THEME_NAME: // the colour scheme row of the settings pop-up
      case EL_SET_THEME_DOWN:
      case EL_SET_THEME_UP:
      case EL_SET_THEME_EDIT:
      case EL_SET_USER_ADD: // the list of one's own folders (0.15.3)
      case EL_SET_USER_ROW_NAME:
      case EL_SET_USER_ROW_DEL:
      case EL_SET_USER_ROW_SHOW:
      case EL_SET_CONFIRM: // the "ask before a preset goes" switch (0.16.1)
      case EL_SYN_ROW:        // the mapped key list and the saved kits of the synth
      case EL_SYN_PRESET:
         return 11;
      case EL_SYN_X:
      case EL_SYN_KNOB:
      case EL_SYN_ADD:
      case EL_SYN_RESET:
      case EL_SYN_ROW_DELETE:
      case EL_SYN_NOTE_DOWN:
      case EL_SYN_NOTE_UP:
      case EL_SYN_KIND_DOWN:
      case EL_SYN_KIND_UP:
      case EL_SYN_LEVEL_DOWN:
      case EL_SYN_LEVEL_UP:
      case EL_SYN_NAME_FIELD:
      case EL_SYN_SAVE:
      case EL_SYN_PRESET_DEL:
      case EL_SYN_PRESET_FOLDER:
      case EL_SYN_SCROLL:
      case EL_SYN_SHAPE:
      case EL_SYN_CLEAR_MAP:
      case EL_SYN_SCROLL_BAR:
      case EL_SYN_SHAPE_NUMBER:
      case EL_SYN_LEVEL_NUMBER:
      case EL_SYN_DEFAULT:      // the kit's answer for a key with nothing of its own
      case EL_SYN_PRESET_SCROLL: // the bar of the saved kits list
      case EL_SET_USER_SCROLL:   // the bar of the user midi folder list (0.15.3)
         return 12;
      // The colour editor sits on top of the settings pop-up that opened it.
      case EL_COL_BACK:
         return 13;
      case EL_COL_PANEL:
         return 14;
      case EL_COL_PRESET:
      case EL_COL_PRESET_SCROLL: // the bar of the saved schemes list (0.15.2)
         return 15;
      case EL_COL_X:
      case EL_COL_CHIP:
      case EL_COL_DOWN:
      case EL_COL_UP:
      case EL_COL_PRESET_DEL:
      case EL_COL_SAVE:
      case EL_COL_NAME_FIELD:
      case EL_COL_RESET:
      case EL_COL_PRESET_FOLDER:
      case EL_COL_PICK:
         return 16;
      // The pop-up menu of a library row is the top layer: while it is on screen only its
      // commands may answer, and the click that closes it is caught by its own backdrop.
      case EL_LIB_MENU_BACK:
         return 17;
      case EL_LIB_MENU_ITEM:
         return 18;
      // The question about a preset stands over every other layer, the pop-up whose row
      // asked included: while it is on screen, only its two answers can be pressed (0.16.1).
      case EL_CONFIRM_BACK:
         return 19;
      case EL_CONFIRM_PANEL:
         return 20;
      case EL_CONFIRM_OK:
      case EL_CONFIRM_CANCEL:
         return 21;
      default:
         return 2;
   }
}

const Elem *Gui::hitTest(int px, int py) const {
   const Elem *best      = nullptr;
   int         best_rank = -1;
   for (const Elem &e : _elems) {
      if (!e.r.contains(float(px), float(py)))
         continue;
      const int rank = elemRank(e.kind);
      if (rank >= best_rank) { // same rank: the element recorded later wins
         best_rank = rank;
         best      = &e;
      }
   }
   return best;
}

// ------------------------------------------------------------- the mouse pointer
// What the pointer promises about the thing underneath it. The VIEWER's roll is where
// this counts most: a note that can be moved shows a **cross**, the right end of a note a
// **left / right arrow** (a drag there lengthens it) and a key name an **up / down
// arrow** (the rows run that way, and holding the button walks along them). The knobs are
// turned up / down, the loop band of the ARRANGE ruler is resized sideways or moved in
// any direction, and every control a press can reach gets the hand. A roll that is not
// being edited keeps the plain arrow: a library file has nothing to promise.
LPCWSTR Gui::cursorFor(const Elem &hit, POINT p, LPCWSTR fall_back) const {
   switch (hit.kind) {
      case EL_VIEW_NOTE: {
         if (!rollEditing())
            return fall_back; // read-only: no move to announce
         NoteZone    zone = NZ_NONE;
         const int   i    = noteZoneAt(float(p.x), float(p.y), &zone);
         if (i < 0)
            return fall_back;
         // the gestures a note offers: its body moves it (a cross), either end lengthens it
         // (left / right - the right end takes the end along, the left end the start), and the
         // band along its top edge takes the force of the hit up or down (up / down - the same
         // direction the drag goes)
         if (zone == NZ_LEN || zone == NZ_LEN_L)
            return IDC_SIZEWE;
         if (zone == NZ_VEL_UP)
            return IDC_SIZENS;
         return IDC_CROSS;
      }
      // Both ends of an arrange clip are pulled sideways: the right one changes the length,
      // the hatched left one makes the clip longer the other way with the source looping
      // under it. The pointer says which of them the press will catch.
      case EL_ARR_EDGE:
      case EL_ARR_EDGE_L:
      case EL_ARR_HSCROLL: // the ARRANGE view's bar: its thumb runs sideways (0.16.0)
         return IDC_SIZEWE;
      case EL_BTN_UNDO:
      case EL_BTN_REDO:
      case EL_ARR_START:
      case EL_ARR_STEP_LEFT: // the ARRANGE header's own transport row (0.16.0)
      case EL_ARR_STEP_RIGHT:
      case EL_ARR_PLAY:
      case EL_ARR_GOTO_END:
      case EL_BTN_SNAP:     // the snap grid, at the head of the ARRANGE header now
      case EL_VIEW_SNAP:
      case EL_VIEW_SNAP_DIV:
      case EL_TREE_FAV:      // the star of a pattern: one click marks it
      case EL_LIB_FAV_FILTER:
      case EL_PANE_HEAD: // "LIBRARY" / "ARRANGE": a press hands the play button to that pane
         return IDC_HAND;
      case EL_VIEW_KEYROW:
         return IDC_SIZENS; // the rows run up and down, and a held button walks them
      case EL_ARR_LOOP_EDGE_L:
      case EL_ARR_LOOP_EDGE_R:
         return IDC_SIZEWE; // a drag gives the loop range another width
      case EL_ARR_LOOP_BAND:
         return IDC_SIZEALL; // a drag carries the whole range along
      case EL_SYN_GAIN:
      case EL_SYN_KNOB:
      case EL_MIDI_VEL_KNOB: // the knob of the outgoing MIDI (0.16.1)
      case EL_VIEW_VEL_KNOB: // and the one of the arrange item the VIEWER shows (0.16.3)
      case EL_SYN_SHAPE_NUMBER:
      case EL_SYN_LEVEL_NUMBER:
         return IDC_SIZENS; // a knob, and every number a knob can be dragged over
      case EL_SYN_SCROLL_BAR:
      case EL_SYN_PRESET_SCROLL: // the bars of the lists: their thumbs run up / down
      case EL_COL_PRESET_SCROLL:
      case EL_MAP_SCROLL:
         return IDC_SIZENS; // the thumb of a list's scroll bar runs up / down
      // Everything else a press reaches: the hand, so the difference against a caption
      // that does nothing at all is visible without reading it.
      case EL_ARR_CUT:
      case EL_ARR_LOOP_TOGGLE:
      case EL_ARR_LOOP_SET:
      case EL_ARR_LOOP_CLEAR:
      case EL_BTN_SYNTH:
      case EL_SYN_X:
      case EL_SYN_ADD:
      case EL_SYN_RESET:
      case EL_SYN_CLEAR_MAP:
      case EL_SYN_ROW:
      case EL_SYN_ROW_DELETE:
      case EL_SYN_NOTE_DOWN:
      case EL_SYN_NOTE_UP:
      case EL_SYN_KIND_DOWN:
      case EL_SYN_KIND_UP:
      case EL_SYN_LEVEL_DOWN:
      case EL_SYN_LEVEL_UP:
      case EL_SYN_NAME_FIELD:
      case EL_SYN_SAVE:
      case EL_SYN_PRESET:
      case EL_SYN_PRESET_DEL:
      case EL_SYN_PRESET_FOLDER:
      case EL_SYN_SHAPE:
      case EL_SYN_DEFAULT: // the kit's answer for a key with nothing of its own
      case EL_SET_THEME_NAME:
      case EL_SET_THEME_DOWN:
      case EL_SET_THEME_UP:
      case EL_SET_THEME_EDIT:
      case EL_COL_X:
      case EL_COL_CHIP:
      case EL_COL_DOWN:
      case EL_COL_UP:
      case EL_COL_PICK:
      case EL_COL_PRESET:
      case EL_COL_PRESET_DEL:
      case EL_COL_SAVE:
      case EL_COL_NAME_FIELD:
      case EL_COL_RESET:
      case EL_COL_PRESET_FOLDER:
      case EL_VIEW_ZOOM_FIT:
      case EL_VIEW_ZOOM_IN:
      case EL_VIEW_ZOOM_OUT:
      case EL_VIEW_KEY_ZOOM_IN:
      case EL_VIEW_KEY_ZOOM_OUT:
      case EL_VIEW_NOTE_ADD:
      case EL_VIEW_NOTE_DEL:
      case EL_VIEW_EDIT:
      case EL_MAP_TAB:
      case EL_MAP_ADD:
      case EL_MAP_CLEAR:
      case EL_MAP_LEARN: // "learn" / "listening": a press, and a right click for its menu
      case EL_MAP_ROW:
      case EL_MAP_SWITCH:
      case EL_MAP_SRC_DOWN:
      case EL_MAP_SRC_UP:
      case EL_MAP_DST_DOWN:
      case EL_MAP_DST_UP:
      case EL_MAP_DEL:
      case EL_MAP_SRC_TEXT:
      case EL_MAP_DST_TEXT:
      case EL_MAP_NAME_FIELD:
      case EL_MAP_SAVE:
      case EL_MAP_PRESET:
      case EL_MAP_PRESET_DEL:
      case EL_SET_CONFIRM: // ask first / at once (0.16.1)
      case EL_CONFIRM_OK:  // the two answers of the question about a preset
      case EL_CONFIRM_CANCEL:
      case EL_SET_X:
      case EL_SET_ROOT_FIELD:
      case EL_SET_ROOT_BROWSE:
      case EL_SET_ROOT_CLEAR:
      case EL_SET_RESCAN:
      case EL_SET_EXPORT_FIELD:
      case EL_SET_EXPORT_BROWSE:
      case EL_SET_EXPORT_CLEAR:
      case EL_SET_USER_FIELD:
      case EL_SET_USER_BROWSE:
      case EL_SET_USER_ADD:
      case EL_SET_USER_ROW_NAME:
      case EL_SET_USER_ROW_DEL:
      case EL_SET_USER_ROW_SHOW:
      case EL_SET_USER_SCROLL:   // the bar of that list is holdable
      case EL_LIB_MENU_ITEM:   // the commands of the menu a library row opens
      case EL_SET_PRESET_FOLDER:
      case EL_SET_EXPORT_REVEAL:
      case EL_BTN_SETTINGS:
      case EL_BTN_HOST:
      case EL_BTN_COPY:
      case EL_BTN_EXPORT_PATH:
      case EL_BTN_EXPORT_FOLDER:
      case EL_FILTER:
      case EL_FILTER_CLEAR:
      case EL_TEMPO_VALUE:
         return IDC_HAND;
      case EL_SYN_BACK: // a click outside the panel closes it
      case EL_COL_BACK:
      case EL_SET_CLOSE:
         return IDC_HAND;
      case EL_SYN_PANEL: // the body of a pop-up: nothing here answers
      case EL_COL_PANEL:
      case EL_SET_PANEL:
         return IDC_ARROW;
      default:
         return fall_back;
   }
}

double Gui::barBeats() const {
   const int num = _plugin->transport().tsigNum();
   const int den = _plugin->transport().tsigDenom();
   if (num > 0 && den > 0)
      return double(num) * 4.0 / double(den);
   return 4.0;
}

float Gui::arrangeXOfBeat(double beat) const {
   const Arrangement &arr = _plugin->state().arrangement;
   return _rc_arrange.x + float(beat - arr.view_beat) * float(arr.px_per_beat);
}

double Gui::arrangeBeatAt(float px) const {
   const Arrangement &arr = _plugin->state().arrangement;
   if (arr.px_per_beat <= 0.0)
      return arr.view_beat;
   return arr.view_beat + (double(px) - double(_rc_arrange.x)) / double(arr.px_per_beat);
}

// the visible row index (0 based inside _rows) under a logical y coordinate.
// In NOTE MAP mode the pane holds the map table, not the tree: no row there.
int Gui::rowAt(float py) const {
   if (_map_tab)
      return -1;
   const float rows_top = treeRowsTop(_rc_tree);
   if (py < rows_top || _rows.empty())
      return -1;
   const double offset = double(py) - double(rows_top) + _tree_scroll;
   const int    row    = int(std::floor(offset / double(kRowH)));
   if (row < 0 || size_t(row) >= _rows.size())
      return -1;
   return row;
}

bool Gui::ctrlDown() const {
   // The key flags the host carries on the pointer message are the dependable reading: while a
   // drag runs the host keeps the keyboard focus, so this queue can hold no `WM_KEYDOWN` for the
   // key the player is holding. `GetKeyState` stays for the hosts that do pass the key on.
   return (_mouse_keys & MK_CONTROL) != 0 || (GetKeyState(VK_CONTROL) & 0x8000) != 0;
}
bool Gui::shiftDown() const { return (_mouse_keys & MK_SHIFT) != 0 || (GetKeyState(VK_SHIFT) & 0x8000) != 0; }

void Gui::setStatus(const std::wstring &status, bool pin) {
   _status = status;
   // A pinned line - the full path of an exported file - stays on screen until the
   // next action replaces it, an ordinary note expires after a few seconds.
   _status_until = pin ? ~0ull : GetTickCount64() + 6000;
   invalidate();
}

// ------------------------------------------------------------------ tree rows
void Gui::rememberExpanded() {
   std::lock_guard<std::mutex> lk(_plugin->treeMutex());
   std::vector<std::wstring>  &out = _plugin->stateRef().expanded;
   out.clear();
   collectExpanded(_plugin->tree(), out);
   _plugin->markDirty();
}

void Gui::toggleTreeNode(int node_index) {
   if (node_index < 0)
      return;
   {
      std::lock_guard<std::mutex> lk(_plugin->treeMutex());
      const TreeSnapshot         &tree = _plugin->tree();
      if (size_t(node_index) >= tree.nodes.size())
         return;
      TNode &n = const_cast<TNode &>(tree.nodes[size_t(node_index)]);
      if (!n.isFolder())
         return;
      n.expanded = !n.expanded;
   }
   _keep_node  = node_index; // stay put: the row must not jump after a rebuild
   _rows_dirty = true;
   rememberExpanded();
   invalidate();
}

void Gui::selectTreeRow(int node_index, bool open_viewer) {
   if (node_index < 0)
      return;
   // the library pane is the one being used now (by click or by the arrow keys), so
   // the play button will take the file that is selected here - and a play subject
   // pinned by a header word is loosened by this, the same as by any press in a pane
   _focus_pane  = 0;
   _play_pinned = -1;

   std::wstring path;
   std::wstring label;
   int          kind     = T_FOLDER;
   int          midis    = 0;
   int          sections = 0;
   {
      std::lock_guard<std::mutex> lk(_plugin->treeMutex());
      const TreeSnapshot         &tree = _plugin->tree();
      if (size_t(node_index) >= tree.nodes.size())
         return;
      const TNode &n = tree.nodes[size_t(node_index)];
      path           = n.path;
      label          = n.word(); // an empty row is still a row a menu has to name
      kind           = n.kind;
      midis          = n.midi_count;
      sections       = n.section_count;
   }

   if (kind == T_MIDI) {
      if (open_viewer)
         _plugin->setViewerPath(path);
      _plugin->stateRef().selected_path = path;
      _selected_path                    = path;

      // a press on a file row may become a drag into the arrange area or out to
      // the DAW, so the row is remembered as the drag source
      _drag_src_path  = path;
      _drag_src_label = label;
      _plugin->log(CLAP_LOG_INFO, "gui: library row: %s (%d .mid in the folder it stands in)",
                   utf8FromWide(path).c_str(), midis);
      // While the ARRANGE view sounds, that pattern is only shown: the plug-in keeps the
      // preview with the arrangement, and saying so is what explains why nothing new started.
      if (_plugin->previewPlaying() && _plugin->previewSource() == PreviewSource::Arrangement)
         setStatus(L"the arrange view is playing - the pattern is shown in the VIEWER only, it does not take over the preview");
   } else if (kind == T_FOLDER) {
      toggleTreeNode(node_index);
      // what the branch holds, in words: the library's sections are rows of their own,
      // and a branch with nothing inside says that too
      wchar_t buf[180];
      ezSwprintf(buf, 180, L"%ls: %d .mid, %d section", label.c_str(), midis, sections);
      setStatus(buf);
      _plugin->log(CLAP_LOG_INFO, "gui: library folder %s: %d .mid, %d section", utf8FromWide(path).c_str(), midis,
                   sections);
   } else {
      // A library section: the folder carries the `header` file and nothing else, so it
      // announces a set of patterns without holding one itself. It is shown in the accent
      // colour, it has no triangle to open, and nothing here can be played or dragged.
      wchar_t buf[220];
      ezSwprintf(buf, 220, L"%ls - a library section: no .mid of its own, nothing to play, place or drag here",
                    label.c_str());
      setStatus(buf);
      _plugin->log(CLAP_LOG_INFO, "gui: library section row: %s", utf8FromWide(path).c_str());
   }
   _rows_dirty = true;
   invalidate();
}

void Gui::selectFirstFileRow() {
   int target = -1;
   {
      std::lock_guard<std::mutex> lk(_plugin->treeMutex());
      const TreeSnapshot         &tree = _plugin->tree();
      for (int node : _rows) {
         if (size_t(node) < tree.nodes.size() && tree.nodes[size_t(node)].isMidi()) {
            target = node;
            break;
         }
      }
   }
   if (target >= 0)
      selectTreeRow(target, true); // must run without the tree lock held
   else
      setStatus(L"nothing matches the filter");
}

// ------------------------------------------------------------------ the pop-up menus
// Three menus can stand on top of this window: the commands of one library row, the two ways
// the note map's "learn" button can listen, and the grid a "snap" button works on. All of them
// are the same layer - painted last, their elements outrank the panes, and the first click that
// is not one of their own commands (or Esc) takes the menu away again - so they share their
// state and their handling here.
void Gui::openContextMenu(int kind, int items, float x, float y) {
   _menu_open  = true;
   _menu_kind  = kind;
   _menu_items = items;
   _menu_x     = x;
   _menu_y     = y;
   if (_hwnd)
      SetFocus(_hwnd); // Esc has to reach us while the menu is up
   invalidate();
}

// the text of one command of the menu that stands on the screen
std::wstring Gui::contextMenuLabel(int item) const {
   if (_menu_kind == MENU_MAP_LEARN)
      return mapLearnMenuLabel(item);
   if (_menu_kind == MENU_ARR_SNAP || _menu_kind == MENU_VIEW_SNAP)
      return snapMenuLabel(_menu_kind, item);
   if (_menu_kind == MENU_KNOB)
      return knobMenuLabel(item);
   return libraryMenuLabel(item, item == LIB_MENU_FAV && _plugin && _plugin->isFavourite(_menu_path));
}

// what the menu on screen is called in a log line
const char *menuKindWord(int kind) {
   switch (kind) {
      case MENU_MAP_LEARN:
         return "note map learn";
      case MENU_ARR_SNAP:
         return "arrange snap";
      case MENU_VIEW_SNAP:
         return "viewer snap";
      case MENU_KNOB:
         return "knob";
      default:
         return "library";
   }
}

void Gui::closeContextMenu(const wchar_t *why) {
   if (!_menu_open)
      return;
   const int kind = _menu_kind;
   _menu_open  = false;
   _menu_kind  = MENU_LIBRARY;
   _menu_items = 0;
   _menu_node  = -1;
   _menu_path.clear();
   _menu_label.clear();
   if (why && *why) {
      setStatus(why);
      const std::string note = utf8FromWide(std::wstring(why));
      // the library's wording stays exactly as it was: the host notes and the tests quote it
      if (kind == MENU_LIBRARY)
         _plugin->log(CLAP_LOG_INFO, "gui: library menu closed (%s)", note.c_str());
      else
         _plugin->log(CLAP_LOG_INFO, "gui: the %s menu closed (%s)", menuKindWord(kind), note.c_str());
   }
   invalidate();
}

// Right-clicking a .mid row opens a small menu at the pointer: the commands that work on
// that one file. The row is selected when the menu opens, so what the menu offers and what
// the VIEWER shows are always the same pattern.
void Gui::openLibraryMenu(float x, float y, const std::wstring &path, const std::wstring &label, int node) {
   openContextMenu(MENU_LIBRARY, int(LIB_MENU_COUNT), x, y);
   _menu_path  = path;
   _menu_label = label;
   _menu_node  = node;
   setStatus(L"menu: " + label);
   _plugin->log(CLAP_LOG_INFO, "gui: library menu opened for %s", utf8FromWide(path).c_str());
   invalidate();
}

void Gui::closeLibraryMenu(const wchar_t *why) { closeContextMenu(why); }

// the command the press (or Esc / Enter) chose, handed to the menu that is open
void Gui::actContextMenu(int item) {
   if (_menu_kind == MENU_MAP_LEARN) {
      closeContextMenu(nullptr);
      actMapLearnMenu(item);
      return;
   }
   if (_menu_kind == MENU_ARR_SNAP || _menu_kind == MENU_VIEW_SNAP) {
      // actSnapMenu reads _menu_kind, so the menu stays recorded while it works
      actSnapMenu(item);
      closeContextMenu(nullptr);
      return;
   }
   if (_menu_kind == MENU_KNOB) {
      // actKnobMenu reads _menu_elem / _menu_idx, so the asked control stays recorded
      actKnobMenu(item);
      closeContextMenu(nullptr);
      return;
   }
   actLibraryMenu(item);
}

void Gui::actLibraryMenu(int item) {
   const std::wstring path  = _menu_path;
   const std::wstring label = _menu_label;
   closeLibraryMenu(nullptr);

   if (path.empty())
      return;

   // "Preview Play" (0.16.4): the menu is where one looks for what can be done with a file,
   // and hearing it is the first of those. The row's double click does the same thing.
   if (item == LIB_MENU_PLAY) {
      actPlayPath(path, label);
      return;
   }

   // The star of a pattern can be set from its menu as well as from the row itself - the row
   // is often narrow, and the menu is where one looks for "what can be done with this file".
   if (item == LIB_MENU_FAV) {
      const bool marked = _plugin->toggleFavourite(path);
      // no row rebuild: the mark of the row is read while it is painted, and the tree keeps the
      // place it was scrolled to (see actFavToggle)
      setStatus(marked ? L"starred " + label + L" - the star beside the filter box shows these only"
                       : L"un-starred " + label + L" - "
                             + std::to_wstring(int(_plugin->favourites().size())) + L" still starred");
      invalidate();
      return;
   }
   if (item != LIB_MENU_REVEAL)
      return;

   // Explorer opens with the folder that holds the pattern, the file itself selected -
   // the same way a file is picked out in Explorer from inside a DAW.
   std::wstring err;
   const bool   shown = revealInExplorer(_hwnd, path, &err);
   setStatus(shown ? L"showing " + label + L" in Explorer" : L"Explorer refused to open that path", shown);
   _plugin->log(CLAP_LOG_INFO, "gui: library menu open in explorer: %s -> %s%s", utf8FromWide(path).c_str(),
                shown ? "shown" : "refused", shown ? "" : (", " + utf8FromWide(err)).c_str());
}

// --------------------------------------------------- the menu of a turned control
// The words a knob goes by, in a status line or in the menu its right click opens. The four
// of the SYNTH pop-up are named the way the pop-up writes them underneath.
std::wstring Gui::knobName(int kind, int index) const {
   switch (kind) {
      case EL_SYN_GAIN:
         return std::wstring(L"the built-in sound source's output gain");
      case EL_SYN_KNOB: {
         static const wchar_t *const names[4] = {L"output gain", L"pitch", L"length", L"brightness"};
         return std::wstring(L"the sound source's ")
                + (index >= 0 && index < 4 ? names[index] : L"knob");
      }
      case EL_MIDI_VEL_KNOB:
         return std::wstring(L"the window's `Global vel` - the strength of every note this plug-in sends");
      case EL_VIEW_VEL_KNOB:
         return std::wstring(L"the `Clip vel` of this arrange item");
      case EL_TEMPO_VALUE:
         return std::wstring(L"the preview tempo");
      case EL_SYN_SHAPE_NUMBER:
         return std::wstring(L"the ") + synthShapeLabel(index) + L" of the selected sound";
      case EL_SYN_LEVEL_NUMBER:
         return std::wstring(L"the level of a key of the kit");
      default:
         return std::wstring(L"this control");
   }
}

void Gui::openKnobMenu(int kind, int index, float x, float y) {
   openContextMenu(MENU_KNOB, int(KNOB_MENU_COUNT), x, y);
   _menu_elem = kind;
   _menu_idx  = index;
   setStatus(L"menu: " + knobName(kind, index));
   _plugin->log(CLAP_LOG_INFO, "gui: the knob menu opened for %s",
                utf8FromWide(knobName(kind, index)).c_str());
   invalidate();
}

void Gui::actKnobMenu(int item) {
   if (item != KNOB_MENU_DEFAULT)
      return;
   resetKnobToDefault(ElemKind(_menu_elem), _menu_idx);
}

// Which elements of this window are set by clicking and dragging - the ones that answer a
// right click with their way back. The numbers of the shaped sound and of a key's level are
// typed or stepped, and both have an untouched value of their own, so they ask as well.
static bool isTurnedControl(ElemKind kind) {
   switch (kind) {
      case EL_SYN_GAIN:
      case EL_SYN_KNOB:
      case EL_MIDI_VEL_KNOB:
      case EL_VIEW_VEL_KNOB:
      case EL_TEMPO_VALUE:
      case EL_SYN_SHAPE_NUMBER:
      case EL_SYN_LEVEL_NUMBER:
         return true;
      default:
         return false;
   }
}

// Which elements have their pair of plain presses rebuilt here (0.16.4): the library row that
// is heard with two taps. Nothing else - a knob or a note control that is pressed twice with a
// few pixels of the pointer in between has to stay the drag it was meant to be, and those
// controls have their way back in the menu a right click opens.
static bool answersDoublePress(ElemKind kind) {
   return kind == EL_TREE_ROW;
}

// The very same place: six physical pixels, whichever way the window is scaled - what Windows
// itself asks for before it calls two presses one double click.
static bool samePlace(POINT a, POINT b, double scale) {
   const double s  = scale > 0.0 ? scale : 1.0;
   const double dx = (double(a.x) - double(b.x)) * s;
   const double dy = (double(a.y) - double(b.y)) * s;
   return dx * dx + dy * dy <= 36.0;
}

void Gui::onRightClick(POINT p) {
   if (!_plugin)
      return;
   _last_mouse = p;

   // a right-press while the menu is already up takes it away again
   if (_menu_open)
      closeLibraryMenu(L"the menu was closed");

   const Elem *hit = hitTest(int(p.x), int(p.y));
   if (!hit)
      return;
   // The "learn" button of the NOTE MAP table answers a right click too: the menu it opens
   // says **how** the button is to listen - one rule, or one after the other.
   if (hit->kind == EL_MAP_LEARN) {
      openMapLearnMenu(float(p.x) + 3.0f, float(p.y) + 3.0f);
      return;
   }
   // A "snap" button answers a right click with the grid it works on: the whole list that
   // button cycles through, laid out so one place can be picked at once instead of walked
   // around one press at a time (0.16.2). Pressing the button itself is unchanged.
   if (hit->kind == EL_BTN_SNAP) {
      openSnapMenu(MENU_ARR_SNAP, float(p.x) + 3.0f, float(p.y) + 3.0f);
      return;
   }
   if (hit->kind == EL_VIEW_SNAP || hit->kind == EL_VIEW_SNAP_DIV) {
      openSnapMenu(MENU_VIEW_SNAP, float(p.x) + 3.0f, float(p.y) + 3.0f);
      return;
   }
   // A turned control answers a right click with its one way back to the value it shipped
   // with (0.16.4): dragging a dial onto exactly x100% or +0% is luck, and a host that never
   // passes a second press on to this window would leave the double-click way dead.
   if (isTurnedControl(hit->kind)) {
      openKnobMenu(int(hit->kind), hit->index, float(p.x) + 3.0f, float(p.y) + 3.0f);
      return;
   }
   if (hit->kind != EL_TREE_ROW) {
      _plugin->log(CLAP_LOG_DEBUG, "gui: a right click on %s has no menu", elemKindName(hit->kind));
      return;
   }

   const int    node     = hit->index;
   bool         is_midi  = false;
   bool         is_dir   = false;
   std::wstring path, label;
   {
      std::lock_guard<std::mutex> lk(_plugin->treeMutex());
      const TreeSnapshot         &tree = _plugin->tree();
      if (size_t(node) >= tree.nodes.size())
         return;
      const TNode &n = tree.nodes[size_t(node)];
      is_midi        = n.isMidi();
      is_dir         = n.isDir();
      path           = n.path;
      label          = n.word(); // an empty row is still a row a menu has to name
   }
   if (!is_midi) {
      // A folder or a library section: the commands of the menu work on one pattern, and
      // this row is not one. Saying so is clearer than a menu with nothing inside it.
      _plugin->log(CLAP_LOG_INFO, "gui: a right click on the %s %s has no menu",
                   is_dir ? "library folder" : "library row", utf8FromWide(path).c_str());
      setStatus(label + L" - no menu here: only a .mid pattern has commands");
      return;
   }

   selectTreeRow(node, true); // the row the menu works on is the row that is shown
   openLibraryMenu(float(p.x) + 3.0f, float(p.y) + 3.0f, path, label, node);
}

// ------------------------------------------------------------------ clip editing
void Gui::addClipAtView(const std::wstring &path, const std::wstring &label) {
   if (path.empty()) {
      setStatus(L"select a .mid file first");
      return;
   }
   const std::shared_ptr<const MidiData> m = _plugin->midiForPath(path);
   if (!m || m->notes.empty()) {
      setStatus(L"that file holds no note");
      return;
   }

   Arrangement &arr = _plugin->arrangement();
   double       start = _insert_beat;
   if (start <= 0.0 && !arr.clips.empty())
      start = arr.endBeat(); // no insert marker: simply append
   start = std::max(0.0, arr.snapValue(start));

   const std::wstring leaf = leafNameOf(path);
   const std::wstring name = label.empty() ? displayFileName(leaf) : label;

   // Placing a pattern is a step of its own: one "undo" takes the new item away again.
   pushArrangeHistory(L"a placed pattern");

   // The length is stored, not left at 0: a pattern that ends a hair before its
   // bar line (the last hit is on the line, its note-off is not) used to come out
   // as a slightly too short clip, and an unknown length also made the lane
   // packing and the "end" read-out wrong. musicalLengthBeats() rounds up to the
   // bar the pattern belongs to, so eight bars become 32.00 and not 31.62.
   const double       len  = m->musicalLengthBeats();
   const uint64_t     id   = arr.addClip(path, name, start, len > 0.0 ? len : 0.0);

   Clip *c = arr.find(id);
   if (c) {
      arr.clearSelection();
      c->selected = true;
      c->rgba     = _plugin->state().currentColor();
   }
   _insert_beat = start + std::max(1.0, m->musicalLengthBeats());

   // Hand the play button to the arrangement when something else owns the preview - but
   // leave an arrangement that is already sounding alone: setting the subject again would
   // reset its start beat and the playhead with it.
   if (_plugin->previewSource() != PreviewSource::Arrangement)
      _plugin->setPreviewTarget(PreviewSource::Arrangement, std::wstring());
   _plugin->arrangementChanged();
   _plugin->log(CLAP_LOG_INFO, "clip added: %s at beat %.2f, %.2f beats, %d notes",
                utf8FromWide(path).c_str(), start, len, int(m->notes.size()));
   setStatus(L"placed " + name + L" at beat " + beatToString(start) + L"  (" + beatToString(len) +
             L" beats)");
}

// "+ place" (the ARRANGE header): the library file the VIEWER shows lands here.
void Gui::actPlaceLibraryClip() {
   const std::wstring path = _plugin->viewerPath();
   if (path.empty()) {
      setStatus(L"pick a .mid file in the library first: \"+ place\" places the file the VIEWER shows");
      return;
   }
   addClipAtView(path, std::wstring());
}

// "+ copy" (the ARRANGE header): what the VIEWER shows lands in the arrange area as
// a **copy of that arrange item** - same file, same length, same place inside the
// source, and its own note data comes along when it has any. The library file is
// never touched, and the two items stay separate from each other.
void Gui::actCopyShownClip() {
   const Clip *c = shownClip();
   if (!c) {
      setStatus(L"\"+ copy\" repeats the arrange item the VIEWER shows: select exactly one item there");
      return;
   }

   Arrangement &arr = _plugin->arrangement();
   double       start = _insert_beat;
   if (start <= 0.0 && !arr.clips.empty())
      start = arr.endBeat(); // no insert marker: simply append
   start = std::max(0.0, arr.snapValue(start));

   // Appending the new item can move the clip list around, so everything that is
   // said about the source item afterwards is taken out of it first.
   const uint64_t     src_id  = c->id;
   const std::wstring src_path = c->path;
   const bool         src_own  = c->edited();

   // an arrange edit is one step of its own: undo puts the row back at the old end
   pushArrangeHistory(L"a clip placed at the marker");
   const uint64_t nid = arr.addClipLike(*c, start);
   Clip          *nw  = arr.find(nid);
   if (nw) {
      arr.clearSelection();
      nw->selected = true;
   }
   const std::shared_ptr<const MidiData> nm = nw ? _plugin->midiForClip(*nw) : nullptr;
   const double len = nw ? nw->playLen(nm ? nm->musicalLengthBeats() : 0.0) : 0.0;
   _insert_beat     = start + std::max(1.0, len);

   // the same rule as when a library pattern is placed: an arrangement that is already
   // sounding keeps its subject and therefore its playhead
   if (_plugin->previewSource() != PreviewSource::Arrangement)
      _plugin->setPreviewTarget(PreviewSource::Arrangement, std::wstring());
   _plugin->arrangementChanged();
   _plugin->log(CLAP_LOG_INFO, "clip copied: item %llu of %s at beat %.2f, %.2f beats, %d notes%s",
                static_cast<unsigned long long>(src_id), utf8FromWide(src_path).c_str(), start, len,
                nm ? int(nm->notes.size()) : 0, src_own ? " (its own notes came along)" : "");
   setStatus(L"placed a copy of that item at beat " + beatToString(start) + L"  (" + beatToString(len)
             + L" beats)");
}

// `A`, Enter, a double click on a library row or on the arrange background: what the
// VIEWER shows lands in the arrange area - a copy when it shows an arrange item, the
// library file when it shows a file. The two ARRANGE header buttons do the same two
// jobs, each one of them doing only its own.
void Gui::actAddViewerClip() {
   if (shownClip())
      actCopyShownClip();
   else
      actPlaceLibraryClip();
}

// Delete one clip (the cross on the clip itself, so no keyboard focus is needed).
void Gui::actDeleteClip(uint64_t id) {
   Arrangement &arr = _plugin->arrangement();
   if (!arr.find(id))
      return;
   pushArrangeHistory(L"a deleted clip");
   if (!arr.removeId(id))
      return;
   _insert_beat = arr.endBeat();
   _plugin->arrangementChanged();
   _plugin->log(CLAP_LOG_INFO, "removed clip %llu by click", static_cast<unsigned long long>(id));
   setStatus(L"removed that clip (" + std::to_wstring(int(arr.clips.size())) + L" left)");
}

void Gui::actDeleteSelected() {
   Arrangement &arr = _plugin->arrangement();
   const int    n   = arr.selectedCount();
   if (n == 0) {
      setStatus(L"no clip selected - click one, or press \"all\" first");
      return;
   }
   pushArrangeHistory(L"deleted clips");
   arr.removeSelected();
   _insert_beat = arr.endBeat();
   _plugin->arrangementChanged();
   _plugin->log(CLAP_LOG_INFO, "removed %d clip(s)", n);
   setStatus(L"removed " + std::to_wstring(n) + L" clip(s)");
}

void Gui::actSelectAll() {
   Arrangement &arr = _plugin->arrangement();
   if (!arr.clips.empty() && arr.selectedCount() == int(arr.clips.size())) {
      arr.clearSelection(); // the same button a second time clears it
      _plugin->arrangementChanged();
      setStatus(L"selection cleared");
      invalidate();
      return;
   }
   arr.selectAll();
   _plugin->arrangementChanged();
   setStatus(L"selected " + std::to_wstring(int(arr.clips.size())) + L" clip(s)");
   invalidate();
}

// Mute / unmute every selected clip. The arrange header offers this as a button:
// a DAW keeps the keyboard focus, so the `M` shortcut may not reach us.
void Gui::actMuteSelected() {
   Arrangement &arr = _plugin->arrangement();
   const int    n   = arr.selectedCount();
   if (n == 0) {
      setStatus(L"no clip selected - click one or use \"all\"");
      return;
   }

   bool any_audible = false;
   for (const Clip &c : arr.clips)
      if (c.selected && !c.muted)
         any_audible = true;
   // every selected clip follows the same direction: audible clips get muted,
   // fully muted clips come back
   pushArrangeHistory(L"muted clips");
   for (Clip &c : arr.clips)
      if (c.selected)
         c.muted = any_audible;

   _plugin->arrangementChanged();
   setStatus(any_audible ? L"muted " + std::to_wstring(n) + L" clip(s)"
                         : L"unmuted " + std::to_wstring(n) + L" clip(s)");
   invalidate();
}

void Gui::actNormalize() {
   Arrangement &arr = _plugin->arrangement();
   pushArrangeHistory(L"the arrangement shifted to beat 0");
   arr.normalizeStart();
   _insert_beat = 0.0;
   _plugin->arrangementChanged();
   setStatus(L"the leftmost clip now starts at beat 0");
}

// ------------------------------------------------------------------ undo / redo
// Every gesture that changes the arrange area or the note editor takes a step first: the
// whole arrangement as it stood when the pointer went down (clips, the notes they carry, the
// loop range). "undo" puts that back and keeps what it replaced for "redo", so a mistaken
// drag can be walked forwards again.
void Gui::pushArrangeHistory(const wchar_t *what) {
   if (!_plugin)
      return;
   _plugin->pushHistory(what);
}

void Gui::actUndo() {
   if (!_plugin)
      return;
   if (_plugin->undoDepth() == 0) {
      setStatus(L"nothing to take back - this session changed nothing since the last undo");
      return;
   }
   const std::wstring what = _plugin->undoLabel();
   if (!_plugin->undoArrange())
      return;
   // The roll may have been editing a clip this step took away, and the note selection
   // belongs to content that is gone: both start over, the painter rebuilds them.
   if (_edit_clip && !_plugin->arrangement().find(_edit_clip))
      _edit_clip = 0;
   _drag_note     = -1;
   _drag_base.notes.clear();
   _drag_base_sel.clear();
   _note_sel.clear();
   _roll_key.clear();
   wchar_t buf[192];
   ezSwprintf(buf, 192, L"undo: %s - %d clips, %zu step(s) left to take back", what.c_str(),
                 int(_plugin->arrangement().clips.size()), _plugin->undoDepth());
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: undo \"%s\"", utf8FromWide(what).c_str());
   invalidate();
}

void Gui::actRedo() {
   if (!_plugin)
      return;
   if (_plugin->redoDepth() == 0) {
      setStatus(L"nothing to put back - nothing was undone since");
      return;
   }
   const std::wstring what = _plugin->redoLabel();
   if (!_plugin->redoArrange())
      return;
   if (_edit_clip && !_plugin->arrangement().find(_edit_clip))
      _edit_clip = 0;
   _drag_note     = -1;
   _drag_base.notes.clear();
   _drag_base_sel.clear();
   _note_sel.clear();
   _roll_key.clear();
   wchar_t buf[192];
   ezSwprintf(buf, 192, L"redo: %s - %d clips, %zu step(s) left to repeat", what.c_str(),
                 int(_plugin->arrangement().clips.size()), _plugin->redoDepth());
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: redo \"%s\"", utf8FromWide(what).c_str());
   invalidate();
}

// "<<" of the ARRANGE header (spelled "bar 1" until 0.16.0): the view and its cursor back to
// the beginning. The ruler can
// put the marker anywhere and the wheel / arrows can carry the view, but after scrolling five
// pages right there was no single click that brought both back - which is the first thing a
// drum seat asks for when the arrangement no longer fits the screen.
void Gui::actGotoStart() {
   if (!_plugin)
      return;
   Arrangement &arr = _plugin->arrangement();
   arr.view_beat    = 0.0;
   _insert_beat     = 0.0;
   _plugin->markDirty();
   setStatus(L"the ARRANGE view and its cursor are back at bar 1 (beat 0)");
   _plugin->log(CLAP_LOG_INFO, "gui: the arrange view and the insert marker went back to beat 0");
   invalidate();
}

// The grid the ARRANGE view works on: one step of its "<" / ">" buttons, and the narrowest a
// loop range may be before it stops meaning anything (0.16.0). With the grid switched off a
// step is one beat - the smallest mark the ruler draws - rather than nothing at all.
double Gui::snapStep() const {
   if (!_plugin)
      return 1.0;
   const double beats = _plugin->arrangement().snap_beats;
   return beats > 0.0 ? beats : 1.0;
}

// "<" / ">" of the ARRANGE header: the insert marker one step of the snap grid along. The
// marker is where the next clip lands and where ▶ starts, so walking it a grid step at a time
// is what a seat does while it listens to a bar; the view follows when the marker steps off
// the screen.
void Gui::actCursorStep(int dir) {
   if (!_plugin)
      return;
   Arrangement &arr   = _plugin->arrangement();
   const double  step = snapStep();
   const double  at   = _insert_beat + double(dir >= 0 ? 1 : -1) * step;
   double        want = std::max(0.0, at);
   want               = arr.snapValue(want); // walk the grid, not beside it
   if (std::fabs(want - _insert_beat) < 1e-9) {
      wchar_t buf[160];
      ezSwprintf(buf, 160, L"the ARRANGE cursor stays at beat %.2f - the step there is %.2f beats", _insert_beat,
                    step);
      setStatus(buf);
      return;
   }
   _insert_beat = want;
   const double visible = double(_rc_arrange.w) / std::max(1.0, arr.px_per_beat);
   if (_insert_beat < arr.view_beat || _insert_beat > arr.view_beat + visible)
      arr.view_beat = std::max(0.0, _insert_beat - visible * 0.25);
   _plugin->markDirty();
   wchar_t buf[160];
   ezSwprintf(buf, 160, L"the ARRANGE cursor stepped to beat %.2f (one step = %.2f beats)", _insert_beat, step);
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: the arrange cursor stepped to beat %.2f (the grid step is %.2f)", _insert_beat,
                step);
   invalidate();
}

// ">>" of the ARRANGE header: the cursor behind the last item, and the view along with it.
// Where the material ends is the second thing a seat asks for after its beginning, and until
// now the only way there was to page the wheel or press END on a keyboard the DAW keeps.
void Gui::actGotoEnd() {
   if (!_plugin)
      return;
   Arrangement &arr = _plugin->arrangement();
   const double  end = arr.endBeat();
   _insert_beat      = end;
   const double visible = double(_rc_arrange.w) / std::max(1.0, arr.px_per_beat);
   arr.view_beat    = std::max(0.0, std::min(_arrange_max_hscroll, end - visible * 0.75));
   _plugin->markDirty();
   wchar_t buf[160];
   ezSwprintf(buf, 160, L"the ARRANGE cursor stands behind the last item (beat %.2f, %d clip(s))", end,
                 int(arr.clips.size()));
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: the arrange view and its cursor went to the end of the material (beat %.2f)",
                end);
   invalidate();
}

// The ▶ of the ARRANGE header: this view, from its cursor. The toolbar's ▶ takes whatever its
// subject happens to be - said by the lit header word - but the row this button stands in
// spells out what it plays, so pressing it never depends on what was clicked last. Pressing
// it again takes the arrangement back to standing still.
void Gui::actPlayArrange() {
   if (!_plugin)
      return;
   if (_plugin->previewPlaying() && _plugin->previewSource() == PreviewSource::Arrangement) {
      actStop();
      return;
   }
   actPlaySubject(kHeadArrange); // hands the play button to this view and arms it at the cursor
   if (!_plugin->previewPlaying())
      _plugin->togglePreviewPlaying();
   if (_plugin->previewPlaying())
      setStatus(L"\u25b6 the ARRANGE view, from its cursor at beat " + beatToString(_insert_beat));
}

// A double click on a .mid row of the LIBRARY pane hears that pattern (0.16.3). The single
// click always said only which file the VIEWER shows; the second press is the one that asks
// for the sound, which is how a sample browser answers everywhere else. What the row used to
// do on a double click - place the pattern in the arrange area - is still what "+ place", the
// drag into the ARRANGE view, and a double click inside the VIEWER do.
void Gui::actPlayLibraryPattern() {
   if (!_plugin)
      return;
   const std::wstring path = _plugin->viewerPath();
   if (path.empty()) {
      setStatus(L"there is no pattern to hear: pick a .mid row first");
      return;
   }
   // The same row pressed again takes it back, exactly like the play button.
   if (_plugin->previewPlaying() && _plugin->previewSource() == PreviewSource::File) {
      actStop();
      return;
   }
   actPlayPath(path, leafNameOf(path));
}

// Hearing one named pattern: the double click of a LIBRARY row and the "Preview Play" command
// of that row's menu both come here (0.16.4). The VIEWER is turned to that file, the play
// button is handed to the library, and the pattern starts at its own beginning - a second
// press of the command starts it again from the top rather than stopping it, which is what a
// command with that name promises (the row's double click keeps the toggle).
void Gui::actPlayPath(const std::wstring &path, const std::wstring &label) {
   if (!_plugin || path.empty()) {
      setStatus(L"there is no pattern to hear: pick a .mid row first");
      return;
   }
   if (_plugin->previewPlaying())
      _plugin->setPreviewPlaying(false); // the arrangement gives the button up: this press
                                         // asked for one pattern, and said it twice
   _focus_pane  = 0;
   _play_pinned = kHeadLibrary;
   _plugin->setViewerPath(path);
   _plugin->setPreviewTarget(PreviewSource::File, path);
   _plugin->setPreviewStartBeat(0.0);
   _plugin->seekPreview(0.0); // a pattern that was already sounding starts over at its top
   _plugin->setPreviewPlaying(true);
   const std::wstring what = label.empty() ? leafNameOf(path) : label;
   setStatus(L"\u25b6 the library pattern " + what + L", from its beginning");
   _plugin->log(CLAP_LOG_INFO, "gui: a library pattern is played from its beginning: %s",
                utf8FromWide(path).c_str());
   invalidate();
}

// The bar strip of the VIEWER (0.16.3). A press there marks the beat of the pattern that was
// pointed at, hands the preview to what the roll shows, and puts the playhead on that beat:
// 'play it from here', said by pointing. The roll shows either a library file - then the beat
// is the file's own - or one arrange item, and then the pattern's beat is read back through
// where that item stands, the ARRANGE cursor going there with so "/ split" and "+ place"
// work on the same place the ear is at.
void Gui::actViewerRulerPress(float px) {
   if (!_plugin || !_roll.ok)
      return;
   double beat = rollBeatAt(px);
   const double lo = _roll.window_from;
   const double hi = _roll.window_from + _roll.window_len;
   if (beat < lo)
      beat = lo;
   if (beat > hi)
      beat = hi;
   // the roll's grid catches the press, unless the key is held to land beside it - the same
   // deal a dragged note has
   if (rollSnapActive() && !shiftDown()) {
      const double step = rollGridStep();
      if (step > 1e-9)
         beat = lo + std::round((beat - lo) / step) * step;
   }
   _view_beat = beat;

   const Clip *sc = shownClip();
   double      plan_beat = beat;
   if (sc) {
      if (_plugin->arrangement().clips.empty()) {
         setStatus(L"this item is gone: nothing to play here");
         invalidate();
         return;
      }
      plan_beat = sc->start_beat + (beat - sc->src_offset_beats);
      if (plan_beat < 0.0)
         plan_beat = 0.0;
      _insert_beat   = plan_beat;
      _focus_pane    = 2;
      _play_pinned   = kHeadArrange;
      viewerFollowsArrange(true);
      _plugin->setPreviewTarget(PreviewSource::Arrangement, std::wstring());
      _plugin->setPreviewStartBeat(plan_beat);
      _plugin->seekPreview(plan_beat);
      wchar_t buf[192];
      ezSwprintf(buf, 192,
                    L"\u25b6 the arrange view from beat %.2f - the item plays its pattern from beat %.2f "
                    L"(the ARRANGE cursor went there too)",
                    plan_beat, beat);
      setStatus(buf);
      _plugin->log(CLAP_LOG_INFO,
                   "gui: the viewer ruler played from pattern beat %.2f (arrange beat %.2f, item %llu)",
                   beat, plan_beat, static_cast<unsigned long long>(sc->id));
   } else {
      const std::wstring path = _plugin->viewerPath();
      if (path.empty()) {
         setStatus(L"there is no pattern under this ruler");
         invalidate();
         return;
      }
      _focus_pane  = 0;
      _play_pinned = kHeadLibrary;
      _plugin->setPreviewTarget(PreviewSource::File, path);
      _plugin->setPreviewStartBeat(beat);
      _plugin->seekPreview(beat);
      wchar_t buf[192];
      ezSwprintf(buf, 192, L"\u25b6 the library pattern from its own beat %.2f", beat);
      setStatus(buf);
      _plugin->log(CLAP_LOG_INFO, "gui: the viewer ruler played %s from beat %.2f",
                   utf8FromWide(leafNameOf(path)).c_str(), beat);
   }
   if (!_plugin->previewPlaying())
      _plugin->setPreviewPlaying(true);
   invalidate();
}

// The beat the VIEWER's cursor stands on, in the pattern's own beats (-1 = never pressed).
double Gui::viewerBeat() const { return _view_beat; }

// A double press on a control whose value is set by clicking and dragging takes back the
// value this build shipped with (0.16.3). For a dial that is its middle - the strength the
// file writes, the width the kit has, the offset of nothing. For the numbers of a shaped
// sound it is the number that sound carries by itself, and for the tempo read-out it is
// 'auto'. The gesture is the one every mixer uses, and the only sure way to land on the
// untouched value without nudging pixels.
void Gui::resetKnobToDefault(ElemKind kind, int index) {
   if (!_plugin)
      return;
   const SynthPatch shipped = SynthPatch::standard();
   auto             say = [&](const char *what, double value) {
      _plugin->log(CLAP_LOG_INFO, "gui: %s went back to its default (%.3f)", what, value);
   };

   switch (kind) {
      case EL_SYN_GAIN:
         actSynthGain(shipped.gain);
         say("the output gain of the built-in sound source", shipped.gain);
         break;
      case EL_SYN_KNOB: {
         const double v = (index == 1)   ? shipped.tune
                        : (index == 2)   ? shipped.decay
                        : (index == 3)   ? shipped.tone
                                         : shipped.gain;
         actSynthKnob(index, v);
         say("a knob of the built-in kit", v);
         break;
      }
      case EL_MIDI_VEL_KNOB:
         actMidiVel(kOutVelDefault); // x100 %: every note as the files hold it
         _plugin->persistSettings(); // the dial of the window lives in the settings ini
         say("the velocity ratio of the outgoing notes", kOutVelDefault);
         break;
      case EL_VIEW_VEL_KNOB:
         if (!shownClip()) {
            setStatus(L"this dial works on one arrange item - the roll shows a library file, which has none");
            return;
         }
         actItemVel(1.0);
         say("the velocity ratio of the arrange item", 1.0);
         break;
      case EL_TEMPO_VALUE:
         if (_tempo_edit)
            cancelTempoEdit(); // the first press of the pair opened the field for typing
         actTempoAuto(); // 0 = the host tempo, or the tempo of the file itself
         say("the preview tempo", 0.0);
         break;
      case EL_SYN_SHAPE_NUMBER: {
         // the number the **sound** of the selected key carries: what the parameter was
         // before anybody shaped it in this kit
         const std::vector<int> keys = synthMappedKeys(_plugin->synthPatch());
         const int              key  = (_syn_sel >= 0 && size_t(_syn_sel) < keys.size())
                                          ? keys[size_t(_syn_sel)]
                                          : -1;
         if (key < 0 || index < 0 || index >= kSynShapeCount) {
            setStatus(L"a double click gives a sound's own number back - pick a key first");
            return;
         }
         const SynthPatch &kit = _plugin->synthPatch();
         const DrumShape   sh  = kit.shapeOf(int(kit.soundOf(key)));
         actSynthShapeSet(index, synthShapeValue(sh, index));
         setStatus(std::wstring(L"the ") + synthShapeLabel(index) + L" of "
                   + wideFromUtf8(synthSoundLabel(kit.soundOf(key)))
                   + L" went back to the sound's own value: " + synthShapeValueText(sh, index));
         _plugin->log(CLAP_LOG_INFO, "gui: the %s of the sound %s went back to %s by a double click",
                      synthShapeLabel(index), synthSoundLabel(kit.soundOf(key)),
                      utf8FromWide(synthShapeValueText(sh, index)).c_str());
         invalidate();
         break;
      }
      case EL_SYN_LEVEL_NUMBER: {
         // the level the shipped kit gives that key, before this kit turned it up or down
         const std::vector<int> keys = synthMappedKeys(_plugin->synthPatch());
         if (index < 0 || size_t(index) >= keys.size())
            return;
         const int    key = keys[size_t(index)];
         const double v   = shipped.levelOf(key);
         actSynthLevelSet(index, v);
         wchar_t buf[200];
         ezSwprintf(buf, 200, L"the level of key %d went back to the standard kit's x%.0f%%",
                       key, v * 100.0);
         setStatus(buf);
         _plugin->log(CLAP_LOG_INFO, "gui: the level of key %d went back to %.3f by a double click",
                      key, v);
         invalidate();
         break;
      }
      default:
         break;
   }
}

// A scroll bar drag answers the `Shift` key too (0.16.0): with it held the value travels a
// quarter of the distance the pointer moved, so a bar boundary or a list row can be landed on
// instead of jumped over. `want` is where the pointer stands on its own; the press offset
// (`_drag_bar_grab`) is already folded into it, so `want - _drag_bar_press` is exactly the
// pointer's own travel in values, and the fine mode takes a quarter of that rather than
// easing toward the same end the plain drag would reach.
double Gui::barTarget(double want, double room) {
   const double plain = std::max(0.0, std::min(room, want));
   if (!shiftDown()) {
      _drag_bar_last = plain;
      return plain;
   }
   _drag_bar_last = std::max(0.0, std::min(room, _drag_bar_press + (plain - _drag_bar_press) * kFineDragScale));
   return _drag_bar_last;
}


// ------------------------------------------------------------------ the note grid
void Gui::actRollSnapToggle() {
   if (!_plugin)
      return;
   const bool on = !_plugin->rollSnapOn();
   _plugin->setRollSnap(on, _plugin->rollSnapDiv());
   if (on)
      setStatus(L"snap on: notes land on the " + rollSnapName(_plugin->rollSnapDiv()) + L" grid");
   else
      setStatus(L"snap off: notes go exactly where the pointer puts them");
   invalidate();
}

void Gui::actRollSnapStep(int dir) {
   if (!_plugin)
      return;
   int div = _plugin->rollSnapDiv() + dir;
   div     = ((div % kRollSnapCount) + kRollSnapCount) % kRollSnapCount;
   // picking a grid is also deciding to use one: a press on the division never means "off"
   _plugin->setRollSnap(true, div);
   wchar_t buf[160];
   ezSwprintf(buf, 160, L"snap: the %s grid (%.4f beats per step) - the roll shows the lines",
                 rollSnapName(div).c_str(), rollSnapBeats(div, barBeats()));
   setStatus(buf);
   invalidate();
}

// The right-click of either snap button of the VIEWER header, or of the one of the ARRANGE
// header: the list that button cycles through, laid out so one of them can be picked at once
// (0.16.2). Pressing the button is untouched - it still steps one place along.
void Gui::openSnapMenu(int kind, float x, float y) {
   if (!_plugin)
      return;
   const int items = (kind == MENU_ARR_SNAP) ? kArrSnapItemCount : kViewSnapItemCount;
   openContextMenu(kind, items, x, y);
   const int at = snapMenuItemOf(kind, _plugin->snapMode(), _plugin->rollSnapOn(), _plugin->rollSnapDiv());
   setStatus(std::wstring(L"menu: snap to ") + snapMenuLabel(kind, at));
   _plugin->log(CLAP_LOG_INFO, "gui: the %s snap menu opened (%d grid(s), %s in use)",
                kind == MENU_ARR_SNAP ? "arrange" : "viewer", items,
                utf8FromWide(snapMenuLabel(kind, at)).c_str());
}

void Gui::actSnapMenu(int item) {
   if (!_plugin)
      return;
   if (_menu_kind == MENU_ARR_SNAP) {
      // The item number is the plug-in's snap mode: 0 = off, then bar / 1/2 / 1/4 / 1/8.
      if (item < 0 || item >= kArrSnapItemCount)
         return;
      setSnapGridTo(item);
      _plugin->log(CLAP_LOG_INFO, "gui: the arrange snap menu chose %s",
                   utf8FromWide(arrangeSnapName(item)).c_str());
      return;
   }
   // The VIEWER's menu: row 0 is "off", the rows behind it the places on the beat the note
   // editor knows. Choosing one of them is also deciding to use a grid.
   if (item < 0 || item >= kViewSnapItemCount)
      return;
   if (item == 0) {
      if (!_plugin->rollSnapOn()) {
         setStatus(L"the grid was already off - notes go where the pointer puts them");
         return;
      }
      _plugin->setRollSnap(false, _plugin->rollSnapDiv());
      setStatus(L"snap off: notes go exactly where the pointer puts them");
      _plugin->log(CLAP_LOG_INFO, "gui: the viewer snap menu chose off");
      invalidate();
      return;
   }
   const int div = item - 1;
   _plugin->setRollSnap(true, div);
   wchar_t buf[160];
   ezSwprintf(buf, 160, L"snap: the %s grid (%.4f beats per step) - the roll shows the lines",
                 rollSnapName(div).c_str(), rollSnapBeats(div, barBeats()));
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: the viewer snap menu chose the %s grid",
                utf8FromWide(rollSnapName(div)).c_str());
   invalidate();
}

// ------------------------------------------------------------------ library favourites
void Gui::actFavToggle(int node) {
   if (!_plugin)
      return;
   bool         is_midi = false;
   std::wstring path, label;
   {
      std::lock_guard<std::mutex> lk(_plugin->treeMutex());
      const TreeSnapshot         &tree = _plugin->tree();
      if (size_t(node) >= tree.nodes.size())
         return;
      const TNode &n = tree.nodes[size_t(node)];
      is_midi        = n.isMidi();
      path           = n.path;
      label          = n.word();
   }
   if (!is_midi || path.empty()) {
      setStatus(L"only a .mid pattern can be starred: a folder or a section holds no pattern");
      return;
   }
   const bool marked = _plugin->toggleFavourite(path);
   // The rows are **not** rebuilt here. The star of a row is read from the store while the row
   // is painted, so the mark shows up without touching the list - and the list keeps its scroll
   // position, which is what a user marking a handful of patterns in a long tree needs. While
   // the favourite filter is on, the filtered list stays as it was drawn: the filter is applied
   // when its own star is pressed (actFavFilter), not on every mark.
   setStatus(marked ? L"starred " + label + L" - the star beside the filter box shows these only"
                    : L"un-starred " + label + L" - " + std::to_wstring(int(_plugin->favourites().size()))
                          + L" pattern(s) still starred");
   invalidate();
}

void Gui::actFavFilter() {
   if (!_plugin)
      return;
   _fav_only   = !_fav_only;
   _rows_dirty = true;
   if (_fav_only) {
      const size_t n = _plugin->favourites().size();
      setStatus(n ? (std::to_wstring(int(n)) + L" starred pattern(s) - press the star again for the whole library")
                  : std::wstring(L"nothing is starred yet: click the star at the end of a pattern row, "
                                 L"or use that row's menu"));
      _plugin->log(CLAP_LOG_INFO, "library: the tree shows the starred pattern(s) only (%zu marked)", n);
   } else {
      setStatus(L"the whole library shows again");
      _plugin->log(CLAP_LOG_INFO, "library: the whole tree shows again (%zu pattern(s) still starred)",
                   _plugin->favourites().size());
   }
   invalidate();
}

// The beat axis of the ARRANGE view. The beat under the pointer stays under the pointer
// while the zoom changes, so the bar being looked at does not run away; a keyboard press
// (with the cursor outside the arrange area) grows around the middle of the view.
// One step multiplies by kBeatZoomNotch / kBeatZoomButton - half of the old step.
void Gui::actZoom(double factor) {
   Arrangement &arr = _plugin->arrangement();
   const double  was = arr.px_per_beat;
   const double  want = std::max(1.5, std::min(160.0, was * factor));
   if (std::fabs(want - was) < 1e-9)
      return;

   const bool   in_arrange = _rc_arrange.w > 0.0f && double(_last_mouse.x) >= double(_rc_arrange.x)
                             && double(_last_mouse.x) <= double(_rc_arrange.right());
   const double x_ptr = in_arrange ? double(_last_mouse.x)
                                   : double(_rc_arrange.x) + double(_rc_arrange.w) * 0.5;
   const double beat_at = arrangeBeatAt(float(x_ptr)); // what stood there before

   arr.px_per_beat = want;
   arr.view_beat   = beat_at - (x_ptr - double(_rc_arrange.x)) / want;
   arr.view_beat   = std::max(0.0, arr.view_beat); // beat 0 is the left end of the material

   _plugin->markDirty();
   _plugin->log(CLAP_LOG_INFO, "gui: the arrange view zoomed to %.2f pixels per beat (the beat %.2f under the "
                               "pointer stayed at %.2f)",
                want, beat_at, arrangeBeatAt(float(x_ptr)));
   invalidate();
}

// The cross in the filter box of the LIBRARY pane: the typed word goes away and the whole
// tree stands there again. The box keeps the focus, so a new word can be typed at once.
void Gui::actFilterClear() {
   if (_filter.empty()) {
      _filter_active = true; // nothing to take away: the press just focuses the box
      if (_hwnd)
         SetFocus(_hwnd);
      invalidate();
      return;
   }
   const std::wstring was = _filter;
   _filter.clear();
   _rows_dirty = true;
   _filter_active = true;
   if (_hwnd)
      SetFocus(_hwnd);
   setStatus(L"the filter \"" + was + L"\" was cleared - the whole library shows again");
   _plugin->log(CLAP_LOG_INFO, "gui: the library filter \"%s\" was cleared", utf8FromWide(was).c_str());
   invalidate();
}

void Gui::actScrollTree(double delta) {
   _tree_scroll += delta;
   if (_tree_scroll < 0.0)
      _tree_scroll = 0.0;
   _plugin->stateRef().tree_scroll = _tree_scroll;
   invalidate();
}

// ------------------------------------------------------------------ toolbar
// What the ▶ button arms: the pane the user used last. The toolbar belongs to no
// pane, so pressing ▶ never changes that choice - it only decides what sounds:
//   ARRANGE area used last (or a VIEWER that shows an arrange item)  -> the whole
//       arrangement, starting at the ARRANGE cursor so the marker is where the
//       sound begins,
//   library / note map pane used last (or a VIEWER that shows a file) -> that file.
// This is what makes the button predictable: the item that was clicked last is the
// one that plays, and clicking somewhere else hands the button to that area.
// Since 0.15.2 the choice can also be **said** instead of inferred: pressing a pane's
// header word pins the button to that pane (and the word of the pane that owns the sound
// is lit for it), until a press inside a pane speaks again.
void Gui::armPreviewSubject() {
   Arrangement &arr            = _plugin->arrangement();
   const bool   arrange_wanted = (_play_pinned >= 0)
                                    ? (_play_pinned == kHeadArrange)
                                    : ((_focus_pane == 2) || (_focus_pane == 1 && shownClip() != nullptr));

   if (arrange_wanted && !arr.clips.empty()) {
      _plugin->setPreviewTarget(PreviewSource::Arrangement, std::wstring());
      // the beats of an arrangement plan are arrange beats: start them where the
      // insert marker (the ARRANGE cursor) stands
      _plugin->setPreviewStartBeat(_insert_beat);
      setStatus(L"\u25b6 the arrange view, from its cursor at beat " + beatToString(_insert_beat));
      _plugin->log(CLAP_LOG_INFO, "gui: the play button takes the arrangement, starting at beat %.2f",
                   _insert_beat);
      return;
   }
   if (!_plugin->viewerPath().empty()) {
      _plugin->setPreviewTarget(PreviewSource::File, _plugin->viewerPath());
      setStatus(L"\u25b6 the library file the VIEWER shows");
      return;
   }
   if (!arr.clips.empty()) {
      _plugin->setPreviewTarget(PreviewSource::Arrangement, std::wstring());
      _plugin->setPreviewStartBeat(_insert_beat);
      setStatus(L"\u25b6 the arrange view");
      return;
   }
   setStatus(L"nothing to play: pick a file in the library, or place an item in the arrange area");
}

void Gui::actPlayStop() {
   // the subject is chosen when playback starts; pressing ▶ while it runs stops it,
   // exactly like the stop button
   if (!_plugin->previewPlaying())
      armPreviewSubject();
   _plugin->togglePreviewPlaying();
   if (!_plugin->previewPlaying())
      setStatus(L"preview stopped");
}

// ---- which content the play button owns, said out loud (0.15.2) --------------
// Two panes hold something that can be played, and nothing on screen said which one ▶ would
// take. The answer is the same rule the button itself follows - what is sounding right now,
// or what would be armed if it were pressed now - and the painter lights that pane's header
// word in the scheme's `play subject` colour.
int Gui::playSubject() const {
   if (!_plugin)
      return -1;
   if (_plugin->previewPlaying()) {
      const PreviewSource src = _plugin->previewSource();
      if (src == PreviewSource::Arrangement)
         return kHeadArrange;
      if (src == PreviewSource::File)
         return kHeadLibrary;
   }
   Arrangement &arr = _plugin->arrangement();
   if (_play_pinned == kHeadArrange)
      return arr.clips.empty() ? -1 : kHeadArrange;
   if (_play_pinned == kHeadLibrary)
      return _plugin->viewerPath().empty() ? -1 : kHeadLibrary;
   const bool arrange_wanted = (_focus_pane == 2) || (_focus_pane == 1 && shownClip() != nullptr);
   if (arrange_wanted && !arr.clips.empty())
      return kHeadArrange;
   if (!_plugin->viewerPath().empty())
      return kHeadLibrary;
   if (!arr.clips.empty())
      return kHeadArrange;
   return -1;
}

// A press on a pane's header word: the play button is handed to that pane. While something is
// sounding the new subject takes over at once - which is the whole point of being able to say
// it: the same ▶ that was playing a library file plays the arrangement, from its cursor.
void Gui::actPlaySubject(int which) {
   if (!_plugin)
      return;
   _focus_pane = (which == kHeadArrange) ? 2 : 0;
   if (which == kHeadArrange)
      viewerFollowsArrange(true); // the roll shows the same content the button will take
   _play_pinned = which; // set after that: touching a pane loosens the pin, the word ties it
   const bool was_playing = _plugin->previewPlaying();
   if (was_playing)
      _plugin->setPreviewPlaying(false);
   armPreviewSubject();
   if (was_playing) {
      _plugin->setPreviewPlaying(true);
      _plugin->log(CLAP_LOG_INFO, "gui: the play button was handed to the %s while it ran",
                   which == kHeadArrange ? "arrangement" : "library file");
   }
   _plugin->log(CLAP_LOG_INFO, "gui: the play subject was set to the %s by its header word",
                which == kHeadArrange ? "arrange view" : "library pane");
   invalidate();
}

void Gui::actStop() {
   if (!_plugin->previewPlaying())
      return;
   _plugin->setPreviewPlaying(false);
   setStatus(L"preview stopped");
}

void Gui::actSnapCycle() {
   if (!_plugin)
      return;
   setSnapGridTo((_plugin->snapMode() + 1) % kArrSnapItemCount);
}

// Putting the ARRANGE view's grid on one place of the circle: what a press of "snap" steps
// through, and what its right-click menu lands on at once (0.16.2). The setting is the same
// either way, so both go through here.
void Gui::setSnapGridTo(int mode) {
   if (!_plugin || mode < 0 || mode >= kArrSnapItemCount)
      return;
   _plugin->setParamFromGui(PARAM_SNAP, double(mode));
   setStatus(std::wstring(L"snap: ") + arrangeSnapName(mode));
}

void Gui::actLoopToggle() {
   const bool on = !_plugin->previewLoop();
   _plugin->setParamFromGui(PARAM_PREVIEW_LOOP, on ? 1.0 : 0.0);
   setStatus(on ? L"the preview loops" : L"the preview plays once");
}

void Gui::actNoteOutToggle() {
   const bool on = !_plugin->noteOutEnabled();
   _plugin->setParamFromGui(PARAM_NOTE_OUT, on ? 1.0 : 0.0);
   setStatus(on ? L"notes are sent to the host" : L"the notes stay inside the plug-in");
}

// The built-in drum synth on the plug-in's own audio output. OFF keeps the preview
// running (so the note output still reaches a downstream instrument) but silences
// the internal drums - exactly what you want when SD3 / EZdrummer plays the notes.
void Gui::actAudioOutToggle() {
   const bool on = !_plugin->audioOutEnabled();
   _plugin->setParamFromGui(PARAM_AUDIO_OUT, on ? 1.0 : 0.0);
   _plugin->persistSettings(); // the switch is remembered in the settings ini
   _plugin->log(CLAP_LOG_INFO, "gui: internal audio out %s", on ? "on (the built-in synth speaks)" : "off (silent)");
   setStatus(on ? L"the built-in synth is audible again (AUDIO OUT on)"
                : L"the built-in synth is silent (AUDIO OUT off, notes still run)");
}

// ------------------------------------------------------------------ preview tempo
// 0 = automatic: the host tempo while the host runs, otherwise the tempo written in
// the MIDI file. Anything else pins the preview to that tempo.
void Gui::actTempoSet(double bpm) {
   if (bpm > 0.0 && bpm < 20.0)
      bpm = 20.0;
   if (bpm > 300.0)
      bpm = 300.0;

   _plugin->setParamFromGui(PARAM_PREVIEW_BPM, bpm);
   _plugin->persistSettings(); // keep it for the next session too

   wchar_t buf[96];
   if (bpm < 0.5) {
      ezSwprintf(buf, 96, L"preview tempo: automatic (currently %.1f bpm)", _plugin->previewTempo());
      _plugin->log(CLAP_LOG_INFO, "gui: preview tempo auto");
   } else {
      ezSwprintf(buf, 96, L"preview tempo pinned to %.1f bpm", bpm);
      _plugin->log(CLAP_LOG_INFO, "gui: preview tempo %.1f bpm fixed", bpm);
   }
   setStatus(buf);
}

void Gui::actTempoStep(double delta) {
   const double over = _plugin->previewTempoOverride();
   const double base = over > 0.0 ? over : _plugin->previewTempo();
   double       want = base + delta;
   if (want < 20.0)
      want = 20.0;
   if (want > 300.0)
      want = 300.0;
   actTempoSet(want);
}

void Gui::actTempoAuto() {
   if (_plugin->previewTempoOverride() <= 0.0) {
      setStatus(L"the preview tempo already follows the source / the host");
      return;
   }
   actTempoSet(0.0);
}

void Gui::actColor(int index) {
   PluginState &st = _plugin->stateRef();
   st.setColorIndex(index);
   Arrangement &arr = _plugin->arrangement();
   if (arr.selectedCount() > 0) {
      arr.setColorSelected(st.currentColor());
      _plugin->markDirty();
      _plugin->log(CLAP_LOG_INFO, "recoloured %d clip(s)", arr.selectedCount());
   }
   invalidate();
}

// The folder DRAG and COPY write the merged file into. It is kept in the settings ini, so
// the next project - and the next session of the DAW - uses the very same destination.
void Gui::actExportFolder() {
   const std::wstring path = pickFolderDialog(L"Pick the folder for the merged MIDI file");
   if (path.empty()) {
      setStatus(L"the export folder stayed " + _plugin->exportFolder());
      return;
   }
   _plugin->setExportFolder(path);
   setStatus(L"export folder is now " + path, true);
   invalidate();
}

// Opens the file manager with the given path: a folder is shown, a file is shown with its
// folder open and the file selected. Used for the exported .mid and for the folder
// that holds the note map presets.
#if defined(_WIN32)
bool revealInExplorer(HWND owner, const std::wstring &target, std::wstring *error) {
   if (target.empty()) {
      if (error)
         *error = L"there is no path to show";
      return false;
   }
   const DWORD attr = GetFileAttributesW(target.c_str());
   if (attr == INVALID_FILE_ATTRIBUTES) {
      if (error)
         *error = L"the path is gone";
      return false;
   }
   const bool is_dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;

   oleEnsureInit();
   bool shown = false;
   if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(target.c_str())) {
      HRESULT hr = S_FALSE;
      if (is_dir) {
         hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
      } else {
         // the classic "select an item in its folder" pattern: the last id of the
         // pidl is the item itself, the pidl without it is the folder to open
         const PCUITEMID_CHILD child = ILFindLastID(pidl);
         ILRemoveLastID(pidl);
         hr = SHOpenFolderAndSelectItems(pidl, 1, const_cast<PCUITEMID_CHILD *>(&child), 0);
      }
      CoTaskMemFree(pidl);
      shown = SUCCEEDED(hr);
   }
   if (!shown) {
      // the shell refused (a locked down host?): fall back to a plain folder window
      const std::wstring open_me = is_dir ? target : parentPathOf(target);
      shown = reinterpret_cast<INT_PTR>(
                  ShellExecuteW(owner, L"explore", open_me.c_str(), nullptr, nullptr, SW_SHOWNORMAL))
              > 32;
   }
   if (!shown && error)
      *error = L"the shell refused to open that path";
   return shown;
}
#else
bool revealInExplorer(HWND owner, const std::wstring &target, std::wstring *error) {
   (void)owner;
   if (target.empty()) {
      if (error)
         *error = L"there is no path to show";
      return false;
   }
   if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
      if (error)
         *error = L"the path is gone";
      return false;
   }
   // Finder shows the folder with that file selected; a folder is opened as itself.
   return os::revealPath(target, error);
}
#endif // _WIN32

// Opens Explorer with the exported file selected; before the first export it simply
// opens the destination folder.
void Gui::actRevealExport() {
   const std::wstring file   = _plugin->lastExportPath();
   const std::wstring folder = _plugin->exportFolder();
   const std::wstring target = file.empty() ? folder : file;
   if (target.empty()) {
      setStatus(L"no export folder is reachable");
      return;
   }

   std::wstring err;
   const bool   shown = revealInExplorer(_hwnd, target, &err);
   _plugin->log(CLAP_LOG_INFO, "gui: reveal %s -> %s", utf8FromWide(target).c_str(),
                shown ? "shown" : utf8FromWide(err).c_str());
   setStatus(shown ? L"showing " + target : L"Explorer refused to open that path");
}

// ------------------------------------------------------------------ clipboard
// The way in when a host refuses a drag: the very same merged file, with the very
// same formats, lands on the clipboard - and Ctrl+V in the DAW reads it there.
void Gui::actCopyMerged() {
   Arrangement &arr = _plugin->arrangement();
   if (arr.clips.empty()) {
      setStatus(L"nothing to copy: place a clip first");
      return;
   }

   const int        sel  = arr.selectedCount();
   const bool       part = sel > 0 && sel < int(arr.clips.size());

   // hand_off: this file is the vehicle of the clipboard, not something to keep. It is
   // removed again when the next DRAG / COPY takes over, when this instance goes away, and
   // whatever an older session left behind is swept when the plug-in starts (0.15.0).
   std::wstring       err;
   const std::wstring file = _plugin->exportArrangement(part, &err, true);
   if (file.empty()) {
      setStatus(err.empty() ? L"the export failed" : err);
      return;
   }

   std::wstring cerr;
   if (!copyFileToClipboard(_hwnd, file, &cerr)) {
      setStatus(cerr.empty() ? L"the clipboard could not be used" : cerr);
      _plugin->log(CLAP_LOG_WARNING, "gui: clipboard copy failed: %s", utf8FromWide(cerr).c_str());
      return;
   }
   _plugin->log(CLAP_LOG_INFO, "gui: copied to the clipboard: %s", utf8FromWide(file).c_str());
   setStatus(L"copied to the clipboard - paste it in the DAW (Ctrl+V): " + file, true);
}

// ------------------------------------------------------------------ host sync
void Gui::actHostToggle() {
   const bool on = !_plugin->followHost();
   _plugin->setFollowHost(on);
   _plugin->log(CLAP_LOG_INFO, "gui: host transport follow %s", on ? "on" : "off");
   setStatus(on ? L"the arrangement now follows the DAW transport (press play in the DAW)"
                : L"the arrangement only plays when play is pressed here");
}

// ------------------------------------------------------------------ note map
void Gui::actMapTab(bool on) {
   if (_map_tab == on)
      return;
   _map_tab = on;
   if (on) {
      _filter_active = false; // the filter line belongs to the tree, not to the table
      _map_scroll    = 0.0;
      _map_edit_row  = -1;
      _map_edit_text.clear();
      refreshMapPresets(); // the folder may have changed since the last look
   } else {
      _map_learn_row = -1; // a table that is not on screen listens to nothing
      _map_listen    = false;
      _map_multi     = false;
      if (_menu_open && _menu_kind == MENU_MAP_LEARN)
         closeContextMenu(L"the menu was closed");
   }
   _rows_dirty = true;
   if (_plugin)
      _plugin->log(CLAP_LOG_INFO, "gui: %s tab shown", on ? "the note map" : "the library tree");
   invalidate();
}

void Gui::actMapAdd() {
   NoteMap &map = _plugin->noteMapRef();
   // a sensible starting point: the lowest key of what is on screen; the map then
   // takes the first source key that is not used yet, so pressing `+ rule` again
   // adds a rule instead of moving the same one around
   int prefer = 36;
   const std::shared_ptr<const MidiData> m =
       _plugin->viewerPath().empty() ? nullptr : _plugin->midiForPath(_plugin->viewerPath());
   if (m && !m->notes.empty())
      prefer = m->keyMin();

   const int from = map.firstFreeSourceKey(prefer);
   const int to   = map.suggestedTarget(from);
   if (from < 0 || to < 0) {
      setStatus(L"every key already has a mapping; remove one with the x of its row");
      return;
   }
   const int index = map.addRule(from, to);
   if (index < 0) {
      setStatus(L"a rule maps one key onto another, so source and target must differ");
      return;
   }
   _plugin->noteMapChanged();
   setStatus(L"note map: " + mapRuleLabel(index) +
             L"   (click a key to type it, - / + re-pitch, on/off at the head)");
   _plugin->log(CLAP_LOG_INFO, "gui: note map rule %d: %d -> %d (%d rule(s) now)", index,
                map.rules[size_t(index)].from, map.rules[size_t(index)].to, map.count());
}

void Gui::actMapClear() {
   NoteMap &map = _plugin->noteMapRef();
   if (map.empty()) {
      setStatus(L"the note map is already empty");
      return;
   }
   const int n = map.count();
   map.clear();
   _map_edit_row   = -1;
   _map_learn_row  = -1; // nothing left to listen into
   _map_learn_half = 0;
   _map_listen     = false;
   _map_multi      = false;
   _plugin->noteMapChanged();
   setStatus(L"note map cleared (" + std::to_wstring(n) + L" rule(s) removed)");
   _plugin->log(CLAP_LOG_INFO, "gui: note map cleared (%d rules)", n);
}

void Gui::actMapToggle(int row) {
   NoteMap &map = _plugin->noteMapRef();
   if (row < 0 || size_t(row) >= map.rules.size())
      return;
   map.toggleEnabled(size_t(row));
   _plugin->noteMapChanged();
   setStatus(map.rules[size_t(row)].enabled ? L"note map on:  " + mapRuleLabel(row)
                                            : L"note map off: " + mapRuleLabel(row));
}

void Gui::actMapDelete(int row) {
   NoteMap &map = _plugin->noteMapRef();
   if (row < 0 || size_t(row) >= map.rules.size())
      return;
   const std::wstring gone = mapRuleLabel(row);
   map.removeRule(size_t(row));
   if (_map_edit_row == row)
      _map_edit_row = -1; // the row it typed into is gone
   if (_map_learn_row == row) {
      _map_learn_row  = -1; // the row it listened into is gone; a fresh key starts a fresh one
      _map_learn_half = 0;
   }
   _plugin->noteMapChanged();
   setStatus(L"removed the mapping " + gone);
   _plugin->log(CLAP_LOG_INFO, "gui: note map rule %d removed", row);
}

void Gui::actMapShift(int row, bool source_key, int semitones) {
   NoteMap &map = _plugin->noteMapRef();
   if (row < 0 || size_t(row) >= map.rules.size())
      return;
   const size_t i = size_t(row);
   if (source_key)
      map.shiftSource(i, semitones);
   else
      map.shiftTarget(i, semitones);

   // a rule that maps a key onto itself does nothing at all: keep the pair apart
   if (map.rules[i].from == map.rules[i].to) {
      if (source_key)
         map.shiftTarget(i, semitones);
      else
         map.shiftSource(i, -semitones);
   }
   _plugin->noteMapChanged();
   setStatus(L"note map: " + mapRuleLabel(row));
}

std::wstring Gui::mapRuleLabel(int row) const {
   const NoteMap &map = _plugin->noteMap();
   if (row < 0 || size_t(row) >= map.rules.size())
      return std::wstring();
   const NoteMapRule &r = map.rules[size_t(row)];
   return midiKeyName(r.from) + L" -> " + midiKeyName(r.to);
}

// ------------------------------------------------------------------ direct keys
// Clicking one of the two keys of a rule opens it for typing: "C2", "F#3", "Gb3"
// or a plain number ("36") - the same spelling the plug-in prints.
void Gui::actMapKeyEdit(int row, int half) {
   const NoteMap &map = _plugin->noteMap();
   if (row < 0 || size_t(row) >= map.rules.size())
      return;

   // The field starts empty: what is on screen is only the name the key has now,
   // so typing "G5" replaces it instead of sticking two names together.
   _map_edit_row  = row;
   _map_edit_half = half;
   _map_edit_text.clear();
   if (_hwnd)
      SetFocus(_hwnd); // the typed characters have to arrive at this window
   if (_plugin)
      _plugin->log(CLAP_LOG_INFO, "gui: note map rule %d, %s key open for typing (now %s)", row,
                   half == 0 ? "source" : "target",
                   utf8FromWide(midiKeyName(half == 0 ? map.rules[size_t(row)].from
                                                      : map.rules[size_t(row)].to))
                       .c_str());
   setStatus(L"a mapping needs two different keys   (C2, F#3, Gb3 or 36   Enter takes it   "
             L"a key played on the input fills it as well)");
   invalidate();
}

// "learn": the table takes its keys from what is played on the input. A key is wanted twice -
// first the key as it stands in the file (the source), then the key that has to sound
// instead (the target). Pressing the button again while it says "listening" stops it.
// The rule is **not** written when the button is pressed: pressing learn only starts the
// listening, and the rule appears as soon as a key has really been detected on the input. A
// press that never hears a note therefore leaves the table exactly as it was.
void Gui::actMapLearn() {
   if (_map_listen) {
      stopMapLearn(L"note map: not listening any more");
      return;
   }
   armMapLearn(false);
}

// Start listening. `multi` is the "multiple learn" answer of the button's right click: when a
// rule is complete the table does not stop - the next key played on the input makes the next
// one, so a whole kit can be mapped by playing it through. The button ends it, and it is the
// button that says so ("listening").
void Gui::armMapLearn(bool multi) {
   _map_listen = true;
   _map_multi  = multi;
   // What to fill: a rule that is standing open for typing answers the played keys; with
   // nothing open the first key that arrives makes a new rule (see drainHeardNotes).
   _map_learn_row  = _map_edit_row;
   _map_learn_half = (_map_edit_row >= 0) ? _map_edit_half : 0;
   if (_map_edit_row >= 0)
      _map_edit_row = -1; // the input answers the field now, not the keyboard

   if (_map_learn_row >= 0)
      setStatus(L"note map: play a key - it becomes the source of this rule, then play the key it should sound as");
   else if (multi)
      setStatus(L"note map: listening - every pair of keys you play becomes a rule; press \"listening\" to stop");
   else
      setStatus(L"note map: play a key - it becomes the source of a new rule, then play the key it should sound as");
   _plugin->log(CLAP_LOG_INFO, "gui: the note map waits for a key from the input (%s learn, %s)",
                multi ? "multiple" : "single",
                _map_learn_row >= 0 ? "an open rule takes it" : "the first key played makes a new rule");
   invalidate();
}

void Gui::stopMapLearn(const wchar_t *why) {
   _map_listen     = false;
   _map_multi      = false;
   _map_learn_row  = -1;
   _map_learn_half = 0;
   if (why && *why)
      setStatus(why);
   _plugin->log(CLAP_LOG_INFO, "gui: the note map stopped listening for a key");
   invalidate();
}

// the menu of the "learn" button: the two ways it can listen
void Gui::openMapLearnMenu(float x, float y) {
   openContextMenu(MENU_MAP_LEARN, int(MAP_MENU_COUNT), x, y);
   setStatus(L"menu: how should learn listen?");
   _plugin->log(CLAP_LOG_INFO, "gui: the note map learn menu opened (%d command(s), %s)", int(MAP_MENU_COUNT),
                _map_listen ? "already listening" : "not yet");
}

void Gui::actMapLearnMenu(int item) {
   if (item != MAP_MENU_MULTI && item != MAP_MENU_SINGLE)
      return;
   const bool multi = (item == MAP_MENU_MULTI);
   if (_map_listen) {
      // Already listening: the menu only says how to go on. A rule that has taken its source
      // is left where it is, so the key that has been played is not thrown away.
      _map_multi = multi;
      setStatus(multi ? L"note map: listening - every pair of keys you play becomes a rule; press \"listening\" to stop"
                      : L"note map: listening - the rule that comes next is the last one");
      _plugin->log(CLAP_LOG_INFO, "gui: the note map switched to %s learn while it listened",
                   multi ? "multiple" : "single");
      invalidate();
      return;
   }
   armMapLearn(multi);
   _plugin->log(CLAP_LOG_INFO, "gui: the note map learn menu chose %s learn", multi ? "multiple" : "single");
}

// The key that arrived on the input, put into the rule that asked for it.
void Gui::applyMapLearnedKey(int row, int half, int key) {
   NoteMap &map = _plugin->noteMapRef();
   if (row < 0 || size_t(row) >= map.rules.size())
      return;
   key = std::max(0, std::min(127, key));

   NoteMapRule &r = map.rules[size_t(row)];
   if (half == 0) {
      // one rule per source key: when that key already maps somewhere, the rule that owns
      // it takes the place of this one instead - two rules for one key answer nothing
      for (size_t i = 0; i < map.rules.size(); ++i) {
         if (i != size_t(row) && map.rules[i].from == key) {
            r.from = map.rules[i].to;
            break;
         }
      }
      r.from = key;
      if (r.to == r.from) {
         const int suggest = map.suggestedTarget(r.from);
         r.to = suggest >= 0 ? suggest : ((r.from + 1) % 128);
      }
      _map_learn_half = 1; // the sound it should give comes next
      setStatus(L"note map: source " + midiKeyName(r.from) +
                L" - now play the key it should sound as");
      _plugin->log(CLAP_LOG_INFO, "gui: the note map row %d took its source from the input: %d", row,
                   r.from);
   } else {
      if (key == r.from) {
         setStatus(L"a mapping needs two different keys - play another one");
         _plugin->log(CLAP_LOG_INFO,
                      "gui: the note map ignored the key %d: a rule cannot map a key onto itself", key);
         return;
      }
      r.to          = key;
      r.enabled     = true;
      _map_learn_row  = -1; // the rule is complete
      _map_learn_half = 0;
      if (_map_listen && _map_multi) {
         // multiple learn: the table keeps listening, and the next key played on the input
         // makes the next rule. The "listening" button is what ends it.
         setStatus(L"note map: " + mapRuleLabel(row)
                   + L"   (multiple learn: play the next key you want mapped)");
         _plugin->log(CLAP_LOG_INFO,
                      "gui: the note map rule %d: %d -> %d (learned from the input, listening goes on)", row,
                      r.from, r.to);
      } else {
         _map_listen = false;
         _map_multi  = false;
         setStatus(L"note map: " + mapRuleLabel(row) + L"   (learned from the key you played)");
         _plugin->log(CLAP_LOG_INFO, "gui: the note map rule %d: %d -> %d (learned from the input)", row,
                      r.from, r.to);
      }
   }
   _map_edit_row = -1;
   _map_edit_text.clear();
   _plugin->noteMapChanged();
   invalidate();
}

bool Gui::editMapKeyChar(WCHAR ch) {
   if (_map_edit_row < 0)
      return false;
   const bool digit      = ch >= L'0' && ch <= L'9';
   const bool letter     = (ch >= L'a' && ch <= L'g') || (ch >= L'A' && ch <= L'G');
   const bool accidental = ch == L'#' || ch == L's' || ch == L'S' || ch == L'b' || ch == L'B';
   const bool sign       = ch == L'-' || ch == L'+';
   if (!digit && !letter && !accidental && !sign)
      return false;
   if (_map_edit_text.size() < 8)
      _map_edit_text.push_back(letter && ch >= L'a' ? WCHAR(ch - 32) : ch);
   invalidate();
   return true;
}

void Gui::commitMapKeyEdit(bool cancel) {
   if (_map_edit_row < 0)
      return;
   const int          row  = _map_edit_row;
   const int          half = _map_edit_half;
   const std::wstring typed = _map_edit_text;
   _map_edit_row  = -1;
   _map_edit_half = 0;
   _map_edit_text.clear();
   invalidate();

   if (cancel || typed.empty())
      return;

   const int key = parseMidiKey(typed);
   if (key < 0) {
      setStatus(L"a key is written C2, F#3, Gb3 - or its number, 36");
      return;
   }

   NoteMap &map = _plugin->noteMapRef();
   if (size_t(row) >= map.rules.size())
      return;
   const NoteMapRule &r = map.rules[size_t(row)];
   const int          from = half == 0 ? key : r.from;
   const int          to   = half == 1 ? key : r.to;
   if (from == to) {
      setStatus(L"a mapping needs two different keys (" + midiKeyName(from) + L" -> " + midiKeyName(to)
                + L")");
      return;
   }
   if (!map.setRuleKeys(size_t(row), from, to)) {
      setStatus(L"another rule already maps " + midiKeyName(from));
      return;
   }
   _plugin->noteMapChanged();
   setStatus(L"note map: " + mapRuleLabel(row));
   _plugin->log(CLAP_LOG_INFO, "gui: note map rule %d typed in: %d -> %d", row, from, to);
}

// ------------------------------------------------------------------- presets
// The list is read from disk when the tab opens and after every save or removal,
// so a folder edited by hand shows up without restarting the DAW.
void Gui::refreshMapPresets() {
   _map_presets       = _plugin ? _plugin->noteMapPresetNames() : std::vector<std::wstring>();
   _map_presets_known = true;
}

void Gui::actMapNameEdit(bool on) {
   if (!on) {
      _map_name_edit = false;
      _map_name_text.clear();
      invalidate();
      return;
   }
   _map_name_edit = true;
   _map_name_text = _plugin->mapPresetName();
   if (_hwnd)
      SetFocus(_hwnd);
   setStatus(L"preset name: type a name, Enter keeps it, then save writes the file");
   invalidate();
}

bool Gui::editMapNameChar(WCHAR ch) {
   if (!_map_name_edit)
      return false;
   const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z')
                   || (ch >= L'0' && ch <= L'9') || ch == L' ' || ch == L'_' || ch == L'-'
                   || ch >= 0x80; // a Japanese name is fine as well
   if (!ok)
      return false;
   if (_map_name_text.size() < 64)
      _map_name_text.push_back(ch);
   invalidate();
   return true;
}

void Gui::commitMapNameEdit(bool cancel) {
   if (!_map_name_edit)
      return;
   const std::wstring typed = _map_name_text;
   _map_name_edit = false;
   _map_name_text.clear();
   invalidate();

   if (cancel)
      return;
   const std::wstring clean = sanitizeMapPresetName(typed);
   if (clean.empty()) {
      if (!typed.empty())
         setStatus(L"that name cannot be used for a file");
      return;
   }
   _plugin->setMapPresetName(clean);
   setStatus(L"preset name: " + clean + L"   (save writes the file)");
}

void Gui::actMapSavePreset() {
   if (_map_name_edit)
      commitMapNameEdit(false); // whatever was typed is the name to use

   std::wstring err;
   if (!_plugin->saveNoteMapPreset(_plugin->mapPresetName(), &err)) {
      setStatus(err.empty() ? L"a preset needs a name" : L"could not save the preset: " + err);
      return;
   }
   refreshMapPresets();
   setStatus(L"note map preset saved: " + _plugin->mapPresetName() + L"  ("
                 + std::to_wstring(_plugin->noteMap().count()) + L" rule(s))",
             true);
   invalidate();
}

void Gui::actMapLoadPreset(int index) {
   if (!_map_presets_known)
      refreshMapPresets();
   if (index < 0 || size_t(index) >= _map_presets.size())
      return;

   std::wstring err;
   if (!_plugin->loadNoteMapPreset(_map_presets[size_t(index)], &err)) {
      setStatus(err.empty() ? L"that preset could not be read" : L"could not read the preset: " + err);
      return;
   }
   refreshMapPresets();
   setStatus(L"preset loaded: " + _plugin->mapPresetName() + L"  ("
                 + std::to_wstring(_plugin->noteMap().count()) + L" rule(s)   "
                 + _plugin->noteMap().describe(4) + L")",
             true);
   invalidate();
}

void Gui::actMapDeletePreset(int index) {
   if (!_map_presets_known)
      refreshMapPresets();
   if (index < 0 || size_t(index) >= _map_presets.size())
      return;

   const std::wstring gone = _map_presets[size_t(index)];
   std::wstring       err;
   if (!_plugin->deleteNoteMapPreset(gone, &err)) {
      setStatus(err.empty() ? L"that preset could not be removed" : L"could not remove it: " + err);
      return;
   }
   refreshMapPresets();
   setStatus(L"note map preset removed: " + gone);
   invalidate();
}

// --------------------------------------------- asking before a preset goes away (0.16.1)
// A note map, a built-in kit and a colour scheme are all kept as one file per name, and one
// click on the "x" of their row used to be enough to lose one. Now the row puts a question in
// front of the window - the name, the folder, and what stays untouched - and only OK answers
// it. The settings pop-up carries the switch that turns the question off for somebody who is
// tidying a preset folder out and does not want to answer twelve times.
std::wstring Gui::presetKindWord(int kind) const {
   switch (kind) {
      case PRESET_KIT:    return L"kit";
      case PRESET_SCHEME: return L"colour scheme";
      default:            return L"note map";
   }
}

std::wstring Gui::presetNameOf(int kind, int index) const {
   switch (kind) {
      case PRESET_KIT:
         if (index >= 0 && size_t(index) < _syn_presets.size())
            return _syn_presets[size_t(index)];
         break;
      case PRESET_SCHEME:
         if (index >= 0 && size_t(index) < _col_presets.size())
            return _col_presets[size_t(index)];
         break;
      default:
         if (index >= 0 && size_t(index) < _map_presets.size())
            return _map_presets[size_t(index)];
         break;
   }
   return std::wstring();
}

void Gui::askPresetDelete(int kind, int index) {
   if (!_plugin)
      return;
   // The index belongs to the list that was read while the pop-up stood open - make sure
   // there is one before trusting it.
   if (kind == PRESET_MAP && !_map_presets_known)
      refreshMapPresets();
   if (kind == PRESET_KIT && !_syn_presets_known)
      refreshSynthPresets();
   if (kind == PRESET_SCHEME && !_col_presets_known)
      refreshThemePresets();

   const std::wstring name = presetNameOf(kind, index);
   if (name.empty())
      return;

   if (!_plugin->confirmPresetDelete()) {
      // The switch says: do not ask. Say so once in the log, then remove it.
      _plugin->log(CLAP_LOG_INFO, "gui: the %s preset \"%s\" is removed without asking (the settings row switched the question off)",
                   utf8FromWide(presetKindWord(kind)).c_str(), utf8FromWide(name).c_str());
      removePreset(kind, index);
      return;
   }

   _ask_open  = true;
   _ask_kind  = kind;
   _ask_index = index;
   _ask_name  = name;
   setStatus(L"remove the " + presetKindWord(kind) + L" preset \"" + name + L"\"?  OK removes the file, Cancel keeps it");
   _plugin->log(CLAP_LOG_INFO, "gui: the window asks before the %s preset \"%s\" is removed",
                utf8FromWide(presetKindWord(kind)).c_str(), utf8FromWide(name).c_str());
   invalidate();
}

// The removal itself, for both ways in: the question answered OK, or the settings switch
// saying that no question is to be put. Which row is meant is the index of the list that
// stands on screen, and each of the three commands re-reads its folder afterwards, so the
// row the pointer pressed is the one that goes.
void Gui::removePreset(int kind, int index) {
   switch (kind) {
      case PRESET_KIT:    actSynthDeletePreset(index); break;
      case PRESET_SCHEME: actColourPresetDelete(index); break;
      default:            actMapDeletePreset(index); break;
   }
}

void Gui::answerPresetDelete(bool ok) {
   if (!_plugin || !_ask_open)
      return;
   const int          kind = _ask_kind;
   const int          index = _ask_index;
   const std::wstring name = _ask_name;
   _ask_open  = false;
   _ask_kind  = PRESET_MAP;
   _ask_index = -1;
   _ask_name.clear();
   if (!ok) {
      setStatus(L"kept: the " + presetKindWord(kind) + L" preset \"" + name + L"\" is still there");
      _plugin->log(CLAP_LOG_INFO, "gui: removing the %s preset \"%s\" was cancelled",
                   utf8FromWide(presetKindWord(kind)).c_str(), utf8FromWide(name).c_str());
      invalidate();
      return;
   }
   removePreset(kind, index);
}

// ------------------------------------------------------------------ settings
// The pop-up that holds the two folders the plug-in works with. BROWSE, RESCAN and
// OUT FOLDER used to sit in the toolbar; they live here now, next to the path they
// change - and the path is a text box, so it can be typed or pasted in as well.
void Gui::actSettings(bool on) {
   if (_settings_open == on) {
      if (!on)
         return;
   }
   _settings_open = on;
   _set_field     = -1;
   _set_text.clear();
   _user_name_edit = -1; // a half-typed branch name is left behind with the pop-up
   _user_name_text.clear();
   if (on) {
      if (_hwnd)
         SetFocus(_hwnd); // the fields take typed paths
      setStatus(L"settings: the library folder and the export folder");
      _plugin->log(CLAP_LOG_INFO, "gui: the settings pop-up opened");
   } else {
      setStatus(L"the settings pop-up was closed");
      _plugin->log(CLAP_LOG_INFO, "gui: the settings pop-up closed");
   }
   invalidate();
}

void Gui::actSettingsField(int which) {
   // The box starts empty and shows the path in use as a placeholder: what is
   // typed is what gets set, so a path can be typed in from scratch (or pasted)
   // without the old one getting mixed into it. The AUTO / TEMP buttons reset.
   _set_field = which;
   _set_text.clear();
   if (_hwnd)
      SetFocus(_hwnd);
   if (which == 0)
      setStatus(L"library folder: type or paste a path, Enter takes it, Esc keeps the old one");
   else if (which == 2)
      setStatus(L"user midi folder: your own patterns, shown last in the LIBRARY pane");
   else if (which == 3)
      setStatus(L"colour scheme: type the name of a saved scheme (Default, my room...), Enter takes it");
   else
      setStatus(L"export folder: type or paste a path, Enter takes it, Esc keeps the old one");
   invalidate();
}

bool Gui::editSettingsChar(WCHAR ch) {
   if (_set_field < 0)
      return false;
   if (ch < 32 || ch == L'\r' || ch == L'\n' || ch == L'\t')
      return false;
   if (_set_text.size() < 1024)
      _set_text.push_back(ch);
   invalidate();
   return true;
}

void Gui::commitSettingsField(bool cancel) {
   if (_set_field < 0)
      return;
   const int          which = _set_field;
   const std::wstring typed = _set_text;
   _set_field = -1;
   _set_text.clear();
   invalidate();

   if (cancel)
      return;

   // Nothing typed: the path stays as it is (AUTO / TEMP reset it, typing replaces it; the
   // user's own folders are only ever added to, never replaced)
   const std::wstring clean = trimPathCopy(typed);
   if (clean.empty()) {
      if (which == 3)
         setStatus(L"the colour scheme stayed " + _plugin->themeName());
      else if (which == 2)
         setStatus(L"the list of your own midi folders stayed as it is ("
                   + std::to_wstring(_plugin->userFolders().size()) + L" folder(s))");
      else
         setStatus(which == 0 ? L"the library folder stayed " + _plugin->rootFolder()
                              : L"the export folder stayed " + _plugin->exportFolder());
      return;
   }

   if (which == 3) {
      // A scheme is called up by name: a name that exists in the scheme folder is
      // pulled in, anything else is refused with what the folder does hold.
      refreshThemePresets();
      applyThemeName(clean, true);
      return;
   }

   if (which == 2) {
      // One's own patterns: every folder of the list joins the LIBRARY tree as a branch of its
      // own. A folder that cannot be opened is kept as an empty branch rather than refused -
      // the drive may simply be away at the moment. Typing here adds a folder to the list;
      // a path already listed is not edited in place (take its row out, add the other one).
      addUserFolder(clean);
      return;
   }

   if (which == 0) {
      // A typed path is checked by the scanner itself: an unreadable folder leaves
      // the library empty and the status line says so, rather than being refused.
      _plugin->setRootFolder(clean);
      _rows_dirty = true;
      refreshMapPresets();
      setStatus(L"library folder: " + clean);
      _plugin->log(CLAP_LOG_INFO, "gui: the library folder was typed in: %s",
                   utf8FromWide(clean).c_str());
   } else {
      _plugin->setExportFolder(clean);
      setStatus(L"export folder: " + clean);
      _plugin->log(CLAP_LOG_INFO, "gui: the export folder was typed in: %s",
                   utf8FromWide(clean).c_str());
   }
}

void Gui::actSetRootBrowse() {
   browseForFolder();
   refreshMapPresets();
}

void Gui::actSetRootAuto() {
   _plugin->setRootFolder(std::wstring());
   _rows_dirty = true;
   setStatus(L"the library folder is detected again");
   _plugin->log(CLAP_LOG_INFO, "gui: the library folder is detected again");
   invalidate();
}

void Gui::actSetRescan() {
   _plugin->rescanRoot();
   _rows_dirty = true;
   setStatus(L"rescanning the library");
   invalidate();
}

void Gui::actSetExportBrowse() { actExportFolder(); }

void Gui::actSetExportTemp() {
   _plugin->setExportFolder(std::wstring());
   setStatus(L"the export folder is the temp folder again");
   _plugin->log(CLAP_LOG_INFO, "gui: the export folder went back to the temp folder");
   invalidate();
}

// The user's own MIDI folders. Each one joins the LIBRARY tree as a branch of its own, last
// in the pane: "USER MIDI <n>", or the name set for it (0.15.3). The settings pop-up lists them,
// and this is where every change of that list is carried to the plug-in.
void Gui::setUserFoldersEdit(const std::vector<UserFolder> &list) {
   _plugin->setUserFolders(list);
   _rows_dirty = true;
   if (_user_name_edit >= int(_plugin->userFolders().size()))
      _user_name_edit = -1; // the row whose name was being typed is gone
   invalidate();
}

// The line above the list only ever adds: the path of a folder that is already listed is not
// corrected in place, that row leaves with its "x" and the other folder comes in here.
void Gui::addUserFolder(const std::wstring &path) {
   const std::wstring clean = trimPathCopy(path);
   if (clean.empty()) {
      setStatus(L"a folder of your own: type or paste a path, or press BROWSE");
      return;
   }
   std::vector<UserFolder> list = _plugin->userFolders();
   // the same folder twice is one branch, not two
   for (const UserFolder &u : list) {
      if (_wcsicmp(u.path.c_str(), clean.c_str()) == 0) {
         setStatus(L"that folder is already listed: " + clean);
         _plugin->log(CLAP_LOG_INFO, "gui: the user midi folder %s was already listed",
                      utf8FromWide(clean).c_str());
         invalidate();
         return;
      }
   }
   list.push_back(UserFolder{clean, std::wstring()});
   setStatus(L"user midi folder added: " + clean + L" (branch \""
             + userBranchName(list.back(), list.size() - 1) + L"\")");
   _plugin->log(CLAP_LOG_INFO, "gui: the user midi folder was added: %s (%zu folder(s))",
                utf8FromWide(clean).c_str(), list.size());
   setUserFoldersEdit(list);
}

void Gui::actSetUserAdd() {
   const std::wstring typed = _set_text;
   _set_field = -1; // the add line is done with: what was typed is in the list now
   _set_text.clear();
   addUserFolder(typed);
}

void Gui::actSetUserBrowse() {
   const std::wstring path = pickFolderDialog(L"Pick your own MIDI folder");
   if (path.empty()) {
      setStatus(L"the user midi folder was not changed");
      return;
   }
   addUserFolder(path);
}

// one folder leaves the list: the "x" of its row. There is no button that empties the whole
// list - the rows are taken one at a time (0.15.3).
void Gui::actSetUserRowDelete(int index) {
   std::vector<UserFolder> list = _plugin->userFolders();
   if (index < 0 || index >= int(list.size()))
      return;
   const std::wstring gone = list[size_t(index)].path;
   // the stars measured from the folders behind this one move up a place, and the stars of the
   // folder itself leave with it - a reference measured from a folder that is gone would land
   // on another folder's place (0.15.3)
   _plugin->shiftUserFavourites(size_t(index));
   list.erase(list.begin() + long(index));
   setStatus(L"user midi folder taken away: " + gone);
   _plugin->log(CLAP_LOG_INFO, "gui: the user midi folder %s was taken away (%zu left)",
                utf8FromWide(gone).c_str(), list.size());
   setUserFoldersEdit(list);
}

void Gui::actSetUserRowShow(int index) {
   const std::vector<UserFolder> list = _plugin->userFolders();
   if (index < 0 || index >= int(list.size()))
      return;
   revealFolder(list[size_t(index)].path, L"user midi");
}

// the branch name of a row: click the name cell, type, Enter. An empty name means the default
// again ("USER MIDI <n>"), which is what the row shows while nothing was typed.
void Gui::actSetUserRowName(int index) {
   const std::vector<UserFolder> list = _plugin->userFolders();
   if (index < 0 || index >= int(list.size()))
      return;
   if (_set_field >= 0)
      commitSettingsField(true); // the add line is not being typed into any more
   _user_name_edit = index;
   _user_name_text = list[size_t(index)].name;
   if (_hwnd)
      SetFocus(_hwnd);
   setStatus(L"branch name of folder " + std::to_wstring(index + 1)
             + L": type one and press Enter (it is \""
             + userBranchName(list[size_t(index)], size_t(index)) + L"\" now)");
   invalidate();
}

bool Gui::editUserChar(WCHAR ch) {
   if (_user_name_edit < 0)
      return false;
   if (ch < 32 || ch == L'\r' || ch == L'\n' || ch == L'\t')
      return false;
   if (_user_name_text.size() < 96)
      _user_name_text.push_back(ch);
   invalidate();
   return true;
}

void Gui::commitUserNameEdit(bool cancel) {
   const int index = _user_name_edit;
   if (index < 0)
      return;
   _user_name_edit = -1;
   if (cancel) {
      setStatus(L"the branch name stayed as it was");
      invalidate();
      return;
   }
   std::vector<UserFolder> list = _plugin->userFolders();
   if (index >= int(list.size())) {
      invalidate();
      return;
   }
   list[size_t(index)].name = trimPathCopy(_user_name_text); // empty = "USER MIDI <n>" again
   const std::wstring branch = userBranchName(list[size_t(index)], size_t(index));
   setStatus(L"branch " + std::to_wstring(index + 1) + L" reads \"" + branch + L"\" now");
   _plugin->log(CLAP_LOG_INFO, "gui: the user midi branch %d was named \"%s\"", index + 1,
                utf8FromWide(branch).c_str());
   setUserFoldersEdit(list);
}

// The two "show this folder in Explorer" commands of the settings pop-up.
void Gui::revealFolder(const std::wstring &dir, const wchar_t *what) {
   if (dir.empty()) {
      setStatus(std::wstring(L"the ") + what + L" folder is not reachable");
      return;
   }
   std::wstring err;
   if (!revealInExplorer(_hwnd, dir, &err)) {
      setStatus(L"Explorer refused to open " + dir);
      _plugin->log(CLAP_LOG_WARNING, "gui: could not show the %s folder: %s", utf8FromWide(what).c_str(),
                   utf8FromWide(err).c_str());
      return;
   }
   setStatus(L"showing " + dir, true);
   _plugin->log(CLAP_LOG_INFO, "gui: showing the %s folder: %s", utf8FromWide(what).c_str(),
                utf8FromWide(dir).c_str());
}

void Gui::actSetExportReveal() { revealFolder(_plugin->exportFolder(), L"export"); }

void Gui::actSetPresetReveal() {
   // the folder is created on demand, so clicking SHOW right after opening the map
   // tab cannot fail with "the path is gone"
   const std::wstring dir = _plugin->noteMapPresetFolder();
   if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES)
      _plugin->noteMapPresetNames(); // fills the folder in
   revealFolder(dir, L"note map preset");
}

// ------------------------------------------------------------------ colour scheme
// Pull the scheme the project names into the window. A name that has no file behind it
// (a project carried to another machine, a scheme deleted by hand) falls back to the
// colours this build was shipped with and says so in the log: a window that cannot be
// read because of its colours is worse than one that looks standard.
void Gui::loadTheme() {
   if (!_plugin)
      return;
   Theme found = standardTheme();
   if (!_plugin->themeName().empty() && _plugin->themeName() != L"Default") {
      std::wstring err;
      if (!_plugin->loadThemePreset(_plugin->themeName(), found, &err)) {
         _plugin->log(CLAP_LOG_INFO, "gui: the scheme \"%s\" is not in the folder - the standard "
                                     "colours are used (%s)",
                      utf8FromWide(_plugin->themeName()).c_str(), utf8FromWide(err).c_str());
         found = standardTheme();
      }
   }
   _theme = found;
   applyTheme();
}

void Gui::applyThemeName(const std::wstring &name, bool announce) {
   if (name.empty())
      return;
   Theme      found{};
   std::wstring err;
   if (!_plugin->loadThemePreset(name, found, &err)) {
      refreshThemePresets();
      std::wstring list;
      for (const auto &p : _col_presets) {
         if (!list.empty())
            list += L", ";
         list += p;
      }
      setStatus(L"there is no saved scheme called \"" + name + L"\""
                + (list.empty() ? L" - none is saved yet" : L" - saved: " + list));
      _plugin->log(CLAP_LOG_WARNING, "gui: no such colour scheme: %s", utf8FromWide(name).c_str());
      return;
   }
   _theme = found;
   _plugin->setThemeName(name);
   applyTheme();
   if (announce) {
      setStatus(L"colour scheme: " + name);
      _plugin->log(CLAP_LOG_INFO, "gui: the colour scheme \"%s\" was pulled in", utf8FromWide(name).c_str());
   }
}

void Gui::refreshThemePresets() {
   _col_presets       = _plugin->themePresetNames();
   _col_presets_known = true;
}

// "\u25C0" / "\u25B6" walk through the saved schemes. The name in use takes part in the
// walk, so pressing the arrow twice gets back to where one started.
void Gui::actThemeStep(int dir) {
   refreshThemePresets();
   if (_col_presets.empty()) {
      applyThemeName(L"Default", true);
      return;
   }
   const std::wstring now = _plugin->themeName();
   int                at  = -1;
   for (size_t i = 0; i < _col_presets.size(); ++i)
      if (_col_presets[i] == now)
         at = int(i);
   if (at < 0)
      at = 0;
   else
      at = ((at + dir) % int(_col_presets.size()) + int(_col_presets.size())) % int(_col_presets.size());
   applyThemeName(_col_presets[size_t(at)], true);
}

void Gui::actThemeReset() {
   _theme = standardTheme();
   _plugin->setThemeName(L"Default");
   applyTheme();
   setStatus(L"colour scheme: Default - the colours this build started with");
   _plugin->log(CLAP_LOG_INFO, "gui: the colour scheme went back to the standard one");
}

void Gui::actThemeSave() {
   // the name typed into the box wins over the scheme in use: that is how a set of
   // colours gets a name of its own
   std::wstring name = !_col_name_text.empty() ? _col_name_text : _plugin->themeName();
   if (name.empty()) {
      setStatus(L"a colour scheme needs a name: type one in the box, then press save");
      return;
   }
   std::wstring err;
   if (!_plugin->saveThemePreset(name, _theme, &err)) {
      setStatus(L"the scheme could not be saved: " + err);
      _plugin->log(CLAP_LOG_WARNING, "gui: the colour scheme could not be saved: %s",
                   utf8FromWide(err).c_str());
      return;
   }
   _theme.name = sanitizePresetName(name, L"scheme");
   refreshThemePresets();
   setStatus(L"colour scheme saved as \"" + _theme.name + L"\"");
}

// The editor opens on top of the settings pop-up, and closes back onto it.
void Gui::actThemeEdit(bool on) {
   if (on == _col_open)
      return;
   _col_open = on;
   if (on) {
      _settings_open    = true;
      _col_name_edit    = false;
      _col_name_text.clear();
      refreshThemePresets();
      setStatus(L"colours: the chip cycles a colour, - / + step its lightness, save keeps the set");
      _plugin->log(CLAP_LOG_INFO, "gui: the colour editor opened (%d colours, %d saved scheme(s))",
                   themeSlotCount(), int(_col_presets.size()));
   } else {
      setStatus(L"the colour editor was closed");
      _plugin->log(CLAP_LOG_INFO, "gui: the colour editor closed");
   }
   invalidate();
}

// The big chip of a row is the colour in use: a click on it walks that slot through the
// candidate colours of its own kind. A click on one of the small swatches takes that one.
void Gui::actColourChipStep(int slot, int nth) {
   if (slot < 0 || slot >= themeSlotCount())
      return;
   const std::vector<uint32_t> &ramp = themeCandidates(slot);
   if (ramp.empty())
      return;
   if (nth >= 0 && nth < int(ramp.size())) {
      _theme[slot] = ramp[size_t(nth)];
   } else {
      int at = 0;
      for (size_t i = 0; i < ramp.size(); ++i)
         if (ramp[i] == _theme[slot])
            at = int(i) + 1;
      _theme[slot] = ramp[size_t(at % ramp.size())];
   }
   applyTheme();
   setStatus(L"colour changed: " + wideFromUtf8(themeSlotNames()[slot]) + L" = " + themeColourText(_theme[slot])
             + L" - save keeps the whole set under a name");
   _plugin->log(CLAP_LOG_INFO, "gui: colour %s set to %s (a click cycles the candidates of that slot)",
                themeSlotNames()[slot], utf8FromWide(themeColourText(_theme[slot])).c_str());
}

void Gui::actColourStep(int slot, int dir) {
   if (slot < 0 || slot >= themeSlotCount())
      return;
   _theme[slot] = themeShiftLightness(_theme[slot], dir * 0.12);
   applyTheme();
   _plugin->log(CLAP_LOG_INFO, "gui: colour %s stepped to %s", themeSlotNames()[slot],
                utf8FromWide(themeColourText(_theme[slot])).c_str());
}

// Any colour at all: the system's picker for one slot. The candidate row of a slot is only
// what this build suggests - a user who wants a specific colour (a brand colour, a dimmed
// amber that still reads on a bright monitor) picks it here. The chosen colour goes through
// the same save path as a stepped one, so it lands in <name>.tmtheme.
void Gui::actColourPick(int slot) {
   if (slot < 0 || slot >= themeSlotCount())
      return;

   if (!_col_custom[0]) {
      // a first spread for the "Define custom colors" row, so it does not start out empty
      static const COLORREF seed[16] = {RGB(232, 62, 84),  RGB(255, 121, 198), RGB(121, 192, 255),
                                        RGB(139, 233, 253), RGB(80, 250, 123),  RGB(167, 255, 143),
                                        RGB(255, 230, 83),  RGB(255, 184, 107), RGB(189, 147, 249),
                                        RGB(224, 108, 117), RGB(209, 154, 102), RGB(92, 99, 112),
                                        RGB(40, 44, 52),    RGB(33, 37, 43),    RGB(255, 255, 255),
                                        RGB(0, 0, 0)};
      for (int i = 0; i < 16; ++i)
         _col_custom[i] = seed[i];
   }

   // A scheme colour is 0xRRGGBBAA (see theme.cpp / parseThemeColourText), so the picker's
   // COLORREF - which is 0x00BBGGRR - has to be taken apart the other way round than it used
   // to be: the old spelling put red where green stands, which is why a colour picked here
   // came back as something else entirely.
   const uint32_t cur = _theme[slot];
#if defined(_WIN32)
   CHOOSECOLORW   cc  = {};
   cc.lStructSize  = sizeof(cc);
   cc.hwndOwner    = _hwnd;
   cc.lpCustColors = reinterpret_cast<LPDWORD>(_col_custom);
   cc.rgbResult    = themeRefFromColour(cur); // the picker speaks COLORREF, the slot does not
   cc.Flags        = CC_RGBINIT | CC_SOLIDCOLOR | CC_ANYCOLOR;

   if (!ChooseColorW(&cc)) {
      const DWORD err = CommDlgExtendedError();
      if (err) {
         wchar_t buf[96];
         ezSwprintf(buf, 96, L"the colour picker could not open (#0x%X)", unsigned(err));
         setStatus(buf);
         _plugin->log(CLAP_LOG_WARNING, "gui: the colour picker failed (#0x%X)", unsigned(err));
      } else {
         setStatus(L"the colour picker was closed - nothing changed");
         _plugin->log(CLAP_LOG_INFO, "gui: the colour picker for %s was cancelled",
                      themeSlotNames()[slot]);
      }
      return;
   }

   _theme[slot] = themeColourFromRef(cc.rgbResult); // the picker's COLORREF into 0xRRGGBBAA
#else
   // The Mac has no ChooseColorW. A colour well in a small modal window answers the same
   // question; the fifteen slots of the Windows dialog are the sixteen custom colours this
   // window keeps, spelled 0xRRGGBB instead of the COLORREF order.
   auto        swap_rb = [](uint32_t ref) { return ((ref & 0xFFu) << 16) | (ref & 0xFF00u) | ((ref >> 16) & 0xFFu); };
   uint32_t    custom[16];
   for (int i = 0; i < 16; ++i)
      custom[i] = swap_rb(_col_custom[i]);

   // 0xRRGGBBAA of the scheme slot -> 0xRRGGBB for the panel
   uint32_t chosen = ((cur >> 24) & 0xFFu) | (((cur >> 16) & 0xFFu) << 8) | (((cur >> 8) & 0xFFu) << 16);
   if (!os::pickColour(_hwnd, &chosen, custom, 16)) {
      setStatus(L"the colour picker was closed - nothing changed");
      _plugin->log(CLAP_LOG_INFO, "gui: the colour picker for %s was cancelled",
                   themeSlotNames()[slot]);
      return;
   }
   for (int i = 0; i < 16; ++i)
      _col_custom[i] = swap_rb(custom[i]);
   _theme[slot] = (chosen << 8) | 0xFFu; // back into the scheme's 0xRRGGBBAA
#endif
   applyTheme();
   wchar_t buf[128];
   ezSwprintf(buf, 128, L"any colour taken for %hs", themeSlotNames()[slot]);
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: colour %s picked by hand: %s", themeSlotNames()[slot],
                utf8FromWide(themeColourText(_theme[slot])).c_str());
}

void Gui::actColourPresetDelete(int index) {
   if (index < 0 || index >= int(_col_presets.size()))
      return;
   const std::wstring name = _col_presets[size_t(index)];
   std::wstring       err;
   if (!_plugin->deleteThemePreset(name, &err)) {
      setStatus(L"the scheme could not be removed: " + err);
      return;
   }
   refreshThemePresets();
   if (_plugin->themeName() == name)
      loadTheme();
   setStatus(L"scheme removed: " + name);
   _plugin->log(CLAP_LOG_INFO, "gui: the colour scheme \"%s\" was removed", utf8FromWide(name).c_str());
}

void Gui::actThemePresetFolder() {
   const std::wstring dir = _plugin->themePresetFolder();
   if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES)
      _plugin->themePresetNames(); // the folder is created on demand
   revealFolder(dir, L"colour scheme");
}

void Gui::actThemeNameEdit(bool on) {
   _col_name_edit = on;
   if (on) {
      _col_name_text = _plugin->themeName() == L"Default" ? std::wstring() : _plugin->themeName();
      if (_hwnd)
         SetFocus(_hwnd);
      setStatus(L"scheme name: type a name, Enter saves these colours under it");
   } else {
      _col_name_text.clear();
   }
   invalidate();
}

bool Gui::editThemeNameChar(WCHAR ch) {
   if (!_col_name_edit)
      return false;
   if (ch < 32 || ch == L'\r' || ch == L'\n' || ch == L'\t')
      return false;
   if (_col_name_text.size() < 64)
      _col_name_text.push_back(ch);
   invalidate();
   return true;
}

void Gui::commitThemeNameEdit(bool cancel) {
   if (!_col_name_edit)
      return;
   const std::wstring typed = _col_name_text;
   _col_name_edit = false;
   _col_name_text.clear();
   invalidate();
   if (cancel || typed.empty())
      return;
   _col_name_text = typed; // what actThemeSave reads as the new name
   actThemeSave();
   _col_name_text.clear();
   invalidate();
}

// ------------------------------------------------- the loop range of the ARRANGE view
// The range lives in the ruler of the ARRANGE pane: its band is dragged by the middle,
// its two ends resize it, and the header carries the three commands - "loop" switches
// the range on and off, "+ loop" takes it from the selected clips, "x loop" removes it.
// The numbers are arrangement beats, the very coordinates the ruler, the playhead and
// the DAW all read, so a pass that reaches the right end jumps back to where the band
// begins. With the switch off the band is still drawn and still movable - it simply
// does nothing to playback.
double Gui::loopStart() const {
   if (!_plugin)
      return 0.0;
   // While a drag moves the band, the ruler shows the dragged range: the plug-in is only
   // told once the button comes up, so a plan is not rebuilt on every pixel.
   if (_drag_loop != 0)
      return _drag_loop_a;
   return _plugin->loopStart();
}

double Gui::loopEnd() const {
   if (!_plugin)
      return 0.0;
   if (_drag_loop != 0)
      return _drag_loop_b;
   return _plugin->loopEnd();
}

bool Gui::loopOn() const { return _plugin ? _plugin->loopActive() : false; }

void Gui::setLoopRange(double from_beat, double to_beat, bool announce) {
   if (!_plugin)
      return;
   Arrangement &arr = _plugin->arrangement();
   double       a   = std::max(0.0, std::min(from_beat, to_beat));
   double       b   = std::max(0.0, std::max(from_beat, to_beat));
   if (!shiftDown()) { // the pane's snap grid; hold Shift to place an end exactly
      a = arr.snapValue(a);
      b = arr.snapValue(b);
   }
   if (b - a < 1e-9) {
      setStatus(L"a loop range needs two different ends - drag the band along the ruler");
      return;
   }
   _plugin->setLoopRange(a, b); // writes the project, rebuilds the plan, logs
   if (announce) {
      wchar_t buf[192];
      ezSwprintf(buf, 192, L"loop range: beat %.2f .. %.2f (%.2f beats) - \"loop\" switches it %s", a, b, b - a,
                    _plugin->loopActive() ? L"off" : L"on");
      setStatus(buf);
   }
   invalidate();
}

// "+ loop": the range the selected clips cover. Nothing selected is not a mistake - the
// whole arrangement is what "loop this" means then.
void Gui::actLoopFromSelection() {
   if (!_plugin)
      return;
   Arrangement &arr = _plugin->arrangement();
   double       a   = 0.0;
   double       b   = 0.0;
   int          n   = 0;
   for (const Clip &c : arr.clips) {
      if (!c.selected)
         continue;
      const double end = c.start_beat + (c.length_beats > 0.0 ? c.length_beats : 0.0);
      if (n == 0) {
         a = c.start_beat;
         b = end;
      } else {
         a = std::min(a, c.start_beat);
         b = std::max(b, end);
      }
      ++n;
   }
   if (n == 0) {
      a = 0.0;
      b = arr.endBeat();
      setStatus(L"nothing was selected, so the loop range is the whole arrangement");
   }
   if (b - a < 1e-9) {
      setStatus(L"there is nothing to loop yet - place a pattern with \"+ place\" first");
      return;
   }
   setLoopRange(a, b, false);
   if (!_plugin->loopActive())
      _plugin->setLoopActive(true); // a range taken by hand is meant to be heard
   wchar_t buf[192];
   ezSwprintf(buf, 192, L"loop beats %.2f .. %.2f over %d clip%s - playback jumps back at the right end", a, b, n,
                 n == 1 ? L"" : L"s");
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: the loop range was taken from %d selected clip(s): %.2f .. %.2f", n, a, b);
   invalidate();
}

// The "loop" button of the arrange header: the same range, heard or not.
void Gui::actArrangeLoopToggle() {
   if (!_plugin)
      return;
   if (!_plugin->hasLoopRange()) {
      // Nothing is drawn yet, so the first press asks for a range: take one from the
      // selection (or the whole arrangement) and start looping at once.
      actLoopFromSelection();
      return;
   }
   const bool on = !_plugin->loopActive();
   _plugin->setLoopActive(on);
   wchar_t buf[192];
   ezSwprintf(buf, 192, L"the loop range beats %.2f .. %.2f is %s", _plugin->loopStart(), _plugin->loopEnd(),
                 on ? L"ON - playback wraps inside it" : L"off - playback runs past it");
   setStatus(buf);
   invalidate();
}

void Gui::actLoopClear() {
   if (!_plugin)
      return;
   _plugin->clearLoopRange();
   setStatus(L"the loop range is gone - the arrangement plays through to its end");
   invalidate();
}

// One step of a band drag: 1 = its middle (the whole range follows), 2 = its left end,
// 3 = its right end. Everything is computed from the range as it was when the drag was
// grabbed, so a drag never piles up its own steps, and the pointer's beat is turned onto
// the pane's snap grid unless Shift is held. While the drag runs the range lives here
// only (Gui::loopStart / loopEnd hand it to the painter): the plug-in learns about it
// when the button comes up, which is when the preview plan is rebuilt.
void Gui::applyLoopDrag(double beat_now) {
   if (!_plugin || _drag_loop == 0)
      return;
   Arrangement &arr = _plugin->arrangement();
   double       delta = beat_now - _drag_loop_beat;
   if (!shiftDown()) {
      // Snap the end that is being dragged to the pane's grid, measured from where that
      // end was when the drag was grabbed. The pointer itself is rarely exactly on the
      // grabbed end, so the anchor - not the press position - is what the grid is
      // applied to; otherwise a drag would only ever move the range by the pointer's
      // own offset from the end.
      const double anchor  = (_drag_loop == 3) ? _drag_orig_len : _drag_orig_start;
      const double snapped = arr.snapValue(anchor + delta) - anchor;
      delta                = snapped;
   }
   double a = _drag_orig_start;
   double b = _drag_orig_len;
   if (_drag_loop == 1) {
      a += delta;
      b += delta;
   } else if (_drag_loop == 2) {
      a += delta;
   } else {
      b += delta;
   }
   if (a < 0.0) {
      b -= a;
      a = 0.0;
   }
   // A range thinner than one step of this pane's grid is no range at all: it cannot hold a
   // playhead's turn, and the drag that made it that thin means "leave it out" (0.16.0). The
   // band leaves the ruler while the drag runs, and the loop setting is taken off when the
   // button comes up - which is how a range is cleared now, the "x loop" button being gone.
   const double min_w = snapStep();
   if (b - a < min_w - 1e-9) {
      a = b = 0.0;
      _loop_too_narrow = true;
   } else {
      _loop_too_narrow = false;
   }
   _drag_loop_a = a;
   _drag_loop_b = b;
   _loop_dirty  = true;
}

// ------------------------------------------- the `Global vel` knob of the window
// What this plug-in sends is one thing for the whole window: the velocity ratio and the
// panning spread put on **every** note that leaves it - to the built-in sound source, to the
// note output, and into the merged file of EXPORT / DRAG / COPY. The library files themselves
// are never touched, and neither are the notes a host plays at this plug-in and that pass
// through untouched: these knobs shape what this window makes.
// The `Global vel` knob answers in **1 % steps** of a ratio that reaches x0 % .. x400 %, and its
// detent is x100 %: the notes exactly as the files hold them. That is the range and the gesture
// of the VIEWER's `Clip vel` dial, one item at a time - the window's number simply stands on top
// of every item's own. (The panning knob that stood beside it until 0.16.4 is gone: nothing this
// plug-in sends out is widened any more, and no dial asks for it.)
double Gui::midiVelRatio() const {
   return _plugin ? _plugin->midiVelRatio() : 1.0;
}

void Gui::actMidiVel(double ratio) {
   if (!_plugin)
      return;
   ratio = std::max(kOutVelLo, std::min(kOutVelHi, ratio));
   ratio = std::floor(ratio * 100.0 + 0.5) / 100.0; // 1 % steps, as the VIEWER's own dial does
   if (!_plugin->setMidiVelRatio(ratio))
      return;
   wchar_t buf[220];
   ezSwprintf(buf, 220,
                 L"every note this plug-in sends is x%.0f%% of the strength the file writes "
                 L"(x100%% = as written, x0%% = silence, x400%% = four times as hard). The item's "
                 L"own `Clip vel` multiplies with this",
                 ratio * 100.0);
   setStatus(buf);
   invalidate();
}

// ------------------------------------------------ the `Clip vel` knob (0.16.3)
// What the roll shows, one arrange item at a time: `Clip vel` is the strength of its hits, a
// ratio with x100% in the middle of the dial and x400% at its far end - the same reach as the
// window's `Global vel` above. Nothing here reaches the library file: the ratio
// belongs to the item, it is multiplied with the window's own knob, and it travels out through
// the note output, the built-in sound source and the merged file of DRAG / COPY.
double Gui::itemVelScale() const {
   const Clip *sc = shownClip();
   return sc ? sc->vel_scale : 1.0;
}

void Gui::actItemVel(double ratio) {
   if (!_plugin)
      return;
   // the item grabbed at the press while a drag runs, the one the roll shows otherwise
   const uint64_t id = _drag_item_id ? _drag_item_id : (shownClip() ? shownClip()->id : 0);
   if (!id)
      return;
   ratio = std::max(kItemVelLo, std::min(kItemVelHi, ratio));
   ratio = std::floor(ratio * 100.0 + 0.5) / 100.0; // 1 % steps, like every knob here
   _plugin->setClipVelScale(id, ratio);
   wchar_t buf[220];
   ezSwprintf(buf, 220,
                 L"this item plays at x%.0f%% of the strength its file writes - the `Global vel` "
                 L"knob at the top of the window works on top of that, every other item keeps its own",
                 ratio * 100.0);
   setStatus(buf);
   invalidate();
}

// --------------------------------------------------------- the built-in synth pop-up
// The kit is the plug-in's own data: which of the 128 keys plays which sound, how loud
// that key is on its own, and how the whole kit is shaped (output gain, pitch, length,
// brightness). Every edit goes through Plugin::setSynthPatch, which hands a fresh copy
// to the synth the audio thread renders with - so a kit can be retuned while a preview
// is already running, and nothing here is ever written back into a library file.
namespace {

// the row index as the pop-up lists it (its mapped keys, ascending) and that key
int mappedKeyAt(const SynthPatch &kit, int index) {
   const std::vector<int> keys = synthMappedKeys(kit);
   if (index < 0 || size_t(index) >= keys.size())
      return -1;
   return keys[size_t(index)];
}

int keyRowIndex(const SynthPatch &kit, int key) {
   const std::vector<int> keys = synthMappedKeys(kit);
   for (size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == key)
         return int(i);
   return -1;
}

} // namespace

void Gui::actSynth(bool on) {
   if (!_plugin || _syn_open == on)
      return;
   _syn_open      = on;
   _syn_name_edit = false;
   _syn_name_text.clear();
   if (on) {
      _syn_sel    = -1;
      _syn_scroll = 0.0;
      if (_hwnd)
         SetFocus(_hwnd); // the name field takes what is typed
      refreshSynthPresets();
      wchar_t buf[256];
      ezSwprintf(buf, 256,
                    L"synth: %d key(s) name a sound of their own, the rest play %s - output gain %.0f%%. "
                    L"< / > pick another sound, - / + move its key, - / + its level, x takes the row away",
                    _plugin->synthPatch().mappedCount(),
                    wideFromUtf8(synthSoundLabel(_plugin->synthPatch().defaultSound())).c_str(),
                    _plugin->synthGain() * 100.0);
      setStatus(buf);
      _plugin->log(CLAP_LOG_INFO, "gui: the synth pop-up opened (%d keys of their own, the rest play %s, gain %.0f%%)",
                   _plugin->synthPatch().mappedCount(),
                   synthSoundLabel(_plugin->synthPatch().defaultSound()), _plugin->synthGain() * 100.0);
   } else {
      setStatus(L"the synth pop-up was closed - the kit is kept exactly as it was set");
      _plugin->log(CLAP_LOG_INFO, "gui: the synth pop-up closed");
   }
   invalidate();
}

void Gui::refreshSynthPresets() {
   if (!_plugin)
      return;
   _syn_presets       = _plugin->synthPresetNames(); // the folder is created on demand
   _syn_presets_known = true;
}

// What is on screen no longer matches the saved kit it came from: say so, so the name
// field reads "(edited by hand)" until the kit is saved under a name again.
void Gui::synthChanged() {
   if (!_plugin)
      return;
   _plugin->setSynthPresetName(std::wstring());
   invalidate();
}

double Gui::synthGain() const { return _plugin ? _plugin->synthGain() : 1.0; }

// The knob beside AUDIO OUT: the output of the whole built-in sound source.
void Gui::actSynthGain(double value) {
   if (!_plugin)
      return;
   value = std::max(kSynKnobLo[0], std::min(kSynKnobHi[0], value));
   _plugin->setSynthGain(value);
   wchar_t buf[128];
   ezSwprintf(buf, 128, L"the built-in sound source plays at %.0f%%%s", value * 100.0,
                 value <= 0.001 ? L" - silent" : L"");
   setStatus(buf);
   invalidate();
}

// The four knobs of the pop-up: 0 = output gain, 1 = pitch, 2 = length, 3 = brightness.
// A click sets the value where it points, a drag turns it - both end up here.
void Gui::actSynthKnob(int which, double value) {
   if (!_plugin || which < 0 || which > 3)
      return;
   value = std::max(kSynKnobLo[which], std::min(kSynKnobHi[which], value));
   {
      SynthPatch kit = _plugin->synthPatch();
      if (which == 0)
         kit.gain = value;
      else if (which == 1)
         kit.tune = value;
      else if (which == 2)
         kit.decay = value;
      else
         kit.tone = value;
      _plugin->setSynthPatch(kit);
   }
   synthChanged();
   static const wchar_t *const names[4] = {L"output gain", L"pitch", L"length", L"brightness"};
   wchar_t                     val[32];
   if (which == 0)
      ezSwprintf(val, 32, L"%.0f%%", value * 100.0);
   else
      ezSwprintf(val, 32, L"x%.2f", value);
   const std::wstring told = val;
   wchar_t            buf[192];
   ezSwprintf(buf, 192, L"%s = %s - this kit is edited by hand now (\"save\" keeps it under a name)", names[which],
                 told.c_str());
   setStatus(buf);
   invalidate();
}

// the name box beside "save": type a name, Enter saves the kit under it
void Gui::actSynthNameEdit(bool on) {
   _syn_name_edit = on;
   if (on) {
      _syn_name_text = _plugin->synthPresetName() == L"Standard" ? std::wstring() : _plugin->synthPresetName();
      if (_hwnd)
         SetFocus(_hwnd);
      setStatus(L"kit name: type a name - Enter saves this kit under it, Esc leaves the name alone");
   } else {
      _syn_name_text.clear();
   }
   invalidate();
}

bool Gui::editSynthNameChar(WCHAR ch) {
   if (!_syn_name_edit)
      return false;
   if (ch < 32 || ch == 13 || ch == 10 || ch == 9)
      return false;
   if (_syn_name_text.size() < 64)
      _syn_name_text.push_back(ch);
   invalidate();
   return true;
}

void Gui::commitSynthNameEdit(bool cancel) {
   if (!_syn_name_edit)
      return;
   const std::wstring typed = _syn_name_text;
   _syn_name_edit = false;
   _syn_name_text.clear();
   invalidate();
   if (cancel || typed.empty())
      return;
   _syn_name_text = typed; // what actSynthSavePreset reads as the new name
   actSynthSavePreset();
   _syn_name_text.clear();
   invalidate();
}

void Gui::actSynthSavePreset() {
   if (!_plugin)
      return;
   // What was typed into the box wins over the name in use: that is how a kit gets a
   // name of its own (and "Standard" is overwritten only when it is typed in as well).
   const std::wstring name = !_syn_name_text.empty() ? _syn_name_text : _plugin->synthPresetName();
   if (name.empty()) {
      setStatus(L"a kit needs a name: click the box beside \"save\", type one, then save");
      return;
   }
   std::wstring err;
   if (!_plugin->saveSynthPreset(name, &err)) {
      setStatus(L"the kit could not be saved: " + err);
      _plugin->log(CLAP_LOG_WARNING, "gui: the kit could not be saved: %s", utf8FromWide(err).c_str());
      return;
   }
   refreshSynthPresets();
   setStatus(L"kit saved as \"" + _plugin->synthPresetName() + L"\" - " + _plugin->synthPatch().describe());
   invalidate();
}

void Gui::actSynthLoadPreset(int index) {
   if (!_plugin || index < 0 || index >= int(_syn_presets.size()))
      return;
   const std::wstring name = _syn_presets[size_t(index)];
   std::wstring       err;
   if (!_plugin->loadSynthPreset(name, &err)) {
      setStatus(L"that kit could not be read: " + err);
      return;
   }
   _syn_sel = -1; // every row of the table is another key now
   refreshSynthPresets();
   const std::wstring told = _plugin->synthPatch().describe();
   wchar_t            buf[192];
   ezSwprintf(buf, 192, L"kit \"%s\" pulled in - %s", name.c_str(), told.c_str());
   setStatus(buf);
   invalidate();
}

void Gui::actSynthDeletePreset(int index) {
   if (!_plugin || index < 0 || index >= int(_syn_presets.size()))
      return;
   const std::wstring gone = _syn_presets[size_t(index)];
   std::wstring       err;
   if (!_plugin->deleteSynthPreset(gone, &err)) {
      setStatus(L"the kit could not be removed: " + err);
      return;
   }
   refreshSynthPresets();
   setStatus(L"kit removed: " + gone + L" - the kit in use is untouched");
   invalidate();
}

void Gui::actSynthPresetFolder() {
   if (!_plugin)
      return;
   const std::wstring dir = _plugin->synthPresetFolder();
   if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES)
      _plugin->synthPresetNames(); // the folder is created on demand
   revealFolder(dir, L"kit");
}

// "map a key": the first key that plays nothing yet gets a sound of its own, and it is
// heard at once so the new pad can be judged by ear rather than by name.
void Gui::actSynthAdd() {
   if (!_plugin)
      return;
   SynthPatch  kit = _plugin->synthPatch();
   const int   key = kit.firstFreeKey(36);
   if (key < 0) {
      setStatus(L"every key has a row of its own already - take one away with x before mapping another");
      return;
   }
   kit.setSound(key, drumKindFor(key));
   _plugin->setSynthPatch(kit);
   synthChanged();
   _syn_sel = keyRowIndex(kit, key);
   soundKey(key);
   const std::wstring row = kit.describeKey(key);
   wchar_t            buf[224];
   ezSwprintf(buf, 224, L"%s - < / > pick another sound, - / + its level, x takes the row away", row.c_str());
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: the synth maps one more key: %s", utf8FromWide(row).c_str());
   invalidate();
}

// "standard kit": the sounds this build plays when nothing else was asked for
void Gui::actSynthReset() {
   if (!_plugin)
      return;
   _plugin->setSynthPatch(SynthPatch::standard());
   _plugin->setSynthPresetName(L"Standard");
   _syn_sel = -1;
   setStatus(L"the kit is the standard one again: every key plays a sound, nothing edited");
   _plugin->log(CLAP_LOG_INFO, "gui: the synth kit went back to the standard one");
   invalidate();
}

// a row of the table: light it, and hear that key
void Gui::actSynthRow(int index) {
   if (!_plugin)
      return;
   const SynthPatch &kit = _plugin->synthPatch();
   const int         key = mappedKeyAt(kit, index);
   if (key < 0)
      return;
   _syn_sel = index;
   soundKey(key);
   const std::wstring row = kit.describeKey(key);
   setStatus(L"key " + row + L"  -  < / > change its sound, - / + its key or its level");
   invalidate();
}

// The six small buttons of a row: 0 = key -, 1 = key +, 2 = sound -, 3 = sound +,
// 4 = level -, 5 = level +. Moving a key by a semitone (Shift: an octave) is how a pad
// gets the note the library's own patterns use for it; the move carries the sound and
// the level with it, and it is refused when that key already plays something.
void Gui::actSynthStep(int index, int part) {
   if (!_plugin)
      return;
   SynthPatch kit = _plugin->synthPatch();
   const int  key = mappedKeyAt(kit, index);
   if (key < 0)
      return;
   int heard = key;
   int moved = -1;
   if (part == 0 || part == 1) {
      const int semis = (part == 0 ? -1 : 1) * (shiftDown() ? 12 : 1);
      const int want  = key + semis;
      if (want < 0 || want > 127) {
         setStatus(L"that would leave the 128 keys - the range runs from C-1 to G9");
         return;
      }
      if (kit.mapped(want)) {
         const std::wstring other = kit.describeKey(want);
         setStatus(L"key " + other + L" has a row of its own already - take that one away first");
         return;
      }
      const DrumKind kind = kit.soundOf(key);
      const double   lvl  = kit.levelOf(key);
      kit.unmapped(key);
      kit.setSound(want, kind, lvl);
      heard = want;
      moved = want;
   } else if (part == 2 || part == 3) {
      kit.cycleSound(key, part == 2 ? -1 : 1);
   } else {
      const double step = shiftDown() ? 0.20 : 0.05;
      kit.setLevel(key, kit.levelOf(key) + (part == 4 ? -step : step));
   }
   _plugin->setSynthPatch(kit);
   synthChanged();
   _syn_sel = keyRowIndex(kit, moved >= 0 ? moved : key);
   soundKey(heard); // the change is heard right away, which is how a kit gets tuned
   const std::wstring row  = kit.describeKey(heard);
   const std::wstring tell = (part == 0 || part == 1) ? L"   (the key moved: its sound and level came with it)" : L"";
   wchar_t            buf[256];
   ezSwprintf(buf, 256, L"%s%s", row.c_str(), tell.c_str());
   setStatus(buf);
   invalidate();
}

// One parameter of the **sound** the selected key plays. The sound is shaped for every key
// that uses it, so a kit's kicks all get shorter together - which is what "that kick is
// too boomy" is asking for.
void Gui::actSynthShape(int param, int dir) {
   if (!_plugin || param < 0 || param >= kSynShapeCount)
      return;
   SynthPatch             kit  = _plugin->synthPatch();
   const std::vector<int> keys = synthMappedKeys(kit);
   const int              key  = (_syn_sel >= 0 && size_t(_syn_sel) < keys.size())
                                    ? keys[size_t(_syn_sel)] : -1;
   if (key < 0) {
      setStatus(L"pick a key in the list first - its sound is the one that gets shaped");
      return;
   }
   const int kind = int(kit.soundOf(key));
   if (kind <= 0) {
      setStatus(L"that key plays no sound, so there is nothing to shape");
      return;
   }

   DrumShape &sh   = kit.shapeRef(kind);
   const double mul  = shiftDown() ? 5.0 : 1.0; // Shift takes bigger steps
   double       lo   = 0.0, hi = 0.0, unit = 0.0;
   synthShapeStep(param, unit, lo, hi);
   unit *= mul;
   (void)lo; (void)hi; // the ranges themselves are held by DrumShape::clampValues

   if (param == 1) {
      // what the sound is built from: as it is / pitch only / noise only / both
      sh.source = ((sh.source + (dir == 0 ? 1 : dir)) % 4 + 4) % 4;
   } else if (param == 3) {
      // the attack has one stop below its shortest value: "as is" (-1)
      if (sh.attack < 0.0)
         sh.attack = 0.0;
      else {
         sh.attack += dir * unit;
         if (sh.attack < 0.0)
            sh.attack = -1.0;
      }
   } else {
      double &slot = (param == 0)   ? sh.gain
                     : (param == 2) ? sh.pitch
                     : (param == 4) ? sh.release
                     : (param == 5) ? sh.pitch_env
                     : (param == 6) ? sh.tone
                                    : sh.length;
      slot += dir * unit;
   }
   sh.clampValues();

   _plugin->setSynthPatch(kit);
   synthChanged();
   soundKey(key); // the change is heard at once: shaping is a listening job
   setStatus(std::wstring(L"the shape of ") + wideFromUtf8(synthSoundLabel(kit.soundOf(key)))
             + L": " + kit.describeShape(kind));
   _plugin->log(CLAP_LOG_INFO, "gui: the shape of %s changed: %s",
                synthSoundLabel(kit.soundOf(key)), utf8FromWide(kit.describeShape(kind)).c_str());
   invalidate();
}

// The same parameter taken by **its number**: the read-out of a shape cell can be grabbed
// and dragged up / down, which is how a value gets somewhere specific without pressing
// - / + twenty times. Nothing is sounded here - a scrub runs a dozen of these a second,
// and the key is played once when the button comes up.
void Gui::actSynthShapeSet(int param, double value) {
   if (!_plugin || param < 0 || param >= kSynShapeCount)
      return;
   SynthPatch             kit  = _plugin->synthPatch();
   const std::vector<int> keys = synthMappedKeys(kit);
   const int              key  = (_syn_sel >= 0 && size_t(_syn_sel) < keys.size())
                                    ? keys[size_t(_syn_sel)] : -1;
   if (key < 0) {
      setStatus(L"pick a key in the list first - its sound is the one that gets shaped");
      return;
   }
   const int kind = int(kit.soundOf(key));
   if (kind <= 0) {
      setStatus(L"that key plays no sound, so there is nothing to shape");
      return;
   }

   double step = 0.0, lo = 0.0, hi = 0.0;
   synthShapeStep(param, step, lo, hi);
   value = std::max(lo, std::min(hi, value));

   DrumShape &sh = kit.shapeRef(kind);
   if (param == 1)
      sh.source = DrumSource(int(value) % 4); // as it is / pitch / noise / both
   else if (param == 3)
      sh.attack = value < 0.0 ? -1.0 : value; // the one stop below the shortest is "as is"
   else if (param == 0)   sh.gain      = value;
   else if (param == 2)   sh.pitch     = value;
   else if (param == 4)   sh.release   = value;
   else if (param == 5)   sh.pitch_env = value;
   else if (param == 6)   sh.tone      = value;
   else                   sh.length    = value;
   sh.clampValues();

   _plugin->setSynthPatch(kit);
   synthChanged();
   setStatus(std::wstring(L"the shape of ") + wideFromUtf8(synthSoundLabel(kit.soundOf(key)))
             + L": " + kit.describeShape(kind));
   invalidate();
}

// one mapped key's level, taken by its number (the same drag over the row's read-out)
void Gui::actSynthLevelSet(int index, double value) {
   if (!_plugin)
      return;
   SynthPatch kit = _plugin->synthPatch();
   const int  key = mappedKeyAt(kit, index);
   if (key < 0)
      return;
   kit.setLevel(key, std::max(0.0, std::min(1.0, value)));
   _plugin->setSynthPatch(kit);
   synthChanged();
   invalidate();
}

// "clear map": every key leaves the table at once. The knobs and the shapes of the
// sounds are left where they were - the button is about what plays, not about how.
void Gui::actSynthClearMap() {
   if (!_plugin)
      return;
   SynthPatch kit = _plugin->synthPatch();
   const int  gone = kit.clearMap();
   if (gone <= 0) {
      setStatus(L"nothing has a row of its own: every key plays the kit's own answer already");
      _plugin->log(CLAP_LOG_INFO, "gui: the synth map was already empty");
      return;
   }
   _plugin->setSynthPatch(kit);
   _syn_sel = -1;
   synthChanged();
   wchar_t buf[128];
   ezSwprintf(buf, 128, L"%d key(s) left the map - they play \"%ls\" now, the kit's own answer "
                          L"(\"standard kit\" brings the drums back)",
                 gone, wideFromUtf8(synthSoundLabel(kit.defaultSound())).c_str());
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: the synth map was cleared (%d keys went back to the kit's default)",
                gone);
   invalidate();
}

// the x at the end of a row: that key's own setting is taken away, and it plays what the kit
// answers for a key with nothing of its own. A key that is to stay silent gets "none" as its
// sound instead - it keeps its row, and the default cannot talk over it.
void Gui::actSynthRowDelete(int index) {
   if (!_plugin)
      return;
   SynthPatch   kit = _plugin->synthPatch();
   const int    key = mappedKeyAt(kit, index);
   if (key < 0)
      return;
   const std::wstring was = kit.describeKey(key);
   kit.unmapped(key);
   _plugin->setSynthPatch(kit);
   synthChanged();
   _syn_sel = -1;
   setStatus(L"key " + midiKeyName(key) + L" plays the kit's own answer again (it was " + was + L")");
   _plugin->log(CLAP_LOG_INFO, "gui: a synth key left the table and plays the kit's default: %s",
                utf8FromWide(was).c_str());
   invalidate();
}

// The kit's answer itself (0.15.2): part 0 / 1 step the sound every un-named key plays,
// 2 / 3 its level. The change is heard on a key that has no row of its own, which is exactly
// the kind of key this line speaks for.
void Gui::actSynthDefault(int part) {
   if (!_plugin)
      return;
   SynthPatch kit = _plugin->synthPatch();
   if (part == 0 || part == 1)
      kit.cycleDefaultSound(part == 0 ? -1 : 1);
   else {
      const double step = shiftDown() ? 0.20 : 0.05;
      kit.setDefaultLevel(kit.defaultLevel() + (part == 2 ? -step : step));
   }
   _plugin->setSynthPatch(kit);
   synthChanged();
   int hear = -1;
   for (int k = 0; k < 128; ++k)
      if (!kit.mapped(k)) {
         hear = k;
         break;
      }
   if (hear >= 0)
      soundKey(hear);
   wchar_t buf[192];
   ezSwprintf(buf, 192, L"a key with nothing of its own plays %ls x%.2f now (%d of 128 keys have rows of their own)",
                 wideFromUtf8(synthSoundLabel(kit.defaultSound())).c_str(), kit.defaultLevel(),
                 kit.mappedCount());
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: the synth's own answer changed: a key with no row plays %s x%.2f",
                synthSoundLabel(kit.defaultSound()), kit.defaultLevel());
   invalidate();
}

// ------------------------------------------------------------------ marquee
// Selects every clip whose painted rect crosses the rubber band. The rects come
// from the last paint, and the pane repaints on every drag move, so they are the
// very boxes the user is looking at.
void Gui::marqueeSelect(bool keep_existing) {
   Arrangement &arr = _plugin->arrangement();

   const float x0 = std::min(float(_marquee_from.x), float(_marquee_to.x));
   const float x1 = std::max(float(_marquee_from.x), float(_marquee_to.x));
   const float y0 = std::min(float(_marquee_from.y), float(_marquee_to.y));
   const float y1 = std::max(float(_marquee_from.y), float(_marquee_to.y));

   std::vector<uint64_t> hits;
   for (const Elem &e : _elems) {
      if (e.kind != EL_ARR_CLIP)
         continue;
      if (e.r.right() < x0 || e.r.x > x1)
         continue; // no overlap in time
      if (e.r.bottom() < y0 || e.r.y > y1)
         continue; // no overlap in lane
      hits.push_back(e.id);
   }

   if (!keep_existing)
      arr.clearSelection();
   arr.selectIds(hits, true);
   _insert_beat = std::max(_insert_beat, arrangeBeatAt(x1));
   _plugin->arrangementChanged();
   _plugin->log(CLAP_LOG_INFO, "gui: marquee %.2f..%.2f selected %d clip(s)", arrangeBeatAt(x0),
                arrangeBeatAt(x1), int(hits.size()));
   if (hits.empty())
      setStatus(L"the rectangle caught no clip");
   else
      setStatus(std::to_wstring(int(hits.size())) + L" clip(s) selected - drag one to move them all");
}

// ------------------------------------------------------------------ tempo entry
// The read-out is not only a scrub target: a click without moving opens it for
// typing, which is how an exact tempo like 137 BPM gets set.
void Gui::beginTempoEdit() {
   const double over = _plugin->previewTempoOverride();
   wchar_t      buf[48];
   ezSwprintf(buf, 48, L"%.1f", over > 0.0 ? over : _plugin->previewTempo());

   // The field starts empty: what is on screen is only a placeholder, so typing
   // "137" gives 137 and not the previous read-out with three digits glued on.
   _tempo_text.clear();
   _tempo_edit = true;
   if (_hwnd)
      SetFocus(_hwnd); // the typed characters have to arrive at this window
   if (_plugin)
      _plugin->log(CLAP_LOG_INFO, "gui: tempo field open (currently %s bpm), type and press Enter",
                   buf);
   setStatus(L"tempo: type a number and press Enter (empty = keep, 0 = automatic)");
   invalidate();
}

void Gui::commitTempoEdit() {
   if (!_tempo_edit)
      return;
   _tempo_edit = false;

   const std::wstring typed = _tempo_text;
   _tempo_text.clear();
   if (typed.empty()) {
      // nothing typed: the value stays as it was, Enter only closes the field
      setStatus(L"the tempo field was closed without changing the tempo");
      invalidate();
      return;
   }
   const double want = std::wcstod(typed.c_str(), nullptr);
   actTempoSet(want <= 0.0 ? 0.0 : want); // 0 = back to the automatic tempo
}

void Gui::cancelTempoEdit() {
   if (!_tempo_edit)
      return;
   _tempo_edit = false;
   _tempo_text.clear();
   setStatus(L"the tempo entry was cancelled");
   invalidate();
}

bool Gui::editTempoChar(WCHAR ch) {
   if (!_tempo_edit)
      return false;
   if (ch == L'.' || ch == L',') {
      if (_tempo_text.find(L'.') == std::wstring::npos && _tempo_text.size() < 8)
         _tempo_text.push_back(L'.');
   } else if (ch >= L'0' && ch <= L'9') {
      if (_tempo_text.size() < 7)
         _tempo_text.push_back(ch);
   } else if (ch == L'-') {
      _tempo_text.clear(); // a minus means "back to automatic"
   }
   invalidate();
   return true; // every other printable key is swallowed while editing
}

// The folder browser shared by the library root and the export destination.
std::wstring Gui::pickFolderDialog(const wchar_t *title) {
#if defined(_WIN32)
   BROWSEINFOW bi;
   ZeroMemory(&bi, sizeof(bi));
   bi.hwndOwner = _hwnd;
   bi.lpszTitle = title;
   bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_USENEWUI;
   bi.lpfn      = nullptr;
   bi.lParam    = 0;
   bi.iImage    = 0;

   oleEnsureInit();
   const PIDLIST_ABSOLUTE pid = SHBrowseForFolderW(&bi);
   if (!pid)
      return std::wstring();

   wchar_t     folder[MAX_PATH * 8] = {0};
   const bool  ok                   = SHGetPathFromIDListW(pid, folder) != FALSE;
   CoTaskMemFree(pid);
   return ok ? std::wstring(folder) : std::wstring();
#else
   // The panel of the desktop. A Mac has no shell folder tree to walk: one panel, one
   // folder, and the path comes back in this program's own spelling.
   return os::pickFolder(_hwnd, title ? std::wstring(title) : std::wstring(), std::wstring());
#endif
}

void Gui::browseForFolder() {
   const std::wstring path = pickFolderDialog(L"Pick the folder holding the MIDI library");
   if (path.empty()) {
      setStatus(L"the library folder was not changed");
      return;
   }

   // setRootFolder() also writes the settings ini: the choice survives a reload of
   // the DAW even when the host keeps no project of its own.
   _plugin->setRootFolder(path);
   _plugin->stateRef().root_folder = path;
   _plugin->markDirty();
   _rows_dirty = true;
   _filter.clear();
   setStatus(L"library: " + path);
   _plugin->log(CLAP_LOG_INFO, "root folder set to %s", utf8FromWide(path).c_str());
}

// The merged file is what the DAW receives. Dragging it out used to start a modal
// DoDragDrop straight from the button press: the drag then ended under our own
// toolbar (a place that refuses drops), and the host answered "the host or the
// desktop refused the drag". It is a press - drag - release gesture now, exactly
// like dragging a file out of Explorer.
void Gui::startDragOut() {
   Arrangement &arr = _plugin->arrangement();
   if (arr.clips.empty()) {
      setStatus(L"nothing to drag: place a clip first");
      return;
   }

   const int        sel  = arr.selectedCount();
   const bool       part = sel > 0 && sel < int(arr.clips.size());

   std::wstring       err;
   const std::wstring file = _plugin->exportArrangement(part, &err, true);
   if (file.empty()) {
      setStatus(err.empty() ? L"the export failed" : err);
      return;
   }
   _plugin->log(CLAP_LOG_INFO, "gui: drag destination %s", utf8FromWide(file).c_str());

   // The keyboard has no pointer to drag with, so the same file goes to the
   // clipboard: paste reaches the very track the drag was aimed at.
   std::wstring cerr;
   if (copyFileToClipboard(_hwnd, file, &cerr)) {
      setStatus(L"merged file on the clipboard - Ctrl+V in the DAW, or press and drag DRAG "
                L"onto a track: " + file, true);
      _plugin->log(CLAP_LOG_INFO, "gui: copied to the clipboard: %s", utf8FromWide(file).c_str());
   } else {
      setStatus(L"press and drag the DRAG button onto a DAW track: " + file, true);
   }
}

void Gui::armDragOut(POINT p) {
   Arrangement &arr = _plugin->arrangement();
   if (arr.clips.empty()) {
      setStatus(L"nothing to drag: place a clip first");
      return;
   }

   const int        sel  = arr.selectedCount();
   const bool       part = sel > 0 && sel < int(arr.clips.size());

   std::wstring       err;
   const std::wstring file = _plugin->exportArrangement(part, &err, true);
   if (file.empty()) {
      setStatus(err.empty() ? L"the export failed" : err);
      return;
   }

   _drag_arm_file = file;
   _drag_arm_on_clip = false;
   _drag_src_path.clear();
   _drag_start = p;
   _drag_pt    = p;
   _drag       = DRAG_FILE_OUT;
   _drag_moved = false;
   _plugin->log(CLAP_LOG_INFO, "gui: the DRAG icon holds %s, drag it out", utf8FromWide(file).c_str());
   // What the drag will offer, in the log: when a host accepts the drop and nothing
   // appears, the first question is what was on offer at all. The same information, and
   // every step of the gesture, also goes to the drag log file - the status line points
   // at it so a report can be made without a debugger.
   _plugin->log(CLAP_LOG_INFO, "gui: the drag offers: %s", dragPayloadSummary(file).c_str());
   _plugin->log(CLAP_LOG_INFO, "gui: the drag log: %s", utf8FromWide(dndLogPath()).c_str());
   dndLog("gui: DRAG pressed - the merged file is " + utf8FromWide(file));
   dndLog("gui: " + utf8FromWide(hostDescription()));
   setStatus(L"keep the button down, move onto a DAW track and let go: " + file, true);
   invalidate();
}

// The line the drag log opens with: which host, which window, which scaling. A report
// from a DAW is only useful when it says where it was made.
std::wstring Gui::hostDescription() const {
   const clap_host_t *h = _plugin ? _plugin->host() : nullptr;
   std::wstring       out = L"host: ";
   out += (h && h->name) ? wideFromUtf8(h->name) : L"(unknown)";
   if (h && h->vendor)
      out += L", vendor: " + wideFromUtf8(h->vendor);
   wchar_t cls[128] = {};
   if (_hwnd)
      GetClassNameW(_hwnd, cls, 127);
   out += L", plug-in window: " + std::wstring(cls[0] ? cls : L"?");
   wchar_t host_cls[128] = {};
   if (_parent)
      GetClassNameW(_parent, host_cls, 127);
   if (host_cls[0])
      out += L", host window: " + std::wstring(host_cls);
   out += L", scale " + std::to_wstring(_scale) + L", dpi " + std::to_wstring(_dpi);
   return out;
}

// The pointer travelled far enough: OLE takes the file over and the drag can end
// on a window that is not ours - the arrange view of the DAW.
void Gui::beginOleDragOut() {
   if (_ole_drag || _drag_manual || _drag_arm_file.empty() || !_plugin)
      return;

   const std::wstring file = _drag_arm_file;
   _drag    = DRAG_NONE;
   _pressed = Elem{};
   _hover   = Elem{};

   // DoDragDrop runs its own modal loop and tracks the mouse: give up our capture
   // first, otherwise the drag never sees a move or the button release.
   if (_captured) {
      ReleaseCapture();
      _captured = false;
   }

   _ole_drag = true;
   dndLog("gui: the drag threshold is passed - handing the merged file to OLE");
   DWORD       effect = DROPEFFECT_NONE;
   std::wstring       err, route;
   HRESULT            hr = S_OK;
   DragOutcome        how = DragOutcome::failed;
   DropWhere          where;
   const bool  ok     = startFileDragEx(_hwnd, file, DROPEFFECT_COPY, &effect, &err, &route, &hr, &how, &where);
   _ole_drag = false;

   if (!ok) {
      _plugin->log(CLAP_LOG_WARNING, "gui: the drag out failed: %s", utf8FromWide(err).c_str());
      offerClipboardFallback(file, err, "failed to start");
   } else if (how == DragOutcome::dropped && where.inside_own) {
      // Our own window took the file: the merged file landed in this plug-in's arrange
      // view. The DAW received nothing, and the status line must not cheer about that.
      _plugin->log(CLAP_LOG_WARNING, "gui: the drag was taken by this window, not by the DAW: %s",
                   utf8FromWide(file).c_str());
      offerClipboardFallback(file,
                             L"the file was taken by this plug-in's own window (" + where.window +
                                L"), not by the DAW",
                             "taken by this window");
   } else if (how == DragOutcome::dropped && (where.tool_window || !where.view_hint.empty())) {
      // The bytes were accepted, but by a part of the host that cannot place them: its
      // FX window, its track panel (the TCP - REAPER answers DROPEFFECT_COPY there too),
      // a browser, a toolbar. Nothing lands on a track, and the message has to say which
      // part of the host took the file.
      _plugin->log(CLAP_LOG_WARNING, "gui: the file was accepted by %s, which is not the arrange area (%s)",
                   utf8FromWide(where.window).c_str(), utf8FromWide(where.view_hint).c_str());
      offerClipboardFallback(file,
                             L"the window that took the file (" + where.window + L") is "
                             + (where.view_hint.empty() ? L"not the arrange area of the DAW" : where.view_hint),
                             "accepted by a window that is not the arrange area");
   } else if (how == DragOutcome::dropped) {
      _plugin->log(CLAP_LOG_INFO, "gui: drag done via %s, effect %lu - %s",
                   utf8FromWide(route.empty() ? std::wstring(L"?") : route).c_str(), static_cast<unsigned long>(effect),
                   utf8FromWide(file).c_str());
      // "accepted effect 1" only says a window took the bytes. What that window named
      // while taking them - and whether we had it - is what tells an imported item from
      // a politely ignored one, so it goes into the log next to the success.
      _plugin->log(CLAP_LOG_INFO, "gui: what the window asked us for: %s", dragAskedText().c_str());
      // A host can take the file and show nothing (a track that cannot hold MIDI, an
      // insert the view scrolled away). The same file stays on the clipboard then, so
      // Ctrl+V in the DAW is one keystroke away instead of a second drag.
      std::wstring cerr;
      const bool   on_clip = copyFileToClipboard(_hwnd, file, &cerr);
      if (on_clip)
         _drag_arm_on_clip = true; // the paste may still come: the file stays for now
      setStatus(L"the DAW took the merged file (" +
                (where.window.empty() ? route : where.window + L", " + route) +
                (on_clip ? L", also on the clipboard: Ctrl+V" : L"") + L"): " + file, true);
   } else if (how == DragOutcome::cancelled) {
      // The button came back up in this window, or Escape was pressed. Nothing went
      // wrong, and there is no reason to leave a file on the clipboard for a paste
      // nobody asked for.
      _plugin->log(CLAP_LOG_INFO, "gui: the drag out was cancelled: %s", utf8FromWide(route).c_str());
      setStatus(L"the drag was cancelled - the clip stays in the arrange view", true);
   } else if (how == DragOutcome::interrupted && leftButtonHeld()) {
      // The loop never ran in this host and the button is still down: the gesture is
      // not over, so the file rides with us - the ghost keeps following the pointer -
      // and when the pointer comes up the drop target of the window under it is asked
      // directly (handOffFile). That is the door for a host that cannot run OLE's
      // modal drag loop: a drop target only ever wants DragEnter / Drop.
      _drag        = DRAG_FILE_OUT;
      _drag_moved  = true;
      _drag_manual = true;
      if (_hwnd && !_captured) {
         SetCapture(_hwnd); // the release has to reach this window
         _captured = true;
      }
      _plugin->log(CLAP_LOG_WARNING, "gui: the OLE drag loop does not run in this host (%s): the file is carried by hand",
                   utf8FromWide(route.empty() ? std::wstring(L"no route") : route).c_str());
      dndLog("gui: OLE could not run its loop - the file is carried by hand, the drop target of the window the pointer comes up over gets it");
      setStatus(L"this host does not run the OLE drag loop - the file rides with us: let go over a "
                L"track lane of the DAW", true);
      invalidate();
      return; // the gesture stays armed until the pointer comes up
   } else {
      // Nothing took the file: either the window under the pointer declined it, or the
      // host pulled the pointer out of OLE's loop before any window was ever asked
      // (DRAGDROP_S_CONTINUE, 0x00040103). The same file on the clipboard reaches that
      // target through its paste command; the reason line says which of the two it was.
      _plugin->log(CLAP_LOG_INFO, "gui: drag finished with nothing accepting it (%s): %s",
                   utf8FromWide(route.empty() ? std::wstring(L"no route") : route).c_str(), utf8FromWide(file).c_str());
      _plugin->log(CLAP_LOG_INFO, "gui: the reason: %s", utf8FromWide(err).c_str());
      // Nothing took it through OLE, so also try the door a host has without an OLE
      // drop target: the plain file message at the window the pointer came up over.
      std::wstring why = err;
      POINT        scr{};
      if (GetCursorPos(&scr))
         tryFileMessageDrop(scr, file, &why);
      offerClipboardFallback(file,
                             why.empty() ? std::wstring(L"the window under the pointer refused the file") : why,
                             how == DragOutcome::interrupted ? "cut short by the host" : "refused");
   }
   // The one line that says how the gesture ended - the same line the drag log holds,
   // and the one worth copying into a report.
   logDragResult();
   clearDragState();
   invalidate();
}

// Whatever the reason a drag does not reach the DAW, the same file on the clipboard
// still reaches the same target: the paste command of the DAW. `why_kind` names that
// reason in the log line ("refused" by a window, "cut short by the host").
void Gui::offerClipboardFallback(const std::wstring &file, const std::wstring &why, const char *why_kind) {
   std::wstring cerr;
   dndLog(std::string("gui: clipboard fallback (") + (why_kind ? why_kind : "refused") + "): "
          + utf8FromWide(why));
   if (copyFileToClipboard(_hwnd, file, &cerr)) {
      // the clipboard holds the path, not the bytes: while a paste may still be coming, the
      // file has to stay where it is (clearDragState would take it away otherwise)
      if (file == _drag_arm_file)
         _drag_arm_on_clip = true;
      setStatus(L"the drag did not reach the DAW (" + why + L") - the file is on the clipboard now, "
                L"paste it in the DAW with Ctrl+V (the steps are in dnd_debug.log)", true);
      _plugin->log(CLAP_LOG_INFO, "gui: drag %s, copied to the clipboard instead: %s",
                   why_kind ? why_kind : "refused", utf8FromWide(file).c_str());
      _plugin->log(CLAP_LOG_INFO, "gui: the reason was: %s", utf8FromWide(why).c_str());
      return;
   }
   setStatus(why + L", and the clipboard refused it too: " + file, true);
}

// The drop of a hand-carried file: the pointer came up over a window that is not
// ours, so that window's own drop target is asked (dnd.cpp: dropFileOnWindow). The
// point handed over is where the user let go, so the item lands where a working drag
// would have put it. `logical_pt` is the same point in this window's logical client
// coordinates, used when it turned out to be inside this window after all.
bool Gui::handOffFile(const std::wstring &file, POINT logical_pt, POINT screen_pt) {
   if (!_plugin || file.empty())
      return false;

   // Came back over this window: the DAW was never aimed at. Place the file here when
   // the point is a drop area (the arrange), otherwise the gesture simply ends.
   if (!_hwnd || pointInWindow(_hwnd, screen_pt)) {
      const bool placed = dropFileAt(file, std::wstring(), logical_pt);
      _plugin->log(CLAP_LOG_INFO, "gui: the hand drag came back into this window: %s",
                   placed ? "placed in the arrange view" : "nothing was placed");
      setStatus(placed ? L"the merged file was placed in the arrange view"
                       : L"the drag came back into this window - let go over a track lane of the DAW",
                true);
      return placed;
   }

   HandDropResult res;
   std::wstring   err;
   dndLog("gui: handing the file to the window under the pointer");
   dndLog("  " + windowChainText(_hwnd, screen_pt));
   dndLog("  payload: " + dragPayloadSummary(file));
   HWND           target_win = WindowFromPoint(screen_pt);
   const bool     took = dropFileOnWindow(target_win, file, screen_pt, &res, &err);
   _plugin->log(CLAP_LOG_INFO, "gui: the file was handed to %s by hand: effect %lu, OLE 0x%08lx - %s",
                utf8FromWide(res.window).c_str(), static_cast<unsigned long>(res.effect), DWORD(res.hr),
                utf8FromWide(file).c_str());
   // Which formats that target named, and how many of them: the difference between "the
   // arrange read our file" and "a window said copy and never looked at the payload".
   _plugin->log(CLAP_LOG_INFO, "gui: what the window asked us for: %s (%u request(s), target found by %s)",
                res.asked_text.c_str(), unsigned(res.queries), res.lookup.c_str());
   logDragResult();

   if (took && (res.tool_window || !res.view_hint.empty())) {
      // Accepted, but by a part of the host that cannot place a file: its FX window, the
      // track panel, a dock. REAPER answers DROPEFFECT_COPY there too, and nothing lands
      // on a track - so the file goes to the clipboard instead and the line says who took
      // it. The OLE route got this check in 0.14.6; the hand carried one had not.
      _plugin->log(CLAP_LOG_WARNING, "gui: the hand off was taken by %s, which is not the arrange area (%s)",
                   utf8FromWide(res.window).c_str(), utf8FromWide(res.view_hint).c_str());
      dndLog("gui: the hand off was taken by a window that is not the arrange area");
      offerClipboardFallback(file,
                             L"the window that took the file (" + res.window + L") is "
                             + (res.view_hint.empty() ? std::wstring(L"not the arrange area of the DAW")
                                                      : res.view_hint),
                             "handed to a window that is not the arrange area");
      return false;
   }

   if (took && res.queries == 0) {
      // It answered "copy" and read not one of the formats we offered: the bytes went
      // somewhere, but nothing can have been placed. So the file is also sent the way it
      // arrives from Explorer at a host that watches for the plain file message, and it
      // goes to the clipboard for a paste.
      HWND         msg_win  = nullptr;
      std::wstring merr;
      const bool   messaged = postFileDropMessage(target_win, file, screen_pt, &msg_win, &merr);
      _plugin->log(CLAP_LOG_WARNING,
                   "gui: %s answered effect %lu without asking for a single format, so nothing "
                   "can have landed; the file message went to %s (%s)",
                   utf8FromWide(res.window).c_str(), static_cast<unsigned long>(res.effect),
                   utf8FromWide(describeWindow(msg_win)).c_str(), utf8FromWide(merr).c_str());
      offerClipboardFallback(file,
                             res.window + L" answered drop effect "
                                + std::to_wstring(static_cast<unsigned long>(res.effect))
                                + L" but read none of the formats on offer"
                                + (messaged ? L" - the file was posted to it as a file message too"
                                            : std::wstring()),
                             "taken without being read");
      return messaged;
   }

   if (took) {
      // The target read our payload and took the copy. A host can still show nothing (a
      // track that holds no MIDI, an item placed outside the visible area), so the same
      // file stays on the clipboard: a paste is one keystroke instead of another drag.
      std::wstring cerr;
      const bool   on_clip = copyFileToClipboard(_hwnd, file, &cerr);
      if (on_clip)
         _drag_arm_on_clip = true; // a paste may still come: the file stays for now
      setStatus(L"the DAW took the merged file (handed to " + res.window + L", effect "
                + std::to_wstring(static_cast<unsigned long>(res.effect))
                + (on_clip ? L", also on the clipboard: Ctrl+V" : L"") + L"): " + file, true);
      return true;
   }
   _plugin->log(CLAP_LOG_INFO, "gui: the reason: %s", utf8FromWide(err).c_str());
   // And the door that needs no OLE at all, for a host whose window has no drop target.
   std::wstring why      = err;
   const bool   messaged = tryFileMessageDrop(screen_pt, file, &why);
   offerClipboardFallback(file,
                          why.empty() ? std::wstring(L"no window there takes the file") : why,
                          "handed by hand");
   return messaged;
}

// The file handed over the way Explorer's drops arrive at a host that only watches for
// the plain WM_DROPFILES message: no OLE, no drop target, no modal drag loop - which is
// exactly the situation the hand carried drag exists for. Tried only when nothing took
// the file, so a drop that worked is never done a second time, and only for a pointer
// that came up outside this window (our own window would place it in the arrange view).
bool Gui::tryFileMessageDrop(POINT screen_pt, const std::wstring &file, std::wstring *why) {
   if (!_plugin || file.empty() || !_hwnd)
      return false;
   const HWND target_win = WindowFromPoint(screen_pt);
   if (!target_win || pointInWindow(_hwnd, screen_pt))
      return false;

   HWND         got = nullptr;
   std::wstring err;
   if (!postFileDropMessage(target_win, file, screen_pt, &got, &err)) {
      _plugin->log(CLAP_LOG_INFO, "gui: the file message did not reach the host: %s",
                   utf8FromWide(err).c_str());
      return false;
   }
   _plugin->log(CLAP_LOG_INFO, "gui: the file was sent to %s as a file message (WM_DROPFILES): %s",
                utf8FromWide(describeWindow(got)).c_str(), utf8FromWide(file).c_str());
   dndLog("gui: the file message route was used - no OLE drop target was involved");
   if (why)
      *why += L" - the file was sent to " + describeWindow(got) + L" as a file message too";
   return true;
}

// The release of a hand-carried drag. The point comes from the pointer itself: a host
// that steals the messages leaves this window with an older position than the one the
// user let go at.
void Gui::finishHandDragOut(POINT logical_pt) {
   const std::wstring file = _drag_arm_file;
   _drag_manual = false;
   if (!_plugin || file.empty()) {
      clearDragState();
      return;
   }
   POINT scr{};
   if (!GetCursorPos(&scr))
      scr = POINT{LONG(logical_pt.x), LONG(logical_pt.y)}; // no pointer to ask: best effort
   handOffFile(file, logical_pt, scr);
   clearDragState();
   invalidate();
}

// ------------------------------------------------------------------ library drag
// A press on a library file row (or on the viewer's piano roll) arms a drag. The
// drag is then handled in two stages:
//   * the pointer stays inside this window -> we move a ghost ourselves and place
//     the clip when the button comes up. No OLE is involved, so this works in any
//     host, also when the host has its own mouse handling.
//   * the pointer leaves this window       -> an OLE drag (CF_HDROP of the library
//     file) is handed to the shell, so the DAW can accept it on a track. Our own
//     IDropTarget still accepts a drag that comes back in.
void Gui::armDrag(POINT p, const std::wstring &path, const std::wstring &label) {
   if (path.empty() || !_plugin)
      return;
   _drag_src_path  = path;
   _drag_src_label = label;
   _drag_pending   = true;
   _drag_moved     = false;
   _drag_out       = false;
   _drag_start     = p;
   _drag_pt        = p;
   _drag           = DRAG_FILE_IN;
   _plugin->log(CLAP_LOG_INFO, "gui: a drag of %s is armed", utf8FromWide(path).c_str());
   invalidate();
}

// the shell's drag threshold is in physical pixels, our points are logical
bool Gui::passedDragThreshold(POINT p) const {
   const double s = _scale > 0.0 ? _scale : 1.0;
   const double nx = std::max(4.0, double(GetSystemMetrics(SM_CXDRAG))) / s;
   const double ny = std::max(4.0, double(GetSystemMetrics(SM_CYDRAG))) / s;
   return std::fabs(double(p.x) - double(_drag_start.x)) >= nx
          || std::fabs(double(p.y) - double(_drag_start.y)) >= ny;
}

bool Gui::insideWindow(POINT p) const {
   return p.x >= 0.0f && p.y >= 0.0f && float(p.x) < _w && float(p.y) < _h;
}

// stage 2: the pointer is outside, so the shell (and therefore the DAW) takes over
void Gui::beginOleDrag() {
   if (_ole_drag || _drag_manual || _drag_src_path.empty() || !_plugin)
      return;

   _drag_pending = false;
   _drag_out     = true;
   _drag         = DRAG_NONE;
   _pressed      = Elem{};
   _hover        = Elem{};

   // DoDragDrop runs its own modal loop and tracks the mouse: give up our capture
   // first, otherwise the drag never sees a move or the button release.
   if (_captured) {
      ReleaseCapture();
      _captured = false;
   }

   _plugin->log(CLAP_LOG_INFO, "gui: library drag of %s leaves the window", utf8FromWide(_drag_src_path).c_str());

   _ole_drag = true;
   DWORD       effect = DROPEFFECT_NONE;
   std::wstring       err;
   HRESULT            hr = S_OK;
   DragOutcome        how = DragOutcome::failed;
   DropWhere          where;
   const bool  ok     = startFileDragEx(_hwnd, _drag_src_path, DROPEFFECT_COPY, &effect, &err, nullptr, &hr, &how, &where);
   _ole_drag = false;

   if (!ok) {
      _plugin->log(CLAP_LOG_WARNING, "gui: the library drag failed: %s", utf8FromWide(err).c_str());
      offerClipboardFallback(_drag_src_path, err, "failed to start");
   } else if (how == DragOutcome::dropped && where.inside_own) {
      // taken by this window's own drop target: the pattern was placed in the arrange
      // view of the plug-in, which is what a tree -> arrange drag is for - but the DAW
      // received nothing, and the line must not claim it did.
      _plugin->log(CLAP_LOG_INFO, "gui: the library drag was taken by this window: %s",
                   utf8FromWide(_drag_src_path).c_str());
      setStatus(L"the pattern was placed in this plug-in's arrange view (not in the DAW): " + _drag_src_path, true);
   } else if (how == DragOutcome::dropped && where.tool_window) {
      _plugin->log(CLAP_LOG_WARNING, "gui: the library file was taken by a tool window of the host (%s), not by its arrange view",
                   utf8FromWide(where.window).c_str());
      offerClipboardFallback(_drag_src_path,
                             L"the window that took the file (" + where.window +
                                L") is a tool window of the host, not the arrange view",
                             "taken by a tool window of the host");
   } else if (how == DragOutcome::dropped) {
      _plugin->log(CLAP_LOG_INFO, "gui: library drag done, effect %lu", static_cast<unsigned long>(effect));
      setStatus(L"the DAW took the file (effect " + std::to_wstring(static_cast<unsigned long>(effect)) + L"): "
                + _drag_src_path, true);
   } else if (how == DragOutcome::cancelled) {
      _plugin->log(CLAP_LOG_INFO, "gui: the library drag was cancelled");
      setStatus(L"the drag was cancelled - nothing was placed", true);
   } else if (how == DragOutcome::interrupted && leftButtonHeld()) {
      // The loop never ran in this host and the button is still down: keep carrying
      // the pattern by hand, and hand it to the drop target of whatever window the
      // pointer comes up over (same door as the merged file of the DRAG icon).
      _drag        = DRAG_FILE_IN;
      _drag_moved  = true;
      _drag_manual = true;
      if (_hwnd && !_captured) {
         SetCapture(_hwnd);
         _captured = true;
      }
      _plugin->log(CLAP_LOG_WARNING, "gui: the OLE drag loop does not run in this host: the library file is carried by hand");
      setStatus(L"this host does not run the OLE drag loop - the file rides with us: let go over a "
                L"track lane of the DAW", true);
      invalidate();
      return; // the gesture stays armed until the pointer comes up
   } else {
      _plugin->log(CLAP_LOG_INFO, "gui: library drag finished, nothing accepted it (%lu)",
                   static_cast<unsigned long>(effect));
      _plugin->log(CLAP_LOG_INFO, "gui: the reason: %s", utf8FromWide(err).c_str());
      // Nothing took it through OLE: also try the door a host has without an OLE drop
      // target - the plain file message at the window the pointer came up over.
      std::wstring why = err;
      POINT        scr{};
      if (GetCursorPos(&scr))
         tryFileMessageDrop(scr, _drag_src_path, &why);
      offerClipboardFallback(_drag_src_path,
                             why.empty() ? std::wstring(L"the window under the pointer refused the file") : why,
                             how == DragOutcome::interrupted ? "cut short by the host" : "refused");
   }
   logDragResult();
   clearDragState();
   invalidate();
}

// The one line that says how the gesture ended (the drag log holds the same line).
void Gui::logDragResult() {
   if (_plugin && !dragLastResult().empty())
      _plugin->log(CLAP_LOG_INFO, "gui: %s", dragLastResult().c_str());
}

// stage 1 finished inside this window: the pattern lands where it was dropped
void Gui::endInternalDrag(POINT p) {
   if (!_drag_src_path.empty()) {
      if (!dropFileAt(_drag_src_path, _drag_src_label, p))
         setStatus(L"drop a pattern on the arrange area to place it");
   }
   clearDragState();
   invalidate();
}

void Gui::clearDragState() {
   // The merged file the DRAG icon carried has done its job once the gesture is over: the
   // window it was aimed at read it during the drop, or nothing took it at all. Only a file
   // that also went to the clipboard stays on disk a little longer - Ctrl+V comes later, and
   // the clipboard holds the path rather than the bytes. (A file written by EXPORT is never
   // in this list, and the next DRAG / COPY takes over the one that is.)
   if (_plugin && !_drag_arm_file.empty() && !_drag_arm_on_clip)
      _plugin->forgetTempFile(_drag_arm_file);
   _drag_arm_on_clip = false;
   _drag_pending = false;
   _drag_moved   = false;
   _drag_out     = false;
   _drag_manual  = false;
   _drop_hot     = false;
   _drag_src_path.clear();
   _drag_src_label.clear();
   _drop_file.clear();
   _drag_arm_file.clear();
   _marquee_active = false;
   _drag_ids.clear();
   _drag_starts.clear();
   _drag_group     = false;
   if (_drag == DRAG_FILE_IN || _drag == DRAG_FILE_OUT || _drag == DRAG_MARQUEE)
      _drag = DRAG_NONE;
}

// the OLE drop target callbacks ------------------------------------------------
// OLE hands us physical client coordinates; dropFileAt works in logical ones.
bool Gui::dropThunk(void *ctx, const std::wstring &file, POINT client_pt) {
   Gui *gui = static_cast<Gui *>(ctx);
   if (!gui)
      return false;
   const POINT logical = gui->toLogical(client_pt);
   return gui->dropFileAt(file, std::wstring(), logical);
}

DWORD Gui::dropProbeThunk(void *ctx, const std::wstring &file, POINT client_pt) {
   Gui *gui = static_cast<Gui *>(ctx);
   return gui ? gui->dropProbe(file, client_pt) : DWORD(DROPEFFECT_NONE);
}

// A drop is taken on the arrange area (places a clip) and on the library tree /
// viewer (opens the file). Everywhere else - toolbar, gaps - it is refused.
bool Gui::acceptDropAt(POINT logical_pt) const {
   const float x = float(logical_pt.x);
   const float y = float(logical_pt.y);
   return _rc_arrange.contains(x, y) || _rc_tree.contains(x, y) || _rc_view.contains(x, y);
}

// Called for every drag position: tells the shell where the file may land and
// paints the feedback (drawDragGhost). `client_pt` is in physical pixels.
DWORD Gui::dropProbe(const std::wstring &file, POINT client_pt) {
   const size_t      sep  = file.find_last_of(L"\\/");
   const std::wstring leaf = (sep == std::wstring::npos) ? file : file.substr(sep + 1);

   if (file.empty() || !isMidiFile(leaf)) {
      if (_drop_hot || !_drop_file.empty()) {
         _drop_hot = false;
         _drop_file.clear();
         invalidate();
      }
      return DWORD(DROPEFFECT_NONE);
   }

   const POINT p = toLogical(client_pt);

   _drop_hot  = acceptDropAt(p);
   _drop_file = _drop_hot ? file : std::wstring();
   _drop_pt   = p;
   invalidate();
   return _drop_hot ? DWORD(DROPEFFECT_COPY) : DWORD(DROPEFFECT_NONE);
}

// The drop itself. `logical_pt` is in the same logical client coordinates the hit
// tests use (OLE and the automation hook deliver physical pixels and convert here).
bool Gui::dropFileAt(const std::wstring &path, const std::wstring &label, POINT logical_pt) {
   if (!_plugin || path.empty())
      return false;
   if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
      setStatus(L"that file cannot be read");
      return false;
   }

   const size_t       sep  = path.find_last_of(L"\\/");
   const std::wstring leaf = (sep == std::wstring::npos) ? path : path.substr(sep + 1);
   if (!isMidiFile(leaf)) {
      setStatus(L"only .mid files can be dropped here");
      return false;
   }

   _drop_hot = false;
   _drop_file.clear();

   const POINT p = logical_pt;

   if (_rc_arrange.contains(float(p.x), float(p.y))) {
      Arrangement &arr  = _plugin->arrangement();
      double       beat = arrangeBeatAt(float(p.x));
      if (!shiftDown())
         beat = arr.snapValue(beat);
      _insert_beat = std::max(0.0, beat);
      addClipAtView(path, label);
      return true;
   }

   // dropped on the tree or the viewer: show it, do not place it
   if (_rc_tree.contains(float(p.x), float(p.y)) || _rc_view.contains(float(p.x), float(p.y))) {
      _plugin->setViewerPath(path);
      _plugin->stateRef().selected_path = path;
      _selected_path                    = path;
      _rows_dirty                       = true;
      setStatus(L"opened " + displayFileName(leaf));
      invalidate();
      return true;
   }

   return false;
}

// ------------------------------------------------------------------ piano roll
// The key rows of the roll, in two shapes. A wheel notch (Alt + wheel, or Ctrl+Shift as it
// has always been) steps the row height by whole pixels - kRollKeyStep for one notch,
// kRollKeyStepFast with Alt+Shift - which is fine enough to watch a row grow and still lands
// on a number that can be read back. The "↕-" / "↕+" buttons multiply the height instead, the
// same shape the beat axis has: the range runs from half a pixel (a whole 128 key kit as a
// bundle of lines) to 72 px (one key filling the pane), and reaching either end a pixel at a
// time would be a hundred clicks.
// Both keep the key the pointer stands on under the pointer, so the zoom grows around what
// the user is looking at instead of around the top of the pane.
double Gui::rollRowHeight() const {
   if (!_plugin)
      return double(kRollKeyMin);
   const std::wstring                    path = rollPath();
   const std::shared_ptr<const MidiData> m    = path.empty() ? nullptr : _plugin->midiForPath(path);
   int lo = m ? m->keyMin() : 21;
   int hi = m ? m->keyMax() : 89;
   if (hi < lo) {
      lo = 21;
      hi = 89;
   }
   lo               = std::max(0, lo - 1);
   hi               = std::min(127, hi + 1);
   const double file_keys = double(std::max(1, hi - lo + 1));
   const double view_h    = _roll.ok ? std::max(40.0, double(_roll.body.h))
                                     : std::max(40.0, double(_rc_view.h) - 104.0);
   // 0 in _view_key_px means "fit the pane", so the fitted height is what a gesture starts from
   const double fit = view_h / (_view_all_keys ? 128.0 : file_keys);
   if (_view_key_px <= 0.0)
      return fit;
   return std::max(double(kRollKeyMin), std::min(double(kRollKeyMax), _view_key_px));
}

void Gui::rollZoom(double delta_px) {
   rollRowsTo(rollRowHeight() + delta_px);
}

void Gui::rollZoomRowsBy(double factor) {
   if (factor <= 0.0)
      return;
   const double now  = rollRowHeight();
   double       want = now * factor;
   // A row is a whole pixel tall here, so at the thin end of the range a tenth of a pixel is
   // nothing at all: a press that would leave the height where it was steps one whole pixel in
   // the direction asked for instead. (A roll fitted to 2 px per key multiplied by 1.2 stays
   // 2 px, and the button looks dead - which is exactly what a short pane used to show.)
   if (factor > 1.0 && want <= now + 0.5)
      want = now + double(kRollKeyStep);
   else if (factor < 1.0 && want >= now - 0.5)
      want = now - double(kRollKeyStep);
   rollRowsTo(want);
}

void Gui::rollRowsTo(double want_px) {
   if (!_plugin)
      return;

   const std::wstring                    path = rollPath();
   const std::shared_ptr<const MidiData> m    = path.empty() ? nullptr : _plugin->midiForPath(path);
   int lo = m ? m->keyMin() : 21;
   int hi = m ? m->keyMax() : 89;
   if (hi < lo) {
      lo = 21;
      hi = 89;
   }
   lo                = std::max(0, lo - 1);
   hi                = std::min(127, hi + 1);
   const double  file_keys = double(std::max(1, hi - lo + 1));
   const double  view_h    = _roll.ok ? std::max(40.0, double(_roll.body.h))
                                      : std::max(40.0, double(_rc_view.h) - 104.0);
   const double  file_fit  = view_h / file_keys; // the file's own range, exactly fitted

   // Outward past "the pattern's range fits" the roll takes in the rest of the kit - all
   // 128 keys - and from there the rows keep shrinking. Inward, the kit view is left as
   // soon as the pattern's own range is tall enough to fill the pane again. That is what
   // makes both ends of the range reachable: before, the file's height was the floor.
   const bool    kit_before = _view_all_keys;
   const double  fit_before = view_h / (kit_before ? 128.0 : file_keys);
   // the height this gesture asks for, inside the range the roll can show
   double        px         = std::max(double(kRollKeyMin), std::min(double(kRollKeyMax), want_px));
   // Whether the gesture asked for one of the two ends of the range (at or past it). Those
   // ends are kept exactly, whatever else is fitted - see the fit band further down, which
   // would otherwise swallow a half pixel row on a short pane (128 keys fitted to 85 points
   // is 0.66 px, and 0.5 sits inside its tolerance).
   const bool    at_end     = want_px <= double(kRollKeyMin) + 1e-9
                            || want_px >= double(kRollKeyMax) - 1e-9;

   // What the roll looked like the last time it was painted: that is the geometry the
   // pointer was standing on, and the anchor comes from it. Outside the roll (a press of
   // a header button while the cursor sits above it) the middle of the pane is the anchor.
   const bool   have_geo = _roll.ok && _roll.row_h > 0.05f;
   const double top_now  = have_geo ? double(_roll.top) : 0.0;
   const double row_now  = have_geo ? double(_roll.row_h) : fit_before;
   const int    hi_now_i = have_geo ? _roll.hi : (kit_before ? 127 : hi);
   const bool   in_roll  = have_geo && double(_last_mouse.y) >= top_now
                           && double(_last_mouse.y) <= top_now + view_h;
   const double y_ptr    = in_roll ? double(_last_mouse.y) : top_now + view_h * 0.5;
   // The (fractional) key standing at that point, from rowY(key) = top - scroll +
   // (hi - key) * row. The scroll grows downward, so the key comes off `hi` by the row
   // count - the sign of that term is what the anchor hangs on: with it reversed the
   // anchor lands outside the visible keys, the scroll it asks for is hopeless, and the
   // clamp throws the view back to the very top of the kit on every zoom.
   const double key_at   = rollKeyFractionAtY(y_ptr, top_now, _view_scroll, row_now, hi_now_i);

   // Only ever whole steps of kRollKeyStep: the height lands on readable numbers instead
   // of drifting away by a third of a pixel here and there. The two ends of the range are
   // kept exactly - half a pixel for a whole 128 key kit, 72 for a single key - because a
   // rounded step would never quite reach them.
   const double row_lo = double(kRollKeyMin), row_hi = double(kRollKeyMax);
   if (px <= row_lo + 1e-9)
      px = row_lo;
   else if (px >= row_hi - 1e-9)
      px = row_hi;
   else
      px = double(std::llround(px / double(kRollKeyStep))) * double(kRollKeyStep);

   if (!_view_all_keys && px < file_fit && file_keys < 128.0)
      _view_all_keys = true; // the pattern fits with room to spare: take in the whole kit
   else if (_view_all_keys && px >= file_fit)
      _view_all_keys = false; // tall enough again: back to the pattern's own range

   const int    lo_new   = _view_all_keys ? 0 : lo;
   const int    hi_new   = _view_all_keys ? 127 : hi;
   const int    keys_new = std::max(1, hi_new - lo_new + 1);
   const double fit_new  = view_h / double(keys_new);

   // back at the fitted height? Then the pane shows everything by itself, nothing has to be
   // scrolled, and the zoom is cleared. The band is a quarter of the step and never smaller
   // than a twentieth of a pixel: with the buttons multiplying the height, the wide band this
   // used to carry swallowed the first press of a gesture on a short pane, and the row zoom
   // then looked dead (the height came back exactly as it was).
   const double fit_tol = std::max(0.05, 0.25 * double(kRollKeyStep));
   if (!at_end && px >= fit_new - fit_tol && px <= fit_new + fit_tol) {
      // exactly what the pane shows by itself: everything on screen, nothing to scroll
      px           = fit_new;
      _view_key_px = 0.0;
      _view_scroll = 0.0;
   } else {
      _view_key_px = px;
      // hold that key at the very same pixel row: scroll = (hi - key) * row - (y - top)
      double scroll = (double(hi_new) - key_at) * px - (y_ptr - top_now);
      scroll        = std::max(0.0, std::min(std::max(0.0, double(keys_new) * px - view_h), scroll));
      _view_scroll  = scroll;
   }
   _plugin->stateRef().viewer_scroll = _view_scroll;
   _plugin->markDirty();

   // what landed under the pointer in the end: it should be the key that was there before
   const double key_after = rollKeyFractionAtY(y_ptr, top_now, _view_scroll, px, hi_new);

   const int shown = keys_new;
   wchar_t   buf[160];
   ezSwprintf(buf, 160, L"the roll's key rows are %.2f pixels tall - %d keys%s", px, shown,
                 _view_key_px <= 0.0 ? L", all of them on screen" : L"");
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO,
                "gui: the roll zoomed its key rows to %.2f pixels per row (%d keys shown, %.2f fits, "
                "the key %d under the pointer stayed at %d)",
                px, shown, view_h / double(shown), int(std::lround(key_at)), int(std::lround(key_after)));
   invalidate();
}

// The beat axis of the roll. 0 in _view_ppb means "the content fills the pane",
// so the first step in has to start from that fitted number. One gesture multiplies by
// kBeatZoomNotch (a wheel notch) or kBeatZoomButton (a press) - half of what it used to
// be, because a single step used to throw several bars out of view at once.
void Gui::rollZoomX(double factor) {
   if (!_plugin || !_roll.ok || factor <= 0.0)
      return;

   // The beat under the pointer stays under the pointer: zooming must not throw away the
   // place the user is looking at. A press of a header button with the cursor outside the
   // roll takes the middle of what is on screen as the anchor instead.
   const bool   in_roll = double(_last_mouse.x) >= double(_roll.left)
                          && double(_last_mouse.x) <= double(_roll.right);
   const double x_ptr   = in_roll ? double(_last_mouse.x)
                                  : (double(_roll.left) + double(_roll.right)) * 0.5;
   const double anchor = rollBeatAt(float(x_ptr));
   const double fit    = double(_roll.body.w) / std::max(0.25, _roll.window_len);
   double       ppb    = _view_ppb > 0.0 ? _view_ppb : fit;
   ppb                 = std::max(0.5, std::min(600.0, ppb * factor));
   if (std::fabs(ppb - fit) < 0.05 * std::max(1.0, fit)) {
      _view_ppb     = 0.0; // back to the fitted roll
      _view_hscroll = 0.0;
   } else {
      _view_ppb     = ppb;
      double scroll = anchor - _roll.window_from - (x_ptr - double(_roll.left)) / ppb;
      const double max_scroll = std::max(0.0, _roll.window_len - double(_roll.body.w) / ppb);
      _view_hscroll = std::max(0.0, std::min(max_scroll, scroll));
   }
   // what is under the pointer in the end - it should be the beat that was there before
   const double eff_ppb = _view_ppb > 0.0 ? _view_ppb : fit;
   const double now_at  = _roll.window_from + _view_hscroll + (x_ptr - double(_roll.left)) / eff_ppb;
   wchar_t buf[96];
   ezSwprintf(buf, 96, L"roll zoom: %.1f pixels per beat", ppb);
   setStatus(buf);
   if (_plugin)
      _plugin->log(CLAP_LOG_INFO,
                   "gui: the roll zoomed to %.2f pixels per beat, %.2f of %.2f beats shown "
                   "(the beat %.2f under the pointer stayed at %.2f)",
                   ppb, double(_roll.body.w) / ppb, _roll.window_len, anchor, now_at);
   invalidate();
}

void Gui::actViewerFit() {
   _view_ppb     = 0.0;
   _view_key_px  = 0.0;
   _view_all_keys = false; // "fit" means the pattern's own range, not the whole kit
   _view_scroll  = 0.0;
   _view_hscroll = 0.0;
   if (_plugin) {
      _plugin->stateRef().viewer_scroll = 0.0;
      _plugin->markDirty();
   }
   setStatus(L"the roll fits the shown content again");
   invalidate();
}

// ------------------------------------------------------------- notes heard on the input
// The plug-in keeps every note-on it hears from its host in a small ring (see
// Plugin::noteHeard). This runs on the gui timer: it takes what arrived since the last
// tick, stamps the key with the moment its light ends and asks for a repaint. The painter
// only reads the stamps, so a note that came in while nothing was painted still lights
// its row exactly once.
void Gui::drainHeardNotes() {
   if (!_plugin)
      return;
   int keys[64] = {0};
   const int got = _plugin->takeHeardKeys(keys, int(sizeof(keys) / sizeof(keys[0])));
   if (got <= 0)
      return;
   const unsigned long long now = GetTickCount64();
   for (int i = 0; i < got; ++i) {
      const int k = std::max(0, std::min(127, keys[i]));
      _heard_at[k] = now + kHeardFlashMs;
   }
   // Said once in a while, not once per hit: a drum track played through the plug-in
   // would otherwise fill the log. It is what tells a user - and a test - that the row
   // of a received note was lit, without reading a single pixel back.
   static unsigned long long s_heard_logged = 0;
   if (now - s_heard_logged >= 700) {
      s_heard_logged = now;
      _plugin->log(CLAP_LOG_INFO, "gui: %d note(s) the host played light their row in the roll (the newest is key %d)",
                   got, int(std::max(0, std::min(127, keys[got - 1]))));
   }
   // While the note map table is asking for a key - listening for what the input plays, or
   // one of the two fields of a rule standing open for typing - the note that just arrived
   // IS the answer. A learn press that never heard a note made no rule of its own, so the
   // key that arrived now is the reason to add one: it is added here and takes this key.
   if (_map_tab && (_map_listen || _map_edit_row >= 0)) {
      const int newest = keys[got - 1]; // the newest of what came in
      int row  = (_map_edit_row >= 0) ? _map_edit_row : _map_learn_row;
      const int half = (_map_edit_row >= 0) ? _map_edit_half : _map_learn_half;
      if (row < 0 && half == 0) {
         actMapAdd(); // the rule this detected key is the source of
         row = _plugin->noteMap().count() - 1;
         if (row >= 0)
            _map_learn_row = row; // from here it is that row which listens
      }
      if (row >= 0) {
         applyMapLearnedKey(row, half, newest);
         return; // it painted and said what it did
      }
   }
   invalidate();
}

// Anything still lit? While a heard note fades the window has to keep painting.
bool Gui::heardAlive() const {
   const unsigned long long now = GetTickCount64();
   for (int k = 0; k < 128; ++k)
      if (_heard_at[k] > now)
         return true;
   return false;
}

// The colour of a heard key's light: amber that loses its opacity in a few even steps, so
// the fade does not invent a new brush for every frame. 0 = nothing lit on that key.
uint32_t Gui::heardTint(int key, unsigned long long now) const {
   if (key < 0 || key > 127)
      return 0;
   const unsigned long long until = _heard_at[key];
   if (!until || now >= until)
      return 0;
   int step = int(((until - now) * 4ull) / kHeardFlashMs); // 4 right away, 1 at the end
   if (step < 1)
      step = 1;
   if (step > 4)
      step = 4;
   static const uint8_t kAlpha[5] = {0x00, 0x24, 0x44, 0x64, 0x86};
   return 0xE8A94C00u | uint32_t(kAlpha[step]);
}

// ---------------------------------------------------------------- roll <-> point
double Gui::rollBeatAt(float px) const {
   if (!_roll.ok || _roll.ppb <= 0.0f)
      return 0.0;
   return _roll.scroll_beats + double(double(px) - double(_roll.left)) / double(_roll.ppb);
}

int Gui::keyAtPoint(float py) const {
   if (!_roll.ok || _roll.row_h <= 0.0f)
      return -1;
   // The row the pixel stands on, exactly as the painter laid the rows out (rollKeyAtY):
   // the boundary between two keys is the line their rows share, not the middle of a
   // row. Scrubbing the key names, selecting a key's notes and dragging a note up or
   // down all ask this question, so they all land on the same key the pointer is on.
   return _roll.keyAt(double(py));
}

// The row a press stands on, in the very numbers the painter used. A gutter press and a
// scrub both leave this line behind, so "I held the middle of C2's row and heard B1" is
// reproducible from the log alone - and tmharness can compute the pixel that belongs to
// a chosen key and check that the key it hears is the one drawn there.
void Gui::logRollRow(POINT p, int key) {
   if (!_plugin || !_roll.ok || _roll.row_h <= 0.0f)
      return;
   _plugin->log(CLAP_LOG_INFO,
                "roll row: the press at %.2f,%.2f stands on key %d (rows %.2f px tall from y %.2f, "
                "keys %d..%d, scrolled %.2f px, roll x %.2f, %.2f px per beat, first beat %.2f, "
                "window %.2f .. %.2f beats)",
                double(p.x), double(p.y), key, double(_roll.row_h), double(_roll.top), _roll.lo, _roll.hi,
                double(_roll.scroll_px), double(_roll.left), double(_roll.ppb), double(_roll.scroll_beats),
                double(_roll.window_from), double(_roll.window_from + _roll.window_len));
}

// The note under a point, and which part of it that point stands on. The elements recorded
// while painting are searched from the topmost down: the last pushed note wins, which is the
// one drawn over the others.
int Gui::noteZoneAt(float px, float py, NoteZone *zone) const {
   if (zone)
      *zone = NZ_NONE;
   if (!_roll_midi)
      return -1;
   for (auto it = _elems.rbegin(); it != _elems.rend(); ++it) {
      if (it->kind != EL_VIEW_NOTE || !it->r.contains(px, py))
         continue;
      const size_t i = size_t(it->index);
      if (i >= _roll_midi->notes.size())
         continue;
      const Note &n     = _roll_midi->notes[i];
      const double right =
          double(_roll.left)
          + (double(n.tick) + std::max(0.0, n.dur)) / _roll.div * double(_roll.ppb)
          - double(_roll.scroll_beats) * double(_roll.ppb);
      // The stretch zones at the two ends of the note. Neither of them ever takes in more than
      // half of it: a drum hit drawn three pixels wide would otherwise be nothing but
      // "stretch", and the pointer could never promise a move (which is what a note that is
      // mostly body is for). The left one is new in 0.15.1 and only opens on a note wide enough
      // to keep a body between the two handles.
      const float zone_w = noteLenZoneW(it->r.w);
      NoteZone    z      = NZ_BODY;
      if (px >= float(right) - zone_w) {
         z = NZ_LEN;
      } else if (it->r.w >= 2.0f * zone_w + 3.0f && px <= it->r.x + zone_w) {
         z = NZ_LEN_L;
      } else {
         // The band along the top edge (0.15.1: the bottom edge is a note's edge again, not a
         // strength handle). It only exists on a note whose row is tall enough for the middle
         // to stay grabbable, and it is measured on the very rectangle the painter drew - the
         // same numbers, so the pointer promises what the press will do.
         const float row_h = _roll.row_h;
         const int   k     = std::max(_roll.lo, std::min(_roll.hi, n.key));
         const float y     = float(_roll.rowY(k)) + 1.0f;
         const float vh    = std::max(1.0f, row_h - (row_h > 5.0f ? 2.0f : 0.0f));
         if (row_h >= kNoteVelMinRow && vh >= 2.0f * kNoteVelBand) {
            const float band = std::min(kNoteVelBand, vh * 0.34f);
            if (py < y + band)
               z = NZ_VEL_UP;
         }
      }
      if (zone)
         *zone = z;
      return it->index;
   }
   return -1;
}

int Gui::noteIndexAt(float px, float py, bool *edge) const {
   NoteZone zone = NZ_NONE;
   const int i   = noteZoneAt(px, py, &zone);
   if (edge)
      *edge = (zone == NZ_LEN || zone == NZ_LEN_L);
   return i;
}

// ---------------------------------------------------------------- selection
void Gui::clearNoteSelection() {
   std::fill(_note_sel.begin(), _note_sel.end(), uint8_t(0));
}

int Gui::selectedNoteCount() const {
   int n = 0;
   for (uint8_t s : _note_sel)
      if (s)
         ++n;
   return n;
}

void Gui::selectAllNotes() {
   if (_note_sel.empty())
      return;
   std::fill(_note_sel.begin(), _note_sel.end(), uint8_t(1));
   setStatus(std::to_wstring(int(_note_sel.size())) + L" notes selected");
   invalidate();
}

// Everything the rubber band crosses becomes selected; with shift / ctrl held it
// is added to what was already lit.
void Gui::selectNotesInRect(float x0, float y0, float x1, float y1, bool add) {
   if (!_roll.ok)
      return;
   const float bx = std::min(x0, x1), by = std::min(y0, y1);
   const float bw = std::max(x0, x1) - bx, bh = std::max(y0, y1) - by;
   if (!add)
      clearNoteSelection();
   for (const Elem &e : _elems) {
      if (e.kind != EL_VIEW_NOTE || size_t(e.index) >= _note_sel.size())
         continue;
      const bool crosses = e.r.x < bx + bw && e.r.right() > bx && e.r.y < by + bh && e.r.bottom() > by;
      if (crosses)
         _note_sel[size_t(e.index)] = 1;
   }
}

// One key of the roll heard on its own: the built-in synth (when AUDIO OUT is on)
// and, with NOTES OUT on, the very note a downstream drum module receives. The note
// map is applied inside the plug-in, so the raw key goes in as it is written. A key
// tried while an arrange item is shown sounds with that item's own strength (0.16.3).
void Gui::soundKey(int key, int vel, double seconds) {
   if (!_plugin || key < 0)
      return;
   _plugin->peekNote(key, vel, seconds);
   _peek_key   = key; // the roll lights this row for a moment
   _peek_until = GetTickCount64() + 600;
   invalidate();
}

// The key names down the left of the roll are a control of their own: one click
// selects every note of that key and sounds it, so a single pitch can be checked
// against the drum module below the plug-in without playing the whole pattern.
void Gui::actKeyRow(int key) {
   if (!_roll.ok || key < 0 || !_plugin)
      return;
   clearNoteSelection();
   int picked = 0;
   if (_roll_midi) {
      for (size_t i = 0; i < _note_sel.size(); ++i) {
         if (_roll_midi->notes[i].key != key)
            continue;
         _note_sel[i] = 1;
         ++picked;
      }
   }
   soundKey(key, 110, 0.45);
   const int sounded = _plugin->noteMap().remap(key);

   wchar_t buf[160];
   ezSwprintf(buf, 160, L"key %s: %d note(s) selected, sounding as %s",
                 midiKeyName(key).c_str(), picked, midiKeyName(sounded).c_str());
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: roll key %d clicked (%d notes, sounded as %d)", key, picked, sounded);
}

// Pressed on a key name and carried along the gutter: every row the pointer passes is
// heard, so a whole kit can be walked through without lifting the button. The note
// selection is left where the press put it - the drag is for listening.
void Gui::scrubKeyRow(POINT p) {
   if (!_roll.ok || !_plugin)
      return;
   // the gutter only: the names are what is being scrubbed, the body of the roll
   // still belongs to the notes (a few pixels of slack so a drag that wanders to the
   // right keeps hearing the rows)
   if (float(p.x) >= _roll.body.x + 12.0f)
      return;
   if (!_rc_view.contains(float(p.x), float(p.y)))
      return;

   const int key = keyAtPoint(float(p.y));
   if (key < _roll.lo || key > _roll.hi || key == _drag_key_last)
      return;
   _drag_key_last = key;
   soundKey(key, 110, 0.30);

   const int sounded = _plugin->noteMap().remap(key);
   wchar_t   buf[200];
   ezSwprintf(buf, 200, L"scrubbed to key %s (sounding as %s) - keep dragging to hear them one by one",
                 midiKeyName(key).c_str(), midiKeyName(sounded).c_str());
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: roll key %d scrubbed (sounded as %d)", key, sounded);
}

// The selection has to survive the re-sort the plug-in performs when it stores an
// edit: the notes are found again by what they became.
void Gui::remapSelection(const std::vector<Note> &wanted) {
   const std::shared_ptr<const MidiData> m = rollShownMidi();
   _roll_midi = m;
   if (!m) {
      _note_sel.clear();
      return;
   }
   _note_sel.assign(m->notes.size(), 0);
   std::vector<char> used(m->notes.size(), 0);
   for (const Note &w : wanted) {
      for (size_t i = 0; i < m->notes.size(); ++i) {
         if (used[i])
            continue;
         const Note &n = m->notes[i];
         if (n.key == w.key && n.tick == w.tick && n.dur == w.dur) {
            _note_sel[i] = 1;
            used[i]      = 1;
            break;
         }
      }
   }
}

void Gui::noteEditFailed(const std::wstring &why) {
   setStatus(L"the notes here cannot be changed: " + why);
   if (_plugin)
      _plugin->log(CLAP_LOG_WARNING, "gui: note edit refused (%s)", utf8FromWide(why).c_str());
}

// The arrange item the VIEWER shows: the item being edited wins, otherwise exactly
// one item selected in the ARRANGE area - but only while the last thing the user
// touched was in the arrange area. A press in the library tree or in the roll gives
// the display back to the selected file, so "show me this file" always wins over a
// selection made earlier somewhere else.
const Clip *Gui::shownClip() const {
   if (!_plugin)
      return nullptr;
   if (_edit_clip) {
      if (const Clip *c = _plugin->state().arrangement.find(_edit_clip))
         return c;
   }
   if (!_follow_arrange)
      return nullptr;
   return _plugin->state().arrangement.onlySelected();
}

// Which pane a press landed in. The VIEWER follows the arrange selection only after
// the arrange area was touched; the library tree and the roll take it back. Such a press is
// also the user speaking about the play button again (0.15.2): a header word that was clicked
// to pin the button stops pinning, because the pointer just said something more recent.
void Gui::viewerFollowsArrange(bool follow) {
   _play_pinned = -1;
   if (_follow_arrange == follow)
      return;
   _follow_arrange = follow;
   invalidate();
}

// What the roll shows: the arrange item it follows (its own notes once it has any),
// otherwise the library file that is selected in the tree (read-only).
std::wstring Gui::rollPath() const {
   if (const Clip *c = shownClip())
      return c->path;
   return _plugin->viewerPath();
}

// The note data the roll is showing right now. For an arrange item that is its own
// copy when it has one (edited in the roll), otherwise the library file itself.
std::shared_ptr<const MidiData> Gui::rollShownMidi() const {
   if (const Clip *c = shownClip())
      return _plugin->midiForClip(*c); // no copy is made here: showing never edits
   const std::wstring path = _plugin->viewerPath();
   return path.empty() ? nullptr : _plugin->midiForPath(path);
}

// An edit goes to the clip being edited - never to the library file. Every other
// clip of the same file keeps its own data, and the file on disk stays as it is.
bool Gui::commitClipNotes(const MidiData &notes) {
   if (!_edit_clip) {
      noteEditFailed(L"only an item placed in the arrange area has editable notes");
      return false;
   }
   return _plugin->setClipNotes(_edit_clip, notes);
}

// The grid the notes of the roll snap to. It is the roll's own setting (kept with the
// project, see core/state.h): "snap" switches it off entirely, and the button next to it
// picks which place on the beat a note lands on - the bar, or a division of it down to
// sixty-fourth notes. The roll draws its guide lines at those same places, so the grid is
// seen rather than remembered.
bool Gui::rollSnapActive() const {
   return _plugin && _plugin->rollSnapOn();
}

double Gui::rollGridStep() const {
   if (!rollSnapActive() || !_plugin)
      return 0.0; // no grid: a note goes exactly where the pointer puts it
   return rollSnapBeats(_plugin->rollSnapDiv(), barBeats());
}

namespace {
// A keystroke still has to move a note by something when no grid is set: the plain beat
// division the roll happens to be zoomed at, which is what the snapping used to be.
double nudgeStep(const RollGeo &geo) {
   const double ppb = double(geo.ppb);
   if (ppb >= 34.0)
      return 0.25; // sixteenth
   if (ppb >= 16.0)
      return 0.5;  // eighth
   return 1.0;    // quarter
}
} // namespace

// "edit" / "done". Only an item placed in the ARRANGE area can be edited: the roll
// then shows that clip's own note data (a private copy in memory), and every change
// stays inside that one clip. A library file is never editable and never written to.
void Gui::actViewerEdit(bool on, uint64_t clip_id) {
   if (!_plugin)
      return;

   if (!on) {
      _edit_clip   = 0;
      _band_active = false;
      _drag_note   = -1;
      _speak_key   = -1; // the next edit gets to sound its own note again
      _drag_base.notes.clear();
      _drag_base_sel.clear();
      clearNoteSelection();
      setStatus(L"the roll shows the library file again - read-only");
      _plugin->log(CLAP_LOG_INFO, "gui: the note editor closed");
      invalidate();
      return;
   }

   // No clip id: the one selected arrange item, if there is exactly one.
   if (!clip_id) {
      const Clip *one = _plugin->state().arrangement.onlySelected();
      if (!one) {
         setStatus(L"notes can only be edited for an item in the ARRANGE area: "
                   L"double-click one there (or select exactly one)", true);
         _plugin->log(CLAP_LOG_INFO, "gui: the note editor refused - no single arrange clip selected");
         return;
      }
      clip_id = one->id;
   }

   Clip *c = _plugin->arrangement().find(clip_id);
   if (!c) {
      setStatus(L"that arrange item is gone");
      return;
   }

   // The clip gets its own note data now (or keeps the copy it already had). The
   // library file, and every other clip made from it, are left exactly as they are.
   const std::shared_ptr<MidiData> own = _plugin->clipNotesForEditing(clip_id);
   if (!own) {
      noteEditFailed(L"this item's file cannot be read");
      return;
   }

   _edit_clip = clip_id;
   _plugin->setViewerPath(c->path);
   wchar_t buf[192];
   ezSwprintf(buf, 192, L"editing this clip's own %d notes (in memory) - the library file stays as it is",
                 int(own->notes.size()));
   setStatus(buf, true);
   _plugin->log(CLAP_LOG_INFO, "gui: clip %llu opened in the note editor (%d notes of its own, %s)",
                static_cast<unsigned long long>(clip_id), int(own->notes.size()), utf8FromWide(c->path).c_str());
   _speak_key = -1; // the note landed sounds as soon as it is moved to a new pitch
   _note_sel.clear(); // rebuilt by the painter, nothing is selected yet
   invalidate();
}

// The content an edit is applied to. During a drag that is the snapshot taken at
// the press (so the drag never accumulates its own steps); for a single step (a
// keystroke) it is what is on screen right now.
void Gui::moveNotesBy(double dbeat, int dkey) {
   if (!rollEditing() || !_roll_midi)
      return;
   const bool dragging =
       _drag == DRAG_NOTE_MOVE || _drag == DRAG_NOTE_SIZE || _drag == DRAG_NOTE_SIZE_L || _drag == DRAG_NOTE_VEL;
   if (!dragging || _drag_base.notes.size() != _note_sel.size()) {
      _drag_base     = *_roll_midi;
      _drag_base_sel = _note_sel;
      _drag_last_beat = 0.0;
      _drag_last_key  = 0;
      _drag_stepped   = false;
      // a keystroke is a gesture of its own: one undo takes one arrow press back
      if (!dragging)
         pushArrangeHistory(L"notes stepped by key");
   }
   if (_drag_base.notes.empty())
      return;

   if (!shiftDown()) {
      const double step = rollGridStep();
      if (step > 0.0)
         dbeat = std::round(dbeat / step) * step;
   }
   // Nothing to do only when this is the step that is already applied. A delta of zero is a
   // move like any other - it is the way back to the row the note was grabbed on.
   if (_drag_stepped && std::fabs(dbeat - _drag_last_beat) < 1e-9 && dkey == _drag_last_key)
      return;

   MidiData          work   = _drag_base;
   std::vector<Note> wanted;
   int               speak_key = -1; // what to hear when the move landed
   int               speak_vel = 100;
   for (size_t i = 0; i < work.notes.size() && i < _drag_base_sel.size(); ++i) {
      if (!_drag_base_sel[i])
         continue;
      Note  &n = work.notes[i];
      const Note &o = _drag_base.notes[i];
      n.tick     = std::max(0.0, o.tick + dbeat * _roll.div);
      n.key      = std::max(0, std::min(127, o.key + dkey));
      wanted.push_back(n);
      // the grabbed note speaks for the group; a keystroke has no grab, so the first
      // selected note does
      if (speak_key < 0 || (_drag_note >= 0 && size_t(_drag_note) == i)) {
         speak_key = n.key;
         speak_vel = std::max(1, n.vel);
      }
   }
   if (wanted.empty())
      return;
   if (!commitClipNotes(work))
      return;
   remapSelection(wanted);
   _drag_last_beat = dbeat;
   _drag_last_key  = dkey;
   _drag_stepped   = true;

   // where the note landed is heard at once: moving a hit onto another drum is the
   // question "does that sound right there", and the answer should not need a whole
   // preview. Only a new pitch speaks - a slide along one row stays silent, and so
   // does every pixel of the way across rows already heard.
   if (speak_key >= 0 && speak_key != _speak_key) {
      _speak_key = speak_key;
      soundKey(speak_key, speak_vel, 0.22);
      if (dragging)
         _plugin->log(CLAP_LOG_INFO,
                      "gui: the dragged note landed on key %d (%+d keys off the row it was grabbed on)",
                      speak_key, dkey);
   }

   if (!dragging)
      _plugin->log(CLAP_LOG_INFO, "gui: %d notes stepped by %.4f beats, %+d keys", int(wanted.size()), dbeat,
                   dkey);
}

void Gui::lengthenNotesBy(double dbeat) {
   if (!rollEditing() || !_roll_midi)
      return;
   const bool dragging = _drag == DRAG_NOTE_SIZE;
   if (!dragging || _drag_base.notes.size() != _note_sel.size()) {
      _drag_base     = *_roll_midi;
      _drag_base_sel = _note_sel;
   }
   if (!shiftDown()) {
      const double step = rollGridStep();
      if (step > 0.0)
         dbeat = std::round(dbeat / step) * step;
   }

   MidiData          work   = _drag_base;
   std::vector<Note> wanted;
   for (size_t i = 0; i < work.notes.size() && i < _drag_base_sel.size(); ++i) {
      if (!_drag_base_sel[i])
         continue;
      Note       &n = work.notes[i];
      const Note &o = _drag_base.notes[i];
      n.dur         = std::max(_roll.div * 0.03, o.dur + dbeat * _roll.div); // never shorter than 1/32
      wanted.push_back(n);
   }
   if (wanted.empty())
      return;
   if (!commitClipNotes(work))
      return;
   remapSelection(wanted);
}

// The same length, taken from the other end: the pointer holds the note's **start**, its end
// stays exactly where it was. That is how a hit is slid into place without losing where its
// tail lands - a fill whose notes all end on the same grid line keeps that, one handle at a
// time. The grid is applied to the start (the thing being aimed at), and the note never turns
// inside out: its length keeps the same floor the right handle honours.
void Gui::trimNotesFromLeftBy(double dbeat) {
   if (!rollEditing() || !_roll_midi)
      return;
   const bool dragging = _drag == DRAG_NOTE_SIZE_L;
   if (!dragging || _drag_base.notes.size() != _note_sel.size()) {
      _drag_base     = *_roll_midi;
      _drag_base_sel = _note_sel;
   }

   const double step       = shiftDown() ? 0.0 : rollGridStep();
   const double min_len    = _roll.div * 0.03; // never shorter than 1/32, as the right end
   MidiData     work       = _drag_base;
   std::vector<Note> wanted;
   for (size_t i = 0; i < work.notes.size() && i < _drag_base_sel.size(); ++i) {
      if (!_drag_base_sel[i])
         continue;
      Note       &n = work.notes[i];
      const Note &o = _drag_base.notes[i];
      const double end = o.tick + o.dur; // the end that does not move
      double       start = o.tick + dbeat * _roll.div;
      if (step > 0.0)
         start = std::round(start / (step * _roll.div)) * (step * _roll.div);
      start = std::max(0.0, std::min(end - min_len, start));
      n.tick  = start;
      n.dur   = end - start;
      wanted.push_back(n);
   }
   if (wanted.empty())
      return;
   if (!commitClipNotes(work))
      return;
   remapSelection(wanted);
}

// The force of the selected notes, from dragging the band along the top edge of a note: up =
// the hit was struck harder, down = softer. Every step is measured against the snapshot the
// press took (the same rule the move and the length drags follow), so a drag never piles up its
// own pixels, and the note being dragged is heard again whenever its force changed - which is
// the whole question the gesture asks.
void Gui::setNotesVelocityBy(int dvel) {
   if (!rollEditing() || !_roll_midi)
      return;
   const bool dragging = _drag == DRAG_NOTE_VEL;
   if (!dragging || _drag_base.notes.size() != _note_sel.size()) {
      _drag_base     = *_roll_midi;
      _drag_base_sel = _note_sel;
      _drag_last_vel = 0;
   }
   if (dragging && dvel == _drag_last_vel)
      return; // the pointer moved a few pixels without asking for another step

   MidiData          work   = _drag_base;
   std::vector<Note> wanted;
   int               speak_key = -1;
   int               speak_vel = 0;
   for (size_t i = 0; i < work.notes.size() && i < _drag_base_sel.size(); ++i) {
      if (!_drag_base_sel[i])
         continue;
      Note       &n = work.notes[i];
      const Note &o = _drag_base.notes[i];
      n.vel         = std::max(1, std::min(127, o.vel + dvel)); // MIDI has no silent hit
      wanted.push_back(n);
      if (speak_key < 0 || (_drag_note >= 0 && size_t(_drag_note) == i)) {
         speak_key = n.key;
         speak_vel = n.vel;
      }
   }
   if (wanted.empty())
      return;
   if (!commitClipNotes(work))
      return;
   remapSelection(wanted);
   _drag_last_vel = dvel;

   if (speak_key >= 0) {
      soundKey(speak_key, speak_vel, 0.22);
      if (dragging)
         _plugin->log(CLAP_LOG_INFO, "gui: the dragged note was set to velocity %d (%+d from where it was grabbed)",
                      speak_vel, dvel);
   }
   if (!dragging)
      _plugin->log(CLAP_LOG_INFO, "gui: %d notes set by %+d velocity", int(wanted.size()), dvel);
}

void Gui::deleteSelectedNotes() {
   if (!rollEditing()) {
      noteEditFailed(L"the roll is not in edit mode - press \"edit\"");
      return;
   }
   if (!_roll_midi) {
      noteEditFailed(L"nothing is shown in the viewer");
      return;
   }
   const int n = selectedNoteCount();
   if (n <= 0) {
      setStatus(L"no note selected - drag a rectangle over them, or click a key name");
      return;
   }
   MidiData          work = *_roll_midi;
   std::vector<Note> kept;
   kept.reserve(work.notes.size());
   for (size_t i = 0; i < work.notes.size(); ++i)
      if (i >= _note_sel.size() || !_note_sel[i])
         kept.push_back(work.notes[i]);
   work.notes.swap(kept);
   pushArrangeHistory(L"deleted notes");
   if (!commitClipNotes(work))
      return;
   remapSelection(std::vector<Note>{}); // nothing is selected any more
   wchar_t buf[96];
   ezSwprintf(buf, 96, L"%d note(s) removed, %d left", n, int(kept.size()));
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: %d notes removed from %s", n, utf8FromWide(rollPath()).c_str());
   invalidate();
}

// A new note at the point of the roll (a double click, or the "+ note" button).
void Gui::addNoteAt(double beat, int key) {
   if (!rollEditing()) {
      noteEditFailed(L"the roll is not in edit mode - press \"edit\"");
      return;
   }
   if (!_roll_midi) {
      noteEditFailed(L"nothing is shown in the viewer");
      return;
   }
   if (key < 0) {
      const int top = _roll_midi->keyMax();
      key           = top >= 0 ? top : 36;
   }
   key  = std::max(0, std::min(127, key));
   if (beat < 0.0)
      beat = 0.0;
   // The new note lands on the grid when there is one (`Shift` = wherever the pointer is),
   // and it is as long as one grid step - an eighth on a swing grid, a sixty-fourth on a
   // double-bass drum grid. Without a grid the note is a plain eighth long.
   const double step = shiftDown() ? 0.0 : rollGridStep();
   if (step > 0.0)
      beat = std::round(beat / step) * step;

   MidiData work = *_roll_midi;
   Note     n;
   n.tick = beat * _roll.div;
   n.dur  = (step > 0.0 ? step : 0.5) * _roll.div;
   n.key  = key;
   n.vel  = 100;
   n.chan = work.notes.empty() ? 0 : work.notes.front().chan;
   work.notes.push_back(n);
   pushArrangeHistory(L"an added note");
   if (!commitClipNotes(work))
      return;
   remapSelection(std::vector<Note>{n});
   _plugin->peekNote(_plugin->noteMap().remap(key), 110, 0.3);
   wchar_t buf[160];
   ezSwprintf(buf, 160, L"note %s added at beat %.2f (%d notes now)", midiKeyName(key).c_str(), beat,
                 int(work.notes.size()));
   setStatus(buf);
   invalidate();
}

void Gui::actNoteAdd() {
   if (!rollEditing()) {
      actViewerEdit(true);
      if (!rollEditing())
         return;
   }
   // Where the note lands is where the pointer is inside the roll; without that,
   // the beat under the pointer and the highest key already used by the file.
   double beat = _roll.ok ? rollBeatAt(float(_last_mouse.x)) : 0.0;
   int    key  = _roll.ok && _roll.body.contains(float(_last_mouse.x), float(_last_mouse.y))
                     ? keyAtPoint(float(_last_mouse.y))
                     : -1;
   if (key < 0) {
      const std::shared_ptr<const MidiData> m = rollShownMidi();
      key                                     = (m && m->keyMax() >= 0) ? m->keyMax() : 36;
   }
   addNoteAt(beat, key);
}

void Gui::actNoteDelete() {
   if (!rollEditing()) {
      setStatus(L"press \"edit\" first - the notes are only changed on purpose");
      return;
   }
   deleteSelectedNotes();
}

// Split the one selected clip where the insert marker stands: the left half keeps
// playing the source from where it did, the right half continues it, so the two
// halves together are still exactly the original pattern.
void Gui::actCutAtCursor() {
   if (!_plugin)
      return;
   Arrangement &arr = _plugin->arrangement();
   const Clip  *one = arr.onlySelected();
   if (!one) {
      setStatus(L"cut needs exactly one selected clip (\"all\" selects them, a click picks one)");
      return;
   }
   const std::shared_ptr<const MidiData> src     = _plugin->midiForClip(*one);
   const double                          src_len = src ? src->musicalLengthBeats() : 0.0;
   if (src_len <= 0.0) {
      setStatus(L"cut needs a readable source file");
      return;
   }
   const double beat = _insert_beat;
   if (!arr.canSplit(one->id, beat, src_len)) {
      setStatus(L"the cursor is not inside that clip - click the ruler to move it");
      return;
   }
   // Splitting inserts into the clip list, which can move it in memory: the id is
   // what is kept, the pointer is not used again. The cut is one step: "undo" welds
   // the two halves back into the single clip they came from.
   const uint64_t cid = one->id;
   pushArrangeHistory(L"a clip cut at the cursor");
   const uint64_t nid = arr.splitAt(cid, beat, src_len);
   if (!nid) {
      setStatus(L"the clip could not be split");
      return;
   }
   if (_edit_clip == cid || _edit_clip == nid)
      _edit_clip = 0; // the edited clip changed shape: leave the note editor
   _plugin->arrangementChanged();
   wchar_t buf[128];
   ezSwprintf(buf, 128, L"clip cut at beat %.2f - %d clips now", beat, int(arr.clips.size()));
   setStatus(buf);
   _plugin->log(CLAP_LOG_INFO, "gui: clip %llu cut at beat %.3f into %llu",
                static_cast<unsigned long long>(cid), beat, static_cast<unsigned long long>(nid));
   invalidate();
}

// ------------------------------------------------------------------ mouse
// A short name for every element, used in the log so a wrong hit can be spotted.
static const char *const kElemNames[] = {"none",        "tree row",      "tree toggle", "filter",
                                         "filter clear", "tree scroll",  "roll scroll",  "viewer roll",
                                         "arrange ruler", "arrange body", "clip",       "clip edge",
                                         "clip delete",   "x remove",     "all",        "mute",
                                         "lane scroll",   "play",         "stop",       "snap",
                                         "loop",          "notes out",    "drag",
                                         "browse",        "rescan",       "colour",     "audio out",
                                         "tempo -",       "tempo",        "tempo +",    "tempo auto",
                                         "export path",   "out folder",   "copy",       "host sync",
                                         "map tab",      "map add",    "map clear",
                                         "map row",       "map src -",    "map src +",  "map dst -",
                                         "map dst +",     "map delete",   "map src key", "map dst key",
                                         "map name",      "map save",     "map preset",  "map preset x",
                                         "map on/off",    "settings",     "settings x",  "library path",
                                         "library browse", "library auto", "rescan again", "export folder field",
                                         "export browse", "export temp",  "user midi path", "user midi browse",
                                         "preset folder", "export show",
                                         "settings body", "settings close", "library menu", "library menu item",
                                         "split x",    "split y",
                                         "window grip",   "cut",           "clip left edge", "note",
                                         "key row",       "x note",        "+ note",     "zoom -",
                                         "zoom +",        "zoom fit",      "roll hscroll", "edit clip",
                                         "place here",    "copy here",     "row zoom -",   "row zoom +",
                                         // the loop range of the arrange view
                                         "loop on/off",   "loop from selection", "loop clear",
                                         "loop range",    "loop left end",  "loop right end",
                                         // the built-in synth
                                         "synth settings", "synth gain",   "synth backdrop",
                                         "synth close",   "synth panel",   "synth knob",
                                         "map a key",     "standard kit",  "synth key row",
                                         "unmap key",     "key -",         "key +",
                                         "sound -",       "sound +",       "level -",
                                         "level +",       "synth preset name", "synth save",
                                         "synth preset",  "synth preset x", "synth preset folder",
                                         "synth list scroll",
                                         // the roll header
                                         "velocity knob",
                                         // the colour scheme
                                         "scheme \xE2\x97\x80",  "scheme \xE2\x96\xB6",  "scheme name",
                                         "scheme save", "colour editor", "colour backdrop",
                                         "colour close", "colour panel",  "colour chip",
                                         "colour -",      "colour +",      "scheme preset",
                                         "scheme preset x", "scheme save as", "scheme name field",
                                         "scheme standard", "scheme preset folder",
   // new in 0.14.3
   "map learn",       "colour pick",     "synth shape",
   // new in 0.14.8
   "clear map",       "synth scroll bar", "shape number", "level number",
   // new in 0.15.0
   "undo",            "redo",             "snap grid",    "snap division",
   "favourite star",  "favourites filter","back to start",
   // new in 0.15.2
   "map scroll",      "kit list scroll",  "scheme list scroll",
   "default sound",   "pane header",
   // new in 0.15.3: the list of one's own MIDI folders in the settings pop-up
   "user midi add",   "user midi row name", "user midi row x",
   "user midi row show", "user midi list scroll",
   // new in 0.16.0: the ARRANGE header's transport row and the bar the view rides on
   "cursor step back", "cursor step on", "arrange play", "goto end", "arrange hscroll",
   // new in 0.16.1: the knob of the outgoing MIDI at the top of the window, the
   // ask-first switch of the settings pop-up, and the question about a preset
   "velocity out knob", "ask-first switch",
   "ask backdrop",      "ask panel",        "ask OK",       "ask Cancel",
   // new in 0.16.3: the bar strip of the VIEWER (the velocity knob of the one arrange item it
   // shows is the "velocity knob" of 0.14.0 again). The panning dials of 0.16.1 and 0.16.3 -
   // "pan out knob" and "pan knob of the item" - left the screen and this table in 0.16.5.
   "viewer ruler"};

// The table is indexed by ElemKind: one name per kind, in declaration order. Adding a
// new element without its name (or the other way round) now stops the build instead of
// quietly reporting the wrong name in the log.
static_assert(sizeof(kElemNames) / sizeof(kElemNames[0]) == EL_VIEW_RULER + 1,
              "kElemNames must hold exactly one name per ElemKind, in order");

const char *elemKindName(ElemKind kind) {
   const int n = int(sizeof(kElemNames) / sizeof(kElemNames[0]));
   const int i = int(kind);
   return (i >= 0 && i < n) ? kElemNames[i] : "?";
}

void Gui::onMouseDown(POINT p, bool double_click) {
   if (!_plugin)
      return;
   _last_mouse = p;

   // Which press came before this one, and when. A host is free to take the second press of a
   // double click for itself and hand over a plain WM_LBUTTONDOWN - and then every double-click
   // feature of this window would be dead inside that host: the hearing of a library row, the
   // way back to a knob's untouched value (0.16.4). The pair is read when the hand lets go, in
   // onMouseUp: a press that goes on to move is a drag, never a second tap.
   _dbl_pt      = _down_pt;
   _dbl_tick    = _down_tick;
   _down_pt     = p;
   _down_tick   = GetTickCount();
   _down_moved  = false;
   _dbl_pending = false;
   if (double_click)
      _dbl_tick = 0; // Windows already said it; there is nothing left to say here

   const Elem *hit = hitTest(int(p.x), int(p.y));
   if (!hit) {
      if (_filter_active) {
         _filter_active = false;
         invalidate();
      }
      if (_tempo_edit)
         commitTempoEdit(); // a click outside the read-out takes what was typed
      if (_map_edit_row >= 0)
         commitMapKeyEdit(true); // a click on nothing leaves the key as it was
      if (_map_name_edit)
         commitMapNameEdit(true);
      if (_set_field >= 0)
         commitSettingsField(true);
      if (_user_name_edit >= 0)
         commitUserNameEdit(true); // a click on nothing leaves the branch name as it was
      if (_col_name_edit)
         commitThemeNameEdit(true);
      if (_syn_name_edit)
         commitSynthNameEdit(true);
      return;
   }
   _pressed = *hit;
   // The pair of presses is only spent on a control that answers a second press on its own
   // terms, and the answer comes at the moment the hand lets go (onMouseUp) - a press that
   // goes on to move is a drag and was never a second tap (0.16.4).
   if (!double_click && answersDoublePress(hit->kind) && _dbl_tick != 0
       && GetTickCount() - _dbl_tick <= GetDoubleClickTime() && samePlace(p, _dbl_pt, _scale))
      _dbl_pending = true;
   // A pop-up menu is the top layer: a press either runs one of its commands or takes the
   // menu away - it never reaches the pane underneath, which would place or play a pattern,
   // or start listening by accident.
   if (_menu_open) {
      const char *which = menuKindWord(_menu_kind);
      if (hit->kind == EL_LIB_MENU_ITEM) {
         _plugin->log(CLAP_LOG_INFO, "gui: %s menu command %d at %.0f,%.0f", which, hit->index, double(p.x),
                      double(p.y));
         actContextMenu(hit->index);
      } else {
         _plugin->log(CLAP_LOG_INFO, "gui: the %s menu was closed by a click on %s", which,
                      elemKindName(hit->kind));
         closeContextMenu(L"the menu was closed");
      }
      return;
   }
   // The pane the keyboard works in afterwards. A click on the toolbar keeps the
   // previous owner, so pressing "edit" does not move the arrow keys elsewhere.
   const bool in_view    = _rc_view.contains(float(p.x), float(p.y));
   const bool in_tree    = _rc_tree.contains(float(p.x), float(p.y));
   const bool in_arrange = _rc_arrange.contains(float(p.x), float(p.y));
   if (in_view)
      _focus_pane = 1;
   else if (in_tree)
      _focus_pane = 0;
   else if (in_arrange)
      _focus_pane = 2;
   // A press inside a pane is the pointer saying what it wants to hear next (0.15.2), so a
   // play subject that was pinned by a pane's header word loosens again here - the word is
   // the one press that ties it. The toolbar, the splitters and the pop-ups leave it alone.
   if ((in_view || in_tree || in_arrange) && hit->kind != EL_PANE_HEAD)
      _play_pinned = -1;
   // What the VIEWER shows. A press inside the ARRANGE area lets the roll follow
   // the arrange selection (that item's own notes, and only the window of the file
   // that item plays); a press on a library row asks for the library file again.
   // The toolbar, the splitters, the pop-up and the roll's own controls leave the
   // subject where it is.
   switch (hit->kind) {
      case EL_ARR_BODY: case EL_ARR_RULER: case EL_ARR_CLIP: case EL_ARR_EDGE:
      case EL_ARR_EDGE_L: case EL_ARR_DELETE: case EL_ARR_REMOVE: case EL_ARR_SELALL:
      case EL_ARR_MUTE: case EL_ARR_CUT: case EL_ARR_SCROLL:
         viewerFollowsArrange(true);
         break;
      case EL_TREE_ROW: case EL_TREE_TOGGLE: case EL_FILTER:
         viewerFollowsArrange(false);
         break;
      default:
         break;
   }
   _plugin->log(CLAP_LOG_INFO, "gui: pressed %s at %.0f,%.0f",
                elemKindName(hit->kind), double(p.x), double(p.y));

   // Any other click closes the open text field first, so a typed value is not
   // lost (except a click on the very field itself, which is handled below).
   if (_tempo_edit && hit->kind != EL_TEMPO_VALUE)
      commitTempoEdit();
   // A typed key is taken by any click that is not inside the very rule being
   // typed into; clicking the other half of the same rule commits and opens that.
   if (_map_edit_row >= 0
       && !((hit->kind == EL_MAP_SRC_TEXT || hit->kind == EL_MAP_DST_TEXT) && hit->index == _map_edit_row))
      commitMapKeyEdit(hit->kind == EL_MAP_ROW && hit->index == _map_edit_row);
   if (_map_name_edit && hit->kind != EL_MAP_NAME_FIELD)
      commitMapNameEdit(hit->kind == EL_MAP_SAVE ? false : true);
   if (_set_field >= 0 && hit->kind != EL_SET_ROOT_FIELD && hit->kind != EL_SET_EXPORT_FIELD
       && hit->kind != EL_SET_USER_FIELD && hit->kind != EL_SET_THEME_NAME
       && hit->kind != EL_SET_USER_ADD) // "ADD" takes what the add line holds
      commitSettingsField(hit->kind == EL_SET_CLOSE); // a click outside cancels, a button takes it
   // the branch name of one's own folder: only that row's own name cell keeps the row open for
   // typing; every other press takes what was typed (a click on the x of the same row leaves it)
   if (_user_name_edit >= 0
       && !(hit->kind == EL_SET_USER_ROW_NAME && hit->index == _user_name_edit))
      commitUserNameEdit(hit->kind == EL_SET_USER_ROW_DEL && hit->index == _user_name_edit);
   // The two name boxes of the pop-ups work the same way: only the box itself and its own
   // "save" button keep what was typed, anything else cancels.
   if (_col_name_edit && hit->kind != EL_COL_NAME_FIELD)
      commitThemeNameEdit(hit->kind != EL_COL_SAVE);
   if (_syn_name_edit && hit->kind != EL_SYN_NAME_FIELD)
      commitSynthNameEdit(hit->kind != EL_SYN_SAVE);

   switch (hit->kind) {
      case EL_BTN_PLAY:
         actPlayStop();
         return;
      case EL_BTN_STOP:
         actStop();
         return;
      case EL_BTN_SNAP:
         // the snap grid, at the head of the ARRANGE header now (0.15.2): the same cycle
         actSnapCycle();
         return;
      case EL_PANE_HEAD:
         // "LIBRARY" / "ARRANGE": the press says which content the play button owns
         actPlaySubject(hit->index);
         return;
      case EL_BTN_LOOP:
         actLoopToggle();
         return;
      case EL_BTN_OUT:
         actNoteOutToggle();
         return;
      case EL_BTN_AUDIO:
         actAudioOutToggle();
         return;
      case EL_BTN_COPY:
         actCopyMerged();
         return;
      case EL_BTN_HOST:
         actHostToggle();
         return;
      case EL_BTN_SETTINGS:
         actSettings(!_settings_open);
         return;
      case EL_BTN_UNDO:
         actUndo();
         return;
      case EL_BTN_REDO:
         actRedo();
         return;

      // ---- the built-in synth: the toolbar button, the knob, the pop-up ----
      case EL_BTN_SYNTH:
         actSynth(!_syn_open);
         return;
      case EL_SYN_BACK: // the backdrop outside the panel closes the pop-up
         actSynth(false);
         return;
      case EL_SYN_X:
         actSynth(false);
         return;
      case EL_SYN_PANEL: // the body of the panel: a click here does nothing
         return;
      case EL_SYN_KNOB:
      case EL_SYN_GAIN:
      case EL_MIDI_VEL_KNOB:
      case EL_VIEW_VEL_KNOB: { // the knob of the one arrange item the VIEWER shows
         // A knob is turned by dragging up / down (up = more). The value the element
         // carries is the one on screen, and that is where the drag starts; which knob
         // it is comes back through _pressed.index (-1 = the toolbar's output gain,
         // 0..3 = a knob of the SYNTH pop-up). The knob of the outgoing MIDI is a mode of
         // its own: it belongs to the window, not to one arrange item, so a turn of it is
         // not a step in the undo stack of the arrangement.
         // A **double** press takes the knob back to what it was when this build first
         // drew it (0.16.3): the middle of the dial, the kit's own number, "auto" for the
         // tempo - the way a DAW hands a control back, and the only way to land on exactly
         // the untouched value without nudging pixels.
         if (double_click) {
            resetKnobToDefault(hit->kind, hit->index);
            return;
         }
         if (hit->kind == EL_MIDI_VEL_KNOB) {
            _drag           = DRAG_VELOCITY;
            _drag_vel       = true;
            _drag_vel_value = hit->value;
            _drag_vel_y     = double(p.y);
            return;
         }
         if (hit->kind == EL_VIEW_VEL_KNOB) {
            // The knob of an item that is not there any more (the roll shows a library file):
            // the press says so instead of turning nothing.
            if (!hit->id) {
               setStatus(L"this knob works on an item of the ARRANGE area: select one, or "
                         L"double-click one there to edit it");
               return;
            }
            _drag            = DRAG_ITEM_VEL;
            _drag_item       = true;
            _drag_item_id    = hit->id;
            _drag_item_value = hit->value;
            _drag_item_y     = double(p.y);
            return;
         }
         _drag            = DRAG_GAIN;
         _drag_gain       = true;
         _drag_gain_value = hit->value;
         _drag_gain_y     = double(p.y);
         return;
      }
      case EL_SYN_ADD:
         actSynthAdd();
         return;
      case EL_SYN_RESET:
         actSynthReset();
         return;
      case EL_SYN_CLEAR_MAP:
         actSynthClearMap();
         return;
      case EL_SYN_SCROLL_BAR: {
         // The scroll bar of the mapped key list. Grabbing the thumb carries it; a click
         // anywhere else in the track brings that part of the table to the pointer, and
         // keeps the button held so the list can be walked from there.
         // The numbers come from the kit in use, not from what the last paint recorded -
         // a click can arrive before the pop-up painted the table it just changed.
         const Rect   pn    = synthPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area  = synthListArea(pn);
         const Rect   track = synthBarTrackRect(pn);
         const int    rows  = int(synthMappedKeys(_plugin->synthPatch()).size());
         const double shown = double(area.h - 18.0f) / double(kSynRowH);
         const double room  = std::max(0.0, double(rows) * double(kSynRowH) - double(area.h - 18.0f));
         const Rect   thumb = synthBarThumbRect(track, _syn_scroll, room, double(rows), shown);
         if (hit->index != 0) {
            const double where = double(p.y) - double(track.y) - double(thumb.h) * 0.5;
            _syn_scroll        = std::max(0.0, std::min(room,
                                              (track.h > thumb.h)
                                                  ? where * room / double(track.h - thumb.h)
                                                  : room));
         }
         const Rect now = synthBarThumbRect(track, _syn_scroll, room, double(rows), shown);
         _syn_bar_grab   = double(p.y) - double(now.y);
         _drag_bar_last = _syn_scroll;
         _drag_bar_press = _syn_scroll;
         _drag           = DRAG_SYN_BAR;
         invalidate();
         return;
      }
      case EL_SYN_PRESET_SCROLL: {
         // The bar of the saved kits list (0.15.2): the same two gestures as the key list -
         // hold the thumb and carry it, or click the track and bring that part to the pointer.
         const Rect   pn    = synthPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area  = synthPresetArea(pn);
         const Rect   track = synthPresetBarTrackRect(pn);
         const double rows  = double(_syn_presets.size());
         const double shown = double(area.h) / double(kSynPresetRowH);
         const double room  = std::max(0.0, rows * double(kSynPresetRowH) - double(area.h));
         _syn_preset_max_scroll = room;
         const Rect   thumb = synthBarThumbRect(track, _syn_preset_scroll, room, rows, shown);
         if (hit->index != 0) {
            const double where = double(p.y) - double(track.y) - double(thumb.h) * 0.5;
            _syn_preset_scroll = std::max(0.0, std::min(room,
                                              (track.h > thumb.h)
                                                  ? where * room / double(track.h - thumb.h)
                                                  : room));
         }
         const Rect now = synthBarThumbRect(track, _syn_preset_scroll, room, rows, shown);
         _syn_preset_bar_grab = double(p.y) - double(now.y);
         _drag_bar_last       = _syn_preset_scroll;
         _drag_bar_press      = _syn_preset_scroll;
         _drag                = DRAG_SYN_PRESET_BAR;
         invalidate();
         return;
      }
      case EL_COL_PRESET_SCROLL: {
         // ... and the bar of the saved colour schemes
         const Rect   pn    = colourPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area  = colourPresetArea(pn);
         const Rect   track = colourPresetBarTrackRect(pn);
         const double rows  = double(_col_presets.size());
         const double shown = double(area.h) / double(kColPresetRowH);
         const double room  = std::max(0.0, rows * double(kColPresetRowH) - double(area.h));
         _col_preset_max_scroll = room;
         const Rect   thumb = synthBarThumbRect(track, _col_preset_scroll, room, rows, shown);
         if (hit->index != 0) {
            const double where = double(p.y) - double(track.y) - double(thumb.h) * 0.5;
            _col_preset_scroll = std::max(0.0, std::min(room,
                                              (track.h > thumb.h)
                                                  ? where * room / double(track.h - thumb.h)
                                                  : room));
         }
         const Rect now = synthBarThumbRect(track, _col_preset_scroll, room, rows, shown);
         _col_preset_bar_grab = double(p.y) - double(now.y);
         _drag_bar_last       = _col_preset_scroll;
         _drag_bar_press      = _col_preset_scroll;
         _drag                = DRAG_COL_PRESET_BAR;
         invalidate();
         return;
      }
      case EL_SYN_DEFAULT:
         actSynthDefault(hit->index);
         return;
      case EL_SYN_SHAPE_NUMBER: {
         // the number of a shape parameter: an up / down drag turns it, the way a knob does.
         // A double press gives the sound's own number back (0.16.3).
         if (double_click) {
            resetKnobToDefault(hit->kind, hit->index);
            return;
         }
         _syn_scrub_param = hit->index;
         _syn_scrub_row   = -1;
         _syn_scrub_value = hit->value;
         _syn_scrub_y     = double(p.y);
         _syn_scrub_moved = false;
         _drag            = DRAG_SYN_SHAPE;
         return;
      }
      case EL_SYN_LEVEL_NUMBER: {
         // the level number of one mapped key, and the same double press back to the level
         // the standard kit gives that key (0.16.3)
         if (double_click) {
            resetKnobToDefault(hit->kind, hit->index);
            return;
         }
         _syn_scrub_row   = hit->index;
         _syn_scrub_param = -1;
         _syn_scrub_value = hit->value;
         _syn_scrub_y     = double(p.y);
         _syn_scrub_moved = false;
         _drag            = DRAG_SYN_LEVEL;
         return;
      }
      case EL_SYN_ROW:
         actSynthRow(hit->index);
         return;
      case EL_SYN_ROW_DELETE:
         actSynthRowDelete(hit->index);
         return;
      case EL_SYN_NOTE_DOWN:
      case EL_SYN_NOTE_UP:
      case EL_SYN_KIND_DOWN:
      case EL_SYN_KIND_UP:
      case EL_SYN_LEVEL_DOWN:
      case EL_SYN_LEVEL_UP: {
         const int part = hit->kind == EL_SYN_NOTE_DOWN   ? 0
                        : hit->kind == EL_SYN_NOTE_UP     ? 1
                        : hit->kind == EL_SYN_KIND_DOWN   ? 2
                        : hit->kind == EL_SYN_KIND_UP     ? 3
                        : hit->kind == EL_SYN_LEVEL_DOWN  ? 4
                                                          : 5;
         actSynthStep(hit->index, part);
         return;
      }
      case EL_SYN_SHAPE: // one parameter of the sound the selected key plays
         actSynthShape(hit->index, int(hit->value));
         return;
      case EL_SYN_NAME_FIELD:
         actSynthNameEdit(!_syn_name_edit);
         return;
      case EL_SYN_SAVE:
         actSynthSavePreset();
         return;
      case EL_SYN_PRESET:
         actSynthLoadPreset(hit->index);
         return;
      case EL_SYN_PRESET_DEL:
         askPresetDelete(PRESET_KIT, hit->index); // the file goes only after the window asked
         return;
      case EL_SYN_PRESET_FOLDER:
         actSynthPresetFolder();
         return;

      // ---- the colour scheme: the row of the settings pop-up, the editor ----
      case EL_SET_THEME_DOWN: // "Default" (slot 0) and "\u25C0" (slot 1)
         if (hit->index == 2 && hit->value == 0.0)
            actThemeReset();
         else
            actThemeStep(-1);
         return;
      case EL_SET_THEME_UP:
         actThemeStep(+1);
         return;
      case EL_SET_THEME_EDIT:
         actThemeEdit(true);
         return;
      case EL_SET_THEME_NAME:
         actSettingsField(3); // click to type: a saved scheme is called up by name
         return;
      case EL_COL_BACK:
         actThemeEdit(false);
         return;
      case EL_COL_X:
         actThemeEdit(false);
         return;
      case EL_COL_PANEL:
         return;
      case EL_COL_CHIP:
         actColourChipStep(hit->index, int(hit->value));
         return;
      case EL_COL_DOWN:
      case EL_COL_UP:
         actColourStep(hit->index, hit->kind == EL_COL_DOWN ? -1 : +1);
         return;
      case EL_COL_PICK: // any colour at all, through the system's picker
         actColourPick(hit->index);
         return;
      case EL_COL_PRESET:
         applyThemeName(_col_presets[size_t(hit->index)], true);
         return;
      case EL_COL_PRESET_DEL:
         askPresetDelete(PRESET_SCHEME, hit->index); // ask first, then the file goes
         return;
      case EL_COL_SAVE:
         actThemeSave();
         return;
      case EL_COL_RESET:
         actThemeReset();
         return;
      case EL_COL_NAME_FIELD:
         actThemeNameEdit(!_col_name_edit);
         return;
      case EL_COL_PRESET_FOLDER:
         actThemePresetFolder();
         return;

      // ---- the loop range of the ARRANGE view ----------------------------
      // One button for the whole range now (0.16.0): with nothing on the ruler the press takes
      // a range from the selection and switches it on, with a range there it switches it off
      // and on again. Taking the range away is a drag of one end of the band inside a single
      // step of the grid - the two buttons "+ loop" / "x loop" that used to stand at the other
      // end of the header row are gone.
      case EL_ARR_LOOP_TOGGLE:
         actArrangeLoopToggle();
         return;

      // The band in the ruler: its middle moves the range, its two ends resize it. The
      // drag is kept on this side until the button comes up, which is when the range is
      // written and the preview plan is rebuilt to loop inside it.
      case EL_ARR_LOOP_BAND:
      case EL_ARR_LOOP_EDGE_L:
      case EL_ARR_LOOP_EDGE_R: {
         pushArrangeHistory(L"the loop range");
         _drag           = hit->kind == EL_ARR_LOOP_BAND ? DRAG_ARR_LOOP_BAND : DRAG_ARR_LOOP_EDGE;
         _drag_loop      = hit->kind == EL_ARR_LOOP_BAND ? 1 : (hit->kind == EL_ARR_LOOP_EDGE_L ? 2 : 3);
         _drag_loop_a    = _plugin->loopStart();
         _drag_loop_b    = _plugin->loopEnd();
         _drag_orig_start = _drag_loop_a; // the range as it was when the band was grabbed:
         _drag_orig_len   = _drag_loop_b; // every move is computed from these two, so a
         _drag_orig_beat = _drag_loop_beat = arrangeBeatAt(float(p.x)); // drag cannot pile up its own steps
         _loop_dirty     = false;
         _plugin->log(CLAP_LOG_INFO, "gui: the loop band grabbed at beat %.2f (%.2f .. %.2f)", arrangeBeatAt(float(p.x)),
                      _plugin->loopStart(), _plugin->loopEnd());
         invalidate();
         return;
      }

      // ---- the question about a preset (0.16.1) --------------------------
      // The three ways out of the question: OK, Cancel, and a click anywhere outside the
      // panel - which means the same as Cancel, because nothing was answered.
      case EL_CONFIRM_OK:
         answerPresetDelete(true);
         return;
      case EL_CONFIRM_CANCEL:
      case EL_CONFIRM_BACK:
         answerPresetDelete(false);
         return;
      case EL_CONFIRM_PANEL: // the body of the question: a click here does nothing
         return;

      // ---- the settings pop-up ------------------------------------------
      case EL_SET_CLOSE: // the backdrop outside the panel closes the pop-up
         actSettings(false);
         return;
      case EL_SET_X: // the x inside the panel
         actSettings(false);
         return;
      case EL_SET_PANEL: // the body of the panel: a click here does nothing
         return;
      case EL_SET_ROOT_FIELD:
         actSettingsField(0);
         return;
      case EL_SET_EXPORT_FIELD:
         actSettingsField(1);
         return;
      case EL_SET_USER_FIELD:
         actSettingsField(2);
         return;
      case EL_SET_ROOT_BROWSE:
         actSetRootBrowse();
         return;
      case EL_SET_ROOT_CLEAR:
         actSetRootAuto();
         return;
      case EL_SET_RESCAN:
         actSetRescan();
         return;
      case EL_SET_EXPORT_BROWSE:
         actSetExportBrowse();
         return;
      case EL_SET_EXPORT_CLEAR:
         actSetExportTemp();
         return;
      case EL_SET_USER_BROWSE:
         actSetUserBrowse();
         return;
      case EL_SET_USER_ADD:
         actSetUserAdd();
         return;
      case EL_SET_CONFIRM: {
         // ask first / at once: one press switches it, and the ini remembers the answer
         const bool now = !_plugin->confirmPresetDelete();
         _plugin->setConfirmPresetDelete(now);
         setStatus(now ? L"a preset's x asks first again - OK removes it, Cancel keeps it"
                       : L"presets are removed as soon as their x is pressed - the window no longer asks");
         invalidate();
         return;
      }
      case EL_SET_USER_ROW_NAME:
         actSetUserRowName(hit->index);
         return;
      case EL_SET_USER_ROW_DEL:
         actSetUserRowDelete(hit->index);
         return;
      case EL_SET_USER_ROW_SHOW:
         actSetUserRowShow(hit->index);
         return;
      case EL_SET_USER_SCROLL: {
         // the bar of the user midi folder list (0.15.3): the two gestures every other list of
         // this window answers with - hold the thumb, or click the track
         const Rect   pn    = settingsPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area  = settingsUserListRect(pn);
         const Rect   track = settingsUserBarTrackRect(pn);
         const double rows  = double(_plugin->userFolders().size());
         const double shown = double(area.h) / double(kUserRowH);
         const double room  = std::max(0.0, rows * double(kUserRowH) - double(area.h));
         _user_max_scroll   = room;
         const Rect   thumb = synthBarThumbRect(track, _user_scroll, room, rows, shown);
         if (hit->index != 0) {
            const double where = double(p.y) - double(track.y) - double(thumb.h) * 0.5;
            _user_scroll       = std::max(0.0, std::min(room,
                                              (track.h > thumb.h)
                                                  ? where * room / double(track.h - thumb.h)
                                                  : room));
         }
         const Rect now = synthBarThumbRect(track, _user_scroll, room, rows, shown);
         _user_bar_grab = double(p.y) - double(now.y);
         _drag_bar_last = _user_scroll;
         _drag_bar_press = _user_scroll;
         _drag          = DRAG_USER_BAR;
         invalidate();
         return;
      }
      case EL_SET_PRESET_FOLDER:
         actSetPresetReveal();
         return;
      case EL_SET_EXPORT_REVEAL:
         actSetExportReveal();
         return;

      // the left pane in NOTE MAP mode: tabs, the two commands, the rules
      case EL_MAP_TAB:
         actMapTab(hit->index == 1);
         return;
      case EL_MAP_ADD:
         actMapAdd();
         return;
      case EL_MAP_LEARN: // the next key played on the input becomes a rule's key
         actMapLearn();
         return;
      case EL_MAP_CLEAR:
         actMapClear();
         return;
      case EL_MAP_ROW:
         actMapToggle(hit->index);
         return;
      case EL_MAP_SWITCH: // the on / off box at the head of the row
         actMapToggle(hit->index);
         return;
      case EL_MAP_SRC_DOWN:
         actMapShift(hit->index, true, shiftDown() ? -12 : -1);
         return;
      case EL_MAP_SRC_UP:
         actMapShift(hit->index, true, shiftDown() ? 12 : 1);
         return;
      case EL_MAP_DST_DOWN:
         actMapShift(hit->index, false, shiftDown() ? -12 : -1);
         return;
      case EL_MAP_DST_UP:
         actMapShift(hit->index, false, shiftDown() ? 12 : 1);
         return;
      case EL_MAP_DEL:
         actMapDelete(hit->index);
         return;
      case EL_MAP_SRC_TEXT: // the two keys of a rule: a click opens them for typing
         actMapKeyEdit(hit->index, 0);
         return;
      case EL_MAP_DST_TEXT:
         actMapKeyEdit(hit->index, 1);
         return;
      case EL_MAP_NAME_FIELD: // the preset name: click to type a new one
         actMapNameEdit(true);
         return;
      case EL_MAP_SAVE: // write the table into <name>.tmmap
         actMapSavePreset();
         return;
      case EL_MAP_PRESET: // pull a saved map into the table
         actMapLoadPreset(hit->index);
         return;
      case EL_MAP_PRESET_DEL: // remove that file - after the window asked
         askPresetDelete(PRESET_MAP, hit->index);
         return;
      case EL_BTN_COLOR:
         actColor(hit->index);
         return;
      case EL_BTN_TEMPO_DOWN:
         actTempoStep(shiftDown() ? -10.0 : -1.0);
         return;
      case EL_BTN_TEMPO_UP:
         actTempoStep(shiftDown() ? 10.0 : 1.0);
         return;
      case EL_BTN_TEMPO_AUTO:
         actTempoAuto();
         return;
      case EL_TEMPO_VALUE:
         // A press on the read-out does both jobs: moving sideways scrubs the
         // tempo, letting go without moving opens the field for typing. Which of
         // the two it was is decided when the button comes up. A **double** press
         // takes the tempo back to "auto" (0.16.3) - the value this read-out has
         // when nothing was pinned.
         if (double_click) {
            resetKnobToDefault(hit->kind, hit->index);
            return;
         }
         _drag           = DRAG_TEMPO;
         _drag_orig_beat = _plugin->previewTempo();
         _drag_orig_size = double(p.x);
         _tempo_scrubbed = false;
         return;
      case EL_BTN_DRAG:
         // press, drag onto a DAW track, release: the merged .mid is written when
         // the button goes down so the drag can start on the first move
         armDragOut(p);
         return;
      case EL_BTN_EXPORT_PATH:
         actRevealExport();
         return;
      case EL_BTN_EXPORT_FOLDER:
         actExportFolder();
         return;
      case EL_BTN_BROWSE:
         browseForFolder();
         return;
      case EL_BTN_RESCAN:
         _plugin->rescanRoot();
         _rows_dirty = true;
         setStatus(L"rescanning the library");
         return;

      // the mouse only commands of the arrange header: a DAW keeps the keyboard
      // focus, so Del / Ctrl+A / M never reach this window
      case EL_ARR_START: // "<<": view and cursor back to bar 1
         actGotoStart();
         return;
      case EL_ARR_STEP_LEFT: // "<" : the cursor one step of the grid back
         actCursorStep(-1);
         return;
      case EL_ARR_STEP_RIGHT: // ">" : the cursor one step of the grid on
         actCursorStep(+1);
         return;
      case EL_ARR_GOTO_END: // ">>": the cursor behind the last item
         actGotoEnd();
         return;
      case EL_ARR_PLAY: // the ▶ of this view: play / stop the arrangement
         actPlayArrange();
         return;
      case EL_ARR_REMOVE:
         actDeleteSelected();
         return;
      case EL_ARR_CUT:
         actCutAtCursor();
         return;
      case EL_ARR_SELALL:
         actSelectAll();
         return;
      case EL_ARR_MUTE:
         actMuteSelected();
         return;
      // the two placement commands that used to sit in the VIEWER header: what the
      // VIEWER shows lands in the arrange area - the library file it shows
      // ("+ place"), or a copy of the arrange item it shows ("+ copy")
      case EL_ARR_PLACE:
         actPlaceLibraryClip();
         return;
      case EL_ARR_COPY:
         actCopyShownClip();
         return;

      case EL_FILTER:
         _filter_active = true;
         if (_hwnd)
            SetFocus(_hwnd);
         invalidate();
         return;

      case EL_FILTER_CLEAR:
         actFilterClear();
         return;

      // ---- the viewer header: zoom, note commands, the edit switch -------
      case EL_VIEW_ZOOM_FIT:
         actViewerFit();
         return;
      case EL_VIEW_ZOOM_IN:
         rollZoomX(shiftDown() ? kBeatZoomButtonFast : kBeatZoomButton);
         return;
      case EL_VIEW_ZOOM_OUT:
         rollZoomX(shiftDown() ? 1.0 / kBeatZoomButtonFast : 1.0 / kBeatZoomButton);
         return;
      // the roll's other axis: the key rows themselves. One press multiplies the row height,
      // the same shape the beat buttons have (Shift takes the bigger step): the range from
      // half a pixel per row to 72 px has to be reachable in a handful of presses. "fit" puts
      // the kit back on screen.
      case EL_VIEW_KEY_ZOOM_IN:
         rollZoomRowsBy(shiftDown() ? kRollKeyButtonFast : kRollKeyButton);
         return;
      case EL_VIEW_KEY_ZOOM_OUT:
         rollZoomRowsBy(shiftDown() ? 1.0 / kRollKeyButtonFast : 1.0 / kRollKeyButton);
         return;
      case EL_VIEW_NOTE_ADD:
         actNoteAdd();
         return;
      case EL_VIEW_NOTE_DEL:
         actNoteDelete();
         return;
      case EL_VIEW_EDIT:
         actViewerEdit(!rollEditing());
         return;
      // ---- the grid the notes land on ------------------------------------
      // The grid belongs to the roll, and since 0.16.4 the roll's bar strip catches a press on
      // it too: both buttons therefore answer whenever a pattern is shown, editing or not.
      case EL_VIEW_SNAP:
         actRollSnapToggle();
         return;
      case EL_VIEW_SNAP_DIV:
         // a plain press walks the grid finer, `Shift` the other way round: the fine end of
         // the range is where a drum seat spends most of its time
         actRollSnapStep(shiftDown() ? -1 : 1);
         return;

      // ---- the favourites of the LIBRARY pane -----------------------------
      case EL_LIB_FAV_FILTER:
         actFavFilter();
         return;
      case EL_TREE_FAV:
         actFavToggle(hit->index);
         return;

      // the key name at the left of the roll: select that key and hear it. Holding
      // the button and walking along the names hears every row that is passed.
      case EL_VIEW_KEYROW:
         actKeyRow(hit->index);
         logRollRow(p, hit->index); // which row that pixel really stands on
         _drag         = DRAG_KEYROW;
         _drag_key_last = hit->index; // this one has just been heard
         return;

      // a note: select it (Ctrl adds / removes), then a drag moves it. Grabbing either of its
      // ends changes the length instead of the place, the band along its top edge the force of
      // the hit.
      case EL_VIEW_NOTE: {
         const int i = hit->index;
         if (i < 0 || size_t(i) >= _note_sel.size())
            return;
         NoteZone zone = NZ_BODY;
         noteZoneAt(float(p.x), float(p.y), &zone);
         if (ctrlDown())
            _note_sel[size_t(i)] = uint8_t(_note_sel[size_t(i)] ? 0 : 1);
         else if (!_note_sel[size_t(i)]) {
            std::fill(_note_sel.begin(), _note_sel.end(), uint8_t(0));
            _note_sel[size_t(i)] = 1;
         }
         if (!rollEditing()) {
            invalidate();
            if (shownClip())
               setStatus(L"these are the notes of one arrange item, shown read-only for now: press "
                         L"\"edit\" (or double-click the item) to change them");
            else
               setStatus(L"the library is read-only - double-click an item in the ARRANGE area "
                         L"to edit that item's own notes (in memory, never the file)");
            return;
         }
         // which of the four gestures this press starts, and the step back it can be undone
         // with: the body moves the note, the right end lengthens it, the left end takes its
         // start along while the end stays where it is, the band along its top edge takes its
         // force up or down
         const bool vel_band  = (zone == NZ_VEL_UP);
         const bool len_right = (zone == NZ_LEN);
         const bool len_left  = (zone == NZ_LEN_L);
         pushArrangeHistory(vel_band ? L"the velocity of a note"
                                     : ((len_right || len_left) ? L"the length of a note"
                                                                : L"a moved note"));
         _drag = vel_band ? DRAG_NOTE_VEL
                          : (len_right ? DRAG_NOTE_SIZE : (len_left ? DRAG_NOTE_SIZE_L : DRAG_NOTE_MOVE));
         _drag_note      = i;
         _drag_note_edge = (len_right || len_left);
         _speak_key      = -1; // the drag gets to sound where the note lands
         _drag_note_beat = rollBeatAt(float(p.x));
         _drag_note_key  = keyAtPoint(float(p.y));
         _drag_note_y    = double(p.y);
         _drag_note_vel  = (_roll_midi && size_t(i) < _roll_midi->notes.size()) ? _roll_midi->notes[i].vel : 0;
         _drag_last_vel  = 0;
         // The row the grab stands on, and the note it caught: with these two lines a
         // "the note jumped one row too far" report can be measured instead of argued.
         logRollRow(p, _drag_note_key);
         _plugin->log(CLAP_LOG_INFO, "gui: note %d of key %d grabbed for the drag (%s, velocity %d)", i,
                      int(hit->id),
                      vel_band ? "its velocity band"
                               : (len_right ? "its right end" : (len_left ? "its left end" : "its body")),
                      _drag_note_vel);
         _drag_base      = *_roll_midi; // the drag works on this snapshot
         _drag_base_sel  = _note_sel;
         invalidate();
         return;
      }

      case EL_TREE_TOGGLE:
         toggleTreeNode(hit->index);
         return;

      case EL_TREE_ROW: {
         bool         is_midi = false;
         std::wstring path, label;
         {
            std::lock_guard<std::mutex> lk(_plugin->treeMutex());
            const TreeSnapshot         &tree = _plugin->tree();
            if (size_t(hit->index) < tree.nodes.size()) {
               is_midi = tree.nodes[size_t(hit->index)].isMidi();
               path    = tree.nodes[size_t(hit->index)].path;
               label   = tree.nodes[size_t(hit->index)].name;
            }
         }
         selectTreeRow(hit->index, true);
         // Only a pattern can be played, placed or dragged. A library entry (a `header`, a
         // readme) answers with what it is, and a folder opens or closes.
         if (double_click && is_midi) {
            // A double click hears the pattern (0.16.3). Placing is what "+ place", the drag
            // into the ARRANGE view and a double click inside the VIEWER are for.
            clearDragState(); // a double click plays, it never drags
            actPlayLibraryPattern();
            return;
         }
         if (is_midi && !double_click)
            armDrag(p, path, label); // may become a drag into the arrange area or to the DAW
         return;
      }

      case EL_ARR_DELETE:
         actDeleteClip(hit->id);
         return;

      case EL_VIEW_RULER: {
         // the bar strip above the roll: the press puts the cursor there and hears the
         // pattern from that place (0.16.3)
         actViewerRulerPress(float(p.x));
         return;
      }

      case EL_VIEW_BODY: {
         if (double_click) {
            // inside the roll a double click adds a note at that spot; anywhere
            // else in this pane it places the pattern, as it always did
            if (rollEditing() && _roll.ok && _roll.body.contains(float(p.x), float(p.y))) {
               addNoteAt(rollBeatAt(float(p.x)), keyAtPoint(float(p.y)));
               return;
            }
            actAddViewerClip();
            return;
         }
         // A press inside the roll body drags a rubber band when the notes may be
         // changed; while they are read-only the roll itself can still be carried
         // into the arrange area as a file.
         if (rollEditing() && _roll.ok && _roll.body.contains(float(p.x), float(p.y))) {
            _drag        = DRAG_NOTE_BAND;
            _band_active = true;
            _band_from   = p;
            _band_to     = p;
            _band_add    = ctrlDown() || shiftDown();
            invalidate();
            return;
         }
         if (rollEditing()) {
            // The rest of the pane is a grab area only for a read-only roll: placing another
            // copy of the file while its notes are being edited would answer a press nobody
            // meant as a command.
            setStatus(L"the notes live in the roll - press \"done\" to leave the editor");
            return;
         }
         if (!rollPath().empty())
            armDrag(p, rollPath(), std::wstring());
         return;
      }

      case EL_VIEW_HSCROLL:
         _drag          = DRAG_VIEW_HBAR;
         _drag_bar_max  = hit->value;
         _drag_bar_last = _view_hscroll;
         _drag_bar_press = _view_hscroll;
         _drag_bar_grab = (double(p.x) - double(_pressed.r.x)) / std::max(1.0, double(_pressed.r.w))
                          - (hit->value > 0.0 ? _view_hscroll / hit->value : 0.0);
         return;

      case EL_VIEW_SCROLL:
         _drag          = DRAG_VIEW_BAR;
         _drag_bar_max  = hit->value;
         _drag_bar_last = _view_scroll;
         _drag_bar_press = _view_scroll;
         _drag_bar_grab = (double(p.y) - double(_pressed.r.y)) / std::max(1.0, double(_pressed.r.h))
                          - (hit->value > 0.0 ? _view_scroll / hit->value : 0.0);
         return;

      case EL_WIN_GRIP:
         _drag           = DRAG_WIN_SIZE;
         _orig_w         = _phys_w;
         _orig_h         = _phys_h;
         _drag_orig_beat = double(p.x); // the grip drag anchors here
         _drag_orig_size = double(p.y);
         return;

      case EL_TREE_SCROLL:
         _drag          = DRAG_TREE_BAR;
         _drag_bar_max  = hit->value;
         _drag_bar_last = _tree_scroll;
         _drag_bar_press = _tree_scroll;
         _drag_bar_grab = (double(p.y) - double(_pressed.r.y)) / std::max(1.0, double(_pressed.r.h))
                          - (hit->value > 0.0 ? _tree_scroll / hit->value : 0.0);
         return;

      case EL_MAP_SCROLL:
         // the note map column - rules and presets together - carried by its own bar
         _drag          = DRAG_MAP_BAR;
         _drag_bar_max  = hit->value;
         _drag_bar_last = _map_scroll;
         _drag_bar_press = _map_scroll;
         _drag_bar_grab = (double(p.y) - double(_pressed.r.y)) / std::max(1.0, double(_pressed.r.h))
                          - (hit->value > 0.0 ? _map_scroll / hit->value : 0.0);
         return;

      case EL_ARR_SCROLL:
         _drag          = DRAG_ARR_BAR;
         _drag_bar_max  = hit->value;
         _drag_bar_last = _arrange_scroll;
         _drag_bar_press = _arrange_scroll;
         _drag_bar_grab = (double(p.y) - double(_pressed.r.y)) / std::max(1.0, double(_pressed.r.h))
                          - (hit->value > 0.0 ? _arrange_scroll / hit->value : 0.0);
         return;

      // The horizontal bar of the ARRANGE view (0.16.0): the two gestures every other bar of
      // this window answers with - hold the thumb and carry it, or press the track and bring
      // that part of the material to the pointer. `Shift` walks a quarter as far.
      case EL_ARR_HSCROLL: {
         Arrangement &arr_view = _plugin->arrangement();
         _drag          = DRAG_ARR_HBAR;
         _drag_bar_max  = hit->value;
         _drag_bar_last = arr_view.view_beat;
         _drag_bar_press = arr_view.view_beat;
         _drag_bar_grab = (double(p.x) - double(_pressed.r.x)) / std::max(1.0, double(_pressed.r.w))
                          - (hit->value > 0.0 ? arr_view.view_beat / hit->value : 0.0);
         return;
      }

      case EL_ARR_CLIP: {
         Arrangement &arr = _plugin->arrangement();
         Clip        *c   = arr.find(hit->id);
         if (!c)
            return;
         const bool was_selected = c->selected;
         if (ctrlDown())
            c->selected = !c->selected;
         else if (!c->selected) {
            arr.clearSelection();
            c->selected = true;
         }
         if (double_click) {
            // Double-clicking an arrange item opens **its own** notes in the VIEWER
            // for editing: the item is given a private copy (in memory) the first
            // time, so the library file and the other items of it stay untouched.
            actViewerEdit(true, c->id);
            clearDragState(); // a double click edits, it never drags
            return;
         }

         // Grabbing a clip that is part of a bigger selection moves that whole
         // selection: a marquee is only worth having if what it caught can be
         // moved, duplicated or deleted as a block.
         _drag_group = false;
         _drag_ids.clear();
         _drag_starts.clear();
         if (was_selected && !ctrlDown() && arr.selectedCount() > 1) {
            _drag_group = true;
            _drag_ids   = arr.selectedIds();
            for (uint64_t id : _drag_ids) {
               const Clip *gc = arr.find(id);
               _drag_starts.push_back(gc ? gc->start_beat : 0.0);
            }
         }
         _drag           = DRAG_MOVE_CLIP;
         pushArrangeHistory(L"a moved clip");
         _drag_orig_start = c->start_beat;
         _drag_orig_len   = c->length_beats;
         _drag_orig_beat  = arrangeBeatAt(float(p.x));
         return;
      }

      case EL_ARR_EDGE: {
         Arrangement &arr = _plugin->arrangement();
         Clip        *c   = arr.find(hit->id);
         if (!c)
            return;
         const double src_len = [this, &c]() {
            const std::shared_ptr<const MidiData> m = _plugin->midiForClip(*c); // what this clip plays
            return (m && m->musicalLengthBeats() > 0.0) ? m->musicalLengthBeats() : 4.0;
         }();
         _drag            = DRAG_SIZE_CLIP;
         pushArrangeHistory(L"the length of a clip");
         _drag_orig_start = c->start_beat;
         _drag_orig_len   = c->length_beats > 0.0 ? c->length_beats : src_len;
         _drag_orig_beat  = arrangeBeatAt(float(p.x));
         return;
      }

      // The left edge handle: pulling it left grows the clip to the left, its
      // right end staying where it is. The source slides with it, and once the
      // clip is longer than its source the content loops under the clip.
      case EL_ARR_EDGE_L: {
         Arrangement &arr = _plugin->arrangement();
         Clip        *c   = arr.find(hit->id);
         if (!c)
            return;
         const std::shared_ptr<const MidiData> m = _plugin->midiForClip(*c); // what this clip plays
         const double                          src_len =
             (m && m->musicalLengthBeats() > 0.0) ? m->musicalLengthBeats() : 4.0;
         if (!ctrlDown() && !c->selected) {
            arr.clearSelection();
            c->selected = true;
         }
         _drag            = DRAG_SIZE_CLIP_L;
         pushArrangeHistory(L"a clip stretched to the left");
         _drag_orig_start = c->start_beat;
         _drag_orig_len   = c->playLen(src_len);
         _drag_orig_beat  = arrangeBeatAt(float(p.x));
         _drag_orig_size  = src_len;
         setStatus(L"clip made longer to the left: the content loops under it");
         return;
      }

      case EL_ARR_RULER:
         _insert_beat = std::max(0.0, _plugin->arrangement().snapValue(arrangeBeatAt(float(p.x))));
         invalidate();
         return;

      case EL_ARR_BODY: {
         _insert_beat = std::max(0.0, _plugin->arrangement().snapValue(arrangeBeatAt(float(p.x))));
         if (double_click) {
            actAddViewerClip();
            return;
         }
         // A press on the empty arrange background arms the rubber band: drag it
         // across the clips to select them by rectangle. Letting go without moving
         // stays the plain click it always was (clears the selection, sets the
         // insert marker).
         _marquee_active = true;
         _marquee_from   = p;
         _marquee_to     = p;
         _marquee_add    = shiftDown() || ctrlDown(); // keep what is already selected
         _drag           = DRAG_MARQUEE;
         invalidate();
         return;
      }

      case EL_SPLIT_X:
         _drag          = DRAG_SPLIT_X;
         _drag_orig_size = _tree_width;
         _drag_orig_beat = double(p.x);
         return;

      case EL_SPLIT_Y:
         _drag          = DRAG_SPLIT_Y;
         _drag_orig_size = _arrange_height;
         _drag_orig_beat = double(p.y);
         return;

      default:
         return;
   }
}

void Gui::onMouseMove(POINT p) {
   if (!_plugin)
      return;
   _last_mouse = p;

   // A press that has travelled six physical pixels is a drag, whatever it drags - and that
   // is what tells the pair of presses in onMouseUp apart from a double click (0.16.4).
   if (_down_tick != 0 && !_down_moved) {
      const double s  = _scale > 0.0 ? _scale : 1.0;
      const double dx = (double(p.x) - double(_down_pt.x)) * s;
      const double dy = (double(p.y) - double(_down_pt.y)) * s;
      if (dx * dx + dy * dy > 36.0)
         _down_moved = true;
   }

   // An armed library / roll drag: while the pointer stays inside this window we
   // carry the pattern ourselves (no OLE, so no host can swallow it). Only when
   // it leaves the window we hand the file to the shell as an OLE drag.
   if (_drag == DRAG_FILE_IN) {
      _drag_pt = p;
      if (!_drag_moved && passedDragThreshold(p))
         _drag_moved = true;

      if (_drag_moved && !_drag_manual && !insideWindow(p)) {
         beginOleDrag(); // modal: returns once the drag has been dropped or cancelled
         return;
      }

      if (_drag_moved) {
         _drop_file = _drag_src_path;
         _drop_pt   = p;
         _drop_hot  = acceptDropAt(p);
      }
      invalidate();
      return;
   }

   // The merged file the DRAG icon holds: OLE takes over as soon as the shell's drag
   // threshold is passed - also while the pointer is still inside this window. Waiting
   // for the pointer to leave was not safe: a host that takes the mouse capture away
   // stops sending this window the moves, and the drag then never starts at all. With
   // OLE in charge from the threshold on, the pointer can travel the whole way to a
   // track lane of the DAW and the drop is seen there.
   if (_drag == DRAG_FILE_OUT) {
      _drag_pt = p;
      if (!_drag_moved && passedDragThreshold(p))
         _drag_moved = true;
      if (_drag_moved && !_drag_manual)
         beginOleDragOut(); // modal: returns once the drag ended
      else
         invalidate();      // the ghost keeps following the pointer (OLE or by hand)
      return;
   }

   _drag_pt = p;

   const Elem *hit  = hitTest(int(p.x), int(p.y));
   const Elem  next = hit ? *hit : Elem{};
   if (next.kind != _hover.kind || next.index != _hover.index || next.id != _hover.id) {
      _hover = next;
      invalidate();
   }

   const double track = std::max(1.0, double(_pressed.r.h));
   const double along = (double(p.y) - double(_pressed.r.y)) / track;

   switch (_drag) {
      case DRAG_MARQUEE: {
         _marquee_to = p;
         invalidate();
         return;
      }
      case DRAG_MOVE_CLIP: {
         Arrangement &arr = _plugin->arrangement();
         Clip        *c   = arr.find(_pressed.id);
         if (!c)
            return;

         if (_drag_group && _drag_ids.size() == _drag_starts.size()) {
            // the whole selection moves by the same amount, snapped on the grabbed
            // clip so the clips keep their relative places (gaps included)
            const size_t primary = [&]() {
               for (size_t i = 0; i < _drag_ids.size(); ++i)
                  if (_drag_ids[i] == _pressed.id)
                     return i;
               return size_t(0);
            }();
            double delta = arrangeBeatAt(float(p.x)) - _drag_orig_beat;
            if (!shiftDown()) {
               const double snapped = arr.snapValue(_drag_starts[primary] + delta);
               delta = snapped - _drag_starts[primary];
            }
            // The places the press found are what the delta is measured from, so the group
            // stands where the hand holds it: every move of the pointer asks for the same
            // gesture again instead of laying its travel on top of the one before (0.16.5 -
            // a group dragged right used to run away from the pointer and could not come back).
            arr.moveIdsTo(_drag_ids, _drag_starts, delta);
            _insert_beat = c->start_beat;
            invalidate();
            return;
         }

         double start = _drag_orig_start + (arrangeBeatAt(float(p.x)) - _drag_orig_beat);
         start        = shiftDown() ? start : arr.snapValue(start);
         c->start_beat = std::max(0.0, start);
         _insert_beat  = c->start_beat;
         invalidate();
         return;
      }
      case DRAG_SIZE_CLIP: {
         Arrangement &arr = _plugin->arrangement();
         Clip        *c   = arr.find(_pressed.id);
         if (!c)
            return;
         double len = arrangeBeatAt(float(p.x)) - c->start_beat;
         len        = shiftDown() ? len : arr.snapValue(len);
         c->length_beats = std::max(0.25, len);
         invalidate();
         return;
      }
      case DRAG_SIZE_CLIP_L: {
         // the right end stays where it is, the left end follows the pointer; the
         // source slides with it and loops under the clip when it runs out
         Arrangement &arr = _plugin->arrangement();
         Clip        *c   = arr.find(_pressed.id);
         if (!c)
            return;
         double start = _drag_orig_start + (arrangeBeatAt(float(p.x)) - _drag_orig_beat);
         start        = shiftDown() ? start : arr.snapValue(start);
         arr.stretchLeft(c->id, start, _drag_orig_size, _plugin->expandRepeats());
         _insert_beat = c->start_beat;
         invalidate();
         return;
      }

      // ---- the key names of the VIEWER roll -------------------------------
      case DRAG_KEYROW:
         // held on a key name and carried along the gutter: every row the pointer
         // passes is heard, so a whole kit can be walked through in one go
         scrubKeyRow(p);
         return;

      // ---- notes inside the VIEWER roll -----------------------------------
      case DRAG_NOTE_MOVE:
         moveNotesBy(rollBeatAt(float(p.x)) - _drag_note_beat, keyAtPoint(float(p.y)) - _drag_note_key);
         invalidate();
         return;
      case DRAG_NOTE_SIZE:
         lengthenNotesBy(rollBeatAt(float(p.x)) - _drag_note_beat);
         invalidate();
         return;
      case DRAG_NOTE_SIZE_L:
         // the left handle of the note: its end keeps its place, its start rides with the
         // pointer - the same sideways grip the right end gives, from the other side
         trimNotesFromLeftBy(rollBeatAt(float(p.x)) - _drag_note_beat);
         invalidate();
         return;
      case DRAG_NOTE_VEL: {
         // the band drag: up = this hit was struck harder, down = softer. One pixel of the
         // drag is one velocity step (kNoteVelPerPx); `Shift` takes it a quarter as fast,
         // which is how a ghost note lands on exactly the number one wanted.
         const double per  = shiftDown() ? (kNoteVelPerPx * 0.25) : kNoteVelPerPx;
         const int    dvel = int(std::lround((double(_drag_note_y) - double(p.y)) * per));
         setNotesVelocityBy(dvel);
         invalidate();
         return;
      }
      case DRAG_NOTE_BAND: {
         _band_to = p;
         selectNotesInRect(float(_band_from.x), float(_band_from.y), float(p.x), float(p.y), _band_add);
         invalidate();
         return;
      }
      case DRAG_VIEW_HBAR: {
         const double htrack = std::max(1.0, double(_pressed.r.w));
         const double halong = (double(p.x) - double(_pressed.r.x)) / htrack;
         _view_hscroll       = barTarget(std::max(0.0, std::min(1.0, halong - _drag_bar_grab)) * _drag_bar_max,
                                         _drag_bar_max);
         invalidate();
         return;
      }
      case DRAG_ARR_HBAR: {
         // The ARRANGE view rides along its bar (0.16.0); `Shift` travels a quarter as far, so
         // a bar line can be put under the pointer instead of jumped past.
         Arrangement &arr = _plugin->arrangement();
         const double htrack = std::max(1.0, double(_pressed.r.w));
         const double halong = (double(p.x) - double(_pressed.r.x)) / htrack;
         arr.view_beat       = barTarget(std::max(0.0, std::min(1.0, halong - _drag_bar_grab)) * _drag_bar_max,
                                         _drag_bar_max);
         _plugin->markDirty();
         invalidate();
         return;
      }
      case DRAG_SPLIT_X: {
         // the tree pane is on the left: a pointer moving right widens it. `Shift` moves the
         // edge a quarter as far, which is how a width is landed on (0.16.0)
         const double max_w = std::max(double(kMinTreeW), double(_w) - double(kMinViewW) - double(kGAP));
         const double want  = _drag_orig_size + (double(p.x) - _drag_orig_beat) * fineDrag(shiftDown());
         _tree_width        = float(std::max(double(kMinTreeW), std::min(max_w, want)));
         invalidate();
         return;
      }
      case DRAG_SPLIT_Y: {
         // the arrange pane hangs on the bottom edge, so moving the handle *up*
         // (a smaller y) has to make it taller: the delta is inverted here
         const double max_h = std::max(double(kMinArrH), double(_h) - double(kToolbarH) - double(kGAP) - double(kMinBodyH));
         const double want  = _drag_orig_size + (_drag_orig_beat - double(p.y)) * fineDrag(shiftDown());
         _arrange_height    = float(std::max(double(kMinArrH), std::min(max_h, want)));
         invalidate();
         return;
      }
      case DRAG_WIN_SIZE: {
         const double s  = _scale > 0.0 ? _scale : 1.0;
         const double f  = fineDrag(shiftDown()); // `Shift` = a quarter of the change
         const double dw = (double(p.x) - _drag_orig_beat) * s * f;
         const double dh = (double(p.y) - _drag_orig_size) * s * f;
         requestWindowSize(_orig_w + dw, _orig_h + dh);
         return;
      }
      case DRAG_TREE_BAR: {
         _tree_scroll = barTarget(std::max(0.0, std::min(1.0, along - _drag_bar_grab)) * _drag_bar_max,
                                  _drag_bar_max);
         _plugin->stateRef().tree_scroll = _tree_scroll;
         invalidate();
         return;
      }
      case DRAG_MAP_BAR:
         // the note map column follows its bar: rules first, presets underneath
         _map_scroll = barTarget(std::max(0.0, std::min(1.0, along - _drag_bar_grab)) * _drag_bar_max,
                                 _drag_bar_max);
         invalidate();
         return;
      case DRAG_VIEW_BAR: {
         _view_scroll = barTarget(std::max(0.0, std::min(1.0, along - _drag_bar_grab)) * _drag_bar_max,
                                  _drag_bar_max);
         _plugin->stateRef().viewer_scroll = _view_scroll;
         invalidate();
         return;
      }
      case DRAG_ARR_BAR:
         _arrange_scroll = barTarget(std::max(0.0, std::min(1.0, along - _drag_bar_grab)) * _drag_bar_max,
                                     _drag_bar_max);
         invalidate();
         return;
      case DRAG_TEMPO: {
         // scrubbing the tempo read-out: 0.4 BPM per logical pixel, live feedback. `Shift`
         // takes a quarter of that and lands on tenths, which is how 0.5 BPM steps of the
         // buttons are walked past by hand (0.16.0: it used to be the other way round)
         const double moved_by = std::fabs(double(p.x) - _drag_orig_size);
         if (moved_by > 3.0)
            _tempo_scrubbed = true;
         const double want  = _drag_orig_beat + (double(p.x) - _drag_orig_size) * 0.4 * fineDrag(shiftDown());
         const double step  = shiftDown() ? 0.1 : 0.5;
         double       value = std::round(want / step) * step;
         value              = std::max(20.0, std::min(300.0, value));
         _plugin->setParamFromGui(PARAM_PREVIEW_BPM, value);
         invalidate();
         return;
      }
      case DRAG_GAIN: {
         // A knob is turned by an up / down drag: 160 logical points cover the knob's own
         // range, so the middle values are reachable without spilling over the ends. The
         // ends snap, which is how a knob gets set to exactly nothing or exactly full.
         // `Shift` turns it a quarter as far - the fine adjustment of every knob here.
         const int    which  = _pressed.index; // -1 = the toolbar's output gain
         const double lo     = which >= 0 ? kSynKnobLo[which] : kSynKnobLo[0];
         const double hi     = which >= 0 ? kSynKnobHi[which] : kSynKnobHi[0];
         const double per_px = ((hi - lo) / 160.0) * fineDrag(shiftDown());
         double       value  = _drag_gain_value + (double(_drag_gain_y) - double(p.y)) * per_px;
         if (value < lo + (hi - lo) * 0.02 || value > hi - (hi - lo) * 0.02)
            value = value < (lo + hi) * 0.5 ? lo : hi;
         if (which >= 0)
            actSynthKnob(which, value);
         else
            actSynthGain(value);
         return;
      }
      case DRAG_VELOCITY: {
         // `Global vel`: the strength of everything this plug-in sends. x100 % - the notes as the
         // files hold them - is the detent, and the dial reaches x0 % at one end and x400 % at the
         // other, exactly as the VIEWER's `Clip vel` dial under the roll does (actMidiVel answers
         // in 1 % steps). `Shift` turns it a quarter as far, so one pixel of the drag is under one
         // percent and a value like x137 % can be landed on.
         const double per_px = ((kOutVelHi - kOutVelLo) / kKnobDragPx) * fineDrag(shiftDown());
         double       value  = _drag_vel_value + (double(_drag_vel_y) - double(p.y)) * per_px;
         if (value > kOutVelDefault - 0.03 && value < kOutVelDefault + 0.03)
            value = kOutVelDefault;
         actMidiVel(value);
         return;
      }
      case DRAG_ITEM_VEL: {
         // The knob of the one arrange item the VIEWER shows (0.16.3). Same gesture as the
         // window's own knob: 160 logical points for the whole dial, 1 % steps, the middle
         // (x100%) detented so an untouched item is easy to land on, and `Shift` turning a
         // quarter as far.
         const double value_now = _drag_item_value;
         if (!_drag_item_id)
            return;
         const double per_px = ((kItemVelHi - kItemVelLo) / kKnobDragPx) * fineDrag(shiftDown());
         double       value  = value_now + (double(_drag_item_y) - double(p.y)) * per_px;
         if (value > 0.97 && value < 1.03)
            value = 1.0;
         actItemVel(value);
         return;
      }
      case DRAG_SYN_BAR: {
         // the thumb of the mapped key list's scroll bar, carried along the track
         const Rect   pn    = synthPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area  = synthListArea(pn);
         const Rect   track = synthBarTrackRect(pn);
         const int    rows  = int(synthMappedKeys(_plugin->synthPatch()).size());
         const double shown = double(area.h - 18.0f) / double(kSynRowH);
         const double room  = std::max(0.0, double(rows) * double(kSynRowH) - double(area.h - 18.0f));
         const Rect   thumb = synthBarThumbRect(track, _syn_scroll, room, double(rows), shown);
         const double space = double(track.h) - double(thumb.h);
         if (space <= 0.0 || room <= 0.0)
            return;
         const double pos = double(p.y) - _syn_bar_grab - double(track.y);
         _syn_scroll      = barTarget(pos * room / space, room);
         invalidate();
         return;
      }
      case DRAG_SYN_PRESET_BAR: {
         // the saved kits list carried by its bar
         const Rect   pn   = synthPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area = synthPresetArea(pn);
         const Rect   bar  = synthPresetBarTrackRect(pn);
         const double rows = double(_syn_presets.size());
         const double shown = double(area.h) / double(kSynPresetRowH);
         const double room  = std::max(0.0, rows * double(kSynPresetRowH) - double(area.h));
         const Rect   thumb = synthBarThumbRect(bar, _syn_preset_scroll, room, rows, shown);
         const double space = double(bar.h) - double(thumb.h);
         if (space <= 0.0 || room <= 0.0)
            return;
         const double pos = double(p.y) - _syn_preset_bar_grab - double(bar.y);
         _syn_preset_scroll = barTarget(pos * room / space, room);
         invalidate();
         return;
      }
      case DRAG_COL_PRESET_BAR: {
         // ... and the saved colour schemes list
         const Rect   pn   = colourPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area = colourPresetArea(pn);
         const Rect   bar  = colourPresetBarTrackRect(pn);
         const double rows = double(_col_presets.size());
         const double shown = double(area.h) / double(kColPresetRowH);
         const double room  = std::max(0.0, rows * double(kColPresetRowH) - double(area.h));
         const Rect   thumb = synthBarThumbRect(bar, _col_preset_scroll, room, rows, shown);
         const double space = double(bar.h) - double(thumb.h);
         if (space <= 0.0 || room <= 0.0)
            return;
         const double pos = double(p.y) - _col_preset_bar_grab - double(bar.y);
         _col_preset_scroll = barTarget(pos * room / space, room);
         invalidate();
         return;
      }
      case DRAG_USER_BAR: {
         // the list of one's own MIDI folders, carried by its bar (0.15.3)
         const Rect   pn     = settingsPanelRect(Rect{0.0f, 0.0f, _w, _h});
         const Rect   area   = settingsUserListRect(pn);
         const Rect   bar    = settingsUserBarTrackRect(pn);
         const double listed = double(_plugin->userFolders().size());
         const double shown  = double(area.h) / double(kUserRowH);
         const double room   = std::max(0.0, listed * double(kUserRowH) - double(area.h));
         const Rect   thumb  = synthBarThumbRect(bar, _user_scroll, room, listed, shown);
         const double space  = double(bar.h) - double(thumb.h);
         if (space <= 0.0 || room <= 0.0)
            return;
         const double pos = double(p.y) - _user_bar_grab - double(bar.y);
         _user_scroll     = barTarget(pos * room / space, room);
         invalidate();
         return;
      }
      case DRAG_SYN_SHAPE: {
         // a shape parameter grabbed at its number: 160 logical points cover its range,
         // and the ends snap so a value can be put at exactly nothing or exactly full.
         // A press that never moved stays a click: nothing is written.
         if (_syn_scrub_param < 0)
            return;
         const double dy = double(_syn_scrub_y) - double(p.y);
         if (!_syn_scrub_moved && std::fabs(dy) < 3.0)
            return;
         _syn_scrub_moved = true;
         double step = 0.0, lo = 0.0, hi = 0.0;
         synthShapeStep(_syn_scrub_param, step, lo, hi);
         double value = _syn_scrub_value + dy * ((hi - lo) / 160.0) * fineDrag(shiftDown());
         if (value < lo + (hi - lo) * 0.02 || value > hi - (hi - lo) * 0.02)
            value = value < (lo + hi) * 0.5 ? lo : hi;
         if (_syn_scrub_param == 1)
            value = std::floor(value + 0.5); // the source has four choices, no in-between
         actSynthShapeSet(_syn_scrub_param, value);
         return;
      }
      case DRAG_SYN_LEVEL: {
         // one key's level, grabbed at its number: 0.00 .. 1.00 over 100 points
         if (_syn_scrub_row < 0)
            return;
         const double dy = double(_syn_scrub_y) - double(p.y);
         if (!_syn_scrub_moved && std::fabs(dy) < 3.0)
            return;
         _syn_scrub_moved = true;
         double value = _syn_scrub_value + (dy / 100.0) * fineDrag(shiftDown());
         if (value < 0.02 || value > 0.98)
            value = value < 0.5 ? 0.0 : 1.0;
         actSynthLevelSet(_syn_scrub_row, value);
         return;
      }
      case DRAG_ARR_LOOP_BAND:
      case DRAG_ARR_LOOP_EDGE:
         // The band follows the pointer; nothing is written to the plug-in yet, so the
         // range can be read against the clips before it is committed.
         applyLoopDrag(arrangeBeatAt(float(p.x)));
         invalidate();
         return;
      default:
         return;
   }
}

void Gui::onMouseUp(POINT p) {
   if (!_plugin)
      return;

   // A press let go without moving, on a control that answers a second press at the same place
   // with something of its own: that is the double click this host never said (0.16.4). The
   // pair is spent by answering it once.
   if (_dbl_pending && !_down_moved && samePlace(p, _down_pt, _scale)) {
      _dbl_pending    = false;
      _dbl_tick       = 0;
      _down_moved     = true;
      _drag           = DRAG_NONE; // the second press armed nothing that a tap means
      _marquee_active = false;
      _band_active    = false;
      _plugin->log(CLAP_LOG_DEBUG, "gui: two presses of the same place answer as a double click");
      onMouseDown(p, true);
      return;
   }
   _dbl_pending = false;

   switch (_drag) {
      case DRAG_MARQUEE: {
         const double w = std::fabs(double(_marquee_to.x) - double(_marquee_from.x));
         const double h = std::fabs(double(_marquee_to.y) - double(_marquee_from.y));
         _marquee_active = false;
         if (w < 5.0 && h < 5.0) {
            // a click on the empty arrange background, not a band: clear the
            // selection (shift / ctrl keeps it) like this click always did
            if (!_marquee_add) {
               Arrangement &arr = _plugin->arrangement();
               if (arr.selectedCount() > 0) {
                  arr.clearSelection();
                  _plugin->arrangementChanged();
               }
            }
            _drag = DRAG_NONE;
            invalidate();
            return;
         }
         marqueeSelect(_marquee_add);
         break;
      }
      case DRAG_MOVE_CLIP:
      case DRAG_SIZE_CLIP:
      case DRAG_SIZE_CLIP_L: {
         Clip *c = _plugin->arrangement().find(_pressed.id);
         if (c) {
            _plugin->log(CLAP_LOG_INFO, "clip %llu moved to beat %.3f, length %.3f",
                         static_cast<unsigned long long>(c->id), c->start_beat, c->length_beats);
            if (_drag == DRAG_SIZE_CLIP_L)
               setStatus(L"clip made longer to the left - the source loops under it now");
            else if (_drag_group && _drag_ids.size() > 1)
               setStatus(std::to_wstring(int(_drag_ids.size())) + L" clips moved, first at beat "
                         + beatToString(_plugin->arrangement().find(_drag_ids[0])
                                            ? _plugin->arrangement().find(_drag_ids[0])->start_beat
                                            : c->start_beat));
            else
               setStatus(L"clip at beat " + beatToString(c->start_beat) + L", length "
                         + beatToString(c->length_beats));
         }
         _plugin->arrangementChanged();
         _drag_ids.clear();
         _drag_starts.clear();
         _drag_group = false;
         break;
      }
      case DRAG_SPLIT_X:
         _plugin->stateRef().tree_width = _tree_width;
         _plugin->markDirty();
         setStatus(L"library width " + std::to_wstring(int(_tree_width)) + L" px");
         break;
      case DRAG_SPLIT_Y:
         _plugin->stateRef().arrange_height = _arrange_height;
         _plugin->markDirty();
         setStatus(L"arrange height " + std::to_wstring(int(_arrange_height)) + L" px");
         break;
      case DRAG_TREE_BAR:
      case DRAG_VIEW_BAR:
      case DRAG_ARR_BAR:
      case DRAG_ARR_HBAR: // the ARRANGE view's bar: its position is part of the project
      case DRAG_VIEW_HBAR:
         _plugin->markDirty();
         break;
      case DRAG_NOTE_MOVE:
      case DRAG_NOTE_SIZE:
      case DRAG_NOTE_SIZE_L: {
         // Every step of the drag already went through the plug-in (the preview
         // follows live), so here the drag only ends and is reported.
         setStatus(std::to_wstring(selectedNoteCount()) + L" note(s) edited"
                   + (_drag == DRAG_NOTE_MOVE
                          ? L" (moved)"
                          : (_drag == DRAG_NOTE_SIZE ? L" (length, from the right end)"
                                                     : L" (length, from the left end)")));
         // A length drag is judged by its two ends: which one moved and which one stayed is the
         // whole question the gesture asks, so the span of the selection is written down before
         // and after it. The span is taken over the selection as a whole - a note whose start
         // moves can land elsewhere in the file's note order, and one note's number could then
         // be read as another note's.
         if (_drag != DRAG_NOTE_MOVE) {
            const double div = _roll.div > 0.0 ? _roll.div : 9600.0;
            double       lo0 = 1e18, hi0 = -1e18, lo1 = 1e18, hi1 = -1e18;
            for (size_t i = 0; i < _drag_base.notes.size() && i < _drag_base_sel.size(); ++i)
               if (_drag_base_sel[i]) {
                  const Note &o = _drag_base.notes[i];
                  lo0 = std::min(lo0, o.tick / div);
                  hi0 = std::max(hi0, (o.tick + std::max(0.0, o.dur)) / div);
               }
            if (_roll_midi)
               for (size_t i = 0; i < _roll_midi->notes.size() && i < _note_sel.size(); ++i)
                  if (_note_sel[i]) {
                     const Note &nw = _roll_midi->notes[i];
                     lo1 = std::min(lo1, nw.tick / div);
                     hi1 = std::max(hi1, (nw.tick + std::max(0.0, nw.dur)) / div);
                  }
            if (hi0 > lo0 && hi1 > lo1)
               _plugin->log(CLAP_LOG_INFO,
                            "gui: the length drag %s took the selection %.3f .. %.3f beats to %.3f .. %.3f "
                            "beats",
                            _drag == DRAG_NOTE_SIZE ? "from the right end" : "from the left end", lo0, hi0, lo1, hi1);
         }
         _drag_note = -1;
         _drag_base.notes.clear();
         _drag_base_sel.clear();
         _plugin->log(CLAP_LOG_INFO, "gui: %d notes edited in %s", selectedNoteCount(),
                      utf8FromWide(rollPath()).c_str());
         break;
      }
      case DRAG_NOTE_VEL: {
         // The force is written already; what the gesture was is worth one line, because the
         // number a note ended at is the answer the drag was asking for.
         const int now = (_roll_midi && _drag_note >= 0 && size_t(_drag_note) < _roll_midi->notes.size())
                             ? _roll_midi->notes[size_t(_drag_note)].vel
                             : _drag_note_vel;
         wchar_t buf[192];
         ezSwprintf(buf, 192, L"%d note(s) set from velocity %d to %d (drag the top edge of a note)",
                       selectedNoteCount(), _drag_note_vel, now);
         setStatus(buf);
         _plugin->log(CLAP_LOG_INFO, "gui: %d notes set to velocity %d by the band drag", selectedNoteCount(), now);
         _drag_note = -1;
         _drag_base.notes.clear();
         _drag_base_sel.clear();
         break;
      }
      case DRAG_NOTE_BAND: {
         const double w = std::fabs(double(_band_to.x) - double(_band_from.x));
         const double h = std::fabs(double(_band_to.y) - double(_band_from.y));
         _band_active   = false;
         if (w < 4.0 && h < 4.0 && !_band_add)
            clearNoteSelection(); // a click on empty ground: nothing is selected
         else
            setStatus(std::to_wstring(selectedNoteCount()) + L" notes selected by the rectangle");
         invalidate();
         break;
      }
      case DRAG_TEMPO: {
         if (!_tempo_scrubbed) {
            // no sideways movement: that was a click, and a click on the tempo
            // read-out opens it for direct text entry
            beginTempoEdit();
            break;
         }
         // the scrub ended: keep the tempo in the settings ini as well
         _plugin->persistSettings();
         wchar_t buf[64];
         ezSwprintf(buf, 64, L"preview tempo scrubbed to %.1f bpm", _plugin->previewTempo());
         setStatus(buf);
         _plugin->log(CLAP_LOG_INFO, "gui: preview tempo scrubbed to %.1f bpm", _plugin->previewTempo());
         break;
      }
      case DRAG_WIN_SIZE:
         syncClientSize(); // the host may have adjusted what we asked for
         _plugin->log(CLAP_LOG_INFO, "gui: the window is %.0fx%.0f px now", _phys_w, _phys_h);
         break;
      case DRAG_GAIN:
      case DRAG_VELOCITY: {
         // Every step of the turn went through the plug-in already (the preview follows
         // live), so letting go only reports where the knob came to rest - and keeps the
         // window's own knob in the settings ini, which is where it lives.
         const bool gain = _drag == DRAG_GAIN;
         _drag_gain = false;
         _drag_vel  = false;
         if (!gain)
            _plugin->persistSettings();
         _plugin->log(CLAP_LOG_INFO, "gui: %s set to %.3f by a drag",
                      gain ? "the built-in sound source" : "the Global vel ratio of every outgoing note",
                      gain ? _plugin->synthGain() : midiVelRatio());
         break;
      }
      case DRAG_ITEM_VEL: {
         // The item's own ratio went through the plug-in with every step of the turn, and the
         // project state with it (markDirty there), so letting go only says what it came to.
         const uint64_t id = _drag_item_id;
         _drag_item    = false;
         _drag_item_id = 0;
         const double value = id ? _plugin->clipVelScale(id) : 1.0;
         setStatus(L"this item plays at x" + std::to_wstring(int(value * 100.0 + 0.5))
                   + L"% of the strength the file writes");
         _plugin->log(CLAP_LOG_INFO, "gui: arrange item %llu velocity set to %.3f by a drag",
                      static_cast<unsigned long long>(id), value);
         break;
      }
      case DRAG_SYN_BAR: {
         // The thumb came to rest: the row it brought on screen is what the list shows.
         const int rows = int(synthMappedKeys(_plugin->synthPatch()).size());
         setStatus(L"the synth key list stands at row " + std::to_wstring(int(_syn_scroll / double(kSynRowH)) + 1)
                   + L" of " + std::to_wstring(rows));
         _plugin->log(CLAP_LOG_INFO, "gui: the synth key list stands at row %d of %d",
                      int(_syn_scroll / double(kSynRowH)) + 1, rows);
         break;
      }
      case DRAG_SYN_SHAPE: {
         // The parameter was written while the pointer moved; the key is played once now,
         // so a scrub ends with what it sounds like instead of a burst of notes. A press
         // that never moved stays the click it was before the number could be dragged:
         // on "source" that click cycles the sound's source.
         const int param = _syn_scrub_param;
         _syn_scrub_param = -1;
         if (!_syn_scrub_moved && param == 1) {
            actSynthShape(1, 1);
            break;
         }
         const SynthPatch     kit  = _plugin->synthPatch();
         const std::vector<int> keys = synthMappedKeys(kit);
         const int            key  = (_syn_sel >= 0 && size_t(_syn_sel) < keys.size())
                                        ? keys[size_t(_syn_sel)] : -1;
         if (key >= 0) {
            if (_syn_scrub_moved)
               soundKey(key);
            _plugin->log(CLAP_LOG_INFO, "gui: the shape of %s was %s: %s",
                         synthSoundLabel(kit.soundOf(key)),
                         _syn_scrub_moved ? "dragged to" : "left alone",
                         utf8FromWide(kit.describeShape(int(kit.soundOf(key)))).c_str());
         }
         break;
      }
      case DRAG_SYN_LEVEL: {
         // The level was written while the pointer moved. Without movement the press was
         // a click on that row, which is how a key is picked for shaping.
         const int row = _syn_scrub_row;
         _syn_scrub_row = -1;
         if (row >= 0) {
            if (_syn_scrub_moved) {
               const SynthPatch       kit  = _plugin->synthPatch();
               const std::vector<int> keys = synthMappedKeys(kit);
               if (size_t(row) < keys.size()) {
                  soundKey(keys[size_t(row)]);
                  setStatus(L"the level of " + kit.describeKey(keys[size_t(row)]));
               }
            } else
               actSynthRow(row);
         }
         break;
      }
      case DRAG_ARR_LOOP_BAND:
      case DRAG_ARR_LOOP_EDGE: {
         // The drag ends: this is the moment the range is written, so the preview plan is
         // rebuilt exactly once and loops inside the band that is now on screen. The last
         // position of the pointer is taken from the release itself - a host may have
         // swallowed one of the move messages, and the range must still follow the mouse.
         applyLoopDrag(arrangeBeatAt(float(p.x)));
         const double a = _drag_loop_a;
         const double b = _drag_loop_b;
         const int    grabbed    = _drag_loop; // 1 the band, 2 its left end, 3 its right end
         const bool   too_narrow = _loop_too_narrow;
         _drag_loop       = 0;
         _drag_loop_a     = 0.0;
         _drag_loop_b     = 0.0;
         _loop_too_narrow = false;
         if (_loop_dirty) {
            _loop_dirty = false;
            _plugin->log(CLAP_LOG_INFO, "gui: the loop band drag: pressed at beat %.2f, let go at beat %.2f, end %d",
                         _drag_loop_beat, arrangeBeatAt(float(p.x)), grabbed);
            if (too_narrow) {
               // Thinner than one step of this pane's grid: the drag means "leave it out", so
               // the range goes and the loop setting with it (0.16.0). This is how a range is
               // taken away now that the header has no "x loop" button.
               actLoopClear();
               wchar_t nb[192];
               ezSwprintf(nb, 192,
                             L"the range came under one step of the grid (%.2f beats) - the loop is off. "
                             L"\"loop\" takes a range of the selection again",
                             snapStep());
               setStatus(nb);
               break;
            }
            _plugin->setLoopRange(a, b);
         }
         wchar_t buf[192];
         ezSwprintf(buf, 192, L"loop range beats %.2f .. %.2f (%.2f beats) - %s", _plugin->loopStart(),
                       _plugin->loopEnd(), _plugin->loopEnd() - _plugin->loopStart(),
                       _plugin->loopActive() ? L"switched ON, playback wraps inside it"
                                             : L"switched off - press \"loop\" to hear it");
         setStatus(buf);
         break;
      }
      case DRAG_FILE_IN: {
         // The pointer never passed the drag threshold: it was a plain click and
         // the row was selected by the press itself. Otherwise the pattern lands
         // where it was dropped (arrange = place, tree / viewer = open) - or, when
         // the file is carried by hand and the pointer came up over a window that is
         // not ours, that window's drop target is asked for the drop.
         POINT scr{};
         const bool handed_off =
            _drag_manual && _drag_moved && GetCursorPos(&scr) && !pointInWindow(_hwnd, scr);
         if (handed_off) {
            handOffFile(_drag_src_path, p, scr);
            clearDragState();
         } else if (_drag_moved)
            endInternalDrag(p);
         else
            clearDragState();
         break;
      }
      case DRAG_FILE_OUT:
         // Carried by hand because this host cannot run OLE's drag loop: the window
         // the pointer came up over gets the file through its own drop target.
         if (_drag_manual)
            finishHandDragOut(p);
         // The DRAG icon was clicked without being dragged. The file is already
         // written, so say what to do with it instead of starting a modal drag
         // that would end under our own toolbar (that is what used to be reported
         // as "the host or the desktop refused the drag").
         else if (_drag_moved)
            clearDragState(); // the OLE drag already ran, nothing left to do
         else {
            const std::wstring file = _drag_arm_file;
            std::wstring       cerr;
            if (!file.empty() && copyFileToClipboard(_hwnd, file, &cerr)) {
               // the file went to the clipboard: the paste may come later, so it stays
               _drag_arm_on_clip = true;
               clearDragState();
               setStatus(L"the merged file is on the clipboard (Ctrl+V in the DAW). To drag it: "
                         L"press and hold DRAG, move onto a DAW track, let go", true);
            } else {
               // nothing took the file: it was written for nothing, and it goes away here
               clearDragState();
               setStatus(L"press and hold DRAG, move onto a DAW track, then let go");
            }
         }
         break;
      default:
         break;
   }
   _drag    = DRAG_NONE;
   _pressed = Elem{};
   invalidate();
}

void Gui::onWheel(POINT p, short delta, UINT key_state) {
   if (!_plugin)
      return;

   // The question about a preset owns the window: nothing behind it scrolls while an answer
   // is owed (0.16.1).
   if (_ask_open)
      return;

   // A pop-up owns the wheel while it is open: its own lists scroll, and the panes it
   // covers must not answer underneath it. Where the pointer stands decides **which** list:
   // the saved presets scroll under the pointer, the rest of the panel scrolls the table
   // above it (0.15.2 - both lists can be longer than the panel, and only one wheel exists).
   if (_col_open) {
      const Rect panel = colourPanelRect(Rect{0.0f, 0.0f, _w, _h});
      if (!panel.contains(float(p.x), float(p.y)))
         return;
      const Rect list = colourPresetArea(panel);
      if (!list.contains(float(p.x), float(p.y)))
         return; // the colour rows themselves are all on screen: nothing to scroll
      const double notches = double(-delta) / double(WHEEL_DELTA);
      _col_preset_scroll   = std::max(0.0, std::min(_col_preset_max_scroll,
                                                  _col_preset_scroll + notches * 2.0 * double(kColPresetRowH)));
      invalidate();
      return;
   }
   if (_syn_open) {
      const Rect panel = synthPanelRect(Rect{0.0f, 0.0f, _w, _h});
      if (!panel.contains(float(p.x), float(p.y)))
         return;
      const double notches = double(-delta) / double(WHEEL_DELTA);
      const Rect   presets = synthPresetArea(panel);
      if (presets.contains(float(p.x), float(p.y))) {
         _syn_preset_scroll = std::max(0.0, std::min(_syn_preset_max_scroll,
                                                    _syn_preset_scroll + notches * 2.0 * double(kSynPresetRowH)));
      } else {
         _syn_scroll =
            std::max(0.0, std::min(_syn_max_scroll, _syn_scroll + notches * 2.0 * double(kSynRowH)));
      }
      invalidate();
      return;
   }
   if (_settings_open) {
      // The settings pop-up owns the wheel while it is open, and the one list it carries -
      // the folders of one's own - is what it moves (0.15.3). The rows of the pop-up itself all
      // fit, so there is nothing else there to scroll.
      const Rect panel = settingsPanelRect(Rect{0.0f, 0.0f, _w, _h});
      if (!panel.contains(float(p.x), float(p.y)))
         return;
      const Rect list = settingsUserListRect(panel);
      if (!list.contains(float(p.x), float(p.y)))
         return;
      const double notches = double(-delta) / double(WHEEL_DELTA);
      _user_scroll         = std::max(0.0, std::min(_user_max_scroll,
                                          _user_scroll + notches * 2.0 * double(kUserRowH)));
      invalidate();
      return;
   }

   // The modifiers come from the message: GetKeyState() only tracks the physical
   // keys, and a host (or a test) may set the flags in wParam instead.
   const bool   ctrl       = (key_state & MK_CONTROL) != 0 || ctrlDown();
   const bool   shift      = (key_state & MK_SHIFT) != 0 || shiftDown();
   const bool   horizontal = shift;
   const double notches    = double(-delta) / double(WHEEL_DELTA);
   Arrangement &arr        = _plugin->arrangement();
   // The zooms anchor on the pointer, and a wheel message carries the position it was
   // made at: that is where the user is looking, whether or not a move came first.
   _last_mouse = p;

   // Over the tempo group of the toolbar the wheel steps the preview tempo
   // (1 BPM per notch, 10 with Shift). The rest of the toolbar takes no wheel action.
   if (_rc_toolbar.contains(float(p.x), float(p.y))) {
      const Elem *hit      = hitTest(int(p.x), int(p.y));
      const bool    tempo_hit = hit && (hit->kind == EL_TEMPO_VALUE || hit->kind == EL_BTN_TEMPO_DOWN
                                        || hit->kind == EL_BTN_TEMPO_UP || hit->kind == EL_BTN_TEMPO_AUTO);
      if (tempo_hit) {
         actTempoStep(notches * (shift ? 10.0 : 1.0));
         return;
      }
      return;
   }

   if (float(p.y) >= _rc_arrange.y && _rc_arrange.h > 0.0f) {
      if (ctrl) {
         actZoom(std::pow(kBeatZoomNotch, notches)); // the beat axis, around the pointer
         return;
      }
      if (shift && _arrange_max_scroll > 0.5) { // shift + wheel scrolls the lanes
         _arrange_scroll = std::max(0.0, std::min(_arrange_max_scroll, _arrange_scroll + notches * 24.0));
         invalidate();
         return;
      }
      const double per = horizontal ? 1.0 : (arr.px_per_beat >= 7.0 ? 1.0 : barBeats());
      arr.view_beat    = std::max(0.0, arr.view_beat + notches * 2.0 * per);
      _plugin->markDirty();
      invalidate();
      return;
   }

   if (_rc_view.contains(float(p.x), float(p.y))) {
      // the roll's vertical axis: Alt + wheel, and Ctrl+Shift as it has always been.
      // A DAW may swallow one of the two, which is why the VIEWER header carries
      // "row zoom" buttons for the very same thing.
      const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
      if ((ctrl && shift) || alt) {
         // The key rows: one notch of the wheel is one whole pixel of row height
         // (kRollKeyStep), so a height only ever lands on a readable number of pixels.
         // Alt+Shift takes four of those, and the "↕-" / "↕+" buttons multiply instead -
         // see the row zoom actions, which need the few presses to reach either end.
         const double rows_step = (alt && shift) ? double(kRollKeyStepFast) : double(kRollKeyStep);
         rollZoom(notches * rows_step);
         return;
      }
      if (ctrl) {
         // Ctrl + wheel zooms the beat axis around the pointer, which is what
         // makes a single hit grabbable in a long pattern.
         rollZoomX(std::pow(kBeatZoomNotch, notches));
         return;
      }
      if (shift && _view_max_hscroll > 0.01) {
         // Shift + wheel moves sideways while the roll is zoomed in on the beats
         const double per = std::max(0.25, double(_roll.body.w) / std::max(1.0, double(_roll.ppb)) * 0.1);
         _view_hscroll    = std::max(0.0, std::min(_view_max_hscroll, _view_hscroll + notches * per));
         invalidate();
         return;
      }
      // the piano roll pans on its own axis: three key rows per notch
      const double step = 3.0 * std::max(6.0, _view_key_px > 0.0 ? _view_key_px : 8.0);
      _view_scroll      = std::max(0.0, std::min(_view_max_scroll, _view_scroll + notches * step));
      _plugin->stateRef().viewer_scroll = _view_scroll;
      _plugin->markDirty();
      invalidate();
      return;
   }

   if (_map_tab) { // the note map table scrolls on its own
      _map_scroll = std::max(0.0, std::min(_map_max_scroll, _map_scroll + notches * 2.0 * double(kMapRowH)));
      invalidate();
      return;
   }
   actScrollTree(notches * 3.0 * double(kRowH));
}

// ------------------------------------------------------------------ keyboard
void Gui::onChar(WCHAR ch) {
   if (!_plugin)
      return;

   // While the question about a preset stands, no shortcut is answered and nothing is typed
   // into a box underneath it: the panel is the only thing on screen (0.16.1).
   if (_ask_open)
      return;

   // A box that is being typed into owns the keyboard - the library filter included. The
   // filter keeps its focus after the cross took the word away, so clicking a path box in
   // the settings pop-up and typing used to send the path into the filter instead.
   // Direct tempo entry: while the read-out is open, the typed characters build
   // the number instead of triggering a shortcut.
   if (_tempo_edit) {
      if (ch >= 32 && ch < 0xE000)
         editTempoChar(ch);
      return;
   }

   // The same for the note map: a key of a rule, the preset name, and the folder
   // paths of the settings pop-up each take whatever is typed.
   if (_map_edit_row >= 0) {
      if (ch >= 32 && ch < 0xE000)
         editMapKeyChar(ch);
      return;
   }
   if (_map_name_edit) {
      if (ch >= 32 && ch < 0xE000)
         editMapNameChar(ch);
      return;
   }
   if (_user_name_edit >= 0) {
      if (ch >= 32 && ch < 0xE000)
         editUserChar(ch);
      return;
   }
   if (_set_field >= 0) {
      if (ch >= 32 && ch < 0xE000)
         editSettingsChar(ch);
      return;
   }
   // The two name boxes of the pop-ups: the scheme name and the kit name take whatever
   // is typed, and Enter saves under it (Esc leaves the name alone).
   if (_col_name_edit) {
      if (ch >= 32 && ch < 0xE000)
         editThemeNameChar(ch);
      return;
   }
   if (_syn_name_edit) {
      if (ch >= 32 && ch < 0xE000)
         editSynthNameChar(ch);
      return;
   }

   if (_filter_active) {
      if (ch >= 32 && ch < 0xE000) {
         _filter.push_back(ch);
         _rows_dirty = true;
         invalidate();
      }
      return;
   }

   switch (std::towlower(ch)) {
      case L'a':
         actAddViewerClip();
         break;
      case L'g':
         startDragOut();
         break;
      case L'c':
         actCopyMerged(); // the merged file to the clipboard: Ctrl+V in the DAW
         break;
      case L'h':
         actHostToggle(); // the arrangement follows the DAW transport or not
         break;
      case L'y':
         actMapTab(!_map_tab); // the note map table in the left pane
         break;
      case L'm':
         actMuteSelected();
         break;
      case L'n':
         actNormalize();
         break;
      case L'r':
         _plugin->rescanRoot();
         _rows_dirty = true;
         setStatus(L"rescanning the library");
         break;
      case L'b':
         browseForFolder();
         break;
      case L'p':
         actSettings(!_settings_open); // the folders: library, export, presets
         break;
      case L'k':
         actSynth(!_syn_open); // the built-in sound source: its keys and its shape
         break;
      case L'f':
         _filter_active = true;
         if (_hwnd)
            SetFocus(_hwnd);
         invalidate();
         break;
      case L's':
         actStop();
         break;
      case L'x':
         // In the viewer, while the notes are editable, `x` removes the selected
         // notes; anywhere else it removes the selected clips.
         if (_focus_pane == 1 && rollEditing() && selectedNoteCount() > 0)
            actNoteDelete();
         else
            actDeleteSelected();
         break;
      case L't':
         actViewerEdit(!rollEditing()); // the roll edits the notes or not
         break;
      case L'u':
         actNoteAdd(); // a note at the pointer of the roll
         break;
      case L'j':
         actCutAtCursor(); // split the one selected clip at the cursor
         break;
      case L'o':
         actAudioOutToggle(); // the built-in synth on / off
         break;
      case L',':
         actTempoStep(-1.0); // the preview tempo down ...
         break;
      case L'.':
         actTempoStep(1.0); // ... and up, one BPM per press
         break;
      case L'<':
         actTempoStep(-10.0); // Shift + ',' = ten BPM
         break;
      case L'>':
         actTempoStep(10.0); // Shift + '.' = ten BPM
         break;
      case L'0':
         actTempoAuto(); // follow the source file / the host transport again
         break;
      default:
         break;
   }
}

void Gui::onKey(WPARAM key) {
   if (!_plugin)
      return;

   // The question about a preset owns the keyboard while it stands: `Enter` is OK, `Esc` is
   // Cancel, and every other key is swallowed rather than taken as an answer (0.16.1).
   if (_ask_open) {
      if (key == VK_RETURN)
         answerPresetDelete(true);
      else if (key == VK_ESCAPE)
         answerPresetDelete(false);
      return;
   }

   // A menu that stands on the screen is what the keyboard works on: Esc takes it away,
   // and nothing else is answered while it is up (the arrows belong to the library again
   // once the menu is gone).
   if (_menu_open) {
      if (key == VK_ESCAPE)
         closeContextMenu(L"the menu was closed by Esc");
      else if (key == VK_RETURN)
         actContextMenu(0); // the first command of whichever menu stands up
      else
         closeContextMenu(nullptr); // any other key: the menu steps aside first
      return;
   }

   Arrangement &arr = _plugin->arrangement();
   const double  bar = barBeats();

   // While the roll edits notes and the viewer was the last pane used, the keys
   // belong to the notes: arrows move them, Del removes them, Ctrl+A lights them.
   const bool notes_here = rollEditing() && _focus_pane == 1 && selectedNoteCount() > 0;

   // The tempo field is open: the keys edit the number, they do not arrange.
   if (_tempo_edit) {
      switch (UINT(key)) {
         case VK_RETURN:
            commitTempoEdit();
            return;
         case VK_ESCAPE:
            cancelTempoEdit();
            return;
         case VK_BACK:
            if (!_tempo_text.empty()) {
               _tempo_text.pop_back();
               invalidate();
            }
            return;
         case VK_TAB:
            commitTempoEdit();
            return;
         default:
            return; // swallow the rest while typing a tempo
      }
   }

   // The same for the note map keys, the preset names and the folder paths: Enter takes
   // what was typed, Esc leaves it as it was, Backspace erases one character.
   if (_map_edit_row >= 0 || _map_name_edit || _set_field >= 0 || _user_name_edit >= 0 || _col_name_edit
       || _syn_name_edit) {
      std::wstring *field = nullptr;
      if (_set_field >= 0)
         field = &_set_text;
      else if (_user_name_edit >= 0)
         field = &_user_name_text;
      else if (_map_name_edit)
         field = &_map_name_text;
      else if (_col_name_edit)
         field = &_col_name_text;
      else if (_syn_name_edit)
         field = &_syn_name_text;
      else
         field = &_map_edit_text;

      const auto commit = [this](bool cancel) {
         if (_set_field >= 0)
            commitSettingsField(cancel);
         else if (_user_name_edit >= 0)
            commitUserNameEdit(cancel);
         else if (_map_name_edit)
            commitMapNameEdit(cancel);
         else if (_col_name_edit)
            commitThemeNameEdit(cancel);
         else if (_syn_name_edit)
            commitSynthNameEdit(cancel);
         else
            commitMapKeyEdit(cancel);
      };

      switch (UINT(key)) {
         case VK_RETURN:
         case VK_TAB:
            commit(false);
            return;
         case VK_ESCAPE:
            commit(true);
            return;
         case VK_BACK:
            if (!field->empty()) {
               field->pop_back();
               invalidate();
            }
            return;
         case VK_SPACE:
            if (_set_field >= 0)
               editSettingsChar(L' ');
            else if (_user_name_edit >= 0)
               editUserChar(L' ');
            else if (_map_name_edit)
               editMapNameChar(L' ');
            else if (_col_name_edit)
               editThemeNameChar(L' ');
            else if (_syn_name_edit)
               editSynthNameChar(L' ');
            return;
         default:
            return; // swallow the rest while a text field is open
      }
   }

   if (key == 'A' && ctrlDown()) {
      if (rollEditing() && _focus_pane == 1)
         selectAllNotes(); // Ctrl+A lights every note of the shown file
      else
         actSelectAll();
      return;
   }

   // Undo / redo of the arrange and note edits. The two letters a DAW uses for them, and
   // `Ctrl`+`Shift`+`Z` reads as "redo" there too. A host that keeps the keyboard focus
   // never delivers these - which is why the same two commands sit in the toolbar.
   if (key == 'Z' && ctrlDown()) {
      if (shiftDown())
         actRedo();
      else
         actUndo();
      return;
   }
   if (key == 'Y' && ctrlDown()) {
      actRedo();
      return;
   }

   switch (UINT(key)) {
      case VK_ESCAPE:
         // one Esc per layer: the colour editor, the synth pop-up, the settings pop-up,
         // then the filter line
         if (_col_open) {
            actThemeEdit(false);
            return;
         }
         if (_syn_open) {
            actSynth(false);
            return;
         }
         if (_settings_open) {
            actSettings(false);
            return;
         }
         if (!_filter.empty()) {
            _filter.clear();
            _rows_dirty = true;
            invalidate();
         } else {
            _filter_active = false;
            actStop();
         }
         return;

      case VK_RETURN:
         if (_filter_active) {
            selectFirstFileRow();
            _filter_active = false; // Enter commits: the shortcuts work again
         } else {
            actAddViewerClip();
         }
         return;

      case VK_BACK:
         if (_filter_active) {
            if (!_filter.empty()) {
               _filter.pop_back();
               _rows_dirty = true;
               invalidate();
            }
            return;
         }
         actDeleteSelected();
         return;

      case VK_DELETE:
         if (notes_here) {
            actNoteDelete();
            return;
         }
         actDeleteSelected();
         return;

      case VK_SPACE:
         if (_filter_active) {
            _filter.push_back(L' ');
            _rows_dirty = true;
            invalidate();
         } else {
            actPlayStop();
         }
         return;

      case VK_ADD:
      case VK_OEM_PLUS:
         actZoom(kBeatZoomNotch); // half of the old step: one press is one bar at a time
         return;

      case VK_SUBTRACT:
      case VK_OEM_MINUS:
         actZoom(1.0 / kBeatZoomNotch);
         return;

      case VK_LEFT:
         if (notes_here) {
            // one grid step back; with no grid, the division the roll is zoomed at
            const double st = rollGridStep() > 0.0 ? rollGridStep() : nudgeStep(_roll);
            moveNotesBy(-st, 0);
            return;
         }
         arr.view_beat = std::max(0.0, arr.view_beat - (arr.px_per_beat >= 7.0 ? 1.0 : bar));
         _plugin->markDirty();
         invalidate();
         return;

      case VK_RIGHT:
         if (notes_here) {
            const double st = rollGridStep() > 0.0 ? rollGridStep() : nudgeStep(_roll);
            moveNotesBy(st, 0);
            return;
         }
         arr.view_beat += (arr.px_per_beat >= 7.0 ? 1.0 : bar);
         _plugin->markDirty();
         invalidate();
         return;

      case VK_HOME:
         arr.view_beat = 0.0;
         _plugin->markDirty();
         invalidate();
         return;

      case VK_END:
         arr.view_beat = std::max(0.0, arr.endBeat() - double(_rc_arrange.w) / std::max(1.0, arr.px_per_beat));
         _plugin->markDirty();
         invalidate();
         return;

      case VK_PRIOR:
      case VK_NEXT: {
         const double rows_top   = double(treeRowsTop(_rc_tree));
         const double visible    = std::max(0.0, double(_rc_tree.bottom()) - rows_top);
         const double page       = std::max(double(kRowH), visible - double(kRowH));
         actScrollTree(key == VK_NEXT ? page : -page);
         return;
      }

      case VK_UP:
      case VK_DOWN: {
         const int  dir         = (key == VK_DOWN) ? 1 : -1;
         if (notes_here) {
            // the rows run from the highest key at the top, so up = one semitone
            // higher; Ctrl + arrow gives an octave
            moveNotesBy(0.0, (key == VK_UP ? 1 : -1) * (ctrlDown() ? 12 : 1));
            return;
         }
         const std::wstring sel = _plugin->state().selected_path;
         int        target      = -1;
         int        target_row  = -1;
         {
            std::lock_guard<std::mutex> lk(_plugin->treeMutex());
            const TreeSnapshot         &tree = _plugin->tree();
            int current = -1;
            for (size_t i = 0; i < _rows.size(); ++i) {
               const int node = _rows[i];
               if (size_t(node) < tree.nodes.size() && tree.nodes[size_t(node)].isMidi()
                   && tree.nodes[size_t(node)].path == sel) {
                  current = int(i);
                  break;
               }
            }
            for (int probe = current + dir; probe >= 0 && size_t(probe) < _rows.size(); probe += dir) {
               const int node = _rows[size_t(probe)];
               // the arrow keys walk the patterns: a library entry (a `header`, a
               // readme) is shown in the tree but cannot be played, so it is stepped over
               if (size_t(node) < tree.nodes.size() && tree.nodes[size_t(node)].isMidi()) {
                  target     = node;
                  target_row = probe;
                  break;
               }
            }
         }
         if (target >= 0) {
            const double rows_top = double(treeRowsTop(_rc_tree));
            const double visible  = std::max(0.0, double(_rc_tree.bottom()) - rows_top);
            const double top      = double(target_row) * double(kRowH);
            if (top < _tree_scroll)
               _tree_scroll = top;
            else if (top + double(kRowH) > _tree_scroll + visible)
               _tree_scroll = top + double(kRowH) - visible;
            selectTreeRow(target, true);
         }
         return;
      }

      default:
         return;
   }
}

} // namespace tmv
