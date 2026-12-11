#!/bin/sh
# Collects a playable Linux build into dist/MyRecompAgents-linux and packs it into
# dist/MyRecompAgents-<version>-linux-x86_64.tar.gz. The package contains no game code and
# no game data.
#   sh tools/package_linux.sh [version]
# BKR_LLVM_DIR=<official LLVM>/bin names the compiler to include. A distribution's clang does
# not work in a package, because it needs the distribution's shared LLVM libraries.
# RECOMP_DEPS_DIR names the folder of tools/linux_deps.sh (default ~/myrecomp-deps): the package
# takes the licenses of DXVK and vkd3d and the vkd3d source from there. BKR_BUILD_DIR and BKR_OUT_DIR
# name the build folder and the output folder (default build/linux-clang and out/linux; the release
# build of tools/build_sniper.sh uses build/linux-sniper and out/linux-sniper). Needs patchelf.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
version=${1:-dev}
name=MyRecompAgents-$version-linux-x86_64
dist="$root/dist/MyRecompAgents-linux"
build=${BKR_BUILD_DIR:-build/linux-clang}
out=${BKR_OUT_DIR:-out/linux}
case $build in /*) ;; *) build=$root/$build ;; esac   # relative to the repository
case $out in /*) ;; *) out=$root/$out ;; esac
exe="$out/MyRecompAgents"
deps=${RECOMP_DEPS_DIR:-$HOME/myrecomp-deps}
deps=$(cd "$deps" 2>/dev/null && pwd -P) || { echo "package_linux.sh: no folder ${RECOMP_DEPS_DIR:-$HOME/myrecomp-deps} (RECOMP_DEPS_DIR)" >&2; exit 1; }
vkd3d=vkd3d-2.1   # the version of tools/linux_deps.sh
fail() { echo "package_linux.sh: $1" >&2; exit 1; }

[ -x "$exe" ] || fail "no $exe: build first (docs/linux.md)"
command -v patchelf >/dev/null || fail "patchelf is missing"
# Never package a program with the game's code in it (BKR_STATIC_GAME links generated/). Only an
# explicit false value in the cache passes, and the program must not have the table of the
# generated code (a different build folder can write the same output folder).
cache="$build/CMakeCache.txt"
[ -f "$cache" ] || fail "no $cache: cannot check BKR_STATIC_GAME"
static=$(sed -n 's/^BKR_STATIC_GAME:[A-Z]*=//p' "$cache" | tr '[:lower:]' '[:upper:]')
case $static in
    OFF | 0 | FALSE | NO | N) ;;
    *) fail "BKR_STATIC_GAME is '$static' in $cache: the program can contain game code" ;;
esac
if nm "$exe" 2>/dev/null | grep -q ' g_ppcRegionCode$'; then fail "$exe contains game code (g_ppcRegionCode)"; fi
llvm=${BKR_LLVM_DIR:-}
[ -x "$llvm/clang" ] && [ -x "$llvm/ld.lld" ] || fail "set BKR_LLVM_DIR to the bin folder of an official LLVM release"
for t in clang ld.lld; do
    if ldd "$llvm/$t" | grep -qE 'libLLVM|libclang'; then fail "$llvm/$t needs shared LLVM libraries: use an official LLVM release"; fi
done

# from scratch, so nothing of a test run (module/, nand/, logs) gets in
rm -rf "$dist"
mkdir -p "$dist/lib" "$dist/llvm/bin" "$dist/fonts" "$dist/shadercache"
cp "$exe" "$dist/MyRecompAgents"
# debug information holds build paths; RUNPATH names only the bundled libraries
strip --strip-debug "$dist/MyRecompAgents"
patchelf --set-rpath '$ORIGIN/lib' "$dist/MyRecompAgents"
[ "$(stat -c %s "$dist/MyRecompAgents")" -lt 31457280 ] || fail "MyRecompAgents is larger than 30 MB: does it contain game code?"

# the libraries the game finds in the build prefix, and SDL3 (not on every distribution)
# The licenses and the vkd3d source come from $deps, so DXVK and vkd3d must come from there too.
# SDL3 can also be the distribution's.
ldd "$exe" | awk '/dxvk|vkd3d|SDL3/ { print $3 }' | while read -r lib; do
    real=$(readlink -f "$lib")
    case $real in
        "$deps"/*) ;;
        /usr/*/libSDL3.so* | /lib*/libSDL3.so*) ;;
        *) fail "$lib ($real) is not in $deps: set RECOMP_DEPS_DIR to the folder of the build" ;;
    esac
    cp -L "$lib" "$dist/lib/$(basename "$lib")"
    strip --strip-debug "$dist/lib/$(basename "$lib")"
    patchelf --set-rpath '$ORIGIN' "$dist/lib/$(basename "$lib")"
