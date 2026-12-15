#include "core/tree.h"

#include <algorithm>
#include <cwctype>

#include "port/port.h" // the directory scan of the library tree

namespace tmv {
namespace {

std::wstring toUpperCopy(const std::wstring &s) {
   std::wstring r = s;
   for (auto &c : r)
      c = wchar_t(std::towupper(c));
   return r;
}

bool endsWithCi(const std::wstring &s, const std::wstring &suffix) {
   if (s.size() < suffix.size())
      return false;
   return toUpperCopy(s.substr(s.size() - suffix.size())) == toUpperCopy(suffix);
}

bool startsWithDigits(const std::wstring &s, size_t &out_end, long &out_value) {
   size_t i = 0;
   while (i < s.size() && s[i] >= L'0' && s[i] <= L'9')
      ++i;
   out_end   = i;
   out_value = i ? std::stol(s.substr(0, i)) : 0;
   return i > 0;
}

// finds a "170 BPM" style hint written with _ or - separators, e.g. "_170_BPM"
bool findBpmSuffix(const std::wstring &s, double &out) {
   const std::wstring u = toUpperCopy(s);
   const size_t       p = u.find(L"BPM");
   if (p == std::wstring::npos)
      return false;
   size_t e = p;
   while (e > 0 && (s[e - 1] == L'_' || s[e - 1] == L'-'))
      --e;
   const size_t st_end = e;
   size_t       st     = e;
   while (st > 0 && s[st - 1] >= L'0' && s[st - 1] <= L'9')
      --st;
   if (st == st_end)
      return false;
   out = double(std::stol(s.substr(st, st_end - st)));
   return out > 5.0 && out < 500.0;
}

// finds a "STRAIGHT_4#4" style time signature hint
bool findTsigHint(const std::wstring &s, int &num, int &denom) {
   for (size_t i = 0; i + 2 < s.size(); ++i) {
      if (s[i + 1] != L'#')
         continue;
      if (!(s[i] >= L'1' && s[i] <= L'9'))
         continue;
      if (!(s[i + 2] >= L'1' && s[i + 2] <= L'9'))
         continue;
      num   = s[i] - L'0';
      denom = s[i + 2] - L'0';
      return true;
   }
   return false;
}

std::wstring cleanLabel(std::wstring s) {
   for (auto &c : s) {
      if (c == L'_')
         c = L' ';
      else if (c == L'#')
         c = L'/'; // "4#4" -> "4/4"
   }
   while (!s.empty() && s.front() == L' ')
      s.erase(s.begin());
   while (!s.empty() && s.back() == L' ')
      s.pop_back();
   std::wstring out;
   bool         last_space = false;
   for (auto c : s) {
      const bool sp = (c == L' ');
      if (sp && last_space)
         continue;
      last_space = sp;
      out.push_back(c);
   }
   return out;
}

std::wstring fileExtension(const std::wstring &name) {
   const size_t p = name.find_last_of(L'.');
   if (p == std::wstring::npos)
      return std::wstring();
   return name.substr(p + 1);
}

// cuts the separators of a component off both ends ("068-" -> "068")
std::wstring trimSeparators(std::wstring s) {
   while (!s.empty() && (s.front() == L'@' || s.front() == L'_' || s.front() == L'-'))
      s.erase(s.begin());
   while (!s.empty() && (s.back() == L'@' || s.back() == L'_' || s.back() == L'-'))
      s.pop_back();
   return s;
}

// Whether a name part says nothing at all: nothing but the separators of the naming rule
// and spaces in it. "070@-" is a library writing "no description here" - such a row is
// shown empty rather than with a dash, or with the sort key turned into a name.
bool saysNothing(const std::wstring &s) {
   for (const wchar_t c : s)
      if (c != L'@' && c != L'_' && c != L'-' && !iswspace(c))
         return false;
   return true;
}

// dictionary order that ignores case; names differing only in case keep a stable order
bool keyLess(const std::wstring &a, const std::wstring &b) {
   const std::wstring ua = toUpperCopy(a), ub = toUpperCopy(b);
   if (ua != ub)
      return ua < ub;
   return a < b;
}

} // namespace

// the name without its extension ("068-S411@BRIDGE.mid" -> "068-S411@BRIDGE"): the
// extension never takes part in the naming rule or in the order
std::wstring fileBaseName(const std::wstring &name) {
   const size_t p = name.find_last_of(L'.');
   if (p == std::wstring::npos || p == 0)
      return name;
   return name.substr(0, p);
}

FolderName splitFolderName(const std::wstring &component) {
   FolderName fn;
   const size_t at = component.find_first_of(L'@');
   if (at == std::wstring::npos) {
      // Not named by the rule: the whole folder name is the description, and it is
      // also what decides where the folder stands in the listing.
      fn.key    = component;
      fn.suffix = component;
      fn.label  = cleanLabel(component);
      return fn;
   }
   fn.keyed  = true;
   fn.key    = component.substr(0, at);
   fn.suffix = component.substr(at + 1);
   fn.label  = cleanLabel(fn.suffix);
   // A description that says nothing at all - a bare "-", an "_", or dashes with spaces
   // between them - is left empty instead of showing a dash or the sort key over again.
   if (saysNothing(fn.suffix)) {
      fn.label.clear();
      fn.blank = true;
   }
   return fn;
}

std::wstring folderSortKey(const std::wstring &component) {
   return splitFolderName(component).key;
}

// The order of two names under the "<sort key>@<description>" rule - folders and .mid files
// alike. The key decides (dictionary order, ascending). A name without the '@' carries no
// key: its whole name is the description, and it is ordered with the keys of the others.
// Two plain names with no key at all keep the order their descriptions read in
// ("Variation_2" before "Variation_10"), because nothing else was asked for.
bool folderLess(const std::wstring &a, const std::wstring &b) {
   const FolderName x = splitFolderName(a);
   const FolderName y = splitFolderName(b);
   if (x.key != y.key) {
      if (!x.keyed && !y.keyed)
         return naturalLess(x.key, y.key);
      return keyLess(x.key, y.key);
   }
   if (x.label != y.label)
      return naturalLess(x.label, y.label);
   return naturalLess(a, b);
}

// The same rule on a file name: the extension never joins the comparison
bool fileLess(const std::wstring &a, const std::wstring &b) {
   return folderLess(fileBaseName(a), fileBaseName(b));
}

TrayInfo parseTrayName(const std::wstring &component) {
   TrayInfo info;
   const size_t at   = component.find_last_of(L'@');
   std::wstring prefix = (at == std::wstring::npos) ? component : component.substr(0, at);
   const std::wstring suffix = (at == std::wstring::npos) ? std::wstring() : component.substr(at + 1);

   if (!prefix.empty()) {
      size_t end = 0;
      long   v   = 0;
      if (startsWithDigits(prefix, end, v)) {
         info.number = int(v);
         if (end <= prefix.size())
            prefix.erase(0, end);
      }
      if (!prefix.empty() && (prefix.front() == L'-' || prefix.front() == L'_'))
         prefix.erase(prefix.begin());

      if (prefix.size() > 1 && (prefix[0] == L'S' || prefix[0] == L's')) {
         bool all_digits = true;
         for (size_t i = 1; i < prefix.size(); ++i)
            if (!(prefix[i] >= L'0' && prefix[i] <= L'9'))
               all_digits = false;
         if (all_digits) {
            info.track_id = prefix.substr(0, 1) + prefix.substr(1);
            prefix.clear();
         } else {
            const size_t dash = prefix.find_first_of(L"-_");
            if (dash != std::wstring::npos) {
               const std::wstring head = prefix.substr(0, dash);
               bool               dig  = head.size() > 1;
               for (size_t i = 1; i < head.size() && dig; ++i)
                  if (!(head[i] >= L'0' && head[i] <= L'9'))
                     dig = false;
               if (dig) {
                  info.track_id = head;
                  prefix.erase(0, dash + 1);
               }
            }
         }
      }
   }

   if (info.number >= 20 && info.number <= 400) {
      info.bpm_hint = double(info.number);
      info.has_bpm  = true;
   }
   double bh = 0.0;
   if (findBpmSuffix(suffix, bh)) {
      info.bpm_hint      = bh;
      info.has_bpm       = true;
      info.bpm_from_word = true; // the name itself says "68 BPM", not just a number
   }
   int n = 0, d = 0;
   if (findTsigHint(suffix, n, d)) {
      info.num   = n;
      info.denom = d;
   }

   std::wstring label = cleanLabel(suffix);
   if (label.empty())
      label = cleanLabel(prefix);
   if (label.empty())
      label = cleanLabel(component);
   info.label = label;
   return info;
}

std::wstring displayName(const std::wstring &component) {
   // The LIBRARY pane shows the description of "<key>@<description>" and nothing else.
   const FolderName fn = splitFolderName(component);
   if (!fn.label.empty())
      return fn.label;
   // "<key>@-": the naming rule was followed and the description was left empty on
   // purpose, so the row shows an empty line - a dash of its own would read as a name.
   if (fn.blank)
      return std::wstring();
   // No description at all (a name without the '@' that reads as nothing). The key
   // without its separators is the only thing left that can be read.
   const std::wstring key = trimSeparators(fn.key);
   if (!key.empty())
      return key;
   return component;
}

std::wstring displayFileName(const std::wstring &file_name) {
   // A file follows the same naming rule as a folder ("<sort key>@<description>"), and the
   // screen shows the description part only.
   return splitFolderName(fileBaseName(file_name)).label;
}

bool isLibraryMarker(const std::wstring &file_name) {
   const std::wstring ext = toUpperCopy(fileExtension(file_name));
   if (ext.empty())
      return true; // "header", "midiDB", "kitpieces", "Aversion", ...
   static const wchar_t *names[] = {L"HEADER", L"MIDIDB", L"KITPIECES", L"AVERSION", L"TXT",
                                    L"DB", L"JSON", L"XML", L"INI", L"NFO", L"PNG", L"JPG", L"WAV"};
   const std::wstring    up      = toUpperCopy(file_name);
   for (auto *n : names)
      if (up == n)
         return true;
   return false;
}

bool isHeaderFile(const std::wstring &file_name) {
   return toUpperCopy(file_name) == L"HEADER";
}

bool isMidiFile(const std::wstring &file_name) {
   return endsWithCi(file_name, L".mid") || endsWithCi(file_name, L".midi");
}

bool naturalLess(const std::wstring &a, const std::wstring &b) {
   size_t i = 0, j = 0;
   while (i < a.size() && j < b.size()) {
      const bool da = (a[i] >= L'0' && a[i] <= L'9');
      const bool db = (b[j] >= L'0' && b[j] <= L'9');
      if (da && db) {
         const size_t si = i, sj = j;
         while (i < a.size() && a[i] >= L'0' && a[i] <= L'9')
            ++i;
         while (j < b.size() && b[j] >= L'0' && b[j] <= L'9')
            ++j;
         const std::wstring na = a.substr(si, i - si);
         const std::wstring nb = b.substr(sj, j - sj);
         const size_t       t1 = na.find_first_not_of(L'0');
         const size_t       t2 = nb.find_first_not_of(L'0');
         const std::wstring va = (t1 == std::wstring::npos) ? std::wstring(L"0") : na.substr(t1);
         const std::wstring vb = (t2 == std::wstring::npos) ? std::wstring(L"0") : nb.substr(t2);
         if (va.size() != vb.size())
            return va.size() < vb.size();
         if (va != vb)
            return va < vb;
         continue;
      }
      const wchar_t ca = wchar_t(std::towlower(a[i]));
      const wchar_t cb = wchar_t(std::towlower(b[j]));
      if (ca != cb)
         return ca < cb;
      ++i;
      ++j;
   }
   if (i < a.size() && j >= b.size())
      return false;
   if (j < b.size() && i >= a.size())
      return true;
   return a < b;
}

void TreeSnapshot::clear() {
   nodes.clear();
   roots.clear();
   valid          = false;
   root.clear();
   user_roots.clear();
   user_root.clear();
   error.clear();
   midi_count     = 0;
   library_count  = 0;
   user_count     = 0;
   section_count  = 0;
}

// ---------------------------------------------------------------- the captions
// A branch of one's own is called what the settings name it, and "USER MIDI <n>" when nothing
// was named: the place in the list, so two folders of the same person can be told apart.
std::wstring userBranchName(const UserFolder &folder, size_t index) {
   if (!folder.name.empty())
      return folder.name;
   return std::wstring(kUserMidiStem) + L" " + std::to_wstring(index + 1);
}

std::vector<UserFolder> userFoldersOf(const std::wstring &path) {
   std::vector<UserFolder> out;
   if (!path.empty())
      out.push_back(UserFolder{path, std::wstring()});
   return out;
}

// ---------------------------------------------------------------- scanning
namespace {

std::wstring joinPath(const std::wstring &dir, const std::wstring &name) {
   if (dir.empty())
      return name;
   if (dir.back() == L'\\' || dir.front() == L'/')
      return dir + name;
   return dir + L"\\" + name;
}

std::wstring stripTrailingSep(std::wstring s) {
   while (!s.empty() && (s.back() == L'\\' || s.back() == L'/'))
      s.pop_back();
   return s;
}

// the last component of a path: what a folder is called, as opposed to where it stands. The
// captioned roots (the library, a branch of one's own) still have their name parsed for a
// tempo or a time signature hint, so they get this instead of the whole path.
std::wstring leafOfPath(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   return (sep == std::wstring::npos) ? path : path.substr(sep + 1);
}

// the caption of the user's own branch, when the settings named none: "USER MIDI <n>"
// (tree.h: kUserMidiStem). The library's own top row is "Main Library" - the folder name on
// disk is not what the pane leads with.
bool samePathCi(const std::wstring &a, const std::wstring &b) {
   return toUpperCopy(stripTrailingSep(a)) == toUpperCopy(stripTrailingSep(b));
}

// What one directory holds: the folders under it, the .mid files inside it, and how many
// files there are all together. A folder carrying nothing but a `header` file is what the
// library calls a **section**: it announces a set of patterns without holding one itself,
// so the LIBRARY pane shows the folder as a leaf of its own instead of an empty branch.
struct DirList {
   std::vector<std::wstring> dirs;
   std::vector<std::wstring> midi;
   int files   = 0; // every file inside, .mid or not
   int headers = 0; // files named "header"

