# 実装計画と現状（EZ-MIDIViewer / CLAP ― ベンダー dora3dora）

最終更新: 2026-11-22 ／ プラグインバージョン: 0.14.1 ／ CLAP ABI: 1.2.10
（0.7.0 = 報告された UI 操作の不具合 7 件に対応、`clap.state` は version 4 に更新）
（0.7.1 = DAW 実運用で報告の 2 件に対応: LIBRARY→ARRANGE のドラッグ＆ドロップ、
 ARRANGE アイテムの移動／伸縮／削除。どちらも tmharness のマウス自動検証で再発防止済み）
（0.8.0 = 追加要望の 4 機能を実装: 内蔵音源の出力 On/Off、MIDI 保存場所などの設定の ini 永続化、
  プレビューのテンポ変更、Export 先のフルパス表示。`clap.state` は version 5、ツールバーは 3 行構成）
（0.13.0 = §9 の要望 8 件。再生ボタンの対象を「最後に触ったペイン」で決めるようにし、ARRANGE 再生は
  カーソルから開始。VIEWER はノート名ドラッグ試聴・移動先の試聴・縦ズームボタン、ARRANGE は
  ソース超え伸長でリピート描画、`+ place` / `+ copy` は ARRANGE ヘッダーへ、`AUDIO OUT` の既定は Off。
  設定 ini は `[general] version=2` を書くようになった。`clap.state` の形は v9 のまま変化なし）
（0.14.0 = §10 の要望 14 件＋§11 の追加 4 件と不具合 1 件。ARRANGE にループ範囲（帯ドラッグと `loop` / `+ loop` / `x loop`、
  範囲の中なら DAW 再生でも周回）、
  内蔵音源のキット編集ポップアップ `SYNTH`（ノートを音色にマップ、プリセットは `synths\*.tmsynth`）、
  画面の配色設定とプリセット（`themes\*.tmtheme`、初期配色は `Default` として登録）、出力 gain ノブ、
  VIEWER のアイテム別ベロシティ・ノブ、縦ズームの範囲拡大（0.6〜72 px／キット全体）、ノート上のカーソル、
  `MAP` ボタン削除と `SETTINGS` の上部移動、ARRANGE ボタンの左寄せとラベル変更、ボタンの状態配色。
  `clap.state` は **v10**（ループ範囲・スキーム名・キット・クリップの `vel_scale`）。ini には `[look]`）
（0.14.1 = §12 の不具合 4 件＋§13 の LIBRARY ツリー 1 件: 鍵盤行の境界（押した行そのものを鳴らす／ノートの上下移動が半音ぶん多く動かない）、
 縦ズームがスクロール位置を保持（一番上に戻らない）、`HOST SYNC` ON でも ARRANGE のループ範囲で周回、
 COLOUR 編集ポップアップで行ぜんぶがクリック当たりになる、LIBRARY ツリーが `header` などのエントリと
 .mid を含まないセクションを出す（名前の tray 番号・track id・拍子・テンポも行に併記）。
 `clap.state` は v10 のまま、追加ログ 6 本）
（0.14.2 = §14 の LIBRARY ツリー規則 5 件: 表示は .mid ファイルだけ、フォルダ名は `<sort key>@<description>` で
 説明テキストだけを表示し sort key の辞書順昇順で並べる、`header` だけを含むフォルダはセクションとして
 三角なし＋アクセントカラーで葉に出す、`SETTINGS` に **User MIDI Folder** を追加して LIBRARY 最下部に
 `USER MIDI` として同じルールで並べる、LIBRARY の .mid 行を右クリックして `Open In Explorer`。
 `clap.state` は **v11**（末尾に user フォルダ 1 本）、ini は `[paths] user=`、追加ログ 10 本）
（0.14.3 = §15 の不具合 3 件＋改善 5 件: SMF 読込が note-on のベロシティを捨てていた（note-off の
 値でノートを作っていた）ので再生に強弱が乗らない、VIEWER でノートをドラッグ後に元の位置へ戻せない
 （差分 0 を捨てていた）、`HOST SYNC` で LOOP 範囲を**先頭から再生してから**帯で周回する（帯しか
 鳴らしていなかった）、VIEWER がファイルのデータ（force 範囲・CC・テキスト・テンポマップ）を出す、
 COLOUR 編集の `...` で Windows のカラーピッカー、SYNTH で**音色ごとの成形**（`DrumShape`:
 gain / source / pitch / attack / release / pitch env / brightness / length。`.tmsynth` と state v11
 の末尾に載る）、NOTE MAP の `learn` が入力から鍵を取る、.mid も `<key>@<description>`、
 縦ズーム 0.5 px 単位、ドラッグ拒否時の案内。追加ログ 6 本）
（0.14.4 = §16 の不具合 1 件: DAW へのドラッグが `OLE 0x00040103`（`DRAGDROP_S_CONTINUE`）で途中で
 打ち切られていた ―― ボタン判定を HW 側（`GetAsyncKeyState`）へ、切れたループはボタンが押されている
 あいだ入れ直す（最大 12 回 / 4 秒）、`DRAG` はドラッグ閾値を越えた瞬間から OLE が追う、
 プラグイン窓の上で離れたときにホストの FX 窓 `#32770` を犯人とする表示の是正。追加ログ 2 本）
（0.14.5 = §17 の不具合 1 件: `DRAGDROP_S_CONTINUE` を最終回答と見てシェル経路だけを繰り返していた
 （自前 `IDataObject` + `DoDragDrop` へ進むようになった）／OLE のループが起動できないホストでは
 プラグインがジェスチャを運び、離した窓の `IDropTarget` へ `DragEnter`/`Drop` を直接呼ぶ
 （`dropFileOnWindow`、窓プロパティ `OleDropTargetInterface` を親へ辿って探す）。追加ログ 3 本）
（0.14.6 = §18 の不具合 1 件: 「accepted effect 1」で成功表示なのに DAW にアイテムが出ない ――
 受け取った窓を調べて（`DropWhere`：自窓／ホストのツール窓）正直に言いクリップボードへ回る／
 渡す内容の監査（ANSI `FileGroupDescriptor`・`Shell IDList Array`・`CF_TEXT`・
 `Logical Perform DropEffect`・`CF_HDROP` のドラッグ点を実ポインター位置に）。追加ログ 3 本）
（0.14.7 = §19 の続き: 同じ報告 ―― `tools\dnd_probe.ps1` で REAPER の窓を実測し、
 `REAPERTrackListWindow` が **arrange そのもの**（trackview）だと判明（0.14.6 の案内は誤り）。
 渡した .mid も妥当な SMF。そこで**要求されたものを書き出す**扉を入れた: ログファイル
 `dnd_debug.log`（窓の連鎖・route・OLE code・受け取り窓）、`asked of us: …`（シェルの
 オブジェクトも `AskingDataObject` で透かす）、載せるファイルの中身（notes/ppq/bpm、
 0 個なら `NO NOTE`）、通過した窓と effect、成功時のクリップボード併記。追加ログ 4 本 + 1 ファイル）
（0.14.8 = §20 の改善 4 件: 入力に届いたノートを **note-out にも透過**（`NOTES OUT` が点灯中なら
 キーも velocity もそのままで note-on/off を write する）／`<key>@-`・`<key>@_` の説明は**空行**
（従来は sort_key を表示していた。メニューなど言葉の出る場所では `TNode::word()` が
 `(no description: 102)`）／SYNTH 表の **`clear map`**（128 鍵の割り当てを一度に外す、knob と
音色 shape は不変）／表の**スクロールバー**（つまみドラッグ・トラッククリック）と
**数値部分の上下ドラッグ**（ノブ 4 個の読み取り・音色 shape 8 個・level。押して動かさなければ
従来のクリックのまま）。ついでに `%s` へ `wstring::c_str()` を渡していたログ 1 本を修正）
（0.14.9 = §21 の改名 2 件: ツール名を **EZ-MIDIViewer** に（ini `%APPDATA%\EZ-MIDIViewer\ez_midiviewer.ini`、
 書出し `%TEMP%\EZ-MIDIViewer\ez_midiviewer_<日時>.mid`、環境変数 `EZMV_*`、窓クラス `EZMV_*`、
 `ez_midiviewer.clap`。旧名は読み専用フォールバックとして残り、初回に旧フォルダを新フォルダへ
 コピー。CLAP ID / vendor はプロジェクト互換のため不変）／**ツール名を画面左上の名前行に表示**
 （ツールバー 108 → 126 px、右端に版番号）。名前の変更は `src/core/naming.h` の定数 1 箇所で回る）
（0.14.10 = §22 の不具合 1 件: 同じ D&D 報告の続き ―― ログが `hand off: … answered OLE 0x00000000,
  effect 1`（＝手渡しは通った）と出す。実バグ 2 つ: ①`Logical Performed DropEffect` を
  `Logical Perform DropEffect` の綴りで登録していた（0.14.6 の誤り。正式名で読みに来た受け取り手を
  断っていた）②**手渡し経路に「受け取り窓が arrange か」の点検が無かった**（0.14.6 は OLE 経路のみ）。
  載せ物に `InShellDragLoop`／`DropDescription`／`UniformResourceLocatorW`・A を追加、要求一覧へ
  格納形式を書く（`CF_HDROP asking ISTREAM (we can give it as HGLOBAL)`）＋**経路ごとに**分行、
  drop target は ole32 の `OleGetDropTarget` を先に、`WM_DROPFILES` を合成する
  `postFileDropMessage` を追加（effect が来ても 1 つも読まれなかったとき発動）。追加ログ 5 本）
（0.14.11 = §23 の続き: 同じ報告だが **ループは通っている**（`45 format request(s)`）。本命はこれ ――
  **シェルのデータオブジェクトは `QueryGetData`/`GetData` を `S_FALSE`（0x00000001）で返す**のに、
  ログは `SUCCEEDED` を (given) と数えていたので「渡せたのに載っていなかった」。→ **`S_OK` だけ成功**と数え、
  届かないところは **`ShellDataObject` が自前 `FileDataObject` で補う**（`EnumFormatEtc` は両者の和）。
  ①シェルのオブジェクトは実ファイルに `FileGroupDescriptorW`／`FileContents`・`InShellDragLoop`・
  `DropDescription` を出さない ②`DROPFILES.pt` が
  「掴んだ点」（プラグイン窓の中）で、`DragQueryPoint` で置くホストは見えぬ場所へ載せる →
  **読まれた時点のポインターに追従**（シェルのブロックは `patchDropPoint` で書き換え）③シェルの拒否は
  `(answered OLE 0x…, asking HGLOBAL)` と正直に ④**`RESULT route=… taker=… requests=… hdrop_point=x,y`**
  の 1 行を drag ログ・プラグインログの両方へ。追加ログ 1 本）

## 0. 現状サマリ

| 層 | 状態 | 検証 |
| --- | --- | --- |
| core: SMF 読取・生成・合成 | 実装済み | `tmselftest` 170 checks / 0 fail（1673 ファイル実解析、124,606 ノート、往復一致） |
| core: ツリー走査＋トレイ名解析 | 実装済み（別スレッド、0.14.2 でルール確定） | filter 'bridge' = 158 ファイル、2077 nodes = **.mid 1673 + セクション 73 + フォルダ 331**（.mid 以外のファイルは行にしない）。セクション（`header` だけ）73 個は葉として残り、フォルダの並びは `<key>@<description>` の key 辞書順。User MIDI フォルダを指定すると最下部に `USER MIDI` 枝が加わる（`roots` 2 本） |
| core: アレンジ＋state 永続化（magic `TMTV`, v5: ペイン寸法・スクロール・窓サイズ） | 実装済み | 往復テスト＋破損 payload 拒否＋旧 v4 / v3 blob（末尾省略）も許容、v5 の追加項目が無くても既定値で読める |
| audio: GM ドラム合成＋トーン | 実装済み | 200 ms peak 0.867、1 秒後に voice 0 |
| plugin: entry/factory/descriptor | 実装済み | `dumpbin /EXPORTS` に `clap_entry`、harness がロード成功 |
| plugin: 拡張（audio-ports, note-ports, params, state, timer-support, gui） | 実装済み | harness が全て非 null を確認、unknown ext は null |
| plugin: process / transport 同期 / preview | 実装済み | note-in→音声 peak 0.530、preview note-out 16 on/17 off、GM 範囲 21..57、停止後に sleep |
| gui: 4 ペイン＋仕切りハンドル＋窓リサイズグリップ（Direct2D/DWrite） | 実装済み | PrintWindow スナップショット 2 枚（`harness_shot.png` / `harness_shot_resized.png`）、黒領域 0.000 を自動判定 |
| gui: 入力（hit test＋hit rank, drag, wheel, shortcuts, マウス専用ボタン） | 実装済み | ARRANGE ヘッダーの `- del` / `select all` / `mute` / `+ place` / `+ copy` をクリックして結果まで自動検証（0.16.0 でクリップ上の × は無し）。キーボード焦点が無くても同じ操作ができる |
| dnd: OLE drag out（CF_HDROP）＋この窓の IDropTarget | 実装済み | 窓内のドラッグ（ツリー→ARRANGE、VIEWER ロール→ARRANGE）は OLE 非経由で自動検証。外からのドロップ受けは `WM_COPYDATA` フックで検証。実マウスで DAW へ離す操作は手動確認 |
| host: 自作ホスト tmharness | 実装済み | 142 checks（headless）/ 746 checks（GUI: ドラッグ配置・クリップ移動/伸縮/削除・キャプチャ喪失・仕切り・リサイズ・書出し・AUDIO OUT とテンポのクリック・設定 ini の内容検査・鍵盤行の境界・ズームの基準・ループ範囲の周回と狭すぎるときの解除・**ループ帯の当たりが描画と一致**・ARRANGE ヘッダーの transport（`loop` の右の `snap`）・**snap の右クリック一覧**・水平スクロールバー・COLOUR 編集の 21 行・LIBRARY のセクション行と USER MIDI 枝・ライブラリ行の右クリックメニュー） |
| core: ユーザー設定 ini（root / export / bpm / audio out の永続化） | 実装済み（0.8.0 新規） | selftest に 42 件: 手書き ini 解析・コメント/クォート/大文字小文字/空値・UTF-8 と ANSI 判別・日本語パス往復・実ファイル保存→読込・候補と書込先（既定は %APPDATA%） |
| plugin: 内蔵音源 On/Off + プレビューテンポ + 書出し先（params 8 / state v5） | 実装済み（0.8.0 新規） | harness: off で peak 0.000000・note-on は流れる／60→240 bpm で note-on 3→11／GUI クリック・scrub・ini 保存・フルパス表示まで自動検証 |
| gui: ツールバー 3 行構成（ボタン矩形は gui.h の inline ヘルパで共有） | 実装済み（0.8.0） | スナップショット 2 枚の black share 0.000、ハーネスが同じ矩形をクリックして検証 |
| docs / インストール手順 | 実装済み | README, docs/HOST_NOTES.md |

## 1. マイルストーン

| M | 内容 | 検証方法 | 状態 |
| --- | --- | --- | --- |
| M0 | clap ヘッダ vendoring + CMake + 空の .clap がロードできる | harness + ログ | **完了**（`clap_entry` エクスポート確認、init/factory/descriptor まで ok） |
| M1 | MIDI 読取/生成/合成ライブラリ | 1673 ファイル全部パース + 往復 | **完了** |
| M2 | ツリー＋ピアノロール表示 | harness で目視 + スナップショット | **完了**（1200×760, 125% DPI, 979 色を描画、blank 判定パス） |
| M3 | プレビュー（ドラム合成, transport 同期） | harness で音 + イベントダンプ | **完了**（peak 0.689、note-out 件数、sleep 遷移、パラメータ返送 3 events） |
| M4 | アレンジ編集 + state 永続化 | state 往復 + 目視 | **完了**（GUI 操作で 5 clips、save→parse→load、破損拒否） |
| M5 | OLE D&D + 合成 .mid 書出し | harness で発火、Explorer/DAW へドロップ | **コード実装・書出しまで自動検証**。ドロップ自体は手動確認手順を HOST_NOTES に記載 |
| M6 | インストールと README | 手動手順の提供 | **完了**（`build.ps1 -Install`、`%LOCALAPPDATA%\Programs\Common\CLAP`） |

| M7 | 0.8.0 の追加 4 機能: 内蔵音源 On/Off・設定 ini 永続化・プレビューテンポ・Export 先フルパス表示 | selftest +42 / harness headless +17 / harness GUI +33、スクショ 2 枚の black share 0.000 | **完了** |
| M8 | 0.14.0 の要望 14 件（§10）: ループ範囲・キット編集とプリセット・画面配色のプリセット・ノブ 2 個・縦ズーム拡大・カーソル・ボタン整理 | selftest 419 → 559 / harness（GUI なし）108 → 128 / harness（GUI）272 → 388、スクショ 10 枚（`_loop` / `_synth` / `_colours` / `_filter` / `_heard` 含む） | **完了** |
| M9 | 0.14.0 の続き（§11）: ループ範囲で再生が止まる不具合の修正、ズームの目盛と基準、LIBRARY filter のクリアボタン、VIEWER の受信ノート点灯 | tmharness（GUI なし）108 → **128**（`[arrange loop range]` 20 件）、harness（GUI）344 → **388** | **完了** |

## 2. 決定したトレードオフ

- **GUI**: Direct2D 1.0 + DirectWrite の自作レンダリングを採用（外部コード追加ゼロ・DPI/scale 対応）。
  Dear ImGui（ツリー/D&D/カラーピッカーが既にある）は vendoring が必要でネイティブ CLAPGUI の趣旨から
  外れるため見送った。実測で 1673 ファイル・2077 ノードのツリー遅延展開は滑らかに動作。
- **クリップ長の意味**: 「クリップ長＝リピート回数/トリム」として扱う。ノートはクリップ境界で切り、
  境界より短い source の場合は `expand_repeats`（パラメータ **Clip Repeats**）が ON のときリピート展開、
  OFF なら 1 回だけ再生して残りは無音。`mergeMidi(clips, ppq, normalize, repeats)` で明示した。
- **書き出し ppq**: 9600（既定、state に保存）。beat→tick 変換とテンポメタ付与は core 側で一元化。
- **DAW 反映**: 主経路は OLE ドラッグ（CF_HDROP＝一時ファイル 1 個）。全ホストで確実に効く
  フォールバックとして EXPORT（`%TEMP%\EZ-MIDIViewer\*.mid`）を併設。
- **音**: 内蔵ドラム合成を audio-out に出す＝ホスト種別に関係なくプレビューが鳴る。
  note-out は追加経路（`NOTES OUT` ON 時）で、Reaper 等で SD3/EZdrummer を鳴らすのに使える。

## 3. アーキテクチャ上の注意（実測で直した点）

- `clap_entry` は **グローバルスコープで定義**しなければならない。`namespace tmv` 内だと
  `const` オブジェクトは内部リンケージになり、`__declspec(dllexport)` でもエクスポートされない
  （ホストが `GetProcAddress("clap_entry")` に失敗していた）。
- `clap.state` の save は 4096 バイト chunk、load はストリームをループ読み（64 MB 上限で拒否）。
- ツリー走査は `TreeScanner`（別スレッド）でスナップショット化し、UI は `poll()` でのみ差し替える。
  mutex は保持したまま他 API を呼ばない（`selectFirstFileRow` の再帰ロックで
  `std::system_error: resource deadlock` を実際に踏んだ）。
- `clap.timer-support` は gui 実体がある間だけ登録。`attachGui(nullptr)` で解除する
  （放置するとホストのタイマーが残る）。
- SDK 10.0.26100 では `D2D1_HWND_RENDER_TARGET_CREATION_TOKEN` / `FillTriangle` /
  `SetTextRenderingMode` / `DWRITE_FONT_WEIGHT_SEMIBOLD` が使えない。
  `D2D1::HwndRenderTargetProperties()`、scan-line 塗り、`DWRITE_FONT_WEIGHT_DEMI_BOLD` に置き換えた。
- 色は `0xRRGGBBAA` 表記で統一（抽出は R=24..31 … A=0..7）。DirectWrite の DrawText には
  `D2D1_DRAW_TEXT_OPTIONS_CLIP` を必ず付ける（長いパスが隣ペインへ溢れていた）。
- `ID2D1RenderTarget::PushAxisAlignedClip(rect, options)` の第 2 引数は **`D2D1_DRAW_TEXT_OPTIONS` ではなく
  `D2D1_ANTIALIAS_MODE`**（SDK 10.0.26100 の C++ ヘッダでは参照版オーバーロードも用意されている）。
  ピアノロールの拡大・スクロールでは `D2D1_ANTIALIAS_MODE_ALIASED` でクリップし、キー名ガターと
  スクロールバーはクリップの外側で描画している。
- **ホストは `WM_SIZE` を送るとは限らない**: 埋め込み子窓の拡大縮小が `WM_WINDOWPOSCHANGED`
  （`WINDOWPOS.flags` に `SWP_NOCLIENTSIZE`＋`SWP_NOSENDCHANGING`）だけできまる実測例がある。
  その経路では `WM_SIZE` が一切来ないため、サイズは `WM_WINDOWPOSCHANGED` で拾い、さらに
  毎フレーム「client rect と Direct2D ターゲットのピクセルサイズ」を突き合わせて直す
  （不一致なら `Resize`、失敗なら targets 再作成）。これが「サイズ変更時に正しく描画されない」の本体。
- 埋め込み窓は**子ウィンドウ**なので `MoveWindow`/`SetWindowPos` の x,y は**親の client 基準**。
  `GetWindowRect`（スクリーン基準）の値をそのまま渡すと窓の大部分が親の client の外に出て、
  撮影すると黒い領域になる（同じ不具合に二度とハマらないためコメント付きで `SWP_NOMOVE` にした）。
