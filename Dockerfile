FROM devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282

COPY toolchain.lock /tmp/toolchain.lock
RUN /opt/devkitpro/pacman/bin/pacman -Syu --noconfirm \
    && /opt/devkitpro/pacman/bin/pacman -Q $(cut -d ' ' -f 1 /tmp/toolchain.lock) > /tmp/installed.lock \
    && diff -u /tmp/toolchain.lock /tmp/installed.lock \
    && /opt/devkitpro/pacman/bin/pacman -Scc --noconfirm

WORKDIR /work
