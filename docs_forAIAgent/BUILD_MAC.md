# macOS 版のビルド（EZ-MIDIViewer）

同じソースツリーを、Windows では `build.ps1`、macOS では `build-mac.sh` でビルドします。
両者が読むのは **同じ `CMakeLists.txt`** なので、片方だけ壊れるということが起きません。

**Windows の上で macOS 版そのものは作れません**（Objective-C++ と macOS SDK が必要）。
そのため Mac 用のビルドスクリプトを別途置き、加えて **Windows から検証できる part** を
`scripts/dev_*.sh` として用意しました（下の「Mac が手元にないとき」）。

---

## 1. Mac でのビルド

必要なのはこの 2 つだけ（CLAP ヘッダは `clap/` に vendoring 済み、追加依存ゼロ）:

| ツール | 入手 |
| --- | --- |
| Xcode（または Command Line Tools） | `xcode-select --install` |
| CMake | `brew install cmake`（Ninja があると速い: `brew install ninja`） |

```sh
sh build-mac.sh                 # configure + build (Release, ./build-mac/)
sh build-mac.sh -Debug          # Debug
sh build-mac.sh -Test           # tmselftest と tmportcheck を実行
sh build-mac.sh -Install        # ez_midiviewer.clap を ~/Library/CLAP へコピー
sh build-mac.sh -Clean          # build-mac/ を捨ててから
sh build-mac.sh -Arch x86_64    # 単一 arch（既定は本体の arch、universal も可）
sh build-mac.sh -NoBundle       # .clap バンドルを作らず .dylib だけ
```

（`build-mac.sh` に実行ビットが無い環境では `sh build-mac.sh` のように `sh` 経由で起動する。）

### 成果物（`build-mac/bin/`）

| ファイル | 中身 |
| --- | --- |
| `ez_midiviewer.clap/` | プラグイン本体。**macOS の CLAP は bundle**（`Contents/Info.plist` + `Contents/MacOS/ez_midiviewer`）。`scripts/make_clap_bundle.sh` が作り、最後に **ad-hoc サイン**（`codesign -s -`）をする。未サインの bundle を recent macOS のホストは弾くことがある。plist の `CFBundleName` は `EZ-MIDIViewer`、`CFBundleIdentifier` (`dev.dora3dora.midi-viewer`) とベンダー (`dora3dora`) は CMake が `src/core/naming.h` から読んで渡すので、ホストに見える名前とずれない |
| `libez_midiviewer.dylib` | 同じ本体の素の共有ライブラリ。bundle を嫌うホストや診断向けに残る |
| `tmselftest` | ホスト不要のユニット診断（mididata 実解析＋プリセット／キットの往復） |
| `tmportcheck` | `src/port/apple`（Win32 用語の受け皿）そのものの診断（32 検査） |

### 導入（DAW に見える場所へ）

```sh
sh build-mac.sh -Install        # -> ~/Library/CLAP/ez_midiviewer.clap
```

REAPER なら `Options` → `Preferences` → `Plug-ins` → `CLAP paths` に `~/Library/CLAP`
（既定で読むので通常は追加不要）、または環境変数 `CLAP_PATH` にそのパスを足す。
システム全体に入れるなら `/Library/CLAP` でもよい。

---

## 2. 構成（どこが Mac 用で、どこが共通か）