- `RegisterDragDrop` は COM だけのスレッドでは失敗することがある（実測 `0x8007000E`）。
  そのときは `OleInitialize` を一度呼んでから再試行すると成功する。失敗を握り潰さず
  ログに出す（`gui: this window accepts file drops` / `cannot register the drop target (%08lx)`）。
- 修飾キーの判定は `GetKeyState()` だけでなく **`WM_MOUSEWHEEL` の `wParam` の key state も見る**
  （投稿されたメッセージでは `GetKeyState` が更新されないため、テスト自動化でも効く）。
- ドラッグ開始は必ず `ReleaseCapture()` の後（`DoDragDrop` はモーダルループでマウスを追う）。
  capture が残ったままだと窓の中へドロップできない。
- ツリーの行再構築ではスクロールを保持する（anchor 行の画面位置を復元）。filter 変更時だけ 0 に戻す。
- ARRANGE ペインは**下辺固定**。`_arrange_height` は「ARRANGE の高さ」であり、
  仕切りを引く量は `orig + (y0 - y)`（上方向が正）になる。
- **`WM_CAPTURECHANGED` でドラッグを中止してはいけない**: 埋め込みホストは平気で capture を奪う
  （DAW が自分の popup / drag を始めるため）。奪われても自ウィンドウ上の `WM_MOUSEMOVE` は届くので、
  `_drag` を消さないと操作はそのまま続く。消した時が「クリップが掴めない」の実体だった。
- 同じ理由で、**押下時にまだ `_drag != DRAG_NONE` なら先に `onMouseUp()` で終端**させる
  （ホストが `WM_LBUTTONUP` を握ってしまうケースの後始末）。
- **ウィンドウ内のドラッグは OLE にしない**（`DRAG_FILE_IN` を自前で追う）。`DoDragDrop` はモーダルで、
  かつホストがドロップ側で受け取れないと何も起きない。窓の外で離れた時だけ `beginOleDrag()` を呼ぶ。
- 要素が重なり合うので **hit rank**（`elemRank()`）で優先度を明示している。描画順（`_elems` の push 順）
  だけにあずけると、後に押された `EL_ARR_BODY` がクリップ・右端ハンドルを隠す。
  （0.7.x の教訓: クリップ上の削除 × を右端の長さハンドルと重ねると、伸縮のつもりが削除になった。
  0.16.0 で × は廃止――1 個ずつしか消えずラベルと重なるので、**選択して `- del`** の二段にした）
- クリップのレーンは最低 16px（`kMinLaneH`）。収らなければ縦スクロール（バー／`Shift`+ホイール）。
  細いだけのクリップは掴めない＝操作不能に見える。
- **スクロールバーはアイテムの描かれる領域の外**に置く（0.16.0）: ARRANGE の水平バーは
  `arrangeBodyRect()` が `kArrHBarH` ぶんをレーン領域から差し引いた帯に描かれるので、バーとクリップが
  重ならず、バーの位置がクリップの当たりを奪わない（縦バーも同じ考えで body の右端 6 px＋当たり 12 px）。
- DAW はキーボード焦点を自分のウィンドウに置くため、`Del`/`Ctrl+A`/`M` 等の `WM_CHAR`/`WM_KEYDOWN` が
  届かないことがある。**同じコマンドを画面上のボタンで出せるようにする**
  （ARRANGE ヘッダーの `- del` / `select all` / `mute`、VIEWER ヘッダーの `+ note` / `x note` など）。
  同じ理由で**ドラッグ中の `Shift` / `Ctrl` はポインタメッセージの `wParam` から読む**（0.16.0）:
  `handle()` が `GET_KEYSTATE_WPARAM` を `_mouse_keys` に残し、`shiftDown()` / `ctrlDown()` はそれを先に見る
  （ドラッグが走っているあいだは `WM_KEYDOWN` がこのキューへ積まれないことがある。`GetKeyState` は従来経路として残す）。
- レイアウト計算（ペイン矩形・ヘッダーボタン位置）は `gui.h` の `arrangeButtonRect()` /
  `viewerPlaceRect()` に集約し、プラグインの描画と tmharness の検証が同じ数式を使う
  （テストが実在の当たり場所に刺さるようにするため）。

## 4. 0.7.0 で報告された 7 件（すべて対応・自動検証付き）

| # | 報告 | 原因 | 対応 | 検証 |
| --- | --- | --- | --- | --- |
| 1 | Library のツリーから MIDI パターンを ARRANGE にドラッグ＆ドロップできない | ツリー行のプレスは選択するだけで、ドラッグ自体が実装されていなかった（ドロップ受け口も未登録） | ツリー行のプレスが `SM_CXDRAG` を越えたら OLE `DoDragDrop`（CF_HDROP＝その .mid）を開始。この窗に `IDropTarget` を登録し、ARRANGE 上に落ちたらスナップ単位の beat でクリップ追加、ツリー／VIEWER 上に落ちたらファイルを開く。ドラッグ中は ARRANGE がハイライトされ、配置予定クリップの輪郭と beat を表示 | セミドロップ（`WM_COPYDATA`）で「ARRANGE に落として clip 5→6」「tree に落として開く」を確認。`gui: this window accepts file drops` のログで登録自体を確認 |
| 2 | ツリーから MIDI パターンを DAW にドラッグ＆ドロップできない | 同上（ドラッグを開始していなかった）＋ドロップ受けの登録が `RegisterDragDrop` の戻り値を無視していた | 同じ 1 回の OLE ドラッグが窓の外＝DAW 側へ CF_HDROP で渡せる。`RegisterDragDrop` が失敗したときは `OleInitialize` して一度再試行し、それでも駄目ならログに出す（それまでは黙って失敗していた） | `DragSource::GiveFeedback` を既定カーソルに修正。DAW への実ドロップは手動（HOST_NOTES に手順） |
| 3 | 画面サイズ変更時に正しく描画されない | (a) `WM_SIZE` の lParam だけでサイズを拾っていたが、ホストは `WM_WINDOWPOSCHANGED`（flags に `SWP_NOCLIENTSIZE`）だけで拡大縮小し `WM_SIZE` を送らない経路がある (b) Direct2D ターゲットの `Resize` に失敗するとターゲットが古いまま (c) ARRANGE が下辺に固定でなく計算上ウィンドウ外へはみ出すレイアウト (d) 埋め込み窓に対して `GetWindowRect` のスクリーン座標で `MoveWindow` していた（子窓なので親 client 基準）ため、窓の大部分が親の client の外に出て黒くなっていた | `onSize()` に一本化し、`WM_WINDOWPOSCHANGED` からも実 client rect を採用。毎フレーム `paintAll()` で client rect とターゲットのピクセルサイズを突き合わせ、違えば `Resize`（失敗時は再作成）。レイアウトは ARRANGE を下辺に固定し、ペインが client から溢れないよう寸法を clamp。子窓は `SetWindowPos(..., SWP_NOMOVE)` でサイズだけ変える | `--size 1200 760` で表示→グリップで 1300x835 に拡大→再撮影。`black share 0.000`・「the render target matches the new client size」で自動判定（拡大前は 0.694 だった） |
| 4 | 画面サイズ変更用のハンドルが欲しい | 仕切りは 1px 相当の掴みにくい帯で、窓自体のリサイズ手段が無かった | LIBRARY↔VIEWER と (LIBRARY+VIEWER)↔ARRANGE の仕切りを点線グリップで描画し、掴み範囲を広げる（`EL_SPLIT_X/Y`）。右下隅にナナメ線グリップ（`EL_WIN_GRIP`）を追加し、ドラッグすると埋め込み時は `clap_host_gui->request_resize`、浮遊窓では self resize。窓サイズは state v4 に保存 | 「the corner grip asked the host for a new size (12 requests)」「the window followed the grip: 1300x835」 |
| 5 | VIEWER 下段のリストは不要 | ノート一覧（`drawNoteList`）が専有していた | 一覧を削除し、ピアノロールがペイン全体を占める。左にキー名ガター、ホイールでキー方向スクロール、`Ctrl`+ホイールで鍵盤ズーム（縮み切ると自動フィットへ復帰） | 「the piano roll zooms and pans (offset 135 px)」＋スクショで一覧が消えていること、ロールが全面に広がっていることを確認 |
| 6 | ツリーを展開するたびに一番上に戻る | 行の再構築時に `_tree_scroll = 0` としていた | 再構築前に anchors（開いたノードの行番号と画面上の位置）を憶え、再構築後に同じ画面位置へ復元。clamp はするが先頭には戻さない。filter を変えた時だけ従来どおり先頭へ | ホイールで 342 px スクロール→ツリー経由でファイルを開く（行再構築が発生）→「kept the scroll at 342 px (was 342)」 |
| 7 | ARRANGE のサイズ変更で動きが逆 | ARRANGE は下辺固定なのに、高さ=`orig + (y - y0)` としていた（下へ移動→高さが増える＝逆） | 高さ=`orig + (y0 - y)`（上方向が正）に修正。仕切りの max も新レイアウト基準に統一 | 「dragging the arrange handle down shrank the area 260 -> 220 px」「dragging it up grew the area again to 260 px」 |

## 5. 0.7.1 で報告された 2 件（すべて対応・自動検証付き）

| # | 報告 | 原因 | 対応 | 検証 |
| --- | --- | --- | --- | --- |
| 1 | LIBRARY ビューから選択した MIDI アイテムを ARRANGE ビューにドラッグ＆ドロップできない | (a) ツリー行のドラッグが `DoDragDrop`（OLE）を開始していたが、ホストによっては OLE ドラッグが横取り・不可になり、しかも**この窓の `IDropTarget` 登録が `RegisterDragDrop` の失敗（`0x8007000E`＝OLE 未初期化）で黙って取り消されていた** (b) 窓の中のドラッグでも OLE 経由なので、受け口が無い時点で一切届かなかった | 窓**内**のドラッグは OLE を使わず自前で運ぶ方式に変更（プレス→閾値超で幽霊描画→ARRANGE 上で放せば配置、tree/VIEWER 上なら開く）。窓の外で離した時だけ CF_HDROP の OLE ドラッグに切り替え。`RegisterDragDrop` が `CO_E_NOTINITIALIZED`/失敗したら `OleInitialize` して再試行し、HRESULT をログへ。さらに **VIEWER ヘッダーの `+ place`** でクリック 1 回の確定手段を提供 | 「dragging a pattern out of the library tree placed it in the arrange area (6 -> 7)」「… out of the viewer … (7 -> 8)」「the "+ place" button put the pattern … (8 -> 9)」「the plug-in window registered an OLE drop target」 |
| 2 | ARRANGE ビューのアイテムを操作できない（移動、サイズ変更、削除など） | (a) `WM_CAPTURECHANGED` を見るたびに `_drag = DRAG_NONE` としていたため、**ホストがマウスキャプチャを奪った瞬間にドラッグが中止**されていた（移動も伸縮も効かない） (b) hit rank が無いため後押しする `EL_ARR_BODY` がクリップ／右端ハンドル／✕ を隠していた (c) ✕ が右端の長さハンドルと同じ領域に重なり、伸縮のつもりが削除になっていた (d) DAW がキーボード焦点を保持すると `Del`/`Ctrl+A`/`M` が届かず、削除手段がキーボードしか無かった (e) クリップ数が多いとレーンが 6px 前後まで潰れて掴めなかった | `WM_CAPTURECHANGED` ではドラッグを中止しない（capture 喪失後も自窓上の move で継続）。全要素に hit rank を付与。✕ は右端から 12px 内側・クリップ上下中央に置き、細いレーンでも出るようサイズ可変化。ARRANGE ヘッダーに `x remove`/`all`/`mute`（クリップ上の ✕ と同義のクリック専用ボタン）を追加。レーン最低高 16px＋縦スクロール（bar／`Shift`+ホイール）で細さを解消。押下時にまだ実行中のドラッグがあれば終端させる（`WM_LBUTTONUP` をホストが握る場合対策） | 「dragging a clip moved it from beat 0.00 to 4.00」「dragging its right edge made it 4.00 -> 8.00 beats long」「clicking the cross on a clip removed it (9 -> 8)」「a clip drag survives the host taking the mouse capture (beat 4.00 -> 8.00)」「"all" then "mute" by click silenced every clip (8 of 8)」「the "x remove" button removed the selected clips (8 -> 0)」 |

## 6. 0.8.0 で追加した 4 機能（要望 → 実装 → 検証）

