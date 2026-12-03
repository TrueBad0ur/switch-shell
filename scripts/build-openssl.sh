#!/usr/bin/env bash
set -euo pipefail
version=3.5.10
archive="openssl-$version.tar.gz"
curl --fail --location --retry 3 "https://github.com/openssl/openssl/releases/download/openssl-$version/$archive" -o "/tmp/$archive"
echo "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03  /tmp/$archive" | sha256sum -c -
tar -xzf "/tmp/$archive" -C /tmp
cd "/tmp/openssl-$version"
patch -p1 < /tmp/openssl-switch.patch
export PATH="/opt/devkitpro/devkitA64/bin:$PATH"
export CC=aarch64-none-elf-gcc AR=aarch64-none-elf-ar RANLIB=aarch64-none-elf-ranlib
./Configure linux-aarch64 --prefix=/opt/devkitpro/portlibs/switch --libdir=lib \
  --with-rand-seed=none no-shared no-dso no-engine no-module no-tests no-asm \
  no-async no-secure-memory no-ui-console no-posix-io no-sock no-dgram \
  -D__SWITCH__ -DNO_SYSLOG -I/opt/devkitpro/libnx/include \
  -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -ftls-model=local-exec \
  -ffunction-sections -fdata-sections
make -j2 build_libs > /tmp/openssl-build.log 2>&1 || { tail -60 /tmp/openssl-build.log; exit 1; }
make install_dev > /tmp/openssl-install.log 2>&1 || { tail -40 /tmp/openssl-install.log; exit 1; }
mkdir -p /opt/devkitpro/portlibs/switch/licenses/switch-openssl
cp LICENSE.txt /opt/devkitpro/portlibs/switch/licenses/switch-openssl/LICENSE.txt
rm -rf "/tmp/openssl-$version" "/tmp/$archive"