done
for l in dxvk_d3d11 dxvk_dxgi vkd3d SDL3; do
    ls "$dist/lib/" | grep -q "$l" || fail "lib$l was not found"
done

# the compiler that builds the game code on the player's PC
for t in clang ld.lld; do
    cp -L "$llvm/$t" "$dist/llvm/bin/$t"
    strip --strip-all "$dist/llvm/bin/$t"
done
echo "bundled: $("$dist/llvm/bin/clang" --version | head -n 1)"
cp "$root/packaging/LLVM-LICENSE.TXT" "$dist/llvm/"
cp "$root/packaging/fonts/NotoSansJP-Regular.otf" "$root/packaging/fonts/NotoSansJP-OFL.txt" "$dist/fonts/"
cp "$root/README.md" "$root/LICENSE" "$dist/"
cp "$root/docs/linux.md" "$dist/LINUX.md"

# The licenses of the bundled libraries. vkd3d is LGPL-2.1-or-later, so its source code goes with
# the binaries.
mkdir -p "$dist/licenses/dxvk" "$dist/licenses/vkd3d" "$dist/licenses/SDL3" "$dist/licenses/imgui" "$dist/licenses/nod"
cp "$root/packaging/nod-LICENSES.txt" "$dist/licenses/nod/LICENSES.txt"
cp "$root/packaging/NOTICES-linux.txt" "$dist/licenses/NOTICES.txt"
cp "$build/_deps/imgui-src/LICENSE.txt" "$dist/licenses/imgui/" || fail "no Dear ImGui license in $build/_deps"
cp "$deps/dxvk/LICENSE" "$dist/licenses/dxvk/" || fail "no $deps/dxvk/LICENSE (tools/linux_deps.sh)"
for f in LICENSE COPYING AUTHORS; do
    cp "$deps/$vkd3d/$f" "$dist/licenses/vkd3d/" || fail "no $deps/$vkd3d/$f (tools/linux_deps.sh)"