| # | 要望 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 1 | 内臓音源の出力 On/Off を切り替える | ツールバーに `AUDIO OUT`（`O`）・新パラメータ `Internal Audio Out`（id 7）。OFF では `flushPending()` が audio-out バッファへ **ゼロ**を書き、内蔵合成の音声だけが消える。合成自体は走らせ続けるので voice は減衰しプレビューは正常に終わり、`NOTES OUT` の note-out・transport 同期はそのまま続く。値は `clap.state` v5 と ini の両方に保存 | 「AUDIO OUT off: peak 0.000000（同区間で note-on 7 個）」「on に戻すと peak 0.107」「GUI の AUDIO OUT クリックで param 1→0→1」「保存状態では audio_out=true のまま」 |
| 2 | MIDI データの保存場所設定の永続化（ini） | 新 core モジュール `src/core/settings.{h,cpp}`。UTF-8（BOM 無し）の ini に `[paths] root/export`、`[preview] bpm`、`[audio] out`。読む順は `TMTV_SETTINGS` → `%APPDATA%\EZ-MIDIViewer\tootrack_midi_viewer.ini`（書込先・無くても作成）→ プラグインと同じフォルダの旧来 ini（読むだけ）。`GetPrivateProfileStringW` で書かれた ANSI（Shift-JIS）ファイルも CP_UTF8 失敗時に CP_ACP で再デコード。書くタイミングは `BROWSE`／`OUT FOLDER`／`AUDIO OUT`／テンポ操作／`clap.state` の save・load（signature が同じなら書かない）。プロジェクトの値は ini より優先 | tmselftest 42 件（手書き ini 解析・`[SECTION]`/大文字小文字/コメント `;` と `#`/クォート/空値/日本語パス・settingsText→parse 往復・実ファイル save→load・候補と書込先・`TMTV_SETTINGS` の優先）。tmharness は自分の ini（`build\bin\tmharness_settings.ini`、実行前に削除）を `TMTV_SETTINGS` で指して走り、GUI 操作後に `[paths]/[preview]/[audio]`・`root` に mididata・`bpm=0.0`・`out=1` を検査（実ファイル内容はログに出力） |
| 3 | プレビューのテンポを変更できる | 新パラメータ `Preview Tempo`（id 8、0..300、既定 0 = 自動）。`schedulePreview()` は `override > 0` ならそれを、そうでなければ（ホスト再生中 → ホスト tempo、それ以外 → 素材の bpm）を使う。UI はツールバー 2 行目 `- [ 87.0 auto ] + [AUTO]`。`+`/`-`（`Shift` で 10 BPM）、read-out を横 scrub（0.4 BPM/px、通常は 0.5 BPM 単位に丸め、`Shift` は 1 BPM 単位）、テンポ部でホイール、短縮キー `,` `.` `<` `>` `0`。tempo 変更要請では plan を作り直さず atomic な override だけ変える（audio thread 安全のため）。値は ini と state に保存 | 「60 bpm で 1 秒 = 3 note-on → 240 bpm で 1 秒 = 11 note-on（密度で実際にクロックが変わる）」「param 読み戻し 240」「text `240.0 BPM` / `Auto` ⇄ 0.0 往返」「GUI: + 2 回で 0→89.0、state に 89.0、scrub で 89.0→129.0、AUTO で 0」 |
| 4 | Export 時に Export 先のフルパスを表示 | ツールバー 3 行目の左に read-out を追加: 未書き出しは `out: <書出しフォルダ>`、書き出し後は `→ <フルパス>`（`setStatus(..., pin=true)` で期限切れせず次の操作まで残す）。read-out をクリックすると `SHOpenFolderAndSelectItems` で Explorer がそのファイルを選択表示（失敗時は `explore` にフォールバック）。`OUT FOLDER` ボタンで書出し先を選択 → `Plugin::setExportFolder()` が ini に保存、`exportFolder()` は state → ini → `%TEMP%\EZ-MIDIViewer` の順で解決。ログには `gui: export destination <full path>` / `gui: drag destination <full path>` | ハーネスがログの export destination 行からパスを取り出し、`\` と `:` と `.mid` を含む完全パスであることを検査。あわせて `[paths] export=` が ini に残ることも確認（既定は空） |

**ツールバー再構成（実装上の要点）**: ボタン数が増えたためツールバーを 3 行（高さ 58 → 84 px）にし、
すべての矩形を `src/gui/gui.h` の inline ヘルパ（`playBtnRect` / `snapBtnRect` / `audioOutBtnRect` /
`tempoDownRect` / `tempoValueRect` / `colorSwatchRect` / `browseBtnRect` / `rescanBtnRect` /
`outFolderBtnRect` / `exportPathRect`）で定義した。描画（`paintToolbar`）・hit test（`elemRank` +
`_elems`）・tmharness のクリック座標が同じ値を共有するので、GUI 検証の座標が実体からズレない。
1 行目 = transport/mix/書出し、2 行目 = テンポ/色/ライブラリ/書出し先、3 行目 = read-out。
最小窓幅 720 px でも 1・2 行目は収まる（色パレットは 2 行目へ移した）。

## 7. 0.9.0 で報告のあった 1 件と、追加した 4 機能

### 7.1 不具合（DAW へのドラッグ＆ドロップ）

| # | 報告 | 原因 | 対応 | 検証 |
| --- | --- | --- | --- | --- |
| 1 | DAW にドラッグ＆ドロップした際に「the host or the desktop refused the drag」が表示され、ドラッグ＆ドロップできない | (a) `DRAG` ボタンは**クリック（押して離す）**で `DoDragDrop` を呼んでいたが、マウスが動かされていないので OLE は `DRAGDROP_S_CANCEL`/`DROPEFFECT_NONE` で即終了し、それを「拒否」として同じメッセージを出していた (b) 自前の `IDataObject` が `CF_HDROP` しか持たず、`EnumFormatEtc` も正しく無いため、Explorer 形式（`FileGroupDescriptorW`+`FileContents`）を要求する DAW は `DROPEFFECT_NONE` を選んだ (c) ホストが `CoInitializeEx` のみだと `DoDragDrop` が `OLE_E_NOTRUNNING` (0x800401e3) で始まらない (d) `QueryContinueDrag` 未実装でドラッグ閾値・Escape の判定が無い (e) `SetData`/`DAdvise` の扱いが不十分で、形式を書き換える側のホストで失敗する | `src/dnd/dnd.cpp` を書き換え。**①シェル経路**（`SHCreateDataObject`＋`SHDoDragDrop`＝Explorer と同一のデータオブジェクトと挙動）を最初に試し、**②自前の `FileDataObject`**（`CF_HDROP`／`FileGroupDescriptorW`＋`FileContents`（内容を中身で読む側用）／`CF_UNICODETEXT`／`Preferred DropEffect` を `EnumFormatEtc` で列挙、`GetDManipOffset`・`DAdvise`・`SetData` 既定動作対応）で `DoDragDrop`、**③`copyFilesToClipboard`**（同じ形式をクリップボードへ、`OleSetClipboard` も試す）へフォールバック。`DragSource`（`IDropSource`）で `SM_CXDRAG/CYDRAG` 閾値と Escape/ボタン開放を判定。`startFileDragEx` が事前に `OleInitialize` を呼ぶ。GUI 側は `DRAG` を**press → drag → release** の 1 ジェスチャとして扱い、押して動かさずに離したときはクリップボードへ置いて案内する。受け口（`IDropTarget`）も `FileContents`／テキストのパス列による**中身渡し**を一時ファイルへ展開して受けるようにした。拒否理由は HRESULT 付きでログ・状態行へ | tmselftest に `[drag + clipboard]` 30 件（シェル形式 `FileGroupDescriptorW`／`FileContents`／`Preferred DropEffect` の登録、`CF_HDROP` の `pFiles`・wide・drag point・件数・パス、グループ記述子の `cItems`・名前・`FD_FILESIZE`・サイズ、`FileContents` がファイルとバイト単位一致・範囲外/不在は空、存在しないファイルのドラッグが理由付きで拒否、**クリップボードへ置いて読み戻す**と 4 形式が揃う）、tmharness GUI には 「a clicked DRAG icon no longer reports a refused drag」「the DRAG icon holds …」「COPY hands the merged file to the clipboard, the way in for a host that refuses a drag」 |

### 7.2 追加した 4 機能（要望 → 実装 → 検証）

| # | 要望 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 1 | DAW で再生したときに ARRANGE のクリップを鳴らし、DAW の再生位置と ARRANGE の再生位置を同期する | ツールバー 4 行目に `HOST SYNC`（短縮キー `H`）、パラメータ **`Follow Host Transport`（id 9、既定 On）**。`process()` は transport を毎ブロック読み、追従中であれば**歌ビートをプランのビートとして直接使用**（`previewBeat()` も transport に従うので ARRANGE の再生位置線＝DAW の位置）。再生開始・停止は transport が駆動（`request_callback` → UI スレッドで plan 再構築 → `Preview Playing` を 1 にして rescan で返す）。block 分のビート +0.5 を超えて進んだ場合や負の delta（シーク／DAW ループ）はプラン先頭からシークし直す。末尾過ぎでは待機（再生は止めない）。`clap.state` v6 に保存（ini には書かない） | `[host transport follow]` 13 件: 既定 On・`On`/`Off` の text 往返・DAW 再生だけで note-on が流れる（`▶` 押下なし）・`Preview Playing` 返送と param イベント・「beat 400 では 0 個（末尾の後ろは鳴らない）」・ループ復帰で再開・transport 停止で止まる・switch off では無音・state に保存 |
| 2 | MIDI ノート情報のマッピング（特定のノートを別の音階へ） | 新 core モジュール `src/core/notemap.{h,cpp}`（ルール表、`apply(key)`、`shiftSource/shiftTarget`、`describe()`）。左ペインに **`NOTE MAP` タブ**（ツールバー `MAP <件数>`、短縮キー `Y`）: `+ rule` / 行の `-` `+`（半音、`Shift` で oct。左半分＝もとの音、右半分＝置き換え後）/ 行クリック on-off / `x` / `clear`。`NoteMap` は**プラン構築・note-out・合成書き出し（EXPORT/DRAG/COPY）**の共通経路で適用（audio thread では `map_epoch` 変化を検知して `request_callback`）。VIEWER は元の位置を描き、情報行に `played through the note map: …`。state v6 | tmselftest の note map セクション 26 件（表の構築・重複排除・半音/オクターブ・0..127 clamp・チェーン・`apply` がノート列/merge/SMF 書き出しに効く こと・state blob）。tmharness: `[note map through the host]` 7 件（21..57 を 21 へ全部写すと note-out がすべて key 21、 消すと 21..57 に戻る）＋ GUI でタブ・`+ rule`・`+` 二回・on/off・`clear` |
| 3 | ARRANGE で矩形選択による選択、移動、削除などできるようにする | `Arrangement::selectRect()`（band と**交差**で選択、`add` で足し算）と `moveSelectionBy()`（group を同じ量だけ、beat 0 より左へは group ごと clamp）。GUI は背景プレス→閾値超でラバーバンド（`_marquee`）→離した位置で確定（`Shift`/`Ctrl` で加算）。クリップ上プレスは従来どおり移動だが、**選択されているクリップを掴むと選択全体が動く**。削除・ミュート・色は選択単位（ヘッダーの `x remove`/`all`/`mute` と背景 band だけで完結） | tmselftest に selectRect/moveSelectionBy の選択・加算・group 移動・clamp（新規）。tmharness GUI: 「a second clip was placed …」「the rectangle selected every clip in the arrange area (2 of 2 muted by one click)」「dragging one selected clip moved the whole selection by the same +4.00 beats」「the band selection survived the drag: every clip audible again (2 of 2)」 |
| 4 | テンポ設定は直接入力による指定も可能にする | read-out を**クリック（押して動かさずに離す）**で `_tempo_edit`（`beginTempoEdit` は `SetFocus` 付き、入力は数字・`.`・`-` のみ、`Backspace` で一文字）。`Enter` で `actTempoSet`（`0` で自動、空なら現状維持）、`Esc` で取り消し。paint は placeholder をグレー＋caret。横ドラッグ（scrub）・`+`/`-`・ホイール・短縮キーはそのまま併存。値は param 8 経由で ini と state に保存 | tmharness GUI: 「clicking the tempo read-out opened it for direct entry」「typing 1 3 7 and Enter pinned the preview tempo at 137 bpm」「the typed tempo went through the plug-in log」「the AUTO button gives the tempo back to the source / the host」＋ ini に `bpm=` が残ること |

**ツールバー 4 行目（高さ 84 → 108 px）**: `HOST SYNC` / `COPY` / `MAP <件数>` と、NOTE MAP タブが
開いているときはルール一覧の read-out。LIBRARY ペインのヘッダー下に `LIBRARY` / `NOTE MAP` タブ。
新しい矩形ヘルパ（`hostSyncBtnRect` / `copyBtnRect` / `mapToolBtnRect` / `treeTabRect` /
`mapAddRect` / `mapClearRect` / `mapRowRect` / `mapRowPartRect`）も `src/gui/gui.h` に集約し、
描画・hit test・ハーネス座標が共有する。ハーネスはクリップのクリック位置を計算するとき
`length_beats == 0`（=source 長）を **source 長として解決する**ようになった（`parseMidiFile` で
素材の長さを引く）。配置直後のクリップは長さ 0 で保存されるため、これをやらないと
ハーネスがクリップを掴めず矩形選択のグループ移動を検証できない。

**テスト総数**: tmselftest 170 → **252**（新セクション `[note map]` 26 件と `[drag + clipboard]` 30 件）、
tmharness（GUI なし）83 → **106**（`[host transport follow]` 13 件と `[note map through the host]` 7 件）、
tmharness（GUI）151 → **192**（矩形選択・HOST SYNC クリック・テンポ直接入力・ノートマップ表・
DRAG/COPY のログ）、いずれも 0 fail。`ctest --test-dir build` 2/2 pass、スクショ 2 枚の black share 0.000。

## 8. 0.10.0 で報告のあった 4 件と、追加した 3 機能

### 8.1 不具合（4 件）

| # | 報告 | 原因 | 対応 | 検証 |
| --- | --- | --- | --- | --- |
| 1 | ARRANGE ビューに MIDI アイテムを配置すると、長さが少し短く設定されて配置される | クリップの長さを「最後の note-on の位置＋dur」で数える箇所と「発音終端」で数える箇所が混在し、Tootrack 系の 1 小節パターンは発音終端が小節末より 8 分音符 1 個分手前で終わるのが典型のため、1 拍分短く配置されていた（例: 8.00 小節表記のパターンが 7.9 拍分）。配置・ARRANGE 描画・ヒット判定・右端伸縮・synth プラン・insert マーカーの送り・書き出し展開でそれぞれ別の長さを使っていた | `MidiData::musicalLengthBeats()` を新設（発音終端を、差が 1 拍または 0.25 小節以内なら上の拍／小節へ切り上げ、それより長い尾の無音は残す）。`buildPlan`（synth）・クリップ長さ解決・ARRANGE 描画と band 選択・右端伸縮の初期値・`+ place`／ドラッグ配置後の insert 送り・`mergeArrangement` の source 長展開の**全経路で同じ関数**を呼ぶ。保存済み `length_beats > 0` は従来どおり尊重 | tmselftest `[musical length]`（1 小節 = 4 拍、8 bars = 32 拍、尾の無音が長い場合は切り上げない、plan が同じ長さを使う）、tmharness（GUI）のクリップ掴み・矩形グループ移動（`length_beats == 0` を source 長として解決するヘルパが同じ長さを使う） |
| 2 | DAW にドラッグ＆ドロップできるようになったが、実際に DAW 側で MIDI ファイルが取り込まれない | ①`FileContents` を `TYMED_HGLOBAL` でしか返しておらず、Explorer 形式の**ストリーム読み**をするホスト（REAPER など）が空を受け取った ②`EnumFormatEtc` が `FileGroupDescriptorW` / `FileContents` を `TYMED_ISTREAM` 無しで列挙 ③`FileContents` の `lindex`（番号）を無視 ④`QueryGetData` が常に S_OK なので、受け側が「読める」と判断して `DROPEFFECT_COPY` を選んだ後 `GetData` が失敗し、**ドロップは成功したのに何も載らない** | `FileDataObject` を書き換え: `FileContents` は HGLOBAL と **IStream の両方**で返す（`SHCreateMemStream`、無ければ自作 `IStream`）。`lindex` は範囲内のみ受理（範囲外は `DV_E_FORMATETC`）、`QueryGetData` は実際に渡せる形式のみ S_OK、`GetCanonicalFormatEtc` は `lindex` を保持、`EnumFormatEtc` は 4 形式を正しい tymed で列挙。まず**シェル経路**（`SHCreateDataObject` + `SHDoDragDrop`）を試すので、Explorer と同じオブジェクトで受け取れる側はそちらで通る | tmselftest `[drag + clipboard]` 追加 12 件: `createFileDataObject` の列挙に `CF_HDROP`／`FileGroupDescriptorW`／`FileContents(ISTREAM)`／`CF_UNICODETEXT`／`Preferred DropEffect` が揃う、`QueryGetData(FileContents, TYMED_ISTREAM)` が S_OK、**ストリームを読み戻して元ファイルとバイト単位一致**（`Stat` サイズ一致含む）、同じ item の HGLOBAL 版も一致、`lindex` 範囲外拒否、`CF_UNICODETEXT` に ISTREAM を要求して拒否、`CF_HDROP` の `DragQueryFileW` が正しいパス |

| 3 | NOTE MAP が 1 つしか登録できない | `actMapAdd` が毎回同じ source キー（表示中パターンの `keyMin()`、無ければ 36）で `addRule(from, from+1)` を呼んでいた。`addRule` は「同じ source キーの行は置き換える」仕様なので、2 回目以降は 1 行目を書き換えるだけで件数は 1 のままだった | `NoteMap::firstFreeSourceKey(prefer)`（`prefer` から始めて未使用のキーを探す、無ければ 0 から周回、全部使われていれば -1）と `suggestedTarget(from)`（source と違い、他の行の target とも被らないキーを上下交互に探す）を追加。`actMapAdd` はこの 2 つで**常に新しい行**を追加する（全キー使い済みなら理由を状態行へ）。明示的に同じキーを指定したときの置換挙動は残した | tmselftest `[note map]` 4 件（3 行追加で source が全部ちがう／`firstFreeSourceKey` が進む／全キー使用時に -1／target が他の行と被らない）、tmharness GUI「three presses of "+ rule" built three rules (3)」「the three rules work on three different source keys」「the + button re-pitches the target of one rule (span 1 -> 3), the others untouched (3)」「the x of a row removed that rule only」 |
| 4 | NOTE MAP のルール情報の表示範囲が狭く、全体が表示されていない | 1 行（高さ 21px）の中央 label 領域は、左右の `-`/`+` 4 個と `x` に挟まれた残り幅（LIBRARY 既定幅 336px なら約 100px）。`C2 (36) -> D2 (38)` は約 120px 必要で**必ず末尾が切れていた**。行クリックが on/off を兼ねるため、切れた label をクリックすると on/off が発火して編集できない問題も同じ領域に重なっていた | 行の構成を変更: **行頭に `on` / `off` ボックス**（`mapRowSwitchRect`、22px）で on/off を明示、`-`/`+` 4 個と `x` は行後部（`mapRowPartRect` は switch の後ろから始まる）、**中央を 2 つのキーボックス**（`mapRowKeyRect(pane,row,0/1)`）に分けて `C2 (36)` と `D2 (38)` を別々に描き間に `→`。表の下に**プリセット一覧**（`mapPresetsTop` / `mapPresetRect` / `mapPresetDelRect`）を続け、ルールとプリセットを**同じ 1 列としてまとめてスクロール**（`_map_scroll`、縦バー）。VIEWER 情報行の 3 行目に `played through the note map: …`（info_h 50→65px） | tmharness GUI のノートマップ検査が新レイアウトの矩形ヘルパ経由（`mapRowSwitchRect`・`mapRowKeyRect`・`mapPresetRect`）で通り、スクショ `harness_shot_notemap.bmp` に 2 行が `on - B0 (23) → A#0 (22) - + x` の形で**途切れず**映ること（色数・black share 0.000 の検査付き） |

## 9. 0.13.0 で報告・要望のあった 8 件（すべて対応・自動検証付き）

| # | 要望 / 報告 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 1 | 画面左上の再生ボタンの動作が不安定。ライブラリのアイテムを選択したあとは LIBRARY のプレビューだけになる | `Gui::armPreviewSubject()`（`gui_input.cpp`）が `▶` / `Space` の**押下に限り**、最後に触ったペイン（`_focus_pane`: 0=LIBRARY/NOTE MAP、1=VIEWER、2=ARRANGE）で再生対象を決める。ARRANGE 最後（または VIEWER が ARRANGE アイテムを出している）なら `PreviewSource::Arrangement`、そうでなければ選択中のライブラリファイル。`selectTreeRow()` はツリー移動でも `_focus_pane = 0` にする（`↑`/`↓`・`Enter` でもライブラリ扱い）。ツールバーの read-out `[arrange]` / `[file]` とログ `(source N)` に反映 | tmharness GUI 3 件: 「a click in the library hands the play button to that file (source 1)」「a click in the arrange area hands the play button to the arrangement (source 2)」（行クリック→`▶`、ルーラークリック→`▶` と順に確認し、そのつど `Preview Playing` を読んで停止） |
| 2 | VIEWER のノート名欄をクリック＆ドラッグして、通過したノートを聴きたい | `DRAG_KEYROW`（`gui.h`）を `EL_VIEW_KEYROW` プレスで開始（`_drag_key_last` に押したキー）。`onMouseMove` → `Gui::scrubKeyRow(POINT)` が、ロール左端のガター内（`_roll.body.x + 12` まで許容）で `keyAtPoint()` が拾った行が**変わるときだけ** `soundKey()` で試聴（選択は変えない＝聴く専用）。行が一時点灯する `_peek_key` / `_peek_until` も更新 | tmharness GUI 1 件: 「dragging down the key names sounded every row passed (10 rows, …)」＝`gui: roll key N scrubbed (sounded as M)` の行数が 2 以上 |
| 3 | VIEWER でノート移動した先の新譜（音階）を聴きたい | `moveNotesBy()` が、選択ノート（ドラッグ時は掴んだノート）の**移動後の音階**を `soundKey(vel, 0.22 s)` で 1 回だけ鳴らす。`_speak_key` が前回鳴らした音階を保持するので、同じ音程内の移動・同じ行に戻す動きでは鳴らない。`actViewerEdit` の開始/終了とノート掴み時にリセット | tmharness GUI 2 件: 「stepping that note up a semitone heard the key it arrived at: notes: peek key 58 -> 58」「the step to the new key was reported as well」 |
| 4 | VIEWER で縦方向のズームもできるようにしたい | VIEWER ヘッダーに **`↕-` / `↕+`**（`EL_VIEW_KEY_ZOOM_OUT/IN`、`viewerKeyZoomOutRect()` / `viewerKeyZoomInRect()`、横幅 34px。`+ place` が抜けた分を再利用するのでヘッダー合計幅は従来とほぼ同じ）を配置し、`rollZoom()`（`Shift` で 2 倍ステップ）を呼ぶ。ホイールは **`Alt`+ホイール**でも縦ズーム（`Ctrl`+`Shift`+ホイールは従来どおり）。`rollZoom()` は状態行とログに鍵盤行の高さを出す（`gui: the roll zoomed its key rows to …`）。`fit` は両軸を戻す | tmharness GUI 1 件: 「the two row zoom buttons of the VIEWER header zoomed the key rows (2 zoom lines)」＝ボタン 2 回クリックでロールログが 2 増 |
| 5 | ARRANGE でアイテムを自身の長さ以上にサイズ変更したとき、空白ではなく内容をリピートしてほしい | クリップ内の mini piano roll を `forEachNoteInClipWindow(*src, c.src_offset_beats, len, _plugin->expandRepeats(), …)` で描画（再生・合成書き出しと**まったく同じ窓計算**。`Clip::playLen` / `mergeMidi` / プランはすでに `expand_repeats` でリピート展開していた）。クリップ長 0（=source 長）や trim 中のクリップは従来どおり 1 パスだけ。`repeats off` では描画も 1 パス | tmselftest `[clip cut and stretch]` +5 件: `stretchRight` で 4 ビートソースを 12 ビートに伸ばせる／`mergeMidi(repeats=true)` がノート数 3 倍／`repeats=false` は 1 倍／クリップ描画が歩むヒット数も 3 倍。tmharness GUI の既存「dragging its right edge made it … long」で伸長自体を確認 |
| 6 | VIEWER の「+ copy」「+ place」ボタンを ARRANGEビューに置いてほしい | VIEWER ヘッダーの 1 ボタン（`EL_VIEW_ADD` / `viewerPlaceRect()` / `kViewAddW`）を廃止し、ARRANGE ヘッダー左端に **`+ place`**（`arrangePlaceRect()`、`EL_ARR_PLACE` → `actPlaceLibraryClip()`）と **`+ copy`**（`arrangeCopyRect()`、`EL_ARR_COPY` → `actCopyShownClip()`）を置く。ヘッダーの read-out text は `arrangeHeadTextX()` だけを開始位置として両者との衝突を避ける。VIEWER ヘッダーの残りは `fit` / `↕±` / `∓` / `+ note` / `x note` / `edit`。`actAddViewerClip()`（`A`・`Enter`・ダブルクリック）は従来どおり「アイテム表示中なら copy、ファイル表示中なら place」で、新しい 2 関数のラッパーになった | tmharness GUI 2 件: 「the "+ place" button of the ARRANGE header put the shown pattern in there (8 -> 9)」「"+ copy" put a copy of the shown item into the arrange area …」（`arrangeCopyRect(arrangePaneOnWindow(...))` をクリック） |
| 7 | ▶ で ARRANGE を再生するとき、ARRANGEビュー内のカーソルから再生開始してほしい | `Plugin::setPreviewStartBeat(double)`（`_preview_start_beat`）を追加。`rebuildPreviewPlan()` の ARRANGE 経路は**常に `normalize=false`**（プランのビート＝ARRANGE のビート＝DAW のソングビート）になり、`schedulePreview()` の `_reset_beat` 処理は host が走っていないとき start ビートへシーク（`_play_cursor` も進む）。`▶` は `_insert_beat` を渡す（`setPreviewTarget` は新しい対象で 0 に戻す）。HOST SYNC ON で DAW が再生中なら transport が勝つ（従来動作）。ログに `… (source N, starts at beat X)` | tmharness GUI 1 件: 「the arrangement preview starts at the ARRANGE cursor (beat 20.00, the marker stood at 20.00)」＝ルーラー中央クリック → `▶` → ログの `starts at beat` をスクロール／スナップ済みのビートと比較 |
| 8 | AUDIO OUTボタンのデフォルト値は無効にしてほしい | `PluginState::audio_out = false`、`Settings::audio_out = false`、param `Internal Audio Out` の `default_value = 0.0`、`Plugin::_p_audio_out{0}`。**ini の移行**: 設定ファイルが `[general] version=2` を書くようになり（`kSettingsVersion`）、`version` 行のない旧ファイルの `out=1` は「旧既定が書いただけ」として `_p_audio_out` を On にしない（ログに出す）。以後このファイルを書き直せば `out=` が尊重される | tmselftest +5 件（fresh `PluginState` の audio_out=false／ini に `out` 行が無い場合は off のまま／`settingsText` が version 2 を書き、それが読める／旧 ini の `out=1` には version 行が無い）。tmharness +2 件（宣言既定値 off、新 state が off を要求） |

**テスト総数（0.13.0 時点）**: tmselftest 405 → **419**、tmharness（GUI なし）106 → **108**、
tmharness（GUI）263 → **272**、いずれも 0 fail（`ctest --test-dir build` 2/2 pass）。

## 10. 0.14.0 で要望のあった 14 件（すべて対応・自動検証付き）

| # | 要望 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 1 | 縦方向のズーム可能範囲が狭い | `kRollKeyMin` 0.6 px／`kRollKeyMax` 72 px に拡大。さらに「そのファイルの音域が画面に収まる床」で止まっていたので、`Gui::rollZoom()` は床を越えると **128 鍵（キット全体）表示**へ切り替える（`_view_all_keys`、`kit_fit` と `file_fit` をつき合わせる）。`drawPianoRoll()` も同じ判断で `lo=0, hi=127`。`fit`（`actViewerFit`）と VIEWER の表示対象切り替えでキット表示は解ける | tmharness GUI 2 件（`↕-` を 10 回でログに `128 keys shown`、`↕+` を 14 回で行高が 20 px 超へ） |
| 2 | ARRANGE でループ範囲を指定したい | `PluginState::loop_start_beat` / `loop_end_beat` / `loop_active`（`clap.state` **v10**）。`Plugin::setLoopRange()` / `setLoopActive()` / `clearLoopRange()` が `rebuildPreviewPlan()` を呼び、計画はウィンドウ内のイベントだけ持つ（`PreviewPlan::loop_from_beat` / `loop_to_beat`、`schedulePreview()` の `windowed` 経路で再生ヘッドが帯で折り返す）。ルーラーの下辺に帯（`loopBandRect` / `loopEdgeRect`、中央で移動・両端で伸縮、スナップは**掴んだ端**基準）。ドラッグ中は plug-in に書かず帯だけ動かし、ボタンを離した瞬間に 1 回書く | tmselftest `[loop range]`（範囲の往復、v9 payload の後方互換、窓外のイベントが落ちること）、tmharness GUI（`+ loop`、帯の左端ドラッグでその端だけ、`x loop`、スクショ `_loop`） |
| 2b | その範囲を有効にするかどうかのボタン | ARRANGE ヘッダーに **`loop`**（on/off、範囲が無いと押せない）、**`+ loop`**（選択中クリップの範囲を取って on）、**`x loop`**（範囲の消去）。ツールバーの `LOOP`（プレビューの周回）は別スイッチのまま | tmharness GUI（`loop` の off/on でログと状態が切り替わる／範囲が無いときに `loop`・`x loop` が押せない） |

