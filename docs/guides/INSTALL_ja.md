# インストールガイド

[English](INSTALL.md) · [简体中文](INSTALL_zh.md) · **日本語**

[← PixelTerm-C](../i18n/README_ja.md) · [リリース一覧](https://github.com/zouyonghe/PixelTerm-C/releases)

## インストールの前に

インストーラが取得するのはビルド済みのバイナリのみです。Chafa、GLib、GDK Pixbuf、FFmpeg などの共有ライブラリを別途用意してください。電子書籍対応版には MuPDF も必要です。ライブラリのパスやバージョンが異なる場合は、README の手順でソースからビルドしてください。

| 環境 | ビルド環境 | 確認事項 |
| --- | --- | --- |
| macOS · Apple Silicon | Homebrew | ライブラリの場所： `/opt/homebrew` |
| macOS · Intel | MacPorts | ライブラリの場所： `/opt/local/lib` |
| Linux · amd64 | Arch Linux | 他のディストリビューションではライブラリのバージョンを確認してください。 |
| Linux · arm64 | Arch Linux ARM | v1.9.0 は MuPDF 非対応です。動画は再生できます。 |

### Intel Mac と Homebrew

Intel 向けのビルド環境で、Homebrew が Python 3.15 のリンクを作成する際に既存の Python と競合したため、配布用のビルドを MacPorts に切り替えました。Chafa はソースからビルドし、`/opt/local` にインストールします。配布バイナリは `/usr/local` にある Homebrew のライブラリを参照しません。必要な依存関係を用意できる場合は、Homebrew でのローカルビルドも試せます。

- **v1.8.15** · Intel 版は `/usr/local` の Homebrew ライブラリを使います。
- **v1.8.16 / v1.8.17** · Intel 版は `/opt/local/lib` を使います。最初に公開された v1.8.17 の Intel 版には閲覧機能が含まれず、MuPDF を追加するだけでは有効になりません。PDF、EPUB、CBZ を読むには MuPDF を用意してソースからビルドしてください。
- **v1.9.0+** · Intel 版は `/opt/local/lib` を使い、MuPDF による電子書籍閲覧に対応しています。

[Homebrew のサポート区分](https://docs.brew.sh/Support-Tiers) · [ビルドログ](https://github.com/zouyonghe/PixelTerm-C/actions/runs/50630702888)

## スクリプトでインストール

まずダウンロード元とインストール先を確認します。スクリプトは `SHA256SUMS` を使ってファイルを検証し、書き込み権限が必要な場合のみ `sudo` を使います。

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --dry-run
```

以下のいずれかを実行します。

```bash
# 最新版
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash

# バージョン指定の例
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --version v1.9.0

# インストール先の指定
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --bin-dir "$HOME/.local/bin"
```

## 手動でダウンロードして検証

空のディレクトリで、`asset` を環境に合ったファイル名に変更してから実行してください。バイナリとチェックサムは同じリリースから取得します。

| | amd64 | arm64 |
| --- | --- | --- |
| macOS | `pixelterm-amd64-macos` | `pixelterm-arm64-macos` |
| Linux | `pixelterm-amd64-linux` | `pixelterm-arm64-linux` |

```bash
(
  set -eu
  asset=pixelterm-amd64-linux
  url=https://github.com/zouyonghe/PixelTerm-C/releases/latest/download
  curl -fLO "$url/SHA256SUMS"
  curl -fLO "$url/$asset"
  grep "  $asset$" SHA256SUMS > selected.sha256
  case "$asset" in
    *-macos) shasum -a 256 -c selected.sha256 ;;
    *-linux) sha256sum -c selected.sha256 ;;
    *) exit 1 ;;
  esac
  sudo install -m 755 "$asset" /usr/local/bin/pixelterm
)
```

## インストールの確認

```bash
pixelterm --version
pixelterm --help
```

macOS では `otool -L "$(command -v pixelterm)"` で必要なライブラリのパスを確認できます。起動がブロックされた場合は、配布元とチェックサムを確認してから「システム設定 → プライバシーとセキュリティ」で許可してください。その他の問題は[トラブルシューティング](TROUBLESHOOTING_ja.md)を参照してください。

## クロスコンパイル

実験的な機能です。ビルド環境に対象アーキテクチャ用のツールチェーンとライブラリを用意してください。

```bash
make CC=aarch64-linux-gnu-gcc ARCH=aarch64
```
