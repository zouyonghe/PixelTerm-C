# 使い方

*[English](USAGE.md) | [中文](USAGE_zh.md) | 日本語*

```bash
# 単体の画像を開く（直接画像ビューで起動）
pixelterm /path/to/image.jpg

# 動画を再生する（音声が利用可能な場合は自動再生）
pixelterm /path/to/video.mp4

# 電子書籍を読む（PDF/EPUB/CBZ）
pixelterm /path/to/book.pdf

# ディレクトリを閲覧する（ファイルマネージャで起動）
pixelterm /path/to/directory

# カレントディレクトリを閲覧する（ファイルマネージャで起動）
pixelterm

# バージョンを表示する
pixelterm --version

# ヘルプを表示する
pixelterm --help

# 先読み（プリロード）を無効にする
pixelterm --preload false /path/to/images

# 代替スクリーンバッファを無効にする
pixelterm --alt-screen false /path/to/images
# 注: 主に Warp 向けの互換設定で、通常は指定不要です。

# 一部の端末向けに画面クリアの互換処理を有効にする（性能が低下する場合があります）
pixelterm --clear-workaround /path/to/images
# 注: 主に Warp 向けの互換設定で、通常は指定不要です。

# ディザリングを有効にする
pixelterm -D /path/to/image.jpg
# または
pixelterm --dither /path/to/image.jpg

# 描画の品質係数（work factor）を指定する（1〜9。大きいほど高品質・低速）
pixelterm --work-factor 7 /path/to/image.jpg

# 出力プロトコルを固定する（auto / text / sixel / kitty / iterm2）
pixelterm --protocol kitty /path/to/image.jpg

# Kitty 動画の転送方式を指定する（auto / direct / shm）
pixelterm --protocol kitty --kitty-transfer shm /path/to/video.mp4

# 再生速度を変えずに目標フレームレートを指定する（0 で設定上限を解除）
pixelterm --fps 24 /path/to/video.mp4

# テキスト描画の記号セットを指定する（auto / half / quarter）
pixelterm --protocol text --text-symbols quarter /path/to/image.jpg

# 画像描画のガンマ補正（既定値: 1.0）
pixelterm --gamma 0.8 /path/to/image.jpg

# 描画前に色の分離感を軽く強調する（off / vivid）
pixelterm --color-enhance vivid /path/to/image.jpg

# 設定ファイルを指定する（既定: $XDG_CONFIG_HOME/pixelterm/config.ini。
# XDG_CONFIG_HOME が未設定または空なら $HOME/.config/pixelterm/config.ini を参照）
pixelterm --config ~/.config/pixelterm/config.ini /path/to/image.jpg

# `--` でオプション解析を終了し、`-` で始まるファイル名などをパスとして扱う
pixelterm -- --config=gallery.txt

# 設定ファイルの書式: 共通設定は [default] に置き、TERM_PROGRAM /
# LC_TERMINAL / TERMINAL_NAME / TERM に一致する端末別セクションで上書きします。
# 詳細は config.example.ini を参照してください
```

## 補足

- `PATH` を省略して `pixelterm` を実行すると、カレントディレクトリでファイルマネージャが開きます。
- `--` でオプション解析を終了し、直後の 1 つの引数を `PATH` として扱います。余分な引数を渡すとエラーになります。
- 設定ファイルは CLI 引数より先に読み込まれるため、明示的に指定した CLI オプションが優先されます。
- `--preload` と `--alt-screen` には `true/false`、`yes/no`、`on/off`、`1/0` を指定できます。
- `--text-symbols` は、`--protocol text` を明示した場合でも、`auto` の結果テキスト描画へフォールバックした場合でも、テキスト描画にのみ影響します。
- `--kitty-transfer` は Kitty プロトコルで描画する動画フレームにのみ影響します。
  - `auto`（既定）は共有メモリ対応を慎重に判定します。条件を満たす YUV420P と YUVJ420P のフレームは、端末サイズと共有メモリの上限（8 MiB）に合わせて等比縮小します。共有メモリが使えない場合、`auto` は `direct` に切り替えられます。`shm` を指定した場合は Chafa に戻ります。
  - `direct` は条件を満たす不透明な動画フレームを、端末領域と 8 MiB のピクセルデータ上限に合わせてバイリニア補間で等比縮小し、インライン RGB24 として送信します。画像 ID 応答の欠落、透過チャンネル、既定以外のガンマ、色強調、tmux/screen、または変換失敗時は Chafa インライン出力へ戻ります。補間方式の違いにより、出力ピクセルが Chafa と完全一致するとは限りません。
  - `shm` は共有メモリ経路を強制し、セットアップ失敗時は Chafa インライン出力へフォールバックします。
- `--color-enhance vivid` は既定で無効な描画前の色調整です。わずかな CPU 負荷で、落ち着いた色合いの画像をテキスト出力でも見やすくします。
- 既定パスの設定ファイルが存在しない場合は無視されますが、`--config` で指定したファイルが見つからない場合はエラーになります。
- 設定セクションは `[default]` を適用したあと、`TERM_PROGRAM`、`LC_TERMINAL`、`TERMINAL_NAME`、`TERM` の順で最初に一致した端末別セクションが上書きされます。
- 未対応の通常ファイルを `PATH` に指定した場合は、そのファイルの正規化済み親ディレクトリでファイルマネージャが開きます。
- ディレクトリは電子書籍としては扱われず、常にファイルマネージャで開きます。
- 表示が崩れる場合は、`--protocol` を明示するか [TROUBLESHOOTING_ja.md](TROUBLESHOOTING_ja.md) を確認してください。
- Kitty 動画の転送設定を毎回適用したい場合は `config.ini` の `kitty_transfer = auto|direct|shm` を使い、一時的な比較テストには `--kitty-transfer` を使うのが便利です。
- 動画のフレームレートは既定で無制限（`0`）です。`config.ini` の `[default]` または `[WarpTerminal]` などの端末別セクションに `fps = 24` を設定でき、`--fps` が最優先されます。1～240 FPS の目標指定では最初と最後のフレームを保持しつつ余分なフレームを間引き、低フレームレート動画の補間は行いません。再生速度や GIF の表示時間は変わりません。
- RGB24 経路では、まず非表示の 1×1 画像を使って端末割り当ての画像 ID を確保します。応答に未対応・不正・タイムアウト（ローカル 120 ms、SSH 500 ms）が起きた場合は Chafa 出力を使います。確保した ID は一時停止中も保持され、停止時や Kitty 終了時に解放されます。そのため `direct` を指定しても、すべてのフレームで RGB24 最適化が使われるとは限りません。