   bool isSection() const { return dirs.empty() && files == 1 && headers == 1; }
};

void listDir(const std::wstring &path, DirList &out) {
   WIN32_FIND_DATAW fd;
   const HANDLE     h = FindFirstFileW(joinPath(path, L"*").c_str(), &fd);
   if (h == INVALID_HANDLE_VALUE)
      return;
   do {
      const std::wstring nm = fd.cFileName;
      if (nm == L"." || nm == L"..")
         continue;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
         continue;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
         out.dirs.push_back(nm);
         continue;
      }
      ++out.files;
      // only .mid files become rows; the `header` of a folder is what makes it a
      // section, and every other file of the library is not shown at all
      if (isHeaderFile(nm))
         ++out.headers;
      else if (isMidiFile(nm))
         out.midi.push_back(nm);
   } while (FindNextFileW(h, &fd));
   FindClose(h);
}

int addNode(TreeSnapshot &s, TNode &&n) {
   s.nodes.push_back(std::move(n));
   return int(s.nodes.size()) - 1;
}

// Walks one directory and returns the index of its row. Only .mid files become file rows.
// `caption` (may be empty) is what the row is called instead of its own folder name: the
// library's top row ("Main Library") and the branches of one's own folders ("USER MIDI <n>"
// or the name the settings gave). `user_root` marks such a branch, which is never folded into
// a section - an empty folder of one's own still has to be seen.
int scanDir(TreeSnapshot &s, int parent, const std::wstring &path, const std::wstring &raw_name, int depth,
            const std::wstring &caption = std::wstring(), bool user_root = false) {
   TNode node;
   const std::wstring shown = caption.empty() ? displayName(raw_name) : caption;
   node.raw      = caption.empty() ? raw_name : caption;
   node.name     = shown;
   node.sort_key = caption.empty() ? splitFolderName(raw_name).key : caption;
   node.path     = path;
   node.parent   = parent;
   node.depth    = depth;
   node.kind     = T_FOLDER;

   // What the name encodes. The part in front of the '@' is the place in the listing, not
   // content: the time signature and the tempo are read from the **description** behind it
   // ("...@STRAIGHT_4#4" is 4/4, "...@_CLASSIC_BALLAD_68_BPM" is 68 bpm), so a row never
   // claims a tempo its own label does not name.
   const TrayInfo   whole = parseTrayName(raw_name);
   const FolderName fn    = splitFolderName(raw_name);
   // the '@' in front of the description is put back for the parse: without it the parser
   // would treat the description as another sort key and miss its tempo
   const TrayInfo   desc  = fn.keyed ? parseTrayName(L"@" + fn.suffix) : whole;
   node.number   = whole.number;
   node.track_id = whole.track_id;
   node.bpm      = desc.bpm_from_word ? desc.bpm_hint : 0.0;
   node.num      = desc.num;
   node.denom    = desc.denom;
   const int idx = addNode(s, std::move(node));

   DirList list;
   listDir(path, list);
   // the folders and the patterns both stand in the order their sort key gives them
   // (dictionary order, ascending); plain names keep the order they read in
   std::sort(list.dirs.begin(), list.dirs.end(), folderLess);
   std::sort(list.midi.begin(), list.midi.end(), fileLess);

   int midis    = 0;
   int entries  = 0;
   int sections = 0;
   if (!user_root && list.isSection()) {
      // A library section: the folder itself is the entry. Nothing inside it can be
      // opened, and its `header` file is not a row of its own.
      s.nodes[size_t(idx)].kind          = T_SECTION;
      s.nodes[size_t(idx)].entry_count   = 1;
      s.nodes[size_t(idx)].section_count = 1;
      return idx;
   }

   for (const auto &d : list.dirs) {
      const int    child = scanDir(s, idx, joinPath(path, d), d, depth + 1);
      const TNode &cn    = s.nodes[size_t(child)];
      // a branch is worth showing when it leads to a pattern or to a section: one that
      // holds nothing but the library's own housekeeping files would open onto empty
      if (cn.midi_count > 0 || cn.kind == T_SECTION) {
         s.nodes[size_t(idx)].children.push_back(child);
         midis    += cn.midi_count;
         entries  += cn.entry_count;
         sections += cn.section_count;
      }
   }

   for (const auto &f : list.midi) {
      // A pattern follows the same naming rule as a folder: the screen shows the
      // description, the sort key only decides where the row stands.
      const FolderName kfn    = splitFolderName(fileBaseName(f));
      const TrayInfo   kwhole = parseTrayName(fileBaseName(f));
      // the '@' is put back so that the description is parsed as a description
      const TrayInfo   kdesc  = kfn.keyed ? parseTrayName(L"@" + kfn.suffix) : kwhole;
      TNode fl;
      fl.raw         = f;
      fl.name        = displayFileName(f);
      fl.sort_key    = kfn.key;
      fl.path        = joinPath(path, f);
      fl.is_file     = true;
      fl.kind        = T_MIDI;
      fl.parent      = idx;
      fl.depth       = depth + 1;
      fl.midi_count  = 1;
      fl.entry_count = 1;
      fl.number      = kwhole.number;
      fl.track_id    = kwhole.track_id;
      fl.bpm         = kdesc.bpm_from_word ? kdesc.bpm_hint : 0.0;
      fl.num         = kdesc.num;
      fl.denom       = kdesc.denom;
      const int fi   = addNode(s, std::move(fl));
      s.nodes[size_t(idx)].children.push_back(fi);
      ++entries;
      ++midis;
   }

   s.nodes[size_t(idx)].midi_count    = midis;
   s.nodes[size_t(idx)].entry_count   = entries;
   s.nodes[size_t(idx)].section_count = sections;
   return idx;
}

} // namespace

