#!/bin/sh
# Builds the Linux release program in Valve's Steam Runtime 3 "sniper" SDK (Debian 11, glibc 2.31),
# so that the package runs on older distributions and on the Steam Deck. Needs rootless podman.
#   sh tools/build_sniper.sh
#   RECOMP_DEPS_DIR=~/myrecomp-deps-sniper BKR_BUILD_DIR=build/linux-sniper \
#       BKR_OUT_DIR=out/linux-sniper BKR_LLVM_DIR=<LLVM>/bin sh tools/package_linux.sh <version>
# In the container: gcc-14 with a static libstdc++ (the player's system can have an older one),
# SDL 3.4.16 (the version of the Windows build) and DXVK and vkd3d (tools/linux_deps.sh), all in
# ~/myrecomp-deps-sniper. The SDL3 of the SDK is not used: it needs X11, Wayland, PulseAudio,
# ALSA and libdecor at load time. A build from the SDL source loads them only when it uses them.
# The result is out/linux-sniper/MyRecompAgents, the input of tools/package_linux.sh (its llvm/bin
# links point to nothing: the package gets the compiler from BKR_LLVM_DIR). SNIPER_IMAGE names a
# different SDK image.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
image=${SNIPER_IMAGE:-registry.gitlab.steamos.cloud/steamrt/sniper/sdk@sha256:ee829e4437aa6470b1c094ce52b99f4723ac4b32ccd0c8e13e8750a9949d728c}
deps=${RECOMP_SNIPER_DEPS_DIR:-$HOME/myrecomp-deps-sniper}
# the container sees only the home folder
for d in "$root" "$deps"; do
    case $d in
        "$HOME"/*) ;;
        *) echo "build_sniper.sh: $d must be in your home folder: the container sees only that" >&2; exit 1 ;;
    esac
done
command -v podman > /dev/null || { echo "build_sniper.sh: podman is missing" >&2; exit 1; }
mkdir -p "$deps"
# -e BKR_VERSION without a value passes the variable only if it is set. label=disable: on a system
# with SELinux, the container may not read the home folder otherwise (and :z would relabel all of it).
podman run --rm --userns=keep-id --security-opt label=disable -v "$HOME:$HOME" -w "$root" -e HOME="$HOME" -e BKR_VERSION \
    -e RECOMP_DEPS_DIR="$deps" -e CC=gcc-14 -e CXX=g++-14 -e LDFLAGS="-static-libstdc++ -static-libgcc" \
    -e PKG_CONFIG_PATH="$deps/prefix/lib/pkgconfig" "$image" sh -ec '
        D=$RECOMP_DEPS_DIR
        sdl=SDL3-3.4.16
        if [ ! -f "$D/$sdl.tar.gz" ]; then
            curl -fsSL -o "$D/$sdl.tar.gz.part" https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/$sdl.tar.gz
            mv "$D/$sdl.tar.gz.part" "$D/$sdl.tar.gz"
        fi
        echo "7322236cd12090c3eb40b9728be4d49c76f66ad17d04369584d4ecad5cf77c68  $D/$sdl.tar.gz" | sha256sum -c --quiet -
        [ -d "$D/$sdl" ] || tar xf "$D/$sdl.tar.gz" -C "$D"
        [ -f "$D/$sdl/build/build.ninja" ] || cmake -S "$D/$sdl" -B "$D/$sdl/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INSTALL_PREFIX="$D/prefix" -DCMAKE_INSTALL_LIBDIR=lib -DSDL_SHARED=ON -DSDL_STATIC=OFF \
            -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_DEPS_SHARED=ON
        ninja -C "$D/$sdl/build" install
        sh tools/linux_deps.sh
        cmake -S . -B build/linux-sniper -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=g++-14 \
            -DCMAKE_PREFIX_PATH="$D/prefix" -DRECOMP_DEPS="$D/prefix" -DRECOMP_OUT="$PWD/out/linux-sniper"
        ninja -C build/linux-sniper'
echo "built $root/out/linux-sniper/MyRecompAgents"
