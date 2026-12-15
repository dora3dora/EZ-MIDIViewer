// Self contained checks for the MIDI / tree / state / synth layers.
//   tmselftest [path-to-mididata]
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <cstdio>
#include <string>
#include <vector>

#include "port/port.h"

#include "audio/synth.h"
#include "core/midi.h"
#include "core/model.h"
#include "core/naming.h"
#include "core/settings.h"
#include "core/sound.h"
#include "core/state.h"
#include "core/theme.h"
#include "core/tree.h"
#if defined(_WIN32)
#include "dnd/dnd.h"
#else
#include "dnd/dnd_cocoa.h"
#endif

using namespace tmv;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, ...)                                        \
   do {                                                         \
      if (cond) {                                               \
         ++g_pass;                                              \
      } else {                                                  \
         ++g_fail;                                              \
         std::printf("  FAIL %s:%d  ", __FILE__, __LINE__);     \
         std::printf(__VA_ARGS__);                              \
         std::printf("\n");                                     \
      }                                                         \
   } while (0)

static std::wstring g_root;

static std::wstring candidateRoot() {
   const std::vector<std::wstring> tries = {L".\\mididata", L"..\\mididata", L"mididata"};
   for (const auto &t : tries)
      if (GetFileAttributesW(t.c_str()) != INVALID_FILE_ATTRIBUTES)
         return t;

   wchar_t exe[MAX_PATH * 8] = {0};
   GetModuleFileNameW(nullptr, exe, MAX_PATH * 8);
   std::wstring dir = exe;
   const size_t sep = dir.find_last_of(L"\\/");
   if (sep != std::wstring::npos)
      dir = dir.substr(0, sep);
   for (int up = 0; up < 4; ++up) {
      std::wstring p = dir;
      for (int i = 0; i < up; ++i)
         p += L"\\..";
      p += L"\\mididata";
      if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES)
         return p;
   }
   return std::wstring();
}

// ---------------------------------------------------------------- name parsing
static void testNameParsing() {
   std::printf("[names]\n");

   TrayInfo a = parseTrayName(L"068-S411@INTRO");
   CHECK(a.number == 68, "068-S411@INTRO number=%d", a.number);
   CHECK(a.track_id == L"S411", "track id='%ls'", a.track_id.c_str());
   CHECK(a.label == L"INTRO", "label='%ls'", a.label.c_str());
   CHECK(a.has_bpm && a.bpm_hint == 68.0, "bpm=%g", a.bpm_hint);

   TrayInfo b = parseTrayName(L"170-S180@_DBL_KICK_METAL_170_BPM");
   CHECK(b.number == 170, "number=%d", b.number);
   CHECK(b.track_id == L"S180", "track id='%ls'", b.track_id.c_str());
   CHECK(b.label == L"DBL KICK METAL 170 BPM", "label='%ls'", b.label.c_str());
   CHECK(b.has_bpm && b.bpm_hint == 170.0, "bpm=%g", b.bpm_hint);

   TrayInfo c = parseTrayName(L"205@STRAIGHT_4#4");
   CHECK(c.number == 205, "number=%d", c.number);
   CHECK(c.label == L"STRAIGHT 4/4", "label='%ls'", c.label.c_str());
   CHECK(c.num == 4 && c.denom == 4, "tsig %d/%d", c.num, c.denom);

   TrayInfo d = parseTrayName(L"00005@MUSIC_CITY_USA");
   CHECK(d.number == 5, "number=%d", d.number);
   CHECK(d.label == L"MUSIC CITY USA", "label='%ls'", d.label.c_str());
   CHECK(!d.has_bpm, "should have no bpm hint");

   TrayInfo e = parseTrayName(L"406@STRAIGHT_6#8");
   CHECK(e.num == 6 && e.denom == 8, "tsig %d/%d", e.num, e.denom);
   CHECK(!e.bpm_from_word, "the 406 of a group folder is an order number, not a tempo");

   TrayInfo f = parseTrayName(L"068-S410@_CLASSIC_BALLAD_68_BPM");
   CHECK(f.bpm_from_word && f.bpm_hint == 68.0, "\"..._68_BPM\" names its tempo (%g)", f.bpm_hint);

   CHECK(displayFileName(L"Variation_01.mid") == L"Variation 01", "file display");
   CHECK(isMidiFile(L"a.MID"), "midi extension");
   CHECK(!isMidiFile(L"readme.txt"), "txt is not midi");
   CHECK(isLibraryMarker(L"header"), "marker 'header'");
   CHECK(isLibraryMarker(L"midiDB"), "marker 'midiDB'");
   CHECK(!isLibraryMarker(L"Variation_01.mid"), "midi file is not a marker");

   CHECK(naturalLess(L"Variation_2", L"Variation_10"), "natural order 2 < 10");
   CHECK(!naturalLess(L"Variation_10", L"Variation_2"), "natural order strict");
   CHECK(naturalLess(L"abc", L"abd"), "plain order");
}

// ---------------------------------------------------------------- tree
static void testTree() {
   std::printf("[tree]\n");
   TreeSnapshot tree;
   std::wstring err;
   const bool ok = scanTree(g_root, tree, err);
   CHECK(ok, "scan failed: %ls", err.c_str());
   CHECK(tree.valid, "tree not valid");
   CHECK(tree.midi_count >= 1500, "midi count = %d", tree.midi_count);
   std::printf("  scanned: %d midi files, %d tree nodes\n", tree.midi_count, (int)tree.nodes.size());

   const std::vector<int> all = flattenTree(tree, L"");
   // the scan keeps everything folded, only the root shows its children
   CHECK(all.size() >= 2, "flattened rows = %zu", all.size());
   CHECK(all.size() < size_t(tree.nodes.size()), "folded tree must not list every node (%zu rows)", all.size());

   TreeSnapshot full = tree;
   for (auto &n : full.nodes)
      n.expanded = true;
   const std::vector<int> rows = flattenTree(full, L"");

   // folders without any .mid inside are pruned while scanning, so compare with
   // the nodes that are actually reachable from the root
   int              reachable = 0;
   std::vector<int> stack     = {0};
   while (!stack.empty()) {
      const int i = stack.back();
      stack.pop_back();
      ++reachable;
      for (int c : full.nodes[size_t(i)].children)
         stack.push_back(c);
   }
   CHECK(rows.size() == size_t(reachable), "fully expanded rows = %zu of %zu reachable", rows.size(),
         size_t(reachable));
   CHECK(reachable >= tree.midi_count, "reachable nodes (%d) must cover every midi file (%d)", reachable,
         tree.midi_count);

   const std::vector<int> filtered = flattenTree(tree, L"bridge");
   int files = 0;
   int bad   = 0;
   for (int idx : filtered) {
      const TNode &n = tree.nodes[size_t(idx)];
      if (n.isMidi()) {
         ++files;
         // a file is shown when it, or one of its folders, matches the filter
         std::wstring path = n.path;
         for (auto &ch : path)
            ch = wchar_t(std::towlower(ch));
         if (path.find(L"bridge") == std::wstring::npos)
            ++bad;
      }
   }
   CHECK(files > 20, "filter 'bridge' files = %d", files);
   CHECK(bad == 0, "filter matched %d unexpected files", bad);
   std::printf("  filter 'bridge': %d files\n", files);

   // ---- what the tree is allowed to show ---------------------------------
   // A Toontrack library carries more than patterns: a `header` file in every section and
   // `midiDB` / `kitpieces` / `Aversion` in every bundle. The tree shows the patterns, the
   // folders that lead to them and the sections - nothing else. testLibraryRules() below
   // checks those rules one by one; here the counts of the real library have to agree.
   CHECK(tree.section_count > 0, "library sections in the tree = %d", tree.section_count);
   CHECK(tree.nodes[0].entry_count >= tree.midi_count + tree.section_count,
         "root entry count %d covers %d midi + %d header", tree.nodes[0].entry_count, tree.midi_count,
         tree.section_count);
   int midi_rows = 0, section_rows = 0;
   for (const auto &n : tree.nodes) {
      if (n.isMidi())
         ++midi_rows;
      if (n.isSection())
         ++section_rows;
   }
   CHECK(midi_rows == tree.midi_count, "midi rows = %d (the midi count)", midi_rows);
   CHECK(section_rows == tree.section_count, "section rows = %d (the section count)", section_rows);
   std::printf("  tree: %d .mid rows, %d section rows\n", midi_rows, section_rows);

   // what the name encodes stays on the row: "068-S410@_CLASSIC_BALLAD_68_BPM" keeps
   // its tray number, track id and tempo hint instead of losing them to the label
   bool saw_meta = false;
   for (const auto &n : tree.nodes)
      if (n.isDir() && n.number >= 0 && !n.track_id.empty() && n.bpm > 0.0)
         saw_meta = true;
   CHECK(saw_meta, "a row carries its number, track id and the tempo its description names");

   // and a folder of patterns keeps the time signature written into its description
   // ("205@STRAIGHT_4#4" is 4/4) - the sort key in front of the '@' says nothing of that
   bool saw_tsig = false;
   for (const auto &n : tree.nodes)
      if (n.isFolder() && n.num > 0 && n.denom > 0)
         saw_tsig = true;
   CHECK(saw_tsig, "a folder row carries the time signature of its description");

   // ... but a tempo is only claimed where the description really says one: the sort key
   // in front of the '@' ("205@STRAIGHT_4#4") only orders the listing.
   bool honest_tempo = true;
   for (const auto &n : tree.nodes) {
      if (!n.isDir() || n.bpm <= 0.0)
         continue;
      std::wstring up = n.name; // the description, as the pane shows it
      for (auto &c : up)
         c = wchar_t(std::towupper(c));
      if (up.find(L"BPM") == std::wstring::npos)
         honest_tempo = false;
   }
   CHECK(honest_tempo, "no row claims a tempo its own description does not name");

   // and a name that is only a number is shown as that number, not as "102@"
   bool clean_names = true;
   for (const auto &n : tree.nodes)
      if (n.isDir() && !n.name.empty() && (n.name.back() == L'@' || n.name.back() == L'_'))
         clean_names = false;
   CHECK(clean_names, "no folder row is left with a name that ends in a separator");

   // expansion is remembered across a rescan
   std::vector<std::wstring> expanded;
   collectExpanded(tree, expanded);
   CHECK(expanded.size() >= 1, "root should be expanded");
   TreeSnapshot again;
   scanTree(g_root, again, err);
   applyExpanded(again, expanded);
   bool kept = false;
   for (const auto &p : expanded)
      for (const auto &n : again.nodes)
         if (n.isFolder() && n.path == p && n.expanded)
            kept = true;
   CHECK(kept, "expansion state not restored");
}

// ---------------------------------------------------------------- the library rules
// What the LIBRARY pane may show, and in which order:
//   * only .mid files are file rows - the library's housekeeping files are not shown;
//   * a folder holding nothing but a `header` file is a section: a leaf row, no children;
//   * a folder is named "<sort key>@<description>": only the description is on screen, and
//     the key orders the folders (dictionary order, ascending). A folder that does not
//     follow the rule keeps its whole name as the description;
//   * the user's own MIDI folder joins the tree as the last top level row, "USER MIDI",
//     under the same rules (checked by testUserMidiBranch()).
static void testLibraryRules() {
   std::printf("[library rules]\n");
   TreeSnapshot tree;
   std::wstring err;
   CHECK(scanTree(g_root, tree, err), "the library scan failed: %ls", err.c_str());

   // ---- only .mid files are file rows -------------------------------------
   int file_rows = 0, midi_rows = 0, section_rows = 0, folder_rows = 0;
   for (const auto &n : tree.nodes) {
      if (n.is_file) {
         ++file_rows;
         if (n.isMidi())
            ++midi_rows;
      } else if (n.isSection())
         ++section_rows;
      else
         ++folder_rows;
   }
   CHECK(file_rows == midi_rows, "%d file rows and %d of them are .mid - nothing else is shown", file_rows,
        midi_rows);
   CHECK(midi_rows == tree.midi_count, "%d .mid rows for the %d the scan counted", midi_rows, tree.midi_count);
   CHECK(section_rows == tree.section_count, "%d section rows for the %d counted", section_rows, tree.section_count);
   CHECK(section_rows > 0, "the library holds %d folders carrying nothing but a `header`", section_rows);
   std::printf("  rows: %d .mid, %d section, %d folder\n", midi_rows, section_rows, folder_rows);

   // ---- a section is a leaf that holds no pattern of its own ---------------
   bool leaf = true, no_midi = true;
   for (const auto &n : tree.nodes) {
      if (!n.isSection())
         continue;
      if (!n.children.empty())
         leaf = false;
      if (n.midi_count != 0)
         no_midi = false;
   }
   CHECK(leaf, "a section row has no children: no triangle, nothing to open");
   CHECK(no_midi, "a section row holds no .mid of its own");

   // ---- the naming rule: the key stays out of the label --------------------
   const FolderName r1 = splitFolderName(L"068-S410@_CLASSIC_BALLAD_68_BPM");
   CHECK(r1.keyed && r1.key == L"068-S410", "the key is what stands before the '@' ('%ls')", r1.key.c_str());
   CHECK(r1.label == L"CLASSIC BALLAD 68 BPM", "only the description is shown ('%ls')", r1.label.c_str());
   const FolderName r2 = splitFolderName(L"a folder of mine");
   CHECK(!r2.keyed && r2.key == L"a folder of mine" && r2.label == L"a folder of mine",
         "a folder that does not follow the rule keeps its whole name as the description");
   CHECK(folderLess(L"020@B", L"100@A"), "the key orders two folders, not the description");
   CHECK(folderLess(L"00005@X", L"020@Y"), "dictionary order on the key ('00005' before '020')");
   CHECK(!folderLess(L"100@A", L"020@B"), "the order is strict");

   // ---- the same rule over the .mid file names ------------------------------
   CHECK(displayFileName(L"068-S411@BRIDGE.mid") == L"BRIDGE",
         "a pattern named by the rule shows its description only ('%ls')",
         displayFileName(L"068-S411@BRIDGE.mid").c_str());
   CHECK(displayFileName(L"Variation_01.mid") == L"Variation 01",
         "a pattern that does not follow the rule keeps its whole name");
   CHECK(splitFolderName(fileBaseName(L"005@SECOND_TAKE.mid")).key == L"005",
         "the extension never joins the sort key");
   CHECK(folderLess(fileBaseName(L"020@B.mid"), fileBaseName(L"100@A.mid")),
         "the key orders two patterns as well");
   CHECK(naturalLess(fileBaseName(L"Variation_2.mid"), fileBaseName(L"Variation_10.mid")),
         "plain pattern names keep the order they read in");

   // ---- a description left empty on purpose: "<key>@-" ----------------------
   // The rule was followed, and the writer said "no description here" with a bare dash.
   // Such a row shows an empty line: putting the sort key or a dash on it would name the
   // row with something nobody chose.
   const FolderName dash = splitFolderName(L"070@-");
   CHECK(dash.keyed && dash.key == L"070", "\"070@-\" still carries its sort key ('%ls')", dash.key.c_str());
   CHECK(dash.blank, "\"070@-\" is an empty description, not a name");
   CHECK(dash.label.empty(), "so it gets no label of its own ('%ls')", dash.label.c_str());
   CHECK(displayName(L"070@-").empty(), "a folder named \"070@-\" shows an empty row");
   CHECK(displayName(L"070@_").empty(), "an underscore says the same thing");
   CHECK(displayName(L"070@ - -").empty(), "several dashes together stay empty");
   CHECK(displayName(L"070@- kick") == L"- kick",
         "a dash in front of a real description keeps it, the row is not blank ('%ls')",
         displayName(L"070@- kick").c_str());
   CHECK(!splitFolderName(L"070@- kick").blank, "\"070@- kick\" does say something");
   CHECK(displayFileName(L"070@-.mid").empty(), "a pattern named \"070@-.mid\" shows an empty row too");
   CHECK(folderLess(L"070@-", L"080@-") && !folderLess(L"080@-", L"070@-"),
         "two empty descriptions still order by their sort key");

   bool label_only = true, keyed_rows = false;
   for (const auto &n : tree.nodes) {
      if (n.is_file)
         continue;
      if (n.name.find(L'@') != std::wstring::npos)
         label_only = false; // the separator - and with it the key - must never show
      if (n.depth > 0 && !n.sort_key.empty())
         keyed_rows = true;
   }
   CHECK(label_only, "no folder row shows the sort key or the '@' of its name");
   CHECK(keyed_rows, "a folder row keeps the key of its name for the order");

   // ---- the folders of a branch follow their key, ascending -----------------
   bool ordered = true;
   int  places  = 0;
   // the order the tree promises: keys in dictionary order, and two names with no key at
   // all in the order their names read ("Variation 2" before "Variation 10")
   auto beforeOther = [](const FolderName &a, const FolderName &b) {
      if (!a.keyed && !b.keyed)
         return naturalLess(a.key, b.key);
      if (a.key != b.key) {
         std::wstring ua, ub;
         for (wchar_t c : a.key)
            ua.push_back(wchar_t(std::towupper(c)));
         for (wchar_t c : b.key)
            ub.push_back(wchar_t(std::towupper(c)));
         return ua < ub;
      }
      return naturalLess(a.label, b.label);
   };
   for (const auto &n : tree.nodes) {
      // the folders of a branch and its patterns both follow their key; the two groups are
      // listed one after the other, so each is checked on its own
      for (int want_file = 0; want_file < 2; ++want_file) {
         FolderName prev;
         bool       have_prev = false;
         for (int c : n.children) {
            const TNode &cn = tree.nodes[size_t(c)];
            if (cn.is_file != (want_file != 0))
               continue;
            const FolderName me = cn.is_file ? splitFolderName(fileBaseName(cn.raw))
                                             : splitFolderName(cn.raw);
            ++places;
            if (have_prev && beforeOther(me, prev))
               ordered = false;
            prev      = me;
            have_prev = true;
         }
      }
   }
   CHECK(ordered, "folders and patterns stand in the order of their sort key (%d places checked)", places);

   bool label_files = true;
   for (const auto &n : tree.nodes)
      if (n.is_file && n.name.find(L'@') != std::wstring::npos)
         label_files = false;
   CHECK(label_files, "no pattern row shows the sort key or the '@' of its name");

   // a section is reachable by the filter through the key its label does not show
   std::wstring probe;
   for (const auto &n : tree.nodes)
      if (n.isSection() && !n.sort_key.empty() && n.sort_key != n.raw)
         probe = n.sort_key;
   CHECK(!probe.empty(), "a section carries the sort key of its folder name ('%ls')", probe.c_str());
   int reached = 0;
   for (int idx : flattenTree(tree, probe))
      if (tree.nodes[size_t(idx)].isSection() && tree.nodes[size_t(idx)].sort_key == probe)
         ++reached;
   CHECK(reached > 0, "typing the key '%ls' reaches the section that carries it (%d rows)", probe.c_str(), reached);

   // ---- the favourite filter of the LIBRARY pane -------------------------
   // Star one pattern and ask for nothing but stars: exactly that pattern has to stay, along
   // with the folders that lead to it - and nothing else. A filter that let a whole branch in
   // because its name matched would defeat the point of the star.
   {
      std::vector<std::wstring> favs;
      size_t                    chosen = 0;
      for (size_t i = 0; i < tree.nodes.size(); ++i) {
         if (!tree.nodes[i].isMidi())
            continue;
         favs.push_back(tree.nodes[i].path);
         chosen = i;
         break; // the very first pattern of the library
      }
      CHECK(!favs.empty(), "the library has a pattern that can be starred");
      const std::vector<int> only = flattenTree(tree, std::wstring(), true, favs);
      int stars = 0, patterns = 0;
      for (int idx : only) {
         const TNode &n = tree.nodes[size_t(idx)];
         if (!n.isMidi())
            continue;
         ++patterns;
         for (const std::wstring &f : favs)
            if (_wcsicmp(f.c_str(), n.path.c_str()) == 0)
               ++stars;
      }
      CHECK(patterns == int(favs.size()) && stars == int(favs.size()),
            "the star filter keeps the %zu starred pattern(s) only (%zu pattern rows)", favs.size(),
            size_t(patterns));
      const std::vector<int> all = flattenTree(tree, std::wstring());
      // The star filter opens the branches it keeps: a starred pattern four levels down shows
      // without a single click, so the filtered list carries the path to it (more rows than
      // the unexpanded library shows by itself, and every one of them on that path).
      CHECK(only.size() >= 2 && patterns == 1,
            "the filtered view keeps the path to the one starred pattern (%zu rows, %zu unfiltered)", only.size(),
            all.size());
      const std::vector<int> none = flattenTree(tree, std::wstring(), true, std::vector<std::wstring>());
      CHECK(none.empty(), "nothing starred means no rows at all (%zu)", none.size());

      // A word that only the section or the folder carries still reaches the pattern: the
      // file's own name is usually plain ("Variation_01"), and the word one types is the
      // section it stands in ("INTRO").
      std::wstring up_word;
      for (int up = tree.nodes[chosen].parent; up >= 0 && up_word.empty(); up = tree.nodes[size_t(up)].parent) {
         const TNode  &u  = tree.nodes[size_t(up)];
         const size_t  at = u.raw.find_last_of(L'@');
         const std::wstring desc = (at == std::wstring::npos) ? u.raw : u.raw.substr(at + 1);
         if (desc.size() >= 3 && tree.nodes[chosen].raw.find(desc) == std::wstring::npos)
            up_word = desc;
      }
      if (!up_word.empty()) {
         int via_patterns = 0;
         for (int idx : flattenTree(tree, up_word, true, favs))
            if (tree.nodes[size_t(idx)].isMidi())
               ++via_patterns;
         CHECK(via_patterns == 1, "the word \"%ls\", which only the folder carries, still shows the starred pattern "
                                  "(%d pattern rows)",
               up_word.c_str(), via_patterns);
      }
      int far_patterns = 0;
      for (int idx : flattenTree(tree, L"zzqqx", true, favs))
         if (tree.nodes[size_t(idx)].isMidi())
            ++far_patterns;
      CHECK(far_patterns == 0, "a word that fits nothing on the way down leaves no pattern at all (%d)",
            far_patterns);
   }
}

// ---------------------------------------------------------------- the user's own branch
// The "User MIDI Folder" of the settings joins the LIBRARY tree as its last top level row,
// under the same rules as the library itself: .mid files only, sections, and the
// "<sort key>@<description>" naming.
static void testUserMidiBranch() {
   std::printf("[user midi branch]\n");
   TreeSnapshot tree;
   std::wstring err;
   scanTree(g_root, tree, err);

   wchar_t tmp[MAX_PATH * 4] = {0};
   GetTempPathW(MAX_PATH * 4, tmp);
   const std::wstring user = std::wstring(tmp) + L"tmselftest_user_midi";
   const std::wstring sub  = user + L"\\030@MY OWN";
   const std::wstring sec  = user + L"\\020@MY SECTIONS";
   const std::wstring dash = user + L"\\070@-"; // a description left empty on purpose
   CreateDirectoryW(user.c_str(), nullptr);
   CreateDirectoryW(sub.c_str(), nullptr);
   CreateDirectoryW(sec.c_str(), nullptr);
   CreateDirectoryW(dash.c_str(), nullptr);

   MidiData mine;
   mine.division = 9600;
   mine.bpm      = 120.0;
   for (int i = 0; i < 8; ++i)
      mine.notes.push_back(Note{double(i * 4800), 2400.0, 36 + i, 100, 0});
   const std::vector<uint8_t> mid = buildMidi(mine);
   CHECK(writeFileBytes(sub + L"\\Mine_01.mid", mid.data(), mid.size()), "cannot write the user's pattern");
   // two more patterns named by the same rule ("<key>@<description>"): the tree has to order
   // them by their key and show the description only
   CHECK(writeFileBytes(sub + L"\\005@SECOND_TAKE.mid", mid.data(), mid.size()),
         "cannot write the user's second pattern");
   CHECK(writeFileBytes(sub + L"\\020@FIRST_TAKE.mid", mid.data(), mid.size()),
         "cannot write the user's first pattern");
   const std::vector<uint8_t> head(16, uint8_t('x'));
   CHECK(writeFileBytes(sec + L"\\header", head.data(), head.size()), "cannot write the user's header");
   const std::vector<uint8_t> txt(16, uint8_t('y'));
   CHECK(writeFileBytes(user + L"\\readme.txt", txt.data(), txt.size()), "cannot write the readme");
   // the folder whose description is a bare dash keeps its own pattern, so it is a row
   CHECK(writeFileBytes(dash + L"\\025@BLANK_TAKE.mid", mid.data(), mid.size()),
         "cannot write the pattern of the empty-description folder");

   TreeSnapshot both;
   err.clear();
   const bool both_ok = scanTree(g_root, user, both, err);
   CHECK(both_ok, "the scan with a user folder failed: %ls", err.c_str());
   CHECK(both.roots.size() == 2, "the tree has two top level rows (%zu)", both.roots.size());
   CHECK(both.user_root == user, "the snapshot knows the user folder ('%ls')", both.user_root.c_str());
   CHECK(both.user_count == 4, "%d .mid found in the user folder", both.user_count);
   CHECK(both.midi_count == both.library_count + both.user_count, "%d = %d library + %d user", both.midi_count,
         both.library_count, both.user_count);

   const TNode &ur = both.nodes[size_t(both.roots.back())];
   CHECK(ur.isFolder() && ur.depth == 0 && ur.parent == -1, "the user branch is a top level row");
   CHECK(ur.name == L"USER MIDI 1", "an unnamed branch is named by its place ('%ls'), whatever the folder is called on disk",
         ur.name.c_str());
   CHECK(both.user_roots.size() == 1 && both.user_roots[0] == user, "and the snapshot lists its folder ('%ls')",
         both.user_roots.empty() ? L"" : both.user_roots[0].c_str());

   const std::vector<int> rows = flattenTree(both, L"");
   CHECK(!rows.empty() && rows.back() == both.roots.back(),
         "the user branch is the last row of the tree (%zu rows)", rows.size());

   bool user_section = false, user_pattern = false, readme_shown = false, user_label = false;
   bool dash_row_blank = false, dash_key_kept = false;
   std::wstring dash_word;
   for (const auto &n : both.nodes) {
      if (n.path == sec && n.isSection() && n.children.empty())
         user_section = true;
      if (n.path == sub + L"\\Mine_01.mid" && n.isMidi())
         user_pattern = true;
      if (n.path == user + L"\\readme.txt")
         readme_shown = true;
      if (n.path == sub && n.name == L"MY OWN")
         user_label = true;
      if (n.path == dash && n.isFolder()) {
         dash_row_blank = n.name.empty();  // "070@-" shows an empty line
         dash_key_kept  = n.sort_key == L"070"; // and orders by its key all the same
         dash_word      = n.word();      // what a menu or a status line calls it
      }
   }
   CHECK(user_section, "a header-only folder inside the user branch is a section too");
   CHECK(user_pattern, "the patterns of the user branch are rows like any other");
   CHECK(user_label, "the branch follows the naming rule as well ('MY OWN', not '030@MY OWN')");
   CHECK(!readme_shown, "a readme of the user branch is not a row");
   CHECK(dash_row_blank, "a folder named \"070@-\" is an empty row in the tree");
   CHECK(dash_key_kept, "and it keeps \"070\" as the key it orders by");
   CHECK(dash_word.find(L"no description") != std::wstring::npos && dash_word.find(L"070") != std::wstring::npos,
         "a menu still names that row by its key ('%ls')", dash_word.c_str());
   bool dash_reachable = false;
   for (int idx : flattenTree(both, L"070"))
      if (both.nodes[size_t(idx)].path == dash)
         dash_reachable = true;
   CHECK(dash_reachable, "the empty row is found by typing its key into the filter box");

   // ---- the naming rule over the patterns as well --------------------------
   int sub_node = -1;
   for (size_t i = 0; i < both.nodes.size(); ++i)
      if (both.nodes[i].path == sub)
         sub_node = int(i);
   CHECK(sub_node >= 0, "the user's own folder is a row of the tree");
   if (sub_node >= 0) {
      std::wstring order;
      for (int c : both.nodes[size_t(sub_node)].children)
         order += both.nodes[size_t(c)].name + L"|";
      CHECK(order == L"SECOND TAKE|FIRST TAKE|Mine 01|",
            "the patterns stand in the order of their key and show the description only ('%ls')", order.c_str());
      bool key_kept = false;
      for (int c : both.nodes[size_t(sub_node)].children) {
         const TNode &cn = both.nodes[size_t(c)];
         if (cn.name == L"SECOND TAKE" && cn.sort_key == L"005")
            key_kept = true;
      }
      CHECK(key_kept, "a pattern row keeps the key its label does not show");
   }

   // a folder set to the library itself does not appear twice
   TreeSnapshot same;
   scanTree(g_root, g_root, same, err);
   CHECK(same.roots.size() == 1 && same.user_count == 0, "the library folder is not repeated as USER MIDI");

   // an empty user folder still shows the branch: "nothing in there" is the answer
   TreeSnapshot empty_branch;
   scanTree(g_root, user + L"\\030@MY OWN", empty_branch, err); // a folder with three .mid, no subfolders
   CHECK(empty_branch.roots.size() == 2 && empty_branch.user_count == 3,
         "a user folder with its patterns gives one more row and counts them");

   // ---- several folders of one's own at once (0.15.3) ----------------------
   // Each folder becomes a branch of its own, in the order of the list: named ones show the
   // name, unnamed ones their place ("USER MIDI <n>"). The library row itself is "Main Library",
   // whatever the folder is called on disk, and the library folder never opens as a branch.
   {
      const std::wstring two = std::wstring(tmp) + L"tmselftest_user_midi_two";
      CreateDirectoryW(two.c_str(), nullptr);
      CHECK(writeFileBytes(two + L"\\001@ANOTHER_TAKE.mid", mid.data(), mid.size()),
            "cannot write the pattern of the second folder");

      std::vector<UserFolder> users;
      users.push_back(UserFolder{user, L"Home takes"});
      users.push_back(UserFolder{two, std::wstring()});
      users.push_back(UserFolder{g_root, std::wstring()});
      TreeSnapshot many;
      err.clear();
      CHECK(scanTree(g_root, users, many, err), "the scan with two folders of one's own failed: %ls",
            err.c_str());
      CHECK(many.roots.size() == 3, "%zu top level rows: the library and the two branches",
            many.roots.size());
      if (many.roots.size() == 3) {
         CHECK(many.nodes[size_t(many.roots[0])].name == L"Main Library",
               "the library row reads \"Main Library\", not after its folder ('%ls')",
               many.nodes[size_t(many.roots[0])].name.c_str());
         CHECK(many.nodes[size_t(many.roots[1])].name == L"Home takes",
               "a branch the settings named shows that name ('%ls')",
               many.nodes[size_t(many.roots[1])].name.c_str());
         CHECK(many.nodes[size_t(many.roots[2])].name == L"USER MIDI 2",
               "an unnamed branch shows its place in the list ('%ls')",
               many.nodes[size_t(many.roots[2])].name.c_str());
      }
      CHECK(many.user_roots.size() == 2, "%zu folders of one's own were walked, not the library again",
            many.user_roots.size());
      CHECK(many.user_count == both.user_count + 1, "%d patterns of both branches together", many.user_count);
      CHECK(many.midi_count == many.library_count + many.user_count, "%d = %d + %d over every branch",
            many.midi_count, many.library_count, many.user_count);
      const std::vector<int> many_rows = flattenTree(many, L"");
      CHECK(!many_rows.empty() && many_rows.back() == many.roots[2],
            "the last branch of the list is the last row of the tree (%zu rows)", many_rows.size());
      bool second_pattern = false;
      for (const TNode &n : many.nodes)
         if (n.path == two + L"\\001@ANOTHER_TAKE.mid" && n.isMidi())
            second_pattern = true;
      CHECK(second_pattern, "the pattern of the second branch is a row like any other");

      DeleteFileW((two + L"\\001@ANOTHER_TAKE.mid").c_str());
      RemoveDirectoryW(two.c_str());
   }

   DeleteFileW((sub + L"\\Mine_01.mid").c_str());
   DeleteFileW((sub + L"\\005@SECOND_TAKE.mid").c_str());
   DeleteFileW((sub + L"\\020@FIRST_TAKE.mid").c_str());
   DeleteFileW((sec + L"\\header").c_str());
   DeleteFileW((user + L"\\readme.txt").c_str());
   RemoveDirectoryW(sub.c_str());
   RemoveDirectoryW(sec.c_str());
   RemoveDirectoryW(user.c_str());
}