bool scanTree(const std::wstring &root, TreeSnapshot &out, std::wstring &error) {
   return scanTree(root, std::vector<UserFolder>(), out, error);
}

bool scanTree(const std::wstring &root, const std::wstring &user_folder, TreeSnapshot &out, std::wstring &error) {
   return scanTree(root, userFoldersOf(user_folder), out, error);
}

bool scanTree(const std::wstring &root, const std::vector<UserFolder> &users, TreeSnapshot &out,
              std::wstring &error) {
   out.clear();
   const std::wstring path = stripTrailingSep(root);
   if (path.empty()) {
      error = L"empty path";
      return false;
   }
   const DWORD attr = GetFileAttributesW(path.c_str());
   if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
      error = L"folder not found";
      return false;
   }

   const size_t       sep  = path.find_last_of(L"\\/");
   const std::wstring name = (sep == std::wstring::npos) ? path : path.substr(sep + 1);

   out.root  = path;
   out.valid = true;
   // The pane leads with "Main Library", whatever the folder is called on disk: the setting
   // says which library stands open, and that row is the same word every time (0.15.3).
   const int lib = scanDir(out, -1, path, name, 0, kMainLibraryName);
   out.nodes[size_t(lib)].expanded = true;
   out.roots.push_back(lib);
   out.library_count = out.nodes[size_t(lib)].midi_count;
   out.section_count = out.nodes[size_t(lib)].section_count;
   out.midi_count    = out.library_count;

   // The user's own folders come last, one branch each, under the very same rules. A branch
   // stays when its folder holds nothing: "no pattern in there" is a different answer from
   // "no folder set at all", and the pane can tell the two apart. A folder named twice - or
   // named as the library itself - is not walked a second time.
   for (size_t i = 0; i < users.size(); ++i) {
      const std::wstring user = stripTrailingSep(users[i].path);
      if (user.empty() || samePathCi(user, path))
         continue;
      bool again = false;
      for (const std::wstring &earlier : out.user_roots)
         if (samePathCi(user, earlier))
            again = true;
      if (again)
         continue;
      out.user_roots.push_back(user);
      if (out.user_root.empty())
         out.user_root = user;
      const int u    = scanDir(out, -1, user, leafOfPath(user), 0, userBranchName(users[i], i), true);
      const int mine = out.nodes[size_t(u)].midi_count;
      out.roots.push_back(u);
      out.user_count    += mine;
      out.section_count += out.nodes[size_t(u)].section_count;
      out.midi_count    += mine;
   }

   // A folder without a .mid inside is not a MIDI library: the tree says why, and names
   // what was found instead so a wrong pick is easy to see.
   if (out.library_count == 0) {
      if (out.section_count > 0) {
         std::wstring err = L"no .mid file inside this folder (" + std::to_wstring(out.section_count)
                          + L" library section";
         if (out.section_count != 1)
            err += L"s";
         err += L" found)";
         error = err;
      } else {
         error = L"no .mid file inside this folder";
      }
   }
   return out.midi_count > 0;
}