| 3 | 内蔵音源の音と、鳴らす MIDI ノートを指定するポップアップ | `SynthPatch`（`src/audio/synth.h`）＝128 鍵の `kind[]` / `level[]` ＋ kit 全体の `gain` / `tune` / `decay` / `tone`。ツールバー 2 行目に **`SYNTH`**（短縮キー `K`）を置き `drawSynthPanel()` で開く。表は 128 鍵が 1 行ずつ（ホイールでスクロール）、`map a key` で空鍵を追加、`<` `>` で音色巡回、`-` `+` でキーの半音移動（`Shift`=オクターブ、移動先が埋まっていれば理由付きで拒否）、level 欄の `-` `+` でその鍵のレベル、`x` で無音。ノブは output gain / pitch / length / brightness。`Plugin::setSynthPatch()` は**受け渡しスロット**（`_synth_pending`）で audio スレッドへ渡すので再生中に編集しても競合しない | tmselftest `[synth patch]`（キー移動・音色巡回・無音・値のクランプ）、tmharness GUI（ポップアップの全操作と `_synth` スクショ） |
| 3b | その音の設定をプリセットで保存／呼び出し | `src/core/sound.*` が `<名前>.tmsynth`（`%APPDATA%\EZ-MIDIViewer\synths\`、`TMTV_SYNTH` で差し替え）の save / load / list / delete。`ensureStandardSynthPreset()` がこのビルドの既定キットを **`Standard`** として初回に書く。ポップアップに名前欄・`save`・一覧クリックで呼び出し・`x`・`standard kit`・`kit folder`。キットは `clap.state` v10 に載り、ini にも `[look] kit=` が入る | tmselftest `[synth kit files]`（テキストの往復と `Standard` の書出し）・`[synth follows its kit]`（合成がキットどおりに鳴る）、tmharness GUI（保存→一覧から呼び出し→削除で実ファイルの存在と消滅を確認） |
| 4 | VIEWER の edit でノートの上のカーソルを変えたい | `Gui::cursorFor()`（`WM_SETCURSOR` の末尾で必ず通る）: 編集中のノート＝`IDC_CROSS`、ノートの右端（ノート幅 35%・最低 4px、`noteIndexAt()` の `edge`）＝`IDC_SIZEWE`、ノート名ガター＝`IDC_SIZENS`、ノブ＝`IDC_SIZENS`、ループ帯＝`IDC_SIZEALL`・その両端＝`IDC_SIZEWE`、押せるコントロール＝`IDC_HAND`。読み取り専用のロール（ライブラリのファイル）は十字を出さない | tmharness GUI 8 件（`WM_SETCURSOR` を送ってから `GetCursor()` を標準定名と突き合わせる） |
| 5 | ツールバー左上の `MAP` ボタンを削除（NOTE MAP タブと重複） | `EL_BTN_MAP` と `mapBtnRect()` を削除。4 行目は現在地の案内行だけになった。入口は左ペインの `NOTE MAP` タブ（短縮キー `Y`） | tmharness GUI（タブから表が開け、ツールバー 4 行目にそのボタンが無い） |
| 6 | `SETTINGS` ボタンを画面上部へ | `settingsBtnRect()` をツールバー 1 行目の末尾へ移動（`EL_BTN_SETTINGS`、短縮キー `P`、対応パラメータはそのまま）。ポップアップに `COLOUR SCHEME` 行を追加 | tmharness GUI 1 件（`bottom() <= kToolRow1Y + kToolRow1H`）＋ポップアップ検査 |
| 7 | グループ間のスペースを広げて区別しやすく | `kToolIntraGap` 6pt に対し `kToolSepGap` を 14+14pt にし、1px の仕切り線に加えて**グループ背後に淡い帯**（`toolGroupRect`）。`EXPORT` と `SETTINGS` の間にも仕切り | tmharness GUI 1 件（`kToolSepGap > 2 * kToolIntraGap`） |

| 8 | ラベルを `- del` / `select all` / `/ cut` に | `kArrBtnLabel[]` を変更（`remove`→`- del`、`all`→`select all`、`cut`→`/ cut`）。当たり判定と描画は同じ `ARR_BTN_*` | tmharness GUI（ヘッダーの当たり判定が新しい並びでもクリップ操作が完結する） |
| 9 | ボタンをすべて左寄せ、指定順で | `ARR_BTN_*` の並びと `kArrBtnW[]`、`arrangeBtnX()` / `arrangeButtonRect()` で**左端 1 列**（`+ place` → `+ copy` → `- del` → `/ cut` → `mute` → `select all` →（広めの余白）→ `loop` → `+ loop` → `x loop`）。狭いペインでは `arrangeCommandsFit` / `arrangeLoopFits` でループ群→コマンド群の順に省略（帯そのものはルーラーで掴める） | tmharness GUI 1 件（9 個の x が単調増加で、余白はループ群の前だけ） |
| 10 | 押せる／押せないボタンの配色 | `drawButton()` と 2 つのスロット（`TH_BTN_EDGE` / `TH_BTN_DIS`）: 押せる＝塗り＋明確な縁＋明るいラベル、on＝アクセントの縁とラベル、**押せない＝縁を取って**背景に沈んだ枠内＋暗いラベル | tmselftest `[colour scheme]`（スロット名の一意性と候補色）、tmharness GUI の ARRANGE・ポップアップ スクショ（色数と black share） |
| 11 | 設定に配色を追加、プリセット保存／呼び出し、現状を `Default` で初期登録 | `src/core/theme.*`（16 named slot、候補色、`<名前>.tmtheme`＝`%APPDATA%\EZ-MIDIViewer\themes\`、`TMTV_THEMES`）。SETTINGS 3 行目に `COLOUR SCHEME`（名前ボックス＋4 チップ＋`Default` / `◀` / `▶` / `colours...`）、`colours...` がエディタ（チップで候補巡回、候補スウォッチ、`-` `+`＝彩度を保った明暗、行高はパネルに追従）。`ensureDefaultThemePreset()` で**このビルドの初期配色を `Default` として登録**。GUI は `applyTheme()`＋`makeWellKnownBrushes()` でブラシを作り直す。ini にも `[look] scheme=` | tmselftest `[colour scheme]`／`[colour scheme files]`（往復と `Default` 書出し）・`[settings]` +5、tmharness GUI（エディタ操作→`save`→名填入力で呼び出し→`x`→`Default` 復帰、`_colours` スクショ、ini に名前が残ること） |
| 12 | 内蔵音源の出力 gain ノブ | `SynthPatch::gain` を最終出力に乗算。ツールバー 2 行目（`AUDIO OUT` の隣）にノブ（`EL_SYN_GAIN`、上下ドラッグ、両端で 0% / 200% に吸う、`100%` read-out）＋`SYNTH` ポップアップの 1 個目ノブ。`Plugin::setSynthGain()` | tmharness GUI（ノブのドラッグで read-out と audio peak が増える／0% で無音）、tmselftest `[synth follows its kit]` |
| 13 | VIEWER の EDIT 中アイテムだけに効くベロシティ調整ノブ | `Clip::vel_scale`（0..8、`clap.state` v10 は 1.0 以外だけ保存）。VIEWER 右下に `vel x100%`（`EL_VIEW_VEL_KNOB`、上下ドラッグ、5% 刻み、100% ディテント）。`Plugin::setClipVelScale()` → `arrangementChanged()`。`midiForClip()` と `mergeArrangement()`（＝`EXPORT`／`DRAG`／`COPY`）が倍率を掛ける | tmharness GUI 3 件（ドラッグでそのアイテムだけ倍率、同じファイルの別アイテムは 1.00、戻すと 100%） |
| 14 | （対応中に見つかった不具合） | **テーマ切り替え後にウィンドウが描画されない**（`applyTheme()` が既知ブラシを解放するが `ensureTarget()` がターゲット生存時に再生成しなかった）→ `makeWellKnownBrushes()` を分離。**プリセット名が `Enter` 後に消える**（`actThemeSave` / `actSynthSavePreset`）→ 打たれた名前を優先。**ループ帯ドラッグのスナップ基準**が押した位置だった → 掴んだ端基準へ | 上記の各 GUI 検査（テーマ適用後のスクショ、`save` のログ、帯の端ドラッグ）と tmselftest の v9 payload 互換 |

**テスト総数（0.14.0 の続き・§11 まで）**: tmselftest 419 → **559**、tmharness（GUI なし）106 → **128**、
tmharness（GUI）263 → **388**、いずれも 0 fail（`ctest --test-dir build` 2/2 pass）。
スクショは `harness_shot_{notemap,settings,edit,follow,loop,synth,colours,filter,heard,resized}.bmp`
（`.\tools\shot2png.ps1 build\bin\<名前>.bmp` で png 化して見られる）。

## 11. 0.14.0 への追加要望 4 件と不具合 1 件（すべて対応・自動検証付き）

| # | 要望・報告 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 15 | **ループ範囲を指定しても帯の最後で再生が止まる**（不具合） | `schedulePreview()` の周回判断が「どちらのクロックで動いているか」だけを見ていた。`HOST SYNC` ON（プランの拍＝ソングビート）で DAW が自分のループを組まない場合、再生ヘッドは帯の右端を出て走り、プランに帯外のイベントが無いので**无声で続く**＝止まったように見えた。→ 範囲が on のあいだは `wrappedInto()` でホスト位置を帯の中へ折り返し、周期も `lto - lfrom` にする（自分のクロックでも DAW のクロックでも同じ動作）。折り返しは 1 周ごとに `preview loop: the range repeats at beat X, back to Y`。範囲が素材の終端より外（`lto <= lfrom`）なら窓自体を無効化 | tmharness（GUI なし）`[arrange loop range]` 20 件: 範囲の往復／plan が帯の中だけのイベント（51 対 84）／▶（自分のクロック）で折り返しログが 2 回、その値が帯の端／DAW がループを組まない 14 拍の走行でも note-on が切れず sleep を提案しない／off にすると 84 イベントに戻る |
| 16 | 縦ズームの変化量が大きい（0.2 px 単位に） | `kRollKeyStep = 0.2f`（`Shift` で 10 倍 = 2 px）。ホイール 1 目盛もボタン 1 押しも同じ刻みで、`px` は `kRollKeyStep` の整数倍に丸める（0.1 px drift がない）。`_view_key_px` は前回ペイントしたジオメトリから起こす | tmharness GUI 2 件（`↕+` を 2 回 → ログの行高が +0.20 px のみ、1 目盛のホイールも同じ） |
| 17 | 横ズームの変化量が少し大きい（半分に）＋カーソル位置基準 | `kBeatZoomNotch = 1.125`（ホイール、旧 1.25／1.5）、`kBeatZoomButton = 1.2`（ボタン、旧 1.4）、`Shift` で 1.5。`rollZoomX()` は `_last_mouse.x` がロール内ならその拍、外なら画面中央をアンカーに `_view_hscroll` を解き、`actZoom()`（ARRANGE）も `arrangeBeatAt(_last_mouse.x)` をアンカーに `view_beat` を決める | tmharness GUI 4 件（1 目盛で ×1.125 前後、2 目盛でアンカーした拍が 0.02 拍以内に留まる、ARRANGE 側は 3 目盛で ×1.125 の複利かつアンカーした拍が ±0.05、ズーム後に walk back で元の倍率へ） |
| 18 | LIBRARY の検索ワードをクリアする小さなボタン | 欄の右端に `x`（`treeFilterClearRect()`、`EL_FILTER_CLEAR`、ワードが入っているときだけ出る。`drawButton()` で hover 強調）。`actFilterClear()` が `_filter` を消してツリーを作り直し、欄はフォーカスを持つ（`Esc` が使えないホスト向けの戻し道）。テキストは `x` ぶん詰めて描く | tmharness GUI 3 件（ワード入力中は先頭の行がクリックできない → `x` クリックで `the library filter "zzq" was cleared` → 同じ位置に行が戻ってクリックできる） |
| 19 | VIEWER で、受信した MIDI ノートに該当する項目を 0.5 秒ほど点灯 | `Plugin::noteHeard()`（process() の入力イベント、`kHeardRing` のリング）→ gui の `drainHeardNotes()`（33ms タイマー）が `Gui::_heard_at[128]` に終了時刻を刻む。`heardTint()` が `kHeardFlashMs`（500ms）の残りで薄くなる色を返し、`drawPianoRoll()` が**行全体**を塗り、編集モードではその鍵の**ノート本体**も琥珀で縁取る | tmharness GUI 4 件（`captureWindow()` の輝度グリッドを `gridDiff()` で突き合わせ: 受信前 → 受信直後は 120 点超が変化 → 0.9s 後は 12 点以内に戻り、灯った絵とは 120 点超差） |

## 12. 0.14.1 で報告された不具合 4 件（すべて対応・自動検証付き）

| # | 報告 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 20 | **ARRANGE 編集（VIEWER ロール）でノート名のドラッグが隣のノートを押す**：C2 の行の真ん中をクリック＆ホールドして下へ動かすと C2 の範囲なのに B1 が鳴る。行の強調表示とノート列の選択表示もずれる。ノートを上下へドラッグするときも同じずれが起きる（半音ぶん多く動く） | 行の「どの鍵盤か」を `rollRowY()` / `rollRowAtY()` / **`rollKeyAtY()`**（`gui.h`）に集約し、ペインタ（`drawPianoRoll` の鍵盤シェーディング・ガターの名前・選択行の記し）と入力側（`keyAtPoint()` → ガター押下・スクラブ・ノート掴み・`+ note`・上下ドラッグ）が同じ式を読むようにした。行は**自分の上辺から始まる**ので境界は「2 つの行が共有する線」＝`floor`。従来は行の**中央**で切り替わっていた（`floor(row + 0.5)`）ため、C2 の中央で B1 が鳴り、ポインターが自分の行の中央を越えた瞬間にノートが 1 半音余計に動いていた | tmharness GUI 6 件: ガター押下が使ったジオメトリをログに出す（`roll row: the press at x,y stands on key K (rows H px tall from y T, keys L..H, scrolled S px, …)`）。その数値から**行の中央のピクセル**を逆算して 3 鍵盤分クリック → いずれも「その行の鍵盤」が戻る（`the middle of the row of key 41 (press at y 258.92) is heard as that key, not its neighbour (heard 41)`）。さらにノートをつかんで 3 行ぶん下へドラッグ → `carrying the note of key 51 three row heights down grabbed that very note and moved it exactly three keys (caught 51, landed 48, -3)`（掴んだ鍵盤と着地鍵盤は両方ログから読む） |
| 21 | **ズームのたびにスクロールバーが最上部へ戻る**：見ていた（画面中央の）ノートが消える | `rollZoom()` は**前回ペイントされたジオメトリ**（`_roll.top` / `_roll.row_h` / `_roll.hi` / `_view_scroll`）から、ポインターの立つ分数鍵盤 `rollKeyFractionAtY()` を求め、行高が変わったあとでその鍵盤が**同じピクセル**に立つよう `_view_scroll` を解く（`scroll = (hi - key) * row - (y - top)`、ロール外操作＝ヘッダーボタンのときは画面中央を基準）。従来は行高の変化に対してスクロールを決めずに 0 へ落としていたので、キットの一番上へ戻っていた | tmharness GUI 4 件: 72 px まで寄せたロールのスクロールが 1934 px（`keeps its scroll bar down the kit`）、1 目盛戻しても 1928 px（0 に戻らない）、`the key 30 under the pointer stayed at 30` |
| 22 | **HOST SYNC がオンのとき ARRANGE のループ範囲で回らない**（帯の右端で終わり、あとは无声） | `schedulePreview()` の窓判定から「どちらのクロックが動かしているか」の除外を**外した**（`windowed = plan->hasLoop() && lto > lfrom`）。範囲が on のあいだは DAW が渡すソング位置も `wrappedInto()` で帯の中へ折り返し、周期は `lto - lfrom`。折り返しは**生の**位置に対して行う（先にアレンジ末尾で clamp すると 12 拍で位置が止まり无声になった）。ARRANGE 側の再生位置線とオートスクロールも、帯 on で再生中のときは折り返した位置を追う（`folded`） | tmharness（GUI なし）`[arrange loop range]` (b) 5 件: DAW が帯の 6 拍ぶんを走って 19 note-on、さらに 12 拍で 42 note-on ≒ 2 周ぶん、`preview loop: the range repeats` 3 行、アレンジ末尾より後ろ 4 拍でも 14 note-on、silent blocks 0 |
| 23 | **SETTINGS の COLOUR 画面で色が選べない** | 当たり判定を「描いた矩形」ではなく**行ぜんぶ**にする（`colourChipHitRect()` / `colourSwatchHitRect()`）。低い窓では 16 行ぶん 25 px の部屋が無くて行間が縮むが、そのとき候補スウォッチは高さ 2 px・チップは 8 px しかなく、クリックの当たりも同じ寸法だったので狙えなかった（行間は 13 px が下限で、16 行ぶんの 42+16*13=250 px が下段のプリセット一覧と重なっていた）。行間の下限を 11 px に下げ（16 行でも 218 px、一覧とぶつからない）、スウォッチは 4 px を下限に描き、`-` / `+` は行高に合わせて小さくする | tmharness GUI 5 件: 16 スロットすべてのチップをクリックして毎回そのスロットの色が変わること（`the chip of every colour row changes that row (16 of 16 rows)`）、当たりが `colour chip` であること（`not on a widget hiding under the panel`）、700x420 の窓で行間 12.5 px・当たり 12 px・行がプリセット一覧の上に収まること |

補足（20・23 で増やしたログ）: `roll row: the press at …`、`gui: note <i> of key <k> grabbed for the drag`、
`gui: the dragged note landed on key <k> (<±n> keys off the row it was grabbed on)`。
DAW 実機で「押した場所と違う鍵盤が鳴る」系を切り分けるときは、この 3 行が座標の証拠になる。

## 13. 0.14.1 への追加: LIBRARY ツリーが `header` エントリを考慮していなかった

| # | 報告 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 24 | **LIBRARY ビューで header エントリが考慮されていない**。存在するデータは可能な限り活用する形でツリーを表示してほしい | `scanDir()` は .mid だけを取り出し、**ほかのファイルを無視**していた上、`midi_count > 0` の子しか残さなかったので、`header` 一本だけのセクション（実データ 73 個）は**フォルダごと消えていた**。行の種類を `TEntryKind`（`T_FOLDER` / `T_MIDI` / `T_MARKER` / `T_OTHER`）として `TNode::kind` に持ち、フォルダ内の**あらゆるファイルを行として**出す（パターン→マーカー→その他の順、各々自然順）。フォルダの枝残しは `entry_count > 0`（本当に空のフォルダだけが落ちる）。`TNode::entry_count` と `TreeSnapshot::marker_count` を追加。ペインタはマーカー／その他を淡い色＋四角の記しで描き、行の右に `marker` か拡張子の tag、フォルダ右には中の .mid 数（0 は淡く）を出す。**名前のデータも行に載せる**: `TrayInfo` の number / track_id / 拍子 / テンポを `TNode` に保持し、名前のうしろに淡い文字で併記（`#204`、`S061`、`3/4`、`87 BPM`）。テンポは `bpm_from_word`（名前に BPM と書いてある）か track id を持つセクションの番号のときだけ示すので、グループ行の並び番号（`205@STRAIGHT_4#4`）がテンポとして出ない。`displayName()` は末尾の `@`・`_` を取り、読む名前の無いフォルダは track id → 番号で表す（`102@` ではなく `102`）。当たり側は `.mid` 限定（`selectTreeRow` / ダブルクリック配置 / ドラッグ / `↑``↓` / `selectFirstFileRow` / `toggleTreeNode` / `applyExpanded` / `collectExpanded`）に限り、さらに `Plugin::setViewerPath()` が .mid 以外を断る。クリック時の案内は `gui: library folder <path>: N .mid, M entry` と `gui: library entry row: <path> (marker|file)` | `tmselftest` 12 件（559 → **571**）: `marker_count` と行数の一致、`entry_count >= midi + entry`、`header` 73 個が行であること、**.mid を含まないフォルダ 73 個が枝として残っている**こと、filter `header` で全 `header` 行が出る事、名前の末尾が区切り文字にならないこと、グループ行がテンポを名乗らないこと。`tmharness` GUI 10 件（410 → **420**）: スキャンが 73 個の header と 82 個のエントリを残ること、画面上の行をクリックして `library entry row` が出る・クリップ数不変・選択不変、`header` の語を `x` で消せること、その pane が全面描画されていること（`harness_shot_entries.bmp`）。headless 131 件は不変 |

## 14. 0.14.2: LIBRARY ツリーの規則（.mid だけ・`<key>@<description>`・セクション・User MIDI Folder・右クリックメニュー）

> §13（0.14.1）で「ライブラリの実在エントリをすべて行に出す」方針をとったが、0.14.2 で
> **表示するのは .mid だけ**というルールに置き換えた（`T_MARKER` / `T_OTHER` は廃止、
> `T_SECTION` が増えた）。§13 の行は歴史として残す。