// ---------------------------------------------------------------- every .mid
static std::vector<std::wstring> g_files;
// ---------------------------------------------------------------- the data a file holds
// A pattern is more than a list of hits: every hit carries the force it was struck with,
// and the file may hold control changes, markers and further tempo marks. The velocities
// are what the preview plays with, so they have to come from the note-on - not from the
// note-off, which carries none of its own.
static void testMidiFileData() {
   std::printf("[the data a file holds]\n");

   // one hand written track: two hits of the same key at a different force, a control
   // change, a marker and a second tempo mark
   auto vl = [](std::vector<uint8_t> &o, uint32_t v) {
      uint8_t buf[4] = {uint8_t(v & 0x7F), uint8_t((v >> 7) & 0x7F), uint8_t((v >> 14) & 0x7F),
                        uint8_t((v >> 21) & 0x7F)};
      int     n      = 1;
      while (v >= 0x80 && n < 4)
         v >>= 7, ++n;
      for (int s = n - 1; s >= 0; --s)
         o.push_back(buf[s] | (s ? uint8_t(0x80) : uint8_t(0)));
   };
   std::vector<uint8_t> trk;
   vl(trk, 0);
   trk.insert(trk.end(), {0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20}); // 500000 us = 120 bpm
   vl(trk, 0);
   trk.insert(trk.end(), {0xFF, 0x06, 0x04, 'M', 'A', 'R', 'K'}); // a marker at the start
   vl(trk, 0);
   trk.insert(trk.end(), {0x90, 0x24, 0x7F}); // key 36, the hardest hit
   vl(trk, 48);
   trk.insert(trk.end(), {0x80, 0x24, 0x40}); // its note-off (a release value, no force)
   vl(trk, 0);
   trk.insert(trk.end(), {0xB0, 0x07, 0x64}); // CC7 (volume) = 100 on channel 0
   vl(trk, 0);
   trk.insert(trk.end(), {0x90, 0x24, 0x1E}); // the same key again, struck softly
   vl(trk, 48);
   trk.insert(trk.end(), {0x80, 0x24, 0x00});
   vl(trk, 0);
   trk.insert(trk.end(), {0xFF, 0x51, 0x03, 0x06, 0x2C, 0x68}); // 405096 us ~ 148 bpm
   vl(trk, 0);
   trk.insert(trk.end(), {0xFF, 0x2F, 0x00});

   std::vector<uint8_t> smf = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 1, 0x25, 0x80};
   const uint32_t       tlen = uint32_t(trk.size());
   smf.insert(smf.end(), {'M', 'T', 'r', 'k', uint8_t(tlen >> 24), uint8_t((tlen >> 16) & 0xFF),
                          uint8_t((tlen >> 8) & 0xFF), uint8_t(tlen & 0xFF)});
   smf.insert(smf.end(), trk.begin(), trk.end());

   MidiData m;
   CHECK(parseMidi(smf.data(), smf.size(), m), "the hand written file parses (%s)", m.error.c_str());
   CHECK(m.notes.size() == 2, "%zu hits", m.notes.size());
   if (m.notes.size() == 2) {
      CHECK(m.notes[0].vel == 127, "the first hit keeps the force of its note-on (%d)", m.notes[0].vel);
      CHECK(m.notes[1].vel == 30, "and so does the second, however softly it was struck (%d)", m.notes[1].vel);
      CHECK(m.velMin() == 30 && m.velMax() == 127, "the file's force runs %d .. %d", m.velMin(), m.velMax());
   }
   CHECK(m.ctrls.size() == 1 && m.ctrls[0].kind == MC_CC && m.ctrls[0].cc == 7 && m.ctrls[0].value == 100,
         "the control change of the file is kept (%zu)", m.ctrls.size());
   CHECK(m.texts.size() == 1 && m.texts[0].kind == 6 && m.texts[0].text == "MARK",
         "the marker of the file is kept (%zu)", m.texts.size());
   CHECK(m.tempos.size() == 2, "both tempo marks are kept, so the map is visible (%zu)", m.tempos.size());
   CHECK(m.tempos.size() == 2 && std::fabs(m.tempos[1].bpm - 148.0) < 0.5,
         "and the second mark reads as %.2f bpm", m.tempos.size() == 2 ? m.tempos[1].bpm : 0.0);
   CHECK(std::fabs(m.bpm - 120.0) < 0.01, "the tempo at the start is still the first mark (%.2f)", m.bpm);

   // and through a build/parse round trip the force of every hit survives
   MidiData src;
   src.division = 9600;
   src.bpm      = 100.0;
   src.notes.push_back(Note{0.0, 4800.0, 36, 30, 0});
   src.notes.push_back(Note{4800.0, 4800.0, 38, 110, 0});
   // The place of a hit travels with the file as well, since the pan knob of the window
   // writes one into every merged file (0.16.1): a CC10 at the tick of the note it belongs to.
   src.ctrls.push_back(MidiCtrl{4800.0, MC_CC, 0, 10, 24});
   const std::vector<uint8_t> bytes = buildMidi(src);
   MidiData                   back;
   CHECK(parseMidi(bytes.data(), bytes.size(), back) && back.notes.size() == 2, "the built file reads back");
   bool kept = back.notes.size() == 2 && back.notes[0].vel == 30 && back.notes[1].vel == 110;
   CHECK(kept, "every hit comes back with its own force");
   CHECK(back.ctrls.size() == 1 && back.ctrls[0].kind == MC_CC && back.ctrls[0].cc == 10
            && back.ctrls[0].value == 24 && std::fabs(back.ctrls[0].tick - 4800.0) < 1.0,
         "and the panning of the second hit is written and read back (%zu control change(s))", back.ctrls.size());
}

static void testAllMidiFiles() {
   std::printf("[midi files]\n");
   TreeSnapshot tree;
   std::wstring err;
   scanTree(g_root, tree, err);
   g_files.clear();
   for (const auto &n : tree.nodes)
      if (n.isMidi())
         g_files.push_back(n.path);
   CHECK(int(g_files.size()) == tree.midi_count, "leaf count %zu vs %d", g_files.size(), tree.midi_count);

   size_t total_notes  = 0;
   size_t bad_parse    = 0;
   size_t bad_division = 0;
   size_t bad_tempo    = 0;
   size_t round_bad    = 0;
   size_t empty_songs  = 0;
   size_t varied_force = 0;
   int    vel_lo       = 127, vel_hi = 0;
   double min_bpm      = 1e30, max_bpm = 0.0;
   int    key_lo       = 127, key_hi = 0;

   for (size_t i = 0; i < g_files.size(); ++i) {
      MidiData m;
      if (!parseMidiFile(g_files[i], m)) {
         ++bad_parse;
         if (bad_parse < 5)
            std::printf("  parse error: %ls (%s)\n", g_files[i].c_str(), m.error.c_str());
         continue;
      }
      if (m.division != 9600)
         ++bad_division;
      if (m.bpm < 20.0 || m.bpm > 400.0)
         ++bad_tempo;
      min_bpm = std::min(min_bpm, m.bpm);
      max_bpm = std::max(max_bpm, m.bpm);
      if (m.notes.empty())
         ++empty_songs;
      total_notes += m.notes.size();
      // the force the file writes: a library that varies it at all proves the note-on
      // velocity was read (a parser that takes it from the note-off sees one fixed value)
      if (!m.notes.empty()) {
         if (m.velMin() != m.velMax())
            ++varied_force;
         vel_lo = std::min(vel_lo, m.velMin());
         vel_hi = std::max(vel_hi, m.velMax());
      }
      key_lo      = std::min(key_lo, m.keyMin());
      key_hi      = std::max(key_hi, m.keyMax());

      // write it back out and parse again: the note list must survive
      const std::vector<uint8_t> bytes = buildMidi(m);
      MidiData                   back;
      if (!parseMidi(bytes.data(), bytes.size(), back) || back.notes.size() != m.notes.size()) {
         ++round_bad;
         continue;
      }
      double err_ticks = 0.0;
      for (size_t k = 0; k < m.notes.size(); ++k) {
         err_ticks += std::abs(back.notes[k].tick - m.notes[k].tick);
         err_ticks += std::abs(back.notes[k].dur - m.notes[k].dur);
         if (back.notes[k].key != m.notes[k].key)
            err_ticks += 1000.0;
      }
      if (err_ticks > double(m.notes.size()) * 0.01 + 2.0)
         ++round_bad;
      if (int(back.division) != m.division)
         ++round_bad;
   }

   CHECK(bad_parse == 0, "%zu files failed to parse", bad_parse);
   CHECK(bad_division == 0, "%zu files have a division different from 9600", bad_division);
   CHECK(bad_tempo == 0, "%zu files have an out of range tempo", bad_tempo);
   CHECK(round_bad == 0, "%zu round trips mismatched", round_bad);
   std::printf("  parsed %zu files: %zu notes, tempo %.1f..%.1f bpm, keys %d..%d, %zu empty songs\n",
               g_files.size(), total_notes, min_bpm, max_bpm, key_lo, key_hi, empty_songs);
   CHECK(total_notes > 20000, "suspiciously few notes: %zu", total_notes);
   std::printf("  %zu files write more than one force, from %d to %d\n", varied_force, vel_lo, vel_hi);
   CHECK(varied_force > 0, "the library really varies its force: %zu files do (velocity %d .. %d)", varied_force,
         vel_lo, vel_hi);
}

// ---------------------------------------------------------------- merging
static void testMerge() {
   std::printf("[merge]\n");
   if (g_files.size() < 4) {
      CHECK(false, "not enough files to merge");
      return;
   }

   MidiData a, b, c;
   CHECK(parseMidiFile(g_files[0], a) && !a.notes.empty(), "load A");
   CHECK(parseMidiFile(g_files[1], b) && !b.notes.empty(), "load B");
   CHECK(parseMidiFile(g_files[2], c) && !c.notes.empty(), "load C");
   if (a.notes.empty() || b.notes.empty() || c.notes.empty())
      return;

   const double lenA = a.lengthBeats();
   const double lenB = b.lengthBeats();

   // A at 0 (whole), B at 4 (whole), C at 8 trimmed to 2 beats
   std::vector<MergeClip> clips(3);
   clips[0].src          = &a;
   clips[0].start_beat   = 0.0;
   clips[0].length_beats = lenA;
   clips[1].src          = &b;
   clips[1].start_beat   = 4.0;
   clips[1].length_beats = lenB;
   clips[2].src          = &c;
   clips[2].start_beat   = 8.0;
   clips[2].length_beats = 2.0;

   int c_inside = 0;
   for (const Note &n : c.notes)
      if (n.tick / double(c.division) < 2.0 - 1e-9)
         ++c_inside;

   const MidiData m = mergeMidi(clips, 9600, false);
   CHECK(int(m.notes.size()) == int(a.notes.size() + b.notes.size() + c_inside),
         "merged notes %zu expected %zu", m.notes.size(), a.notes.size() + b.notes.size() + c_inside);
   CHECK(m.division == 9600, "merged division %d", m.division);
   CHECK(m.bpm == a.bpm, "merged tempo %g vs %g", m.bpm, a.bpm);
   CHECK(!m.notes.empty() && m.notes.front().tick >= 0.0, "first tick");
   CHECK(m.notes.front().tick < 4.0 * 9600.0, "A should start at tick 0");

   // every note of B must sit exactly 4 beats further
   int      shifted = 0;
   const double div_b = b.division > 0 ? double(b.division) : 9600.0;
   for (const Note &n : b.notes) {
      const double want = (4.0 + n.tick / div_b) * 9600.0;
      for (const Note &x : m.notes) {
         if (std::abs(x.tick - want) < 1.0 && x.key == n.key) {
            ++shifted;
            break;
         }
      }
   }
   CHECK(shifted == int(b.notes.size()), "B was not shifted by 4 beats (%d of %zu)", shifted, b.notes.size());

   // trimming: keep only the first 2 beats of C alone
   std::vector<MergeClip> trim(1);
   trim[0].src          = &c;
   trim[0].start_beat   = 0.0;
   trim[0].length_beats = 2.0;
   const MidiData tm    = mergeMidi(trim, 9600, true);
   bool           beyond = false;
   for (const Note &n : tm.notes)
      if (n.tick >= 2.0 * 9600.0)
         beyond = true;
   CHECK(!beyond, "the trimmed clip kept notes past its end");
   CHECK(tm.notes.size() == size_t(c_inside), "trimmed notes %zu vs %d", tm.notes.size(), c_inside);

   // normalizing moves the earliest clip to tick 0
   std::vector<MergeClip> off(2);
   off[0].src          = &a;
   off[0].start_beat   = 100.0;
   off[0].length_beats = 0.0;
   off[1].src          = &b;
   off[1].start_beat   = 110.0;
   off[1].length_beats = 0.0;
   const MidiData nm   = mergeMidi(off, 9600, true);
   CHECK(!nm.notes.empty() && nm.notes.front().tick == 0.0, "normalize failed, first tick=%g",
         nm.notes.empty() ? -1.0 : nm.notes.front().tick);

   // the host synced arrangement needs the opposite: the very same clips stay at
   // their song position, otherwise the DAW transport could not drive them
   const MidiData am = mergeMidi(off, 9600, false);
   CHECK(!am.notes.empty() && std::abs(am.notes.front().tick - 100.0 * 9600.0) < 1.0,
         "an un-normalised merge keeps the song position (first tick %g, expected %g)",
         am.notes.empty() ? -1.0 : am.notes.front().tick, 100.0 * 9600.0);
   CHECK(!nm.notes.empty() && !am.notes.empty() && am.notes.size() == nm.notes.size(),
         "normalising changes the position, never the number of notes (%zu vs %zu)", nm.notes.size(),
         am.notes.size());

   // a clip twice as long as its source repeats the source - and "as long as the
   // source" means the bar aligned length, so the copies line up with the grid
   std::vector<MergeClip> rep(1);
   const double           src_beats = a.musicalLengthBeats();
   rep[0].src          = &a;
   rep[0].start_beat   = 0.0;
   rep[0].length_beats = src_beats * 2.0;
   const MidiData rm   = mergeMidi(rep, 9600, true);
   CHECK(rm.notes.size() == a.notes.size() * 2, "repeat count %zu vs %zu", rm.notes.size(),
         a.notes.size() * 2);
   double rep_first2 = -1.0;
   for (const Note &n : rm.notes)
      if (n.tick >= src_beats * 9600.0 - 0.5) {
         rep_first2 = n.tick;
         break;
      }
   CHECK(std::abs(rep_first2 - src_beats * 9600.0) < 1.0, "second copy does not start at %g (got %g)",
         src_beats * 9600.0, rep_first2);

   // The width of one item (0.16.3, the VIEWER's own `pan` knob): the ratio rides on every
   // note the clip contributes, an item nobody turned up keeps x1.00, and a ratio multiplies
   // with whatever the note already carried.
   std::vector<MergeClip> one(1);
   one[0].src        = &a;
   one[0].start_beat = 0.0;
   one[0].pan_scale  = 2.5;
   const MidiData wa = mergeMidi(one, 9600, false);
   bool           all_wide = !wa.notes.empty();
   for (const Note &n : wa.notes)
      if (std::abs(n.pan - 2.5) > 1e-9)
         all_wide = false;
   CHECK(all_wide, "every note of an item with a panning ratio carries it (%zu notes)", wa.notes.size());
   one[0].pan_scale = 1.0;
   const MidiData pa = mergeMidi(one, 9600, false);
   bool           all_plain = !pa.notes.empty();
   for (const Note &n : pa.notes)
      if (n.pan != 1.0)
         all_plain = false;
   CHECK(all_plain, "an item nobody widened leaves every note at x1.00 (%zu notes)", pa.notes.size());
   MidiData pre = a;
   for (Note &n : pre.notes)
      n.pan = 2.0;
   one[0].src       = &pre;
   one[0].pan_scale = 1.5;
   const MidiData twice = mergeMidi(one, 9600, false);
   bool           multiplied = !twice.notes.empty();
   for (const Note &n : twice.notes)
      if (std::abs(n.pan - 3.0) > 1e-9)
         multiplied = false;
   CHECK(multiplied, "the item's ratio multiplies with the note's own (x2.00 then x1.50 = x3.00)");
   one[0].src = &a; // the clip list is used no further; keep the source honest

   // write the merged file and read it back
   wchar_t tmp[MAX_PATH * 4] = {0};
   GetTempPathW(MAX_PATH * 4, tmp);
   const std::wstring path = std::wstring(tmp) + L"tmselftest_merged.mid";
   const std::vector<uint8_t> bytes = buildMidi(m);
   CHECK(writeFileBytes(path, bytes.data(), bytes.size()), "cannot write %ls", path.c_str());
   MidiData back;
   CHECK(parseMidiFile(path, back), "cannot re-read %ls", path.c_str());
   CHECK(back.notes.size() == m.notes.size(), "re-read notes %zu vs %zu", back.notes.size(), m.notes.size());
   CHECK(back.division == 9600, "re-read division %d", back.division);
   std::printf("  merged: %zu bytes, %zu notes, %.2f beats -> %ls\n", bytes.size(), m.notes.size(),
               m.lengthBeats(), path.c_str());
   DeleteFileW(path.c_str());
}

// ---------------------------------------------------------------- state / model
static void testStateHelpers() {
   std::printf("[state helpers]\n");
   BinWriter w;
   w.u32(0x11223344);
   w.u64(0x1122334455667788ULL);
   w.i32(-42);
   w.f64(3.25);
   w.str(L"mididata\\02_@EZDRUMMER");
   w.str(L"\u65e5\u672c\u8a9e\u30d1\u30b9\u30c6\u30b9\u30c8");
   w.str(L"");

   BinReader r(w.data().data(), w.data().size());
   uint32_t   u32 = 0;
   uint64_t   u64 = 0;
   int32_t    i32 = 0;
   double     f   = 0;
   std::wstring s1, s2, s3;
   CHECK(r.u32(u32) && u32 == 0x11223344u, "u32 round trip");
   CHECK(r.u64(u64) && u64 == 0x1122334455667788ULL, "u64 round trip");
   CHECK(r.i32(i32) && i32 == -42, "i32 round trip");
   CHECK(r.f64(f) && f == 3.25, "f64 round trip");
   CHECK(r.str(s1) && s1 == L"mididata\\02_@EZDRUMMER", "utf8 path round trip");
   CHECK(r.str(s2) && s2 == L"\u65e5\u672c\u8a9e\u30d1\u30b9\u30c6\u30b9\u30c8", "utf8 wide round trip got '%ls'",
         s2.c_str());
   CHECK(r.str(s3) && s3.empty(), "empty string round trip");

   const std::string u = utf8FromWide(L"A-B");
   CHECK(u == "A-B", "utf8 conversion");
   CHECK(wideFromUtf8(u) == L"A-B", "utf8 back conversion");
}

static void testArrangementModel() {
   std::printf("[arrangement]\n");
   Arrangement a;
   const uint64_t i0 = a.addClip(L"a.mid", L"A", 0.0, 4.0);
   const uint64_t i1 = a.addClip(L"b.mid", L"B", 2.0, 4.0);
   const uint64_t i2 = a.addClip(L"c.mid", L"C", 8.0, 2.0);
   Clip *c0 = a.find(i0);
   Clip *c1 = a.find(i1);
   Clip *c2 = a.find(i2);
   CHECK(c0 && c1 && c2, "addClip");
   CHECK(a.clips.size() == 3, "clip count %zu", a.clips.size());
   CHECK(a.find(i1) != nullptr, "find by id");
   CHECK(a.endBeat() == 10.0, "end beat %g", a.endBeat());

   const int lanes = a.assignLanes(800.0);
   CHECK(lanes == 2, "expected 2 lanes, got %d", lanes);
   CHECK(a.laneOf(i0) != a.laneOf(i1), "overlapping clips must not share a lane");

   a.snap_beats = 2.0;
   CHECK(a.snapValue(3.4) == 4.0, "snap 3.4 -> 4.0 got %g", a.snapValue(3.4));
   CHECK(a.snapValue(7.9) == 8.0, "snap 7.9 -> 8.0");
   a.snap_beats = 0.0;
   CHECK(a.snapValue(3.4) == 3.4, "snapping off keeps the value");

   c1->start_beat = 5.0;
   a.normalizeStart();
   CHECK(a.clips[0].start_beat == 0.0, "normalize start");

   c0->selected = true;
   c1->selected = true;
   a.setColorSelected(0x112233FF);
   CHECK(c0->rgba == 0x112233FF && c1->rgba == 0x112233FF, "colour applied to the selection");
   CHECK(a.clips[2].rgba != 0x112233FF, "colour must not leak to the rest");
   a.removeSelected();
   CHECK(a.clips.size() == 1, "removeSelected left %zu clips", a.clips.size());
   CHECK(paletteIndexFor(paletteColor(3)) == 3, "palette index");

   // ---- the marquee selection helpers: ids in, ids out, one shared shift ----
   Arrangement m;
   const uint64_t g0 = m.addClip(L"a.mid", L"A", 8.0, 4.0);
   const uint64_t g1 = m.addClip(L"b.mid", L"B", 12.0, 4.0);
   const uint64_t g2 = m.addClip(L"c.mid", L"C", 30.0, 4.0);
   m.selectIds({g0, g1}, false);
   CHECK(m.selectedCount() == 2, "selectIds picked %d of 3", m.selectedCount());
   CHECK(m.idsAreSelected({g0, g1}), "idsAreSelected agrees with the selection");
   CHECK(!m.idsAreSelected({g0, g2}), "idsAreSelected rejects a clip outside the band");
   CHECK(m.selectedIds().size() == 2, "selectedIds returns %zu ids", m.selectedIds().size());

   // the group moves as one: the gap between the clips survives, and the leftmost
   // clip cannot be dragged past beat 0 (the others follow it instead)
   m.moveIdsTo({g0, g1}, {8.0, 12.0}, -20.0);
   CHECK(m.find(g0)->start_beat == 0.0 && m.find(g1)->start_beat == 4.0,
         "the group clamps at beat 0 as a block (0 / 4 expected, got %g / %g)", m.find(g0)->start_beat,
         m.find(g1)->start_beat);
   CHECK(m.find(g2)->start_beat == 30.0, "a clip outside the group is never moved (%g)",
         m.find(g2)->start_beat);
   m.moveIdsTo({g0, g1}, {8.0, 12.0}, 6.0);
   CHECK(m.find(g0)->start_beat == 14.0 && m.find(g1)->start_beat == 18.0,
         "moving the group keeps the gap (%g / %g)", m.find(g0)->start_beat, m.find(g1)->start_beat);
   // A gesture asks for its delta again with every move of the pointer: the same request
   // twice must land in the same place, and the way back must come back (0.16.5 - the
   // arrange group was moved by the delta measured from the press, added on top of where the
   // clips already stood, so it ran away from the hand and could not return)
   m.moveIdsTo({g0, g1}, {8.0, 12.0}, 6.0);
   m.moveIdsTo({g0, g1}, {8.0, 12.0}, 6.0);
   CHECK(m.find(g0)->start_beat == 14.0 && m.find(g1)->start_beat == 18.0,
         "the same gesture asked for twice moves the group no further (%g / %g)",
         m.find(g0)->start_beat, m.find(g1)->start_beat);
   m.moveIdsTo({g0, g1}, {8.0, 12.0}, -4.0);
   CHECK(m.find(g0)->start_beat == 4.0 && m.find(g1)->start_beat == 8.0,
         "and the pointer walking back left walks the group back too (%g / %g)",
         m.find(g0)->start_beat, m.find(g1)->start_beat);
   m.moveIdsTo({g0, g1}, {8.0, 12.0}, 0.0);
   CHECK(m.find(g0)->start_beat == 8.0 && m.find(g1)->start_beat == 12.0,
         "a pointer back on its press puts the group on its original places (%g / %g)",
         m.find(g0)->start_beat, m.find(g1)->start_beat);
   // the block clamps from its leftmost original place, not from where it stands by now
   m.moveIdsTo({g0, g1}, {8.0, 12.0}, -30.0);
   CHECK(m.find(g0)->start_beat == 0.0 && m.find(g1)->start_beat == 4.0,
         "a group already moved right is still clamped as a block (0 / 4 expected, got %g / %g)",
         m.find(g0)->start_beat, m.find(g1)->start_beat);

   // adding to a selection, then deleting just those clips by id
   m.selectIds({g2}, true);
   CHECK(m.selectedCount() == 3, "selectIds with add_to_selection keeps what was lit (%d)",
         m.selectedCount());
   m.removeIds({g2});
   CHECK(m.clips.size() == 2 && m.find(g2) == nullptr, "removeIds dropped exactly that clip");
   m.selectIds({}, false);
   CHECK(m.selectedCount() == 0, "selectIds with an empty list clears the selection");
}

// ------------------------------------------------- cut at the cursor / stretch
static void testClipCutAndStretch() {
   std::printf("[clip cut and stretch]\n");

   // a 4 beat pattern: hits on the quarter notes, the last one at 3.0
   MidiData src;
   src.division = 9600;
   src.bpm      = 120.0;
   for (int i = 0; i < 4; ++i)
      src.notes.push_back(Note{double(i) * 9600.0, 4800.0, 36 + i, 100, 9});
   CHECK(std::abs(src.musicalLengthBeats() - 4.0) < 1e-9, "the source is 4 beats long (%g)",
         src.musicalLengthBeats());

   Arrangement a;
   const uint64_t c0 = a.addClip(L"p.mid", L"Pattern", 0.0, 4.0);
   a.find(c0)->selected = true;
   CHECK(a.onlySelected() != nullptr && a.onlySelected()->id == c0,
         "onlySelected finds the single lit clip");

   // cutting needs the cursor strictly inside the clip
   CHECK(!a.canSplit(c0, -1.0, 4.0), "a cursor before the clip cannot cut it");
   CHECK(!a.canSplit(c0, 0.0, 4.0), "a cursor on its left edge cannot cut it");
   CHECK(!a.canSplit(c0, 4.0, 4.0), "a cursor on its right edge cannot cut it");
   CHECK(a.canSplit(c0, 1.5, 4.0), "a cursor inside it can cut it");

   a.clearSelection();
   CHECK(a.onlySelected() == nullptr, "onlySelected is null with an empty selection");
   a.addClip(L"q.mid", L"Other", 20.0, 4.0);
   a.selectAll();
   CHECK(a.onlySelected() == nullptr, "onlySelected is null when several clips are lit");

   // the cut itself: two clips, and the right one continues the source
   Arrangement b;
   const uint64_t one = b.addClip(L"p.mid", L"Pattern", 0.0, 4.0);
   b.find(one)->selected = true;
   const uint64_t two = b.splitAt(one, 1.5, 4.0);
   CHECK(two != 0, "splitAt made a second clip");
   CHECK(b.clips.size() == 2, "the arrangement holds %zu clips after the cut", b.clips.size());
   if (b.clips.size() == 2) {
      const Clip &left  = *b.find(one);
      const Clip &right = *b.find(two);
      CHECK(std::abs(left.start_beat - 0.0) < 1e-9 && std::abs(left.length_beats - 1.5) < 1e-9
                && left.src_offset_beats == 0.0,
            "the left half keeps its place and its start of the source (%g .. %g, offset %g)",
            left.start_beat, left.length_beats, left.src_offset_beats);
      CHECK(std::abs(right.start_beat - 1.5) < 1e-9 && std::abs(right.length_beats - 2.5) < 1e-9
                && std::abs(right.src_offset_beats - 1.5) < 1e-9,
            "the right half continues the source (start %g, len %g, offset %g)", right.start_beat,
            right.length_beats, right.src_offset_beats);
      CHECK(right.selected && !left.selected, "the new half is the selected one");
      CHECK(right.rgba == left.rgba && right.path == left.path, "the halves share colour and source");
      CHECK(two != one, "the new clip got a fresh id");
   }

   // the notes each half plays: the cut is heard, not just drawn
   std::vector<double> left_hits, right_hits;
   forEachNoteInClipWindow(src, 0.0, 1.5, true, [&](double t, const Note &) { left_hits.push_back(t); });
   forEachNoteInClipWindow(src, 1.5, 2.5, true, [&](double t, const Note &) { right_hits.push_back(t); });
   CHECK(left_hits.size() == 2, "the left half plays %d hit(s) (2 expected)", int(left_hits.size()));
   CHECK(right_hits.size() == 2, "the right half plays %d hit(s) (2 expected)", int(right_hits.size()));
   bool right_shifted = right_hits.size() == 2;
   if (right_hits.size() == 2)
      right_shifted = std::abs(right_hits[0] - 0.5) < 1e-9 && std::abs(right_hits[1] - 1.5) < 1e-9;
   CHECK(right_shifted, "the hits of the right half start where its source does");

   // stretching to the left: the right end stays, the source slides back, and the
   // pattern wraps so the content loops under the grown clip
   Arrangement s;
   const uint64_t g = s.addClip(L"p.mid", L"Pattern", 4.0, 4.0);
   CHECK(std::abs(s.find(g)->endBeat(4.0) - 8.0) < 1e-9, "the clip ends at beat 8 (%g)",
         s.find(g)->endBeat(4.0));
   CHECK(s.stretchLeft(g, 1.0, 4.0, true), "stretchLeft accepted the wider clip");
   CHECK(std::abs(s.find(g)->start_beat - 1.0) < 1e-9 && std::abs(s.find(g)->length_beats - 7.0) < 1e-9
             && std::abs(s.find(g)->src_offset_beats + 3.0) < 1e-9,
         "left stretch: start %g, len %g, offset %g", s.find(g)->start_beat, s.find(g)->length_beats,
         s.find(g)->src_offset_beats);
   CHECK(std::abs(s.find(g)->endBeat(4.0) - 8.0) < 1e-9, "the right end did not move (%g)",
         s.find(g)->endBeat(4.0));

   std::vector<double> wrapped;
   forEachNoteInClipWindow(src, s.find(g)->src_offset_beats, s.find(g)->length_beats, true,
                           [&](double t, const Note &) { wrapped.push_back(t); });
   CHECK(wrapped.size() == 7, "the stretched clip loops the pattern (%d hit(s), 7 expected)",
         int(wrapped.size()));
   bool starts_at_end = wrapped.size() == 7;
   for (size_t i = 0; i < wrapped.size() && starts_at_end; ++i)
      if (std::abs(wrapped[i] - double(i)) > 1e-9)
         starts_at_end = false; // the hits land on 0,1,2,... beats
   CHECK(starts_at_end, "the wrap puts the pattern's own hit grid right under the new left end");

   // with repeats off the same stretch cannot invent hits before the source starts
   std::vector<double> nowrap;
   forEachNoteInClipWindow(src, -3.0, 7.0, false, [&](double t, const Note &) { nowrap.push_back(t); });
   CHECK(nowrap.size() == 4, "without repeats the window only covers the source once (%d)",
         int(nowrap.size()));

   // an open clip (length 0) runs from its offset to the end of the source
   Arrangement t2;
   const uint64_t h = t2.addClip(L"p.mid", L"Tail", 0.0, 0.0);
   t2.find(h)->src_offset_beats = 3.0;
   CHECK(std::abs(t2.find(h)->playLen(4.0) - 1.0) < 1e-9, "an open clip runs to the source end (%g)",
         t2.find(h)->playLen(4.0));

   // merging honours the offset: the notes land where the clip says they do
   MergeClip mc;
   mc.src              = &src;
   mc.start_beat       = 1.0;
   mc.length_beats     = 4.0;
   mc.src_offset_beats = 2.0; // two beats of the pattern are skipped
   const MidiData merged = mergeMidi({mc}, 9600, false, false); // no normalize: absolute beats
   CHECK(merged.notes.size() == 2, "the merged file holds the last two hits of the pattern (%zu)",
         merged.notes.size());
   bool at_right_place = merged.notes.size() == 2;
   if (at_right_place)
      at_right_place = std::abs(merged.notes[0].tick - 1.0 * 9600.0) < 1e-6
                       && std::abs(merged.notes[1].tick - 2.0 * 9600.0) < 1e-6;
   CHECK(at_right_place, "the cut clip's notes land at its arrange position");

   // ---- the right edge pulled past the source: the pattern repeats, blank never ----
   // Growing a clip at its right end beyond the length of its source must not leave
   // the extra part empty: the very same content is laid under it again. The ARRANGE
   // painting walks this same window, so what is drawn is what is heard.
   Arrangement t3;
   const uint64_t loop_id = t3.addClip(L"p.mid", L"Looped", 0.0, 4.0);
   CHECK(t3.stretchRight(loop_id, 12.0, 4.0, true), "the right edge can be pulled past the source");
   const Clip *looped = t3.find(loop_id);
   CHECK(looped && std::abs(looped->length_beats - 12.0) < 1e-9, "the clip became %.2f beats long",
         looped ? looped->length_beats : -1.0);

   MergeClip lc;
   lc.src              = &src;
   lc.start_beat       = looped ? looped->start_beat : 0.0;
   lc.length_beats     = looped ? looped->length_beats : 0.0;
   lc.src_offset_beats = looped ? looped->src_offset_beats : 0.0;
   const MidiData three = mergeMidi({lc}, 9600, true, true);
   CHECK(three.notes.size() == src.notes.size() * 3,
         "a clip three times its source plays it three times (%d hits over %zu notes)",
         int(src.notes.size()), three.notes.size());
   const MidiData once = mergeMidi({lc}, 9600, true, false);
   CHECK(once.notes.size() == src.notes.size(), "with \"trim only\" the same clip plays it once (%zu)",
         once.notes.size());

   std::vector<double> drawn;
   forEachNoteInClipWindow(src, looped ? looped->src_offset_beats : 0.0, looped ? looped->length_beats : 0.0,
                           true, [&](double, const Note &) { drawn.push_back(0.0); });
   CHECK(drawn.size() == src.notes.size() * 3, "the clip's own drawing walks %d hit(s)", int(drawn.size()));
}