// ---------------------------------------------------------------- flattening
namespace {

bool ciContains(const std::wstring &hay, const std::wstring &needle) {
   if (needle.empty())
      return true;
   std::wstring h = hay, n = needle;
   for (auto &c : h)
      c = wchar_t(std::towlower(c));
   for (auto &c : n)
      c = wchar_t(std::towlower(c));
   return h.find(n) != std::wstring::npos;
}

void flattenWalk(const TreeSnapshot &tree, const std::vector<char> &selfhit,
                 const std::vector<char> &subhit, bool filtering, int idx, bool ancestor_matched,
                 std::vector<int> &out) {
   out.push_back(idx);
   const TNode &n    = tree.nodes[size_t(idx)];
   const bool   open = n.expanded || filtering;
   if (!open)
      return;
   // once a folder matches the filter, everything inside it is shown as well
   const bool next_ancestor = ancestor_matched || filtering && selfhit[size_t(idx)];
   for (int c : n.children)
      if (next_ancestor || subhit[size_t(c)])
         flattenWalk(tree, selfhit, subhit, filtering, c, next_ancestor, out);
}

} // namespace

std::vector<int> flattenTree(const TreeSnapshot &tree, const std::wstring &filter) {
   return flattenTree(tree, filter, false, std::vector<std::wstring>());
}

