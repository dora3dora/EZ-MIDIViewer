// Folder tree model of the MIDI library + Toontrack style name parsing.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tmv {

// ---- name parsing --------------------------------------------------------
struct TrayInfo {
   std::wstring label;      // human readable part, underscores replaced
   int          number   = -1;
   std::wstring track_id;   // "S411" when present
   double       bpm_hint = 0.0;
   int          num      = 0; // time signature hint from the name (0 = none)
   int          denom    = 0;
   bool         has_bpm  = false;
   // the tempo is a real hint when the name spells it out ("..._68_BPM"). The bare
   // leading number only means a tempo on a **section** ("068-S410@..."), while on a
   // group ("205@STRAIGHT_4#4") it is just the order the tray lists things in.
   bool         bpm_from_word = false;
};

TrayInfo   parseTrayName(const std::wstring &component);
std::wstring displayName(const std::wstring &component);      // folder component
std::wstring displayFileName(const std::wstring &file_name);  // "068-S411@BRIDGE.mid" -> "BRIDGE"
bool         isLibraryMarker(const std::wstring &file_name);  // header / midiDB / ...
bool         isHeaderFile(const std::wstring &file_name);     // exactly "header", any case
bool         isMidiFile(const std::wstring &file_name);
bool         naturalLess(const std::wstring &a, const std::wstring &b);

// ---- the naming rule ------------------------------------------------------
// A Toontrack folder **and its .mid files** are named "<sort key>@<description>":
// "068-S410@_CLASSIC_BALLAD_68_BPM" stands at "068-S410" in the listing and reads as
// "CLASSIC BALLAD 68 BPM" on screen. The LIBRARY pane shows nothing but the description and
// orders the rows by their key (plain dictionary order, ascending), so the position the
// library gives a name is the position it has in the tree. A name without "@" does not
// follow the rule: its whole name is the description, and it sorts by that.
struct FolderName {
   std::wstring key;      // the part before the first '@', empty when there is none
   std::wstring label;    // what the LIBRARY pane shows (readable, separators folded)
   std::wstring suffix;   // the description as it is written, before it is made readable
   bool         keyed = false;
   // "<key>@-" / "<key>@_": the rule was followed and the description says nothing at all.
   // Such a row is shown empty - the dash is how a library writes "no description here",
   // and inventing a label out of the sort key would put words on the row nobody chose.
   bool         blank = false;
};

FolderName   splitFolderName(const std::wstring &component);
std::wstring folderSortKey(const std::wstring &component);
std::wstring fileBaseName(const std::wstring &file_name); // "01@BRIDGE.mid" -> "01@BRIDGE"
// the order of two names: the sort key first (dictionary order, case insensitive), the
// readable description after that, the raw name last. Two names without a key at all keep
// the order their descriptions read in ("Variation 2" before "Variation 10").
bool folderLess(const std::wstring &a, const std::wstring &b);
// the same on two file names: the extension never joins the comparison
bool fileLess(const std::wstring &a, const std::wstring &b);

// ---- the two captions the LIBRARY pane writes for itself -------------------
// The top row is the MIDI library the settings point at. Its own folder name on disk means
// nothing to the person looking at the tree - several libraries may be swapped through this
// setting over the years - so the row always reads "Main Library". The same goes for a
// folder of one's own: it opens as "USER MIDI <place in the list>" unless a name was given
// for it (0.15.3, and several of them can be listed at once).
inline constexpr const wchar_t *kMainLibraryName = L"Main Library";
inline constexpr const wchar_t *kUserMidiStem    = L"USER MIDI";

// One "User MIDI Folder" of the settings: a place on disk whose patterns join the LIBRARY
// tree, and the row it opens as. `name` empty means the pane calls it "USER MIDI <n>" - the
// 1-based place it has in the list, so the branches can be told apart without a word typed.
struct UserFolder {
   std::wstring path; // the folder on disk
   std::wstring name; // the caption of its top row, empty = "USER MIDI <n>"
   bool operator==(const UserFolder &o) const { return path == o.path && name == o.name; }
   bool operator!=(const UserFolder &o) const { return !(*this == o); }
};

// the caption of that branch at `index` (0-based place in the list)
std::wstring userBranchName(const UserFolder &folder, size_t index);
// a list carrying the single path of a settings file that knows only one user folder
std::vector<UserFolder> userFoldersOf(const std::wstring &path);

// ---- tree ----------------------------------------------------------------
// What one row of the library tree is. Only .mid files become file rows - the library's
// own housekeeping files (`midiDB`, `kitpieces`, `Aversion`, readmes, images...) are not
// shown. A folder that holds nothing but a file called `header` is what the library calls
// a **section**: it announces a set of patterns without carrying one itself, so it is a
// leaf row of its own (nothing to expand) and it is highlighted in the view.
enum TEntryKind { T_FOLDER = 0, T_MIDI = 1, T_SECTION = 2 };