// ------------------------------------------------------- the notes of a clip
// Notes belong to the arrange item, in memory: the library file is read-only and
// every clip is its own data. A cut hands each half a separate copy, and nothing
// of this is written to the project state.
static void testClipNoteData() {
   std::printf("\n[clip note data]\n");

   Arrangement a;
   const uint64_t one = a.addClip(L"\\lib\\Variation_01.mid", L"Variation 01", 0.0, 8.0);
   const uint64_t two = a.addClip(L"\\lib\\Variation_01.mid", L"Variation 01", 8.0, 8.0);
   Clip          *c1  = a.find(one);
   Clip          *c2  = a.find(two);
   CHECK(c1 && c2, "two clips of one library file were placed (%zu clips)", a.clips.size());
   if (!c1 || !c2)
      return;
   CHECK(!c1->edited() && !c2->edited(), "both start out playing the library file (no own notes)");
   CHECK(c1->path == c2->path, "they do come from the same file ('%ls')", c1->path.c_str());

   // the first clip gets its own notes: the second one is untouched by that
   c1->notes          = std::make_shared<MidiData>();
   c1->notes->division = 9600;
   c1->notes->notes.push_back(Note{0.0, 4800.0, 36, 100, 9});
   c1->notes->notes.push_back(Note{4800.0, 4800.0, 38, 110, 9});
   CHECK(c1->edited() && !c2->edited(),
         "editing one clip gives only that clip its own note data (%d / %d)", c1->edited() ? 1 : 0,
         c2->edited() ? 1 : 0);

   // changing those notes later cannot reach the other clip either
   std::shared_ptr<MidiData> kept_by_c1 = c1->notes;
   c1->notes->notes[0].key              = 50;
   CHECK(!c2->notes, "the other clip still has no notes of its own to be changed");
   CHECK(kept_by_c1->notes.size() == 2 && kept_by_c1->notes[0].key == 50,
         "the clip's own copy is what changed (%zu notes, key %d)", kept_by_c1->notes.size(),
         kept_by_c1->notes[0].key);

   // a cut hands **each half** a copy of its own
   const uint64_t three = a.splitAt(one, 3.0, 8.0);
   Clip          *left  = a.find(one);
   Clip          *right = a.find(three);
   CHECK(three != 0 && left && right, "the cut made a second item out of the first");
   if (left && right) {
      CHECK(left->edited() && right->edited(), "both halves carry note data");
      CHECK(left->notes.get() != right->notes.get(), "and they are **separate** copies");
      const size_t right_before = right->notes ? right->notes->notes.size() : 0;
      if (left->notes)
         left->notes->notes.clear();
      CHECK(right->notes && right->notes->notes.size() == right_before,
            "emptying the left half leaves the right half alone (%zu notes there)", right_before);
   }

   // "+ copy": an item placed a second time from the one on screen is separate data
   // (the pointers into the clip list go away when the new item is appended, so the
   // values of the source item are taken first)
   const std::wstring        src_path  = left->path;
   const double              src_len   = left->length_beats;
   const double              src_off   = left->src_offset_beats;
   const uint64_t            src_id    = left->id;
   const std::shared_ptr<MidiData> src_notes = left->notes;
   const uint64_t four = a.addClipLike(*left, 40.0);
   Clip          *copy = a.find(four);
   Clip          *orig = a.find(src_id);
   CHECK(copy != nullptr && orig != nullptr, "a copy of that item was placed (new id %llu)",
         static_cast<unsigned long long>(four));
   if (copy && orig) {
      CHECK(copy->path == src_path && std::abs(copy->start_beat - 40.0) < 1e-9
                && std::abs(copy->length_beats - src_len) < 1e-9
                && std::abs(copy->src_offset_beats - src_off) < 1e-9,
            "the copy plays the same window of the same file (start %.2f, len %.2f, offset %.2f)",
            copy->start_beat, copy->length_beats, copy->src_offset_beats);
      CHECK(copy->edited() && copy->notes.get() != src_notes.get(),
            "the copy got note data of its own, not the same object");
      const size_t copy_before = copy->notes ? copy->notes->notes.size() : 0;
      if (orig->notes)
         orig->notes->notes.push_back(Note{0.0, 2400.0, 42, 90, 9});
      CHECK(copy->notes && copy->notes->notes.size() == copy_before,
            "a note added to the item it was copied from leaves the copy alone (%zu notes there)",
            copy->notes ? copy->notes->notes.size() : 0);
   }
   if (Clip *plain = a.find(two)) {
      const uint64_t five = a.addClipLike(*plain, 60.0);
      Clip          *c5   = a.find(five);
      CHECK(c5 && !c5->edited(),
            "a copy of an item that never was edited still plays the library file (no own notes)");
   }
   // none of this travels with the project: a saved and reloaded arrangement has
   // clips that play the library file again
   PluginState st;
   st.arrangement = a;
   BinWriter   w;
   writePluginState(st, w);
   PluginState back;
   BinReader   r(w.data().data(), w.data().size());
   CHECK(readPluginState(back, r), "the arrangement with edited clips round-trips");
   CHECK(back.arrangement.clips.size() == a.clips.size(), "every clip came back (%zu)",
         back.arrangement.clips.size());
   bool any = false;
   for (const Clip &c : back.arrangement.clips)
      if (c.edited())
         any = true;
   CHECK(!any, "no clip note data is stored in the project - it is memory only, and the way to keep it "
               "is EXPORT / DRAG / COPY");
   bool offset_survived = false;
   for (const Clip &c : back.arrangement.clips)
      if (std::abs(c.src_offset_beats - 3.0) < 1e-9) // the right half of the cut above
         offset_survived = true;
   CHECK(offset_survived, "the geometry of a cut (its source offset) does travel with the project");
}

// ---------------------------------------------------------------- note map
static void testNoteMap() {
   std::printf("[note map]\n");

   NoteMap map;
   CHECK(map.empty() && !map.active(), "a fresh map is empty and inactive");
   CHECK(map.addRule(36, 38) == 0, "the first rule lands at index 0");
   CHECK(map.addRule(36, 40) == 0, "the same source key replaces the rule, no duplicate");
   CHECK(map.rules[0].to == 40, "the replacement took the new target (%d)", map.rules[0].to);
   CHECK(map.addRule(36, 36) == -1, "a rule mapping a key onto itself is refused");
   CHECK(map.addRule(42, 44) == 1, "the second rule gets index 1");
   CHECK(map.count() == 2 && map.enabledCount() == 2, "two rules, both on");

   // the mapping itself: only the first enabled rule for a key counts, the rest
   // of the keyboard is untouched
   CHECK(map.remap(36) == 40, "36 -> 40 (got %d)", map.remap(36));
   CHECK(map.remap(42) == 44, "42 -> 44");
   CHECK(map.remap(50) == 50, "an unmapped key stays where it is");
   CHECK(map.toggleEnabled(1) && map.enabledCount() == 1, "a rule can be switched off");
   CHECK(map.remap(42) == 42, "a disabled rule does not remap (%d)", map.remap(42));
   CHECK(map.toggleEnabled(1) && map.enabledCount() == 2, "and back on again");

   // - / + of the buttons, clamped to the MIDI range
   CHECK(map.shiftTarget(0, 2) && map.rules[0].to == 42, "shiftTarget moved the target (%d)",
         map.rules[0].to);
   CHECK(map.shiftSource(0, -12) && map.rules[0].from == 24, "shiftSource moved the source down an octave");
   CHECK(map.shiftSource(0, -40) && map.rules[0].from == 0, "the source never leaves 0..127 (%d)",
         map.rules[0].from);
   CHECK(map.shiftTarget(0, 400) && map.rules[0].to == 127, "the target never leaves 0..127 (%d)",
         map.rules[0].to);

   // applied to the notes of a parsed file
   MidiData md;
   md.division = 480;
   md.notes.push_back(Note{0, 120, 36, 100, 0});
   md.notes.push_back(Note{240, 120, 42, 90, 0});
   md.notes.push_back(Note{480, 120, 50, 80, 0});
   md.sortNotes();
   NoteMap clean;
   clean.addRule(36, 38);
   clean.addRule(42, 44);
   clean.apply(md);
   CHECK(md.notes[0].key == 38 && md.notes[1].key == 44 && md.notes[2].key == 50,
         "apply() rewrote the keys (38 / 44 / 50 expected, got %d / %d / %d)", md.notes[0].key,
         md.notes[1].key, md.notes[2].key);
   CHECK(md.notes[0].tick == 0 && md.notes[2].tick == 480, "the ticks are untouched by a map");

   // the read-out of the toolbar: the first rules by name, the rest counted
   NoteMap shown;
   shown.addRule(36, 38); // C2 -> D2
   shown.addRule(42, 46); // F#2 -> A#2
   CHECK(shown.describe(1) == L"C2->D2 (+1)", "describe(1) = '%ls'", shown.describe(1).c_str());
   CHECK(shown.describe(4) == L"C2->D2, F#2->A#2", "describe(4) = '%ls'", shown.describe(4).c_str());
   shown.toggleEnabled(1);
   CHECK(shown.describe(4) == L"C2->D2", "a disabled rule is not described ('%ls')",
         shown.describe(4).c_str());
   CHECK(midiKeyName(60) == L"C4" && midiKeyName(36) == L"C2" && midiKeyName(127) == L"G9",
         "key names (C4 / C2 / G9 expected, got %ls / %ls / %ls)", midiKeyName(60).c_str(),
         midiKeyName(36).c_str(), midiKeyName(127).c_str());

   // removing rules
   CHECK(map.removeRule(1) && map.count() == 1, "removeRule dropped a rule");
   CHECK(!map.removeRule(9), "removing a rule that is not there is refused");
   map.clear();
   CHECK(map.empty(), "clear() empties the table");
}

// ------------------------------------------------------- placed clip length
// The library patterns stop a hair before the bar line they belong to: the last
// hit is on the line, its note-off is not. Placement used to take that literal
// length, so a clip came out slightly too short and a repeated clip drifted off
// the grid. musicalLengthBeats() rounds the length up to the bar it nearly
// reaches, and only that much.
static void testMusicalLength() {
   std::printf("[clip length]\n");

   auto song = [](int division, int num, int denom, double len_beats) {
      MidiData m;
      m.division    = division;
      m.tsig_num    = num;
      m.tsig_denom  = denom;
      m.has_tsig    = true;
      m.bpm         = 100.0;
      const double  end = len_beats * double(division);
      Note head{};
      head.tick = 0.0;
      head.dur  = 480.0;
      head.key  = 36;
      head.vel  = 100;
      m.notes.push_back(head);
      Note tail{};
      tail.tick = end - 100.0;
      tail.dur  = 100.0;
      tail.key  = 38;
      tail.vel  = 110;
      m.notes.push_back(tail);
      return m;
   };

   // eight bars of 4/4 whose last note-off sits at 31.617708 beats
   const MidiData a = song(9600, 4, 4, 31.617708333);
   CHECK(std::fabs(a.lengthBeats() - 31.617708333) < 1e-4, "the raw length is %.6f beats", a.lengthBeats());
   CHECK(std::fabs(a.musicalLengthBeats() - 32.0) < 1e-9, "the clip is eight bars (%.2f beats)",
         a.musicalLengthBeats());

   // whole already: untouched
   const MidiData b = song(9600, 4, 4, 32.0);
   CHECK(std::fabs(b.musicalLengthBeats() - 32.0) < 1e-9, "an exact eight bars stays exact (%.2f)",
         b.musicalLengthBeats());

   // a two beat fill in 4/4 is NOT grown into a bar
   const MidiData c = song(9600, 4, 4, 2.0);
   CHECK(std::fabs(c.musicalLengthBeats() - 2.0) < 1e-9, "a two beat fill stays two beats (%.2f)",
         c.musicalLengthBeats());

   // 6/8: the bar is three beats, so the tolerance follows the bar
   const MidiData d = song(9600, 6, 8, 20.7);
   CHECK(std::fabs(d.beatsPerBar() - 3.0) < 1e-9, "six eight is %.2f beats per bar", d.beatsPerBar());
   CHECK(std::fabs(d.musicalLengthBeats() - 21.0) < 1e-9, "20.70 beats in 6/8 becomes seven bars (%.2f)",
         d.musicalLengthBeats());

   // a tail longer than the bar tolerance is left alone
   const MidiData e = song(9600, 4, 4, 6.4);
   CHECK(std::fabs(e.musicalLengthBeats() - 6.4) < 1e-6, "6.40 beats is no bar short, so it stays (%.2f)",
         e.musicalLengthBeats());

   // but a short rest at the end of a beat is closed up
   const MidiData f = song(9600, 4, 4, 6.7);
   CHECK(std::fabs(f.musicalLengthBeats() - 7.0) < 1e-9, "6.70 beats closes up to 7.00 (%.2f)",
         f.musicalLengthBeats());

   // the empty song has no length at all
   MidiData empty;
   empty.division = 9600;
   CHECK(empty.lengthBeats() == 0.0 && empty.musicalLengthBeats() == 0.0, "an empty song has no length");

   // A clip twice as long as its source repeats it - and the repeat has to start
   // on the bar line, not at 31.6177 beats.
   std::vector<MergeClip> one(1);
   one[0].src          = &a;
   one[0].start_beat   = 0.0;
   one[0].length_beats = 64.0;
   const MidiData doubled = mergeMidi(one, 9600, true, true);
   bool at_bar = false, at_drift = false;
   for (const Note &n : doubled.notes) {
      if (std::fabs(n.tick - 32.0 * 9600.0) < 1.0)
         at_bar = true;
      if (std::fabs(n.tick - 31.617708333 * 9600.0) < 1.0)
         at_drift = true;
   }
   CHECK(at_bar && !at_drift, "a repeated clip starts on the bar line, not at %.4f (%d notes)",
         31.617708333, int(doubled.notes.size()));
   CHECK(doubled.notes.size() == a.notes.size() * 2, "the source was taken twice (%zu notes)",
         doubled.notes.size());

   // and every library file: never shorter than the notes, never a bar out
   if (!g_files.empty()) {
      int  checked = 0, grown = 0, bad = 0;
      for (const auto &path : g_files) {
         MidiData m;
         if (!parseMidiFile(path, m) || m.notes.empty())
            continue;
         const double raw  = m.lengthBeats();
         const double got  = m.musicalLengthBeats();
         const double bar  = std::max(1.0, m.beatsPerBar());
         const double tol  = std::max(1.0, 0.25 * bar);
         ++checked;
         if (got > raw + 1e-9)
            ++grown;
         if (got < raw - 1e-9 || got - raw > tol + 1e-9)
            ++bad;
         if (checked >= 400)
            break;
      }
      CHECK(checked > 40, "%d library files measured", checked);
      CHECK(bad == 0, "%d of %d files got a length outside the bar tolerance", bad, checked);
      CHECK(grown > 10, "%d of %d library patterns really do end before their bar line", grown, checked);
   }
}

// ------------------------------------------- typed keys, many rules, presets
static void testNoteMapEdit() {
   std::printf("[note map edit]\n");

   // typed keys: a plain number, or the name midiKeyName prints (60 = C4, 21 = A0)
   CHECK(parseMidiKey(L"36") == 36, "'36' reads as 36");
   CHECK(parseMidiKey(L" C4 ") == 60, "'C4' reads as 60 (%d)", parseMidiKey(L" C4 "));
   CHECK(parseMidiKey(L"c4") == 60, "the case does not matter");
   CHECK(parseMidiKey(L"F#2") == 42, "'F#2' reads as 42 (%d)", parseMidiKey(L"F#2"));
   CHECK(parseMidiKey(L"Gb3") == 54, "'Gb3' reads as 54 (%d)", parseMidiKey(L"Gb3"));
   CHECK(parseMidiKey(L"A#0") == 22, "'A#0' reads as 22 (%d)", parseMidiKey(L"A#0"));
   CHECK(parseMidiKey(midiKeyName(20)) == 20, "'G#0' (the name we print for 20) reads back (%d)",
         parseMidiKey(midiKeyName(20)));
   CHECK(parseMidiKey(L"C-1") == 0, "'C-1' reads as key 0 (%d)", parseMidiKey(L"C-1"));
   CHECK(parseMidiKey(L"A0") == 21, "'A0' reads as 21");
   CHECK(parseMidiKey(L"C") < 0, "a name without an octave is refused");
   CHECK(parseMidiKey(L"300") < 0, "a number out of range is refused");
   CHECK(parseMidiKey(L"XY") < 0, "junk is refused");
   bool round_trip = true;
   for (int k = 0; k < 128; ++k)
      if (parseMidiKey(midiKeyName(k)) != k)
         round_trip = false;
   CHECK(round_trip, "every name the table prints can be typed back in");

   // more than one rule at a time: "+ rule" has to find a free source key
   NoteMap         m;
   std::vector<int> sources;
   for (int n = 0; n < 5; ++n) {
      const int src   = m.firstFreeSourceKey(36);
      const int dst   = m.suggestedTarget(src);
      const int index = m.addRule(src, dst);
      CHECK(index >= 0, "rule %d was added at index %d", n, index);
      CHECK(src >= 0 && dst >= 0 && src != dst, "rule %d: %d -> %d has to differ", n, src, dst);
      bool fresh = true;
      for (int s : sources)
         if (s == src)
            fresh = false;
      CHECK(fresh, "rule %d uses a source key no other rule has (%d)", n, src);
      sources.push_back(src);
   }
   CHECK(m.count() == 5, "five rules are registered at once (%d)", m.count());
   CHECK(m.enabledCount() == 5, "a new rule starts switched on (%d on)", m.enabledCount());
   CHECK(m.firstFreeSourceKey(36) != sources[0], "the free key moves on after each rule");

   // typing new keys into a rule that exists
   CHECK(m.setRuleKeys(4, 21, 22), "rule 4 can be re-typed to A0 -> A#0");
   CHECK(m.rules[4].from == 21 && m.rules[4].to == 22, "the typed keys took effect");
   CHECK(!m.setRuleKeys(4, 21, 21), "source and target have to differ");
   CHECK(!m.setRuleKeys(4, 36, 40), "a source another rule owns is refused");
   CHECK(!m.setRuleKeys(4, 128, 129), "a key outside 0..127 is refused");

   // the text form of a preset and reading it back
   m.setEnabled(1, false);
   const std::wstring text = noteMapPresetText(L"SD3 pads", m);
   CHECK(text.find(L"name=SD3 pads") != std::wstring::npos, "the preset names itself");
   NoteMap     back;
   std::wstring name;
   CHECK(parseNoteMapPresetText(text, back, name), "the preset text parses");
   CHECK(name == L"SD3 pads", "the name came back ('%ls')", name.c_str());
   CHECK(back.count() == m.count(), "%d rules came back", back.count());
   CHECK(!back.rules[1].enabled, "a rule that was off is off again");
   bool same = back.count() == m.count();
   for (size_t i = 0; i < back.rules.size() && same; ++i)
      if (back.rules[i].from != m.rules[i].from || back.rules[i].to != m.rules[i].to)
         same = false;
   CHECK(same, "the rules survived the text round trip");

   // a preset a human typed by hand: names, numbers, `= off`, comments
   NoteMap      hand;
   std::wstring hand_name;
   CHECK(parseNoteMapPresetText(L"# note map preset\nname=my kit\nC4 -> D4\n42 = 44 off\n"
                                L"# comment\n\n",
                                hand, hand_name),
         "a hand written preset parses (%d rules)", hand.count());
   CHECK(hand_name == L"my kit", "its name was taken ('%ls')", hand_name.c_str());
   CHECK(hand.count() == 2 && hand.rules[0].from == 60 && hand.rules[0].to == 62,
         "the typed names were understood (60 -> 62, got %d -> %d)", hand.rules[0].from,
         hand.rules[0].to);
   CHECK(hand.rules[1].from == 42 && hand.rules[1].to == 44 && !hand.rules[1].enabled,
         "the 'off' state was understood");
   NoteMap     junk;
   std::wstring junk_name;
   CHECK(!parseNoteMapPresetText(L"this is not a preset at all\n", junk, junk_name),
         "an unrelated file is refused");

   // the preset files on disk
   wchar_t tmp[MAX_PATH] = {0};
   GetTempPathW(MAX_PATH, tmp);
   const std::wstring dir = std::wstring(tmp) + L"tmselftest_presets";
   CreateDirectoryW(dir.c_str(), nullptr);

   std::wstring err;
   CHECK(saveNoteMapPresetTo(dir, L"SD3 pads", m, &err), "the preset was saved (%ls)", err.c_str());
   CHECK(saveNoteMapPresetTo(dir, L"weird/name:two", NoteMap(), &err),
         "an illegal name is cleaned and still saved (%ls)", err.c_str());
   // a name with spaces is kept as it is (the file name may hold them), only the
   // characters Windows refuses and the outer padding are cleaned away
   CHECK(sanitizeMapPresetName(L"SD3  snare  kit ") == L"SD3 snare kit",
         "spaces inside a preset name are kept, runs collapse (got \"%ls\")",
         sanitizeMapPresetName(L"SD3  snare  kit ").c_str());
   CHECK(sanitizeMapPresetName(L"  ...  ") == L"map", "a name with nothing in it falls back to \"map\"");
   CHECK(saveNoteMapPresetTo(dir, L"SD3  snare  kit ", m, &err),
         "a name with spaces saves without complaint (%ls)", err.c_str());
   {
      NoteMap spaced;
      CHECK(loadNoteMapPresetFrom(dir, L"SD3 snare kit", spaced, &err),
            "the same name with the runs collapsed loads again (%ls)", err.c_str());
      CHECK(spaced.count() == m.count(), "the preset with spaces in its name carries %d rules",
            spaced.count());
   }
   const std::vector<std::wstring> list = listNoteMapPresetsIn(dir);
   CHECK(list.size() == 3, "%zu presets are listed in the folder", list.size());
   bool named = false;
   for (const auto &p : list)
      if (p.find(L"SD3") != std::wstring::npos)
         named = true;
   CHECK(named, "the saved name shows up in the list");

   NoteMap loaded;
   CHECK(loadNoteMapPresetFrom(dir, L"SD3 pads", loaded, &err), "the preset loads again (%ls)",
         err.c_str());
   CHECK(loaded.count() == m.count() && loaded.remap(21) == m.remap(21),
         "the loaded preset maps the same keys");
   CHECK(!loadNoteMapPresetFrom(dir, L"not there", loaded, &err) && !err.empty(),
         "a preset that is not there is refused with a reason");
   CHECK(deleteNoteMapPresetIn(dir, L"SD3 pads", &err), "the preset can be deleted");
   CHECK(!loadNoteMapPresetFrom(dir, L"SD3 pads", loaded, &err), "after deleting it is gone");
   for (const auto &p : listNoteMapPresetsIn(dir))
      deleteNoteMapPresetIn(dir, p, &err);
   RemoveDirectoryW(dir.c_str());

   // ---- the map that ships with the plug-in --------------------------------
   // The text is inside the library, so a first start has something to write out; the file
   // it produces is an ordinary preset, and a file that is there is never stepped on.
   CHECK(kFactoryNoteMapCount >= 1, "%d map preset(s) come with the plug-in", kFactoryNoteMapCount);
   const std::wstring factory = factoryNoteMapName(0);
   CHECK(!factory.empty(), "the built-in map has a name ('%ls')", factory.c_str());
   {
      NoteMap      built;
      std::wstring built_name;
      CHECK(parseNoteMapPresetText(factoryNoteMapText(0), built, built_name),
            "the built-in map text parses (%d rules)", built.count());
      CHECK(built.count() == 103, "the built-in map carries %d key pair(s)", built.count());
      CHECK(built.rules.front().from == 127, "its first rule takes the highest key (%d)",
            built.rules.front().from);
      CHECK(built.remap(60) == 46, "the built-in map lays C4 (60) onto Bb2 (46), got %d", built.remap(60));
      CHECK(built.remap(36) == 36, "a key the map leaves alone stays (36 -> %d)", built.remap(36));
   }
   {
      const std::wstring fdir = std::wstring(tmp) + L"tmselftest_factory_maps";
      CreateDirectoryW(fdir.c_str(), nullptr);
      std::wstring ferr;
      CHECK(ensureFactoryNoteMapPresets(fdir, &ferr), "the built-in map was written out (%ls)",
            ferr.empty() ? L"ok" : ferr.c_str());
      CHECK(listNoteMapPresetsIn(fdir).size() == size_t(kFactoryNoteMapCount),
            "and it stands in the folder with the other presets");
      NoteMap written_out;
      CHECK(loadNoteMapPresetFrom(fdir, factory, written_out, &ferr), "the written map reads back (%ls)",
            ferr.empty() ? L"ok" : ferr.c_str());
      CHECK(written_out.count() == 103, "the map on disk carries %d rule(s)", written_out.count());

      // an edited map of that name is the person's own: the next start leaves it be
      NoteMap edited;
      edited.addRule(60, 61);
      CHECK(saveNoteMapPresetTo(fdir, factory, edited, &ferr), "the built-in map was edited (%ls)",
            ferr.empty() ? L"ok" : ferr.c_str());
      CHECK(ensureFactoryNoteMapPresets(fdir, &ferr), "a second start changes nothing (%ls)",
            ferr.empty() ? L"ok" : ferr.c_str());
      NoteMap kept;
      CHECK(loadNoteMapPresetFrom(fdir, factory, kept, &ferr) && kept.count() == 1,
            "the edited map stayed as it was (%d rules)", kept.count());

      // a deleted one comes back with the next start
      CHECK(deleteNoteMapPresetIn(fdir, factory, &ferr), "the built-in map can be removed (%ls)",
            ferr.empty() ? L"ok" : ferr.c_str());
      CHECK(ensureFactoryNoteMapPresets(fdir, &ferr), "and it is written again on the next start (%ls)",
            ferr.empty() ? L"ok" : ferr.c_str());
      CHECK(GetFileAttributesW((fdir + L"\\" + factory + L".tmmap").c_str()) != INVALID_FILE_ATTRIBUTES,
            "the file stands there again");

      for (const std::wstring &p : listNoteMapPresetsIn(fdir))
         deleteNoteMapPresetIn(fdir, p, &ferr);
      RemoveDirectoryW(fdir.c_str());
   }
}

