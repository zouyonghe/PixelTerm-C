# よくある問題とトラブルシューティング

*[English](TROUBLESHOOTING.md) | [中文](TROUBLESHOOTING_zh.md) | 日本語*

## 削除の失敗や中断でファイルが一時フォルダーに残った

ファイルシステムが上書きしない名前変更とハードリンクのどちらにも対応していない場合、既存ファイルを上書きせずに自動で復元することはできません。PixelTerm は削除の失敗と、一時フォルダーに残ったファイルのパスを表示します。

メディアフォルダーで隠しファイルを表示し、`.pixelterm-delete-*` フォルダーを探してください。PixelTerm は削除前に元の名前のままファイルを一時移動し、同じファイルか確認します。削除を実行した PixelTerm が終了してから、残ったファイルをメディアフォルダーへ戻してください。同名のファイルがある場合は、別の名前で復元してください。PixelTerm を再起動しても、一時フォルダー内のファイルは変更されません。

## 画像や動画が表示されない

- まずは `--protocol` を明示して試してください。

```bash
pixelterm --protocol kitty /path/to/media
pixelterm --protocol iterm2 /path/to/media
pixelterm --protocol sixel /path/to/media
pixelterm --protocol text /path/to/media
```

- `auto` は Kitty グラフィックス、端末識別、デバイス属性の問い合わせを一度に送信します。ローカルでも直結 SSH でも、共通の待機時間内に届いた応答に基づき、 `kitty` → `iterm2` → `sixel` → `text` の順で選択します。
- 互換性のため、Warp（`TERM_PROGRAM=WarpTerminal`）では Kitty の応答が確認できない場合も、`auto` は Kitty を選択し、iTerm2、Sixel、テキストには切り替えません。
- Sixel は DA 能力、Kitty は画像を表示しないグラフィックスクエリ、iTerm2 は完全な iTerm2 識別応答を確認します。高遅延や応答の遮断でタイムアウトする場合があります。tmux/screen のパススルーラッピングには対応していません。
- 正しいプロトコルが分かっている場合や、リモート/パススルー構成で `auto` が text のままになる場合は、明示的な `--protocol` 値か端末別 `config.ini` 上書きを使ってください。
- 動画を開いている場合は、`p` または `P` で動画出力モードを `text -> sixel -> iterm2 -> kitty -> text` の順に切り替えられます。
- 端末ごとの補足は [TERMINAL_PROTOCOL_SUPPORT_ja.md](TERMINAL_PROTOCOL_SUPPORT_ja.md) を参照してください。

## Warp などの端末で表示が崩れる

- まず `--alt-screen false` を試してください。
- それでも不十分なら `--clear-workaround` を試してください。
- 特定の設定が安定する場合は、その値を `config.ini` の端末別セクションへ移すと扱いやすくなります。
- `config.example.ini` には `WezTerm` と `WarpTerminal` の設定例があります。

## ダウンロードした macOS バイナリが起動しない

macOS がダウンロード済みバイナリに quarantine 属性を付けることがあります。削除してから再度実行してください。

```bash
xattr -dr com.apple.quarantine /usr/local/bin/pixelterm
```

## 電子書籍が開けない

- PDF、EPUB、CBZ は MuPDF 対応でビルドされた場合にのみ利用できます。
- ソースからビルドする場合は、`make` を実行する前に MuPDF をインストールしてください。
- 現在のビルドに電子書籍対応がなくても、画像と動画は通常どおり使えます。
- ディレクトリのパスは有効な電子書籍ファイルではありません。ディレクトリはファイルマネージャモードで開かれ、ディレクトリを電子書籍として開こうとすると、存在しないか無効な電子書籍パスと同様に拒否されます。

## 設定ファイルが無視されているように見える

- デフォルトの設定パス: `$XDG_CONFIG_HOME/pixelterm/config.ini`。`XDG_CONFIG_HOME` が未設定または空の場合は `$HOME/.config/pixelterm/config.ini` にフォールバックします。
- カスタム設定パス: `pixelterm --config /path/to/config.ini ...`
- デフォルトの設定ファイルが存在しない場合は無視されますが、`--config` で指定したファイルが存在しない場合はエラーになります。
- 設定の読み込み順は次のとおりです。
  - `[default]`
  - `TERM_PROGRAM`、`LC_TERMINAL`、`TERMINAL_NAME`、`TERM` の順で最初に一致した端末別グループ
- CLI 引数は設定ファイルの読み込み後に解釈されるため、明示した CLI オプションが設定値を上書きします。
- `--preload` や `--alt-screen` などの CLI ブール値には `true/false`、`yes/no`、`on/off`、`1/0` が使えます。

## 動画再生で音が出ない

ローカル再生には音声トラック、SDL2 対応ビルド、利用可能な出力デバイスが必要です。ビルド後に SDL2 を導入した場合は `make clean`、`make` の順に実行し、`bin/pixelterm` を直接実行するか、インストール済みの `pixelterm` を使う場合は `sudo make install` で再インストールしてください。

`SSH_CONNECTION`、`SSH_CLIENT`、`SSH_TTY` のいずれかが設定されている場合、サーバーの音声出力は使いません。クライアントが [BEL2](https://github.com/visionik/bel2) の問い合わせに応答し、48 kHz ステレオ `s16le` のインライン転送に対応している場合のみ音声を再生します。

進捗バーの `No BEL2` は対応する音声出力を検出できなかったことを示します。Kitty の画像表示と音声対応は別です。ローカルに `bel2-run` があれば、`bel2-run ssh arch`（`arch` は接続先に変更）で接続し、tmux/screen の外で再生してください。音声だけで約 2 Mbit/s 必要です。

SSH で Kitty に直接接続すると、既定では表示サイズを保ちながら書き込み速度に合わせて転送解像度を調整します。低速回線では画質が低下します。画像 ID の取得に 2 回失敗すると文字表示に切り替わります。

## パスの扱いが想定と違う

- パスが存在しない、またはアクセスできない場合、PixelTerm-C はエラーで終了します。
- パス自体が `-` で始まる場合は、先に `--` を置いてオプション解析を止めてください。例: `pixelterm -- --config=gallery.txt`
- ディレクトリを渡すと、そのディレクトリを読み込み、ファイルマネージャモードで起動します。
- 起動パスがディレクトリでも有効な電子書籍ファイルでも有効なメディアファイルでもない場合は、そのパスの正規化された親ディレクトリへ戻り、その場所でファイルマネージャモードを開きます。
- `pixelterm` をパスなしで実行すると、カレントディレクトリを対象にファイルマネージャモードで起動します。

## ファイルマネージャやプレビューグリッドの選択状態がおかしい

- 隠しファイルの切り替えやプレビューグリッドのズーム変更のあとで選択がずれたままなら、いったん終了し、同じディレクトリで PixelTerm-C を開き直してください。
- 開き直しても再現する場合は、ディレクトリ、隠しファイル表示の有無、直前に押したキーを控えてから報告してください。