// The same walk with the favourite filter: `fav_only` keeps only the .mid rows whose path
// stands in `favourites`, and the folders / sections that lead to one of them. A folder is
// then never shown because of its own name - it is there to carry a favourite, or not at all
// - which is also why everything the filter leaves is opened: a favourite buried four levels
// deep would otherwise sit behind four clicks. Paths are compared the way Windows compares
// them (case insensitive), so a library that spells its folders differently still matches.
std::vector<int> flattenTree(const TreeSnapshot &tree, const std::wstring &filter, bool fav_only,
                             const std::vector<std::wstring> &favourites) {
   std::vector<int> out;
   if (tree.nodes.empty())
      return out;
   const size_t      n       = tree.nodes.size();
   std::vector<char> selfhit(n, 0);
   std::vector<char> subhit(n, 0);
   for (size_t i = n; i-- > 0;) {
      const TNode &nd = tree.nodes[i];
      // the raw name is searched as well: the sort key of "068-S410@_CLASSIC_BALLAD" is
      // not shown on screen, and typing it is exactly how one looks for that section
      bool h = ciContains(nd.name, filter) || ciContains(nd.raw, filter);
      if (fav_only) {
         // A folder or a section never stands on its own here: it is shown because a
         // favourite hangs under it. A .mid row has to be marked, and the typed word has to be
         // met somewhere on the way down to it: a starred pattern under the section
         // "068-S411@INTRO" is exactly what "intro" asks for, while its own file name is
         // usually something plain like "Variation_01".
         bool marked = false;
         if (nd.isMidi()) {
            for (const std::wstring &f : favourites)
               if (_wcsicmp(f.c_str(), nd.path.c_str()) == 0) {
                  marked = true;
                  break;
               }
         }
         if (!marked) {
            h = false;
         } else {
            for (int up = nd.parent; !h && up >= 0 && size_t(up) < n; up = tree.nodes[size_t(up)].parent)
               h = ciContains(tree.nodes[size_t(up)].name, filter)
                   || ciContains(tree.nodes[size_t(up)].raw, filter);
         }
      }
      selfhit[i] = h ? 1 : 0;
      for (int c : nd.children)
         if (subhit[size_t(c)])
            h = true;
      subhit[i] = h ? 1 : 0;
   }
   // the library first, the user's own folder last - the order the rows are shown in
   const std::vector<int> roots = tree.roots.empty() ? std::vector<int>{0} : tree.roots;
   for (int r : roots)
      if (r >= 0 && size_t(r) < n && subhit[size_t(r)])
         flattenWalk(tree, selfhit, subhit, !filter.empty() || fav_only, r, false, out);
   return out;
}