// ---------------------------------------------------- plug-in state blob
static void testPluginState() {
   std::printf("[plug-in state]\n");

   // what a brand new project asks for: the built-in synth stays silent until
   // `AUDIO OUT` is switched on, while a clip longer than its source still repeats
   {
      const PluginState fresh_default;
      CHECK(!fresh_default.audio_out, "a fresh project starts with the built-in synth off");
      CHECK(fresh_default.expand_repeats, "a fresh project repeats a clip longer than its source");
   }

   PluginState a;
   a.root_folder   = L"..\\mididata";
   a.selected_path = L"..\\mididata\\00005@MUSIC_CITY_USA\\Variation_01.mid";
   a.expanded      = {L"..\\mididata", L"..\\mididata\\00005@MUSIC_CITY_USA"};
   a.setColorIndex(3);
   a.preview_level   = 0.42;
   a.preview_loop    = false;
   a.note_out        = false;
   a.expand_repeats  = false;
   a.audio_out       = false; // the built-in synth switched off
   a.preview_bpm     = 168.5; // a pinned preview tempo
   a.export_folder   = L"..\\exports\\日本語"; // where the merged file goes
   a.user_folder     = L"D:\\MIDI\\my own patterns"; // the "USER MIDI" branch of the library
   a.follow_host     = false; // the arrangement does not follow the DAW
   a.note_map.addRule(36, 38);   // C2 -> D2
   a.note_map.addRule(42, 46);   // F#2 -> A#2
   a.note_map.rules[1].enabled = false; // one of the two switched off
   a.map_preset    = L"SD3 kit"; // the preset the table was loaded from
   a.ppq             = 480;
   a.tree_width      = 421.5;
   a.arrange_height  = 311.25;
   a.tree_scroll     = 57.0;
   a.viewer_scroll   = 13.5;
   a.window_width    = 1440.0; // the gui client size in physical pixels
   a.window_height   = 900.0;
   a.arrangement.snap_beats    = 2.0;
   a.arrangement.px_per_beat   = 17.5;
   a.arrangement.view_beat     = 3.25;
   a.arrangement.bpm_fallback  = 97.0;

   const uint64_t id0 = a.arrangement.addClip(L"a.mid", L"Clip A", 0.0, 4.0);
   const uint64_t id1 = a.arrangement.addClip(L"b.mid", L"Clip B", 4.0, 0.0);
   CHECK(id0 != id1, "clip ids must differ");
   a.arrangement.find(id1)->muted = true;
   a.arrangement.find(id0)->rgba  = 0x11223344;

   // version 10: the loop range of the arrange view, the colour scheme, the built-in
   // synth kit and the velocity ratio of one clip
   a.loop_start_beat = 8.5;
   a.loop_end_beat   = 20.25;
   a.loop_active     = true;
   a.theme_name      = L"Warm room";
   a.synth           = SynthPatch::standard();
   a.synth.silence(38);             // D1 plays nothing, whatever the kit's answer is
   a.synth.setSound(36, DRUM_CLAP, 0.45); // C2 plays the clap, quieter
   a.synth.setDefaultSound(DRUM_CLICK);   // 0.15.2: what a key with no row of its own plays
   a.synth.setDefaultLevel(0.55);
   a.synth.gain      = 0.6;
   a.synth.decay     = 1.5;
   a.synth_preset    = L"My kit";
   a.arrangement.find(id0)->vel_scale = 1.5; // this item only, played louder
   a.arrangement.find(id1)->pan_spread = 2.5; // and this item only, heard wider (0.16.3)

   // version 12: the grid the VIEWER's note editor snaps to
   a.roll_snap_on  = false; // this project edits free, without a grid
   a.roll_snap_div = 5;     // 1/32 - the grid it would use if it snapped

   // version 13: the kit's answer above is written with the keys that were silenced on
   // purpose, so a project keeps its own idea of what a bare key sounds like

   BinWriter writer;
   writePluginState(a, writer);
   CHECK(!writer.data().empty(), "the state blob is empty");

   PluginState back;
   BinReader reader(writer.data().data(), writer.data().size());
   CHECK(readPluginState(back, reader), "the state must load");
   CHECK(back.valid, "the loaded state must be flagged valid");
   CHECK(back.root_folder == a.root_folder, "root folder round-trip");
   CHECK(back.selected_path == a.selected_path, "selection round-trip");
   CHECK(back.expanded.size() == 2 && back.expanded[1] == a.expanded[1], "expansion round-trip");
   CHECK(back.ppq == 480, "ppq round-trip (%d)", back.ppq);
   CHECK(back.preview_loop == false && back.note_out == false && back.expand_repeats == false, "flags round-trip");
   CHECK(std::abs(back.preview_level - 0.42) < 1e-9, "level round-trip");
   CHECK(back.color_index == 3 && back.currentColor() == paletteColor(3), "colour round-trip");
   CHECK(back.arrangement.clips.size() == 2, "clips round-trip (%zu)", back.arrangement.clips.size());
   if (back.arrangement.clips.size() == 2) {
      CHECK(back.arrangement.clips[0].id == id0 && back.arrangement.clips[1].id == id1, "clip ids kept");
      CHECK(back.arrangement.clips[1].muted, "muted flag kept");
      CHECK(back.arrangement.clips[0].rgba == 0x11223344, "clip colour kept");
      CHECK(back.arrangement.clips[1].label == L"Clip B", "clip label kept");
      CHECK(std::abs(back.arrangement.clips[1].start_beat - 4.0) < 1e-9, "clip start kept");
   }
   CHECK(std::abs(back.arrangement.px_per_beat - 17.5) < 1e-9, "zoom round-trip");
   CHECK(std::abs(back.tree_width - 421.5) < 1e-9, "layout round-trip");
   CHECK(std::abs(back.arrange_height - 311.25) < 1e-9, "arrange height round-trip");
   CHECK(std::abs(back.tree_scroll - 57.0) < 1e-9, "tree scroll round-trip");
   CHECK(std::abs(back.viewer_scroll - 13.5) < 1e-9, "roll scroll round-trip");
   CHECK(std::abs(back.window_width - 1440.0) < 1e-9 && std::abs(back.window_height - 900.0) < 1e-9,
         "window size round-trip (%.0fx%.0f)", back.window_width, back.window_height);
   CHECK(back.audio_out == false, "the built-in synth switch round-trip");
   CHECK(std::abs(back.preview_bpm - 168.5) < 1e-9, "the preview tempo round-trip (%g)", back.preview_bpm);
   CHECK(back.export_folder == a.export_folder, "the export folder round-trip ('%ls')",
         back.export_folder.c_str());
   CHECK(back.user_folder == a.user_folder, "the user midi folder round-trip ('%ls')", back.user_folder.c_str());
   CHECK(back.follow_host == false, "the host follow switch round-trip");
   CHECK(back.note_map.count() == 2, "the note map round-trip kept %d rule(s)", back.note_map.count());
   if (back.note_map.count() == 2) {
      CHECK(back.note_map.rules[0].from == 36 && back.note_map.rules[0].to == 38
                && back.note_map.rules[0].enabled,
            "the first rule survived enabled");
      CHECK(back.note_map.rules[1].from == 42 && back.note_map.rules[1].to == 46
                && !back.note_map.rules[1].enabled,
            "the second rule survived switched off");
      CHECK(back.note_map.remap(36) == 38 && back.note_map.remap(42) == 42,
            "the loaded map maps what the loaded map says it maps");
   }
   CHECK(back.valid && EZMV_STATE_VERSION == 15, "the state version of this build is 15");
   CHECK(back.map_preset == a.map_preset, "the loaded state remembers the preset ('%ls')",
         back.map_preset.c_str());

   // ---- version 10: the loop range, the scheme, the kit, the velocity ratio
   CHECK(std::abs(back.loop_start_beat - 8.5) < 1e-9 && std::abs(back.loop_end_beat - 20.25) < 1e-9,
         "the loop range round-trip (%.2f .. %.2f)", back.loop_start_beat, back.loop_end_beat);
   CHECK(back.loop_active, "whether the loop range is switched on round-trip");
   CHECK(back.theme_name == a.theme_name, "the colour scheme name round-trip ('%ls')",
         back.theme_name.c_str());
   CHECK(back.synth_preset == a.synth_preset, "the kit name round-trip ('%ls')",
         back.synth_preset.c_str());
   CHECK(back.synth.silenced(38) && back.synth.soundOf(38) == DRUM_NONE,
         "a key the project left silent is still silent (and keeps its row)");
   CHECK(back.synth.soundOf(36) == DRUM_CLAP, "a re-mapped key came back as that sound");
   CHECK(std::abs(back.synth.levelOf(36) - 0.45) < 0.011, "the level of that key came back (%g)",
         back.synth.levelOf(36));
   // version 13: the kit's own answer for a key that was never given one
   CHECK(back.synth.defaultSound() == DRUM_CLICK, "the kit's own answer round-trip (%s)",
         synthSoundLabel(back.synth.defaultSound()));
   CHECK(std::abs(back.synth.defaultLevel() - 0.55) < 0.011, "and its level (%g)",
         back.synth.defaultLevel());
   CHECK(back.synth.soundOf(90) == DRUM_CLICK && std::abs(back.synth.levelOf(90) - 0.55) < 0.011,
         "a key with no row of its own plays that answer at that level");
   CHECK(std::abs(back.synth.gain - 0.6) < 1e-9 && std::abs(back.synth.decay - 1.5) < 1e-9,
         "the kit's gain and length round-trip (%g, %g)", back.synth.gain, back.synth.decay);
   CHECK(back.synth.mappedCount() == a.synth.mappedCount(), "the kit maps %d keys again",
         back.synth.mappedCount());
   if (back.arrangement.clips.size() == 2) {
      CHECK(std::abs(back.arrangement.clips[0].vel_scale - 1.5) < 1e-9,
            "the velocity ratio of the one clip round-trip (%g)",
            back.arrangement.clips[0].vel_scale);
      CHECK(back.arrangement.clips[1].vel_scale == 1.0,
            "a clip nobody turned up keeps the ratio 1.0");
      // version 15: the panning ratio of one item (the VIEWER's own `pan` knob)
      CHECK(std::abs(back.arrangement.clips[1].pan_spread - 2.5) < 1e-9,
            "the panning ratio of the one clip round-trip (%g)",
            back.arrangement.clips[1].pan_spread);
      CHECK(back.arrangement.clips[0].pan_spread == 1.0,
            "a clip nobody widened keeps the kit's own places");
   }
   // ---- version 12: the grid the VIEWER's note editor snaps to -------------
   CHECK(back.roll_snap_on == false, "whether the roll snaps at all round-trip");
   CHECK(back.roll_snap_div == 5, "which grid the roll snaps to round-trip (%d)", back.roll_snap_div);
   CHECK(std::abs(rollSnapBeats(back.roll_snap_div, 4.0) - 0.125) < 1e-12,
         "and the grid means what its name says (%.4f beats per step)",
         rollSnapBeats(back.roll_snap_div, 4.0));
   // an older payload also stamps its version in the u32 right behind the magic
   auto stamp_version = [](std::vector<uint8_t> &bytes, uint32_t v) {
      if (bytes.size() < 8)
         return;
      for (int i = 0; i < 4; ++i)
         bytes[4 + size_t(i)] = uint8_t((v >> (8 * i)) & 0xFF); // the u32 right after the magic
   };

   // Version 10 put its tail behind everything else: the loop range (two doubles and a
   // u8), the scheme and the kit name (two strings), the kit's four ratios (four
   // doubles) and its two 128 entry tables, and the velocity ratio of every clip that
   // has one. Version 11 sits behind that: the user's own MIDI folder (one string) and
   // the shape of every sound of the kit. A test that strips an older tail has to take
   // both of them off first, or it cuts the wrong bytes away.
   auto v11_tail = [](const PluginState &s) {
      const size_t shapes = sizeof(uint32_t)
                            + size_t(SynthPatch::kShapeCount) * (sizeof(uint8_t) + 7 * sizeof(double));
      return sizeof(uint32_t) + utf8FromWide(s.user_folder).size() + shapes;
   };
   // version 12 sits behind all of that: the grid the VIEWER's note editor snaps to (one u8
   // and one i32), and version 13 behind that: the kit's own answer for a key with nothing of
   // its own (two u8) and the keys that were silenced on purpose (128 u8). They are the last
   // things in the payload, so every older tail is measured from in front of them.
   auto v12_tail = [](const PluginState &) { return sizeof(uint8_t) + sizeof(int32_t); };
   auto v13_tail = [](const PluginState &) { return 2 * sizeof(uint8_t) + 128 * sizeof(uint8_t); };
   // version 14 sits behind version 13: the list of one's own MIDI folders - a count, and the
   // path plus the branch name of every one of them.
   auto v14_tail = [](const PluginState &s) {
      size_t n = sizeof(uint32_t);
      for (const UserFolder &u : s.userFolderList())
         n += sizeof(uint32_t) + utf8FromWide(u.path).size() + sizeof(uint32_t)
            + utf8FromWide(u.name).size();
      return n;
   };
   // version 15 sits behind version 14: the panning ratio of every clip that has one - a
   // count and, for each of them, the clip id and the ratio.
   auto v15_tail = [](const PluginState &s) {
      size_t pans = 0;
      for (const Clip &c : s.arrangement.clips)
         if (c.pan_spread != 1.0)
            ++pans;
      return sizeof(uint32_t) + pans * (sizeof(uint64_t) + sizeof(double));
   };
   auto v10_tail = [](const PluginState &s) {
      size_t n = 2 * sizeof(double) + 1 + 4 * sizeof(double) + 2 * 128;
      const std::string scheme = utf8FromWide(s.theme_name);
      const std::string kit    = utf8FromWide(s.synth_preset);
      n += sizeof(uint32_t) + scheme.size() + sizeof(uint32_t) + kit.size();
      size_t scales = 0;
      for (const Clip &c : s.arrangement.clips)
         if (c.vel_scale != 1.0)
            ++scales;
      n += sizeof(uint32_t) + scales * (sizeof(uint64_t) + sizeof(double));
      return n;
   };
   auto strip_v10_tail = [&v10_tail, &v11_tail, &v12_tail, &v13_tail, &v14_tail,
                          &v15_tail](std::vector<uint8_t> &bytes, const PluginState &s) {
      const size_t n =
          v15_tail(s) + v14_tail(s) + v13_tail(s) + v12_tail(s) + v11_tail(s) + v10_tail(s);
      if (bytes.size() > n)
         bytes.resize(bytes.size() - n);
   };


   {
      // a payload written by an older build (v9) has no tail for any of this, and the
      // defaults of a fresh project stand in: no loop, "Default", the standard kit
      std::vector<uint8_t> older = writer.data();
      stamp_version(older, 9);
      PluginState from_v9;
      BinReader   v9_reader(older.data(), older.size());
      CHECK(readPluginState(from_v9, v9_reader), "a v9 payload still loads");
      CHECK(from_v9.valid, "and it is flagged valid");
      CHECK(!from_v9.loop_active, "a v9 project has no loop range switched on");
      CHECK(from_v9.theme_name == L"Default", "a v9 project gets the \"Default\" scheme ('%ls')",
            from_v9.theme_name.c_str());
      CHECK(from_v9.synth == SynthPatch::standard(), "a v9 project gets the standard kit");
      CHECK(from_v9.synth_preset == L"Standard", "and it is named \"Standard\" ('%ls')",
            from_v9.synth_preset.c_str());
      bool every_plain = true;
      for (const Clip &c : from_v9.arrangement.clips)
         if (c.vel_scale != 1.0)
            every_plain = false;
      CHECK(every_plain, "a v9 project plays every clip at the strength its file gives");
      CHECK(from_v9.user_folder.empty(), "and a v9 project names no user midi folder");
   }
   {
      // version 10 carries everything of this build but the last string, the user's own
      // MIDI folder: a payload that stops there loads, with no branch set
      std::vector<uint8_t> v10 = writer.data();
      v10.resize(v10.size() - v15_tail(a) - v14_tail(a) - v13_tail(a) - v12_tail(a) - v11_tail(a)); // the last tails go away
      stamp_version(v10, 10);
      PluginState    from_v10;
      BinReader      v10_reader(v10.data(), v10.size());
      CHECK(readPluginState(from_v10, v10_reader), "a v10 payload without the user folder still loads");
      CHECK(from_v10.valid && from_v10.user_folder.empty(), "and names no user folder ('%ls')",
            from_v10.user_folder.c_str());
      CHECK(from_v10.theme_name == a.theme_name && std::abs(from_v10.loop_end_beat - a.loop_end_beat) < 1e-9,
            "while everything version 10 itself knows is kept ('%ls', %.2f)", from_v10.theme_name.c_str(),
            from_v10.loop_end_beat);
      CHECK(from_v10.roll_snap_on && from_v10.roll_snap_div == 3,
            "and a v10 project gets this build's note grid (on, %d)", from_v10.roll_snap_div);
   }
   {
      // version 14 wrote no tail for the panning of an item: such a payload has to load, and
      // every item of it plays exactly where the kit puts its sounds.
      std::vector<uint8_t> v14 = writer.data();
      v14.resize(v14.size() - v15_tail(a));
      stamp_version(v14, 14);
      PluginState    from_v14;
      BinReader      v14_reader(v14.data(), v14.size());
      CHECK(readPluginState(from_v14, v14_reader), "a payload without the version 15 tail loads");
      bool every_plain = true;
      for (const Clip &c : from_v14.arrangement.clips)
         if (c.pan_spread != 1.0)
            every_plain = false;
      CHECK(every_plain, "and its items keep the places the kit gives them");
      CHECK(std::abs(from_v14.arrangement.clips[0].vel_scale - 1.5) < 1e-9,
            "while the ratio version 10 already carried is kept (%g)",
            from_v14.arrangement.clips[0].vel_scale);
   }
   {
      // version 14: several folders of one's own, each with the caption of its branch. A payload
      // of v13 carries one path and no list, and that path becomes one unnamed folder - which is
      // the branch those projects showed.
      PluginState many = a;
      many.user_folder = L"D:\\MIDI\\home takes";
      many.user_folders = {UserFolder{L"D:\\MIDI\\home takes", L"Home takes"},
                           UserFolder{L"E:\\drums\\takes", std::wstring()}};
      BinWriter many_writer;
      writePluginState(many, many_writer);
      const std::vector<uint8_t> &many_bytes = many_writer.data();
      PluginState                 many_back;
      BinReader                   many_reader(many_bytes.data(), many_bytes.size());
      CHECK(readPluginState(many_back, many_reader), "a payload carrying two folders of one's own loads");
      CHECK(many_back.user_folders.size() == 2, "%zu folders of one's own came back",
            many_back.user_folders.size());
      CHECK(many_back.user_folders == many.user_folders, "each with its path and its branch name");
      CHECK(many_back.user_folder == L"D:\\MIDI\\home takes",
            "and the first of them is the single path as well ('%ls')", many_back.user_folder.c_str());

      std::vector<uint8_t> v13 = many_bytes;
      v13.resize(v13.size() - v15_tail(many) - v14_tail(many));
      stamp_version(v13, 13);
      PluginState    from_v13;
      BinReader      v13_reader(v13.data(), v13.size());
      CHECK(readPluginState(from_v13, v13_reader), "the same payload without the version 14 tail loads");
      CHECK(from_v13.user_folders.size() == 1 && from_v13.user_folders[0].name.empty(),
            "and its one path reads as an unnamed folder (%zu)", from_v13.user_folders.size());
      CHECK(from_v13.user_folder == L"D:\\MIDI\\home takes", "the single path is kept ('%ls')",
            from_v13.user_folder.c_str());
   }
   {
      // what a brand new project asks for, and that the scheme / kit defaults are the
      // built-in ones rather than something empty
      const PluginState fresh_default;
      CHECK(!fresh_default.loop_active, "a fresh project has no arrange loop");
      CHECK(fresh_default.theme_name == L"Default", "a fresh project starts with the \"Default\" scheme");
      CHECK(fresh_default.synth == SynthPatch::standard(), "a fresh project plays the standard kit");
      CHECK(fresh_default.synth.gain == 1.0, "the standard kit leaves the output as it is");
      CHECK(fresh_default.roll_snap_on && fresh_default.roll_snap_div == 3,
            "a fresh project edits on the eighth note grid (on, %d)", fresh_default.roll_snap_div);
   }
   {
      bool any_notes = false;
      for (const Clip &c : back.arrangement.clips)
         if (c.edited())
            any_notes = true;
      CHECK(!any_notes, "a loaded state carries no clip note data: notes are edited in memory only");
   }


   // v8 carries where inside the source a clip starts to play (cut / stretched
   // left). That still travels with the project - it is arrangement geometry.
   PluginState edited = a;
   if (!edited.arrangement.clips.empty())
      edited.arrangement.clips[0].src_offset_beats = 2.25; // the second half of a cut
   BinWriter edited_writer;
   writePluginState(edited, edited_writer);
   PluginState edited_back;
   BinReader   edited_reader(edited_writer.data().data(), edited_writer.data().size());
   CHECK(readPluginState(edited_back, edited_reader), "the clip offset loads again");
   if (!edited_back.arrangement.clips.empty()) {
      CHECK(std::abs(edited_back.arrangement.clips[0].src_offset_beats - 2.25) < 1e-9,
            "the clip offset round-trip (%g)", edited_back.arrangement.clips[0].src_offset_beats);
      bool untouched = true;
      for (size_t i = 1; i < edited_back.arrangement.clips.size(); ++i)
         if (edited_back.arrangement.clips[i].src_offset_beats != 0.0)
            untouched = false;
      CHECK(untouched, "the clips that were not cut keep their offset 0");
   }

   // version 8 also carried the notes that used to be keyed by file. Version 9
   // dropped that: a clip owns its note data in memory, and the library files are
   // read-only, so such a payload has to load and its note list has to be dropped.
   {
      BinWriter v8_notes;
      v8_notes.u32(1); // one old style, file keyed note list
      v8_notes.str(L"\\lib\\Variation_02.mid");
      v8_notes.i32(0);
      v8_notes.i32(9600);
      v8_notes.f64(132.0);
      v8_notes.i32(3);
      v8_notes.i32(4);
      v8_notes.u8(1);
      v8_notes.u32(3);
      v8_notes.f64(0.0);
      v8_notes.f64(4800.0);
      v8_notes.i32(36);
      v8_notes.i32(100);
      v8_notes.i32(9);
      v8_notes.f64(9600.0);
      v8_notes.f64(2400.0);
      v8_notes.i32(42);
      v8_notes.i32(90);
      v8_notes.i32(9);
      v8_notes.f64(14400.0);
      v8_notes.f64(9600.0);
      v8_notes.i32(140);
      v8_notes.i32(80);
      v8_notes.i32(9);

      std::vector<uint8_t> old = edited_writer.data();
      strip_v10_tail(old, edited); // the note list sat where this build puts nothing
      old.insert(old.end(), v8_notes.data().begin(), v8_notes.data().end());
      stamp_version(old, 8);
      PluginState from_v8;
      BinReader   v8_reader(old.data(), old.size());
      CHECK(readPluginState(from_v8, v8_reader), "a v8 payload carrying the old note list still loads");
      CHECK(from_v8.valid && from_v8.arrangement.clips.size() == edited.arrangement.clips.size(),
            "and keeps every clip of it (%zu)", from_v8.arrangement.clips.size());
      if (!from_v8.arrangement.clips.empty())
         CHECK(std::abs(from_v8.arrangement.clips[0].src_offset_beats - 2.25) < 1e-9,
               "with its clip offsets intact (%g)", from_v8.arrangement.clips[0].src_offset_beats);
      bool any_notes = false;
      for (const Clip &c : from_v8.arrangement.clips)
         if (c.edited())
            any_notes = true;
      CHECK(!any_notes,
            "the note list that old payload carried is dropped - a clip never takes notes from the state");
   }
   const size_t offsets_tail = sizeof(uint32_t); // this arrangement has no cut clip: one empty table
   const std::string preset_utf8 = utf8FromWide(a.map_preset);
   const size_t      v7_tail     = sizeof(uint32_t) + preset_utf8.size();
   BinWriter         v6_writer;
   writePluginState(a, v6_writer);
   std::vector<uint8_t> v6 = v6_writer.data();
   CHECK(v6.size() > v7_tail + offsets_tail, "the payload is too small to strip the v7 tail (%zu bytes)", v6.size());
   strip_v10_tail(v6, a); // behind every older tail sits the version 10 one
   v6.resize(v6.size() - v7_tail - offsets_tail);
   stamp_version(v6, 6);
   PluginState from_v6;
   BinReader   v6_reader(v6.data(), v6.size());
   CHECK(readPluginState(from_v6, v6_reader), "a v6 payload without the preset name must still load");
   CHECK(from_v6.valid && from_v6.follow_host == a.follow_host, "the v6 follow switch survived");
   CHECK(from_v6.note_map.count() == a.note_map.count(), "the v6 note map survived (%d rules)",
         from_v6.note_map.count());
   CHECK(from_v6.note_map.remap(36) == 38, "and it still maps C2 to D2");
   CHECK(from_v6.map_preset.empty(), "a payload without a preset name leaves it empty ('%ls')",
         from_v6.map_preset.c_str());

   // v6 added the host follow switch and the note map table: a payload written
   // without them still loads, the new members simply take their defaults
   const size_t v6_tail = 1 + sizeof(uint32_t)
                          + a.note_map.count() * (2 * sizeof(int32_t) + 1); // the u8 + the count + 9 bytes per rule
   BinWriter    v5_writer;
   writePluginState(a, v5_writer);
   std::vector<uint8_t> v5 = v5_writer.data();
   CHECK(v5.size() > v6_tail + v7_tail + offsets_tail,
         "the payload is too small to strip the v6 tail (%zu bytes)", v5.size());
   strip_v10_tail(v5, a);
   v5.resize(v5.size() - v6_tail - v7_tail - offsets_tail);
   stamp_version(v5, 5);
   PluginState from_v5;
   BinReader   v5_reader(v5.data(), v5.size());
   CHECK(readPluginState(from_v5, v5_reader), "a v5 payload without the new members must still load");
   CHECK(from_v5.valid && from_v5.arrangement.clips.size() == 2, "the v5 clips survived (%zu)",
         from_v5.arrangement.clips.size());
   CHECK(from_v5.audio_out == a.audio_out, "the v5 payload keeps the synth switch it carried");
   CHECK(std::abs(from_v5.preview_bpm - a.preview_bpm) < 1e-9, "the v5 preview tempo still reads (%g)",
         from_v5.preview_bpm);
   CHECK(from_v5.export_folder == a.export_folder, "the v5 export folder still reads ('%ls')",
         from_v5.export_folder.c_str());
   CHECK(from_v5.follow_host, "a payload without the follow switch follows the host by default");
   CHECK(from_v5.note_map.empty(), "a payload without a note map holds no rule");

   // and one version further back (v5 appended the synth switch, the preview tempo
   // and the export folder). An empty folder keeps that tail a known size.
   PluginState previous = a;
   previous.export_folder.clear();
   previous.map_preset.clear(); // keeps the v7 tail a known size as well
   BinWriter previous_writer;
   writePluginState(previous, previous_writer);
   std::vector<uint8_t> v4 = previous_writer.data();
   strip_v10_tail(v4, previous);
   const size_t         strip6 = 1 + sizeof(uint32_t)
                          + previous.note_map.count() * (2 * sizeof(int32_t) + 1);
   v4.resize(v4.size() - strip6);
   const size_t strip7 = sizeof(uint32_t); // an empty preset name
   v4.resize(v4.size() - strip7);
   v4.resize(v4.size() - offsets_tail); // the empty clip-offset table
   const size_t v5_tail = 1 + sizeof(double) + sizeof(uint32_t); // u8 + f64 + an empty str
   v4.resize(v4.size() - v5_tail);
   stamp_version(v4, 4);
   PluginState from_v4;
   BinReader   v4_reader(v4.data(), v4.size());
   CHECK(readPluginState(from_v4, v4_reader), "a v4 payload without the new members must still load");
   CHECK(from_v4.valid && from_v4.arrangement.clips.size() == 2, "the v4 clips survived (%zu)",
         from_v4.arrangement.clips.size());
   CHECK(std::abs(from_v4.window_width - 1440.0) < 1e-9 && std::abs(from_v4.window_height - 900.0) < 1e-9,
         "the v4 window size still reads back (%.0fx%.0f)", from_v4.window_width, from_v4.window_height);
   CHECK(from_v4.audio_out, "an older payload leaves the built-in synth audible");
   CHECK(from_v4.preview_bpm == 0.0 && from_v4.export_folder.empty(),
         "the new members fall back to auto tempo / the default folder (%g)", from_v4.preview_bpm);

   // an even older payload (v3: no window size either) still loads
   std::vector<uint8_t> v3 = v4;
   v3.resize(v3.size() - 2 * sizeof(double)); // drop the two doubles as well
   PluginState from_v3;
   BinReader   v3_reader(v3.data(), v3.size());
   CHECK(readPluginState(from_v3, v3_reader), "a payload without the view fields must still load");
   CHECK(from_v3.valid && from_v3.arrangement.clips.size() == 2, "the legacy clips survived (%zu)",
         from_v3.arrangement.clips.size());
   CHECK(std::abs(from_v3.window_width) < 1e-9 && std::abs(from_v3.window_height) < 1e-9,
         "the missing window size falls back to 0 (the host decides)");

   // a truncated blob must be refused, it must not leave a half restored state
   std::vector<uint8_t> cut = writer.data();
   cut.resize(cut.size() / 2);
   PluginState half;
   BinReader half_reader(cut.data(), cut.size());
   CHECK(!readPluginState(half, half_reader), "a truncated state must be refused");
   CHECK(!half.valid, "a refused state must stay invalid");

   std::vector<uint8_t> junk(64, 0xAB);
   PluginState bad;
   BinReader bad_reader(junk.data(), junk.size());
   CHECK(!readPluginState(bad, bad_reader), "garbage must be refused");

   // writing an arrangement with unicode labels / paths
   PluginState uni;
   uni.arrangement.addClip(L"\\data\\日本語\\Variation_01.mid", L"変奏 01", 0.0, 2.0);
   BinWriter uw;
   writePluginState(uni, uw);
   PluginState ub;
   BinReader ur(uw.data().data(), uw.data().size());
   CHECK(readPluginState(ub, ur), "unicode state must load");
   CHECK(ub.arrangement.clips.size() == 1 && ub.arrangement.clips[0].path.find(L"日本語") != std::wstring::npos,
         "unicode path round-trip");
   CHECK(ub.arrangement.clips[0].label == L"変奏 01", "unicode label round-trip");
}

