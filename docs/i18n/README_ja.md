<div align="center">

<img src="../../assets/logo.png" alt="PixelTerm-C Logo" width="128" height="128" />

# PixelTerm-C

**ターミナルで画像を見て、動画を再生し、電子書籍を読む。**

![Version](https://img.shields.io/badge/Version-v1.9.9-blue)
[![CI](https://github.com/zouyonghe/PixelTerm-C/actions/workflows/static-analysis.yml/badge.svg?branch=main)](https://github.com/zouyonghe/PixelTerm-C/actions/workflows/static-analysis.yml)
[![ライセンス](https://img.shields.io/badge/License-LGPL--3.0%2B-orange)](../../LICENSE)
[![Discord](https://img.shields.io/badge/Discord-Join-5865F2?logo=discord&logoColor=white)](https://discord.gg/KqdXy8MQV)
![QQ](https://img.shields.io/badge/QQ-1259085392-12B7F5?logo=tencentqq&logoColor=white)

[English](../../README.md) · [简体中文](README_zh.md) · **日本語**

[リリース](https://github.com/zouyonghe/PixelTerm-C/releases/latest) · [インストールガイド](../guides/INSTALL_ja.md) · [操作方法](../guides/CONTROLS_ja.md) · [変更履歴](../../CHANGELOG.md)

</div>

![PixelTerm-C のターミナル画面に表示された花火を背景にした人物写真](../../screenshots/2.png)

## 主な機能

- **フォルダの閲覧。** キーボードやマウスでファイルマネージャ、サムネイル一覧、画像の単独表示を切り替えられます。
- **画像の拡大。** 静止画の上でホイールを回すと拡大・縮小でき、中クリックで元のサイズに戻し、ダブルクリックで一覧へ戻れます。
- **動画と電子書籍。** GIF アニメーションと動画を再生できます。動画の音声はローカル、または BEL2 対応の SSH クライアントで聴けます。再生中のシークや電子書籍のページ送りもターミナル内で行えます。
- **表示の調整。** 端末ごとに先読み、ディザリング、ガンマ、色の強調、動画の目標フレームレートを設定できます。

## インストール

**macOS** `arm64` · **Linux** `amd64` / `arm64`

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash
```

インストーラは環境を判別し、`SHA256SUMS` でダウンロードしたファイルを検証して、最新版を `/usr/local/bin/pixelterm` にインストールします。

インストールされるのはバイナリのみです。[必要なライブラリと環境別の注意点](../guides/INSTALL_ja.md)を事前にご確認ください。

<details>
<summary>Arch Linux · AUR</summary>

```bash
paru -S pixelterm-c
# または
yay -S pixelterm-c
```

</details>

<details>
<summary>ユーザー専用のディレクトリにインストール</summary>

```bash
mkdir -p "$HOME/.local/bin"
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --bin-dir "$HOME/.local/bin"
```

</details>

## クイックスタート

```bash
pixelterm .
pixelterm photo.jpg
pixelterm movie.mp4
pixelterm book.pdf
pixelterm --help
```

<kbd>?</kbd> でショートカットを表示し、<kbd>Esc</kbd> で終了します。強制終了には <kbd>Ctrl</kbd> + <kbd>C</kbd> を使います。

パスが `-` で始まる場合は、その前に `--` を挿入します。例： `pixelterm -- -photo.jpg`

## 形式と互換性

| 種類 | 主な形式 | 備考 |
| --- | --- | --- |
| 画像 | JPEG, PNG, GIF, BMP, WebP, TIFF | GIF アニメーションにも対応 |
| 動画 | MP4, MKV, AVI, MOV, WebM, MPEG, MPG, M4V | ローカル音声には SDL 3.2 以降が必要。SSH 音声には BEL2 対応クライアントが必要。 |
| 電子書籍 | PDF, EPUB, CBZ | MuPDF 対応ビルドが必要 |

描画プロトコルは自動で選択されます。テキスト表示を試すには `pixelterm --protocol text photo.jpg` を実行してください。

## 設定

リポジトリのルートで[設定例](../../config.example.ini)をコピーします。既存の設定は上書きしません。

```bash
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/pixelterm"
mkdir -p "$config_dir"
cp -n config.example.ini "$config_dir/config.ini"
```

共通設定は `[default]` に、端末別の設定は端末名のセクションに記述します。別のファイルは `--config` で指定できます。コマンドラインの指定が優先されます。

## ソースからビルド

お使いの環境に合わせて依存パッケージをインストールしてください。ビルド時に MuPDF が検出されると、電子書籍の閲覧機能が有効になります。

<details>
<summary>Ubuntu / Debian</summary>

```bash
# FFmpeg 5.1 以上が必要です（Ubuntu 24.04 以降 / Debian 12 以降。Ubuntu 22.04 ではより新しい FFmpeg を導入してください）
sudo apt-get install libchafa-dev libglib2.0-dev libgdk-pixbuf-2.0-dev libavformat-dev libavcodec-dev libswscale-dev libavutil-dev libswresample-dev pkg-config build-essential
# 任意: ローカル動画の音声出力
sudo apt-get install libsdl3-dev  # SDL >= 3.2 (Ubuntu 26.04+ / Debian 13+)
# 電子書籍を読む場合
sudo apt-get install libmupdf-dev
```

</details>

<details>
<summary>Arch Linux</summary>

```bash
sudo pacman -S chafa glib2 gdk-pixbuf2 ffmpeg pkgconf base-devel
# 任意: ローカル動画の音声出力
sudo pacman -S sdl3
# 電子書籍を読む場合
sudo pacman -S mupdf
```

</details>

<details>
<summary>macOS · Homebrew</summary>

```bash
brew install chafa glib gdk-pixbuf ffmpeg pkg-config
# 任意: ローカル動画の音声出力
brew install sdl3
# 電子書籍を読む場合
brew install mupdf
```

</details>

```bash
git clone https://github.com/zouyonghe/PixelTerm-C.git
cd PixelTerm-C
make
./bin/pixelterm --help
```

`make test` でビルドを検証できます。システム全体にインストールするには `sudo make install` を実行します。

## ドキュメント

| ガイド | 内容 |
| --- | --- |
| [インストール](../guides/INSTALL_ja.md) | 必要なライブラリ、バージョン指定、手動検証 |
| [使い方](../guides/USAGE_ja.md) | コマンドラインオプションと使用例 |
| [操作方法](../guides/CONTROLS_ja.md) | モード別のキーとマウス操作 |
| [対応端末](../guides/TERMINAL_PROTOCOL_SUPPORT_ja.md) | 描画プロトコルとフォールバック |
| [トラブルシューティング](../guides/TROUBLESHOOTING_ja.md) | 表示と再生の問題 |

[ドキュメント一覧](../README.md) · [開発ガイド（英語）](../development/DEVELOPMENT.md)

## コミュニティ

- **Discord**: [Discord サーバーに参加](https://discord.gg/KqdXy8MQV)
- **QQ**: `1259085392`

## ライセンス

[LGPL-3.0-or-later](../../LICENSE)
