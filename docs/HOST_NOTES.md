# ホスト対応メモ（DAW での動かし方）

このプラグインが実装している `clap` 拡張:

| 拡張 | 内容 |
| --- | --- |
| `clap.plugin` | init / activate / start-stop processing / process / reset / get_extension / on_main_thread |
| `clap.audio-ports` | 出力 1 本（main・stereo・`stereo`）＝内蔵ドラム合成のプレビュー |
| `clap.note-ports` | 入力 1・出力 1（`CLAP_NOTE_DIALECT_CLAP` 優先、MIDI も解釈） |
| `clap.params` | 9 パラメータ（すべて automatable、値→テキスト／テキスト→値 対応）: Preview Level / Preview Loop / Notes Out To Host / Snap / Preview Playing / Clip Repeats / **Internal Audio Out**（内蔵音源の出力 On/Off） / **Preview Tempo**（0 = 自動、0 以外 = 固定 BPM） / **Follow Host Transport**（既定 On: DAW の再生で ARRANGE が鳴り、位置が同期する） |
| `clap.state` | バイナリ chunk（magic `EZMV`, **version 15**）: ルートフォルダ・展開状態・アレンジ・ビュー（ペイン寸法／スクロール／窓サイズ）・`audio_out`・`preview_bpm`・`export_folder`・**`follow_host`（DAW 再生追従）**・**`note_map`（ノートマッピング表）**（v14・v13 までの payload もそのまま読める） |
| `clap_host_gui` | あると使う: `request_resize`（右下グリップでの窓リサイズ依頼）・`request_show/hide` |
| `clap.timer-support` | gui 表示中のみ 33 ms で登録（破棄時に解除） |
| `clap.gui` | **win32 埋め込み**（floating も create 可能）。resize 可・hints 提供・scale 対応 |
| host 側で必要な拡張 | `clap.log`（あると詳細ログが出る）・`clap.timer-support`・`clap.params`・`clap.state`・`clap.gui` |

DAW のプロジェクトに保存されない設定（MIDI ライブラリの保存場所・書出し先フォルダ・プレビュー
テンポ・内蔵音源 On/Off）は、ini にも書き出される。読み込み／書き出しの順序は次の通り。

```
読む順（先に読んだファイルが各キーの優先権）
  1. 環境変数 EZMV_SETTINGS が指すファイル（テスト・ポータブル運用用）
  2. %APPDATA%\EZ-MIDIViewer\ez_midiviewer.ini   ← ここに書き戻す
  3. <プラグインと同じフォルダ>\ez_midiviewer.ini      ← 旧来手順・読むだけ

（名前は EZ-MIDIViewer / ベンダー dora3dora / ID `dev.dora3dora.midi-viewer` の 1 通りだけ。
旧名だったフォルダ・ini・`TMTV_*` 環境変数は読まず、コピーもしない）

内容（UTF-8・BOM 無し、手で編集可。ANSI（Shift-JIS）で書かれた旧ファイルも自動判別で読む）
  [paths]   root=...        MIDI ライブラリ
            export=...      合成 .mid の書出し先（空 = %TEMP%\EZ-MIDIViewer）
            user=...        自分の MIDI フォルダ（LIBRARY 下部に枝として並ぶ）。
                            0.15.3 から **1 本につき 1 行**（同じパスを 2 行書いても 1 本）。
                            そのうしろの 1 行で枝の名前を付けられる:
            user_name=...   その `user=` の枝が LIBRARY で読む名前（無し = `USER MIDI <連番>`）
  [preview] bpm=0.0         0.0 = 自動（ホスト／ソースのテンポ）、0 以外 = 固定 BPM
  [audio]   out=1           1 = 内蔵音源を audio-out に出す、0 = 無音
  [look]    scheme=...      配色スキーム名 / kit=... 内蔵キット名（中身は themes\ / synths\ のプリセット）
  [library] fav=<path>      LIBRARY の**お気に入り**（星の付いたパターン 1 個につき 1 行。0.15.0。
                            大文字小文字は区別しない。プロジェクトではなくこの人が何度も使う物なので ini）
            fav_user=<n>=<path>  枝側のお気に入り。`<n>` は `[paths] user=` 行の 1 始まりの番号、
                            <path> はそのフォルダからの相対パス（0.15.3。番号なしの古い行は 1 本目の
                            フォルダのものとして読む）
```

プロジェクト状態（`clap.state`）に保存された値は ini より優先される。書き出しが行われるのは
`BROWSE` / `OUT FOLDER` / `AUDIO OUT` / テンポ操作時と、`clap.state` の save / load 時
（内容が変わっていなければ書き直さない）。ログには `settings read: <path>` と
`settings written: <path>` が出る。

**ini に書かないもの**: `HOST SYNC`（DAW 再生追従）と **NOTE MAP**（ノートマッピング表）は
**プロジェクト状態（`clap.state` v12）にだけ**保存される。音色の割り当てやマッピングは曲ごとに
違うはずなので、別プロジェクトへ引き継ぐと事故になるからだ。新しいプラグインインスタンスでは
`HOST SYNC` は既定 On、マップは空（＝ファイルに書かれたとおりの音階）で始まる。
（0.14.0 で **配色スキーム名と内蔵キット名**は ini にも入る。ini が持つのは名前だけで、
  中身は `themes\<名前>.tmtheme` と `synths\<名前>.tmsynth` のプリセットファイル。
  プロジェクトが別の名前を持っていればそちらが勝つ）

## 1. インストール（REAPER で CLAP が読める設定が前提）

```powershell
.\build.ps1 -Install
# -> %LOCALAPPDATA%\Programs\Common\CLAP\ez_midiviewer.clap
```

**古い名前のプラグインファイルは抜く**: 同じフォルダに `tootrack_midi_viewer.clap`（0.14.8 まで）が
残っていると、DAW のプラグイン一覧に別物として 2 つ並ぶ（ID も `dev.tmtv.midi-viewer` で違う）。
`Remove-Item "$env:LOCALAPPDATA\Programs\Common\CLAP\tootrack_midi_viewer.clap"` で抜く。

手動で置く場合は下記のいずれか（CLAP 標準の検索先）:

- `%LOCALAPPDATA%\Programs\Common\CLAP\`
- `%COMMONPROGRAMFILES%\CLAP\`
- 環境変数 `CLAP_PATH` に `;` 区切りでフォルダを追加（REAPER 等は追加パスとして効く）

DLL 自体が壊れていないかの切り分け:

```powershell
dumpbin /EXPORTS build\bin\ez_midiviewer.clap   # 1 件 "clap_entry" が出れば正常
build\bin\tmharness.exe --gui 6000 build\bin\ez_midiviewer.clap
```

本機の現状メモ: REAPER は `C:\Program Files\REAPER (x64)`（VersionInfo は 6.83）、設定は `%APPDATA%\REAPER`。
`%APPDATA%\REAPER\reaper.ini` に `clap` を含む設定行は無い（＝追加検索パスの保存・再スキャンは GUI 側で行う）。
検索に引っかからないときは Preferences のプラグイン検索パス（追加パス）に上記フォルダを足して再スキャンする。

## 2. トラックへの入れ方（推奨フロー）

1. 音源として 1 トラック作り、その FX（または item FX）として **EZ-MIDIViewer** を挿入。
2. プラグイン画面で **BROWSE** を押し、MIDI ライブラリのルート（例: このリポジトリの `mididata`）を指定。
   既に `EZMV_MIDI_ROOT` や設定 ini の `[paths] root=` を設定済みなら自動。
   **ここで選んだフォルダは ini に保存される**ので、プロジェクトをまたいで次の起動でもそのまま使える。
3. 左の LIBRARY でツリーを開き、ファイルをクリック → 右上 VIEWER にピアノロール（下段のノート一覧は
   0.7.0 で削除済み。ホイール＝スクロール、`Ctrl`+ホイール＝鍵盤ズーム）。
   ダブルクリックで下にクリップとして配置（=ARRANGE）。
   **ファイル行を ARRANGE までドラッグ＆ドロップ**しても配置できる（ドロップした小節位置のスナップ単位）。
   同じドラッグを**プラグインの窓の外＝REAPER の arrange 画面で離すと、その .mid 1 個がトラックに挿入**される
   （CF_HDROP を受け取るホストならどの DAW でも同じ）。
4. **DAW 側で再生すると ARRANGE が鳴る**（`HOST SYNC`、ツールバー 4 行目・既定 On・短縮キー `H`、
   パラメータ **Follow Host Transport** id 9）。ここで `▶` を押す必要は無く、
   **ARRANGE に描かれる再生位置線は DAW の再生位置そのもの**（`song_pos_beats` をそのまま使う）。
   DAW がシークしてもループで戻っても追従し、ARRANGE の末尾より後ろでは無音で待機する
   （再生自体は止めない）。`▶` は同期中でも押せる（押せば停止、DAW が動くと再度追従。0.15.0 で `■` ボタンは
削除され、停止は `▶` の再押下か `S` / `Esc`）。
   この機能を使わない（プラグインはプレビュー専用）場合は `HOST SYNC` を消す。
   - **内蔵音源だけを消す**: ツールバーの `AUDIO OUT`（短縮キー `O`）。OFF でもプレビューは回り続け、
     `NOTES OUT` ON なら note-out はそのまま DAW 側へ流れる。下段の SD3 / EZdrummer と
     二重になりたくないときに使う。この状態は ini とプロジェクト状態の両方に保存される。
   - **テンポを変える**: 2 行目の `- [ 87.0 auto ] + [AUTO]`。`+` / `-`（`Shift` で 10 BPM 刻み）、
     read-out を横へドラッグ（0.4 BPM / px）、テンポ部の上でホイール、短縮キー `,` `.` `<` `>`。
     **read-out をクリック（押して動かさずに離す）と直接入力**になる：数字と `.` を打って `Enter`
     （例 `1 3 7` → 137.0 BPM）、`0` + `Enter` で自動、`Esc` で取り消し、`Backspace` で 1 文字消す。
     固定したテンポはホスト再生中でも優先される（再生位置はホストに追従したまま）。
     `AUTO`（短縮キー `0`）で自動（ホスト or MIDI ファイル自身のテンポ）に戻る。
   - **音階を書き換える（NOTE MAP）**: 左ペイン上部の `NOTE MAP` タブ（ツールバー `MAP`、短縮キー `Y`）。
     「C2 (36) → D2 (38)」のようなルールを表で作り、`+ rule` で追加、行の `-` / `+` で半音
     （`Shift` でオクターブ。左半分＝**もとの音**、右半分＝**置き換えた音**）、行クリックで on/off、
     `x` で削除、`clear` で全消去。ルールは**内蔵音源・note-out・書き出す／ドラッグする .mid のすべて**に
     掛かる（VIEWER のロールはファイルに書かれた位置のまま表示し、情報行に `played through the note map: …`
     が出る）。表はプロジェクト状態にだけ保存され、ini には書かれない。
     **`learn` は押しただけでは行を作らない**（0.15.4）: 押すとボタンが `listening` になり、**入力へ届いた
     最初の音**で行ができてその音が source、次の音が target になる。`learn` を**右クリック**するとメニューが
     出、`multiple learn` を選ぶと**弾くたびに何行でも連続追加**できる（終えるのは `listening` の再押下）。
5. ARRANGE でクリップを並べ替え（ドラッグで移動／右端で長さ／`Del` 削除／`N` で先頭 0 に正規化）、
   **背景をドラッグして矩形選択**（band と交差したクリップがまとめて選択、`Shift`/`Ctrl` で足し算。
   選択されたクリップを掴むと**選択全体が同じだけ動く**）、`- del` / `mute` / `select all` ボタンや
   色パレットで選択単位の変更。`EXPORT`(E)で 1 個の .mid に合成。
   **再生中に操作しても再生位置は飛ばない**（0.15.4）: 選択・`mute`・移動・伸縮・`cut`・削除・undo/redo・
   `vel` ノブ（0.16.1 でツールバー 2 行目右端）・ループ帯の変更は鳴っている内容だけを作り直す。**全部をミュート**しても再生は armed の
   まま（位置はそこで留まり、`mute` をもう一度押すとその拍から鳴り戻る。▶ の押し直しは不要）。
   **ARRANGE の再生中に LIBRARY の行を押すと、そのパターンは VIEWER に表示されるだけ**で、再生対象は
   編曲のまま（ログは `viewer: … is shown while the arrangement plays`）。
   **書き出し先は必ずツールバーの 3 行目に出る**: 未書き出しのうちは `out: <書出しフォルダ>`、
   書き出し後は `→ C:\Users\<you>\AppData\Local\Temp\EZ-MIDIViewer\ez_midiviewer_20261119_015201.mid`
   のように**フルパス**で表示され、次の操作をするまで残る。この read-out をクリックすると
   Explorer がそのファイルを選択した状態で開く。
   `OUT FOLDER` ボタンで書出し先フォルダを自分好みに変えられる（ini に保存され、
   プロジェクトをまたいでも引き継がれる。空にすると `%TEMP%\EZ-MIDIViewer` に戻る）。
   ppq 9600・テンポメタ付き・先頭は最小オフセットに正規化。
6. **DAW へ渡す 3 通り**（並べた複数クリップは 1 個の MIDI データに合成される）:
   1. `DRAG`（`G`）を**押したまま REAPER の arrange まで運んで離す** → トラック上に単一 MIDI item。
      0.9.0 から Explorer がファイルを引くときとまったく同じ経路（`SHCreateDataObject` + `SHDoDragDrop`）を
      最初に試し、通らなければ自前のデータオブジェクト（`CF_HDROP` に加えて `FileGroupDescriptorW` /
      `FileContents` / `CF_UNICODETEXT` / `Preferred DropEffect`）で `DoDragDrop` を実行する。
   2. `COPY`（`C`）→ REAPER 側で **Ctrl+V**。ドラッグが拒否されたときは自動的にこの状態になる
      （`DRAG` を押して動かさずに離した場合もここへ落ちる）。場所だけ指定して貼れる。
   3. `EXPORT`（`E`）で .mid を書き出してから Insert → Import MIDI（どのホストでも確実に効く）。
   合成した .mid を arrange にドロップ（または Import）→
   生成された MIDI item を下段の SD3 / EZdrummer トラックへ送ればそちらの音色で鳴らせる。

**レイアウトの調整**: LIBRARY と VIEWER の間・VIEWER/ARRANGE の間の点線ハンドルを掴んでペイン幅／
ARRANGE 高さを決め、右下隅のナナメ線グリップで窓全体を拡大縮小する（埋め込み時はホストの
`clap_host_gui->request_resize` を経由するので、DAW 側の UI 枠も跟着く）。寸法と窓サイズは
プロジェクト状態（`clap.state` v12）に保存され、ペイン寸法・窓サイズに加えて内蔵音源 On/Off・
プレビューテンポ・書出し先フォルダ・**User MIDI Folder**（0.14.2）・配色スキーム名・キット名は ini にも保存される
（`HOST SYNC` と NOTE MAP、ARRANGE のループ範囲、クリップのノート編集と `vel_scale` はプロジェクトのみ）。

`DRAG`（`G`）/`COPY`（`C`）は同じファイルを渡す 2 本の入口。ホストが OLE ドラッグを受け取れない場合でも
クリップボード経由（DAW 側で Ctrl+V）で同じ場所に挿入でき、それも駄目なら §2 の EXPORT フォールバックを
使う（0.8.0 まで出ていた「the host or the desktop refused the drag」は、この 3 段構えで解消した）。

## 3. 下段の SD3 / EZdrummer を live で鳴らす（note-out）

`NOTES OUT` を ON にすると、プレビュー中のノートが note-out に CLAP note event として出る
（channel 9 / GM パーカッションマップ、key は 21..89 中心）。ホストがこの出力を次の FX へ
結線できる場合は、プラグインを 2 つ重ねずに SD3/EZdrummer を鳴らせる。

- REAPER で結線できない場合（item FX / track FX の構成により異なる）は、
  §2 の 5〜6（EXPORT → MIDI item 化）を使うと確実に動く。
- note-out は自動記録用としても使える（プレビューを自動化に書き出したい場面）。
- 内蔵合成も同時に鳴ると二重になる。SD3 側で鳴らすときは **`AUDIO OUT` を OFF** にする
  （内蔵音源だけが無音になり、プレビュー再生と note-out はそのまま続く）。
  音量だけを落としたい場合は `Preview Level` を下げる手もあるが、`AUDIO OUT` OFF のほうが確実。
- **NOTE MAP は note-out にも効く**: 音源側のキーマップが違う（SD3 のスネア 1 が別キー等）場合は、
  `NOTE MAP` タブで「ライブラリのキー → 音源のパッド」を組めば内蔵音源・note-out・書き出す .mid の
  すべてが同じ割り当てになる（ホスト側にキーアサインを另外付けしなくて済む）。
- **入力に届いたノートも note-out を透過する**（0.14.8）: `NOTES OUT` が点灯している間、このプラグインの
  MIDI 入力に来た note-on / note-off / choke は、**キー・velocity・フレーム位置を変えずそのまま**
  出力へ写る（CLAP note event、channel 9）。DAW の鍵盤をこのプラグインの上へ通すと、**同じ入力で下流の
  SD3 / EZdrummer も鳴る**（従来は内蔵音源と VIEWER の点灯にしか渡していなかった）。
  **NOTE MAP は効かない**（マップするのはこのプラグイン自身が鳴らす音で、鍵盤の透過分はそのまま）。
  `AUDIO OUT` OFF でも透過は続く（内蔵音源が無音になるだけ）。VIEWER 側は 1 秒に 1 回ほど
  `gui: 1 note(s) the host played light their row in the roll (the newest is key 36)` とログへ書く
- **DAW 再生で鳴らす**（`HOST SYNC` ON）と、note-out は ARRANGE のクリップからそのまま出る
  （`▶` を押す必要なし・位置は DAW と同一）。`HOST SYNC` を消せばプレビュー操作専用になる。
- **ARRANGE のループ帯（0.14.0）は内蔵プレビューだけを回す**: ARRANGE ルーラーの帯（ヘッダーの `loop` で on/off）は
  プラグイン自身の再生がその範囲で折り返されるもので、**DAW のループ設定は書き換えない**。
  帯の拍はソングビートなので、`HOST SYNC` ON で DAW が走っていても、その DAW が自分のループを
  組んでいないなら**プラグイン側が再生位置を帯の中へ折り返して**鳴らし続ける
  （＝帯の右端で无声にならない。折り返しは 1 周ごとに `preview loop: the range repeats at beat …` とログに出る）。
  DAW 側でも同じ範囲を反復させたい場合は REAPER の transport ループ（またはアイテムループ）を
  同じ小節に合わせると動きが一致する。

## 4. 確認状況（本マシンでの実測）

| 項目 | tmharness（自作ホスト） | REAPER |
| --- | --- | --- |
| .clap ロード・`clap_entry` | ✅ 自動 | 要目視（インストール後スキャン） |
| 拡張列挙（ports/params/state/timer/gui） | ✅ 自動 | 同上 |
| パラメータ 9 個・テキスト往復（`Auto` ⇄ 0.0 / `On` ⇄ 1.0 / `Off` ⇄ 0.0） | ✅ 自動 | 未確認 |
| process() での音声出力 | ✅ 自動（peak 0.53 / 0.69） | 再生して目視・耳確認 |
| プレビュー時の note-out | ✅ 自動（16 on / 17 off, GM 範囲） | 結線可否のみ確認 |
| sleep 提案（CLAP_PROCESS_SLEEP） | ✅ 自動 | 未確認 |
| state save→load 往復・破損拒否（**v12**、v11〜v4 までの payload も読む） | ✅ 自動（selftest + harness） | プロジェクト保存/再読込で目視 |
| 内蔵音源 On/Off（`AUDIO OUT`） | ✅ 自動（off で peak 0.000000、同じ区間で note-on 7 個／GUI クリックで param 1→0→1） | 耳＋パラメータ automation で確認 |
| プレビューテンポ（固定／自動） | ✅ 自動（60→240 bpm で note-on 密度 3→11、GUI の `-`/`+`/`AUTO` と scrub、ini 保存） | パラメータ automation で確認 |
| **テンポの直接入力**（read-out クリック → `1 3 7` + Enter） | ✅ 自動（パラメータが 137.0 になり、ログに `preview tempo 137.0 bpm fixed`、AUTO で 0 に戻る） | 目視 |
| **DAW 再生で ARRANGE が鳴る／位置同期**（`HOST SYNC`） | ✅ 自動（`[host transport follow]` 13 件: 再生だけで note-on、`Preview Playing` 返送、beat 400 で 0 個、ループ復帰で再開、停止で止まる、switch off で無音） | 目視・耳確認 |
| **ARRANGE のループ範囲で周回する**（`loop` 一本。0.16.0 で `+ loop` / `x loop` は無い） | ✅ 自動（`[arrange loop range]` 20 件: 範囲の往復、プランが帯の中だけのイベントになる、自分のクロックでも DAW のクロックでも折り返す（note-on が止まらない・sleep を提案しない）、折り返しログが帯の端で出る、off にすると全プランに戻る） | 再生して耳確認 |
| **ノートマッピング**（NOTE MAP タブ） | ✅ 自動（selftest の note map 26 件、harness の `[note map through the host]` 7 件: 21..57 → すべて key 21 で受信、消すと戻る。GUI でタブ／`+ rule`／`+`／on-off／`clear`） | 目視 |
| **ARRANGE 矩形選択とグループ移動** | ✅ 自動（背景ドラッグ→`mute` で全部が黙る→掴んで **6 拍右へ運んでから 2 拍右へ戻す**と、全クリップが同じ **+2.00** だけ動く（0.16.5: ポインターどおりに動く。右へ行ったあとも左へ戻せる）→`mute` で復帰） | 実マウスで目視（複数選んで少し右へ引き、そのまま左へ戻して位置が戻ることを確認） |
| **ドラッグ拒否時のクリップボードフォールバック** | ✅ 自動（`DRAG` クリックで refused が出ず `the DRAG icon holds`、`COPY` で `copied to the clipboard:`） | 実マウスで §5 と合わせて確認 |
| **ドラッグ／ペーストが運ぶバイト列**（`CF_HDROP`・`FileGroupDescriptorW`・`FileContents`・`CF_UNICODETEXT`） | ✅ 自動（selftest `[drag + clipboard]` 30 件: 形式登録・HDROP の pFiles/wide/件数/パス・記述子の cItems/名前/サイズ・内容のバイト一致・範囲外と不在は空・無いファイルのドラッグ拒否・クリップボード往復） | 実マウスでは §5 の 1〜3 を確認 |
| 設定 ini への永続化 | ✅ 自動（`EZMV_SETTINGS` で隔離し root/bpm/out 各行を検査、selftest に解析・往復 37 件） | `%APPDATA%\EZ-MIDIViewer\` を目視 |
| ** undo / redo（ARRANGE とノート編集）** | ✅ 自動（`UNDO` `REDO` が 1 グループで `SETTINGS` の左、削除→undo→redo のクリップ数 8→9→8、ノート歩みの `undo: notes stepped by key`、強弱ドラッグの `undo: the velocity of a note`） | 実マウスで「間違えた」とすぐに戻す（`Ctrl`+`Z` はホストがフォーカスを握っていると届かない） |
| **グリッドスナップ（`snap` / `1/8`）** | ✅ 自動（既定 on / 1/8、`→` の歩幅が 0.5 → 0.25 → Off → 0.0625 → `bar` 4.0 → 0.5 とログから読める、v12 で往復） | ロールに引かれるガイド線と、Off のときにノートが中途半端な位置へ行くこと |
| **ノートの上下帯で強弱（カーソルは上下矢印）** | ✅ 自動（ロール内の点探りで `IDC_SIZENS` → 帯を 14 px 上へ → `set to velocity 20 by the band drag`） | 実マウスでノートの先端をつかんで強弱が聴こえること |
| **LIBRARY のお気に入り星と星フィルタ** | ✅ 自動（星クリック → ini に `[library]` / `fav=`、星ボタンで星だけ・その行をクリックするとログが star したファイルを名乗る、un-mark） | 星の並びが次のプロジェクトでも残っていること |
| **ARRANGE の `<<` `<` `▶` `>` `>>`**（0.16.0 の `bar 1` にあたる行） | ✅ 自動（ホイールで運んだ view_beat が `<<` で 0.00 に戻る・クリップ数は不変、`<` / `>` が吸い先 1 歩でカーソルを動かし、`>>` が最後のアイテムのうしろへ、`▶` がこのビューを再生／停止） | 実マウスでスクロール→一発で戻る・再生が止まらないこと |
| **`DRAG` / `COPY` の一時ファイルの削除** | ✅ 自動（`DRAG` の .mid が disk に在る → 次の `COPY` で消える、ログ `previous DRAG / COPY were removed`） | `%TEMP%\EZ-MIDIViewer\` が空になっていくこと（`EXPORT` のフォルダは消えない） |
| **再生中に操作しても再生位置が飛ばない**（0.15.4） | ✅ 自動（GUI: `select all` → `mute` → `mute` の 3 回すべて `preview keeps its head`（再生位置 20.43 → 20.53、開始ビート 20.00 へは戻らない）、`vel` ノブ上下ドラッグ（0.16.1 ではツールバー 2 行目右端）でも同じログ） | 再生しながら操作して耳確認 |
| **全ミュートでも再生は armed のまま**（0.15.4） | ✅ 自動（GUI: mute → mute で note-out が再び流れ始める（7 note-ons）。▶ の押し直しは不要） | `mute` 二回で同じ位置から鳴り戻る |
| **ARRANGE 再生中に LIBRARY の行を押すと VIEWER 表示だけ**（0.15.4） | ✅ 自動（GUI: ログ `preview stays the arrangement`、最後の `preview plan:` 行は `(source 2`、Preview Playing は On のまま） | 目視・耳確認 |
| **NOTE MAP `learn` は音を検出してから行を作る／`multiple learn`**（0.15.4） | ✅ 自動（GUI: `learn` 押下でルール数不変 → note-on で +1 → 右クリックメニュー → `multiple learn` で 2 組を弾くと +2、`listening` 再押下でそれ以降 +0） | 鍵盤を弾いて目視 |
| **プリセットの `x` は最初に聞く（OK / Cancel）**（0.16.1） | ✅ 自動（GUI: NOTE MAP・`SYNTH` キット・COLOUR スキームの 3 種類で、`x` 押下後 `gui: the window asks before the … preset "…" is removed` 出てファイルは残る → `Cancel`／パネル外クリック／`Esc` で取り消し（`… was cancelled`）→ `OK` だけがファイルを消す。`OK` の左に `Cancel`、両方パネルの内側。`SETTINGS` 5 行目の `ask first` / `at once` で ini の `confirm_delete=` が 0 ⇄ 1） | 実マウスで `Cancel` が同じ場所へ戻ること・`at once` にすると一発で消えること |
| **MIDI 出力のノブ（`Global vel`）**（0.16.1。`vel` は VIEWER 右下からツールバー 2 行目右端へ。**`pan` ノブは 0.16.5 で削除**） | ✅ 自動（GUI: **x100% が既定**で ini の `[midi] vel=1.000`、上限 **x400%**・下限 **x0%**、1% 目盛と `Shift` 1/4、x100% がディテント（VIEWER の `Clip vel` と同じ範囲・同じ動き）。2 行目の帯は 1 個のノブ分（142 pt）になり、`Global vel` を回しても ini の `[midi] pan=` の値は動かない。パンについて plugin は何も送らない: merged .mid へ CC10 が **0 個**、note-out にも CC10 は出ない（0.16.5 の検査）。`pan` の CC10 を SMF で往復する selftest は core 側の話として残る） | 実マウスで音の強弱が変わって聴こえること・ステレオ幅はキットのままだこと・DAW 側のチャンネル 10 の pan が変わらないこと |
| Export 先のフルパス表示 | ✅ 自動（ログの `export destination` がドライブ名付き完全パス） | 3 行目の read-out を目視・クリックで Explorer |
| gui 埋め込み（win32・scale 1.25・resize） | ✅ 自動 + スナップショット 2 枚 | 目視（DPI 環境で確認） |
| キーボード操作（filter→選択→配置→EXPORT） | ✅ 自動 | 目視 |
| LIBRARY→ARRANGE へのドロップ配置 | ✅ 自動（疑似ドロップ: clip 5→6） | 実マウスで目視（同じ受け口） |
| ツリーの行→ARRANGE へのドラッグ配置 | ✅ 自動（6→7、OLE 経由なし） | 目視 |
| VIEWER のロール→ARRANGE へのドラッグ配置 | ✅ 自動（7→8） | 目視 |
| `+ place` ボタンでの配置（クリックのみ） | ✅ 自動（8→9） | 目視 |
| クリップのドラッグ移動／右端での伸縮 | ✅ 自動（beat 0→4、4.00→8.00） | 目視 |
| クリップをクリックして `- del` での削除（キーなし。0.16.0 で × は描かない） | ✅ 自動（9→8） | 目視 |
| `- del` / `mute` / `select all` ボタン | ✅ 自動（8 個ミュート→復旧→8 個削除） | 目視 |
| ホストがマウスキャプチャを奪ってもドラッグ継続 | ✅ 自動（beat 4→8） | 目視 |
| LIBRARY／VIEWER へのドロップでファイルを開く | ✅ 自動 | 同上 |
| このウィンドウの `IDropTarget` 登録 | ✅ 自動（`gui: this window accepts file drops`） | 同上 |
| ペイン仕切り（左右・上下）の向きと量 | ✅ 自動（260→220→260 / 340→380） | 目視 |
| 右下グリップ→`clap_host_gui->request_resize` | ✅ 自動（12 requests, 1200x760→1300x835） | 目視（DAW 側枠が跟着うか） |
| リサイズ後の全面描画（黒領域ゼロ） | ✅ 自動（black share 0.000） | 目視 |
| VIEWER のピアノロール ズーム＋スクロール | ✅ 自動（offset 160 px） | 目視 |
| OLE ドラッグ（CF_HDROP）で DAW へ 1 個の .mid | 送出側は実装・受け口も自動検証。実マウスでのドロップは下記 §5 | Explorer / arrange へ実ドロップして確認 |
| 1673 ファイル / 2077 ノードの走査 | ✅ 自動（約 1 秒・UI 停止なし） | 目視 |

harness のログはそのまま期待値の証拠になる:

```powershell
build\bin\tmharness.exe --gui 12000 --keys --size 1200 760 `
  --shot build\bin\harness_shot.bmp --mididata mididata build\bin\ez_midiviewer.clap
# ... 272 checks passed, 0 failed（GUI 側）
#     [drag + resize] の 26 件が 0.7.0 / 0.7.1 の修正に対応する自動検証。
#     0.8.0 で新規 33 件（AUDIO OUT・プレビューテンポ・設定 ini・書き出し先フルパス）、
#     0.9.0 で新規 41 件（HOST SYNC クリック・テンポ直接入力・矩形選択とグループ移動・
#     NOTE MAP タブでのルール編集・DRAG/COPY のクリップボードフォールバック）、
#     0.10.0 で新規 26 件（NOTE MAP の複数ルール・キー直接入力・プリセット保存/読出し/削除、
#     SETTINGS ポップアップ（パスのテキストボックス・`Esc` 取り消し・背後のペイン遮断））、
#     0.11.0 で新規 26 件（`cut` による分離と左右の合計、左端ハンドルでループ（offset が負）、
#     VIEWER のノート編集（+ note → 矢印で移動 → 矩形選択 → x note、ディスク上の .mid は無変更）、
#     ノート名クリック＝選択＋試聴（note-on 1 個と audio peak）、二軸ズームとパン）、
#     0.12.0 で GUI +9 件（編集は ARRANGE のアイテム専用であること：アイテムが自分専用コピーをもらう、
#     同じファイルの別アイテムは 55 枚から始まる、プロジェクト再読込で編集は消える、
#     それでも EXPORT した .mid は編集後のノートを持つ（16 枚 → 31 枚））、
#     0.12.1 で GUI +6 件（VIEWER が ARRANGE の選択を表示する：アイテムを 1 個選ぶとログに
#     `the viewer shows arrange item 10 of …: window 0.00 .. 12.00 beats, notes 40 (its own, in
#     memory)`（ファイルは 55 枚）、ライブラリの行をクリックすると `the viewer shows the library
#     file` に戻る、`+ copy` で同じ長さ・同じ offset のコピーが増える）が加わった。
#     0.13.0 で GUI +9 件（▶ は最後に触ったエリアの内容を鳴らす: LIBRARY 行クリック後は
#     `preview plan: … (source 1, starts at beat 0.00)`、ARRANGE ルーラークリック後は
#     `(source 2, starts at beat 20.00)` = **ARRANGE カーソルから再生開始**、
#     `+ place` / `+ copy` を ARRANGE ヘッダー左端でクリック、ノート移動（`↑`）で移動先の音が
#     peek される、ノート名ガターをドラッグして通過行が順に鳴る（10 行）、
#     `↕+` / `↕-` ボタンで鍵盤行がズームされる）が加わった。
build\bin\tmharness.exe --mididata mididata build\bin\ez_midiviewer.clap
# ... 108 checks passed, 0 failed（GUI なし。ここへ [host transport follow] 13 件と
#     [note map through the host] 7 件が入った。0.13.0 で `Internal Audio Out` の
#     **宣言既定値が Off** であることと、新しい project state が audio_out=false を
#     要求することも確認している）
.\build.ps1 -Test
# ... tmselftest: 559 checks passed, 0 failed（[note map] とプリセットファイル、
#     [drag + clipboard]、状態 v10 往復（v9 / v8 / v7 / v6 / v5 / v4 の payload も読める。
#     v8 のノート列エントリは読み捨てられる）、[clip note data]（アイテム専用のノートが
#     互いに独立でプロジェクトに載らないこと、`addClipLike` のコピーが同じウィンドウを再生し
#     かつ別コピーであること）、クリップの分離（split）と左右端の伸縮でのソース折り返し、
#     **右端をソース長まで伸ばしたクリップが 3 回分マージされる（trim only なら 1 回、
#     描画も同じヒット数）**、設定 ini の **[general] version** 行（旧 ini の out=1 は
#     既定であって選択ではないと扱う）、ノートの音楽長を検証）
build\bin\tmharness.exe --gui 12000 --keys --size 1200 760 `
  --shot build\bin\harness_shot.bmp --mididata mididata build\bin\ez_midiviewer.clap --verbose
#     プラグイン側のログ（"gui: this window accepts file drops" 等）も見える

.\tools\shot2png.ps1 build\bin\harness_shot.bmp          # PNG で目視
.\tools\shot2png.ps1 build\bin\harness_shot_resized.bmp  # リサイズ後の撮影（黒領域は無しの筈）
.\tools\shotbounds.ps1 build\bin\harness_shot_resized.bmp
```

> 0.14.6 現在の総数: `tmselftest` **712 件**、`tmharness`（GUI なし）**133 件**、
> `tmharness --gui` **499 件**。プロジェクト状態は **v11**（末尾に User MIDI Folder のパス 1 本と、
> 音色ごとの成形 `DrumShape`。v10 / v9 / … の payload もそのまま読める）。上記の節の数値は各リリース
> 時点のもので、古い行はそのままとどめてある。
> ⚠ スクリーンショットを見る検査（色数・黒領域・差分の 7 件）は、このウィンドウが **Direct2D の
> スワップチェーン**で描かれているため、セッションの画面がロックされていると `PrintWindow` が全面白を
> 返して落ちる（GDI の窓は正常に捕れる。0.14.2 以前の DLL でも同じ白になる＝環境側）。
> 0.14.3 の `captureWindow` は、単色しか返さなかったときに**その矩形に本当にその窓が映っているかを
> 確認したうえで**画面から読み直す（別ウィンドウが重なっているときは読み直さない）。
> ログ側（`gui: render target …`, `gui: nothing to paint with yet …`, `gui: the drawing was refused …`）
> で描画が走っているかを確認し、ロックを解いて実行し直すと 0 failed になる。

`gui: pressed <要素>` は、クリックが意図した control に当たっているかを見る一番安い方法です
（要素名は `src/gui/gui_input.cpp` の `kElemNames` に全種類あります: clip / clip edge /
clip left edge / cut / note / key row / x note / + note / zoom - / zoom + / zoom fit /
roll hscroll / edit clip / map row / map src key / settings ... ／ 0.14.0 で加ったもの:
**loop on/off・loop from selection・loop clear・loop range・loop left end・loop right end**（ARRANGE のループ帯）、
**synth settings・synth gain・synth knob・map a key・standard kit・synth key row・unmap key・key -/+・
sound -/+・level -/+・synth preset ...**（`SYNTH` ポップアップ）、**velocity knob**（VIEWER の右下。0.16.1 で廃止）、
**scheme name・scheme save・colour editor・colour chip・colour -/+・scheme preset ...**（配色）。
0.14.2 で加ったもの: **library menu・library menu item**（LIBRARY の .mid 行の右クリックメニュー）、
**user midi path・user midi browse**（`SETTINGS` 3 行目）。
0.15.3 で一覧になったもの: **user midi add・user midi row name・user midi row x・
user midi row show・user midi list scroll**（`SETTINGS` 3 行目のしたの一覧。バーは掴んで運べる。
一覧の行の**パスは押せない**＝そこで直さず `x` と `ADD` で差し替える。**一覧を空にする `NONE` は 0.15.3 で廃した**）。
0.15.3 からポップアップの横幅は **930 pt**（`kSetW`、これまで 620 pt）で、窓が狭いときは窓に合わせて縮む。
`gui: pressed library menu item at x,y` が出ればメニューの行に当たっていて、
`pressed library menu` だけなら外側をクリックした（＝メニューを閉じた）という意味。
ラベルと要素名が違うものがあります（画面のラベルは 0.14.0 で `- del` / `select all`、0.16.0 で `/ split` に変わったが、
ログの要素名は昔の `x remove` / `cut` / `all` のまま）。ログで当たりを確認するときはこの対応で見てください。
0.16.0 の ARRANGE ヘッダー左端（`<<` `<` `▶` `>` `>>` `loop`）は、ログへ `back to start` / `cursor step back` /
`arrange play` / `cursor step on` / `goto end` / `loop on/off` として出ます。
0.16.1 で加った要素名: **velocity out knob・pan out knob**（ツールバー 2 行目の右端の 2 つまみ。
読み取り `Global vel x100%` / `pan x100%` も同じ要素として押せるので、`pressed velocity out knob` はノブの文字列部分でも出ます）、
**0.16.5 で `pan out knob` は無くなった**（ツールバー 2 行目の帯は `Global vel` 1 個ぶん、142 pt。VIEWER ロールの下にあった
`pan knob` も同じ削除で、ここの読み取りは `Clip vel x100%` だけ）。ログの要素名を探すと、消えたノブの行は
1 件も出ないはずです（検査は「that row wears one dial's band now」・「and over the one dial the VIEWER keeps
under its roll」で代用）。
**ask-first switch**（`SETTINGS` 5 行目の `ask first` / `at once`）、
**ask panel・ask backdrop・ask OK・ask Cancel**（プリセット削除の確認。`ask OK` だけがファイルを消し、
`ask Cancel` と `ask backdrop`（パネルの外）は取り消し、`ask panel`（質問の本体）は何もしない）。
確認が立ったときは `gui: the window asks before the <note map / kit / colour scheme> preset "<名前>" is removed`、
取り消しは `gui: removing the … preset "<名前>" was cancelled`、
確認 Off（`at once`）のときの削除は `gui: the … preset "<名前>" is removed without asking (the settings row switched the question off)`。

### 4.1 ノート編集・カット・左端ループ・VIEWER の表示対象（0.11.0 で追加、0.12.0 でアイテム専用のメモリデータに、0.12.1 で VIEWER が選択を追う）

キーボードがこの窓まで届くホストならショートカットが近道ですが、**届かない前提**で
すべての操作に画面側のボタン・ドラッグが用意されています。

| 操作 | マウス（どの DAW でも確実に効く） | キーボード |
| --- | --- | --- |
| **VIEWER にアイテムの内容を出す** | **ARRANGE でアイテムを 1 個クリック**（そのアイテムが鳴らすノート＝編集済みならアイテム専用のノートと、鳴らすウィンドウだけが出る。ヘッダーに `arrange item at beat 11.00 - its own notes, in memory`） | `↑/↓` 等で選択が移れば追従（最後に触ったペインが ARRANGE のとき） |
| 表示をライブラリのファイルに戻す | LIBRARY のファイル行をクリック | ツリー移動（最後に触ったペインが LIBRARY のとき） |
| 見えているアイテムのコピーを置く | **ARRANGE ヘッダー左端の `+ copy`**（アイテムを 1 個表示しているとき。`+ place` はライブラリファイル表示中に押すボタン） | `A` |
| ノート編集の開始／終了 | VIEWER ヘッダーの `edit` ⇄ `done` | `T` |
| 配置済みアイテムのノートを編集 | **ARRANGE のアイテムをダブルクリック**（そのアイテムが自分専用のノート列を開く。ロールはそのアイテムが鳴らすウィンドウだけ出し、境界が琥珀色の縦線。同じ場所をクリックし直すと終了） | - |
| ノート選択 | クリック／`Ctrl` クリック（足し算）・背景ドラッグで矩形・**左端のノート名クリックでそのキー全部** | `Ctrl+A` |
| ノートの移動 | ノートをドラッグ（ロールが見せるグリッドにスナップ、`Shift` で自由） | `←/→` ＝拍、`↑/↓` ＝半音、`Ctrl`+`↑/↓` ＝オクターブ |
| ノートの長さ | ノートの右端を掴んでドラッグ | - |
| ノートの追加 | ロール上のダブルクリック、ヘッダーの `+ note` | `U` |
| ノートの削除 | ヘッダーの `x note` | `X` / `Del`（最後に触ったペインに対して効く） |
| **ノートの試聴** | **左端のノート名クリック**（選択も同時に入り、该行がしばらく点灯） | - |
| ロールのズーム | ヘッダーの `-` / `+` / `↕-` / `↕+` / `fit`、`Ctrl`+ホイール＝拍方向、`Alt`+ホイール／`Ctrl`+`Shift`+ホイール＝鍵盤方向（0.14.0 で**鍵盤行は 0.6〜72 px**、`↕-` を押し続けると 128 鍵＝キット全体が見える） | - |
| ロールのスクロール | ホイール（鍵盤方向）、`Shift`+ホイール（拍方向）、バーを掴む | `←/→`（編集モードでないとき） |
| クリップの分離 | ARRANGE ヘッダー左寄りの **`/ split`**（0.15.4 まで `/ cut`。insert マーカー位置。マーカーはルーラークリックで置く） | `J` |
| クリップを左へ伸ばす＝ループ | **クリップ左端の斜線ハンドル**をドラッグ（右端は動かない） | - |
| ミュート | ARRANGE ヘッダーの `mute`（クリップのダブルクリックでは切り替わらない） | `M` |

- **VIEWER が見ているもの**: ARRANGE で**1 個だけ**選んだアイテム（そのアイテムが実際に鳴らすノートと、
  そのウィンドウだけ）。LIBRARY の行を選ぶとファイル表示に戻る、という**最後に触ったペインが優先**のルール。
  ARRANGE のヘッダーボタン（`- del` / `/ split` / `select all` / `mute`。0.13.0 までは `remove` / `cut` / `all`、
  0.15.4 までラベルは `/ cut`）を
  押したときも ARRANGE 側を追う。
  複数選択（`all`・矩形）中は 1 個に絞れていないので VIEWER はライブラリのファイルを出す。
- 表示対象が切り替わったことはログに出る（DAW でクリックが届いているか、何が見えているかの切り分け）:
  `gui: the viewer shows arrange item 10 of <file>: window 0.00 .. 12.00 beats, notes 40 (its own, in memory)`
  / `gui: the viewer shows the library file <file> (read-only)`
- **ライブラリの .mid ファイルは読み取り専用**：このプラグインは盤上のファイルへ書き戻さない
  （書くとすれば `EXPORT`／`DRAG`／`COPY` が合成先フォルダへ 1 個出すだけ）。
- ノート編集は**ARRANGE に配置したアイテムにだけ**載り、しかも**メモリ上のみ**
  （`clap.state` **v10** にはノート列は入らない。0.11.0 まであったファイル単位の `note_edits` は
   v9 で廃止＝古い payload から読み捨て）。
  DAW がプロジェクトを保存・再読込すると、アイテムはライブラリのノートを再生し直す。
- 編集は**そのアイテム専用**：同じライブラリファイルから作った他のアイテムは影響されない
  （編集した瞬間に private copy をそのアイテムがもらう）。`cut` で分離した 2 個も別コピーを持つ。
- 編集を外に残す方法が `EXPORT` / `DRAG` / `COPY`。合成 .mid には編集後のノートが書かれる
  （`tmharness` が「編集済み 16 枚 ↔ プロジェクト再読込後 31 枚」として検証）。
- 編集をなかったことにしたいときは、アイテムのノートをファイルと同値に戻す（private copy は自動で
  破棄される）、または `resetClipNotes`（ホスト側のリセット）を使う。
- 編集内容はプレビュー音・note-out・VIEWER のロールに即反映される。VIEWER の情報行には編集後の
  ノート数が、NOTE MAP を使っている場合は「played through the note map: …」の行も出る。
- `cut` は分離条件（マーカーがそのクリップの内側にあること）を満たさないときグレーアウトし、
  状態行に理由が出ます。分離した 2 個を並べると中身は分離前と同一です
  （右半分は `src_offset` が進むので、パターンの続きがそのまま乗ります）。
- 左端ハンドルで伸ばした長さがソースを超えると、**折り返して繰り返し**再生されます
  （`repeats on` のとき。OFF にすると折り返さずに無音の余地になる）。
  バッジに `x1.17` のような倍率が出て、折り返し中のクリップだと分かるようになっています。

### 4.2 0.13.0 で変わった操作（DAW での体感）

- **▶（再生ボタン）＝最後に触ったエリアの内容**
  - ARRANGE のルーラー／背景／クリップを触ったあとに `▶` → **ARRANGE 全体**が鳴る。
    開始位置は**insert マーカー（ARRANGE のカーソル）**。ルーラーをクリックして位置を決めてから `▶`。
  - LIBRARY の行をクリック（またはツリーで `↑`/`↓`）したあとに `▶` → **そのライブラリファイル**が鳴る。
  - ツールバー 3 行目の read-out に `[arrange] Arrangement (5 clips)` / `[file] Variation_01` と出る。
    プラグインのログにも `preview plan: … (source 1|2, starts at beat N)` が出る（DAW のログ切り分けに使える）。
- **VIEWER のノート名欄をドラッグ**（押したまま上下）→ 通過した行の音が順に鳴る。
  押した瞬間はその行のノートが全部選択されるので、`x note` などでまとめて消す操作にもつながる。
- **ノートを動かすと移動先の音が鳴る**（ドラッグでも `↑`/`↓` でも）。“その打点をあのドラムに置いたら？”
  をその場で確認できる。AUDIO OUT が Off でも note-out が ON なら DAW 側の楽器で鳴る。
- **VIEWER の縦ズーム**: ヘッダーの **`↕-` / `↕+`**、または **`Alt`+ホイール**（`Ctrl`+`Shift`+ホイールも可）。
  ホイールだけなら鍵盤方向のパン。`fit` で両軸とも収まる。
- **ARRANGE でアイテムを伸ばすとリピート**: 右端ハンドルをソース長まで引いても中身は空白にならない
  （同じパターンが敷かれ、再生・EXPORT でも同じ）。倍率バッジが `x1.50` のように出る。
  `repeats off`（パラメータ `Clip Repeats`）にすると折り返さない。
- **`+ place` / `+ copy` は ARRANGE ヘッダー左端**（VIEWER ヘッダーからは無くなった）。
  `+ place` = VIEWER に出ているライブラリファイルを配置、`+ copy` = VIEWER に出ている
  ARRANGE アイテムのコピーを配置（グレーアウトされていれば、その内容は配置できないということ）。
- **`AUDIO OUT` の既定は Off**。立ち上げてすぐはプラグインの audio-out は無音で、note-out だけ流れる。
  内蔵音源を聴きたいときは `AUDIO OUT` を押す（短縮キー `O`）。この選択は ini に残る。
  新フォルダの ini に**古いビルドが書いた `out=1`** がある場合、
  それは「既定だから書かれた値」なので無視され、ログに
  `settings: an older ini asks for the built-in synth (out=1) - that was the old default, so the new one (off) wins`
  が出る。以後このファイルは `[general] version=2` を持つようになり、`out=` の値はそのまま尊重される。

### 4.3 0.14.0 で変わった操作（DAW での体感）

- **ARRANGE のルーラーにループ帯**（DAW のループ帯と同じ形）: **中央を掴んで移動**、**両端の小さな
  取っ手を掴んで伸縮**（外側へも広げられる、グリッドに吸う、`Shift` で吸わない）。ヘッダーの
  **`loop`** 一本（範囲がなければ**選択中クリップの範囲を取って on**、あれば on/off。0.16.0 で `+ loop` / `x loop` は
  廃止＝範囲を消すのは帯の端をスナップより内側へ引くドラッグ）。
  on のあいだは `▶` の内蔵プレビューが帯の右端で左端へ戻る。**どちらのクロックで走っていても同じ**で、
  `HOST SYNC` ON の DAW 再生でも、DAW が自分のループを組んでいなければプラグインが再生位置を帯の中へ
  折り返して鳴らし続ける（0.14.0 で修正: これまでは帯の右端でノートが尽きて无声になっていた）。
  **DAW のループ設定そのものは書き換えない**ので、DAW 側にも同じ範囲を指定すれば両方の動きが一致する
  （帯の拍＝ソングビート）。
  範囲はプロジェクトに載る（`clap.state` v10 の `loop_start_beat` / `loop_end_beat` / `loop_active`）。
- **ツールバー**: `MAP` ボタンは廃止（左ペインの `NOTE MAP` タブと同じ）。**`SETTINGS` は 1 行目の末尾**。
  1 行目のグループは背後に淡い帯＋広い余白＋仕切り線なので、グループの切れ目がはっきり見える。
  2 行目には `AUDIO OUT` の隣に**出力 gain のノブ**（上下ドラッグ、`100%` 表示）と **`SYNTH`** が増えた。
  ノブは 0% にすると内蔵音源は無音（note-out はそのまま）、200% まで。この gain は**パラメータではない**
  （ホストの自動化では動かない。自動化したいときは `Preview Level` を使う）。
- **ARRANGE ヘッダーのボタンは左端 1 列・3 グループ**（0.16.0）:
  `<<` / `<` / `▶` / `>` / `>>` / `loop` │ `+ place` / `+ copy` / `- del` / `/ split` / `mute` │ `select all` │ `snap …`。
  ラベルは `remove`→`- del`、`all`→`select all`、`cut`→`/ cut`（0.14.0）→**`/ split`**（0.16.0）、`bar 1`→**`<<`**。
  **押せるボタンは縁取り＋明るいラベル、押せないボタンは縁が取れて枠内が背景より沈む**（例: 選択が無ければ
  `- del` は沈む。VIEWER にものがないと `+ place` は沈む）。
- **`SYNTH` ポップアップ（`SYNTH` ボタン／短縮キー `K`）**: 内蔵音源の**どのノートを鳴らすか**を 128 鍵ぶん
  1 行ずつ並べた表（ホイールでスクロール）。`map a key` で空鍵を追加、`<` `>` で音色、`-` `+`（鍵欄）で
  キーを半音移動（`Shift`=オクターブ、移動先が埋まっていれば拒否）、`-` `+`（level 欄）でその鍵のレベル、
  `x` で無音。ノブは **出力 gain / pitch / length / brightness**。キットは `save` で名前を付けて
  `%APPDATA%\EZ-MIDIViewer\synths\<名前>.tmsynth` に保存、一覧クリックまたは名前の `Enter` で呼び出し、
  `x` で削除、`standard kit` で初期キットへ戻る。**キットの中身はプロジェクトに載る**（v10）ので、
  共有する .clap / proj に音が乗る。ini には名前だけが残る（次の新規インスタンスの既定）。
- **VIEWER の `Clip vel x100%` ノブ**（VIEWER 右下、ロールの下）: **いま VIEWER に出ている ARRANGE アイテム 1 個だけ**の
  ベロシティを倍率で変える（上下ドラッグ、1% 刻み、x100% がファイルどおりでディテント、上限 x400%・下限 x0%＝
  ツールバーの `Global vel` と同じ範囲・同じ動き）。プレビュー・note-out・
  `EXPORT`／`DRAG`／`COPY` すべてに反映され、同じライブラリファイルの他のアイテムは影響を受けない。
  VIEWER が**ライブラリのファイル**を見せているあいだは効かない（読み取り専用）。倍率はプロジェクトに載る
  （`vel_scale` が 1.0 以外のクリップだけ保存）。
- **VIEWER の縦ズームが大きく**: `↕-` を押し続けるとそのパターンの音域を越えて **128 鍵＝キット全体**が見える
  まで引ける（行は 0.6 px まで潰れる）。`↕+` は 1 行 72 px まで。`fit` でそのファイルの音域に戻る。
- **マウスカーソルが操作を宣言**: 編集中のロールで**ノートの上＝十字**、**ノートの右端＝左右の矢印**、
  **ノート名＝上下の矢印**、**ノブ＝上下の矢印**、**ループ帯＝四方向／両端＝左右**、**押せるボタン＝ハンド**。
  DAW がキーボード焦点を握っていても、これらのドラッグだけで編集が完結する（0.13.0 までは矢印カーソルだけで、
  何が掴めるか分かりにくかった）。
- **画面の配色が設定になった**: `SETTINGS` の 3 行目 `COLOUR SCHEME`。`colours...` でエディタが開き、
  16 のスロット（background / pane / header / separator / label / secondary / accent / playing / warning /
  piano roll / ruler / read-out box / button / button on / button outline / button off）を
  チップクリック（候補巡回）・スウォッチ・`-` `+`（明暗）で変えられる。名前の保存は
  `%APPDATA%\EZ-MIDIViewer\themes\<名前>.tmtheme`（プレーンテキスト、`bg=23262e` のような 16 進）。
  **初期配色は `Default` として登録済み**（`Default` ボタンでいつでも戻る）。プロジェクトが載るのは
  **名前だけ**なので、色の中身は 1 ファイル（ユーザーごとに同じフォルダ）。ini にも名前が残る。
  配色のおかしさはログで追える: `gui: colour <slot> set to <rrggbb> (a click cycles the candidates of
  that slot)` / `gui: colour <slot> stepped to <rrggbb>` / `gui: the colour scheme "<name>" was pulled in` /
  `settings: the colour scheme in use is "<name>"`。

### 4.4 0.14.8 で変わった操作（DAW での体感）

- **LIBRARY: 説明テキストを書かない行は空行で出る**。`<sort key>@<description>` の説明が
  `-` / `_` / 空白だけのフォルダ（実データでは `00005@MUSIC_CITY_USA\102@_`）は、
  **行に何も表示しない**（従来は並び用の番号 `102` を代わりに出していた）。
  行はそのまま残るので、三角で開け・filter 欄に `102` と入れれば届く。
  右クリックメニューや状態行のような「言葉で名前を出す場所」では `(no description: 102)` と書く
- **SYNTH ポップアップに `clear map`**: 表（どの鍵が何を鳴らすか）を**一度に空にする**。
  4 つのノブと音色ごとの成形（the shape of …）はそのまま残るので、
  音を作った状態で「何を鳴らすか」だけを最初から組み直せる。戻すのは `standard kit`
- **SYNTH の表にスクロールバー**: 128 鍵はポップアップに収まらないため、行の右にバーが出ます
  （**つまみ**を上下へ運べる／トラックの好きな位置をクリックで跳べる）。ホイールも従来どおり。
  離した位置は状態行とログに出る（`gui: the synth key list stands at row 63 of 128`）
- **SYNTH の値は数値部分をつかんでも変えられる**: ノブ 4 個の読み取り（`100%` / `x1.00`）、
  音色ごとの成形 8 個（`gain 1.00` など）、表の level（`0.90`）を**上下ドラッグ**で直接。
  `-` `+` のステップ刻みではなく範囲を 160 点（level は 100 点）で割った量なので、
  大きく寄せる・端できっちり 0 / 1 に吸わせることができます。
  **押して動かさなければ従来のクリックのまま**（`source` の数値なら材料の巡回、level の数値なら行の選択）
- **DAW の鍵盤が下流の音源を鳴らす**: §3 のとおり、`NOTES OUT` が点灯中は**入力に届いたノートも
  note-out を透過**します。このプラグインを FX として鍵盤の下に置くと、同じノートで
  SD3 / EZdrummer 側も鳴ります（内蔵音源を鳴らしたくないときは `AUDIO OUT` を OFF）



## 5. ドラッグ＆ドロップの実機確認（手動）

自動検証は「窓の中に落ちたあとの処理」まで済ませている（疑似ドロップフック＋実在のマウスメッセージ送付）。
実マウスでしか確認できないのは、窓の**外**へ離したときに DAW がそれを受け取るか、という点だけ。

0.7.1 以降、窓**内**のドラッグ（LIBRARY→ARRANGE、VIEWER ロール→ARRANGE）は OLE を使わず、
当方がマウスを追いかけて自前で運ぶ。ホストが OLE ドラッグを横取りしても壊れない。
**0.14.4 から、DRAG アイコンのドラッグはドラッグ閾値（`SM_CXDRAG`）を越えた瞬間に OLE へ引き渡す**
（以前はポインターが自窓の外へ出るまで待っていた。ホストがマウスキャプチャを奪うと move が届かず
OLE が始まらないことがあったため）。窓の中で始まるドラッグ（ツリー→ARRANGE など）は従来どおり
自前で運び、**窓の外でボタンを離したときにだけ**同じファイルを OLE で手渡す（`handOffFile`）。
**0.14.5 からは、OLE のループがこのホストで動かない場合もプラグインがジェスチャを運び続ける**:
ボタンが押されているあいだは `_drag_manual` に切り替わって追従し、離した窓の `IDropTarget` へ
`DragEnter` / `DragOver` / `Drop` を直接呼ぶ（`dropFileOnWindow`。同じプロセスの窓だけが対象、
別のプロセスの窓はクリップボードへ回る）。

1. **LIBRARY → ARRANGE（このプラグインの中）**
   ツリーの .mid 行を少し動かす（Windows のドラッグ閾値 `SM_CXDRAG` を越えるとドラッグが始まり、
   ARRANGE 全体がハイライトされて配置予定のクリップ輪郭と「beat N.NN」が出る）→ 離すとそこにクリップが増える。
   `Shift` を押しながらだとスナップ off で自由な位置に落ちる。
   ドラッグが使えるか不安なときは **VIEWER ヘッダーの `+ place`**（選択中ファイルを insert 位置に置く）を使うと
   クリック 1 回で確定できる。
2. **LIBRARY → DAW**
   同じドラッグをプラグインの窓の外（REAPER の arrange 上、既存トラックの該当小節）で離す
   → トラック上に単一 MIDI item ができる（ホスト側は CF_HDROP の 1 ファイルとして受け取る）。
   レイヤー構成（track FX / item FX）によってドロップ先が変わるので、item FX として入れている場合は
   そのトラックの lanes 上に落とすと良い。
3. **ARRANGE まとめ出し（複数クリップ → 1 個の MIDI）**
   ツールバーの `DRAG`（`G`）を**押したまま**マウスを動かし、REAPER のトラック上で離す
   （`SM_CXDRAG` を越えた瞬間に OLE が引き継ぐ。押して動かさずに離すとクリップボードへ移り、
   「押したまま運べ」か「Ctrl+V するか」を状態行が案内する）。
   合成済みの一時 .mid が選択中クリップ（選択が無ければ全クリップ）から作られ、
   **受け取る側が読む形式**（`CF_HDROP`、`FileGroupDescriptorW`＋`FileContents`、`CF_UNICODETEXT`、
   `Preferred DropEffect`）が並んでいる。REAPER の track FX として入れている場合はそのトラックの
   lanes 上に落とすと良い。
   同じファイルをクリップボードへ置くだけのが `COPY`（`C`）で、DAW 側で Ctrl+V すれば
   ドロップと同じ場所に挿入される（ドラッグが拒否されたときは自動的にここへ落ち、
   状態行とログに理由が残る）。
4. **外部 → プラグイン**
   エクスプローラから .mid をこのウィンドウへドロップすると、ARRANGE 上なら配置、
   LIBRARY／VIEWER 上なら開く。`.mid` 以外は拒否される（カーソルが禁止マークになる）。
   パスでなく**中身だけで渡す**ドラッグ（`FileContents`／テキストのパス列）も一時ファイルに
   展開して同じように受け取る。
5. **ARRANGE のアイテム操作（移動・伸縮・削除・矩形選択）**
   クリップ本体ドラッグ＝移動、右端 9px＝長さ、クリップをクリックして `- del`＝そのクリップ削除（0.16.0 で × は描かない）、
   **背景ドラッグ＝矩形選択**（band と交差したクリップを選択、`Shift`/`Ctrl` で足し算。
   選択クリップを掴むと**選択全体が同じだけ動く**）。
   ヘッダーの `- del`／`select all`／`mute`＝選択クリップの削除・全選択切替・ミュート切替。
   `Del` / `Ctrl+A` / `M` も同じ動作だが、**DAW がキーボード焦点を保持すると届かないことがある**
   （その場合は上のボタンで同じことができる）。
6. **DAW 再生で ARRANGE を鳴らす**（`HOST SYNC` ON）
   DAW 側で再生すると、このプラグインの `▶` を押さずに ARRANGE のクリップが鳴り始める。
   ARRANGE 右上の再生位置線は DAW の再生位置と同じ小節に描かれる（シーク・ループにも追従）。
   末尾の後ろでは無音のまま待ち、DAW がループで戻ると再び鳴る。
   ただし ARRANGE にループ範囲が切ってあるときは別で、**DAW の位置も帯の中へ折り返される**
   （帯の右端で左端へ戻って同じ範囲を鳴らし続ける。再生位置線と自動スクロールもその
   折り返した位置を追う。DAW 側のループ設定は書き換えられない）。

うまく動かないときの切り分け（`clap.log` があるホストでログを見る）:

```
gui: this window accepts file drops        ... 受け口 OK（ドロップは効く筈）
gui: cannot register the drop target (...) ... 受け口 NG → `+ place` ボタン／ダブルクリック／EXPORT を使う
gui: library drag of <path> starts         ... ドラッグ開始（窓の外へ離された時のみ OLE に出る）
gui: library drag done, effect N           ... effect 1 = コピー成功、0 = 離した先が受け取らなかった
gui: pressed <要素名> at x,y               ... クリックが当たった要素（誤爆の切り分け）
gui: library row: <path> (N .mid in the folder it stands in) ... LIBRARY の .mid 行を押した（選択・VIEWER 表示・ドラッグ源）
gui: library folder <path>: N .mid, M section ... LIBRARY のフォルダー行を押した（中身の内訳。ツリーに出るのは
                                    フォルダー・.mid・セクションだけで、`header` / `midiDB` / readme は行にならない）
gui: library section row: <path> ... セクション（`header` 一本だけのフォルダ）を押した。三角は無く、
                                    鳴らす・配置・ドラッグはできない（アクセントカラーで表示）
gui: library menu opened for <path> ... LIBRARY の .mid 行を右クリック（そこにメニューが開く）
gui: library menu command N / gui: library menu open in explorer: <path> -> shown|refused, <why>
                                    ... メニューの `Open In Explorer`（フォルダを開いてファイルを選択）
gui: the library menu was closed by a click on <elem> / gui: library menu closed (<why>)
                                    ... メニュー外クリック・`Esc`・再右クリックで閉じた（裏のペインには届かない）
gui: a right click on the library folder <path> has no menu ... フォルダー／セクション行にはメニューが無い
gui: the user midi folder was added: <path> (N folder(s)) /
the user midi folder <path> was taken away (<N> left)（行の `x`。一覧を空にするボタンは無い）/
the user midi folder <path> was already listed（同じパスを 2 本目にしない）/
gui: the user midi branch <n> was named "<枝名>"（0.15.3: 一覧の行で枝名を入力）
                                    ... `SETTINGS` 3 行目の一覧（追加・削除・枝名。パスそのものは行で直さない）
scan done: N midi (N library, N user), N section, N nodes
                                    ... 走査完了。`USER MIDI` 枝が入ると library / user の内訳が出る
                                    ... （0.15.3: 枝は何本あっても user 側にまとめて数える）
scanning <root> (+ user midi N: <path>[, <path>...]) ... 走査開始。N = 自分のフォルダの本数（0.15.3）
viewer: <path> is a library entry, not a .mid - nothing to show
                                    ... 鳴らす対象になろうとした（プラグイン側で断られる）
gui: the shape of <音色> changed: <パラメータ> to V (<音名> key K) ... SYNTH の成形ボタン（gain /
                                    source / pitch / attack / release / pitch env / brightness / length）
gui: the note map waits for a key from the input (single|multiple learn, …) /
gui: the note map row N took its source from the input: K /
gui: the note map rule N: A -> B (learned from the input) /
gui: the note map rule N: A -> B (learned from the input, listening goes on)
                                    ... `learn`（NOTE MAP のキャプション行右端）を押すと `listening` になり、
                                        入力へ届いた音が順に source / target に入る。**行は音が届いた時点で
                                        作られる**（0.15.4: 押しただけでは 1 行も増えない）。`multiple learn`
                                        のあいだは 1 行できても聞き取りが続き、`listening` 再押下で終わる
gui: the note map learn menu opened (2 command(s), …) / chose multiple learn / switched to … learn while it listened /
gui: the note map learn menu closed (…)
                                    ... 0.15.4: `learn` の右クリックは `multiple learn` / `single learn` の
                                        メニュー（LIBRARY 行のメニューと同じ最上位レイヤー。Esc・外側クリックで閉じる）
preview keeps its head: the subject changed while it ran (beat X)
                                    ... 0.15.4: 再生中の ARRANGE に対して操作があった（選択・mute・移動・伸縮・
                                        `vel` ノブ・ノート編集・ルール変更・ループ帯）。プランは作り直されるが
                                        **再生位置 X は保たれている**＝rewind していない証拠
viewer: <path> is shown while the arrangement plays - the preview stays the arrangement
                                    ... 0.15.4: ARRANGE の再生中に LIBRARY の行を押した。そのパターンは VIEWER が
                                        見るだけで、鳴っている対象は編曲のまま
gui: colour <slot> picked by hand: #rrggbb ... `...` で Windows のカラーピッカーを開いて決めた色
midi: <file> - N notes, force lo..hi, N beat, N message, N text, N tempo mark
                                    ... ファイルから読んだ内容（強さの範囲・拍子・CC 等・テキスト・テンポ）
gui: nothing to paint with yet (target …, background brush …) / gui: the drawing was refused (0x…)
                                    ... 描画が起きなかった瞬間（ウィンドウが拡大前のサイズのまま、
                                    リソース不足、D2D ターゲットの作り直し失敗）
roll row: the press at x,y stands on key K (rows H px tall from y T, keys L..H, scrolled S px, roll x X, P px per beat, first beat B, window W0 .. W1 beats)
                              ... ガター／ノート押下が使った鍵盤行の幾何。「押した場所と違う鍵盤が鳴る」は
                                  この行の値で見比べる（行の中央は、その行の鍵盤）
gui: note I of key K grabbed for the drag ... ロールでノートをつかんだ（何番の、どの鍵盤のノートか）
gui: the dragged note landed on key K (+/-n keys off the row it was grabbed on) ... 上下ドラッグで n 半音動いた
gui: dropped <path> into the arrange area  ... ドロップ配置（外からのドロップでも出る）
gui: the mouse capture left the window     ... ホストがキャプチャを奪った（ドラッグは継続する）
gui: a new press closes the running drag   ... 前のドラッグが終端していないまま再押下された
exported N notes -> <path>                 ... 合成書き出し（DRAG ボタンも同じファイルを使う）
gui: export destination <full path>        ... EXPORT 後に画面へ出たのと同じフルパス
gui: drag destination <full path>          ... DRAG ボタンが使う .mid のフルパス
gui: export folder: <path>                 ... OUT FOLDER で書出し先を変えた（ini にも保存）
gui: internal audio out on|off (silent)    ... 内蔵音源の On/Off（ini にも保存）
gui: preview tempo NNN.N bpm fixed         ... テンポを固定（ini にも保存）
gui: preview tempo auto                    ... AUTO / `0` で自動に戻した
gui: preview tempo scrubbed to NNN.N bpm   ... read-out をドラッグして決めた
gui: tempo field open (currently NNN.N bpm) ... read-out をクリック＝直接入力モードに入った
gui: preview tempo NNN.N bpm fixed         ... 確定したテンポ（`+`/`-`・scrub・打ち込み共通、ini にも保存）
gui: marquee A..B selected N clip(s)       ... 背景ドラッグの矩形選択が N 個捕まえた
gui: host transport on|off                 ... HOST SYNC の切替（ini には書かない、プロジェクトのみ）
host transport took over the arrangement at beat B ... （DEBUG）DAW 再生が ARRANGE を駆動し始めた
gui: the DRAG icon holds <full path>, drag it out ... DRAG を押した瞬間（まだドラッグではない）
gui: copied to the clipboard: <full path>  ... COPY（またはドラッグ拒否時のフォールバック）
temp: <n> merged file(s) of the previous DRAG / COPY were removed ... 前の一手で書き、もう読まれない合成 .mid を消した（0.15.0）
temp: the merged file <path> was removed    ... ドラッグが終わって用済みになった合成 .mid を消した（0.15.0）
temp: <n> merged file(s) were removed from the temp folders ... 起動時に、このツール自身の一時フォルダの残骸を片付けた（0.15.0）
undo: <what> (<n> clips now) / redo: <what> (<n> clips now) ... ARRANGE とノート編集の一歩を戻した／やり直した（0.15.0。`<what>` は `a deleted clip` / `an added note` / `notes stepped by key` / `the velocity of a note` …）
gui: undo "<what>" / gui: redo "<what>"     ... 同じ操作の GUI 側の一行（状態行にも同じ言葉が出る）
gui: the arrange view and the insert marker went back to beat 0 ... ARRANGE ヘッダーの `<<`（0.15.0 では `bar 1`）
gui: the arrange cursor stepped to beat X (the grid step is S)  ... `<` / `>`（0.16.0。吸い先 1 歩）
gui: the arrange view and its cursor went to the end of the material (beat X) ... `>>`（0.16.0）
roll: the note grid is snapping|free (<name> = <b> beats per step) ... `snap` / `1/8` ボタンで決めたグリッド（0.15.0）
gui: <n> notes stepped by <b> beats, +<k> keys ... 矢印一押しの移動量 ＝ **いま効いているグリッドの幅**
gui: note <i> of key <k> grabbed for the drag (its velocity band, velocity <v>) ... ノートの上下の帯を掴んだ（0.15.0）
gui: <n> notes set to velocity <v> by the band drag ... 帯を上下へ運んで強弱を決めた（0.15.0）
library: <path> is a favourite now (<n> marked) / library: the favourite <path> was un-marked (<n> left) ... 星を付けた・外した（ini へ書く。0.15.0）
library: the tree shows the starred pattern(s) only (<n> marked) / library: the whole tree shows again ... filter 欄の右の星ボタン（0.15.0）
temp: <n> merged file(s) of the previous DRAG / COPY were removed ... 同じ役目の新ファイルに取って代わられた一時ファイルを消した（0.15.0）
temp: the merged file <path> was removed  ... ドラッグが終わって用済みになった一時ファイルを消した（クリップボードへ渡したものは残る）
temp: <n> merged file(s) were removed from the temp folders ... 起動時に古いセッションの残骸を sweep した（0.15.0）
undo: <what> (<n> clips now) / redo: <what> (<n> clips now) ... ARRANGE とノート編集の一歩を戻した／やり直した（0.15.0。`<what>` は `a deleted clip` / `notes stepped by key` / `the velocity of a note` …）
gui: undo "<what>" / gui: redo "<what>"     ... 同じ操作の GUI 側の一行（状態行にも同じ言葉が出る）
gui: the arrange view and the insert marker went back to beat 0 ... ARRANGE ヘッダーの `bar 1`（0.15.0）
roll: the note grid is snapping|free (<name> = <b> beats per step) ... `snap` / `1/8` ボタンで決まったグリッド（0.15.0）
gui: <n> notes stepped by <b> beats, +<k> keys ... 矢印で動いた量 ＝ **いま効いているグリッドの幅**
gui: note <i> of key <k> grabbed for the drag (its velocity band, velocity <v>) ... ノートの上下の帯を掴んだ（0.15.0）
gui: <n> notes set to velocity <v> by the band drag ... 帯ドラッグで強弱を決めた（0.15.0）
library: <path> is a favourite now (<n> marked) / library: the favourite <path> was un-marked (<n> left) ... 星を付けた・外した（ini へ書く。0.15.0）
library: the tree shows the starred pattern(s) only (<n> marked) / library: the whole tree shows again ... filter 欄の右の星ボタン（0.15.0）
gui: drag refused, copied to the clipboard instead: <path> ... 窓が拒否 → クリップボードへ切り替えた
gui: drag cut short by the host, copied to the clipboard instead: <path> ... OLE のループが途中で切れた（0x00040103）
gui: the OLE drag loop does not run in this host (<route>, loop ran N ms): the file is carried by hand
gui: the drag offers: <formats> | <size> bytes, <path>  ... ドラッグが持つ内容の全部（点検用）
gui: the drag was taken by this window, not by the DAW: <path> ... 受け取ったのはプラグイン窓（=ARRANGE に入っただけ）
gui: the file was taken by a tool window of the host (<window>), not by its arrange view
gui: the file was handed to <window> by hand: effect N, OLE 0x… - <path> ... 手渡し（Drop 実行）の結果
gui: hand off of <file> at x,y -> taken|not taken  ... tmharness の自動化フック（kEzmvHandDropHook）から
gui: the reason: <why>                            ... 届かなかった理由をそのまま（窓名・OLE code）
gui: note map rule N: <from> -> <to>       ... 追加／シフトしたルール
gui: note map rule N removed / note map cleared (N rules) ... 削除・全消去
gui: the note map tab shown / the library tree tab shown ... 左ペインのタブ切替（表の on/off ではない）
settings read: <ini path>                  ... 起動時に読んだ設定ファイル
settings written: <ini path>               ... 設定を書き戻した
settings: cannot write ...                 ... 書けない（1 回だけ WARN が出る）
```

## 6. トラブルシュート

- **リストに出ない**: 検索パスとファイル名（拡張子 `.clap`）を確認 → 再スキャン →
  `dumpbin /EXPORTS` で `clap_entry` 1 件を確認。
- **UI が真っ黒／文字が無い**: DirectWrite のフォールバック（Yu Gothic UI → Segoe UI → Meiryo UI）を試用。
  125%/150% DPI ではホストが `clap.gui.set_scale` を渡す（本プラグインは子ウィンドウの DPI でも再計算する）。
- **プレビューが鳴らない／止まらない**: ホスト再生中は transport 同期に切替わる。
  transport に BEATS/TIMELINE が無い DAW では内部クロック（`Preview Level`／`LOOP` で挙動確認）。
  ループ OFF だと 1 周で止まり、プラグインは `Preview Playing=0` をパラメータイベントで返す。
- **状態が復元されない**: ホストが `clap.state` を保存しているか確認（プロジェクト保存時に
  `state saved: N bytes, K clips` がログに出る）。version 6 の payload にはペイン寸法・スクロール位置・
  窓サイズに加えて `audio_out`（内蔵音源 On/Off）・`preview_bpm`（プレビューテンポ）・
  `export_folder`（書出し先）・`follow_host`（DAW 再生追従）・`note_map`（ノートマッピング表）が
  含まれる。古い v5 / v4 / v3 の blob もそのまま読める
  （新しいメンバーは末尾に足されただけで、無いものは既定値になる＝追従 On・マップ空）。
- **ini の方が効いているように見える／見えない**: `clap.state` に保存された値が ini より優先される。
  プロジェクトに何も保存されていない（新しいプラグイン）ときは ini が初期値になる。
  ログの `settings read: <path>` が実際に読んだファイル、`settings written: <path>` が書き戻したファイル。
  設定をリセットするなら `%APPDATA%\EZ-MIDIViewer\ez_midiviewer.ini` を消す
  （プラグインと同じフォルダの旧来 ini は読むだけで、上書きされない）。
- **Export した場所が分からない**: ツールバー 3 行目の read-out にフルパスが出ている（次の操作まで残る）。
  クリックすると Explorer がそのファイルを選択して開く。まだ 1 回も書き出していなければ
  `out: <書出しフォルダ>` と、これから書く場所が表示される。`OUT FOLDER` で恒久的に変更できる。
- **内蔵音源が鳴らない**: `AUDIO OUT` が OFF になっていないか（OFF では audio-out ポートは常に無音、
  note-out は流れ続ける）。ホスト側で plug-in の audio-out がトラックに割り当てられているかも確認。
- **ドラッグが始まらない／「the host or the desktop refused the drag」**: ドラッグは閾値
  （`SM_CXDRAG`）を越えてから始まる（少し動かす）。0.9.0 で送出を 3 段構えにした:
  ①Explorer と同じシェル経路（`SHCreateDataObject` + `SHDoDragDrop`）、
  ②自前の `IDataObject`（`CF_HDROP` + `FileGroupDescriptorW`／`FileContents`／`CF_UNICODETEXT`／
  `Preferred DropEffect`）で `DoDragDrop`、③それでも駄目なら**クリップボードへ置いて DAW 側で Ctrl+V**。
  押して動かさずに離した場合は ③ へ落ちる（ドラッグは始まっていない）。理由はログに出る
  （`the drag could not start: OLE 0x… init 0x…`＝OLE が動いていない／
  `the window under the pointer declined the file (drop effect none)`＝落とした窓が受け取らない）。
  0.14.3 からは、その窓が**ホストのツールウィンドウ**（クラス名 `#32770`＝REAPER の FX 窓のような
  ダイアログ、`#32769`、`ToolbarWindow32`、`SysTreeView32`、`SysListView32`）のときに限って、
  メッセージが「その窓はファイルをうけとらない（arrange / track パネルで離す）」と先に言う。
  **0.14.4 で、この読み分け自体を直し込んだ**。`OLE 0x00040103`（＝`DRAGDROP_S_CONTINUE`。自前
  `IDropSource` が「まだドラッグ中」と返した値で、ドラッグヘルパーが終了時に返す値ではない）が付くときは
  **ドロップそのものが走っていない** ―― OLE のモーダルループが途中で切られ、どの窓にも `Drop` が
  届いていない。その場合は `the drag loop was left before any window was asked for the file …` と出ます。
  対策として ①マウスボタンの判断を HW 側（`GetAsyncKeyState(VK_LBUTTON)`）にした（ホストがキャプチャを
  奪ってもドラッグが終わらない）②ボタンがまだ押されているあいだは**同じジェスチャをループへ入れ直す**
  （最大 3 回。`route` に「loop entered N times, loop ran N ms」と出る）ので、ポインターをそのままトラック
  レーンまで運んで離せる ③`DRAG` は**ドラッグ閾値を越えた瞬間**から OLE 側がポインターを追う（以前は
  自窓の外へ出るまで待っていたので、キャプチャを奪われると始まらないことがあった）④プラグイン窓の上で
  離れたときは `the pointer came back over this plug-in's own window …` ＝ **DAW に届いていない**
  と言う（`GetAncestor(GA_ROOT)` がプラグイン窓を内包する FX 窓 `#32770 "FX: Track 1"` を名乗っていた
  0.14.3 までの表示は誤りだった）。
  **0.14.5 で、ループそのものが起動できないホストへの扉を追加した**: ログの `loop ran 0 ms`
  （入った瞬間に戻る）がその印で、**回数を増やしても同じ**です（`kMaxDragLoopEntries` を 12 → 120 に
  しても変わらなかったのはこのため。既定は 3 回とし、一瞬で返った時点でそれ以上は試さない）。
  シェル経路（`SHDoDragDrop`）が `0x00040103` を返した場合も、旧コードはそれを確定と見て同じシェル
  経路だけを繰り返していた。**今は自前 `IDataObject` + `DoDragDrop` の番地へ進む**
  （CONTINUE は FAILED でないため、従来の「FAILED のときだけ別経路」では次に進まなかった）。
  それでもループが走らないときは、**プラグインがジェスチャを自分で運ぶ**：ポインターを離した窓の
  ドロップターゲットへ直接 `DragEnter` / `DragOver` / `Drop` を呼ぶ（`dropFileOnWindow`。載る内容は
  ドラッグと同一の `CF_HDROP` + `FileGroupDescriptorW`／`FileContents`／`CF_UNICODETEXT`／
  `Preferred DropEffect`）。窓検索は OLE と同じく「その窓 → 親」で辿り、`RegisterDragDrop` が窓
  プロパティ `OleDropTargetInterface` へ置いたインターフェースを使う（**別プロセス**の窓の場合はそこに
  マーシャル構造体が入るので使わず、クリップボードへ回る）。`DragEnter` / `DragOver` が
  `DROPEFFECT_NONE` と答えた窓には `Drop` を送らない（意図しない場所――例えばデスクトップ――へ
  書き込まないため）。ログは `gui: the OLE drag loop does not run in this host …` →
  `gui: the file was handed to <window> by hand: effect N, OLE 0x…`。
  **0.14.6 で「受け取った窓」まで見るようになった**: `accepted effect 1`（`DROPEFFECT_COPY`）は「その窓が
  ファイルを受け取った」という意味で、「トラックに載った」という意味ではない。受け取った窓が
  ①プラグイン自身の窓（プラグインの ARRANGE に入っただけ）②ホストの FX 窓・ブラウザ・ツールバー
  （`#32770` 等の dialog クラス）なら、DAW には何も出ないので、その旨を言って同じファイルを
  クリップボードへ置く。正常な成功の行には受け取り窓名が出る（`the DAW took the merged file
  (<class> "<title>", …)`）。渡す内容の監査も入った: ANSI 版 `FileGroupDescriptor`、`Shell IDList Array`、
  `CF_TEXT`、`Logical Perform DropEffect`、そして `CF_HDROP` の **ドラッグ点**（`DROPFILES.pt`、従来 0,0 ＝
  `DragQueryPoint` で配置するホストでは arrange の左上の角に置かれて見えない）。全部は
  `gui: the drag offers: …` の 1 行に出る。
  FX 窓・ブラウザ・ツールバーはそもそもドロップ先ではないので、**トラックのレーンか arrange エリアで
  離す**のが正しい。どちらも同じファイルをクリップボードへ残しているので Ctrl+V で貼れる。
  **0.14.7 で、REAPER の窓を実測して名前を直した**（`.\tools\dnd_probe.ps1` で一覧が出る）:
  `REAPERTrackListWindow`（title "trackview"）は **arrange のトラックビュー本体**なので、ここで
  離すのは正しい（0.14.6 はここをトラックパネルだと思って案内していた＝誤り）。左のトラックパネルは
  `REAPERTCPDisplay`、mixer strip は `REAPERMCPDisplay`、定規は `REAPERTimeDisplay`、
  dock は `#32770 "REAPER_dock"`、toolbar は `REAPERVirtWndDlgHost` で、ここが受け取ったときにだけ
  「arrange ではない」と言う
  - **DAW へ渡したのに何も出ないときの材料**: **`%APPDATA%\EZ-MIDIViewer\dnd_debug.log`**（0.14.7）。
    ドラッグ 1 回ぶんずつ、渡すファイル・`host:`（CLAP host 名・プラグイン窓クラス・dpi/scale）・
    ポインター下の**窓の連鎖**（leaf → root、rect・pid）・通った経路と OLE code と loop の長さ・
    判定・受け取り窓名・**ホストが実際に要求した形式**（`asked of us: CF_HDROP (given), …`）と
    載せたファイルの中身（`60 notes, keys 36..36, 9600 ppq, 15.75 beats, 114.0 bpm`。ノート 0 個なら
    `NO NOTE`）を書き出す。場所はこのプラグインのログにも `gui: the drag log: <path>` として出る。
    **「受け取られたのに何も出ない」は、受け取り窓名と `asked of us:` の 2 行で切り分けられる**:
    要求された形が欠けていたのか／ホストが読みに行かなかったのか／REAPER が別トラック・別位置に
    置いたのか（そのときはクリップボードに同じファイルが残っているので Ctrl+V で確認できる）
  **0.14.10 で、その `asked of us:` 行が見やすくなった**（同じ報告の続き）:
  - 要求一覧に**格納形式**を書く。`CF_HDROP (given)` と `CF_HDROP (we have no such thing)` が
    並ぶことは以前よくあったが、あれは「形式が無い」のではなく **要求された medium が違った**
    例（`CF_HDROP asking ISTREAM (we can give it as HGLOBAL)`）。シェルのデータオブジェクトが
    断った場合は `(answered OLE 0x80040100)` と code を書く
  - **経路ごとに 1 行**（`shell asked of us: …` / `shell(default source) asked of us: …` /
    `ole asked of us: …`）。`DragContext`・`UniformResourceLocatorW` が出ていれば、それは
    **シェルの**オブジェクトに向けた要求＝シェル経路が通っていたということ
  - 受け取り窓の行に窓クラス・探索方法（`hand off: Drop on <窓> (class <cls>, target found by
    OleGetDropTarget) answered OLE 0x…, effect N`）と要求件数を出す
  - 手渡し（`dropFileOnWindow`）でも **arrange でない窓**（track panel・FX 窓・dock）が受けたら
    成功を宣告せず、その窓名を言ってクリップボードへ回る（0.14.6 は OLE 経路だけだった）
  - effect が返ったのに**こちらのを 1 つも読まれなかった**（`0 format request(s)`）ときは、
    `WM_DROPFILES` を合成してトップレベル窓へ post する（ログは `file message: WM_DROPFILES
    posted to <窓>`）。OLE のドロップターゲットを持たない／ループを起動できないホストへの
    第 2 の扉で、同じファイルはクリップボードにも残る（そこからは Ctrl+V でも良い）
  - 渡す形式に `InShellDragLoop`（=1。shell 寄りの受け取り手が「これは paste ではない」と読む印）、
    `DropDescription`（copy・version 1・ファイル名）、`UniformResourceLocatorW` と
    `UniformResourceLocator`（`file:///…`）を追加。`Logical Perform DropEffect` は綴りが誤りで、
    正式名の **`Logical Performed DropEffect`** に直した（0.14.6〜0.14.9 はこの名前で読みに来た
    受け取り手を断っていた）
  **0.14.11 で、`route=shell…` のときの実態を直した**（同じ報告の続きで、`asked of us` が
  `… (45 format request(s) reached a data object of ours)` と大量の要求を見せていた版）:
  - シェルのデータオブジェクト（`SHCreateDataObject`）は実ファイルに対し **`FileGroupDescriptorW`／
    `FileContents`（仮想ファイル用）・`InShellDragLoop`・`DropDescription` を出さない**。それを
    「we have no such thing」とこちらの載せ物の欠けとして出していた。今は **`ShellDataObject` が
    シェルの応答を補う**（シェルが断ったものを自前 `FileDataObject` で返し、`EnumFormatEtc` は両者の和）。
    ログは シェルの拒否を `(answered OLE 0x80040100, asking HGLOBAL)`、補ったものを
    `(given by us: the shell's object refused it)` と書く
  - **`S_OK` だけを「渡した」と数えるようにした**: シェルのデータオブジェクトは `QueryGetData`/
    `GetData` を **`S_FALSE`（0x00000001＝「要求された形では渡さない」）**で返すことがある。旧ログは
    `SUCCEEDED(hr)` で (given) と数えていたので、**渡せていない要求が「渡した」と表示**されていた
    （`CF_HDROP (given)` がそれ）。今は `(answered OLE 0x00000001, asking HGLOBAL)` と正直に書き、
    **S_OK が付かないところは自前 `FileDataObject` が応答を補う**（`S_FALSE` でデータが付いてきた場合は
    S_OK として渡す ＝ `S_OK` 必須のホストで取り逃がさない）
  - **`DROPFILES.pt`（CF_HDROP の点）**はシェルのオブジェクトだと「ドラッグを掴んだ点」＝プラグイン窓の
    中の点になる。`DragQueryPoint` で配置するホスト（Explorer 系の作法）はそこへアイテムを置くので、
    見ている arrange の範囲に現れない。0.14.11 は**ターゲットが読み来た時点のポインター**をこの点へ
    入れる（シェルのブロックは出て行くときに書き換え `patchDropPoint`）
  - **`RESULT` の 1 行**: `RESULT route=… ole=0x… effect=… loop_ms=… verdict=… taker=<受け取り窓>
    requests=<要求件数> hdrop_point=x,y`。drag ログとプラグインログ（`gui: RESULT …`）の両方に出るので、
    報告にはこの 1 行があれば足りる
  前者ならプラグインは `OleInitialize` を自分で呼ぶが、ホストが OLE を固く止めている場合は
  `COPY`（`C`）＋Ctrl+V か `EXPORT` ＋ MIDI 取り込みを使う。
  窓の中からのドロップ受け（外部 → プラグイン）が効かないホストでは
  `cannot register the drop target (8007000e)` が出るので、ARRANGE への配置は `+ place` ボタン／
  ダブルクリックを使う。
- **DAW 再生で ARRANGE が鳴らない**: `HOST SYNC`（4 行目、既定 On）が消えていないか。ホストが
  transport に **BEATS/TIMELINE** を出していない DAW では位置が決まらないため、その場合は
  `▶` で内蔵クロック再生（`Preview Tempo` でテンポも固定できる）。ARRANGE の末尾より後ろに
  再生位置があるときは無音で待機する（`state` のクリップ配置を確認）。
  ARRANGE にループ範囲（帯）が on のときはその折り返しが優先される: 末尾より後ろへ DAW が走っても
  帯の中へ戻して鳴らし続けるので、無音で止まるときは帯の範囲とクリップ配置を見比べる
  （`preview loop: the range repeats at beat X, back to Y` が 1 周ごとに出る）。
- **再生中にアイテムを操作すると音が飛び、ミュート後に鳴り戻らない**（0.15.4 で修正）: 操作（選択・mute・移動・
  伸縮・`vel` ノブ・ノート編集・ルール変更・ループ帯）は鳴る内容だけを作り直し、再生位置は保たれる。ログに
  `preview keeps its head: … (beat X)` が出れば rewind していない証拠。全クリップをミュート中は**無音でも再生は
  armed**（位置はそこで留まる）で、`mute` をもう一度押すとその拍から鳴り戻る。それでも鳴らないときは
  `Preview Playing`（パラメータ 5）・`AUDIO OUT`・`NOTES OUT` を確認。
- **LIBRARY の行を押すと ARRANGE の再生が消える**（0.15.4 で修正）: 再生中に押した行は VIEWER に表示されるだけ。
  再生対象を切り替えるのは ▶・ペインヘッダーの語（`LIBRARY` / `ARRANGE`）・再生を止めてからのクリック。
- **書き出す／鳴らす音がライブラリと違う**: `NOTE MAP` タブにルールが残っていないか
  （`MAP <件数>` の数字）。ルールは内蔵音源・note-out・書き出す .mid のすべてに掛かる。
  `clear` で空にすればファイルに書かれたとおりに戻る。
- **矩形選択できない・選択が消えた**: 背景（クリップの無い段）を**押して動かして**離す。
  `Shift`/`Ctrl` を押しながらなら既存選択に加算、離すとその band が選んだものだけになる。
  選択は `all` ボタンでも作れる（もう一度押すと解除）。
- **テンポが打ち込みにくい**: read-out を**押して動かさずに離す**と入力欄（`1 3 7` + Enter）。
  動かすと scrub になる（1px = 0.4 BPM）。入力欄が開いたときこの窓は `SetFocus` で焦点を取りに
  行くが、ホストが強制的に焦点を戻す場合は短縮キー `,` `.` `<` `>` `0`（または `+`/`-` ボタンと
  ホイール）で変更できる。
- **ARRANGE のアイテムが掴めない・動かない・削除できない**:
  1. レーンが細すぎないか（0.7.1 から最低 16px を保証、収らなければ右端バー／`Shift`+ホイールで縦スクロール）。
  2. `gui: pressed <要素名>` を見る。クリップのはずが `arrange body` 等なら当たり所のズレ。
  3. キーボード（`Del` / `Ctrl+A` / `M`）が無反応でも、ARRANGE ヘッダーの
     `- del` / `select all` / `mute` がクリックだけで効く（DAW が焦点を奪う環境向け。0.16.0 でクリップ上の ✕ は無い）。
  4. ホストがマウスキャプチャを奪う場合、`gui: the mouse capture left the window` が出つつ
     ドラッグは継続する（継続しない場合はログごと報告）。
- **ウィンドウを大きくすると一部が黒い**: 0.7.0 で対策済み（毎フレーム client 領域と Direct2D
  ターゲットのサイズを突き合わせて修復）。再現したら `.\tools\shotbounds.ps1` で黒の割合を出し、
  `gui: the client became WxH px with no WM_SIZE (flags ...)` のログがあるか確認する
  （そのログがあれば「WM_SIZE なしで拡大された」経路＝ターゲット修復でカバーされている）。
- **HUD 的な文字化け**: 日本語パスでも動く（UTF-16 内部・state は UTF-8 保存）。

プラグインが出すログ（`clap.log` があるホストで確認できる）:

```
init, plug-in folder: ...            scanning <root> (+ user midi <path>) / root folder set to ...
settings read: <ini path>            settings written: <ini path>
scan done: 1674 midi (1673 library, 1 user), 74 section, 2081 nodes
preview plan: <label> - N events, X beats, source Y bpm, plays at Z bpm (auto tempo|user tempo) (source S)
clip added: <path> at beat B (N notes)      clip <id> moved to beat B, length L
removed N clip(s)                            recoloured N clip(s)
exported N notes -> <path>                   gui: export destination <full path>
gui: preview tempo <N> bpm fixed / auto      gui: internal audio out on / off (silent)
state saved: N bytes, K clips                state loaded: K clips, root ...
gui: created (win32 / embedded) / destroyed (WxH px, tree ..., arrange ...)
gui: size WxH px -> wxh logical, dpi N, scale S, rt ok|none
gui: the client became WxH px with no WM_SIZE (flags ...)     ... ホストが WM_SIZE 送らずに拡大した時
gui: render target WxH lags the client WxH, resized           ... 描画ターゲットの自動修復
gui: this window accepts file drops                          ... ドロップ受け OK
gui: cannot register the drop target (8007000e)              ... 受け口 NG（EXPORT を使う）
gui: library drag of <path> starts / done, effect N          ... ツリーの行をドラッグ
gui: simulated drop of <path> at x,y -> accepted|refused     ... 自動化フック（テスト専用）
gui: the window is WxH px now                                ... 右下グリップでリサイズした時

# 0.14.0 で加ったログ（DAW での切り分けに使える）
arrange loop: beat A .. B (N beats, switched on|off, so playback ignores it)
arrange loop on|off: beat A .. B                             ... `loop` スイッチ
arrange loop: the range was cleared                          ... 帯の端をスナップ未満へ引いた（0.16.0. 以前は `x loop`）
preview loop: the range repeats at beat B, back to A         ... 1 周ごとに折り返した印し
gui: pressed loop range|loop left end|loop right end         ... 帯の掴みどころ別
gui: the loop band grabbed at beat X (A .. B)                ... 押した瞬間
gui: the loop band drag: pressed at beat X, let go at beat Y, end 1|2|3
                                                             ... 1 = 帯中央、2 = 左端、3 = 右端
gui: the arrange view zoomed to N pixels per beat (the beat B under the pointer stayed at B')
gui: the roll zoomed to N pixels per beat, X of Y beats shown (the beat B under the pointer stayed at B')
gui: the roll zoomed its key rows to N pixels per row (K keys shown, F fits, the key k under the pointer stayed at k')
                                                             ... ズームの目盛とカーソル基準の確認に
gui: the library filter "<word>" was cleared                 ... 欄の `x`（LIBRARY）
gui: the settings pop-up opened / closed   gui: the colour editor opened / closed
gui: colour <slot> set to rrggbb (a click cycles the candidates of that slot)
gui: colour <slot> stepped to rrggbb      settings: the colour scheme in use is "<name>"
gui: the synth pop-up opened (N keys mapped, gain X%) / closed
gui: the synth maps one more key: C2    gui: a synth key was left silent: C2
gui: the synth kit went back to the standard one
synth kit saved: <name> (N keys mapped)  synth kit loaded: <name> (... gain X%)
synth kit removed: <name>                settings: the kit in use is "<name>"
                                                             ... `SYNTH` ポップアップとキットのプリセット
clip velocity: item <id> plays at x1.55                      ... アイテム自身の倍率（0.16.1 でUI は無し・状態にのみ残る）
midi velocity: every note this plug-in sends is x150% now     ... ツールバー 2 行目右端の `Global vel` ノブ
midi panning: the kit is spread x1.75 around its middle now   ... 同じ行の `pan` ノブ
settings: removing a preset is / is not asked for first       ... `SETTINGS` 5 行目の `ask first` / `at once`
gui: the window asks before the <note map / kit / colour scheme> preset "<name>" is removed
gui: removing the <…> preset "<name>" was cancelled           ... プリセット一覧の `x`（0.16.1 の確認）
gui: the <…> preset "<name>" is removed without asking (the settings row switched the question off)
```

---

## macOS で動かす（同じ本体が Mac でもビルドされる）

`src/port/apple` が Win32 の語彙（`HWND`・`GetFileAttributesW`・`GetPrivateProfileStringW`・
ini・時計・UTF 変換）を POSIX と Cocoa で受け、`src/port/apple/d2d_canvas.mm` が Direct2D /
DirectWrite と同じ名前の CoreGraphics / CoreText になる。**上の表の拡張と動作はそのまま**
（`clap.audio-ports` / `clap.note-ports` / `clap.params` / `clap.state` /
`clap.timer-support` / 内蔵音源 / HOST SYNC / note map / キットとスキームのプリセット）。

| 項目 | Windows | macOS |
| --- | --- | --- |
| 成果物 | `ez_midiviewer.clap`（DLL） | `ez_midiviewer.clap`（**bundle**: `Contents/Info.plist` + `Contents/MacOS/ez_midiviewer`、ad-hoc サイン済み）+ 素の `libez_midiviewer.dylib` |
| 既定の検索先 | `%LOCALAPPDATA%\CLAP` など | `~/Library/CLAP`、`/Library/CLAP`、`CLAP_PATH` |
| `clap.gui` の api 名 | `win32`（`setParent(HWND)`） | **`cocoa`**（`setParent(NSView *)`）。`win32` を要求された場合は `is_api` が false を返す |
| 窓 | 自作 hwnd + D2D render target | 自作 `NSView`（`EzMvView`）＋ bitmap context。`scale`（Retina）と `get_size` / hints の値の意味は同じ |
| 入力 | `WM_*` | `mouseDown:` / `mouseDragged:` / `rightMouseDown:` / `scrollWheel:` / `keyDown:`（`[event characters]` → 同じ `onChar` / `onKey` へ）。**Command が Ctrl として効く**（短縮キーの文字は同じ） |
| ドラッグ／クリップボード | OLE（CF_HDROP、FileGroupDescriptorW + FileContents） | `NSDraggingSession` と `NSPasteboard` の **file URL**（`src/dnd/dnd_cocoa.mm`）。DAW 側が file URL をどう読むかはホスト次第 |
| 設定ファイル | `%APPDATA%\EZ-MIDIViewer\ez_midiviewer.ini` | `~/Library/Application Support/EZ-MIDIViewer/ez_midiviewer.ini`（**同じ ini 形式・同じファイル名**。Windows の ini をコピーしても読める。Shift-JIS の旧 ini も port が変換）。`EZMV_SETTINGS` で上書きは同じ |
| プリセット | 同フォルダの `note_maps/` `synths/` `themes/` | 同じ（`~/Library/Application Support/EZ-MIDIViewer/` の中） |
| 画面の配色 face | `Segoe UI` / `Consolas` | face 名は使わず system font / monospaced system font に解決（日本語は fallback） |
| 自作ホスト `tmharness` | 有（headless と `--gui` の 781 検査） | **無し**。Mac 側は `tmselftest`（772 検査）＋ `tmportcheck`（32 検査）＋ 実際の DAW で確認する |

**Mac 上のビルド・導入・つまずきポイントは `docs/BUILD_MAC.md`**（`sh build-mac.sh -Install` で
`~/Library/CLAP` へ置ける。REAPER なら `Preferences` → `Plug-ins` → `CLAP paths` にそのフォルダ）。
REAPER / その他の DAW での GUI 埋め込み・Retina の文字寸法・ホイール量は**実機確認前**。