struct TNode {
   std::wstring       name;      // display name
   std::wstring       raw;       // raw component / file name
   std::wstring       sort_key;  // folders: the "<key>" of "<key>@<description>"
   std::wstring       path;      // full path
   int                kind    = T_FOLDER; // TEntryKind
   bool               is_file = false;    // a file row, false = folder / section
   int                parent    = -1;
   int                depth     = 0;
   bool               expanded  = false;
   bool               match     = true;
   // what the name of a folder carries: "068-S410@_CLASSIC_BALLAD_68_BPM" -> 68 / S410 / 4-4
   int                number     = -1;
   std::wstring       track_id;
   double             bpm        = 0.0; // only a tempo the **description** spells out ("68_BPM")
   int                num        = 0;   // time signature hint (0 = none)
   int                denom      = 0;
   int                midi_count    = 0; // .mid files at or below this row
   int                entry_count   = 0; // every file at or below (.mid, headers, the rest)
   int                section_count = 0; // section rows at or below (a section counts as one)
   std::vector<int>   children;

   // an expandable directory: a section is a directory too, but it is shown as a leaf
   bool isFolder() const { return kind == T_FOLDER; }
   bool isMidi() const { return kind == T_MIDI; }
   bool isSection() const { return kind == T_SECTION; }
   bool isDir() const { return kind != T_MIDI; }
   // What this row is called where words have to name it - a pop-up menu, a status line,
   // a log line. A description left empty on purpose ("<key>@-") shows an empty line in
   // the tree, but a menu cannot stand there silent: it names the row by the key that
   // stands in its name.
   std::wstring word() const {
      if (!name.empty())
         return name;
      const std::wstring key = sort_key.empty() ? raw : sort_key;
      return L"(no description: " + key + L")";
   }
   // a directory that leads to no .mid at all
   bool emptyOfMidi() const { return kind == T_FOLDER && midi_count == 0; }
};

struct TreeSnapshot {
   std::vector<TNode> nodes;
   std::vector<int>   roots;      // the top level rows: the library, then the "USER MIDI" branches
   bool               valid         = false;
   std::wstring       root;         // the library folder
   // the "User MIDI Folder"s of the settings, in the order the pane lists them (0.15.3: a
   // settings file may name several). `user_root` is kept as the first of them, because that
   // is what a single-folder caller asks for.
   std::vector<std::wstring> user_roots;
   std::wstring              user_root; // the first user folder, empty = none
   std::wstring              error;
   int                midi_count    = 0; // .mid files of every tree
   int                library_count = 0; // .mid files inside the library folder
   int                user_count    = 0; // .mid files inside the user folders
   int                section_count = 0; // section rows of every tree

   void clear();
};

// Deep first scan. Only .mid files become rows; a folder survives when it leads to a
// .mid or to a section. `users` (may be empty) are appended as the last top level rows,
// each one named by its own `name` or "USER MIDI <n>", under the very same naming rules.
bool scanTree(const std::wstring &root, TreeSnapshot &out, std::wstring &error);
bool scanTree(const std::wstring &root, const std::wstring &user_folder, TreeSnapshot &out, std::wstring &error);
bool scanTree(const std::wstring &root, const std::vector<UserFolder> &users, TreeSnapshot &out,
              std::wstring &error);

// Flattened visible rows honouring the expansion state and an optional filter.
std::vector<int> flattenTree(const TreeSnapshot &tree, const std::wstring &filter);
// The same with the favourite filter: with `fav_only` only the .mid rows whose path stands
// in `favourites` stay, together with the folders and sections that lead to one of them
// (everything that survives is opened, because a favourite is not looked for level by level).
// A typed word then has to be met somewhere on the way down to the pattern - its own name or
// one of the folders / sections it lives under - so "intro" finds the starred pattern of the
// INTRO section, whose file is called "Variation_01".
std::vector<int> flattenTree(const TreeSnapshot &tree, const std::wstring &filter, bool fav_only,
                             const std::vector<std::wstring> &favourites);

// Re-applies a previous expansion state (list of folder paths) to a fresh snapshot.
void applyExpanded(TreeSnapshot &tree, const std::vector<std::wstring> &expanded_paths);
void collectExpanded(const TreeSnapshot &tree, std::vector<std::wstring> &out);

// Asynchronous variant used by the GUI.
class TreeScanner {
public:
   ~TreeScanner();
   void start(const std::wstring &root, const std::vector<UserFolder> &users = std::vector<UserFolder>());
   // the single folder of a settings file that knows only one
   void start(const std::wstring &root, const std::wstring &user_folder);
   bool running() const;
   // Replaces `dst` with the newest finished scan; returns true when something was taken.
   bool poll(TreeSnapshot &dst);
   void wait();

private:
   static void run(TreeScanner *self, std::wstring root, std::vector<UserFolder> users);

   std::thread             _thread;
   mutable std::mutex      _mtx;
   TreeSnapshot            _pending;
   bool                    _running = false;
   int                     _seq     = 0;
   int                     _taken   = -1;
};

} // namespace tmv
