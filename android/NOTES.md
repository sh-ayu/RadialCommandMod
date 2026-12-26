# RadialCommandMod for Android: 作業メモ

対象: Minecraft Bedrock 1.26.71.1 / arm64-v8a / LeviLauncher Android（preloader の `.mcmod`）。
v1.0.5 から Windows 版と同じ番号で同じリリースに `.mcmod` を置く。番号は `src/Target.hpp` の `ModVersion`。

## 決定（2026-12-26）

- 描画はランチャーのオーバーレイ API（`pl::modmenu::submitDrawCommands`）を使い、ゲームの描画はフックしない。
- ボタンを押したまま振って離すと実行。短いタップなら開いたままになり、項目をタップする。
  Windows 版の Hold / Toggle、長押し時間、キー設定は使わない（`touchConfig`）。
- 編集は Mod Menu の設定画面。ボタンの移動は Mod Menu の HUD 編集。
- `config.json` は Windows 版と共通。Android だけの値は `touch.json`。
- 図形はそれぞれ縁がぼかされるので、接するだけの図形には隙間が、半透明の重なりには線が見える。扇形と縁は不透明で重ねて描く。
- チャットの送信は設定で止められる（`config.json` の `allowChat`、Windows 版と共通、既定オン。2026-12-26 決定）。オフの間、項目は灰色で、連続実行の中のチャットも送らない。
- 導入直後からボタンを出す（2026-12-26 に了承済み）。

## ゲームとの接点

差し替えるのは vtable の `ClientInstance::update`（スロット 11）と、下の HUD の tick。番号とオフセットは `src/GameLink.cpp` と `src/GameMemory.hpp`。

- 接続先: スロット 3 `getGameConnectionInfo()`。値は `client+0x6F8` の optional で、コピーせず読む。命令が違えば使わない。
- 送信: チャット欄と同じ関数を呼ぶ。`HudScreenController::tick`（インラインフック）の中で、コントローラーの
  +0x9E0（基底 `ClientInstanceScreenController` のコンストラクター 0x91f9d9c で設定）にある `ClientInstanceScreenModel` に対し、
  チャットは 0x9b12b1c、`/` で始まる行は 0x9b1274c。モデルの +0x58 が自分の ClientInstance と一致するときだけ呼ぶ。
  送信待ちの行は、HUD の tick で渡す直前に、有効か・チャットの許可・2秒以内・同じ接続先かを確かめ直す。
  自作の TextPacket は使えない。Managed Chat のワールドは古い形式を捨てる
  （ログ文字列 `Dropping a legacy chat TextPacket on a Managed Chat session`、0xc5c892c）。チャットにはサインインが要る。
- ワールド名: `Level` のスロット 174 `getLevelData()` の +0x280（NBT `LevelName` の読み書き処理で確認）。
- Realms は判別しない（サーバーか自分のワールドかは Windows 版と同じ規則）。

ホイールを持つ指の MOVE を消費すると、同じ MotionEvent に載る他の指の移動も届かない（初版で「選択中に動けない」の原因）。
そこでホイールの指がある間は、元のイベントを止め、他の指だけの DOWN / MOVE / UP を作って
`MinecraftActivity.dispatchTouchEventToGame` で渡す（`Fingers.hpp`、`touchGame`）。ホイールの指が先でも、ゲームには DOWN から始まる。
開いたままの間、ホイール・プリセットの矢印・ボタン以外のタッチはゲームに通す。外をタップしても閉じない。

CANCEL は自分の指でも消費しない（1本でも消費するとイベント全体が捨てられ、ゲームの指が離れない）。
他の MOD が消費した指は区別できず、作り直した MOVE に含まれる（preloader が結果をまとめて返すため）。

サブメニューは指を置いたままでも自動で開く。開いたとき指の下にある項目は選ばない（`TouchWheel::notice`）。
押したまま振る操作では、開いてから 150ms の動きは数えず、その後 12 単位動いてから選択を始める。選ばずに離せば開いたまま、選んでから中央へ戻して離せば中止。

## 設定ファイル