void applyExpanded(TreeSnapshot &tree, const std::vector<std::wstring> &expanded_paths) {
   for (auto &n : tree.nodes) {
      if (!n.isFolder())
         continue;
      for (const auto &p : expanded_paths) {
         if (p == n.path) {
            n.expanded = true;
            break;
         }
      }
   }
}

void collectExpanded(const TreeSnapshot &tree, std::vector<std::wstring> &out) {
   for (const auto &n : tree.nodes)
      if (n.isFolder() && n.expanded)
         out.push_back(n.path);
}

// ---------------------------------------------------------------- async scan
TreeScanner::~TreeScanner() {
   if (_thread.joinable())
      _thread.join();
}

void TreeScanner::run(TreeScanner *self, std::wstring root, std::vector<UserFolder> users) {
   TreeSnapshot snap;
   std::wstring err;
   scanTree(root, users, snap, err);
   snap.error = err;
   std::lock_guard<std::mutex> lk(self->_mtx);
   self->_pending = std::move(snap);
   self->_running = false;
   ++self->_seq;
}

void TreeScanner::start(const std::wstring &root, const std::vector<UserFolder> &users) {
   wait();
   std::lock_guard<std::mutex> lk(_mtx);
   _pending = TreeSnapshot();
   _running = true;
   _thread  = std::thread(&TreeScanner::run, this, root, users);
}

void TreeScanner::start(const std::wstring &root, const std::wstring &user_folder) {
   start(root, userFoldersOf(user_folder));
}

bool TreeScanner::running() const {
   std::lock_guard<std::mutex> lk(_mtx);
   return _running;
}

bool TreeScanner::poll(TreeSnapshot &dst) {
   std::lock_guard<std::mutex> lk(_mtx);
   if (_seq == _taken)
      return false;
   _taken = _seq;
   dst    = std::move(_pending);
   _pending.clear();
   return true;
}

void TreeScanner::wait() {
   if (_thread.joinable())
      _thread.join();
}
} // namespace tmv