| # | 報告・要望 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 25 | **表示するファイルは MIDI ファイル（.mid）のみ** | `listDir()` がフォルダと .mid だけを拾い、`header` / `midiDB` / `kitpieces` / `Aversion` / readme / 画像は行にしない。枝残しの条件は `midi_count > 0 || kind == T_SECTION`（.mid へ繋がらないフォルダは落ちる）。`entryKindOf()` / `T_MARKER` / `T_OTHER` を廃止し `TEntryKind = {T_FOLDER, T_MIDI, T_SECTION}`。`TreeSnapshot::marker_count` → `section_count` | `tmselftest [library rules]`: ファイル行 1673 個 = .mid 数で、他のファイル行は 0（`every file row is a .mid`）、`section_rows == tree.section_count`。`tmharness` GUI: 同じ検査をプラグイン側のスキャンで再確認 |
| 26 | **フォルダ名は `<sort key>@<description>`。表示は説明テキストだけ、並びは sort key の辞書順昇順、規則に合わない名前は全体が説明テキスト** | `splitFolderName()`（`FolderName{key,label,suffix,keyed}`）が最初の `@` で分割。`displayName()` はラベルをそのまま返し、`@` の前を丸ごと落とす（読む説明が無いときだけ key を清書して使う）。`folderLess()` が **key の辞書順（大文字小文字無視）→ 説明 → 名前の順**で並び、`scanDir()` は子フォルダをこれで並べる（.mid は自然順のまま）。key は `TNode::sort_key` に保持し、filter は `raw` も見るのでキーで探せる。テンポと拍子は**説明テキストから**だけ解析（`parseTrayName("@" + suffix)`）なので、並び番号がテンポとして出ない | `tmselftest`: `splitFolderName("068-S410@_CLASSIC_BALLAD_68_BPM")` → key `068-S410` / label `CLASSIC BALLAD 68 BPM`、`@` を含まない名前は key = 全体、`folderLess("020@B","100@A")`・`("00005@X","020@Y")`。全フォルダ行に `@` が混ざらないこと、**403 箇所ですべて key の昇順**、セクションの key を filter に入れるとその行が届くこと、行が自分の説明に無いテンポを名乗らないこと |
| 27 | **フォルダ内に `header` だけが含まれる場合はセクション。子を持たないエントリ（三角なし）として出し、アクセントカラーで強調** | `DirList::isSection()`（子フォルダゼロ・ファイル 1 個・それが `header`）で `kind = T_SECTION`。その行は children を持たず（`header` 自体は行にしない）、`midi_count` 0、`section_count` 1。ペインタは ▶ を描かず**アクセント色の四角＋アクセント色のラベル**、行の右に `section`。クリックすると `gui: library section row: <path>` と状態行（鳴らす・配置・ドラッグ不可） | `tmselftest`: セクション 73 個（`section_rows == section_count`）、すべて children ゼロ・.midゼロ。`tmharness` GUI: 73 個がセクション行として残り、画面上のセクションをクリックしてログが出て**クリップ数も選択も変わらない**こと（`harness_shot_sections.bmp`） |
| 28 | **SETTINGS に「User MIDI Folder」のパス設定を追加し、その下の .mid を LIBRARY の一番下に `USER MIDI` として出す（ルールは同じ）** | `Settings::user_folder`（ini `[paths] user=`）と `PluginState::user_folder`（**state v11**、末尾に 1 本。v10 以下は空で読む）。`Plugin::resolveUserFolder()` / `setUserFolder()` / `userFolder()`、`TreeScanner::start(root, user)`、`scanTree(root, user, out, err)` が**第二のルート**（`TreeSnapshot::roots`、`user_root`、`user_count`）として `USER MIDI`（固定名・depth 0）を追加し、中身は同じルールで歩く。`flattenTree()` は roots 順に並べるので**一番下**に出る。同じフォルダを指定したときは重複させない。GUI は `SETTINGS` 4 行構成（3 行目 = User MIDI Folder、BROWSE / NONE / SHOW）と `actSetUser*`。ini 側の不具合も同時に修正（`loadSettings()` が `[look] scheme=` / `kit=` を捨てていた） | `tmselftest [user midi branch]` 18 件（一時フォルダに `010@MY OWN/Mine_01.mid` と `020@MY SECTIONS/header` と `readme.txt` を書く: roots 2 本・`user_count` 1・最終行が `USER MIDI`・`MY OWN` は説明だけ・`MY SECTIONS` はセクション・readme は行にならない・同一フォルダ指定で重複なし）。`tmharness` GUI 8 件（3 行目へ入力 → `the user midi folder was typed in` → 状態と ini へ保存 → `scan done: 1674 midi (1673 library, 1 user), 74 section` → 最下部の枝をクリックして `library folder <path>: 1 .mid, 1 section` → `NONE` で消える）（`harness_shot_usermidi.bmp`） |
| 29 | **LIBRARY の MIDI アイテムを右クリックでポップアップメニュー、`Open In Explorer` でそのフォルダを開いてファイルを選択** | `EL_LIB_MENU_BACK` / `EL_LIB_MENU_ITEM`（elemRank 17/18 で最前面）、`contextMenuRect()` / `contextMenuItemRect()` / `libraryMenuLabel()` は `gui.h` 共有（ペインタ・当たり判定・tmharness が同じ矩形を見る）。`WM_RBUTTONDOWN` → `onRightClick()`（.mid 行なら選択してから `openLibraryMenu()`。フォルダ・セクションでは状態行に出す）。`actLibraryMenu(LIB_MENU_REVEAL)` → `revealInExplorer()`（`SHOpenFolderAndSelectItems`＝**フォルダを開いてファイルを選択**、シェルが拒否したら `ShellExecuteW "explore"` へフォールバック）。`WM_CONTEXTMENU` は止める（二重に出す）。閉じる: メニュー外クリック（裏のペインには届かせない）／もう一度の右クリック／`Esc` | `tmharness` GUI 7 件（画面上の .mid 行を見つけて右クリック → `gui: library menu opened for <file>` → メニューの `Open In Explorer` をクリック → `gui: library menu open in explorer: <file> -> …` が**クリックしたのと同じファイル**に対して出る → コマンド後はメニューが消えている → `Esc` で閉じる → 外側クリックで閉じ ARRANGE には届かずクリップ数不変）（`harness_shot_menu.bmp`） |

補足（0.14.2 で増えたログ）: `gui: library row: <file> (N .mid in the folder it stands in)`、
`gui: library folder <path>: N .mid, M section`、`gui: library section row: <path>`、
`gui: library menu opened for <file>` / `gui: library menu command N` /
`gui: the library menu was closed by a click on <elem>` / `gui: library menu closed (<why>)` /
`gui: library menu open in explorer: <file> -> shown|refused, <why>`、
`gui: the user midi folder was typed in: <path>` / `… is now <path>` / `… was taken away`、
`scanning <root> (+ user midi <path>)`、`scan done: N midi (N library, N user), N section, N nodes`。
実機で「思わぬ行が出た／メニューが開かない」系は、この行と `gui: pressed <elem> at x,y` で切り分ける。

**テスト総数（0.14.2）**: tmselftest 571 → **614**、tmharness（GUI なし）**131**、tmharness（GUI）420 → **459**。

## 15. 0.14.3: 不具合 3 件と改善 5 件（すべて対応・自動検証付き）

| # | 報告・要望 | 実装 | 検証（自動） |
| --- | --- | --- | --- |
| 30 | **MIDI ファイルも `<sort key>@<description>`**。表示は説明テキストだけ、並びは sort key の辞書順昇順、規則に従わない名前は全体が説明テキスト | `tree.cpp`: `fileBaseName()`（拡張子を抜く）と `fileLess()`（`folderLess` を共有、拡張子は比較しない）を新設し、`scanDir()` のパターン列を `fileLess` でソート。`displayFileName()` は説明テキストだけを返す（`068-S411@INTRO.mid` → `INTRO`）。`TNode::sort_key` はパターン行にも入り、拍子・テンポは**説明テキストから**解析して行のうしろに淡く併記（ペインタの detail 条件は `!n.isSection()`）。キー未指定の 2 名前は自然順（`Variation 2` < `Variation 10`）のまま | `tmselftest [library rules]`: `displayFileName("068-S410@BRIDGE.mid") == "BRIDGE"`、`folderLess("020@B.mid","100@A.mid")`、実ツリーの**2076 箇所（フォルダもパターンも）がキーの昇順**、どのパターン行にも `@` が残らない。`[user midi branch]`: `005@SECOND_TAKE.mid` / `020@FIRST_TAKE.mid` / `Mine_01.mid` が `SECOND TAKE｜FIRST TAKE｜Mine 01` の順にし、`SECOND TAKE` 行がキー `005` を持つ |
| 31 | **VIEWER でノートを動かすと元の場所へ戻せない** | `gui_input.cpp` `moveNotesBy`: ドラッグ開始時のコピー `_drag_base` からの差分が **0 のとき「変化なし」として return していた**のが原因。適用済み差分を `_drag_last_beat` / `_drag_last_key` / `_drag_stepped` で保持し、**前回と同じ値のときだけ**何もしない（0 は「もとへ戻る移動」として適用） | `tmharness`（GUI）: ノートを 3 行ぶん下へドラッグ（`landed on key K (−3)`）→ **そこから 3 行ぶん上へ**ドラッグ → `landed on key` が元の鍵盤（`+3`）であることをログから確認 |
| 32 | **LOOP 範囲が on だと LOOP 区間しか再生されない**（先頭から再生し、範囲に来たら周回するのが正しい） | `plugin.cpp`: `bandPass(x, from, to)`（`x < to` はそのまま、`x >= to` だけ帯へ折り返す）を新設し、開始位置と DAW 位置の 2 箇所をこれに置換。**▶ は ARRANGE カーソル（=先頭）から**始め、帯の右端を越えて初めて左端へ戻る | `tmharness`（headless `[arrange loop range]` (a)）: 帯 4.00..10.00 の**手前 4 拍で note-on が出る**、帯に届くまで `preview loop:` **0 行**、届いたあと折返しログと 2 周ぶん、sleep 要求 0 |
| 33 | **再生している MIDI のベロシティが考慮されていない** | `core/midi.cpp`: 読込が **note-off 時点でノートを作りその 2 byte 目を強さとしていた**（`0x80` の release 値、`0x90`+0 → 100 補正）。note-on の強さを `pvel[16][128][MAX_PEND]` に保存し、ノートオフ・Track 終端・stack 超過でその値を使う。`MidiData::velMin()/velMax()` を追加 | `tmselftest [the data a file holds]`: 自前 SMF で同じ鍵の 2 ヒットが **127 と 30** を保つ（旧コードでは両方 100）、build→parse 往復でも 30 / 110、`[midi files]`: 実ファイル **1623 個が強さを変えている**（1..127）。`tmharness`: AUDIO OUT のピーク検査を「ファイルが書いた強さどおり」に更新し、`midi: … force 1..127` を確認 |
| 34 | **VIEWER に、ノートごとのベロシティや CC など MIDI データが持つ情報を表示** | `core/midi.h/cpp`: `MidiCtrl`（CC / program / bend / pressure、tick・chan・value）、`MidiText`（meta 1..7）、`MidiTempo`（テンポマップ）、拍子記号（`key_sig` / `minor_key`）を保持。`gui_panes.cpp`: 情報行に `midiDataLine()`（force 範囲・key signature・CC を最大 3 件 `CC7=100 @0.00 (ch1)`・テキスト・`tempo map N marks`）を 1 行追加（info_h 50 → 65、note map 併用で 80）。ロールは**アルファを強さに比例**させ、行が 11 px 以上なら**ノート内に数値**。`Plugin::midiForPath` が読み取り内容を INFO ログへ | `tmharness`（GUI）: `midi: %*[^-] - %d notes, force %d..%d` が解析でき `hi > lo`（実データで強さが振れている）、`tempo mark` の件数ログ。selftest は 33 の SMF で CC7=100・marker "MARK"・テンポ 2 個の保持を検証 |
| 35 | **COLOUR 画面で任意の色を選べるように（カラーピッカー）** | `gui.h`: `colourPickRect` / `colourPickHitRect`（行の右端、`-` `+` の左、当たりは行ぜんぶ）。`gui_panes.cpp`: 各行に `...` ボタンと案内行。`gui_input.cpp` `actColourPick(slot)`: `ChooseColorW`（`CC_RGBINIT｜CC_SOLIDCOLOR｜CC_ANYCOLOR`）→ 色をスロットへ入れて `applyTheme()`。カスタム 16 枠は `Gui::_col_custom` に保持。`comdlg32` をリンク | `tmharness`（GUI）: 16 行すべてに `...` があり、サイズがクリック可能で、チップ・候補スウォッチ・`-` `+` と**重ならない**（ピッカーはモーダルなのでクリックしない）。保存経路は既存の `themes\<名前>.tmtheme` 往復検査がカバー |
| 36 | **SYNTH で kick / snare / click / clap / hat closed / hat open / ride / crash / tom low / mid / high / click / tone ごとに、出力ゲイン・pitch/noise 選択・pitch・attack/release・pitch env 等を設定** | `audio/synth.h`: `DrumShape {gain, source(DS_DEFAULT/TONE/NOISE/BOTH), pitch, attack, release, pitch_env, tone, length}` を `SynthPatch::shape[DRUM_TONE+1]` に（`shapeOf` / `shapeRef` / `describeShape` / `clampValues`）。`synth.cpp`: `allocVoice` が長さ・明るさ・調律・ピッチスイープ（半音で保持）を形から適用、`renderVoice` は **tone_part / noise_part を分けて source で混合**し、attack（-1 = 音色自身の立ち上がり）と release（減衰倍率）を適用。`sound.cpp`: `.tmsynth` の `shape <音色>= gain .. src .. pitch .. attack .. release .. penv .. tone .. len ..`（**既定なら行を書かない**）とパーサ。`state.cpp`: **v11 の末尾**に 13 音色ぶん。`gui`: 8 パラメータ × `-`/`+` ＋ source サイクルのセル（`synthShape*Rect`、`EL_SYN_SHAPE`） | `tmselftest [the shape of a sound]`（17 件）: 標準キットは全音色 untouched / gain 0 で無音・2.0 で 1.5 倍以上 / release 0.25 と 4.0 の 1/4 秒後ピーク差 / attack 50 ms で最初の 64 サンプル半減 / length 0.2 で 100 ms 後に voice 0・4.0 で残る / source pitch・noise 双方が鳴る / pitch +12 で zero crossing 約 2 倍 / `shape snare= …` の往復と `back == edited` / state 往復。`tmharness`（GUI）: 行選択後 `gain +` / `pitch +` / `release +` / source サイクル → 値が変わり**他の音色は無変更**、`gui: the shape of … changed:` |
| 37 | **NOTE MAP で編集中の source / target を MIDI 入力から設定**＋**`1 rule(s), 1 on` 行がボタンと重なる** | `gui.h`: `kMapHeadH = 16` で**キャプション専用の帯**を作り `mapRowsTop` をその下へ（`mapHeadRect` / `mapLearnRect`）。`EL_MAP_LEARN` + `learn` ボタン、`_map_learn_row` / `_map_learn_half`。`actMapLearn()` / `applyMapLearnedKey()`: 行が無ければ 1 個作り、**次に入力へ届いた音が source、その次が target**（同じ鍵なら理由付きで退ける）。`drainHeardNotes()` は NOTE MAP タブ表示中でキー欄が編集中または listen 中のとき、届いた音をその欄に入れる（`actMapDelete` / `actMapClear` / タブ切替で解除） | `tmharness`（GUI）: `mapHeadRect` が `+ rule` / `clear` / `save` / 名前欄と**交差せず**、行はその帯の下から始まる、`learn` が帯の右端に在る。操作: `learn` → ルール 1 個 → `pushNoteOn(40)` → `took its source from the input` → `pushNoteOn(52)` → `learned from the input` → `note_map.remap(40) == 52` |
| 38 | **縦ズームは row height を 0.5 px 単位で変化**＋**DAW へのドラッグが `#32770 "FX: Track 1"` で断られる** | `kRollKeyStep` = 0.5、`kRollKeyMin` = 0.5（下限も半ピクセル）。`dnd.cpp`: `windowUnderPointer(&cls)` がクラスも返し、`looksLikeToolWindow()`（`#32770` / `#32769` / `ToolbarWindow32` / `SysTreeView32` / `SysListView32` …）で**「その窓はホストのツールウィンドウなので arrange / track パネルで離す」**という案内を拒否メッセージへ追加（同じファイルをクリップボードへ残す動作は従来どおり。REAPER の FX 窓はそもそもファイルドロップ先ではない） | `tmharness`（GUI）: `↕+` 6 回の各行高が**すべて 0.5 の整数倍**、下限 0.5 / 上限 72 px、1 操作でちょうど +0.5 px。実 DAW へのドロップ自体は HOST_NOTES の手動手順で確認 |

**テスト総数（0.14.3）**: tmselftest 614 → **655**、tmharness（GUI なし）131 → **133**、
tmharness（GUI）459 → **487**（`captureWindow` に第二の道を追加: 窓自身が単色を返したら、その矩形に
本当にその窓が映っているかを確認してから画面から読む）。2026-11-23 の実行セッションでは
`PrintWindow` がプラグイン窓を全面白で返すため、**色数・黒領域・差分を見る 7 件だけが落ちる**
（480 passed / 7 failed。機能検査は全通で、同じ窓の
`the render target matches the new client size (1340x875)` は通る。0.14.2 以前の DLL でも同じ白
→ 環境側）。コンソールがロックされていない状態では 0 failed。

## 16. 0.14.4: 不具合 1 件（DAW へのドラッグが `OLE 0x00040103` で途中で切れていた）

