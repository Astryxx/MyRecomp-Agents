#!/bin/sh
# Builds the Linux graphics dependencies into ~/myrecomp-deps/prefix (CMake's RECOMP_DEPS):
# DXVK-native (Direct3D 11 on Vulkan, SDL3 window integration) and vkd3d (vkd3d-utils
# provides D3DCompile). See docs/linux.md for the system packages this needs first.
set -e
D=${RECOMP_DEPS_DIR:-$HOME/myrecomp-deps}
mkdir -p "$D" && cd "$D"

[ -d dxvk ] || git clone -q --recursive --depth 1 --branch v3.1.1 https://github.com/doitsujin/dxvk.git dxvk
# the tag must name the commit that was tested: a moved tag stops the script
if [ "$(git -C dxvk rev-parse HEAD)" != b1a1c99ab52b687cf950d62c88bc2fa316b41663 ]; then
    echo "dxvk: v3.1.1 is not the expected commit b1a1c99a" >&2
    exit 1
fi
cd dxvk
[ -d build ] || meson setup build --buildtype=release --prefix="$D/prefix" \
    -Dnative_sdl3=enabled -Dnative_sdl2=disabled -Dnative_glfw=disabled
ninja -C build install

cd "$D"
# a failed download keeps only the .part file, and a damaged archive stops the script
if [ ! -f vkd3d-2.1.tar.xz ]; then
    curl -fsSL -o vkd3d-2.1.tar.xz.part https://dl.winehq.org/vkd3d/source/vkd3d-2.1.tar.xz
    mv vkd3d-2.1.tar.xz.part vkd3d-2.1.tar.xz
fi
if ! echo "7510146aff2adfb4ae07ab890701a607e5ff7c66e57100cfc9f630ec92eeda6a  vkd3d-2.1.tar.xz" | sha256sum -c --quiet -; then
    echo "vkd3d-2.1.tar.xz: wrong SHA-256. Delete the file and start the script again." >&2
    exit 1
fi
[ -d vkd3d-2.1 ] || tar xf vkd3d-2.1.tar.xz
cd vkd3d-2.1
[ -f Makefile ] || ./configure --prefix="$D/prefix" --disable-tests --without-ncurses --without-xcb
make -j"$(nproc)"
make install
echo "installed to $D/prefix"