// ------------------------------------------------------------- settings ini file
static void testSettings() {
   std::printf("[settings]\n");

   // the hand written form, exactly as the old GetPrivateProfileStringW route wrote it
   const std::wstring hand = L"; an ini a human typed\r\n"
                             L"[paths]\r\n"
                             L"root=D:\\MIDI\\mididata\r\n"
                             L"\r\n"
                             L"[preview]\r\n"
                             L"bpm = 168.5\r\n"
                             L"[audio]\r\n"
                             L"out=0\r\n";
   Settings hand_read;
   CHECK(parseSettingsText(hand, hand_read), "a hand written ini parses");
   CHECK(hand_read.root_folder == L"D:\\MIDI\\mididata", "root read ('%ls')", hand_read.root_folder.c_str());
   CHECK(std::fabs(hand_read.preview_bpm - 168.5) < 1e-9, "bpm read (%g)", hand_read.preview_bpm);
   CHECK(hand_read.audio_out == false && hand_read.has_audio_out, "out=0 reads as off");
   CHECK(hand_read.export_folder.empty(), "a missing export key stays empty");

   // no `[audio] out` line at all: the default is off, so the plug-in keeps its
   // audio-out silent until the button (or the ini) asks for the built-in drums
   Settings bare;
   CHECK(parseSettingsText(L"[paths]\nroot=D:\\x\n", bare), "an ini without the audio section parses");
   CHECK(!bare.audio_out && !bare.has_audio_out, "a missing out= keeps the built-in synth silent");

   // The file stamps its own version. That is how a line written by a build that had
   // the synth ON as its default is told apart from a choice somebody made: such a
   // file says `out=1` without anyone having asked for it, and the plug-in ignores it.
   Settings stamped;
   CHECK(parseSettingsText(settingsText(Settings{}), stamped), "what this build writes reads back");
   CHECK(stamped.has_version && stamped.version == kSettingsVersion, "the version line reads (%d)",
         stamped.version);
   CHECK(!stamped.audio_out, "what this build writes carries the off default again");

   Settings old_file;
   CHECK(parseSettingsText(L"[paths]\nroot=D:\\x\n[audio]\nout=1\n", old_file),
         "an ini of the older build still reads");
   CHECK(old_file.audio_out && !old_file.has_version,
         "its out=1 has no version line next to it, so it was the old default (%d)", old_file.version);

   // quoted values, mixed case keys / sections, comments, a Japanese path
   Settings odd;
   CHECK(parseSettingsText(L"[PATHS]\n ; comment\n  root = \"D:\\データ\\mididata\"  \n# another note\n"
                           L"EXPORT='D:\\out dir'\n[Audio]\nOUT=yes\n",
                           odd),
         "the loose syntax parses");
   CHECK(odd.root_folder == L"D:\\データ\\mididata", "the quoted japanese root reads ('%ls')", odd.root_folder.c_str());
   CHECK(odd.export_folder == L"D:\\out dir", "export reads ('%ls')", odd.export_folder.c_str());
   CHECK(odd.audio_out, "OUT=yes reads as on");

   Settings junk;
   CHECK(!parseSettingsText(L"hello\n[paths]\nkey without equals\n", junk), "an ini without known keys is refused");

   // The name of a colour scheme and of a built-in kit: only the names live in the ini,
   // the colours and the kit themselves are preset files of their own. A fresh instance
   // of the plug-in therefore looks and sounds the way the last session left it.
   Settings look;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n[look]\nscheme=Warm Room\nkit=Quiet kit\n", look),
         "an ini with a [look] section parses");
   CHECK(look.theme_scheme == L"Warm Room", "the colour scheme name reads ('%ls')", look.theme_scheme.c_str());
   CHECK(look.synth_kit == L"Quiet kit", "the kit name reads ('%ls')", look.synth_kit.c_str());
   CHECK(look.root_folder == L"D:/x", "the [look] section leaves the other keys alone");

   // The `Global vel` knob of the window, the retired panning number, and the question a preset's
   // x asks (0.16.1). All three live in the ini - they are the habits of the person, not of one
   // song - and each has a default that is **not** what an unwritten line looks like, so the file
   // says what it means. Version 6 spells `[midi] vel` as the **ratio** the dial shows: 1 = x100 %,
   // the strength the files write, and where the knob starts.
   Settings knobs;
   CHECK(parseSettingsText(L"[general]\nversion=6\n[paths]\nroot=D:/x\n[midi]\nvel=2.500\npan=0.250\n[general]\nconfirm_delete=0\n",
                           knobs),
         "an ini carrying [midi] and the confirm_delete line parses");
   CHECK(std::fabs(knobs.midi_vel - 2.5) < 1e-9 && knobs.has_midi_vel,
         "the velocity ratio reads as x250%% (%g)", knobs.midi_vel);
   CHECK(std::fabs(knobs.midi_pan - 0.25) < 1e-9 && knobs.has_midi_pan, "the panning spread reads (%g)", knobs.midi_pan);
   CHECK(!knobs.confirm_delete && knobs.has_confirm_delete, "confirm_delete=0 reads as not asking");
   // A file of version 5 or an unversioned one wrote that line as an **amount** put on or taken
   // off what the files write (0 = the middle of the old dial, +1.5 = x2.5 as hard). It is carried
   // across as the ratio it always meant to be, so nobody's loudness moves on the update.
   Settings old_middle;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n[general]\nversion=5\n[midi]\nvel=0.000\n", old_middle),
         "a version 5 ini still reads");
   CHECK(std::fabs(old_middle.midi_vel - 1.0) < 1e-9,
         "the middle of the old dial is x100%% - where the new one starts (%g)", old_middle.midi_vel);
   Settings old_up;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n[general]\nversion=5\n[midi]\nvel=1.500\n", old_up),
         "and so is its upper half");
   CHECK(std::fabs(old_up.midi_vel - 2.5) < 1e-9, "the old +150%% lands on x250%% (%g)", old_up.midi_vel);
   Settings old_down;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n[midi]\nvel=-2.000\n", old_down),
         "a hand written ini without a version line reads too");
   CHECK(std::fabs(old_down.midi_vel) < 1e-9, "and the old -200%% lands on x0%% (%g)", old_down.midi_vel);
   Settings plain;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n", plain), "an ini without those lines parses");
   CHECK(std::fabs(plain.midi_vel - 1.0) < 1e-9 && std::fabs(plain.midi_pan - 1.0) < 1e-9,
         "both knobs start where they are untouched when the file says nothing (ratio %g / spread %g)",
         plain.midi_vel, plain.midi_pan);
   CHECK(plain.confirm_delete && !plain.has_confirm_delete, "and the question is asked by default");
   Settings round;
   {
      Settings ends;
      ends.midi_vel       = 0.0;  // the far left of the Global vel dial: x0 %
      ends.midi_pan       = 4.0;  // the far right of the pan dial: four times as wide (0.16.2)
      ends.confirm_delete = false;
      CHECK(parseSettingsText(settingsText(ends), round), "the ends of both dials read back after a write");
      CHECK(std::fabs(round.midi_vel) < 1e-9 && std::fabs(round.midi_pan - 4.0) < 1e-9 && !round.confirm_delete,
            "x0%% / x4 / not asking survived the round trip (%g / %g / %d)", round.midi_vel, round.midi_pan,
            round.confirm_delete ? 1 : 0);
   }
   CHECK(kSettingsVersion == 6, "this build stamps the ini version %d", kSettingsVersion);

   // The user's own MIDI folder, the branch the LIBRARY pane shows as "USER MIDI". It is
   // written like the other two paths and reads back the same way.
   Settings own;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\nuser=D:\\MIDI\\my own patterns\n", own),
         "an ini carrying the user midi folder parses");
   CHECK(own.user_folder == L"D:\\MIDI\\my own patterns", "user= reads ('%ls')", own.user_folder.c_str());
   Settings no_user;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n", no_user), "an ini without the user key parses");
   CHECK(no_user.user_folder.empty(), "a missing user key stays empty");

   // The favourite patterns of the LIBRARY pane: one `fav=` line per file in a [library]
   // section. They are kept in the ini rather than in the project - a favourite is a habit of
   // the user, and the same patterns are wanted in the next project of the session too.
   Settings favs;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n[library]\nfav=D:\\a\\one.mid\nfav=D:\\a\\two.mid\n", favs),
         "an ini carrying the favourite lines parses");
   CHECK(favs.favourites.size() == 2, "%zu favourites were read", favs.favourites.size());
   CHECK(favs.favourites.size() == 2 && favs.favourites[0] == L"D:\\a\\one.mid"
            && favs.favourites[1] == L"D:\\a\\two.mid",
         "and they came back in the order they were marked");
   Settings dup;
   parseSettingsText(L"[library]\nfav=D:\\a\\one.mid\nfav=D:\\A\\ONE.mid\n", dup);
   CHECK(dup.favourites.size() == 1, "the same file named twice is one favourite (%zu)",
         dup.favourites.size());
   Settings no_fav;
   CHECK(parseSettingsText(L"[paths]\nroot=D:/x\n", no_fav), "an ini without the library section parses");
   CHECK(no_fav.favourites.empty(), "and nothing is starred then");

   // A favourite is stored as a path **measured from** the folder it stands in (0.15.2), so
   // moving the library - another drive, another folder - keeps every mark where the person
   // put it. The user's own MIDI folder is asked first: it may well sit inside the library.
   CHECK(pathIsAbsolute(L"D:\\MIDI\\a.mid") && pathIsAbsolute(L"\\\\server\\share\\a.mid"),
         "a whole path is recognised as one");
   CHECK(!pathIsAbsolute(L"MIDI\\a.mid") && !pathIsAbsolute(L"a.mid"), "and a relative one is not");
   CHECK(pathInsideFolder(L"D:\\MIDI\\kit\\a.mid", L"D:/MIDI/"),
         "a pattern stands inside the folder it was walked from ('%ls')");
   CHECK(!pathInsideFolder(L"D:\\MIDI2\\a.mid", L"D:\\MIDI"),
         "a folder that merely starts the same way is not its parent");
   {
      const std::wstring root = L"D:\\MIDI\\mididata";
      const std::wstring user = L"D:\\MIDI\\my own";
      bool               under_user = false;
      const std::wstring lib_ref = favouriteRefOf(L"D:\\MIDI\\mididata\\X\\101@A\\Variation_01.mid", root,
                                                  user, &under_user);
      CHECK(lib_ref == L"X\\101@A\\Variation_01.mid" && !under_user,
            "a library pattern is written without its library ('%ls')", lib_ref.c_str());
      const std::wstring own_ref = favouriteRefOf(L"D:\\MIDI\\my own\\fills\\my fill.mid", root, user,
                                                  &under_user);
      CHECK(own_ref == L"fills\\my fill.mid" && under_user,
            "and a pattern of one's own without that folder ('%ls')", own_ref.c_str());
      const std::wstring far_ref = favouriteRefOf(L"E:\\elsewhere\\keep.mid", root, user, &under_user);
      CHECK(far_ref == L"E:\\elsewhere\\keep.mid" && !under_user,
            "a pattern neither folder covers keeps its whole path ('%ls')", far_ref.c_str());
      // the way back, on a library that moved: the same reference, a new folder under it
      CHECK(favouritePathOf(lib_ref, root, user, false) == L"D:\\MIDI\\mididata\\X\\101@A\\Variation_01.mid",
            "the reference reads back on the folder it was measured from");
      CHECK(favouritePathOf(lib_ref, L"E:\\drum libs\\mididata", user, false)
                == L"E:\\drum libs\\mididata\\X\\101@A\\Variation_01.mid",
            "and on a library that moved somewhere else it lands there instead");
      CHECK(favouritePathOf(own_ref, root, user, true) == L"D:\\MIDI\\my own\\fills\\my fill.mid",
            "a user pattern comes back under the user folder");
      CHECK(favouritePathOf(lib_ref, L"", user, false).empty(),
            "a reference with no folder to stand on resolves to nothing");
      CHECK(favouritePathOf(L"D:\\old\\whole.mid", root, user, false) == L"D:\\old\\whole.mid",
            "a whole path an older build wrote still reads as it stands");
   }
   {
      // the ini text itself: `fav=` for the library, `fav_user=<n>=<path>` for a pattern of the
      // n-th folder of one's own (0.15.3). A plain `fav_user=<path>` - one folder, an older file
      // - still reads, and belongs to the first of them.
      Settings rel;
      CHECK(parseSettingsText(L"[paths]\nroot=D:\\MIDI\\mididata\nuser=D:\\MIDI\\my own\n"
                              L"[library]\nfav=X\\one.mid\nfav_user=fill.mid\n", rel),
            "the relative favourite lines parse");
      CHECK(rel.favourites.size() == 1 && rel.favourites[0] == L"X\\one.mid",
            "the library reference is kept as it was written ('%ls')",
            rel.favourites.size() ? rel.favourites[0].c_str() : L"");
      CHECK(rel.favourites_user.size() == 1 && rel.favourites_user[0].ref == L"fill.mid"
               && rel.favourites_user[0].folder == 1,
            "and the user's own pattern is asked for by its own key (%zu)", rel.favourites_user.size());
      Settings written;
      written.root_folder = L"D:\\MIDI\\mididata";
      written.user_folder = L"D:\\MIDI\\my own";
      written.favourites.push_back(L"X\\one.mid");
      written.favourites_user.push_back(UserFavourite{1, L"fill.mid"});
      const std::wstring text = settingsText(written);
      CHECK(text.find(L"fav=X\\one.mid") != std::wstring::npos
                && text.find(L"fav_user=1=fill.mid") != std::wstring::npos,
            "our own ini writes both keys again, the user one with its folder place");
      Settings same;
      CHECK(parseSettingsText(text, same), "and that text parses");
      CHECK(same.favourites == written.favourites && same.favourites_user == written.favourites_user,
            "the references round-trip");
   }

   {
      // Several folders of one's own (0.15.3): one `user=` line each, and the `user_name=` right
      // behind a line names the branch that folder opens as. A star says which folder it stands
      // in, so adding or taking away a folder cannot re-point the stars of the others.
      Settings many;
      CHECK(parseSettingsText(L"[paths]\nroot=D:\\MIDI\\mididata\n"
                              L"user=D:\\MIDI\\home takes\nuser_name=Home takes\nuser=E:\\drums\\takes\n"
                              L"[library]\nfav_user=1=fill.mid\nfav_user=2=other.mid\n", many),
            "an ini naming two folders of one's own parses");
      CHECK(many.user_folders.size() == 2, "%zu user folders were read", many.user_folders.size());
      CHECK(many.user_folder == L"D:\\MIDI\\home takes",
            "the first of them is still the single folder ('%ls')", many.user_folder.c_str());
      CHECK(many.user_folders.size() == 2 && many.user_folders[0].name == L"Home takes",
            "and the line behind a folder names its branch ('%ls')",
            many.user_folders.empty() ? L"" : many.user_folders[0].name.c_str());
      CHECK(many.user_folders.size() == 2 && many.user_folders[1].name.empty(),
            "a folder with no name line keeps none");
      CHECK(many.favourites_user.size() == 2 && many.favourites_user[0].folder == 1
               && many.favourites_user[1].folder == 2 && many.favourites_user[1].ref == L"other.mid",
            "every user star says which folder it stands in (%zu)", many.favourites_user.size());
      const std::wstring again = settingsText(many);
      CHECK(again.find(L"user=D:\\MIDI\\home takes") != std::wstring::npos
               && again.find(L"user_name=Home takes") != std::wstring::npos
               && again.find(L"user=E:\\drums\\takes") != std::wstring::npos
               && again.find(L"fav_user=2=other.mid") != std::wstring::npos,
            "and that list is written back the same way");
      Settings back_many;
      CHECK(parseSettingsText(again, back_many), "the written list parses back");
      CHECK(back_many.user_folders.size() == many.user_folders.size(), "the folders round-trip (%zu of %zu)",
            back_many.user_folders.size(), many.user_folders.size());
      CHECK(back_many.favourites_user == many.favourites_user, "and the user stars keep their folder");

      // which folder a star belongs to, and which folder answers for it
      const std::wstring second = favouritePathOf(L"other.mid", L"D:\\MIDI\\mididata", many.user_folders, 2);
      CHECK(second == L"E:\\drums\\takes\\other.mid", "the second folder answers for its own star ('%ls')",
            second.c_str());
      int                place = 0;
      const std::wstring ref   = favouriteRefOf(L"E:\\drums\\takes\\live\\kick.mid", L"D:\\MIDI\\mididata",
                                                many.user_folders, &place);
      CHECK(ref == L"live\\kick.mid" && place == 2,
            "and a path of the second folder is measured from it ('%ls', %d)", ref.c_str(), place);
      place = 0;
      const std::wstring lib = favouriteRefOf(L"D:\\MIDI\\mididata\\X\\a.mid", L"D:\\MIDI\\mididata",
                                              many.user_folders, &place);
      CHECK(lib == L"X\\a.mid" && place == 0, "a pattern of the library keeps place zero ('%ls', %d)",
            lib.c_str(), place);
      place = 0;
      CHECK(favouriteRefOf(L"E:\\drums\\takes2\\a.mid", L"", many.user_folders, &place)
                .find(L"takes2") != std::wstring::npos,
            "a folder beside the second one is not measured from it (place %d)", place);
      Settings twice;
      parseSettingsText(L"[paths]\nuser=D:\\one\nuser=D:\\one\nuser=D:\\two\n", twice);
      CHECK(twice.user_folders.size() == 2, "the same folder named twice stays one folder (%zu)",
            twice.user_folders.size());
      CHECK(effectiveUserFolders(L"D:\\only\\one", std::vector<UserFolder>()).size() == 1,
            "the single path of an older file reads as one folder");
      CHECK(userBranchName(UserFolder{L"D:\\x", L""}, 1) == L"USER MIDI 2"
               && userBranchName(UserFolder{L"D:\\x", L"Takes"}, 0) == L"Takes",
            "an unnamed branch is \"USER MIDI <n>\", a named one is its own word");
   }

   // our own text form survives a round trip, unicode included
   Settings a;
   a.root_folder   = L"D:\\naoki\\MIDI\\日本語のミディデータ";
   a.export_folder = L"D:\\out\\エクスポート";
   a.preview_bpm   = 97.0;
   a.audio_out     = false;
   a.theme_scheme  = L"Warm Room";
   a.synth_kit     = L"Quiet kit";
   a.user_folder   = L"D:\\MIDI\\日本語のパターン";
   // two starred patterns of the LIBRARY pane: the ini is their store
   a.favourites.push_back(L"D:\\MIDI\\starred one.mid");
   a.favourites.push_back(L"D:\\MIDI\\starred two.mid");
   Settings back;
   CHECK(parseSettingsText(settingsText(a), back), "our own ini text parses back");
   CHECK(back.root_folder == a.root_folder, "root round-trip ('%ls')", back.root_folder.c_str());
   // the starred patterns of the LIBRARY pane travel with the ini, paths included
   CHECK(!a.favourites.empty() && back.favourites.size() == a.favourites.size(),
         "the favourites round-trip (%zu of %zu read back)", back.favourites.size(), a.favourites.size());
   CHECK(back.favourites == a.favourites, "and every path came back exactly as it was written");
   CHECK(back.export_folder == a.export_folder, "export round-trip ('%ls')", back.export_folder.c_str());
   CHECK(back.user_folder == a.user_folder, "the user midi folder round-trips ('%ls')", back.user_folder.c_str());
   CHECK(std::fabs(back.preview_bpm - 97.0) < 1e-6, "bpm round-trip (%g)", back.preview_bpm);
   CHECK(back.audio_out == false, "the audio switch round-trips");
   CHECK(back.theme_scheme == L"Warm Room" && back.synth_kit == L"Quiet kit",
         "the scheme and the kit names round-trip ('%ls' / '%ls')", back.theme_scheme.c_str(),
         back.synth_kit.c_str());

   Settings partial;
   CHECK(parseSettingsText(L"[paths]\nroot=\nbpm=\n", partial), "an empty value still counts as a key");
   CHECK(partial.root_folder.empty() && partial.preview_bpm == 0.0, "empty values keep the defaults");

   // the real files: EZMV_SETTINGS points the search at a scratch file
   wchar_t     base[MAX_PATH * 4] = {0};
   const DWORD n                  = GetTempPathW(MAX_PATH * 4 - 2, base);
   if (n == 0 || n >= MAX_PATH * 4 - 2) {
      std::printf("  (no temp folder: the file checks were skipped)\n");
      return;
   }
   const std::wstring dir  = std::wstring(base, n) + L"EZMIDIViewerTest";
   const std::wstring file = dir + L"\\settings.ini";
   SetEnvironmentVariableW(L"EZMV_SETTINGS", file.c_str());

   Settings s;
   s.path          = file;
   s.root_folder   = a.root_folder;
   s.export_folder = a.export_folder;
   s.preview_bpm   = 134.5;
   s.audio_out     = false;
   std::wstring error;
   CHECK(saveSettings(s, &error), "the settings file was written (%ls)", error.c_str());

   Settings reloaded;
   CHECK(loadSettings(reloaded, std::wstring()), "the settings file reads back");
   CHECK(reloaded.valid, "the loaded settings are flagged valid");
   CHECK(reloaded.path == file, "the write target is the file named by EZMV_SETTINGS");
   CHECK(reloaded.root_folder == a.root_folder, "the root survives the file ('%ls')", reloaded.root_folder.c_str());
   CHECK(reloaded.export_folder == a.export_folder, "the export folder survives the file");
   CHECK(std::fabs(reloaded.preview_bpm - 134.5) < 1e-6, "the tempo survives the file (%g)", reloaded.preview_bpm);
   CHECK(reloaded.audio_out == false, "the audio switch survives the file");

   const std::vector<std::wstring> cands = settingsCandidates(L"X:\\plug");
   CHECK(!cands.empty() && cands.front() == file, "EZMV_SETTINGS is the first candidate");
   CHECK(settingsWritePath(L"X:\\plug") == file, "EZMV_SETTINGS is the write target");
   CHECK(cands.size() == 3 && cands[cands.size() - 1] == L"X:\\plug\\ez_midiviewer.ini",
         "the ini beside the plug-in is the last thing read (%zu candidates)", cands.size());
   CHECK(settingsText(s).compare(0, 26, L"; EZ-MIDIViewer - user set") == 0,
         "the written file says which tool wrote it ('%ls')", settingsText(s).substr(0, 30).c_str());

   // the candidates are read in priority order: an earlier file wins per key
   Settings winner;
   CHECK(parseSettingsText(settingsText(s), winner) && winner.preview_bpm == 134.5, "the written tempo is the winner");

   DeleteFileW(file.c_str());
   RemoveDirectoryW(dir.c_str());
   SetEnvironmentVariableW(L"EZMV_SETTINGS", nullptr);

   // with no EZMV_SETTINGS the write target is the per-user folder of this tool's own name
   const std::wstring def = settingsWritePath(L"");
   CHECK(!def.empty(), "a default settings path exists");
   // %APPDATA% on Windows, ~/Library/Application Support on a Mac: the known folder of the
   // desk this runs on, which is what settingsDataFolder() answers.
   LPWSTR              known = nullptr;
   const std::wstring  per_user =
      SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &known)) && known
         ? std::wstring(known)
         : std::wstring();
   if (known)
      CoTaskMemFree(known);
   CHECK(!per_user.empty() && def.compare(0, per_user.size(), per_user) == 0,
         "the default settings file lives under the per-user folder of this desk (%ls)", def.c_str());
   CHECK(def == settingsDataFolder() + L"\\" + kSettingsFileName,
         "and it is ez_midiviewer.ini inside <per-user settings>\\EZ-MIDIViewer (%ls)", def.c_str());
   const std::vector<std::wstring> nodefault = settingsCandidates(L"X:\\plug");
   CHECK(!nodefault.empty() && nodefault.front() == def, "without EZMV_SETTINGS the APPDATA file comes first");
   CHECK(nodefault.size() == 2, "one name, two files read: %zu candidate(s)", nodefault.size());
   bool other_name_read = false;
   for (const std::wstring &c : nodefault)
      if (c.find(L"Tootrack") != std::wstring::npos || c.find(L"tootrack") != std::wstring::npos)
         other_name_read = true;
   CHECK(!other_name_read, "no settings file of a former name is looked for (%zu candidates)",
         nodefault.size());

   // The scratch override goes back on. The loader consults the per-user file (%APPDATA%)
   // for every key the override's file leaves out, and a later part of this run saves
   // settings - which must not land in the ini the person actually works with.
   SetEnvironmentVariableW(L"EZMV_SETTINGS", file.c_str());
}

// ---------------------------------------------------------------- synth
static void testSynth() {
   std::printf("[synth]\n");
   DrumSynth s;
   s.setSampleRate(48000.0);
   s.setLevel(0.9f);
   s.noteOn(36, 120); // kick
   s.noteOn(38, 110); // snare
   s.noteOn(42, 90);  // closed hat
   s.noteOn(60, 100); // melodic fallback
   CHECK(s.activeVoices() == 4, "voices = %d", s.activeVoices());

   std::vector<float> buf(2400 * 2, 0.0f);
   double peak = 0.0;
   bool   bad  = false;
   for (int pass = 0; pass < 4; ++pass) {
      s.render(buf.data(), buf.data() + 2400, 2400);
      for (const float v : buf) {
         if (!(v == v))
            bad = true;
         peak = std::max(peak, std::abs(double(v)));
      }
   }
   CHECK(!bad, "the synth produced a NaN sample");
   CHECK(peak > 0.02, "the synth is suspiciously quiet (peak %g)", peak);

   std::vector<float> silence(2400 * 2, 0.0f);
   int   voices_1s = -1;
   double tail     = 0.0;
   for (int i = 0; i < 40; ++i) {
      std::fill(silence.begin(), silence.end(), 0.0f);
      s.render(silence.data(), silence.data() + 2400, 2400);
      if (i == 19)
         voices_1s = s.activeVoices();
      for (const float v : silence)
         tail = std::max(tail, std::abs(double(v)));
   }
   std::printf("  200 ms peak = %.3f, voices after 1 s = %d, tail peak = %.6f, final voices = %d\n", peak,
               voices_1s, tail, s.activeVoices());
   CHECK(s.activeVoices() == 0, "voices must expire, still %d", s.activeVoices());

   CHECK(drumKindFor(36) == DRUM_KICK, "36 is a kick");
   CHECK(drumKindFor(38) == DRUM_SNARE, "38 is a snare");
   CHECK(drumKindFor(42) == DRUM_HAT_CLOSED, "42 is a closed hat");
   CHECK(drumKindFor(49) == DRUM_CRASH, "49 is a crash");
   CHECK(drumKindFor(72) == DRUM_CLICK, "72 is inside the GM percussion range");
   CHECK(drumKindFor(100) == DRUM_TONE, "100 falls back to a tone");
   std::printf("  kinds: 36=%s 38=%s 42=%s 49=%s 72=%s 100=%s\n", drumKindName(drumKindFor(36)),
               drumKindName(drumKindFor(38)), drumKindName(drumKindFor(42)), drumKindName(drumKindFor(49)),
               drumKindName(drumKindFor(72)), drumKindName(drumKindFor(100)));
}

static void testPreviewPlan() {
   std::printf("[preview plan]\n");
   if (g_files.empty())
      return;
   MidiData m;
   CHECK(parseMidiFile(g_files[0], m) && !m.notes.empty(), "load a song");
   const PreviewPlan p = buildPlanFromMidi(m, 0.0);
   CHECK(p.events.size() == m.notes.size() * 2, "plan events %zu vs %zu", p.events.size(), m.notes.size() * 2);
   bool sorted = true;
   for (size_t i = 1; i < p.events.size(); ++i)
      if (p.events[i].beat < p.events[i - 1].beat)
         sorted = false;
   CHECK(sorted, "plan events are not sorted by beat");
   CHECK(std::abs(p.length_beats - m.musicalLengthBeats()) < 1e-6, "plan length %g vs %g", p.length_beats,
         m.musicalLengthBeats());
   double last_on = 0.0;
   for (const PreviewEvent &e : p.events)
      if (e.on)
         last_on = std::max(last_on, e.beat);
   std::printf("  plan: %zu events, %.2f beats, last note-on at beat %.2f\n", p.events.size(), p.length_beats,
               last_on);

   // Nothing in a plan says where a hit sits: the `pan` field of a plan event (0.16.3), the
   // VIEWER's panning dial and the window's one (0.16.1) are gone since 0.16.5. A file whose
   // notes carry a panning ratio lays out exactly the same plan as the plain one - beat,
   // note-on / off, key and strength are all the plan speaks.
   MidiData widened = m;
   for (Note &n : widened.notes)
      n.pan = 3.0;
   const PreviewPlan wp = buildPlanFromMidi(widened, 0.0);
   bool              same_plan = wp.events.size() == p.events.size();
   for (size_t i = 0; i < wp.events.size() && i < p.events.size(); ++i)
      if (std::abs(wp.events[i].beat - p.events[i].beat) > 1e-9 || wp.events[i].on != p.events[i].on
          || wp.events[i].key != p.events[i].key || wp.events[i].vel != p.events[i].vel)
         same_plan = false;
   CHECK(same_plan, "a plan says nothing about panning: the widened file gives the same %zu events",
         wp.events.size());
}