- 保存するとき `config.json` / `touch.json` が最後に読み書きした内容と違えば（PC から置いた、または起動時に読めなかった）、
  `.replaced-日時` に移してから書く。移せなければ書かずに 15 秒ごとに再試行する。
- 読めない `config.json` は、起動時は既定値で動く。読み直しでは今の設定を続ける。
- 設定画面で項目を選ぶだけでは保存しない（`SettingsMenu::changed`）。
- 初期化は2回押し。`config.json.bak-日時` と `touch.json.bak-日時` を残す。
- 設定欄のノードには毎回変わる `revision` を入れる。ランチャーは内容が同じノードの入力欄を作り直さない。
- 入力欄はすべて `multiline_text`。LeviLauncher 1.7.8 では `text` の欄で Enter を押すと、次の欄を探して落ちる。Enter の改行は値から除く。
- **入力欄の変更でページを作り直さない**（`isTextField`）。値は Enter を押した時点で届く。そこで作り直すと欄が消えてフォーカスが
  1行の検索欄に移り、Enter を離した時に同じ例外で落ちる。
  欄に残る改行は、次にページを作り直すか Mod Menu を閉じると消える。
- **入力欄の「完了」**: ランチャーは欄に `imeOptions` を指定しない。Android は互換のため「完了」を Enter キーに置き換え、`TextView.onKeyUp` が
  次の欄を探す。閉じないうえ、見つけた相手がフォーカスを受け取れないと上と同じ例外で落ちる（AOSP の `TextView.onEditorAction` で確認）。
  そこで欄の `placeholder` に幅のない文字の目印を入れ、UI スレッドで自分の欄だけに `IME_ACTION_DONE` と、次の欄＝自分自身を設定する
  （`LauncherState::tendFields`、100ms ごと）。ランチャー側で直れば不要になる。
- 連続実行の1行: `[待ち ms] /コマンド`、`!/MODの操作`、チャット。`"` で始めると残りをそのままチャットにする。

## 端末への配置

- LeviLauncher は MOD をキャッシュへコピーして読み込み、作り直すかどうかを「サイズ＋更新日時」で決める。
  /sdcard は差し替えても更新日時が古いまま見えることがあるので、同じサイズの `.so` では古い版が動き得る。
  配置前に `.so` のサイズが前回と違うことを確かめる。同じならアプリのキャッシュを消してもらう。

## 復旧

LeviLauncher で RadialCommandMod を無効にして再起動する。

開始直後に終了したら次の起動で止まる仕組みは、早く閉じただけでも働いたため v1.0.5 の公開前に外した。

## ビルドとテスト（`android/` で実行）

```
xmake f -P . -y -p windows -a x64 -m release -o build/host
xmake build -P .
build/host/windows/x64/release/AndroidLogicTests.exe --dump build/preview
python scripts/preview.py build/preview

xmake f -P . -y -p android -a arm64-v8a -m release --ndk=<NDK r28c> --ndk_sdkver=28 --ndk_stdcxx=c++_shared
xmake build -P .
```

`build/android/arm64-v8a/release/RadialCommandMod.mcmod` ができる。

## 確認済み（v1.0.5）

- 自動: ホストテスト、Windows 版コアのテスト、ARM64 ビルド、パッケージの中身と 16KiB アラインメント。
- 署名 9 個が 1.26.71.1 の本体でそれぞれ1か所だけに一致。使う preloader の関数が LeviLauncher v1.7.1 / v1.7.8 の APK にある。
- 実機（arm64、LeviLauncher 1.7.8、1.26.71.1）: 起動、自分のワールドでのプリセット自動切替、コマンドとチャットの送信（座標の置換を含む）、
  設定画面での文字入力、Enter、「完了」、ホイールを使いながらの移動。

## 未確認

- 実際のサーバーでのプリセット自動切替。
- チャットや持ち物の画面を開いたときにボタンが消えるか（ランチャーの画面判定に従う）。
- 他の MOD がホイールと同時に指を消費した場合。

最初は `adb logcat -s RadialCommandMod` で `enabled` の行を見る。