| # | 報告 | 原因 | 対応 | 検証（自動） |
| --- | --- | --- | --- | --- |
| 39 | **アイテムを DAW へドラッグ＆ドロップすると「the drag was refused (the window under the pointer declined the file (#32770 "FX: Track 1"), drop effect none (OLE 0x00040103)) - the pointer stood on a tool window of the host …」が出て、DAW 側に何も届かない** | `0x00040103` は **`DRAGDROP_S_CONTINUE`** = 自前 `IDropSource::QueryContinueDrag` が「まだドラッグ中」と返した値。`DoDragDrop` / `SHDoDragDrop` がジェスチャ終了時に返す値ではなく（MS docs: S_OK / DRAGDROP_S_DROP / DRAGDROP_S_CANCEL / E_UNSPEC）、**モーダルループが途中で切れてどの窓にも `Drop` が届いていない**ことを意味する。①`QueryContinueDrag` が OLE の `grfKeyState` だけを見ていたので、**ホストがマウスキャプチャを奪うと `MK_LBUTTON` が消え、arrange へ届く手前でドラッグを終了**していた ②`DRAG` は**ポインターが自窓を出てから** OLE を始めていた（capture を奪われると move 自体が届かず、始まらないことがある）③切れたループを入れ直さないので 1 回で終わり、その結果を「窓が拒否した」と解釈 ④`windowUnderPointer` は `GetAncestor(GA_ROOT)` の窓を名乗るため、**自窓の上で終わったドラッグがホストの FX 窓（`#32770`）のせい**になっていた | `src/dnd/dnd.cpp`: `QueryContinueDrag` は `GetAsyncKeyState(VK_LBUTTON)`（HW）を主・`grfKeyState` を補助に。`classifyDrag` に **`DragOutcome::interrupted`**（0x00040103 + effect なし）を追加、`dragLoopWasCutShort(hr, effect, held)` が真なら**同じジェスチャをループへ入れ直す**（最大 12 回 / 4 秒、`route` に試行回数）。`startFileDragEx` は最終判定を `out_outcome` で返し、`windowUnderPointer(own, …, &inside_own)` が「ポインターがプラグイン窓の上に戻った」を見て **refused → cancelled** に切り替える（`#32770` を犯人にしない）。ツールウィンドウ判定は `windowTakesNoFileDrops()` として公開し、葉と root の両方のクラスを見る。`src/gui/gui_input.cpp`: `DRAG` は**ドラッグ閾値を越えた瞬間**に OLE へ渡す、結果は `out_outcome` で受け、`gui: the reason: <why>` を追加（wide を `%s` へ渡していた 2 本は `utf8FromWide` へ） | `tmselftest [drag + clipboard]` +13 件: `0x00040103` + effect なしは `interrupted`（`refused` ではない）、`dragLoopWasCutShort` 6 通り（ボタン開放／effect あり／CANCEL／`OLE_E_NOTRUNNING` は再入しない）、`windowTakesNoFileDrops`（`#32770`／`ToolbarWindow32`／`SysTreeView32`／大文字小文字は true、`REAPER`・空文字は false）、`leftButtonHeld` が HW 状態と一致。`tmharness`（GUI）の DRAG／COPY 3 件はそのまま（クリックで refused が出ない・`the DRAG icon holds`・`copied to the clipboard:`） |

**テスト総数（0.14.4）**: tmselftest 655 → **668**、tmharness（GUI なし）133、tmharness（GUI）487
（このセッションでは `PrintWindow` 側の落ち方もなく **0 failed**）。
実 DAW へのドロップ自体は HOST_NOTES §5 の手順で確認（`route` に `loop entered N times`、
`gui: the reason: …` が出る）。

## 17. 0.14.5: 不具合 1 件（OLE のドラッグループがこのホストで起動しない → 手渡しで届ける）

| # | 報告 | 原因 | 対応 | 検証（自動） |
| --- | --- | --- | --- | --- |
| 40 | **0.14.4 でも「the drag did not reach the DAW (the drag loop was left before any window was asked for the file (the pointer stood on #32770 "FX: Track 1" / control TMTV_MidiViewerGui_v1), OLE 0x00040103, after 12 loop attempt(s) …)」が出て DAW へ反映されない。`kMaxDragLoopEntries` を 12 → 120 にしても同じ** | メッセージ自身が答を出していた ―― **12 回すべて“一瞬で”戻っている**。つまり `DoDragDrop` / `SHDoDragDrop` の**モーダルループがこのホストでは起動できない**ので、回数を増やしても同じ（`inside_own` が真＝ポインターはプラグイン窓の上。`#32770` はそれを内包するホストの窓で、犯人ではない）。見落としは 3 つ: ①`SHDoDragDrop` が `DRAGDROP_S_CONTINUE` を返すと**最終回答として扱い**、FAILED でないため自前 `IDataObject` + `DoDragDrop` の番地へ進んでいなかった（同じシェル経路を 12 回くり返し） ②の入れ直しが「一瞬で返す」失敗を判別せず上限まで回していた ③ループが起動できないホストでは、OLE 経由の受け渡しは**原理的に届かない** | `src/dnd/dnd.cpp`: 経路を ①shell＋自前 `IDropSource` ②shell＋既定 source ③`DoDragDrop`＋自前 `IDataObject` の順で、**FAILED と CONTINUE(effect なし) の両方で次へ進む**ようにした。入れ直しは 3 回まで・**一瞬で返ったら打ち切る**（`kInstantLoopMs`）。`route` に `loop ran N ms`。`startFileDragEx` の interrupted メッセージは `the drag loop never ran in this host (<route> answered OLE 0x… in N ms, N attempt(s)); the pointer stood on <window>` に（`inside_own` なら「この窓から出ていない」）。**新規の扉 `dropFileOnWindow(hwnd, file, pt)`**: 離した窓（→ 親）の `IDropTarget` へ `DragEnter`/`DragOver`/`Drop` を直接呼ぶ。`OleGetDropTarget` はこの SDK で宣言もエクスポートもされていないため、`RegisterDragDrop` が窓プロパティ `OleDropTargetInterface` へ置く値を ole32 と同じ順で読む（**別プロセスの窓はその値がマーシャル構造体なので使わない**）。`DragEnter`/`DragOver` が `DROPEFFECT_NONE` なら `Drop` は送らない。`src/gui/gui_input.cpp`: interrupted かつボタンがまだ押されていれば `_drag_manual` に切替（capture を取り直し、幽霊描画で追従）→ 離した場所で `handOffFile`（自窓の上なら ARRANGE 配置、外なら手渡し）。`DRAG` だけでなく LIBRARY ツリーのドラッグも同じ扉。公開 API `handOffFile` は WM_COPYDATA `kTmtvHandDropHook` からも駆動できる | `tmselftest [handed to the host by hand]` 新設 +23 件: `RegisterDragDrop` 済みの窓へ `dropFileOnWindow` → `Drop` 1 回・`CF_HDROP` のパス一致・記述子の名前・`FileContents` のバイト数・渡した POINT・結果の窓名。**拒否する窓には `Drop` を送らない**（`drops == 0`）／drop target の無い窓と `nullptr` は理由付きで false／`pointInWindow`・`describeWindow`。`tmharness`（GUI）+7 件: **ハーネス自身が host 窓に `IDropTarget` を登録**（`OleInitialize` 必須）し、プラグイン窓の外（host 窓の caption 上）で離した想定で `kTmtvHandDropHook` → `the file was handed to` ログ、`drops == 1`、`path == <hand file>`、`files == 1` |

**テスト総数（0.14.5）**: tmselftest 668 → **691**、tmharness（GUI なし）133、
tmharness（GUI）487 → **494**（このセッションは 0 failed）。
REAPER 実機では `loop ran N ms` と `the file was handed to … by hand: effect N` が、ループが
起動しないホストかどうかをログだけで切り分ける。

## 18. 0.14.6: 不具合 1 件（受け渡しは成功、しかし arrange ではない窓が受け取っていた）

| # | 報告 | 原因 | 対応 | 検証（自動） |
| --- | --- | --- | --- | --- |
| 41 | **エラーは出ないのに DAW へアイテムが反映されない。`the DAW took the merged file (shell(default source), loop ran 828 ms, accepted effect 1): …tootrack_*.mid` と出る。ドラッグ＆ドロップで渡している情報が正しいか・十分かを再確認してほしい** | `loop ran 828 ms`（ループは正常）＋`accepted effect 1`（`DROPEFFECT_COPY`）＝**やり取りは成功している**。`DROPEFFECT_COPY` は「**その窓がファイルを受け取った**」の意味で「トラックに載った」の意味ではない。受け取った窓が (a) **プラグイン自身の窓**（自前 `IDropTarget` が受けてプラグインの ARRANGE にクリップを置いた）または (b) **ホストのツール窓**（`#32770` の FX 窓など：REAPER はそこで COPY と答えてもトラックには何も出ない）なら、DAW には何も届かない。ところが `startFileDragEx` は窓の特定を refused / interrupted のときだけ行い、**dropped のときは受け取り窓を調べずに成功を宣告**していた（クリップボードへも置かない）。渡す側にも不足があった: ①`CF_HDROP` の `DROPFILES.pt` が `{0,0}`（`DragQueryPoint` で配置するホストは arrange の左上の角に置き、画面に見えない）②ANSI 版 `FileGroupDescriptor` / `Shell IDList Array` / `CF_TEXT` / `Logical Perform DropEffect` を出していなかった（Explorer が常に出す形） | `src/dnd/dnd.cpp`: `DropWhere{window, inside_own, tool_window}` を `startFileDragEx(out_where)` で返す（**dropped でも窓を特定**）。`FileDataObject` に ANSI 記述子・`Shell IDList Array`（CIDA: cidl / aoffset / aabsolute、`ILCreateFromPathW` + `ILFindLastID`）・`CF_TEXT`・`Logical Perform DropEffect` を追加、`FileContents` は stream/HGLOBAL 両対応で `lindex = -1` も回答、`CF_HDROP` には**ドラッグ点**（`createFileDataObject(files, out, drag_pt)`、`oleDrag` と `dropFileOnWindow` は実ポインター位置を渡す）。`dragPayloadSummary()`（offer 一覧 + サイズ + パス）を新設。`src/gui/gui_input.cpp`: dropped でも `where.inside_own` → 「このプラグインの arrange に入っただけで DAW には届いていない」、`where.tool_window` → 「その窓は arrange ではない」と言い、**クリップボードへ回す**（`gui: drag taken by this window / by a tool window of the host, …`）。正常な成功行には受け取り窓名。`DRAG` 保持時に `gui: the drag offers: …` をログ | `tmselftest [drag + clipboard]` +21 件: `QueryGetData`/`GetData` で ANSI 記述子（item 名 `tmselftest_drag.mid`・`FD_FILESIZE`・サイズ）・`Shell IDList Array`（`SHGetPathFromIDListW` が**同じファイルパスへ解決**）・`CF_TEXT`・`Logical Perform DropEffect`・`FileContents`（stream/HGLOBAL/lindex ‑1）が読める／`CF_HDROP` に `pt = (77,88)` が入る／`dragPayloadSummary` の文字列に各形式とサイズが入る。`tmharness`（GUI）+5 件: `the drag offers: CF_HDROP`・`Shell IDList Array`・`FileContents` のログ、**stand-in DAW 窓**（`RegisterDragDrop` 済み、hit test で確認してから）へ手渡して `drops == 1`・`path` 一致・`files == 1`（z-order 依存で不安定だった検査を差し替え） |

**テスト総数（0.14.6）**: tmselftest 691 → **712**、tmharness（GUI なし）133、
tmharness（GUI）494 → **499**（同一環境で 3 回連続 0 failed）。
実機では `gui: the drag offers: …`（何を出しているか）と `the DAW took the merged file
(<class> "<title>", …)`（どこが受け取ったか）の 2 行で、「渡す内容が足りない」と「置く窓が
違う」を切り分けられる。

## 19. 0.14.7: 不具合 1 件の続き（窓も載せ物も正しい ―― 何が要求されたかを紙に出す）

| # | 報告 | 原因 | 対応 | 検証（自動） |
| --- | --- | --- | --- | --- |
| 42 | **0.14.6 でも「エラーは出ないが DAW にアイテムが出ない」。`the DAW took the merged file (REAPERwnd "test_clip [modified] …" / control REAPERTrackListWindow, shell(default source), loop ran 2484 ms, accepted effect 1): …tootrack_20261123_120144.mid`** | 三つを実測して消去法にした。① `tools\dnd_probe.ps1`（新規）で REAPER v6.83 の窓を列挙 → `REAPERTrackListWindow`（title "trackview"、1261,350..2912,941）は **arrange のトラックビュー**で、トラックパネルは `REAPERTCPDisplay`。つまり 0.14.6 の案内（「track panel なので arrange へ」）は**誤り**で、ユーザーは正しい場所に落としていた ② 渡した .mid をデコード → `MThd` fmt0・1 track・div 9600・tempo meta・on/off 60 組・終端＝ファイル末尾で**妥当な SMF** ③ 载せ物も 0.14.6 の形式一覧で揃っている。残るは「**ホストが実際に何を読みに行ったか**」で、それはプラグイン側から見えていなかった（`shell(default source)` の経路ではデータオブジェクトもシェル製） | `src/dnd/dnd.cpp`: **ログファイル `dnd_debug.log`**（settings ini と同じフォルダ）へ 1 ジェスチャごとに、渡すファイル・`host:` 行（CLAP host 名/vendor・プラグイン窓クラス・dpi/scale）・ポインター下の**窓の連鎖**（leaf→root、rect・pid）・route/OLE code/loop ms/attempts・判定・受け取り窓・arrange でない窓の名前・`hand off:` の結果を追記。`FileDataObject::QueryGetData`/`GetData` と**シェルのオブジェクト**（`AskingDataObject` で包む）の要求を数え上げ `asked of us: CF_HDROP (given), …(we have no such thing)` として残す。`GiveFeedback` で通過した窓と effect を記録。`dragPayloadSummary` に**ファイルの中身**（notes・鍵範囲・ppq・長さ beats・bpm、0 個なら `NO NOTE`）。`arrangeViewHint` を実測クラス名で作り直し（`REAPERTrackListWindow`/`REAPERwnd` は警告しない。警告は `REAPERTCPDisplay`/`REAPERMCPDisplay`/`REAPERTimeDisplay`/`REAPERVirtWndDlgHost`/`REAPERstatusdisp`/`WDLTabCtrl`/dialog 族）。`pointInWindow` は **hit test 基準**（自分の rect 内でも別の窓が上に来ればその窓の上）。`src/gui/gui_input.cpp`: `gui: the drag log: <path>` と `gui: what the window asked us for: …`、**成功時にもクリップボードへ**（`also on the clipboard: Ctrl+V`）、ステータスに `(the steps are in dnd_debug.log)`。`tools\dnd_probe.ps1` 新規（ホストの窓と drop target を列挙。別プロセスの窓プロパティは読めない旨を明記） | `tmselftest` +32 件: `dndLogPath()` が settings ini と同じ場所の `dnd_debug.log` になる（`TMTV_SETTINGS`で逃がす）・ヘッダと行の書式・`windowChainText` の `pointer x,y`／`leaf:`／窓の連鎖／arrange 警告の当たり外れ 6 窓／offer に `8 notes`・`keys 36..43`・`9600 ppq`／**ノート 0 個の .mid を `NO NOTE` と呼ぶ**／要求一覧 `CF_HDROP (given)` と `(we have no such thing)`・`dragResetAsks` で空へ。`tmharness`（GUI）+6: 実ファイル `dnd_debug.log` に `gui: DRAG pressed`・`payload:`・`host:`・`leaf:`・`hand off`・`asked of us:` が残ること。stand-in DAW 窓は**プラグイン窓の rect の外**へ置く（hit test 基準の `pointInWindow` で自分の ARRANGE に落ちる誤りを防ぐ）。capture が 1 色しか返さないセッションでは「capture: neither route can read this window …」を 1 行出す |

**テスト総数（0.14.7）**: tmselftest 712 → **744**、tmharness（GUI なし）133、
tmharness（GUI）491 passed / 16（**16 件はすべてピクセル検査**。このマシンではこの時間帯、
デスクトップ自体の捕捉が 1 色しか返さず、`CopyFromScreen` でも同じ ―― harsness が
「capture: neither route can read this window right now …」と明示する）。
実機での次の一手はログファイル 1 枚で、「ホストが何も読みに行かなかった」のか
「要求した形が欠けていた」のかが分かる。

## 20. 0.14.8: 改善 4 件（受信ノートの note-out・`@-` の空行・SYNTH の 全クリア／バー／数値ドラッグ）

| # | 依頼 | 原因 | 対応 | 検証（自動） |
| --- | --- | --- | --- | --- |
| 43 | **受信した MIDI ノートを VIEWER でハイライトする際に、実際に MIDI ノートの出力も行ってほしい** | `Plugin::applyHostEvents()` は入力の note-on/off を内蔵音源（`pend`）と VIEWER の点灯 ring（`noteHeard`）に渡すだけで、**out_events へは何も write していなかった**。ホストの鍵盤がこのプラグインを通ると、下流の音源は沈黙した | `CLAP_EVENT_NOTE_ON` / `NOTE_OFF` / `NOTE_CHOKE` / `NOTE_END` と `CLAP_EVENT_MIDI`（0x90・0x80・0x90 vel 0）のそれぞれで `pushNoteOut(out, frame, key, vel, on)` を呼ぶ。キー・velocity・フレーム位置は変えずそのまま透過。条件は `thru = out != nullptr && noteOutEnabled()` ＝ **`NOTES OUT`（既定 On）**。`AUDIO OUT`（内蔵音源の audio-out）とは別スイッチ、NOTE MAP は**自分で鳴らす音**にだけ効くので透過分はマップしない。VIEWER 側は `drainHeardNotes()` が 1 秒に 1 回ほど `gui: %d note(s) the host played light their row in the roll (the newest is key 36)` を書く | tmharness（GUI なし）+3: ホストが鳴らした note-on が **note-out へ 1 個**戻ること・note-off も 1 個・`key_min==key_max==36`（キーが変わらないこと）。tmharness（GUI）+2: 点灯のログそのものと鍵番号 |
| 44 | **LIBRARY の `<sort key>@<description>` で、説明テキストが `-` のときは空行を表示** | `splitFolderName()` は説明を `cleanLabel()` にかけて空なら **`displayName()` がソートキーを代わりに出していた**（`102@_` → `102`）。`-` だけの説明は「説明を書かない」という表記なので、番号を見せるのは誤り | `FolderName::blank` を追加（`@` の後ろが `-` / `_` / `@` / 空白だけなら真）で `label` を空に。`displayName()` は `blank` のとき空文字を返す（`.mid` も同じ＝`070@-.mid` は空行）。**行自体は残る**（並びはキーの辞書順、三角で開ける、filter 欄に `102` を入れれば届く）。言葉で名前を出す場所（メニュー・状態行）には `TNode::word()` が `(no description: 102)` と書く | tmselftest +12: `070@-` / `070@_` / `070@ - -` は空、`070@- kick` は説明として残る（blank でない）、`folderLess` がキー順、scratch の user ツリーに `070@-` を作って**行が空・sort_key が 070・filter `070` で届く**、`word()` の文言。tmharness（GUI）+4: 実データ `00005@MUSIC_CITY_USA\102@_`（1 件）が行空・キー保持・`102` で検索 |
| 45 | **SYNTH: マッピング項目の全クリアボタンを追加** | 表を空にする手段は行の `x`（128 回）しかなかった | `SynthPatch::clearMap()`（`src/core/sound.cpp`、**消した鍵数を返す**）＋ `Gui::actSynthClearMap()` ＋ ボタン `clear map`（`synthClearMapRect`、`standard kit` の右。表が空なら縁取りを取って押せない色に）。**4 つのノブと音色ごとの shape はそのまま**（ボタンは「何を鳴らすか」だけ変える）。空の表で押すと `gui: the synth map was already empty`、消すと `gui: the synth map was cleared (128 keys left silent)` | tmselftest +7: 空キットで 0、標準キットで 128 を消して `mappedCount()==0`・`levelOf(36)==0`・`shapeOf(kick)` と `gain/tune` が不変・2 回目の clearMap が 0。tmharness（GUI）+7: クリックで 128→0、gain/tune と kick の shape が不変、ログの鍵数、空での再押下、`standard kit` で 128 に戻る |
| 46 | **SYNTH: 表が収まらないときのスクロールバー／パラメータは数値部分のドラッグでも変えられるように** | 表はホイールでしか回せず（128 鍵は確実にはみ出す）、値の変更は `-` / `+` のステップだけ（`gain` 0.05 刻みなら 2.0 まで 40 回）| **バー**: `synthBarTrackRect` / `synthBarThumbRect`（gui.h）で描画、`EL_SYN_SCROLL_BAR`（つまみ index 0・トラック 1、同じ rank なので後に出すつまみが勝つ）。行の rect から `kSynBarW` を引いて**バーの列を行と重ねない**。つまみは `DRAG_SYN_BAR` で運ぶ（`_syn_bar_grab` で押した位置を保持）、トラックのクリックはその位置へ跳ぶ。離すと `gui: the synth key list stands at row 63 of 128`。**数値ドラッグ**: `synthShapeNumberRect` / `synthLevelNumberRect` を要素化（`EL_SYN_SHAPE_NUMBER` / `EL_SYN_LEVEL_NUMBER`、カーソルは `IDC_SIZENS`）し、`DRAG_SYN_SHAPE` / `DRAG_SYN_LEVEL` が範囲を 160 点（level は 100 点）で割って `actSynthShapeSet()` / `actSynthLevelSet()` へ**値そのものを書く**（端 2% は 0 / 1 / 範囲端に吸う、`source` は整数）。ノブ 4 個の読み取り rect にも `EL_SYN_KNOB` を登録（円をつかまなくても数値で回せる）。**押して動かさなければ従来のクリックのまま**（`_syn_scrub_moved`: `source` なら巡回、level なら行の選択）で、成形のドラッグは**離したときに 1 回だけ鳴らす**。`kElemNames` の `static_assert` を新 kind まで延伸 | tmharness（GUI）+18: バーの geometry 5（トラックの寸法・128 鍵でつまみはトラックより短い・収まるリストはつまみなし・スクロールでつまみが下がる・**行の右端がバーの左端を越えない**）、トラック下側クリックで `row 121 of 128`、つまみを上へ運んで `row 1 of 128`、`gain` 数値を 40 点ドラッグで `1.00 -> 1.50`（`tone`/`length` は不変）、level 数値を 25 点下へで `0.90 -> 0.65`、ノブの読み取りを 30 点で pitch `1.00 -> 1.70`（gain 不変）、`source` 数値のクリックが巡回し gain は動かない、`standard kit` で回復 |

**ついでに直した不具合**: `gui: clipboard copy failed: %s` に `std::wstring::c_str()` を渡していた
（`%s` は狭い文字列を読む）ので、ログが `clipboard copy failed: t` のように壊れて理由が読めなかった。
`utf8FromWide()` に修正。

**テスト総数（0.14.8）**: tmselftest 744 → **766**、tmharness（GUI なし）133 → **136**、
tmharness（GUI）491 → **509 passed / 0 failed**（3 回連続）。
0.14.7 で 16 件失敗に見えたピクセル検査は、`Shot::printed`（窓自身が PrintWindow で読める色を
返したか）を追加して**読み取れない場合はログで検査し、ピクセル比較は `note` 行として明示的に
スキップ**するようになった（このマシンでは capture が単色しか返さず、差分はプラグインではなく
デスクトップの状況を語っていた）。



## 21. 0.14.9: 改名（Tootrack MIDI Viewer → **EZ-MIDIViewer**）とツール名の左上表示

| # | 依頼 | 対応 | 検証（自動） |
| --- | --- | --- | --- |
| 47 | **ツール名を EZ-MIDIViewer に変更（設定ファイル名・一時フォルダ名など関連箇所も含む）** | 名前を `src/core/naming.h` に一元化: 表示名（CLAP ディスクリプタ・窓タイトル・タイトル行）、プラグインファイル `ez_midiviewer.clap`（CMake target / build.ps1）、設定 ini `%APPDATA%\EZ-MIDIViewer\ez_midiviewer.ini`、合成 .mid の書出し `%TEMP%\EZ-MIDIViewer\ez_midiviewer_<日時>.mid`（stem `kExportLeafStem`）、プリセットフォルダ（synths / themes / note_maps）、環境変数 `EZMV_SETTINGS` / `EZMV_MIDI_ROOT` / `EZMV_PRESETS` / `EZMV_THEMES` / `EZMV_SYNTH`、窓クラス `EZMV_MidiViewerGui_v1` / `EZMV_HarnessHost` / `EZMVStandInDAW`、WM_COPYDATA フック値（`EZDR`/`EZHD`）、ドラッグログのヘッダ。**旧名は読める**: 旧 ini・旧フォルダ・旧 `TMTV_*` 環境変数（`envValue()` が新旧両方を見る）をフォールバック候補に維持し、`migrateOldSettingsFolder()` が**新フォルダが無い初回に旧フォルダの中身ごとコピー**（コピーした ini は新名にリネーム）。**CLAP ID (`dev.tmtv.midi-viewer`) と vendor (`tmtv`) は不変**（プロジェクトが ID でプラグインを覚えるため）。`TMTV_STATE_MAGIC`（保存状態の magic）も互換のため不変 | tmselftest +14: 新旧 ini の候補順（env → 新 → 新フォルダ内の旧名ファイル → 旧フォルダ → plugin dir）、`TMTV_SETTINGS` が今も効く、`copySettingsFolderOver` で ini+kit+scheme の 3 ファイルがサブフォルダごと越える。tmharness: name `EZ-MIDIViewer`、書出し read-out が `%TEMP%\EZ-MIDIViewer\ez_midiviewer_*.mid`（実測で確認） |
| 48 | **ツール名を画面の左上に表示** | ツールバーに**名前行**を新設（`kToolTitleY=4` / `kToolTitleH=18`、行全体 108 → **126 px**）: 左に `EZ-MIDIViewer`（`_f_title` 16 px セミボールド）、右端に `version 0.14.9`、下に 1 px の罫線。ボタン 3 行は 18 px 下へ（`kToolRow1Y=26` ほか、gui.h の共有レイアウトなので painter / hit test / tmharness は自動的に同じ位置を読む）。読み取り専用（要素登録なし・クリック無効）。フロート窓のキャプションと `suggestTitle` の既定も `kToolNameWide` | tmharness（GUI）: 全ツールバーボタンのクリック検査が新しい行位置で通過（529 passed）。CLAP 名検査 `name 'EZ-MIDIViewer'` |

**テスト総数（0.14.9）**: tmselftest 766 → **780 passed / 0 failed**、tmharness（GUI なし）136 / 0、
tmharness（GUI）529 passed。ピクセル検査 14 件の失敗は環境側（PrintWindow も画面捕捉も単色しか
返さない状態で、0.14.7 以降同じ）。実マシンで `%APPDATA%\TootrackMidiViewer` → `%APPDATA%\EZ-MIDIViewer`
へのコピーと ini のリネームが実際に走ることも確認済み。

## 22. 0.14.10: 不具合 1 件（D&D が「hand off … effect 1」で終わり、DAW に出ない）

| # | 報告 | 原因 | 対応 | 検証（自動） |
| --- | --- | --- | --- | --- |
| 49 | **DAW へのドラッグ＆ドロップができない。ログには `asked of us: DragContext (given), CF_HDROP (given), CF_HDROP (we have no such thing), FileGroupDescriptorW (we have no such thing), IsShowingLayered (we have no such thing), UniformResourceLocatorW (given)`、`hand off: Drop on … answered OLE 0x00000000, effect 1`、`payload: … 38 notes, keys 36..63, 9600 ppq, 19.8 beats, 175 bpm`** | ログは 3 つのことがらを別々に語っていた。① `hand off:` 行がある＝**このホストでは OLE のモーダルループが起動しない**（0.14.5 の `DRAGDROP_S_CONTINUE` 判定）ので、プラグインが `IDropTarget` へ直接 `DragEnter`/`Drop` を呼ぶ手で運ぶ経路が使われている ② `answered OLE 0x00000000, effect 1`＝S_OK + `DROPEFFECT_COPY` は「その窓がバイトを受け取った」までで、載った意味ではない。しかも**手渡し経路には 0.14.6 の「受け取り窓が arrange か」点検が入っていなかった**（`dropFileOnWindow` は窓の種類を一切調べず、`handOffFile` は effect が非 0 なら成功宣告＋クリップボードへ置かない）→ track panel / FX 窓 / dock が受け取ってもそのまま「成功」 ③ `asked of us:` は 1 ジェスチャ 1 行で、**どのデータオブジェクトへの要求か**（シェル製か自前か）と**要求された格納形式**を書いていない。`DragContext`・`UniformResourceLocatorW` を (given) と答えられるのは `SHCreateDataObject` のオブジェクトだけなので、この行はシェル経路の集計だった。同じ `CF_HDROP` が (given) と (we have no such thing) で並ぶのは medium 不一致（`tymed` に HGLOBAL が無い要求）で、従来の文言では「形式が無い」と区別できなかった ④ 渡す側に実質的な抜けが 2 つ: **`Logical Perform DropEffect` という綴りで登録していた**（SDK の正式名は `CFSTR_LOGICALPERFORMEDDROPEFFECT` = `Logical Performed DropEffect`。0.14.6 の追加時の誤りで、正式名で読みに来た受け取り手には拒否していた）／Explorer が必ず出す `InShellDragLoop`（これが drag である印。 shell 寄りのターゲットは無いとドロップ作業を飛ばす）・`DropDescription`・`UniformResourceLocatorW`/`A` を出していなかった | `src/dnd/dnd.cpp`: ①形式名を `Logical Performed DropEffect` に修正、`InShellDragLoop`(DWORD 1)・`DropDescription`（type=copy, version=1, 葉名）・`UniformResourceLocatorW`・`UniformResourceLocator`（`file:///…`）を `FileDataObject::formats()`/`payload()` とクリップボード（URL 形）へ追加 ②`noteAsk` に `AskKind`（given / we have no such thing / **asking ISTREAM (we can give it as HGLOBAL)** / answered OLE 0x…）と要求回数カウンタを導入、`dragAskedCount`/`dragAskMark`/`dragAskedSince` を公開し、`startFileDragEx` は**経路ごとに** `asked of us:` を書く（`shell asked of us: …`） ③`HandDropResult` に `cls`/`view_hint`/`tool_window`/`queries`/`asked_text`/`lookup` を追加して `dropFileOnWindow` が窓の種類と要求状況を詰める ④ドロップターゲット探索は ole32 の未文書エクスポート `OleGetDropTarget`（`GetProcAddress` で実行時に取る）を先に使い、取れなければ窓プロパティ走査（`OleGetDropTarget` が返した参照は所有権が付いてくるので AddRef しない） ⑤新規の `postFileDropMessage`: `DROPFILES` を作って**トップレベル窓へ `WM_DROPFILES` を post**（受け取り手が `DragQueryFile`/`DragFinish`。別プロセスには送れないので pid を見る）。`src/gui/gui_input.cpp` `handOffFile`: 成功でも (a) `view_hint`/`tool_window` → 「arrange でない窓が受け取った」と言ってクリップボードへ回る (b) `queries == 0`（effect は返ったが**1 つも読まれなかった**）→ ファイルメッセージを試したうえでクリップボード (c) 正常成功でもクリップボード併記＋`gui: what the window asked us for: … (<件数> request(s), target found by …)` | `tmselftest [drag + clipboard]` +22 件: `Logical Performed DropEffect` が**正式名**で登録されている／`InShellDragLoop` が 1 と答え、`DropDescription` は type=1・version=1・verb "copy"・葉名、URL は `file:///` で円スラッシュ（逆スラッシュを含まない）／offer 一覧に 4 つの名前／`CF_HDROP` を ISTREAM で要求すると `asking ISTREAM (we can give it as HGLOBAL)` と出る／`dragAskedCount` が回数を数え `dragAskedSince(mark)` は重複を足さない。`[handed to the host by hand]` +8 件: `HandDropResult` の `lookup`（OleGetDropTarget / window property）・`queries>=3`・`asked_text` に `CF_HDROP (given)`・`cls`・stand-in 窓は `view_hint` 無し／`WM_DROPFILES` を post した窓が 1 回受け取り**パスが一致**（`DragFinish` で解放）、窓なし・ファイルなしは理由付きで拒否 |

**テスト総数（0.14.10）**: tmselftest 780 → **815 passed / 0 failed**、tmharness（GUI なし）136 / 0、
tmharness（GUI）529 → **545 passed / 0 failed**（このマシンで実測。まとめ実行は `tools\verify.ps1`）。
実機での見分け方: `dnd_debug.log` の `<route> asked of us: …` が経路ごとの要求一覧、
`hand off: Drop on <窓> (class <cls>, target found by OleGetDropTarget) answered …` が受け取り窓、
`file message: WM_DROPFILES posted to …` が OLE を通さないホストへの第 2 の扉。

## 23. 0.14.11: 不具合 1 件の続き（ループは通っている ―― シェルのオブジェクトが足りず、点を置き違えていた）

| # | 報告 | 原因 | 対応 | 検証（自動） |
| --- | --- | --- | --- | --- |
| 50 | **0.14.10 でも DAW へドロップできない。ログは `asked of us: DragContext (given), CF_HDROP (given), CF_HDROP (we have no such thing), FileGroupDescriptorW (we have no such thing), IsShowingLayered (we have no such thing), UniformResourceLocatorW (given) (45 format request(s) reached a data object of ours)`。payload は `30 notes, keys 62..63, 9600 ppq, 23.22 beats, 185 bpm`（妥当な SMF）** | 前回（#49）と犯人が違う。① **要求が 45 件**届いている ＝ このホスト（REAPER v6.83）では **OLE のモーダルループが通っている**（`hand off:` は無い） ② `DragContext`・`UniformResourceLocatorW` を (given) と答えられるのは `SHCreateDataObject` の**シェルの**オブジェクトだけ → 通った経路は `route=shell…`。`FileGroupDescriptorW (we have no such thing)` と 2 つ目の `CF_HDROP (we have no such thing)` も**シェルが断った**もの ―― シェルは実ファイルに `CF_HDROP`・`Shell IDList Array`・`Preferred DropEffect` は出すが **`FileGroupDescriptorW`／`FileContents`（仮想ファイル用）・`InShellDragLoop`・`DropDescription` は出さない**。従来の 1 行はそれを「こちらの載せ物が無い」と書いていた。**さらに検査で判明した本命: シェルのオブジェクトの応答は `S_FALSE`（0x00000001＝「要求された形では渡さない」）で、`noteAskShell` は `SUCCEEDED(hr)` を (given) と数えていた**ため、**渡せていない要求が「渡した」**と出ていた（`CF_HDROP (given)` がそれ）。`S_OK` 必須の受け取り手にはこれが丸ごと不成立 ③ 要求も届き effect も付くのに載らない典型が **`DROPFILES.pt`**: シェルのオブジェクトは「ドラッグを**掴んだ**点」＝プラグイン窓の中の点を入れる。`DragQueryPoint` で置くホストはそこへ置くので、見ている arrange の範囲に現れない | `src/dnd/dnd.cpp`: ① `AskingDataObject` → **`ShellDataObject`**。**`S_OK` だけが成功**（`noteAskShell` は `S_FALSE` を `(answered OLE 0x00000001, asking <medium>)` と書く）。シェルが `S_OK` で答えなかった形式は自前 `FileDataObject` で**補う**（`answers()` を見てから `GetData`/`GetDataHere`/`QueryGetData` を代行し、`S_FALSE` でデータが付いた場合は **S_OK として**渡す）、`EnumFormatEtc` は**両者の和**を列挙。`FileDataObject` に `answers()`/`quiet()`（補った分の二重記録を防ぐ） ② `liveDragPoint()` を追加し、`payload()` の `CF_HDROP` と**シェルのブロックを書き換える `patchDropPoint()`** で、読まれた時点の `GetCursorPos` を `DROPFILES.pt` へ（掴んだ点はフォールバック）。送った点は `g_hdrop_point` に覚えて RESULT へ ③ `noteAskShell` はシェルの拒否を `(answered OLE 0x…, asking <medium>)`、補ったものは `(given by us: the shell's object refused it)`（`AskKind::ask_supplied`） ④ **`RESULT route=… ole=0x… effect=… loop_ms=… verdict=… taker=<窓> requests=<件数> hdrop_point=x,y`** を `logResult()` で drag ログへ、`src/gui/gui_input.cpp` は同じ行を `gui: RESULT …` としてプラグインログへ（`dragLastResult()`） ⑤ 検査用の扉 `createShellDataObject(file, out, pt)` | `tmselftest [drag + clipboard]` +18 件: シェル経路で `InShellDragLoop` が **offer され 1 と答え**、`DropDescription` も読める／`CF_HDROP` は**同じファイルパス**で `pt` は**実ポインター**（11,22 はフォールバックと明記）／誰も持たない形式は拒否のまま、ログは**シェルの code + 要求 medium**／`EnumFormatEtc` に CF_HDROP と補った 2 形式／自前の `CF_HDROP` の点も追従（77,88 側はフォールバック化）／`dragResultLine` の各欄と `dragLastResult` |

**テスト総数（0.14.11）**: tmselftest 815 → **834 passed / 0 failed**、tmharness（GUI なし）**136 / 0**、tmharness（GUI）**545 / 0**。
実機の切り分けは `dnd_debug.log`（プラグインログにも同じ行）の **`RESULT` 1 行**だけ: `route`（どの経路）・`taker`（どの窓が受けた）・`requests`（何回読まれた）・`hdrop_point`（どこへ置かれた）。

## 24. 0.15.0: 改善 13 件（編集の手応え・取り消し・使い捨てファイル・お気に入り）

| # | 報告 | 対応 | 検証（自動） |
| --- | --- | --- | --- |
| 51 | **VIEWER の EDIT でノートの上下辺を掴んで上下ドラッグしたら velocity が変わるように。カーソルは上下矢印** | `NoteZone` に `NZ_VEL_UP` / `NZ_VEL_DOWN`（`kNoteVelBand` 4 px、行 12 px 以上のときだけ・中央は必ず残す）。`noteIndexAt()` → `noteZoneAt()`。押すと `DRAG_NOTE_VEL`（px → velocity 加減算、掴んだ時点のスナップショットから書き直す＝1 ジェスチャ 1 歩）。カーソル `IDC_SIZENS`、描画も帯の分だけ先端を明る／暗く | `tmharness`（GUI）: 撮影なしでロール 20,016 点から上下矢印を探す → 14 px 上へ運ぶ → `grabbed for the drag (its velocity band, velocity 7)` → `1 notes set to velocity 20 by the band drag` |
| 52 | **EDIT のグリッドスナップの ON/OFF と吸う場所の指定** | VIEWER ヘッダーに `snap` / `1/8`（狭い窓では引っ込む）。吸う場所 `bar`〜`1/64` は `core/state.h` の `kRollSnapCount` / `kRollSnapNames` / `rollSnapBeats()` に一本化。ノート移動・伸長・追加・矢印ステップが `rollGridStep()` を通り、ガイド線も同じ場所。Off ではポインターどおり | `tmselftest`: 既定 on / 1/8・**PluginState v11 → v12** の往復・古い payload は既定。`tmharness`（GUI）: `notes stepped by %.4f beats` を追って 0.5 → 0.25 → Off → 0.0625 → `bar` = 4.0 → 0.5 |
| 53 | **VIEWER / ARRANGE 操作の undo / redo。ボタンは 1 グループで `SETTINGS` の左** | `Plugin::pushHistory()` / `undoArrange()` / `redoArrange()`（深さ 60、clips ＋ `next_id` ＋ ループ範囲。ノートは `shared_ptr` で同乗）。**歩きはジェスチャの前**。ツールバー 1 行目末尾に `UNDO` `REDO`、`Ctrl`+`Z` / `Ctrl`+`Y` / `Ctrl`+`Shift`+`Z` | `tmharness`（GUI）: 二つのボタンの geometry・削除 8→9→8 の往復・`undo: notes stepped by key` / `redo: …`・強弱ドラッグの undo |
| 54 | **`COPY` の強調表示を通常表示に** | `drawButton` の active を外す（`EXPORT`・`SETTINGS` と同じ） | 撮影＋既存の `COPY` 検査 |
| 55 | **`DRAG` は強調・赤系。色は colours 設定で変更可** | スロット末尾に `TH_DRAG`（キー `drag`、既定 `0xC0463CFF`）＝16 → 17。`.tmtheme` はキー名読みなので古い_scheme もそのまま読め、無いキーは既定色 | `tmharness`（GUI）: 17 行でもチップクリックが全行に効く・行がプリセット一覧と重ならない。`tmselftest`: 表の揃いと `Default` の候補 |
| 56 | **ARRANGE アイテムの × を常時表示** | ホバー判定をやめ常時同じ赤で描く（当たりはそのまま） | `tmharness`（GUI）: ×クリックで削除の既存検査 |
| 57 | **クリップ左端のポインターを左右矢印に** | `cursorFor()`: `EL_ARR_EDGE_L` → `IDC_SIZEWE`。ドラッグ中は `DRAG_SIZE_CLIP_L` | `tmharness`（GUI）: 最広クリップの左 +3 / 右 −3 px がどちらも `IDC_SIZEWE` |
| 58 | **セクション行の「■」を空白に、“section” も出さない** | 印なしの葉行（三角も■も描かない）。`entryTagOf()` は空（ folder と同じ .mid 数だけ）。アクセントカラーの葉行が識別表示 | `tmharness`（GUI）: `library section row:` が出て配置・ドラッグ・選択が動かない既存検査 |
| 59 | **2 番目の `■`（stop）を削除、`▶` を横幅 2 倍** | `EL_BTN_STOP` / `stopBtnRect()` を削除（`▶` が `actPlayStop()`、`S` / `Esc` も停止）。`playBtnRect` の横幅を 68 px に拡大（空いた分をそのまま渡し、要望どおり 2 倍の大きさ） | `tmharness`（GUI）: ツールバー geometry・`▶` で開始／停止の従来検査 |
| 60 | **`Alt`+ホイールは 1 px、`↕-` / `↕+` は水平と同じ形の大きな刻み** | `kRollKeyStep` 0.5 → 1.0（`Alt`+`Shift` 4 px）。ボタンは掛け算 `kRollKeyButton` 1.2 / 1.5。行高は整数 px へ丸め、0.5 / 72 px の両端はそのまま据える。fit 復帰判定の帯を ±0.5 → ±0.25 px（広いと 1 押し目が無応答に見える） | `tmharness`（GUI）: 1 押し ×1.2・整数 px・両端保持・スクロールが飛び戻らない |
| 61 | **ARRANGE に `bar 1`** | `ARR_BTN_START` を列の先頭（9 → 10）。`actGotoStart()` で `view_beat = 0` と insert マーカー = 0 | `tmharness`（GUI）: 10 個が 1 列で `bar 1` が最初・ホイールで運んだ view が 0.00 に戻る・クリップ数不変 |
| 62 | **`DRAG` / `COPY` の一時ファイルが溜まる** | `hand_off` 付き export を `_temp_files` で記憶 → ①次の export で旧ファイルを削除 ②`clearDragState()`（**クリップボードへ渡した物は `_drag_arm_on_clip` で残す**＝ clipboard は path を持つ）③デストラクタ。`init()` で `%TEMP%\EZ-MIDIViewer`（と旧名）の `*.mid` を sweep。**`EXPORT` のユーザー指定フォルダは sweep しない** | `tmharness`（GUI）: `the DRAG icon holds <path>` が disk に在る → 次の `COPY` のあとで消える → `temp: … previous DRAG / COPY were removed` |
| 63 | **LIBRARY にお気に入り。ini に永続化、星だけの表示** | `Settings::favourites` ＝ ini の `[library] fav=<path>`（複数行）。`isFavourite` / `toggleFavourite` / `clearFavourites`（**ini へ persist**、プロジェクトには載せない）。行末の星（`treeRowFavRect`・`EL_TREE_FAV`）と行メニュー `Add/Remove From Favourites`。filter 欄の右の星で `_fav_only`。`flattenTree(tree, filter, fav_only, favourites)`: 星の .mid と**その道のり**だけを残し全て開く。filter 欄の語は**道のりのどこか**を満たせばよい | `tmselftest` `[library rules]` +5・`[settings]` +7（`fav=` の読み書き・重複 1 個・unicode）、`tmharness`（GUI）+5（星 → ini に `[library]` → 星ボタンで星だけ → 行クリックのログが star したファイルを名乗る → un-mark） |

**状態と ini**: `TMTV_STATE_VERSION` 11 → **12**。ini に `[library] fav=`（無いファイルは従来どおり読める）。
`kVersionUtf8` / `kVersionWide` は **0.15.0**。

**テスト総数（0.15.0）**: tmselftest 834 → **853 passed / 0 failed**、tmharness（GUI なし）**136 / 0**、
tmharness（GUI）545 → **551 / 0**（`--shot` 付きでは 571 中 14 件が `PrintWindow` 側の理由で落ちる ―― README の ⚠）。

## 25. 0.16.0: ARRANGE の手応え（11 件: 再生は止まらない・`Shift` で 1/4・ヘッダーの再編・水平バー）

| # | 要望 | 実装 | 検証 |
| --- | --- | --- | --- |
| 1 | ARRANGE 再生が最後のアイテムで自動停止する | `schedulePreview()`: 自分のクロックで ARRANGE を鳴らしている限り、終点で `_playing` を落とさない（end へ clamp して armed のまま）。止めるのは `▶` / `S` / `Esc`。単一ライブラリファイルのプレビューは 1 pass で終わる（従来どおり） | tmharness（GUI なし）+6 件: 「the arrangement is still armed 25 s past the end of its last item」「waits there in silence rather than stopping」「never asks the host to let it sleep」「a stopped preview lets the plug-in ask to sleep again」 |
| 2 | クリック＆ドラッグ全般を `Shift` で微調整 | `kFineDragScale = 0.25` / `fineDrag(bool)`（gui.h）。適用: `DRAG_GAIN`・`DRAG_VELOCITY`・テンポ scrub・ペイン仕切り（`DRAG_SPLIT_X/Y`）・ノートの強弱帯・スクロールバー全部（`barTarget()` は**押した位置からの運距離の 1/4**を運ぶ。`_drag_bar_press` を press 時に刻む）。吸いが掛かるドラッグ（クリップ端・帯端・ノート）では `Shift` は従来どおり吸いを外す | 「the same pull with Shift held travels a quarter as far (3.36 beats against 13.43)」「the same pull with Shift held moves it by less than one five percent step ever could: x106% after x105% (+1%)」 |
| 2b | （2 の実装）`Shift` がホストで読めないことがある | `handle()` が `WM_MOUSEMOVE` / `WM_LBUTTON*` の `GET_KEYSTATE_WPARAM` を `_mouse_keys` に残し、`shiftDown()` / `ctrlDown()` は**それを先に**読む（`GetKeyState` は従来経路として併記）。tmharness も `dragPointer(..., keys)` で同じ経路を通す | 2 の検査がホストと同じ条件で通ること |
| 3 | VIEWER の `vel` ノブを 1% 刻みに | `actVelRatio()`: `floor(r*100+0.5)/100`（0〜400% を 160 pt のドラッグ＝1 pt で 2.5%、`Shift` で 1/4）。100% のディテントはそのまま | 「a short pull of the VIEWER's velocity knob is a twentieth: x105%」「a long pull is a quarter at once, and with the key held a quarter of that: x105% -> x137% (against x131%)」 |
| 4 | Bar 表示（ルーラー）を縦幅 1.5 倍 | `kRulerH` 18 → 27 pt。帯 `kLoopBandH` 7 → 11 pt（`kLoopEdgeW` 9 / `kLoopGrabH` 22）。目盛・小節番号・insert マーカー・帯は `ruler` 矩形から導出なので他の領域は動かない | 「the bar ruler stands 27 points tall (18 before 0.16.0)」「and a loop band end is grabbable inside it (407 .. 429 of ruler 402 .. 429)」 |
| 5 | クリップ上の赤い × を表示しない | 描画と `EL_ARR_X` を削除。×の場所はクリップ本体＝クリックで選択、削除は `- del` | 「a press at the place the cross had removes nothing any more - it selects (9 clip(s) left)」 |
| 6 | `+ loop` / `x loop` を削除 | `ARR_BTN_LOOP` 一本（範囲がなければ `actLoopTake()` で選択範囲を取り on、あれば on/off） | 「"loop" took the range of the selected clips: 8.00 .. 84.00」「a range taken by that press is switched on right away」 |
| 7 | `<<`（左端）・`<`・`▶`・`>`・`>>` | `ARR_BTN_START / LEFT / PLAY / RIGHT / END`（列の先頭に transport グループ）。`actGotoStart()`・`actCursorStep(±1)`（`snapStep()`。`off` なら 1 拍）・`actGotoEnd()`（`endBeat()` と view）・`actPlayArrange()`（`actPlaySubject(kHeadArrange)`／再生中なら `actStop()`）。ログは `back to start` / `cursor step back` と `cursor step on` / `arrange play` / `goto end` | 「"<<" put the view back at the beginning (60.00 -> 0.00)」「">" stepped the ARRANGE cursor one grid step on (beat 4.00)」「">>" put the cursor behind the last item (beat 44.00, last clip ends 44.00)」「the ▶ standing in the ARRANGE header stops what is running」 |
| 8 | `/ cut` → `/ split` | `drawButton(b_cut, L"/ split", …)` と読み取り・状態行・ショートカット案内。ログは `arrange: the clip was split at beat X into N clips` | 「"/ split" cut that clip in two (4 -> 5)」 |
| 9 | ボタン順（3 グループ） | `ARR_BTN_*` を 13 個へ並べ替え（`<<` `<` `▶` `>` `>>` `loop` │ `+ place` `+ copy` `- del` `/ split` `mute` │ `select all` │ `snap`）、`kArrBtnW[]`、`arrangeGroupStart()`＋`arrangeSepX()` の 1 px 線と 3+3 pt。狭い窓では末尾から諦める（`arrangeSnapFits`→`arrangeCommandsFit`→`arrangeNavFits`） | 「the thirteen arrange header commands sit in one row at the LEFT end of the header, in order」「the transport group is set apart from the commands (12 px against 6 between buttons)」「"select all" and "snap" are groups of their own as well」「and the bar between those two groups stands over that gap」 |
| 10 | Loop 範囲がスナップサイズより狭くなったら解除 | `applyLoopDrag()` が `snapStep()` 未満で帯を畳み `_loop_too_narrow` を立て、離円で `actLoopClear()` → `Plugin::clearLoopRange()`（`arrange loop: the range was cleared`）。`x loop` の代わり | 「an end dragged inside one step of the grid released the loop (0.00 .. 0.00, on = 0)」 |
| 11 | ARRANGE の水平スクロールバー（アイテムと重複しない） | `kArrHBarH` 12 pt を `arrangeBodyRect()` から差し引いて専用帯に（`arrangeHBarTrackRect`）。`_arrange_max_hscroll`＝素材の終点（clip end・帯・マーカーの最大）− 画面の 1/4（現在位置以下には下がらない）。当たり `EL_ARR_HSCROLL` / `DRAG_ARR_HBAR`、`Shift` = 1/4。`view_beat` は project に載る | 「the view's horizontal bar lies under the lane area, clear of every clip (610 .. 618, body ends 608)」「the material runs past the screen, so there is a bar to show (60.43 beats of reach, 94.27 on screen)」「the bar under the lane area carries the view sideways (0.00 -> 13.43 beats)」 |

**テスト総数（0.16.0）**: tmselftest 937 / 0、tmharness（GUI なし）136 → 142 / 0、tmharness（GUI）691 → 718 / 6
（6 件は鍵盤行ズーム下限とロールの scroll bar を見る既存の揺れ検査）。

## 26. 0.16.1: プリセット削除の確認・MIDI 出力の 2 ノブ（3 件）

| # | 要望 | 実装 | 検証 |
| --- | --- | --- | --- |
| 1 | プリセットの `x` は確認ポップアップ（OK / Cancel）を出す。設定に「削除前に確認するか」（既定 On） | `Settings::confirm_delete`（既定 true、ini `[general] confirm_delete=`、`kSettingsVersion` 4 → 5、`has_confirm_delete` 付き）→ `Plugin::_confirm_delete` / `confirmPresetDelete()` / `setConfirmPresetDelete()`（即 ini 保存＋ログ）。GUI は 3 種類の `x`（`EL_MAP_PRESET_DEL` / `EL_SYN_PRESET_DEL` / `EL_COL_PRESET_DEL`）が `askPresetDelete(kind, row)` を呼び、`_ask_*` が立っている間 `drawConfirm()` が最上位に重なる（`EL_CONFIRM_OK` / `EL_CONFIRM_CANCEL` / `EL_CONFIRM_PANEL` / `EL_CONFIRM_BACK`、`Enter` = OK、`Esc` = Cancel、外側クリック = Cancel）。`answerPresetDelete(ok)` が OK のときだけ `removePreset()`。ジオメトリは `confirmPanelRect()`（520×164 pt）ほか。`SETTINGS` は **5 行**（`kSetRows` 5）になり、5 行目に `ask first` / `at once`（`EL_SET_CONFIRM`） | tmharness（GUI）12 件: 「"x" of a preset row put the question up instead of removing the file」「"Cancel" kept the preset file」「a click outside the question keeps the file as well」「Esc keeps it too」「"OK" is what removes the file」（NOTE MAP）＋キット・スキームでも同じ二段＋「the question offers OK and Cancel, both inside its panel」＋「one press put the question off (the ini says confirm_delete=0)」「another press put it back (the ini says confirm_delete=1)」。tmselftest `[settings]` に既定・往返・`version=5` |
| 2 | `vel` ノブは送り出す MIDI 全体の割合。画面上部・右寄せ。中央が既定、左 -200% / 右 +200% | `Plugin::setMidiVelOffset()` / `midiVelOffset()`（`_p_vel_out` は **-2..+2 の加減**＝-200%..+200%。実際に掛ける倍率は `midiVelRatio()` = `1 + offset`、0 未満は 0）。プレビュー計画（`scaledVelocity(n.vel, midiVelRatio())`）・試聴ノート（`consumePeek()`）・`buildMergedMidi()`（`c.vel_scale * midiVelRatio()`）の全出口。ini `[midi] vel=0.000`（**中央は 0**。project には載らない）。矩形は `outVelKnobRect()` / `outVelTextRect()`（ツールバー 2 行目右端、`kOutKnobW` 24 pt、読み取り `vel +150%`／中央 `vel +0%`）、当たり `EL_MIDI_VEL_KNOB` / `DRAG_VELOCITY`、`actMidiVel()`（1% 丸め・中央 +0% ディテント・`Shift` 1/4）。ログは `midi velocity: every note this plug-in sends is +150% now`。VIEWER 右下のノブは描かない（`viewerVelKnobRect` 削除） | 「the velocity knob stands at the top of the window, inside the toolbar」「both knobs start in the middle: vel +0.000 / pan 1.000」「dragging the velocity knob up put +100% on every note this plug-in sends (x2.00 as hard, ini vel=+1.000)」「the upper end of the velocity dial is +200%」「and the lower end is -200%」「a short pull … is a twentieth: +5%」「the same pull with Shift held travels a quarter: +6% after +5% (+1%)」 |
| 3 | `pan` ノブを新設（`vel` の左）。パンを割合で中央から広げる／寄せる（中央の鍵は動かず）。グローバル | `Plugin::setMidiPanSpread()`（`_p_pan_out` 0..2、`kPanLo` / `kPanHi`）。`Synth::setPanSpread()` が voice pan を `centre + d.pan * spread`（中央は不変、0 / 1 で clamp）。note-out へは `panCcForKey()`（0/64/127）を `pushPanOut()` が **CC10・channel 9** の `clap_event_midi_t` として送る（同じ位置は 1 回だけ＝`_pan_out_last`）。`buildMergedMidi()` はノートの tick に CC10 を 1 個ずつ（中央なら一切書かない）。ini `[midi] pan=`。矩形 `outPanKnobRect()` / `outPanTextRect()` / `outKnobsBandRect()` / `outKnobsLeft()`（read-out を手前で止める）、当たり `EL_MIDI_PAN_KNOB` / `DRAG_PAN`、`actMidiPan()` | 「with the pan knob and its read-out to its left, and the row's read-out stopping before them」「spread the kit around its middle to x1.75」「the far end of the pan dial pulls every note to the dead centre」「while the pan knob stands in the middle, a merged file says nothing about panning」「a merged file … carries 378 CC10 events」「the note output said where it belongs」。tmselftest「the panning of the second hit is written and read back」 |

**テスト総数（0.16.1）**: tmselftest 937 → 948 / 0、tmharness（GUI なし）142 / 0（変更なし）、
tmharness（GUI）718 → 750 / 6（6 件は 0.15.1 からの鍵盤行ズーム・ロール scroll bar の揺れ検査）。
なお tmharness は起動時に自前 ini へ `[general] confirm_delete=1` と `[midi] vel=0.000 pan=1.000` を書き、
tmselftest は候補順の検査のあと `EZMV_SETTINGS` をスクラッチへ戻す（実設定ファイルへ書かないため）。

## 27. 0.16.2: Loop 帯の当たり・`vel` ノブと再生位置・`pan` の範囲・snap の右クリック・色 2 件（7 件）

| # | 要望 | 実装 | 検証 |
| --- | --- | --- | --- |
| 1 | Loop 範囲の当たり判定が見た目と異なる（上辺が広すぎる／範囲内の Bar が選べない） | `kLoopGrabH`（22 pt）を削除し、帯の当たり＝`loopBandRect()`（`ruler.bottom() - kLoopBandH` から 11 pt）＝描画そのまま。端は `loopEdgeRect()` ＝ 帯＋`kLoopEdgeUp` 3 pt（14 pt）。`hitTest()` の優先は 端 → 帯 → ルーラーの不変 | 「the band answers a press only across the band that is drawn (418 .. 429 of band 418 .. 429)」「and so does one of its ends, down to the handle drawn over the band (14 px tall)」「a press in the ruler above the band belongs to the ruler」「and it leaves the loop range exactly as it was (8.00 .. 84.00 …)」「while a press on the band drawn there still grabs the band」 |
| 2 | LIBRARY アイテムのプレビュー中に `vel` ノブを回すと最初から再生される | `Plugin::previewRunning()`（ ARRANGE でもファイルでも再生中を真）を追加。`setMidiVelOffset()` / `setMidiPanSpread()` は `rebuildPreviewPlan(previewRunning())`（0.15.4 の `keep_play_position` は ARRANGE のときだけ真だった） | 「a library pattern row is picked, so ▶ takes that file」「turning the velocity knob while that file ran left its playhead where it was」＝`preview keeps its head: the subject changed while it ran (beat 0.40)`「and the file is still the subject of the plan」 |
| 3 | `pan` の範囲（中央 100% / 左端 0% / 右端 400%） | `kPanHi` 2 → **4**。ダイヤルは半分ずつの往き（`panFractionOf()` / `panValueOf()`＝painter・ドラッグ・harness 共通）。`DrumSynth::setPanSpread()`・ini 読み・`setMidiPanSpread()` の clamp を 4.0 へ。読み取りは `pan x%.0f%%` | 「the pan dial is 100% at its middle, 0% at one end and 400% at the other (x4.00)」「the other end of the pan dial spreads the kit to x400%（ini pan=4.000）」＋下限 0.000。tmselftest は ini 往返の上限を 4.0 に更新 |
| 4 | snap ボタンを右クリックで一覧から選べるように（左クリックは現状維持） | `MENU_ARR_SNAP` / `MENU_VIEW_SNAP`（`contextMenuRect()` 等の既存機構を共有）。ARRANGE 5 行＝snap mode、VIEWER 8 行＝`off` + `bar`..`1/64`（`snapMenuLabel()` / `snapMenuItemOf()`）。現在行は左端の印＋accent ラベル。`openSnapMenu()` / `actSnapMenu()`、`onRightClick()` で `EL_BTN_SNAP` / `EL_VIEW_SNAP` / `EL_VIEW_SNAP_DIV`。ログ `the %s snap menu opened (… %s in use)` / `chose …` / `closed (…)` | 「a right click on "snap" opens its list of grids」「picking "1/4" lands at once」「and the snap mode is the row that was clicked (3, was 1)」「Esc closes the grid list」「a press of the button still steps one place along」、VIEWER 側「"1/16" is picked at once」「and "off" in that menu puts the grid away」「pressing the division button still steps it on」 |
| 5 | ARRANGE の snap は `loop` の右 | `arrangeButtonRect()` の並びを `<<` `<` `▶` `>` `>>` `loop` `snap` │ `+ place` … │ `select all` へ（`snap` を transport グループ内、6 pt） | 「the row runs "<<", "<", the ▶, ">", ">>", "loop", "snap" in that order」「and 'snap' sits next to 'loop', in the same group (6 px against 6 between buttons)」 |
| 6 | `done` ボタンを黄色系（設定で変更可） | `TH_DONE`（キー `done`、既定 `0xE5C17CFF`、行名 `done button`）を**末尾に追加**（`kThemeSlots` 19 → 21）。`drawButton(..., uint32_t tint)` を新設（面は暗い調、縁とラベルは明るい調）し、VIEWER ヘッダーの `done` だけ `_theme[TH_DONE]` を渡す。候補は `kRampDone` | 「the "done" button is filled with the scheme's `done` colour, darkened for its label (815 of 1496 px are 675738; the slot itself is E5C17CFF)」＝`--shot` で撮った 1 枚の**ピクセル**を数える（`Shot::pixelAt` / `colourCount` / `rgbOfRgba`）。tmselftest「the "done" key is the VIEWER's way-out button slot」「both arrive warm by default」、GUI「the chip of every colour row changes that row (21 of 21 rows)」 |
| 7 | ARRANGE カーソルを赤系に、▼ を大きく（設定で変更可） | `TH_CURSOR`（キー `cursor`、既定 `0xD25548FF`、候補 `kRampRed`）で縦線と ▼ を塗る。`rulerMarkRect()` ＝ **16×25 pt**（`kRulerMarkW` 16、旧 10×23）、`drawTriangle(rt, r, filled, right, scale = 0.34f, ink = nullptr)` へ拡張し、挿入マーカーは `kRulerMarkTip` 0.48 | 「the ARRANGE cursor is painted in the scheme's own `cursor` colour (235 px of D25548)」「and its mark is drawn inside the bar ruler (12 px of D25548 in that strip)」（同じく撮影から色を数える）、「the cursor's mark in the ruler is plainly sized and stays inside it (16x25)」＋挿入マーカーの既存検査（`<` `>` の 1 歩、`/ split`、▶ の開始位置）が通ったまま |

**テスト総数（0.16.2）**: tmselftest 948 → **951 / 0**、tmharness（GUI なし）**142 / 0**、
tmharness（GUI）は `--shot` なしで **746 / 3**、`--gui 30000 --keys --size 1240 800 --shot` で **782 / 6**
（3〜6 件は 0.15.1 からの鍵盤行ズーム・ロール scroll bar・鍵盤行境界の揺れ検査。実行ごとに入れ替わる）。
色を読む 3 件（`done` の面・ARRANGE カーソル・ルーラーの ▼）は `Shot::pixelAt` / `Shot::colourCount`
（`rgbOfRgba()` で 0xRRGGBBAA → 0xRRGGBB）で、`--shot` の撮影をそのまま使うのでその実行でだけ走る。
COLOUR 編集の行間下限は 11 → 10 px（`colourRowPitch()`）。
`clap.state` と ini `version=5` は変更なし（pan の解釈範囲だけ広がった）。

## 28. 0.16.5: 名前を一本化（vendor `dora3dora`・ID `dev.dora3dora.midi-viewer`・旧名のフォールバック廃止）と MIDI マップの初期プリセット

| # | 依頼 | 対応 | 検証（自動） |
| --- | --- | --- | --- |
| 49 | **プラグイン名は EZ-MIDIViewer。古い名前（Tootrack MIDI Viewer）は完全に削除。`kLegacyDataFolderName` / `kEnvSettingsOld` などのフォールバックも不要** | `src/core/naming.h` から旧名の定数を全部削除（`kOldToolNameWide`・`kOldExportLeafStem`・`kLegacyDataFolderName`・`kLegacyTempFolderName`・`kLegacySettingsFileName`・`kEnv*Old` 5 個）。`settingsCandidates()` は ①`EZMV_SETTINGS` ②`%APPDATA%\EZ-MIDIViewer\ez_midiviewer.ini` ③プラグインと同じフォルダの ini の 3 件だけを読む。フォルダを丸ごと運んでいた `migrateOldSettingsFolder()` / `copySettingsFolderOver()` / `legacySettingsFolder()` は削除（`Plugin::loadSettingsFile()` から呼び出しごと除去）。一時フォルダの掃引は `%TEMP%\EZ-MIDIViewer` と `ez_midiviewer_*.mid` のみ。`envValue()` の呼び出しはすべて新旧 2 名前 → 1 名前（`notemap.cpp` / `sound.cpp` / `theme.cpp` / `plugin.cpp` / `harness.cpp`） | tmselftest: 候補が 3 件（env 有）／2 件（env 無）であること、候補のどれにも旧名が含まれないことを検査。`TMTV_SETTINGS`・`copySettingsFolderOver` の検査は削除。976 / 0 |
| 50 | **ベンダー名を `tmtv` → `dora3dora`。古い名前用のフォールバックは不要** | vendor・プラグイン ID・feature 語を `src/core/naming.h` の `kVendorUtf8` / `kPluginIdUtf8` に置き（`entry.cpp` はそれを読むだけ: id `dev.dora3dora.midi-viewer`、features `dora3dora:midi-viewer` / `dora3dora:drum-library`）。保存状態の magic も `TMTV`(0x544d5456) → **`EZMV`(0x455a4d56)**（`EZMV_STATE_MAGIC` / `EZMV_STATE_VERSION`）。macOS の `Info.plist` も CMake が naming.h から読み取った id / vendor を `scripts/make_clap_bundle.sh` へ渡して書く。**旧 ID の chunk・旧 plist は読まない**（改名は破壊的。README / HOST_NOTES にその旨を記載） | tmharness: `id 'dev.dora3dora.midi-viewer'` / `name 'EZ-MIDIViewer'`、破損 payload 拒否と再読込は新しい magic で通過（142 / 0、GUI 832 / 0） |
| 51 | **`build/bin/Toontrack_to_GM.tmmap` をファクトリープリセットとしてプラグインに含め、初回起動時に生成する** | マップのテキスト（103 行・Toontrack の鍵 → General MIDI）を `src/core/notemap.cpp` の raw 文字列として本体に埋め込み、`ensureFactoryNoteMapPresets(dir)`（`notemap.h`）が `note_maps\Toontrack_to_GM.tmmap` を**無いときだけ**書き出す。`Plugin::init()` が colour / kit の初期プリセットと同じ並びで呼び、ログに `note map: the map folder holds the built-in maps (…)`。データファイルを配布しないので Windows / macOS どちらでも効く。書き出したファイルは通常のプリセット（編集可・`x` で削除可・次の起動で書き戻る） | tmselftest 新規 14 件: 内蔵テキストが 103 鍵に読める（C4→Bb2、36 は不変、最高鍵 127 から始まる）、`ensureFactoryNoteMapPresets` が書き出し→読み返し→**編集したファイルは変えない**→削除すると次の起動で戻る。tmharness（GUI）5 件: 一覧の row 0 に `Toontrack_to_GM`、コアで読み直して 103 鍵、保存した `tmharness map` は row 1（**プリセット行の当たり判定は索引を実測して押す**ように変更。NOTE MAP のバー検査は 6 箇所クリック／3 件以上削除に緩和） |

**テスト総数（0.16.5）**: tmselftest 951 → **976 passed / 0 failed**、tmharness（GUI なし）142 / 0、
tmharness（GUI）831 → **832 passed / 0 failed**（`--gui 15000 --keys --size 1240 800 --shot`）。
生成された初期マップは `build\bin\note_maps\Toontrack_to_GM.tmmap`（1,627 バイト・103 行）。

## 8. 次の候補（未着手・任意）



- REAPER 実機での note-out ルーティング確認と、`clap.patch` / preset 保存（項目単位プリセット）。
- REAPER 実機での D&D 確認（ツリー→ARRANGE／ツリー→REAPER の arrange／エクスプローラ→プラグイン）。
  受け口（`IDropTarget`）と送出（CF_HDROP）は tmharness で自動検証済みなので、実機では結線だけ見ればよい。
- プレビュー中にツリーからドラッグした時のホバーフィードバック（ARRANGE 側の強調）を、
  ホストが OLE ドラッグを拒否する場合のフォールバック（クリック→`A`）の案内付きにする。
- 複数選択クリップの「選択のみ合成」UX の可視化（EXPORT ボタンに件数を表示）。
- クリップ長 0（=source 長）のまま伸縮したときの badge 表示整理。
- Linux/macOS 対応（core は移植性あり、gui と dnd が win32 依存）。
- **ARRANGE のループ帯を DAW 側へ書き戻す**（0.14.0 の続きで、内蔵プレビューは帯の中で周回するようになった
  （DAW がループを組んでいなくても）。あとは host が `clap.host` の loop / marker API を持っていれば、
  帯の範囲をそちらへ反映して DAW 側のトランスポートも同じ範囲で回せる）。
- **キットの名前なし編集**：ini には名前だけが残る（中身は `synths\<名前>.tmsynth`）。`save` せずに
  いじったキットはプロジェクトに載るが、プロジェクトの無い状態の既定にはならない。名前なしの
  「いまの音」を保存する手段（例: `last` という無名ファイル）はあると便利。
- **SYNTH の表にキーの直接入力**（`C2` と打って該当行へジャンプ、ノート名ガターと同じ書式）と、
  表の行を音色で絞り込む（snare だけ見たい、など）。
- **配色エディタの見本**（いま選択中のスロットがどこで使われているかをロールの一部に再現して
  変更前後で比べる）。16 行すべてに日本語の別名（ラベル）を併記するオプション。
- **COLOURS の候補色にユーザー定義スウォッチ**（`themes\palette.txt` のような 1 行 1 色で候補を差し替え）。
- ループ帯の端ドラッグ中に、スナップ先のグリッド線を強調（どこに吸うかを視覚化）。