// ------------------------------------------------------- drag out / clipboard
// The reported bug was a drag the DAW refused. A refusal is decided by the bytes
// we offer, so the payload is checked here without a pointer: the formats, the
// HDROP list, the shell's group descriptor, the file contents, and a real
// clipboard round trip (what COPY and the fallback after a refusal do).
//
// All of that is the shape a Windows host reads. On a Mac the file travels as a URL inside a
// dragging session, which no plain test program can play the part of - so these two tests
// belong to the Windows build, and the Mac road is walked through a DAW instead
// (docs/MAC_PORT.md keeps the list of what to look at there).
#if defined(_WIN32)
static void testDragPayload() {
   std::printf("[drag + clipboard]\n");

   // A real file to offer: a tiny SMF in %TEMP%.
   MidiData m;
   m.division = 9600;
   m.bpm      = 120.0;
   for (int i = 0; i < 8; ++i) {
      Note n;
      n.tick = double(i * 9600);
      n.dur  = 4800.0;
      n.key  = 36 + i;
      n.vel  = 100;
      m.notes.push_back(n);
   }
   const std::vector<uint8_t> bytes = buildMidi(m);
   CHECK(bytes.size() > 14 && bytes[0] == 'M' && bytes[3] == 'd', "the sample song is %zu SMF bytes",
         bytes.size());

   wchar_t tmp[MAX_PATH] = {0};
   GetTempPathW(MAX_PATH, tmp);
   const std::wstring file = std::wstring(tmp) + L"tmselftest_drag.mid";
   CHECK(writeFileBytes(file, bytes.data(), bytes.size()), "the sample song was written to the temp folder");

   const std::wstring leaf = file.substr(file.find_last_of(L"\\/") + 1);
   const std::vector<std::wstring> one{file};

   // 1. The shell formats must be registered: a target that sees no FileContents
   //    when the descriptor promises them declines the drag.
   const UINT cf_desc = fileDescriptorFormat();
   const UINT cf_cont = fileContentsFormat();
   const UINT cf_eff  = preferredDropEffectFormat();
   CHECK(cf_desc != 0 && cf_desc == RegisterClipboardFormatW(L"FileGroupDescriptorW"),
         "FileGroupDescriptorW is registered (%u)", cf_desc);
   CHECK(cf_cont != 0 && cf_cont == RegisterClipboardFormatW(L"FileContents"),
         "FileContents is registered (%u)", cf_cont);
   CHECK(cf_eff != 0 && cf_eff == RegisterClipboardFormatW(L"Preferred DropEffect"),
         "Preferred DropEffect is registered (%u)", cf_eff);

   // 1b. The names have to be the ones the shell itself registers. 0.14.6 through
   //     0.14.9 answered "Logical Perform DropEffect" - with the "ed" missing - so a
   //     target that asked for CFSTR_LOGICALPERFORMEDDROPEFFECT was told we had no such
   //     thing. The drag flag and the description block are the other two answers
   //     Explorer gives and a shell style target reads.
   CHECK(logicalDropEffectFormat() == RegisterClipboardFormatW(L"Logical Performed DropEffect"),
         "the logical drop effect carries the documented name (%u)", logicalDropEffectFormat());
   const UINT cf_loop = inShellDragLoopFormat();
   const UINT cf_dscr = dropDescriptionFormat();
   const UINT cf_url  = urlWideFormat();
   CHECK(cf_loop != 0 && cf_loop == RegisterClipboardFormatW(L"InShellDragLoop"),
         "InShellDragLoop is registered (%u)", cf_loop);
   CHECK(cf_dscr != 0 && cf_dscr == RegisterClipboardFormatW(L"DropDescription"),
         "DropDescription is registered (%u)", cf_dscr);
   CHECK(cf_url != 0 && cf_url == RegisterClipboardFormatW(L"UniformResourceLocatorW"),
         "UniformResourceLocatorW is registered (%u)", cf_url);
   CHECK(urlAnsiFormat() != 0 && urlAnsiFormat() == RegisterClipboardFormatW(L"UniformResourceLocator"),
         "the ANSI url form is registered too (%u)", urlAnsiFormat());

   // 2. CF_HDROP, the way Explorer names the files.
   if (HGLOBAL h = dropFilesBuffer(one, POINT{12, 34})) {
      const SIZE_T size = GlobalSize(h);
      auto        *df   = static_cast<DROPFILES *>(GlobalLock(h));
      CHECK(df && size >= sizeof(DROPFILES), "the HDROP block is %zu bytes", size);
      if (df) {
         CHECK(df->pFiles == DWORD(sizeof(DROPFILES)), "HDROP pFiles = %u", df->pFiles);
         CHECK(df->fWide != 0, "the HDROP list is wide (unicode)");
         CHECK(df->pt.x == 12 && df->pt.y == 34, "the drag point travelled with the list");
         const UINT count = DragQueryFileW(reinterpret_cast<HDROP>(df), 0xFFFFFFFF, nullptr, 0);
         CHECK(count == 1, "the HDROP list holds %u file(s)", count);
         wchar_t name[MAX_PATH * 4] = {0};
         DragQueryFileW(reinterpret_cast<HDROP>(df), 0, name, MAX_PATH * 4);
         CHECK(_wcsicmp(name, file.c_str()) == 0, "the first HDROP name is the file (%ls)", name);
      }
      GlobalUnlock(h);
      GlobalFree(h);
   } else {
      CHECK(false, "the HDROP block could not be built");
   }

   // 3. FileGroupDescriptorW: the names plus size and time.
   if (HGLOBAL h = fileGroupDescriptorBuffer(one)) {
      auto *grp = static_cast<FILEGROUPDESCRIPTORW *>(GlobalLock(h));
      CHECK(grp && GlobalSize(h) >= sizeof(FILEGROUPDESCRIPTORW), "the descriptor is %zu bytes",
            GlobalSize(h));
      if (grp) {
         CHECK(grp->cItems == 1, "the descriptor groups %u item(s)", grp->cItems);
         const FILEDESCRIPTORW &fd = grp->fgd[0];
         CHECK(_wcsicmp(fd.cFileName, leaf.c_str()) == 0, "the descriptor names %ls", fd.cFileName);
         CHECK((fd.dwFlags & FD_FILESIZE) != 0, "the descriptor carries the file size");
         CHECK(fd.nFileSizeLow == DWORD(bytes.size()),
               "the descriptor size is %u bytes (the file is %zu)", fd.nFileSizeLow, bytes.size());
      }
      GlobalUnlock(h);
      GlobalFree(h);
   } else {
      CHECK(false, "the file group descriptor could not be built");
   }

   // 4. FileContents: the bytes behind item 0 (the format hosts read when they do
   //    not want a path).
   if (HGLOBAL h = fileContentsBuffer(one, 0)) {
      CHECK(GlobalSize(h) == bytes.size(), "FileContents carries %zu of %zu bytes", GlobalSize(h),
            bytes.size());
      const auto *p    = static_cast<const uint8_t *>(GlobalLock(h));
      bool        same = p != nullptr && bytes.size() > 4 && p[0] == 'M' && p[1] == 'T' && p[2] == 'h'
                     && p[3] == 'd';
      if (same)
         for (size_t i = 0; i < bytes.size(); ++i)
            if (p[i] != bytes[i])
               same = false;
      CHECK(same, "the content is the file, byte for byte");
      GlobalUnlock(h);
      GlobalFree(h);
   } else {
      CHECK(false, "FileContents could not be built");
   }
   CHECK(fileContentsBuffer(one, 3) == nullptr, "an item out of range offers no content");
   const std::vector<std::wstring> gone{L"Z:\\no\\such\\thing.mid"};
   CHECK(fileContentsBuffer(gone, 0) == nullptr, "a missing file offers no content");

   // 5. The clipboard door: COPY and the fallback after a refused drag both use
   //    it, and a paste has to carry the same formats a drop would have.
   std::wstring err;
   DWORD        effect = DROPEFFECT_NONE;
   CHECK(!startFileDrag(nullptr, L"Z:\\no\\such\\thing.mid", &effect, &err) && !err.empty(),
         "a drag of a file that is not there is refused with a reason: %ls", err.c_str());
   CHECK(err.find(L"not readable") != std::wstring::npos, "the reason says the file is not readable (%ls)",
         err.c_str());
    // The codes a drag helper answers with are not limited to the three usually
    // quoted: the shell hands back its own success hints in the 0x000401xx range, and
    // accepting only DRAGDROP_S_DROP / _CANCEL / S_OK reported a drop the DAW had
    // already taken as "the drag could not start (shell): OLE 0x00040103" - then put
    // the same file on the clipboard on top of a drop that had worked.
    CHECK(classifyDrag(static_cast<HRESULT>(0x00040103L), DROPEFFECT_COPY) == DragOutcome::dropped,
          "a shell success code together with an effect means the DAW took the file");
    CHECK(classifyDrag(DRAGDROP_S_DROP, DROPEFFECT_COPY) == DragOutcome::dropped,
          "DRAGDROP_S_DROP with an effect is a drop");
    CHECK(classifyDrag(S_OK, DROPEFFECT_LINK) == DragOutcome::dropped, "S_OK with an effect is a drop");
    CHECK(classifyDrag(DRAGDROP_S_CANCEL, DROPEFFECT_NONE) == DragOutcome::cancelled,
          "a cancelled drag is not a refusal, so it must not be reported as one");
    CHECK(classifyDrag(DRAGDROP_S_DROP, DROPEFFECT_NONE) == DragOutcome::refused,
          "a drag that found no window wanting the file is a refusal");
    CHECK(classifyDrag(static_cast<HRESULT>(0x00040103L), DROPEFFECT_NONE) == DragOutcome::interrupted,
          "0x00040103 is DRAGDROP_S_CONTINUE: the loop was left mid gesture, no window declined the file");
    CHECK(classifyDrag(OLE_E_NOTRUNNING, DROPEFFECT_NONE) == DragOutcome::failed,
          "OLE not running means the drag never started");
    CHECK(classifyDrag(E_OUTOFMEMORY, DROPEFFECT_NONE) == DragOutcome::failed,
          "a failed call means the drag never started");

    // A drag that came back as "the window under the pointer declined the file
    // (#32770 "FX: Track 1"), drop effect none (OLE 0x00040103)" was never dropped at
    // all: 0x00040103 is the answer our own IDropSource gave a moment earlier, and the
    // helper handed it back because its loop was left while the button was still held.
    // That gesture is not over - it can go back into the loop, to a track lane of the
    // DAW, which is what the check below decides.
    CHECK(dragLoopWasCutShort(static_cast<HRESULT>(0x00040103L), DROPEFFECT_NONE, true),
          "cut short, no effect, button held: the same gesture goes back into the loop");
    CHECK(!dragLoopWasCutShort(static_cast<HRESULT>(0x00040103L), DROPEFFECT_NONE, false),
          "with the button up the gesture is over, whatever the code says");
    CHECK(!dragLoopWasCutShort(static_cast<HRESULT>(0x00040103L), DROPEFFECT_COPY, true),
          "an effect means a window took the file: no second loop, no second paste");
    CHECK(!dragLoopWasCutShort(DRAGDROP_S_DROP, DROPEFFECT_NONE, true),
          "a drop no window wanted is a refusal, not a loop that was left too early");
    CHECK(!dragLoopWasCutShort(DRAGDROP_S_CANCEL, DROPEFFECT_NONE, true),
          "a cancelled drag stays cancelled");
    CHECK(!dragLoopWasCutShort(OLE_E_NOTRUNNING, DROPEFFECT_NONE, true),
          "a drag that never started is not restarted through this door");

    // The wording of the message: which window classes can never take a file drop.
    // (#32770 is the class Win32 gives every dialog - REAPER's "FX: Track 1" among
    // them; the plug-in's own window lives inside it, which is why naming that dialog
    // as the one that declined the file used to be wrong.)
    CHECK(windowTakesNoFileDrops(L"#32770"), "a dialog window (the host's FX window) takes no file drops");
    CHECK(windowTakesNoFileDrops(L"ToolbarWindow32"), "a toolbar takes no file drops");
    CHECK(windowTakesNoFileDrops(L"SysTreeView32"), "a tree view takes no file drops");
    CHECK(windowTakesNoFileDrops(L"edit"), "a control class is matched without regard to case");
    CHECK(!windowTakesNoFileDrops(L"REAPER"), "the window of a host is not called a tool window");
    CHECK(!windowTakesNoFileDrops(std::wstring()), "an unknown window is not called a tool window");
    CHECK(leftButtonHeld() == ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0),
          "the button read comes from the hardware, not from the host's messages");

   err.clear();
   CHECK(copyFileToClipboard(nullptr, file, &err), "the merged file lands on the clipboard (%ls)",
         err.c_str());

   bool clip_open = false;
   for (int tryn = 0; tryn < 20 && !clip_open; ++tryn) {
      clip_open = OpenClipboard(nullptr) != FALSE;
      if (!clip_open)
         Sleep(25);
   }
   CHECK(clip_open, "the clipboard can be read back (%s)",
         clip_open ? "ok" : "it is held by another window");
   if (clip_open) {
      CHECK(IsClipboardFormatAvailable(CF_HDROP) != FALSE, "the paste offers CF_HDROP");
      CHECK(IsClipboardFormatAvailable(cf_desc) != FALSE, "the paste offers FileGroupDescriptorW");
      CHECK(IsClipboardFormatAvailable(cf_cont) != FALSE, "the paste offers FileContents");
      CHECK(IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE, "the paste offers the plain path");

      if (HANDLE hd = GetClipboardData(CF_HDROP)) {
         auto    *df   = static_cast<DROPFILES *>(GlobalLock(hd));
         wchar_t  name[MAX_PATH * 4] = {0};
         if (df)
            DragQueryFileW(reinterpret_cast<HDROP>(df), 0, name, MAX_PATH * 4);
         CHECK(df && _wcsicmp(name, file.c_str()) == 0, "the pasted path is the file (%ls)", name);
         GlobalUnlock(hd);
      } else {
         CHECK(false, "CF_HDROP could not be read back from the clipboard");
      }

      if (HANDLE hc = GetClipboardData(cf_cont)) {
         CHECK(GlobalSize(hc) == bytes.size(), "the pasted content is %zu bytes", GlobalSize(hc));
         GlobalUnlock(hc);
      } else {
         CHECK(false, "FileContents could not be read back from the clipboard");
      }
      CloseClipboard();
   }

   // 6. The data object a drop target actually talks to. It has to enumerate the
   //    shell formats and hand the contents over as a stream - the form Explorer
   //    uses and the form a host that imports the bytes (REAPER among them) asks
   //    for. Answering only with memory is how a drop looks accepted and still
   //    leaves nothing on the track.
   IDataObject   *obj = nullptr;
   CHECK(createFileDataObject(one, &obj) && obj, "the drag data object can be created");
   if (obj) {
      IEnumFORMATETC *en = nullptr;
      CHECK(SUCCEEDED(obj->EnumFormatEtc(DATADIR_GET, &en)) && en, "the object enumerates its formats");
      if (en) {
         FORMATETC got[12];
         ULONG      n = 0;
         en->Next(12, got, &n);
         en->Release();
         bool hdrop = false, desc = false, stream = false, text = false, eff = false;
         for (ULONG i = 0; i < n; ++i) {
            if (got[i].cfFormat == CF_HDROP)
               hdrop = true;
            else if (got[i].cfFormat == cf_desc)
               desc = true;
            else if (got[i].cfFormat == cf_cont && (got[i].tymed & TYMED_ISTREAM))
               stream = true;
            else if (got[i].cfFormat == CF_UNICODETEXT)
               text = true;
            else if (got[i].cfFormat == cf_eff)
               eff = true;
         }
         CHECK(hdrop, "CF_HDROP is offered (%u formats in total)", n);
         CHECK(desc, "FileGroupDescriptorW is offered");
         CHECK(stream, "FileContents is offered as a stream");
         CHECK(text, "the plain path is offered");
         CHECK(eff, "Preferred DropEffect is offered");
      }

      FORMATETC q{};
      q.cfFormat = CLIPFORMAT(cf_cont);
      q.ptd      = nullptr;
      q.dwAspect = DVASPECT_CONTENT;
      q.lindex   = 0;
      q.tymed    = TYMED_ISTREAM;
      CHECK(obj->QueryGetData(&q) == S_OK, "QueryGetData accepts the stream form of the contents");

      STGMEDIUM med{};
      if (SUCCEEDED(obj->GetData(&q, &med))) {
         CHECK(med.tymed == TYMED_ISTREAM && med.pstm != nullptr, "GetData answered with a stream (%u)",
               med.tymed);
         STATSTG st{};
         if (med.pstm && SUCCEEDED(med.pstm->Stat(&st, STATFLAG_NONAME)))
            CHECK(unsigned long long(st.cbSize.QuadPart) == unsigned long long(bytes.size()),
                  "the stream holds %llu of %zu bytes", unsigned long long(st.cbSize.QuadPart),
                  bytes.size());
         std::vector<uint8_t> read;
         if (med.pstm) {
            LARGE_INTEGER zero{};
            med.pstm->Seek(zero, STREAM_SEEK_SET, nullptr);
            read.resize(bytes.size());
            ULONG got = 0;
            med.pstm->Read(read.data(), ULONG(read.size()), &got);
            read.resize(got);
         }
         CHECK(read == bytes, "a host reading the stream gets the .mid itself (%zu of %zu bytes)",
               read.size(), bytes.size());
         ReleaseStgMedium(&med);
      } else {
         CHECK(false, "GetData(FileContents, TYMED_ISTREAM) was refused: a host that imports the bytes "
                      "cannot take this file");
      }

      q.tymed = TYMED_HGLOBAL; // the same item, the memory form
      STGMEDIUM mem{};
      if (SUCCEEDED(obj->GetData(&q, &mem))) {
         CHECK(mem.tymed == TYMED_HGLOBAL && GlobalSize(mem.hGlobal) == bytes.size(),
               "the contents are also there as memory (%zu bytes)", GlobalSize(mem.hGlobal));
         ReleaseStgMedium(&mem);
      } else {
         CHECK(false, "GetData(FileContents, TYMED_HGLOBAL) was refused");
      }

      q.lindex = 5; // an item that is not in the group
      CHECK(obj->QueryGetData(&q) != S_OK, "an item outside the group is refused");
      q.lindex = 0;

      FORMATETC bogus{};
      bogus.cfFormat = CF_UNICODETEXT;
      bogus.ptd      = nullptr;
      bogus.dwAspect = DVASPECT_CONTENT;
      bogus.lindex   = -1;
      bogus.tymed    = TYMED_ISTREAM; // the path is never handed out as a stream
      CHECK(obj->QueryGetData(&bogus) != S_OK, "a medium that is not offered for a format is refused");

      FORMATETC hq{};
      hq.cfFormat = CF_HDROP;
      hq.ptd      = nullptr;
      hq.dwAspect = DVASPECT_CONTENT;
      hq.lindex   = -1;
      hq.tymed    = TYMED_HGLOBAL;
      CHECK(obj->QueryGetData(&hq) == S_OK && obj->GetData(&hq, &mem) == S_OK,
            "the path form the host can fall back to is there as well");
      if (mem.tymed == TYMED_HGLOBAL && mem.hGlobal) {
         auto   *df   = static_cast<DROPFILES *>(GlobalLock(mem.hGlobal));
         wchar_t name[MAX_PATH * 4] = {0};
         if (df)
            DragQueryFileW(reinterpret_cast<HDROP>(df), 0, name, MAX_PATH * 4);
         CHECK(df && _wcsicmp(name, file.c_str()) == 0, "the drag carries the file by name too (%ls)",
               name);
         GlobalUnlock(mem.hGlobal);
         ReleaseStgMedium(&mem);
      }

      // 7. Whether the offer is enough for a host: every form a target is known to ask
      //    for. A drop that is accepted and then imports nothing is a payload question,
      //    and the ANSI twin of the descriptor, the shell id list and the plain text
      //    forms are what an older target, or one that resolves the item through the
      //    shell, reads when the wide forms are not what it expected.
      auto asks = [&](UINT cf, LONG lindex, DWORD tymed) {
         FORMATETC w{};
         w.cfFormat = CLIPFORMAT(cf);
         w.ptd      = nullptr;
         w.dwAspect = DVASPECT_CONTENT;
         w.lindex   = lindex;
         w.tymed    = tymed;
         return obj->QueryGetData(&w) == S_OK;
      };
      CHECK(asks(fileDescriptorAFormat(), -1, TYMED_HGLOBAL), "the ANSI FileGroupDescriptor is offered as well");
      CHECK(asks(shellIdListFormat(), -1, TYMED_HGLOBAL), "Shell IDList Array is offered (the shell identity)");
      CHECK(asks(CF_TEXT, -1, TYMED_HGLOBAL), "CF_TEXT is offered (the path in ANSI)");
      CHECK(asks(CF_UNICODETEXT, -1, TYMED_HGLOBAL), "CF_UNICODETEXT is offered (the path in wide)");
      CHECK(asks(logicalDropEffectFormat(), -1, TYMED_HGLOBAL),
            "Logical Performed DropEffect is offered (a copy: the source file stays put)");
      CHECK(asks(fileContentsFormat(), 0, TYMED_ISTREAM), "FileContents item 0 is offered as a stream");
      CHECK(asks(fileContentsFormat(), 0, TYMED_HGLOBAL), "FileContents item 0 is offered as memory");
      CHECK(asks(fileContentsFormat(), -1, DWORD(TYMED_ISTREAM | TYMED_HGLOBAL)),
            "FileContents answers the target that asks for the item without an index");

      // The three answers Explorer gives that a target reads before it does anything:
      // the "this is a drag" flag, the description of the drop, and the item as a url.
      CHECK(asks(inShellDragLoopFormat(), -1, TYMED_HGLOBAL),
            "InShellDragLoop is offered (these bytes come from a drag, not a paste)");
      CHECK(asks(dropDescriptionFormat(), -1, TYMED_HGLOBAL),
            "DropDescription is offered (the shell's copy <name> of the drop)");
      CHECK(asks(urlWideFormat(), -1, TYMED_HGLOBAL),
            "UniformResourceLocatorW is offered (the item as a file:/// url)");
      CHECK(asks(urlAnsiFormat(), -1, TYMED_HGLOBAL), "UniformResourceLocator is offered too");

      auto grab = [&](UINT cf, LONG lindex) {
         FORMATETC  q{};
         q.cfFormat = CLIPFORMAT(cf);
         q.ptd      = nullptr;
         q.dwAspect = DVASPECT_CONTENT;
         q.lindex   = lindex;
         q.tymed    = TYMED_HGLOBAL;
         STGMEDIUM  g{};
         return SUCCEEDED(obj->GetData(&q, &g)) ? g : STGMEDIUM{};
      };
      if (STGMEDIUM g = grab(inShellDragLoopFormat(), -1); g.tymed == TYMED_HGLOBAL && g.hGlobal) {
         const DWORD *v = static_cast<const DWORD *>(GlobalLock(g.hGlobal));
         CHECK(v && *v == 1, "InShellDragLoop answers 1 (%u)", v ? *v : 0u);
         GlobalUnlock(g.hGlobal);
         ReleaseStgMedium(&g);
      } else {
         CHECK(false, "the drag flag could not be read back from the data object");
      }
      if (STGMEDIUM g = grab(dropDescriptionFormat(), -1); g.tymed == TYMED_HGLOBAL && g.hGlobal) {
         struct Description {
            INT     type;
            DWORD   version;
            wchar_t sz_type[16];
            wchar_t sz_text[260];
         };
         const auto *d = static_cast<const Description *>(GlobalLock(g.hGlobal));
         CHECK(d && d->type == 1 && d->version == 1, "the description says copy/version 1 (%d,%lu)",
               d ? int(d->type) : -1, d ? DWORD(d->version) : 0ul);
         CHECK(d && d->sz_type[0] == L'c' && d->sz_type[1] == L'o', "the verb is \"copy\" (%ls)",
               d ? d->sz_type : L"");
         CHECK(d && _wcsicmp(d->sz_text, leaf.c_str()) == 0, "the description names %ls",
               d ? d->sz_text : L"");
         GlobalUnlock(g.hGlobal);
         ReleaseStgMedium(&g);
      } else {
         CHECK(false, "the drop description could not be read back");
      }
      if (STGMEDIUM g = grab(urlWideFormat(), -1); g.tymed == TYMED_HGLOBAL && g.hGlobal) {
         const auto *u = static_cast<const wchar_t *>(GlobalLock(g.hGlobal));
         const bool   ok = u && wcsstr(u, L"file:///") == u
                        && wcsstr(u, leaf.c_str()) != nullptr
                        && wcsstr(u, L"\\") == nullptr;
         CHECK(ok, "the url is the file with forward slashes (%ls)", u ? u : L"");
         GlobalUnlock(g.hGlobal);
         ReleaseStgMedium(&g);
      } else {
         CHECK(false, "the url could not be read back");
      }

      // CF_HDROP carries the point the pointer stood on: a host that asks DragQueryPoint
      // where to place the item reads that, and (0,0) puts it at the top left corner of
      // the arrange - accepted, but out of sight.
      IDataObject *pointed = nullptr;
      if (createFileDataObject(one, &pointed, POINT{77, 88}) && pointed) {
         FORMATETC w{};
         w.cfFormat = CLIPFORMAT(CF_HDROP);
         w.ptd      = nullptr;
         w.dwAspect = DVASPECT_CONTENT;
         w.lindex   = -1;
         w.tymed    = TYMED_HGLOBAL;
         STGMEDIUM g{};
         if (SUCCEEDED(pointed->GetData(&w, &g)) && g.tymed == TYMED_HGLOBAL && g.hGlobal) {
            auto     *df  = static_cast<DROPFILES *>(GlobalLock(g.hGlobal));
            // The point that travels is the one the pointer stands on **when the target
            // reads the list**, not where the drag was picked up: a host that places the
            // item by `DragQueryPoint` puts it at this point, and a stale one (inside
            // the plug-in's own window) lands it in a part of the arrange nobody is
            // looking at. 77,88 is only the fallback here.
            POINT      now{};
            const bool have     = GetCursorPos(&now) != FALSE;
            const bool point_ok = df && (have ? (df->pt.x == now.x && df->pt.y == now.y)
                                              : (df->pt.x == 77 && df->pt.y == 88));
            CHECK(point_ok, "the drag point inside CF_HDROP follows the pointer (%d,%d, cursor %d,%d)",
                  df ? int(df->pt.x) : 0, df ? int(df->pt.y) : 0, int(now.x), int(now.y));
            GlobalUnlock(g.hGlobal);
         } else {
            CHECK(false, "CF_HDROP could not be read back from the data object");
         }
         ReleaseStgMedium(&g);
         pointed->Release();
      } else {
         CHECK(false, "a data object with a drag point can be built");
      }

      obj->Release();
   }

   // The shell route: the shell's own object for this file, behind the wrapper a drag
   // puts in front of it. For a file system item the shell carries CF_HDROP, the id list
   // and the drop effects - but not the drag-state formats a careful target reads first,
   // nor the group descriptor. Those come from ours, and CF_HDROP gets the live pointer
   // written into it: this is what a host sees when the log says `route=shell...`.
   {
      IDataObject *shell = nullptr;
      if (createShellDataObject(file, &shell, POINT{11, 22}) && shell) {
         auto askShell = [&](UINT cf, LONG lindex, DWORD tymed) {
            FORMATETC q{};
            q.cfFormat = CLIPFORMAT(cf);
            q.ptd      = nullptr;
            q.dwAspect = DVASPECT_CONTENT;
            q.lindex   = lindex;
            q.tymed    = tymed;
            return shell->QueryGetData(&q) == S_OK;
         };
         auto grabShell = [&](UINT cf, LONG lindex, DWORD tymed) {
            FORMATETC  q{};
            q.cfFormat = CLIPFORMAT(cf);
            q.ptd      = nullptr;
            q.dwAspect = DVASPECT_CONTENT;
            q.lindex   = lindex;
            q.tymed    = tymed;
            STGMEDIUM  m{};
            return SUCCEEDED(shell->GetData(&q, &m)) ? m : STGMEDIUM{};
         };

         CHECK(askShell(CF_HDROP, -1, TYMED_HGLOBAL), "the shell route offers the path");
         CHECK(askShell(inShellDragLoopFormat(), -1, TYMED_HGLOBAL),
               "the shell route offers InShellDragLoop as well - we answer what the shell refuses");
         if (STGMEDIUM m = grabShell(inShellDragLoopFormat(), -1, TYMED_HGLOBAL);
             m.tymed == TYMED_HGLOBAL && m.hGlobal) {
            const DWORD *v = static_cast<const DWORD *>(GlobalLock(m.hGlobal));
            CHECK(v && *v == 1, "the shell route answers InShellDragLoop with 1 (%u)", v ? *v : 0u);
            GlobalUnlock(m.hGlobal);
            ReleaseStgMedium(&m);
         } else {
            CHECK(false, "the supplemented drag flag could not be read on the shell route");
         }
         if (STGMEDIUM m = grabShell(dropDescriptionFormat(), -1, TYMED_HGLOBAL);
             m.tymed == TYMED_HGLOBAL && m.hGlobal) {
            CHECK(GlobalSize(m.hGlobal) >= sizeof(INT) + sizeof(DWORD) + 16 * sizeof(wchar_t),
                  "the shell route carries a drop description (%zu bytes)", GlobalSize(m.hGlobal));
            ReleaseStgMedium(&m);
         } else {
            CHECK(false, "the drop description could not be read on the shell route");
         }
         if (STGMEDIUM m = grabShell(CF_HDROP, -1, TYMED_HGLOBAL);
             m.tymed == TYMED_HGLOBAL && m.hGlobal) {
            auto    *dfp  = static_cast<DROPFILES *>(GlobalLock(m.hGlobal));
            wchar_t  path[MAX_PATH * 8] = {0};
            if (dfp)
               DragQueryFileW(reinterpret_cast<HDROP>(dfp), 0, path, MAX_PATH * 8);
            POINT      now{};
            const bool have     = GetCursorPos(&now) != FALSE;
            const bool point_ok = dfp && (have ? (dfp->pt.x == now.x && dfp->pt.y == now.y)
                                               : (dfp->pt.x == 11 && dfp->pt.y == 22));
            CHECK(dfp && _wcsicmp(path, file.c_str()) == 0, "the shell's list names the file (%ls)",
                  path);
            CHECK(point_ok, "the shell's list is rewritten with the live pointer (%d,%d)",
                  dfp ? int(dfp->pt.x) : 0, dfp ? int(dfp->pt.y) : 0);
            GlobalUnlock(m.hGlobal);
            ReleaseStgMedium(&m);
         } else {
            CHECK(false, "CF_HDROP could not be read on the shell route");
         }

         // A format neither of us carries: the refusal is the shell's, so the ask list
         // quotes the shell's code instead of blaming our payload for it.
         dragResetAsks();
         CHECK(!askShell(RegisterClipboardFormatW(L"EZMV not a format we carry"), -1, TYMED_HGLOBAL),
               "a format nobody carries stays refused on the shell route");
         CHECK(dragAskedText().find("answered OLE 0x") != std::string::npos,
               "the shell's own refusal is written with its code (%s)", dragAskedText().c_str());

         IEnumFORMATETC *en = nullptr;
         if (SUCCEEDED(shell->EnumFormatEtc(DATADIR_GET, &en)) && en) {
            FORMATETC got[64];
            ULONG     n = 0;
            en->Next(64, got, &n);
            en->Release();
            bool hdrop = false, loop = false, urlw = false;
            for (ULONG i = 0; i < n; ++i) {
               if (got[i].cfFormat == CF_HDROP)
                  hdrop = true;
               if (got[i].cfFormat == CLIPFORMAT(inShellDragLoopFormat()))
                  loop = true;
               if (got[i].cfFormat == CLIPFORMAT(urlWideFormat()))
                  urlw = true;
            }
            CHECK(hdrop, "the enumeration there holds CF_HDROP (%u formats)", n);
            CHECK(loop && urlw,
                  "and the formats we supplement, so a target that enumerates first finds them");
         } else {
            CHECK(false, "the shell route can enumerate its formats");
         }
         shell->Release();
      } else {
         CHECK(false, "the shell's data object for the file could be built");
      }
   }

   // The one line a report should quote: route, OLE code, effect, how long the loop was
   // open, the verdict, the window that took the file, the number of format requests and
   // the CF_HDROP point that went out (where a host placing by DragQueryPoint put it).
   {
      IDataObject *again = nullptr;
      if (createFileDataObject(one, &again, POINT{9, 9}) && again) {
         FORMATETC  q{};
         q.cfFormat = CF_HDROP;
         q.ptd      = nullptr;
         q.dwAspect = DVASPECT_CONTENT;
         q.lindex   = -1;
         q.tymed    = TYMED_HGLOBAL;
         STGMEDIUM  m{};
         CHECK(again->GetData(&q, &m) == S_OK, "a list goes out, so the point is known");
         ReleaseStgMedium(&m);
         again->Release();
      }
      const std::string line = dragResultLine("shell(default source)", S_OK, DROPEFFECT_COPY, 1234,
                                              "dropped (a window took the file)",
                                              "REAPERTrackListWindow \"trackview\"", 45);
      CHECK(line.find("route=shell(default source)") != std::string::npos,
            "the result names the route (%s)", line.c_str());
      CHECK(line.find("ole=0x00000000") != std::string::npos, "the result names the OLE code");
      CHECK(line.find("effect=1") != std::string::npos, "the result names the effect");
      CHECK(line.find("loop_ms=1234") != std::string::npos, "the result says how long the loop ran");
      CHECK(line.find("taker=REAPERTrackListWindow") != std::string::npos, "the result names the taker");
      CHECK(line.find("requests=45") != std::string::npos, "the result counts the requests");
      CHECK(line.find("hdrop_point=not handed") == std::string::npos,
            "and it holds the point once a list went out (%s)", line.c_str());
      CHECK(dragLastResult().empty(), "the plug-in log line is still for the plug-in to fill (%s)",
            dragLastResult().c_str());
   }

   // The ANSI descriptor names the same file the wide one does, in the 32 bit shell
   // struct a target may be reading.
   if (HGLOBAL ha = fileGroupDescriptorABuffer(one)) {
      const auto *grp = static_cast<const FILEGROUPDESCRIPTORA *>(GlobalLock(ha));
      CHECK(grp && grp->cItems == 1, "the ANSI descriptor groups %u item(s)", grp ? grp->cItems : 0u);
      CHECK(grp && strcmp(grp->fgd[0].cFileName, "tmselftest_drag.mid") == 0,
            "the ANSI descriptor names %s", grp ? grp->fgd[0].cFileName : "?");
      CHECK(grp && (grp->fgd[0].dwFlags & FD_FILESIZE) != 0 && grp->fgd[0].nFileSizeLow == DWORD(bytes.size()),
            "the ANSI descriptor carries the %u byte size", grp ? grp->fgd[0].nFileSizeLow : 0u);
      GlobalUnlock(ha);
      GlobalFree(ha);
   } else {
      CHECK(false, "the ANSI descriptor could be built");
   }

   // "Shell IDList Array": the item as a shell item, so a target that resolves the
   // drag through IShellFolder finds the very same file.
   if (HGLOBAL cid = shellIdListBuffer(one)) {
      const auto *d    = static_cast<const DWORD *>(GlobalLock(cid));
      const size_t sz  = GlobalSize(cid);
      const bool   okh = d && d[0] == 1 && d[1] < DWORD(sz) && d[2] < DWORD(sz);
      std::wstring back;
      if (okh) {
         auto *base = static_cast<unsigned char *>(GlobalLock(cid));
         auto *abs  = reinterpret_cast<PIDLIST_ABSOLUTE>(base + d[2]);
         wchar_t path[MAX_PATH * 8] = {0};
         if (SHGetPathFromIDListW(abs, path))
            back = path;
         CHECK(base + d[1] < base + d[2], "the relative id list sits before the absolute one");
      }
      CHECK(_wcsicmp(back.c_str(), file.c_str()) == 0, "the shell id list resolves to the file (%ls)",
            back.c_str());
      GlobalUnlock(cid);
      GlobalFree(cid);
   } else {
      CHECK(false, "the shell id list could be built");
   }

   // The line the plug-in writes into the log when a drag is armed: what is on offer,
   // and what stands inside the file it offers.
   const std::string offer = dragPayloadSummary(file);
   CHECK(offer.find("CF_HDROP") != std::string::npos, "the offer names CF_HDROP (%s)", offer.c_str());
   CHECK(offer.find("FileGroupDescriptorW") != std::string::npos, "the offer names FileGroupDescriptorW");
   CHECK(offer.find("FileGroupDescriptor") != std::string::npos, "the offer names the ANSI descriptor");
   CHECK(offer.find("FileContents") != std::string::npos, "the offer names FileContents");
   CHECK(offer.find("Shell IDList Array") != std::string::npos, "the offer names Shell IDList Array");
   CHECK(offer.find("Preferred DropEffect") != std::string::npos, "the offer names Preferred DropEffect");
   CHECK(offer.find("Logical Performed DropEffect") != std::string::npos,
         "the offer names the drop effect with the documented spelling");
   CHECK(offer.find("InShellDragLoop") != std::string::npos, "the offer names InShellDragLoop");
   CHECK(offer.find("DropDescription") != std::string::npos, "the offer names DropDescription");
   CHECK(offer.find("UniformResourceLocatorW") != std::string::npos, "the offer names the url form");
   CHECK(offer.find("bytes") != std::string::npos, "the offer carries the file size (%s)", offer.c_str());
   CHECK(offer.find("8 notes") != std::string::npos, "the offer says how many notes the file holds (%s)", offer.c_str());
   CHECK(offer.find("keys 36..43") != std::string::npos, "the offer carries the key range");
   CHECK(offer.find("9600 ppq") != std::string::npos, "the offer carries the ppq");
   CHECK(offer.find("NO NOTE") == std::string::npos, "a file with notes is not called out as empty");

   // A valid .mid holding no note is taken by any host and leaves nothing on the track:
   // the offer has to say so, because that is the report "no error, but nothing came".
   {
      MidiData bare;
      bare.division = 9600;
      bare.bpm      = 120.0;
      const std::vector<uint8_t> bare_bytes = buildMidi(bare);
      const std::wstring         bare_file  = std::wstring(tmp) + L"tmselftest_bare_drag.mid";
      CHECK(writeFileBytes(bare_file, bare_bytes.data(), bare_bytes.size()),
            "a file with no note was written for the offer to read");
      const std::string bare_offer = dragPayloadSummary(bare_file);
      CHECK(bare_offer.find("0 notes") != std::string::npos, "the offer counts 0 notes (%s)", bare_offer.c_str());
      CHECK(bare_offer.find("NO NOTE") != std::string::npos, "the offer calls out that nothing can appear");
      DeleteFileW(bare_file.c_str());
   }

   // What the target named: the data object keeps that list, which is the difference
   // between a host that read our file and a host that never asked for it.
   dragResetAsks();
   {
      IDataObject *asked = nullptr;
      if (createFileDataObject(one, &asked) && asked) {
         FORMATETC w{};
         w.cfFormat = CLIPFORMAT(CF_HDROP);
         w.ptd      = nullptr;
         w.dwAspect = DVASPECT_CONTENT;
         w.lindex   = -1;
         w.tymed    = TYMED_HGLOBAL;
         CHECK(asked->QueryGetData(&w) == S_OK, "CF_HDROP is asked for and answered");
         STGMEDIUM g{};
         CHECK(asked->GetData(&w, &g) == S_OK, "CF_HDROP is handed over");
         ReleaseStgMedium(&g);

         FORMATETC none{};
         none.cfFormat = CLIPFORMAT(RegisterClipboardFormatW(L"EZMV not a format we carry"));
         none.ptd      = nullptr;
         none.dwAspect = DVASPECT_CONTENT;
         none.lindex   = -1;
         none.tymed    = TYMED_HGLOBAL;
         CHECK(asked->QueryGetData(&none) == DV_E_FORMATETC, "a format we do not carry is refused");

         // The medium the target named belongs in the line: a format that is here but
         // not in the shape asked for is not "no such thing", and that difference is
         // exactly what a host that reads nothing looks like.
         FORMATETC wrong{};
         wrong.cfFormat = CLIPFORMAT(CF_HDROP);
         wrong.ptd      = nullptr;
         wrong.dwAspect = DVASPECT_CONTENT;
         wrong.lindex   = -1;
         wrong.tymed    = TYMED_ISTREAM; // the file list is never handed out as a stream
         CHECK(asked->QueryGetData(&wrong) != S_OK, "CF_HDROP asked as a stream is refused");
         CHECK(dragAskedCount() >= 3, "%u format request(s) reached the data object",
               unsigned(dragAskedCount()));
         const size_t mark = dragAskMark();
         CHECK(asked->QueryGetData(&w) == S_OK, "the same format can be asked again");
         CHECK(dragAskedSince(mark) == "nothing was asked of us",
               "a repeat adds no line of its own (%s)", dragAskedSince(mark).c_str());

         const std::string list = dragAskedText();
         CHECK(list.find("CF_HDROP (given)") != std::string::npos, "the asked list names CF_HDROP (%s)", list.c_str());
         CHECK(list.find("we have no such thing") != std::string::npos, "the asked list marks what was refused");
         CHECK(list.find("CF_HDROP asking ISTREAM (we can give it as HGLOBAL)") != std::string::npos,
               "the asked list names the medium that was refused (%s)", list.c_str());
         asked->Release();
      } else {
         CHECK(false, "a data object can be built for the asked list");
      }
   }
   dragResetAsks();
   CHECK(dragAskedText() == "nothing was asked of us", "the asked list starts empty again (%s)",
         dragAskedText().c_str());

   // 8. Which parts of a host are not the arrange area, read from a running REAPER
   //    (tools\dnd_probe.ps1): REAPERTrackListWindow is the track view itself - the
   //    right place to let go - while the track panel, the mixer and the docks are not.
   CHECK(arrangeViewHint(L"REAPERTrackListWindow").empty(),
         "the track view of REAPER is the place to drop, not a warning (%ls)",
         arrangeViewHint(L"REAPERTrackListWindow").c_str());
   CHECK(arrangeViewHint(L"REAPERwnd").empty(),
         "the main window of REAPER (the track view lives inside it) is not warned about");
   CHECK(!arrangeViewHint(L"REAPERTCPDisplay").empty(), "the track panel of REAPER is recognised");
   CHECK(!arrangeViewHint(L"REAPERMCPDisplay").empty(), "a mixer strip of REAPER is recognised");
   CHECK(!arrangeViewHint(L"REAPERVirtWndDlgHost").empty(), "a toolbar or dock of REAPER is recognised");
   CHECK(!arrangeViewHint(L"#32770").empty(), "a dialog of the host is recognised too");
   CHECK(arrangeViewHint(std::wstring()).empty(), "an unknown window gets no hint");

   // 9. The drag log: the plain text report the plug-in writes for the case "the drop
   //    was accepted and nothing appeared". EZMV_SETTINGS points it at a scratch file so
   //    the test does not write into the user's settings folder.
   {
      wchar_t tmp[MAX_PATH] = {0};
      GetTempPathW(MAX_PATH, tmp);
      const std::wstring dir  = std::wstring(tmp) + L"tmselftest_dndlog";
      const std::wstring ini  = dir + L"\\" + kSettingsFileName;
      const DWORD        made = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
      CHECK(made == ERROR_SUCCESS || made == ERROR_ALREADY_EXISTS, "the scratch settings folder exists (%lu)", made);
      SetEnvironmentVariableW(L"EZMV_SETTINGS", ini.c_str());

      const std::wstring log_path = dndLogPath();
      CHECK(_wcsicmp(log_path.c_str(), (dir + L"\\dnd_debug.log").c_str()) == 0,
            "the drag log sits beside the settings ini (%ls)", log_path.c_str());
      DeleteFileW(log_path.c_str());

      dndLog("selftest: a line for the log");
      std::vector<uint8_t> raw;
      CHECK(readFileBytes(log_path, raw) && !raw.empty(), "the drag log was written (%zu bytes)", raw.size());
      const std::string text(raw.begin(), raw.end());
      CHECK(text.find("selftest: a line for the log") != std::string::npos, "the line is in the file");
      CHECK(text.find("drag & drop log") != std::string::npos, "the file opens with a header");
      CHECK(text.find("EZ-MIDIViewer: drag & drop log") != std::string::npos,
            "and the header names the tool that wrote it (%s)", text.substr(0, 46).c_str());
      CHECK(text.find("pid ") != std::string::npos, "every line is stamped with the process");
      CHECK(text.find('-') != std::string::npos && text.find(':') != std::string::npos,
            "every line carries a time stamp");

      // A report stays readable: the file is cut back when it outgrows a quarter of a
      // megabyte, and the header comes back with it.
      {
         std::vector<uint8_t> big(300000, 'x');
         CHECK(writeFileBytes(log_path, big.data(), big.size()), "an oversized log was written");
         dndLog("selftest: after an oversized log");
         std::vector<uint8_t> cut;
         CHECK(readFileBytes(log_path, cut) && cut.size() < big.size(),
               "the oversized log was cut back (%zu bytes)", cut.size());
         const std::string cut_text(cut.begin(), cut.end());
         CHECK(cut_text.find("---- EZ-MIDIViewer: drag & drop log ----") == 0,
               "the cut file opens with the header again (%hs)",
               cut_text.substr(0, 48).c_str());
         CHECK(cut_text.find("selftest: after an oversized log") != std::string::npos,
               "and holds the new line");
      }

      const std::string chain = windowChainText(nullptr, POINT{1, 1});
      CHECK(chain.find("pointer 1,1") != std::string::npos, "the window chain names the point (%s)",
            chain.c_str());

      SetEnvironmentVariableW(L"EZMV_SETTINGS", ini.c_str()); // stays pointed at the scratch
      DeleteFileW(log_path.c_str());
      RemoveDirectoryW(dir.c_str());
   }

   DeleteFileW(file.c_str());
}