```
src/port/port.h        … OS の入口。Windows では <windows.h>、Mac では下の受け皿
src/port/gfx.h         … 描画の入口。Direct2D ⇔ CoreGraphics を同じ名前で
src/port/wformat.cpp   … ezSwprintf（ワイド sprintf。両デスクで同じ挙動）
src/port/wpath.cpp     … ezPathFromDesktop（外から来たパスを自前の表記へ）
src/port/os.h          … デスクが本当に必要なサービス（パネル・FileManager・ポインタ）
src/port/os_win.cpp    …    Windows 側
src/port/apple/
    win32_base.h/.cpp  …  ファイル／フォルダ／ini／時計／環境／UTF 変換の受け皿（純 POSIX）
    os_cocoa.mm        …  NSOpenPanel・NSWorkspace・ポインタ・既知フォルダ・キー状態
    d2d_canvas.h/.mm   …  Direct2D/DirectWrite と同じ顔の CoreGraphics/CoreText
    cocoa_view.h       …  NSView（EzMidiView）と NSString 変換の宣言
src/dnd/dnd_cocoa.mm   …  NSDraggingSession と NSPasteboard（Windows の OLE 相当）
src/gui/gui_cocoa.mm   …  NSView 側の窓・`clap.gui`（api = cocoa）・入力事件
src/gui/gui_window.cpp …  共通の窓。hwnd 由来の所だけ `#ifdef _WIN32`
src/core, src/plugin, src/audio, src/gui/guipanes/guiinput … 完全に共通
```

`clap.gui` は、Windows ビルドが `api = "win32"` を返すのに対して Mac ビルドは
**`api = "cocoa"`** を返す（`src/gui/gui_cocoa.mm` の `guiIsApi` / `guiPreferred`）。
floating も create できる（`is_floating` では api 名を空にしてよい）。

---

## 3. Mac が手元にないとき（Windows からの検証）

Cocoa の part（`*.mm`）は macOS SDK が無いとコンパイルできません。
それ**以外**は全部このマシンで動くので、WSL の Ubuntu 側から確認します。

```powershell
wsl -d Ubuntu bash scripts/dev_linux_syntax.sh    # 共通コードが Mac 用ヘッダで通るか（23 ファイル）
wsl -d Ubuntu bash scripts/dev_posix_check.sh     # tmportcheck 32 + tmselftest 772 検査（mididata 実解析）
wsl -d Ubuntu bash scripts/dev_link_ports.sh      # .mm が答えるべき 49 名が全部定義されているか
wsl -d Ubuntu bash scripts/dev_port_signatures.sh # port の宣言 88 件に対応する定義があるか
```

`dev_posix_check.sh` が通れば、**ライブラリ本体（MIDI 解析・ツリー・設定・キット・合成）は
Mac と同じコードで正しく動く**ことが分かっています。`dev_link_ports.sh` が通れば、
**Mac 上でリンクが止まって名前が見つからない**という事態がありません。
残るリスクは `*.mm` の中身だけなので、そこは Mac で一度 `sh build-mac.sh -Test` を回す。

（Linux で立っているのは `src/port/apple/win32_base.cpp` が呼ぶのと同じ POSIX 呼び出しだから。
macOS 固有の既知フォルダ（`~/Library/Application Support`）も同じ関数が答えている。）

---

## 4. 両ビルドで同じにする決まり（ソースを書くときの注意）

| 決まり | 理由 |
| --- | --- |
| ワイド文字列の sprintf は **必ず `ezSwprintf`**（`std::swprintf` を使わない） | Windows の `%s`（ワイド書式中）は wide string を読むが、POSIX の libc は **byte string** と読む。Key 名 `C#2` が `C2` になり、キットファイルが壊れていた。`ezSwprintf`（`src/port/wformat.cpp`）が `%s` → `%ls` を肩代わりする。既存 114 箇所は `tools/wfmt_rename.ps1` で置換済み |
| パス区切りは**プログラム内部では常に `\`**、POSIX へ渡す直前で `/` にする | 共通コードの leaf／join／比較が `\` 前提。外から入るパス（ argv、host の `init(plugin_path)`、NSOpenPanel、ドラッグ、`EZMV_SETTINGS`）は `ezPathFromDesktop()` で正規化する。Cocoa 側の `ezWideOfNSString` / `ezWideOfUtf8` は変換済み |
| `std::wstring` は **BMP の中だけ**保証 | Windows は UTF-16、macOS は UTF-32。フォルダ名に絵文字（補助文字）を入れると引き継げない |
| Objective-C++ は **non-ARC**（`alloc` / `release` を手で） | CMake は `-fobjc-arc` を付けない。付けると二重解放になる |
| `BOOL` の型を自作しない（`src/port/apple/win32_base.h` が objc.h と同じ形に合わせる） | macOS の SDK は arm64 では `bool`、それ以外では `signed char` として `BOOL` を**すでに**定義している。`typedef int BOOL;` は再定義エラーになり、また .cpp（共通コード）と .mm（port）で **mangled name がずれてリンク不能**になる |
| 座標は `NSView` の `convertPoint:toView:/fromView:` ⇔ `NSWindow` の `convertPointToScreen:/FromScreen:` で組み合わせて読む | `convertRectToScreen:` は **NSWindow のメソッド**（NSView には無い）。EzMvView は `isFlipped = YES` なので view 内は top-left = Win32 の client座標、screen 座標だけ上下を反転する |
| OS の語彙（`HWND`・`GetFileAttributesW`・`GetPrivateProfileStringW` …）は `src/port` 経由で使う | `src/core`・`src/plugin`・`src/gui` に `<windows.h>` を直接 include しない（していない。`scripts/dev_linux_syntax.sh` がそれを保証する） |
| ホスト要望の窓 api 名はデスクごとに切り替える | `CLAP_WINDOW_API_WIN32` ⇔ `CLAP_WINDOW_API_COCOA` |

---

## 5. Mac 版で違うところ・まだの実機未確認

- **設定の場所**: `~/Library/Application Support/EZ-MIDIViewer/ez_midiviewer.ini`
  （ファイル名・ini の書式は Windows と同じ。`EZMV_SETTINGS` で上書き、旧 `%APPDATA%` 相当）。
  古い Windows インストールの **Shift-JIS の ini も読める**（port が iconv で UTF-8 にする）。
- **プリセット**: 同じ場所に `themes/`（`.tmtheme`）・`synths/`（`.tmsynth`）・`note_maps/`（`.tmmap`）。
  **初期プリセット 3 件（配色 `Default`・内蔵キット `Standard`・ノートマップ `Toontrack_to_GM`）は、そのフォルダに
  無いときだけ初回の起動で書き出される**（テキストはプラグイン本体に埋め込み。`EZMV_THEMES` / `EZMV_SYNTH` /
  `EZMV_PRESETS` でフォルダを差し替えられる）。旧名だったフォルダ・ini・`TMTV_*` 環境変数は読まない。
- **ドラッグ**: Windows の CF_HDROP / FileGroupDescriptorW に相当するものは無い。
  Mac では `NSDraggingSession` が **file URL** を渡し、pasteboard も file URL を置く
  （`src/dnd/dnd_cocoa.mm`）。DAW が受け取る payload はそのホストの読み方になる。
- **キー**: `VK_*` は port が macOS の key code から組み立てる（`keyDown:` ののち、文字は
  `[event characters]` から `onChar` へ）。**Command は Ctrl として効く**。
  **IME 経由の日本語入力は未接続**（`insertText:` を実装していない。ローマ字の短縮キーはそのまま効く）。
- **フォント**:  DirectWrite の face 名（`Segoe UI` / `Consolas`）は Mac には無い。
  `d2d_canvas.mm` が face 名を見ないで解決する: `Consolas` か `Mono` を含めば
  **monospaced system font**、それ以外は **system font**（日本語は fallback で出る）。
  重さだけ `normal / semibold / bold` を引き継ぐ。フォントキャッシュはプロセス生存中。
- **まだ Mac 実機で確認していない**: 各 DAW（REAPER / Waveform / Bitwig …）への埋め込み、
  Retina での DPI、リサイズ・グリップ、ダブルクリック、ホイール量、HiDPI の文字サイズ。
  上記の `dev_*.sh` はそれらを含まない。
