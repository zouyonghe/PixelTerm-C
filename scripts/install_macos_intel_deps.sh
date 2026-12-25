#!/usr/bin/env bash
# Intel CI only: Homebrew's Python build collides with the runner's Python installation.
set -euo pipefail

cd "${RUNNER_TEMP}"
macports_pkg=MacPorts-2.12.7-15-Sequoia.pkg
curl --fail --location --retry 3 --output "${macports_pkg}" \
  "https://github.com/macports/macports-base/releases/download/v2.12.7/${macports_pkg}"
echo "87b2e87ed7adc4aca947b42eb7ff991614cc0edfccb486237f2bbc75f28aae63  ${macports_pkg}" | shasum -a 256 -c -
sudo installer -pkg "${macports_pkg}" -target /
port=/opt/local/bin/port

install_port() {
  local dep
  for dep in "$@"; do
    # Prefer native x86_64 binary archives, fall back to +universal archives if
    # x86_64 lags behind, and finally allow building missing ports from source.
    sudo "$port" -b install "$dep" ||
      sudo "$port" -b install "$dep" +universal ||
      sudo "$port" install "$dep"
  done
}

install_port pkgconf xz python314 cairo glib2 gdk-pixbuf2

# Build only libchafa against the MacPorts libraries.
curl --fail --location --retry 3 --output chafa-1.18.3.tar.xz \
  https://github.com/hpjansson/chafa/releases/download/1.18.3/chafa-1.18.3.tar.xz
echo 'fb995ef21dce6c73dd0dd454ba3e0f7fac08e053ea16060a2e5ce69a3746ee27  chafa-1.18.3.tar.xz' | shasum -a 256 -c -
tar -xJf chafa-1.18.3.tar.xz
(
  cd chafa-1.18.3
  ./configure --prefix=/opt/local --without-tools --disable-gtk-doc --disable-man
  make -j"$(sysctl -n hw.ncpu)"
  sudo make install
)

install_port autoconf automake libtool meson nasm ninja clang-18
sudo "$port" install dav1d libmodplug mpg123
# FFmpeg's optional SVG decoder fails its configure probe on Intel runners.
ffmpeg_portfile="$(sudo find /opt/local/var/macports/sources -path '*/multimedia/ffmpeg/Portfile' -print -quit)"
if [ -z "$ffmpeg_portfile" ]; then
  echo 'MacPorts FFmpeg Portfile not found' >&2
  exit 1
fi
sudo /usr/bin/sed -i '' '/^[[:space:]]*--enable-librsvg[[:space:]]*\\[[:space:]]*$/d' "$ffmpeg_portfile"
sudo /usr/bin/awk '!/^[[:space:]]*#/ && /--enable-librsvg/ {
  print "Unexpected FFmpeg SVG option in " FILENAME ":" FNR > "/dev/stderr"
  exit 1
}' "$ffmpeg_portfile"
sudo "$port" install ffmpeg
install_port mupdf
