#!/usr/bin/env bash
set -euo pipefail
cd /work
cp LICENSE romfs/licenses/Switch-Shell.txt
for package in switch-openssl switch-freetype switch-bzip2 switch-libpng switch-sdl2_ttf switch-zlib; do
  cp -R "/opt/devkitpro/portlibs/switch/licenses/$package" romfs/licenses/
done
cmake -S . -B build-switch -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-switch -j2
mkdir -p dist
cp build-switch/switch-shell.nro dist/switch-shell.nro
(cd dist && sha256sum switch-shell.nro > SHA256SUMS)
{
  echo 'Vendored libssh2 1.11.1 (OpenSSL 3.5.10 backend); libvterm 0.3.3'
  /opt/devkitpro/pacman/bin/pacman -Q $(cut -d ' ' -f 1 toolchain.lock)
} > dist/build-info.txt