// ------------------------------------------------- the colour scheme of the window
// ------------------------------------------- handed to a drop target by hand
// A host that cannot run OLE's modal drag loop answers with DRAGDROP_S_CONTINUE at
// once, and no window is ever asked for the file. The plug-in then hands the file to
// the drop target of the window the pointer came up over itself: DragEnter / DragOver
// / Drop, carrying the very same shell payload. A window of this test with a
// recording target registered on it stands in for that host window.
class RecordingDropTarget final : public IDropTarget {
public:
   explicit RecordingDropTarget(DWORD answer) : _answer(answer) {}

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
      last_pt = pt;
      readOffer(data);
      if (effect)
         *effect = _answer;
      return S_OK;
   }
   HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD *effect) override {
      ++overs;
      last_pt = pt;
      if (effect)
         *effect = _answer;
      return S_OK;
   }
   HRESULT STDMETHODCALLTYPE DragLeave() override {
      ++leaves;
      return S_OK;
   }
   HRESULT STDMETHODCALLTYPE Drop(IDataObject *data, DWORD, POINTL pt, DWORD *effect) override {
      ++drops;
      last_pt = pt;
      readOffer(data);
      if (effect)
         *effect = _answer;
      return S_OK;
   }

   // what the object in front of us carries: the path, the name, the bytes
   void readOffer(IDataObject *data) {
      if (!data)
         return;
      FORMATETC f{};
      f.dwAspect = DVASPECT_CONTENT;
      f.lindex   = -1;
      f.tymed    = TYMED_HGLOBAL;
      f.cfFormat = CLIPFORMAT(CF_HDROP);
      STGMEDIUM m{};
      if (SUCCEEDED(data->GetData(&f, &m)) && m.tymed == TYMED_HGLOBAL && m.hGlobal) {
         const HANDLE hd = GlobalLock(m.hGlobal);
         if (hd) {
            wchar_t path[MAX_PATH * 8] = {0};
            if (DragQueryFileW(static_cast<HDROP>(hd), 0, path, MAX_PATH * 8) > 0)
               hdrop_path = path;
            file_count = DragQueryFileW(static_cast<HDROP>(hd), 0xFFFFFFFF, nullptr, 0);
            GlobalUnlock(m.hGlobal);
         }
         ReleaseStgMedium(&m);
      }
      f.cfFormat = CLIPFORMAT(fileDescriptorFormat());
      if (SUCCEEDED(data->GetData(&f, &m)) && m.tymed == TYMED_HGLOBAL && m.hGlobal) {
         const auto *grp = static_cast<const FILEGROUPDESCRIPTORW *>(GlobalLock(m.hGlobal));
         if (grp && grp->cItems > 0)
            desc_name = grp->fgd[0].cFileName;
         GlobalUnlock(m.hGlobal);
         ReleaseStgMedium(&m);
      }
      FORMATETC  c{};
      c.cfFormat = CLIPFORMAT(fileContentsFormat());
      c.dwAspect = DVASPECT_CONTENT;
      c.lindex   = 0;
      c.tymed    = DWORD(TYMED_ISTREAM | TYMED_HGLOBAL);
      STGMEDIUM  b{};
      if (SUCCEEDED(data->GetData(&c, &b))) {
         if (b.tymed == TYMED_ISTREAM && b.pstm) {
            STATSTG st{};
            if (SUCCEEDED(b.pstm->Stat(&st, STATFLAG_NONAME)))
               content_bytes = size_t(st.cbSize.QuadPart);
         } else if (b.tymed == TYMED_HGLOBAL && b.hGlobal)
            content_bytes = size_t(GlobalSize(b.hGlobal));
         ReleaseStgMedium(&b);
      }
   }

   int            enters = 0, overs = 0, leaves = 0, drops = 0;
   POINTL         last_pt{};
   std::wstring   hdrop_path, desc_name;
   ULONG          file_count    = 0;
   size_t         content_bytes = 0;

private:
   long  _ref    = 1;
   DWORD _answer = DROPEFFECT_COPY;
};

static LRESULT CALLBACK selftestWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
   return DefWindowProcW(h, m, w, l);
}