done
cp "$deps/$vkd3d.tar.xz" "$dist/licenses/vkd3d/" || fail "no $deps/$vkd3d.tar.xz (tools/linux_deps.sh)"
# SDL3: built from its source in the dependency folder (tools/build_sniper.sh), or the distribution's
sdl=$(readlink -f "$(ldd "$exe" | awk '/libSDL3/ { print $3 }')")
sdl_version=   # set only for an SDL of the dependency folder
case $sdl in
    "$deps"/*)
        sdl_version=3.${sdl##*/libSDL3.so.0.}
        cp "$deps/SDL3-$sdl_version/LICENSE.txt" "$dist/licenses/SDL3/" || fail "no $deps/SDL3-$sdl_version/LICENSE.txt"
        sdl_note="SDL $sdl_version, built from its source code by tools/build_sniper.sh. zlib license:
    SDL3/LICENSE.txt. Source code: https://github.com/libsdl-org/SDL/tree/release-$sdl_version" ;;
    /usr/* | /lib*)
        for f in /usr/share/doc/libsdl3-0/copyright /usr/share/licenses/sdl3/LICENSE.txt; do
            if [ -f "$f" ]; then cp "$f" "$dist/licenses/SDL3/"; break; fi
        done
        sdl_note="SDL 3, from the distribution that built this package. zlib license and the licenses of
    its parts: SDL3/." ;;
    *) fail "libSDL3 ($sdl) is neither in $deps nor a library of the system" ;;
esac
[ -n "$(ls "$dist/licenses/SDL3")" ] || fail "the license file of SDL3 ($sdl) was not found"
cat > "$dist/licenses/README.txt" <<EOF
Third-party software in this package

lib/libdxvk_d3d11.so.0, lib/libdxvk_dxgi.so.0
    DXVK 3.1.1 (Direct3D 11 on Vulkan). zlib license: dxvk/LICENSE.
    Source code: https://github.com/doitsujin/dxvk/tree/v3.1.1

lib/libvkd3d-utils.so.1, lib/libvkd3d-shader.so.1, lib/libvkd3d.so.1
    vkd3d ${vkd3d#vkd3d-} (the shader compiler). GNU Lesser General Public License 2.1 or later:
    vkd3d/LICENSE, vkd3d/COPYING and vkd3d/AUTHORS. vkd3d/$vkd3d.tar.xz is the source code of
    these files. tools/linux_deps.sh built them with
    "./configure --disable-tests --without-ncurses --without-xcb". You can replace them with
    your own build.

lib/libSDL3.so.0
    $sdl_note

MyRecompAgents (linked into the program)
    Dear ImGui (the launcher and the settings). MIT license: imgui/LICENSE.txt.
    nod (the disc image reader), with the Rust crates and the C libraries in it (bzip2,
    liblzma, zlib, zstd): nod/LICENSES.txt. Source code: https://github.com/encounter/nod

llvm/bin/clang, llvm/bin/ld.lld
    LLVM. Apache License 2.0 with LLVM exceptions: ../llvm/LLVM-LICENSE.TXT.

fonts/NotoSansJP-Regular.otf
    Noto Sans JP. SIL Open Font License 1.1: ../fonts/NotoSansJP-OFL.txt.

NOTICES.txt
    The notices for code from other projects in the files above: the fonts of Dear
    ImGui, the FXAA and CAS shaders and the Unicode tables of the C++ standard library
    in the program, parts of SDL, DXVK and vkd3d, the Rust standard library in nod, and
    parts of LLVM. It describes the release build.
EOF

# Shader cache: the GX states recorded in data/shadercache and by the development builds,
# compiled here, so a new install does not compile them during play.
for k in vs_keys.bin ps_keys.bin; do
    cat "$root/data/shadercache/$k" "$out/shadercache/$k" "$root/out/shadercache/$k" 2>/dev/null > "$dist/shadercache/$k" || true
done
[ -s "$dist/shadercache/vs_keys.bin" ] || fail "no recorded shaders: put vs_keys.bin and ps_keys.bin in data/shadercache or out/shadercache"
"$dist/MyRecompAgents" --precompile-shaders "$dist/shadercache" || fail "shader precompilation failed"
rm -f "$dist/MyRecompAgents.log" "$dist/config.ini"

# docs/linux.md promises glibc 2.34 and the libstdc++ of GCC 12 (GLIBCXX_3.4.30). A release version
# (vX.Y.Z without a suffix) must not need more: a package of a normal build needs the glibc of its
# build system.
needs() { objdump -T "$dist/MyRecompAgents" "$dist"/lib/* "$dist"/llvm/bin/* 2>/dev/null | grep -o "$1[0-9.]*" | sed "s/$1//" | sort -u -V | tail -n 1; }
glibc=$(needs GLIBC_); cxx=$(needs GLIBCXX_)
echo "the package needs glibc $glibc and GLIBCXX ${cxx:-(none)}"
newer() { [ "$(printf '%s\n%s\n' "$1" "$2" | sort -V | tail -n 1)" != "$2" ]; }   # $1 newer than $2
case $version in
    *-* | v*[!0-9.]*) ;;
    v[0-9]*.[0-9]*.[0-9]*)
        if newer "$glibc" 2.34 || newer "${cxx:-0}" 3.4.30; then
            fail "a release must run with glibc 2.34 and GLIBCXX_3.4.30: package the release build (docs/linux.md)"
        fi
        # packaging/NOTICES-linux.txt lists the third-party code of these builds of SDL and LLVM
        [ "${sdl_version:-}" = 3.4.16 ] || fail "a release needs SDL 3.4.16 from $deps (tools/build_sniper.sh): packaging/NOTICES-linux.txt describes that build"
        "$dist/llvm/bin/clang" --version | head -n 1 | grep -q '^clang version 23\.1\.7 (' &&
            "$dist/llvm/bin/ld.lld" --version | head -n 1 | grep -q '^LLD 23\.1\.7 (' ||
            fail "a release needs LLVM 23.1.7: packaging/NOTICES-linux.txt describes its binaries" ;;
esac

cd "$root/dist"
rm -f "$name.tar.gz" "$name.tar.gz.sha256"
tar --owner=0 --group=0 --numeric-owner --transform "s,^MyRecompAgents-linux,MyRecompAgents," -czf "$name.tar.gz" MyRecompAgents-linux
sha256sum "$name.tar.gz" > "$name.tar.gz.sha256"
echo "packaged to $root/dist/$name.tar.gz"