// A window off the visible desktop, to play the part of a host's window.
static HWND makeSelftestWindow(const wchar_t *title) {
   static bool registered = false;
   if (!registered) {
      WNDCLASSEXW wc{};
      wc.cbSize        = sizeof(wc);
      wc.lpfnWndProc   = selftestWndProc;
      wc.hInstance     = GetModuleHandleW(nullptr);
      wc.lpszClassName = L"EZMVSelftestDropWindow";
      if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
         return nullptr;
      registered = true;
   }
   return CreateWindowExW(0, L"EZMVSelftestDropWindow", title, WS_OVERLAPPEDWINDOW, -32000, -32000,
                          240, 160, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// A window that takes the file the way an older host does: no OLE drop target at all,
// just the plain WM_DROPFILES message Explorer's drops arrive in. What it read is kept
// in the two globals so the test can look at it.
static wchar_t g_msgFile[MAX_PATH * 4] = {};
static int     g_msgCount              = 0;

static LRESULT CALLBACK selftestMsgWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
   if (m == WM_DROPFILES) {
      ++g_msgCount;
      const HDROP hd = reinterpret_cast<HDROP>(w);
      DragQueryFileW(hd, 0, g_msgFile, MAX_PATH * 4);
      DragFinish(hd); // the block belongs to the receiver: this is what frees it
      return 0;
   }
   return DefWindowProcW(h, m, w, l);
}

static HWND makeSelftestMsgWindow(const wchar_t *title) {
   static bool registered = false;
   if (!registered) {
      WNDCLASSEXW wc{};
      wc.cbSize        = sizeof(wc);
      wc.lpfnWndProc   = selftestMsgWndProc;
      wc.hInstance     = GetModuleHandleW(nullptr);
      wc.lpszClassName = L"EZMVSelftestMsgWindow";
      if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
         return nullptr;
      registered = true;
   }
   return CreateWindowExW(0, L"EZMVSelftestMsgWindow", title, WS_OVERLAPPEDWINDOW, -32000, -32000,
                          240, 160, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

static void testHandedDrop() {
   std::printf("[handed to the host by hand]\n");

   MidiData md;
   md.division = 9600;
   md.bpm      = 120.0;
   for (int i = 0; i < 4; ++i) {
      Note n;
      n.tick = double(i * 9600);
      n.dur  = 4800.0;
      n.key  = 36 + i;
      n.vel  = 100;
      md.notes.push_back(n);
   }
   const std::vector<uint8_t> bytes = buildMidi(md);
   wchar_t                    tmp[MAX_PATH] = {0};
   GetTempPathW(MAX_PATH, tmp);
   const std::wstring file = std::wstring(tmp) + L"tmselftest_hand.mid";
   CHECK(writeFileBytes(file, bytes.data(), bytes.size()), "the file to hand over was written");
   const std::wstring leaf = file.substr(file.find_last_of(L"\\/") + 1);

   oleEnsureFullInit(); // a drop target is OLE

   HWND w = makeSelftestWindow(L"tmselftest arrange");
   CHECK(w != nullptr, "the stand-in host window exists");
   if (!w)
      return;
   // (a) a window whose drop target wants the file: this is the DAW's arrange view
   RecordingDropTarget *accept = new RecordingDropTarget(DROPEFFECT_COPY);
   CHECK(SUCCEEDED(RegisterDragDrop(w, accept)), "a drop target is registered on it");

   HandDropResult res;
   std::wstring   err;
   const POINT    where{1234, 4321};
   const bool     took = dropFileOnWindow(w, file, where, &res, &err);
   CHECK(took, "the file reaches that target with no drag loop running: %ls", err.c_str());
   CHECK(res.asked && !res.foreign, "the target was reached inside this process");
   CHECK(res.effect == DROPEFFECT_COPY, "it answered effect %lu", unsigned long(res.effect));
   CHECK(accept->drops == 1, "Drop ran %d time(s), after %d DragEnter", accept->drops, accept->enters);
   CHECK(_wcsicmp(accept->hdrop_path.c_str(), file.c_str()) == 0,
         "CF_HDROP carries the path (%ls)", accept->hdrop_path.c_str());
   CHECK(accept->file_count == 1, "the drop list holds %u file(s)", accept->file_count);
   CHECK(accept->desc_name == leaf, "the group descriptor names %ls", accept->desc_name.c_str());
   CHECK(accept->content_bytes == bytes.size(), "the contents are %zu of %zu bytes",
         accept->content_bytes, bytes.size());
   CHECK(accept->last_pt.x == 1234 && accept->last_pt.y == 4321,
         "the point the pointer stood on travelled with it (%ld,%ld)",
         LONG(accept->last_pt.x), LONG(accept->last_pt.y));
   CHECK(res.window.find(L"tmselftest arrange") != std::wstring::npos,
         "the result names the window it went to (%ls)", res.window.c_str());
   CHECK(!res.lookup.empty(), "the result says how that target was found (%s)", res.lookup.c_str());
   CHECK(res.queries >= 3, "the target read %u format request(s) off our data object",
         unsigned(res.queries));
   CHECK(res.asked_text.find("CF_HDROP (given)") != std::string::npos,
         "and the record names what it read (%s)", res.asked_text.c_str());
   CHECK(res.cls == L"EZMVSelftestDropWindow", "the window class travels with the result (%ls)",
         res.cls.c_str());
   CHECK(res.view_hint.empty(), "a stand-in host window gets no arrange warning (%ls)",
         res.view_hint.c_str());
   RevokeDragDrop(w);

   // (b) a window whose target wants nothing: it must not be dropped on
   HWND w2 = makeSelftestWindow(L"tmselftest toolbar");
   RecordingDropTarget *refuse = new RecordingDropTarget(DROPEFFECT_NONE);
   CHECK(SUCCEEDED(RegisterDragDrop(w2, refuse)), "a refusing target is registered too");
   err.clear();
   const bool took2 = dropFileOnWindow(w2, file, where, &res, &err);
   CHECK(!took2, "a window that does not want the file says so (%ls)", err.c_str());
   CHECK(refuse->drops == 0, "and it was never dropped on (%d Drop calls)", refuse->drops);
   CHECK(err.find(L"drop effect none") != std::wstring::npos,
         "the reason names drop effect none (%ls)", err.c_str());
   RevokeDragDrop(w2);

   // (c) a window with no drop target at all, and no window
   HWND w3 = makeSelftestWindow(L"tmselftest plain");
   err.clear();
   CHECK(!dropFileOnWindow(w3, file, where, &res, &err), "a window with no drop target takes nothing");
   CHECK(err.find(L"drop target") != std::wstring::npos,
         "and the reason says who has none (%ls)", err.c_str());
   err.clear();
   CHECK(!dropFileOnWindow(nullptr, file, where, &res, &err), "no window at all is refused");

   // (e) the plain file message, for a host that watches for WM_DROPFILES instead of
   //     registering an OLE drop target. This is the door the hand off falls back to
   //     when a target answers "copy" without reading a single format of ours.
   HWND w4 = makeSelftestMsgWindow(L"tmselftest file message");
   CHECK(w4 != nullptr, "a window that reads the file message exists");
   if (w4) {
      g_msgCount = 0;
      g_msgFile[0] = 0;
      HWND         got = nullptr;
      err.clear();
      CHECK(postFileDropMessage(w4, file, where, &got, &err),
            "the file is sent as a file message as well: %ls", err.c_str());
      MSG msg{};
      for (int i = 0; i < 200 && g_msgCount == 0; ++i) {
         while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE) > 0)
            DispatchMessageW(&msg);
         Sleep(2);
      }
      CHECK(g_msgCount == 1, "the window took %d file message(s)", g_msgCount);
      CHECK(_wcsicmp(g_msgFile, file.c_str()) == 0, "the file message carries the path (%ls)",
            g_msgFile);
      CHECK(got == w4, "the message went to the top level window of that chain");
      DestroyWindow(w4);
   }
   err.clear();
   CHECK(!postFileDropMessage(nullptr, file, where, nullptr, &err), "no window at all is refused");
   CHECK(!postFileDropMessage(w3, std::wstring(L"z:\\not\\a\\file.mid"), where, nullptr, &err),
         "a file that is not there is not sent");

   // (d) the helpers behind the message a user reads
   RECT r{};
   GetWindowRect(w3, &r);
   CHECK(pointInWindow(w3, POINT{r.left + 5, r.top + 5}), "a point on the window reads as inside");
   CHECK(!pointInWindow(w3, POINT{r.left - 9000, r.top - 9000}), "a point far away does not");
   CHECK(describeWindow(w3).find(L"tmselftest plain") != std::wstring::npos,
         "a window is named in one line (%ls)", describeWindow(w3).c_str());

   DestroyWindow(w);
   DestroyWindow(w2);
   DestroyWindow(w3);
   accept->Release();
   refuse->Release();
}
#else
static void testDragPayload() {
   std::printf("[drag + clipboard] (the OLE payload is a Windows road)\n");
}
static void testHandedDrop() {
   std::printf("[handed drop] (the hand carried drop is a Windows road)\n");
}
#endif // _WIN32

static void testTheme() {
   std::printf("\n[colour scheme]\n");

   // The scheme this build paints with is a built-in, so a fresh install can always
   // fall back to it and the name "Default" means something.
   const Theme &base = standardTheme();
   CHECK(themeSlotCount() == kThemeSlots, "%d colour slots can be set", kThemeSlots);
   bool tables_line_up = true;
   for (int i = 0; i < kThemeSlots; ++i)
      if (!themeSlotKeys()[i] || !themeSlotNames()[i] || themeSlotKey(i).empty())
         tables_line_up = false;
   CHECK(tables_line_up, "the name and the key tables hold exactly one entry per slot");
   int slot = -1;
   CHECK(themeSlotOf("bg", slot) && slot == TH_BG, "\"bg\" is the background slot (%d)", slot);
   CHECK(themeSlotOf("BTN_ON", slot) && slot == TH_BTN_ON, "a slot key is read case insensitively");
   CHECK(!themeSlotOf("nonsense", slot), "a key that is not one of the slots is refused");
   // the two added in 0.16.2: the way out of a note edit, and the ARRANGE cursor
   CHECK(themeSlotOf("done", slot) && slot == TH_DONE, "the \"done\" key is the VIEWER's way-out button slot (%d)", slot);
   CHECK(themeSlotOf("cursor", slot) && slot == TH_CURSOR, "the \"cursor\" key is the ARRANGE cursor slot (%d)", slot);
   CHECK(base[TH_DONE] == 0xE5C17CFF && base[TH_CURSOR] == 0xD25548FF,
         "both arrive warm by default (done %08X, cursor %08X)", unsigned(base[TH_DONE]), unsigned(base[TH_CURSOR]));
   CHECK(base.name == L"Default", "the built-in scheme is named \"Default\" (got \"%ls\")",
         base.name.c_str());
   CHECK(base[TH_BG] == 0x23262EFF && base[TH_TEXT] == 0xE6E9F0FF,
         "the built-in scheme carries the colours this window has always had");

   // the file form: six hex digits per slot, plus the name of the scheme
   CHECK(themeColourText(0x23262EFF) == L"23262E", "a colour is written as 23262E (got \"%ls\")",
         themeColourText(0x23262EFF).c_str());
   uint32_t rgba = 0;
   CHECK(parseThemeColourText(L"98C379", rgba) && rgba == 0x98C379FF, "RRGGBB reads back opaque");
   CHECK(parseThemeColourText(L"#4FA3D9", rgba) && rgba == 0x4FA3D9FF, "a leading # is allowed");
   CHECK(parseThemeColourText(L"e6e9f0", rgba) && rgba == 0xE6E9F0FF, "hex digits may be lower case");
   CHECK(!parseThemeColourText(L"12345", rgba), "five digits are not a colour");
   CHECK(!parseThemeColourText(L"zzzzzz", rgba), "not hex is not a colour");

   // the lightness steps of the - / + buttons, and readable text on any colour
   const uint32_t mid  = 0x808080FF;
   const uint32_t up   = themeShiftLightness(mid, 0.5);
   const uint32_t down = themeShiftLightness(mid, -0.5);
   CHECK(((up >> 24) & 0xFF) > 0x80 && ((down >> 24) & 0xFF) < 0x80,
         "- / + move a colour away from the middle in both directions");
   CHECK(themeShiftLightness(mid, 4.0) == themeShiftLightness(mid, 1.0),
         "a step past the range is taken as far as it goes");
   CHECK((up & 0xFF) == 0xFF && (down & 0xFF) == 0xFF, "a scheme colour stays opaque");
   CHECK(themeTextColor(0x23262EFF) == 0xE6E9F0FF, "a dark colour gets the light labels");
   CHECK(themeTextColor(0xE6E9F0FF) == 0x1B1E26FF, "a light colour gets the dark labels");
   bool standard_is_cyclable = true;
   for (int i = 0; i < kThemeSlots; ++i) {
      const std::vector<uint32_t> &ramp  = themeCandidates(i);
      bool                         found = false;
      for (uint32_t c : ramp)
         if (c == base[i])
            found = true;
      if (ramp.empty() || !found)
         standard_is_cyclable = false;
   }
   CHECK(standard_is_cyclable,
         "every slot can be cycled back to the colour the built-in scheme gives it");

   // The colour editor paints one swatch per candidate of the row (0.15.3): a ramp longer than
   // the row has room for would hide colours again, which is exactly what "only seven of them
   // show up" was. The row of the editor holds sixteen (gui.h: kColMaxCandidates).
   bool every_ramp_fits = true;
   int  widest          = 0;
   for (int i = 0; i < kThemeSlots; ++i) {
      const int n = int(themeCandidates(i).size());
      if (n > widest)
         widest = n;
      if (n > 16)
         every_ramp_fits = false;
   }
   CHECK(every_ramp_fits, "every ramp fits the row of the colour editor (%d colours at the widest)", widest);
   CHECK(widest > 7, "and the ramps are wider than the seven that used to be painted (%d)", widest);

   // "any colour..." answers with a COLORREF (0x00BBGGRR) while a scheme slot is 0xRRGGBBAA: the
   // editor turns one into the other, and the hex the scheme file carries says whether it did.
   const uint32_t picked = (0xC0u << 24) | (0x80u << 16) | (0x40u << 8) | 0xFFu;
   CHECK(themeColourText(picked) == L"C08040",
         "a hand-picked colour is written as the hex of its own red, green and blue ('%ls')",
         themeColourText(picked).c_str());
   uint32_t again = 0;
   CHECK(parseThemeColourText(L"C08040", again) && again == picked, "and that hex reads back into the slot");

   // the system picker speaks COLORREF (0x00BBGGRR), a scheme slot is 0xRRGGBBAA: the editor
   // translates both ways through these two (0.15.3 - read straight through each other, a picked
   // colour arrived as another one, and the picker opened on the wrong colour too).
   CHECK(themeColourFromRef(0x004080C0u) == 0xC08040FFu,
        "the picker's blue-green-red becomes the slot's red-green-blue (%08X)",
        unsigned(themeColourFromRef(0x004080C0u)));
   CHECK(themeRefFromColour(0xC08040FFu) == 0x004080C0u, "and the slot answers the picker's own spelling (%08X)",
         unsigned(themeRefFromColour(0xC08040FFu)));
   bool ref_round_trip = true;
   for (uint32_t r = 0; r < 256; r += 17)
      for (uint32_t g = 0; g < 256; g += 29)
         if (themeRefFromColour(themeColourFromRef((g << 16) | (r << 8) | 0x5Fu)) != ((g << 16) | (r << 8) | 0x5Fu))
            ref_round_trip = false;
   CHECK(ref_round_trip, "a colour handed over by the picker survives the round trip");
   CHECK(themeColourText(themeColourFromRef(0x004080C0u)) == L"C08040",
         "and the scheme file writes the hex of the colour that was picked ('%ls')",
         themeColourText(themeColourFromRef(0x004080C0u)).c_str());
}

// ---------------------------------------------------------------- theme files
// the scheme files: the text form, the folder, and the registered "Default"
static void testThemeFiles() {
   std::printf("\n[colour scheme files]\n");
   const Theme &base = standardTheme();

   Theme        edit = base;
   edit[TH_ACCENT]   = 0xE0A96CFF;
   edit[TH_HEAD]     = 0x2A2418FF;
   const std::wstring text = themeText(L"Warm room", edit);
   CHECK(text.find(L"name=Warm room") != std::wstring::npos, "the file carries the name");
   Theme        back{};
   std::wstring name;
   CHECK(parseThemeText(text, back, name), "the scheme text parses");
   CHECK(name == L"Warm room", "the name came back (\"%ls\")", name.c_str());
   CHECK(back[TH_ACCENT] == 0xE0A96CFF && back[TH_HEAD] == 0x2A2418FF, "the edited colours came back");
   CHECK(back[TH_BG] == base[TH_BG], "a slot the file does not mention keeps the built-in colour");
   Theme        junk{};
   std::wstring junk_name;
   CHECK(!parseThemeText(L"just a sentence, no colour at all\n", junk, junk_name),
         "an unrelated file is refused");
   CHECK(!parseThemeText(L"bg=not_a_colour\n", junk, junk_name), "a colour that is not one is refused");

   wchar_t tmp[MAX_PATH] = {0};
   GetTempPathW(MAX_PATH, tmp);
   const std::wstring dir = std::wstring(tmp) + L"tmselftest_themes";
   CreateDirectoryW(dir.c_str(), nullptr);
   std::wstring err;
   CHECK(saveThemePresetTo(dir, L"Warm room", edit, &err), "the scheme was saved (%ls)", err.c_str());
   CHECK(saveThemePresetTo(dir, L"bad/name:two", edit, &err),
         "an illegal name is cleaned and still saved (%ls)", err.c_str());
   Theme pulled{};
   CHECK(loadThemePresetFrom(dir, L"Warm room", pulled, &err), "the scheme loads again (%ls)",
         err.c_str());
   CHECK(pulled[TH_ACCENT] == 0xE0A96CFF, "the loaded scheme carries the edited accent");
   CHECK(listThemePresetsIn(dir).size() == 2, "both schemes are listed in the folder");
   CHECK(!loadThemePresetFrom(dir, L"not there", pulled, &err) && !err.empty(),
         "a scheme that is not there is refused with a reason");
   CHECK(deleteThemePresetIn(dir, L"Warm room", &err), "the scheme can be deleted");
   CHECK(!loadThemePresetFrom(dir, L"Warm room", pulled, &err), "after deleting it is gone");
   for (const auto &p : listThemePresetsIn(dir))
      deleteThemePresetIn(dir, p, &err);
   RemoveDirectoryW(dir.c_str());

   // "Default" is registered in the preset folder, so it shows up in the list of
   // schemes exactly like one the user saved
   const std::wstring reg = std::wstring(tmp) + L"tmselftest_theme_dir";
   SetEnvironmentVariableW(L"EZMV_THEMES", reg.c_str());
   CHECK(ensureDefaultThemePreset(&err), "the built-in scheme is written as a preset (%ls)",
         err.c_str());
   bool default_found = false;
   for (const auto &p : listThemePresetsIn(themePresetDir()))
      if (p == L"Default")
         default_found = true;
   CHECK(default_found, "\"Default\" is registered as a preset of its own");
   Theme from_file{};
   CHECK(loadThemePresetFrom(themePresetDir(), L"Default", from_file, &err),
         "the registered Default loads (%ls)", err.c_str());
   CHECK(from_file == standardTheme(), "and it is exactly the built-in scheme");
   for (const auto &p : listThemePresetsIn(themePresetDir()))
      deleteThemePresetIn(themePresetDir(), p, &err);
   RemoveDirectoryW(reg.c_str());
   SetEnvironmentVariableW(L"EZMV_THEMES", nullptr);
   CHECK(sanitizePresetName(L"  Warm   Room  ", L"scheme") == L"Warm Room",
         "a scheme name keeps its spaces and collapses the runs");
   CHECK(sanitizePresetName(L"???", L"scheme") == L"scheme", "a name with nothing in it falls back");
}


// ------------------------------------------------- the built-in synth patch
static void testSynthPatch() {
   std::printf("\n[synth patch]\n");

   // The standard kit: the drum keys each name a sound of their own, and every other key is
   // answered once - by the kit's own default, a tone (0.15.2). The kit's output sits at
   // unity, so nothing changes until it is asked for.
   const SynthPatch std_kit = SynthPatch::standard();
   int named_keys = 0;
   for (int k = 0; k < 128; ++k)
      if (drumKindFor(k) != DRUM_TONE)
         ++named_keys;
   CHECK(std_kit.gain == 1.0, "the standard kit neither raises nor lowers the output");
   CHECK(std_kit.tune == 1.0 && std_kit.decay == 1.0 && std_kit.tone == 1.0,
         "the standard kit shapes nothing");
   CHECK(std_kit.mappedCount() == named_keys, "the standard kit names the %d drum keys it has",
         std_kit.mappedCount());
   CHECK(std_kit.defaultSound() == DRUM_TONE, "and answers every other key with a tone");
   CHECK(!std_kit.mapped(1) && std_kit.soundOf(1) == DRUM_TONE,
         "a key outside the drum range has no row: the kit's answer speaks for it");
   CHECK(std_kit.levelOf(1) == std_kit.defaultLevel() && std_kit.defaultLevel() > 0.0,
         "and it is played at the default level (%g)", std_kit.defaultLevel());
   CHECK(std_kit.soundOf(36) == DRUM_KICK, "C1 is the kick");
   CHECK(std_kit.soundOf(38) == DRUM_SNARE, "D1 is the snare");
   CHECK(std_kit.soundOf(42) == DRUM_HAT_CLOSED, "F#1 is the closed hat");
   CHECK(std_kit.soundOf(49) == DRUM_CRASH, "C#2 is the crash");
   CHECK(std_kit.levelOf(36) > 0.0, "every mapped key has a level of its own");
   CHECK(SynthPatch::silent().mappedCount() == 0, "an empty kit has no row at all");
   CHECK(SynthPatch::silent().defaultSound() == DRUM_NONE,
         "and its answer for a key with no row is silence, so it plays nothing");
   CHECK(SynthPatch::silent().soundOf(36) == DRUM_NONE, "which is what such a kit sounds like");

   // "clear map": the whole table emptied at once, the way a kit is started from
   // nothing. What the sounds are worth - the kit's four knobs and the shape of every
   // sound - is left where it was, because that is not what the button is about. The kit's
   // own answer keeps speaking, so clearing the map does not silence the kit (0.15.2).
   {
      SynthPatch empty = SynthPatch::silent();
      CHECK(empty.clearMap() == 0, "an empty kit has nothing to clear (0 keys left)");
      SynthPatch all = SynthPatch::standard();
      all.shapeRef(DRUM_KICK).gain   = 1.7;
      all.shapeRef(DRUM_KICK).length = 0.25;
      all.tune = 1.3;
      const DrumShape kick_shape = all.shapeOf(DRUM_KICK);
      const int      cleared     = all.clearMap();
      CHECK(cleared == named_keys, "\"clear map\" took every row out (%d left the table)", cleared);
      CHECK(all.mappedCount() == 0, "and the kit holds no row at all now (%d)", all.mappedCount());
      CHECK(!all.mapped(36) && all.soundOf(36) == DRUM_TONE && all.levelOf(36) == all.defaultLevel(),
            "a key that lost its row plays the kit's answer, at its level");
      all.silence(36);
      CHECK(all.silenced(36) && all.soundOf(36) == DRUM_NONE && all.levelOf(36) == 0.0,
            "and a key can still be silenced against that answer, row and all");
      CHECK(all.clearMap() == 1, "taking that row away again leaves the table empty (%d)", all.clearMap());
      CHECK(all.shapeOf(DRUM_KICK) == kick_shape, "the shape of the kick was left alone");
      CHECK(all.tune == 1.3 && all.gain == 1.0, "and so were the kit's own knobs (%.2f)", all.tune);
   }

   SynthPatch p = std_kit;
   p.unmapped(36);
   CHECK(!p.mapped(36), "a key can be taken out of the table");
   CHECK(p.soundOf(36) == DRUM_TONE, "and it plays the kit's answer then (%s)",
         synthSoundLabel(p.soundOf(36)));
   CHECK(p.mappedCount() == named_keys - 1, "and it leaves the count behind (%d)", p.mappedCount());
   CHECK(p.firstFreeKey(36) == 36, "walking up from 36, that key is the first free one (%d)",
         p.firstFreeKey(36));
   p.setSound(36, DRUM_CLAP, 0.5);
   CHECK(p.soundOf(36) == DRUM_CLAP && p.levelOf(36) == 0.5, "a key can be re-mapped with a level");
   p.cycleSound(36, 1);
   CHECK(p.soundOf(36) == synthSoundAt(synthSoundIndex(DRUM_CLAP) + 1), "the sound walks one step on");
   p.cycleSound(36, -1);
   CHECK(p.soundOf(36) == DRUM_CLAP, "and walks back");
   p.cycleSound(36, -3); // clap -> kick -> snare -> none: the silence is one of the slots (0.15.2)
   CHECK(p.soundOf(36) == DRUM_NONE && p.silenced(36), "one step past the first sound is \"none\"");
   p.cycleSound(36, 3);
   CHECK(p.soundOf(36) == DRUM_CLAP, "and walking the other way comes back to the same sound");
   p.setSound(70, DRUM_TONE, 0.8);
   p.unmapped(70);
   CHECK(!p.mapped(70), "taking a row away leaves that key to the kit's answer");
   CHECK(p.firstFreeKey(70) == 70, "the key walking up from 70 is the one just freed (%d)",
         p.firstFreeKey(70));
   CHECK(!p.describeKey(70).empty() && !p.describe().empty(), "the read-outs are not empty");

   // the kit's answer itself can be stepped, and it speaks for every key without a row
   {
      SynthPatch ans = SynthPatch::standard();
      ans.cycleDefaultSound(-1);
      CHECK(ans.defaultSound() == synthSoundSlotAt(synthSoundSlot(DRUM_TONE) - 1),
            "the answer walks one sound back ('%s')", synthSoundLabel(ans.defaultSound()));
      ans.setDefaultSound(DRUM_SNARE);
      ans.setDefaultLevel(0.4);
      CHECK(ans.soundOf(90) == DRUM_SNARE && std::abs(ans.levelOf(90) - 0.4) < 1e-9,
            "and every key with no row follows it (%s x%.2f)", synthSoundLabel(ans.soundOf(90)),
            ans.levelOf(90));
      CHECK(ans.mapped(36) && ans.soundOf(36) == DRUM_KICK,
            "a key that has a row of its own keeps the sound it was given");
   }

   // the ranges are held: a patch read back from a hand edited file cannot make the
   // synth shout, and cannot leave a sound that does not exist
   SynthPatch wild;
   wild.gain        = 9.0;
   wild.tune        = 0.01;
   wild.decay       = 99.0;
   wild.tone        = -3.0;
   wild.kind[3]     = 99;
   wild.kind[4]     = uint8_t(DRUM_SNARE);
   wild.level[4]    = 7.0;
   wild.clampValues();
   CHECK(wild.gain == 2.0, "the output gain stops at 2.0 (%g)", wild.gain);
   CHECK(wild.tune == 0.25 && wild.decay == 5.0 && wild.tone == 0.2,
         "the shape ratios stay inside their ranges");
   CHECK(!wild.mapped(3), "a sound that does not exist leaves the key silent");
   CHECK(wild.levelOf(4) == 1.0, "a level above unity is taken as unity");

   // what one key sounds like with a patch
   VoiceDesc d{};
   CHECK(voiceDescWithPatch(p, 38, 100, d) && d.kind == DRUM_SNARE, "a mapped key plays its sound");
   CHECK(!voiceDescWithPatch(p, 70, 100, d) || p.soundOf(70) != DRUM_NONE,
         "a key with no row plays the kit's answer rather than nothing");
   p.silence(70);
   CHECK(!voiceDescWithPatch(p, 70, 100, d), "and a key silenced on its own plays nothing at all");
   p.unmapped(70);
   SynthPatch high = SynthPatch::standard();
   high.tune       = 2.0;
   // a tone follows the key it is played on: C6 is 1046.5 Hz, and the kit's tune of
   // 2.0 doubles that. (69 sits inside the drum range, so it is not the key to ask.)
   const double expected_tone = 440.0 * std::pow(2.0, (84 - 69) / 12.0) * 2.0;
   CHECK(voiceDescWithPatch(high, 84, 100, d) && d.kind == DRUM_TONE, "C6 of a standard kit is a tone");
   CHECK(std::abs(d.freq - expected_tone) < 1e-6, "a tone follows its key and the kit's tune (%.1f Hz)",
         d.freq);
   CHECK(voiceDescWithPatch(high, 36, 100, d) && std::abs(d.freq - 116.0) < 1e-6,
         "a drum keeps its own pitch and only takes the kit's tune (%.1f Hz)", d.freq);
   CHECK(voiceDescWithPatch(p, 9, 0, d) && d.vel >= 1, "velocity 0 still plays something");

   // the list of sounds the - / + walk through
   bool sounds_complete = true;
   for (int i = 0; i < kSynthSoundCount; ++i) {
      if (synthSoundIndex(synthSoundAt(i)) != i)
         sounds_complete = false;
      if (!synthSoundLabel(synthSoundAt(i)) || !*synthSoundLabel(synthSoundAt(i)))
         sounds_complete = false;
   }
   CHECK(sounds_complete, "%d sounds can be picked and each has a label", kSynthSoundCount);
   CHECK(synthSoundLabel(DRUM_NONE) != nullptr, "silent has a label of its own (\"none\")");
   bool slots_ok = (synthSoundSlotAt(0) == DRUM_NONE) && (synthSoundSlot(DRUM_NONE) == 0);
   for (int i = 1; i < kSynthSoundSlots; ++i)
      if (synthSoundSlot(synthSoundSlotAt(i)) != i)
         slots_ok = false;
   CHECK(slots_ok, "the %d slots a key steps through start at \"none\", then every sound",
         kSynthSoundSlots);
}

// the kit files: the text form and the preset folder
static void testSynthKitFiles() {
   std::printf("\n[synth kit files]\n");

   SynthPatch p     = SynthPatch::standard();
   p.unmapped(36);
   p.setSound(36, DRUM_CLAP, 0.5);
   p.setSound(70, DRUM_TONE, 0.8);
   p.unmapped(70);
   p.gain  = 0.6;
   p.decay = 1.5;

   const std::wstring text = synthPatchText(L"My kit", p);
   CHECK(text.find(L"name=My kit") != std::wstring::npos, "the kit file names the kit");
   SynthPatch   kback = SynthPatch::silent();
   std::wstring kname;
   CHECK(parseSynthPatchText(text, kback, kname), "the kit text parses");
   CHECK(kname == L"My kit", "the kit name came back (\"%ls\")", kname.c_str());
   CHECK(kback.sameKeysAs(p), "the same keys and levels came back (%d of %d)", kback.mappedCount(),
         p.mappedCount());
   CHECK(!kback.mapped(70) && kback.soundOf(36) == DRUM_CLAP && std::abs(kback.levelOf(36) - 0.5) < 1e-6,
         "a key with no row, a re-mapped one and its level all survived");
   CHECK(kback.defaultSound() == DRUM_TONE && std::abs(kback.defaultLevel() - 0.9) < 1e-6,
         "and so did the kit's own answer for a key with no row ('%s' x%.2f)",
         synthSoundLabel(kback.defaultSound()), kback.defaultLevel());
   CHECK(std::abs(kback.gain - 0.6) < 1e-6 && std::abs(kback.decay - 1.5) < 1e-6,
         "the kit's gain and length came back (%g, %g)", kback.gain, kback.decay);

   SynthPatch hand = SynthPatch::silent();
   CHECK(parseSynthPatchText(L"# kit\nname=tiny\ngain=0.5\ntune=2.0\nC2=kick 0.80\nD2=tone 1.00\n",
                             hand, kname),
         "a hand written kit is read");
   CHECK(hand.gain == 0.5 && hand.tune == 2.0, "the globals came through (%g, %g)", hand.gain,
         hand.tune);
   CHECK(hand.soundOf(36) == DRUM_KICK && hand.levelOf(36) == 0.8, "\"C2=kick 0.80\" is C2");
   CHECK(hand.soundOf(38) == DRUM_TONE, "\"D2=tone\" is D2");
   CHECK(hand.mappedCount() == 2, "and only those two keys are mapped (%d)", hand.mappedCount());
   SynthPatch unmap = SynthPatch::standard();
   CHECK(parseSynthPatchText(L"name=silent kit\nC2=none\n", unmap, kname),
         "a kit that only silences one key is still a kit");
   CHECK(unmap.silenced(36) && unmap.soundOf(36) == DRUM_NONE,
         "\"C2=none\" leaves C2 silent of its own, against the kit's answer");
   CHECK(unmap.soundOf(90) == DRUM_NONE,
         "and a file that names no answer keeps the old meaning: the rest of the keys are silent");
   SynthPatch answer{};
   CHECK(parseSynthPatchText(L"name=click every\ndefault=click 0.60\n", answer, kname),
         "a kit that only names its own answer is a kit too");
   CHECK(answer.mappedCount() == 0 && answer.defaultSound() == DRUM_CLICK
             && std::abs(answer.defaultLevel() - 0.60) < 1e-6,
         "and the answer came through without a single row (%d rows)", answer.mappedCount());
   SynthPatch older = SynthPatch::standard();
   CHECK(parseSynthPatchText(L"name=old kit\nC2=kick 0.90\nD2=snare 0.90\n", older, kname),
         "a file of before 0.15.2, with no default= line, still reads");
   CHECK(older.defaultSound() == DRUM_NONE, "and it keeps its meaning: an un-named key is silent");
   CHECK(older.soundOf(90) == DRUM_NONE, "which is what such a kit plays on a key it never named");
   SynthPatch nope = SynthPatch::silent();
   CHECK(!parseSynthPatchText(L"a sentence with no kit in it\n", nope, kname),
         "an unrelated file is refused as a kit");

   wchar_t tmp[MAX_PATH] = {0};
   GetTempPathW(MAX_PATH, tmp);
   const std::wstring dir = std::wstring(tmp) + L"tmselftest_kits";
   CreateDirectoryW(dir.c_str(), nullptr);
   std::wstring err;
   CHECK(saveSynthPresetTo(dir, L"My kit", p, &err), "the kit was saved (%ls)", err.c_str());
   SynthPatch pulled = SynthPatch::silent();
   CHECK(loadSynthPresetFrom(dir, L"My kit", pulled, &err), "the kit loads again (%ls)", err.c_str());
   CHECK(pulled.sameKeysAs(p), "the loaded kit maps the same keys");
   CHECK(listSynthPresetsIn(dir).size() == 1, "the kit shows up in the list");
   CHECK(!loadSynthPresetFrom(dir, L"not there", pulled, &err) && !err.empty(),
         "a kit that is not there is refused with a reason");
   CHECK(deleteSynthPresetIn(dir, L"My kit", &err), "the kit can be deleted");
   RemoveDirectoryW(dir.c_str());

   // "Standard" is registered so an edited kit can be pulled back to what it was
   const std::wstring reg = std::wstring(tmp) + L"tmselftest_kit_dir";
   SetEnvironmentVariableW(L"EZMV_SYNTH", reg.c_str());
   CHECK(ensureStandardSynthPreset(&err), "the standard kit is registered as a preset (%ls)",
         err.c_str());
   SynthPatch from_file = SynthPatch::silent();
   CHECK(loadSynthPresetFrom(synthPresetDir(), L"Standard", from_file, &err),
         "the registered Standard loads (%ls)", err.c_str());
   CHECK(from_file.sameKeysAs(SynthPatch::standard()), "and it is exactly the standard kit");
   for (const auto &q : listSynthPresetsIn(synthPresetDir()))
      deleteSynthPresetIn(synthPresetDir(), q, &err);
   RemoveDirectoryW(reg.c_str());
   SetEnvironmentVariableW(L"EZMV_SYNTH", nullptr);
}

// the synth has to listen to the kit it was given: an unmapped key stays silent, the
// gain knob at zero is silence, and one step up is audibly louder
static void testSynthFollowsPatch() {
   std::printf("\n[synth follows its kit]\n");

   DrumSynth s;
   s.setSampleRate(48000.0);
   s.setPatch(SynthPatch::silent());
   s.noteOn(36, 120);
   CHECK(s.activeVoices() == 0, "a kit that maps nothing starts no voice");
   CHECK(!s.keyMapped(36), "the synth knows which keys its kit maps");
   std::vector<float> out(512, 0.0f);
   s.render(out.data(), out.data() + 256, 256);
   bool moved = false;
   for (int i = 0; i < 512; ++i)
      if (out[size_t(i)] != 0.0f)
         moved = true;
   CHECK(!moved, "and there is nothing to hear");

   s.setPatch(SynthPatch::standard());
   CHECK(s.keyMapped(36), "and it knows them after a new kit");
   s.noteOn(36, 120);
   CHECK(s.activeVoices() == 1, "the standard kit plays the kick");

   // the output gain, twice: silence and a raised level
   auto peak_of = [](DrumSynth &synth, double gain) {
      SynthPatch kit  = SynthPatch::standard();
      kit.gain        = gain;
      synth.setPatch(kit);
      synth.allOff();
      synth.noteOn(36, 120);
      std::vector<float> l(256, 0.0f), r(256, 0.0f);
      synth.render(l.data(), r.data(), 256);
      double peak = 0.0;
      for (int i = 0; i < 256; ++i)
         peak = std::max(peak, std::max(double(std::fabs(l[size_t(i)])), double(std::fabs(r[size_t(i)]))));
      return peak;
   };
   DrumSynth g;
   g.setSampleRate(48000.0);
   g.setLevel(1.0f);
   const double off   = peak_of(g, 0.0);
   const double unity = peak_of(g, 1.0);
   const double loud  = peak_of(g, 2.0);
   CHECK(off == 0.0, "the gain knob at zero really is silence");
   CHECK(unity > 0.0, "at unity there is something to hear (%.4f)", unity);
   CHECK(loud > unity * 1.5, "and one step up is louder (%.4f -> %.4f)", unity, loud);

   // a key's own level: the same key at 0 is silent, at 1 is not
   DrumSynth k;
   k.setSampleRate(48000.0);
   k.setLevel(1.0f);
   SynthPatch flat = SynthPatch::standard();
   flat.setLevel(36, 0.0);
   k.setPatch(flat);
   k.noteOn(36, 120);
   std::vector<float> l(256, 0.0f), r(256, 0.0f);
   k.render(l.data(), r.data(), 256);
   bool quiet = true;
   for (int i = 0; i < 256; ++i)
      if (l[size_t(i)] != 0.0f || r[size_t(i)] != 0.0f)
         quiet = false;
   CHECK(quiet, "a key turned down to 0 in the kit is silent");
   flat.setLevel(36, 1.0);
   k.setPatch(flat);
   k.noteOn(36, 120);
   k.render(l.data(), r.data(), 256);
   bool heard = false;
   for (int i = 0; i < 256; ++i)
      if (l[size_t(i)] != 0.0f || r[size_t(i)] != 0.0f)
         heard = true;
   CHECK(heard, "the same key at 1 is heard");
}

// ---------------------------------------------------------------- the shape of a sound
// Every sound of the kit carries its own shape: output gain, what it is built from (pitch,
// noise, both), pitch, attack, release, pitch envelope, brightness and length. The controls
// of the SYNTH pop-up move those, so they have to be audible, survive a kit file and survive
// a project save.
static void testSoundShape() {
   std::printf("\n[the shape of a sound]\n");

   bool untouched_all = true; // the standard kit shapes nothing
   for (int k = 1; k <= DRUM_TONE; ++k)
      if (!SynthPatch::standard().shapeOf(k).untouched())
         untouched_all = false;
   CHECK(untouched_all, "every sound of the standard kit is unshaped");

   auto kick_peak = [](const DrumShape &shape, int from, int frames) {
      DrumSynth s;
      s.setSampleRate(48000.0);
      s.setLevel(1.0f);
      SynthPatch kit    = SynthPatch::standard();
      kit.shapeRef(DRUM_KICK) = shape;
      s.setPatch(kit);
      s.noteOn(36, 120);
      std::vector<float> l(size_t(from + frames), 0.0f), r(size_t(from + frames), 0.0f);
      s.render(l.data(), r.data(), uint32_t(from + frames));
      double peak = 0.0;
      for (int i = from; i < from + frames; ++i)
         peak = std::max(peak, std::max(double(std::fabs(l[size_t(i)])), double(std::fabs(r[size_t(i)]))));
      return peak;
   };

   DrumShape  flat; // the neutral shape: the sound as this build plays it
   const double plain = kick_peak(flat, 0, 256);
   CHECK(plain > 0.0, "an unshaped kick is heard (%.4f)", plain);

   DrumShape muted;
   muted.gain = 0.0;
   CHECK(kick_peak(muted, 0, 256) == 0.0, "the sound's own gain at zero is silence");

   DrumShape louder;
   louder.gain = 2.0;
   const double loud = kick_peak(louder, 0, 256);
   CHECK(loud > plain * 1.5, "and one step up on that gain is louder (%.4f -> %.4f)", plain, loud);

   // the way down: the same kick heard a quarter of a second later
   DrumShape hold;
   hold.release = 0.25; // fades away a quarter as fast
   DrumShape brief;
   brief.release = 4.0; // and four times as fast
   const double held = kick_peak(hold, 12000, 512);
   const double gone = kick_peak(brief, 12000, 512);
   CHECK(held > gone, "a slower release is still sounding where a faster one has faded (%.5f vs %.5f)",
         held, gone);

   // the way up
   DrumShape soft;
   soft.attack = 0.050;
   const double slow_start = kick_peak(soft, 0, 64);
   const double fast_start = kick_peak(flat, 0, 64);
   CHECK(slow_start < fast_start * 0.5,
         "an attack of 50 ms starts quietly where the sound itself starts at once (%.4f vs %.4f)",
         slow_start, fast_start);
   // the length: how long the voice may run at all
   DrumShape  clipped;
   clipped.length = 0.2;
   DrumSynth  ss;
   ss.setSampleRate(48000.0);
   SynthPatch skit     = SynthPatch::standard();
   skit.shapeRef(DRUM_KICK) = clipped;
   ss.setPatch(skit);
   ss.noteOn(36, 120);
   std::vector<float> l(4800, 0.0f), r(4800, 0.0f);
   ss.render(l.data(), r.data(), 4800);
   CHECK(ss.activeVoices() == 0, "a length of 0.2 leaves no voice running after 100 ms");

   DrumSynth  ls;
   ls.setSampleRate(48000.0);
   SynthPatch lkit     = SynthPatch::standard();
   DrumShape  stretched;
   stretched.length = 4.0;
   lkit.shapeRef(DRUM_KICK) = stretched;
   ls.setPatch(lkit);
   ls.noteOn(36, 120);
   ls.render(l.data(), r.data(), 4800);
   CHECK(ls.activeVoices() == 1, "a length of 4 is still running then (%d voice)", ls.activeVoices());

   // what the sound is built from
   DrumShape tone_only;
   tone_only.source = DS_TONE;
   DrumShape noise_only;
   noise_only.source = DS_NOISE;
   const double tone_peak  = kick_peak(tone_only, 0, 256);
   const double noise_peak = kick_peak(noise_only, 0, 256);
   CHECK(tone_peak > 0.0 && noise_peak > 0.0, "both building blocks answer (%.4f pitch, %.4f noise)",
         tone_peak, noise_peak);

   // the pitch: twelve semitones up wiggles twice as often. A held tone is what shows it:
   // a kick has swept away too quickly to count on.
   auto tone_crossings = [](const DrumShape &shape) {
      DrumSynth s;
      s.setSampleRate(48000.0);
      s.setLevel(1.0f);
      SynthPatch kit = SynthPatch::standard();
      kit.setSound(60, DRUM_TONE, 1.0);
      kit.shapeRef(DRUM_TONE) = shape;
      s.setPatch(kit);
      s.noteOn(60, 120);
      std::vector<float> a(4096, 0.0f), b(4096, 0.0f);
      s.render(a.data(), b.data(), 4096);
      int crossings = 0;
      for (int i = 2048; i < 4096; ++i)
         if ((a[size_t(i - 1)] < 0.0f) != (a[size_t(i)] < 0.0f))
            ++crossings;
      return crossings;
   };
   DrumShape  up;
   up.pitch = 12.0;
   const double plain_cross = double(tone_crossings(flat));
   const double up_cross    = double(tone_crossings(up));
   CHECK(plain_cross > 10.0 && up_cross > plain_cross * 1.7,
         "twelve semitones up crosses about twice as often (%.0f -> %.0f)", plain_cross, up_cross);
   // a kit file keeps the shape of every sound that was given one
   SynthPatch edited = SynthPatch::standard();
   DrumShape  snare;
   snare.gain      = 1.40;
   snare.source    = DS_BOTH;
   snare.pitch     = 3.0;
   snare.attack    = 0.005;
   snare.release   = 2.00;
   snare.pitch_env = 12.0;
   snare.tone      = 1.50;
   snare.length    = 0.60;
   edited.shapeRef(DRUM_SNARE) = snare;
   const std::wstring text = synthPatchText(L"shaped", edited);
   CHECK(text.find(L"shape snare=") != std::wstring::npos, "the kit file names the shaped sound");
   SynthPatch   back;
   std::wstring name;
   CHECK(parseSynthPatchText(text, back, name), "the shaped kit file reads back");
   const DrumShape &got = back.shapeOf(DRUM_SNARE);
   CHECK(std::fabs(got.gain - 1.40) < 1e-6 && got.source == DS_BOTH && std::fabs(got.pitch - 3.0) < 1e-6
              && std::fabs(got.attack - 0.005) < 1e-6 && std::fabs(got.release - 2.00) < 1e-6
              && std::fabs(got.pitch_env - 12.0) < 1e-6 && std::fabs(got.tone - 1.50) < 1e-6
              && std::fabs(got.length - 0.60) < 1e-6,
         "and every parameter of it comes back (%ls)", edited.describeShape(DRUM_SNARE).c_str());
   CHECK(back.shapeOf(DRUM_KICK).untouched(), "a sound nobody shaped stays unshaped in the file");
   CHECK(back == edited, "the whole kit round-trips, shapes included");

   // and so does a project state
   PluginState st;
   st.synth        = edited;
   st.synth_preset = L"shaped";
   BinWriter       w;
   writePluginState(st, w);
   PluginState saved;
   BinReader   rd(w.data().data(), w.data().size());
   CHECK(readPluginState(saved, rd), "the project carrying the shaped kit loads");
   CHECK(saved.synth == edited, "and the shapes travelled with the project");
}

// ---------------------------------------------------------------- main
int main(int argc, char **argv) {
   int      wargc  = 0;
#if defined(_WIN32)
   (void)argc;
   (void)argv;
   wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
#else
   // The command line of a POSIX shell arrives as UTF-8 bytes: turning them into the wide
   // arguments the tests read is all there is to it (nothing to free afterwards).
   std::vector<std::wstring> wide_args;
   for (int i = 0; i < argc; ++i)
      wide_args.push_back(wideFromUtf8(argv[i]));
   std::vector<LPWSTR>       pointers;
   for (auto &w : wide_args)
      pointers.push_back(const_cast<LPWSTR>(w.c_str()));
   wchar_t **wargv = pointers.empty() ? nullptr : pointers.data();
   wargc           = int(pointers.size());
   const bool      owns_wargv = false;
#endif
   if (wargc > 1)
      g_root = ezPathFromDesktop(wargv[1]); // a shell hands `/` between the parts
   else
      g_root = candidateRoot();

   if (g_root.empty() || GetFileAttributesW(g_root.c_str()) == INVALID_FILE_ATTRIBUTES) {
      std::printf("FATAL: cannot locate the mididata folder (pass it as the first argument)\n");
      return 2;
   }
   std::printf("mididata root: %ls\n\n", g_root.c_str());

   testNameParsing();
   testTree();
   testLibraryRules();
   testUserMidiBranch();
   testMidiFileData();
   testAllMidiFiles();
   testMerge();
   testStateHelpers();
   testArrangementModel();
   testClipCutAndStretch();
   testClipNoteData(); // every item owns its note data; the library file is read-only
   testMusicalLength();
   testNoteMap();
   testNoteMapEdit();
   testDragPayload();
   testHandedDrop();
   testPluginState();
   testSettings();
   testSynth();
   testPreviewPlan();
   testTheme();
   testThemeFiles();
   testSynthPatch();
   testSynthKitFiles();
   testSynthFollowsPatch();
   testSoundShape();

   std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
#if defined(_WIN32)
   if (wargv)
      LocalFree(wargv);
#else
   // the wide arguments of a POSIX run live in the vectors above: nothing to free
#endif
   return g_fail == 0 ? 0 : 1;
}
