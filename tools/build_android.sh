#!/bin/sh
# Builds the Android app (arm64-v8a) in Linux or WSL 2. See docs/android.md.
#   sh tools/build_android.sh [repository folder]
# 1. The dependencies, when they are missing: SDL 3.4.16, DXVK 3.1.1 with tools/android/dxvk-android.patch,
#    vkd3d 2.1, nod v2.0.0-alpha.12, libadrenotools and Turnip (Mesa 26.3.2), from their source code,
#    into ~/myrecomp-deps-android/prefix (RECOMP_ANDROID_DEPS_DIR). Each download has a SHA-256
#    check or a commit check.
# 2. The runtime (libmain.so) with the NDK's CMake toolchain, in ~/myrecomp-android-build/runtime
#    (RECOMP_ANDROID_BUILD_DIR). The script reads the source code from the repository folder: the
#    argument, else the repository of the script.
# 3. The Gradle project in ~/myrecomp-android-build/gradle: android/, SDL's Java code and Gradle
#    wrapper (from the SDL source), the stripped libraries in jniLibs/arm64-v8a, and the shipped
#    files in assets/ with assets/manifest.txt.
# 4. Gradle's assembleDebug, and checks of the APK. The result is
#    out/android/MyRecompAgents-<version>-arm64-debug.apk in the repository.
# BKR_VERSION names the version (default "dev"). ANDROID_HOME names the Android SDK (default
# ~/android-sdk) with NDK 28.2.13676358, platform 35 and build-tools 35.0.0. JAVA_HOME names a JDK 17
# (default /usr/lib/jvm/java-17-openjdk-amd64 if it is there). nod needs rustup
# (https://rustup.rs): the script installs Rust 1.93.1 and its Android target with it. Turnip needs
# bison, flex, glslangValidator 12.2 or later, and Python 3 with mako, yaml and packaging. At the
# first build, Gradle downloads its distribution and the Android Gradle Plugin.
set -e
fail() { echo "build_android.sh: $1" >&2; exit 1; }

[ "$(uname -s)" = Linux ] || fail "run the script in Linux or WSL 2"
root=${1:-$(dirname "$0")/..}
root=$(cd "$root" 2>/dev/null && pwd) || fail "no folder ${1:-}"
[ -f "$root/CMakeLists.txt" ] && [ -d "$root/android" ] || fail "$root is not the repository"
version=${BKR_VERSION:-dev}
case $version in
    "" | *[!A-Za-z0-9._+-]*) fail "BKR_VERSION '$version' can contain only letters, digits and . _ + -" ;;
esac

SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/android-sdk}}
NDK=$SDK/ndk/28.2.13676358
API=30   # minSdk of android/app/build.gradle
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
BT=$SDK/build-tools/35.0.0
D=${RECOMP_ANDROID_DEPS_DIR:-$HOME/myrecomp-deps-android}
P=$D/prefix
B=${RECOMP_ANDROID_BUILD_DIR:-$HOME/myrecomp-android-build}
[ -x "$TC/clang" ] || fail "no NDK 28.2.13676358 in $SDK/ndk (ANDROID_HOME)"
[ -d "$SDK/platforms/android-35" ] || fail "no platform android-35 in $SDK (ANDROID_HOME)"
[ -x "$BT/aapt2" ] && [ -x "$BT/zipalign" ] || fail "no build-tools 35.0.0 in $SDK (ANDROID_HOME)"
for t in cmake ninja meson python3 curl git tar sha256sum make unzip; do
    command -v $t > /dev/null || fail "$t is missing (docs/android.md)"
done
if [ -z "${JAVA_HOME:-}" ] && [ -x /usr/lib/jvm/java-17-openjdk-amd64/bin/java ]; then
    export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
fi
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -version > /dev/null 2>&1 || fail "no Java: install a JDK 17 or set JAVA_HOME"
# the notices of the APK (assets/licenses/NOTICES.txt and assets/licenses/nod/LICENSES.txt)
for f in NOTICES-android.txt nod-LICENSES-android.txt; do
    [ -f "$root/packaging/$f" ] || fail "packaging/$f is missing: the APK needs it for the notices of the third-party code"
done
# Mesa's build tools, checked now when Turnip must be built: the other builds take long
if [ ! -f "$P/lib/libvulkan_freedreno.so" ]; then
    missing=""
    for t in bison:bison flex:flex glslangValidator:glslang-tools; do
        command -v "${t%%:*}" > /dev/null || missing="$missing ${t#*:}"
    done
    for m in mako yaml packaging; do
        python3 -c "import $m" 2> /dev/null || missing="$missing python3-$m"
    done
    [ -z "$missing" ] || fail "Turnip (Mesa) needs these packages (Ubuntu names):$missing. Install them, then start the script again."
fi
mkdir -p "$D" "$P" "$B"

# download <url> <file> <SHA-256>: a failed download keeps only the .part file, and a damaged
# file stops the script
download() {
    if [ ! -f "$2" ]; then
        curl -fsSL -o "$2.part" "$1"
        mv "$2.part" "$2"
    fi
    echo "$3  $2" | sha256sum -c --quiet - || fail "$2: wrong SHA-256. Delete the file and start the script again."
}

# check_align <library>: every LOAD segment is aligned to 16 KiB, for phones with 16 KiB memory pages
check_align() {
    segments=0
    for align in $("$TC/llvm-readelf" -lW "$1" | awk '$1 == "LOAD" { print $NF }'); do
        [ $((align)) -ge 16384 ] || fail "$1: a LOAD segment has the alignment $align, not 16 KiB"
        segments=$((segments + 1))
    done
    [ $segments -gt 0 ] || fail "$1: no LOAD segments"
}

# ---------------------------------------------------------------- 1. dependencies
cat > "$D/android-arm64.ini" <<EOF
[binaries]
c = '$TC/aarch64-linux-android$API-clang'
cpp = '$TC/aarch64-linux-android$API-clang++'
ar = '$TC/llvm-ar'
strip = '$TC/llvm-strip'
pkg-config = 'pkg-config'

[properties]
pkg_config_libdir = '$P/lib/pkgconfig'

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8-a'
endian = 'little'
EOF

# SDL3: the library, and the Java code and the Gradle wrapper of its Android project
sdl=SDL3-3.4.16
if [ ! -d "$D/$sdl" ]; then
    download https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/$sdl.tar.gz "$D/$sdl.tar.gz" \
        7322236cd12090c3eb40b9728be4d49c76f66ad17d04369584d4ecad5cf77c68
    tar xf "$D/$sdl.tar.gz" -C "$D"
fi
if [ ! -f "$P/lib/libSDL3.so" ] || [ ! -f "$P/lib/cmake/SDL3/SDL3Config.cmake" ]; then
    echo "== SDL3"
    rm -rf "$D/sdl-build"
    cmake -S "$D/$sdl" -B "$D/sdl-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API \
        -DCMAKE_INSTALL_PREFIX="$P" -DCMAKE_INSTALL_LIBDIR=lib \
        -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
    ninja -C "$D/sdl-build" install
fi

# DXVK: the tag must name the commit that was tested: a moved tag stops the script
[ -d "$D/dxvk" ] || git clone -q --recursive --depth 1 --branch v3.1.1 https://github.com/doitsujin/dxvk.git "$D/dxvk"
[ "$(git -C "$D/dxvk" rev-parse HEAD)" = b1a1c99ab52b687cf950d62c88bc2fa316b41663 ] ||
    fail "dxvk: v3.1.1 is not the expected commit b1a1c99a"
# tools/android/dxvk-android.patch: DXVK opens SDL3 as libSDL3.so, makes the window surface from the
# ANativeWindow, and takes the Vulkan driver of the app (runtime/android/gpu_driver.cpp) through
# dxvk_android_set_vulkan_proc. A Windows checkout can have CRLF line ends: git apply needs LF.
tr -d '\r' < "$root/tools/android/dxvk-android.patch" > "$D/dxvk-android.patch" ||
    fail "no tools/android/dxvk-android.patch in $root"
dxvk_patch=$(sha256sum "$D/dxvk-android.patch" | cut -d ' ' -f 1)
dxvk_stamp=$P/share/myrecomp/dxvk-android.patch.sha256
dxvk_setter() { "$TC/llvm-nm" -D --defined-only "$1" 2> /dev/null | grep -q ' dxvk_android_set_vulkan_proc$'; }
dxvk_built() {
    [ -f "$P/include/dxvk/d3d11.h" ] || return 1
    # a build of an older patch: build again
    [ "$(cat "$dxvk_stamp" 2> /dev/null)" = "$dxvk_patch" ] || return 1
    for l in dxvk_d3d11 dxvk_dxgi; do
        [ -f "$P/lib/lib$l.so" ] && dxvk_setter "$P/lib/lib$l.so" || return 1
        # a build without the patch opens libSDL3.so.0, which Android does not have
        if grep -qa 'libSDL3\.so\.0' "$P/lib/lib$l.so"; then return 1; fi
    done
}
if ! dxvk_built; then
    echo "== DXVK"
    rm -f "$dxvk_stamp"
    # the patch applies to a clean tree at the commit
    git -C "$D/dxvk" reset -q --hard
    git -C "$D/dxvk" clean -q -fd
    rm -rf "$D/dxvk/build"
    git -C "$D/dxvk" apply --check "$D/dxvk-android.patch" || fail "dxvk: tools/android/dxvk-android.patch does not apply to v3.1.1"
    git -C "$D/dxvk" apply "$D/dxvk-android.patch"
    (cd "$D/dxvk" && meson setup build --cross-file "$D/android-arm64.ini" --buildtype=release --prefix="$P" \
        -Dnative_sdl3=enabled -Dnative_sdl2=disabled -Dnative_glfw=disabled && ninja -C build install)
    for l in dxvk_d3d11 dxvk_dxgi; do
        dxvk_setter "$P/lib/lib$l.so" || fail "dxvk: lib$l.so has no dxvk_android_set_vulkan_proc export"
    done
    mkdir -p "$P/share/myrecomp"
    echo "$dxvk_patch" > "$dxvk_stamp"
    dxvk_built || fail "dxvk: the build has no libdxvk_d3d11.so and libdxvk_dxgi.so with the Android patch"
fi

# vkd3d (LGPL): the APK also ships the source archive
vkd3d=vkd3d-2.1
download https://dl.winehq.org/vkd3d/source/$vkd3d.tar.xz "$D/$vkd3d.tar.xz" \
    7510146aff2adfb4ae07ab890701a607e5ff7c66e57100cfc9f630ec92eeda6a
[ -d "$D/$vkd3d" ] || tar xf "$D/$vkd3d.tar.xz" -C "$D"
vkd3d_configure="--host=aarch64-linux-android --disable-tests --without-ncurses --without-xcb --disable-doxygen-doc"
if [ ! -f "$P/lib/libvkd3d-utils.so" ] || [ ! -f "$P/lib/libvkd3d.so" ] || [ ! -f "$P/lib/libvkd3d-shader.so" ]; then
    echo "== vkd3d"
    rm -rf "$D/vkd3d-build"
    mkdir -p "$D/vkd3d-build"
    # the Vulkan and SPIR-V headers of the NDK are too old: vkd3d uses those of DXVK
    (cd "$D/vkd3d-build" && "$D/$vkd3d/configure" $vkd3d_configure --prefix="$P" \
        CC="$TC/aarch64-linux-android$API-clang" CXX="$TC/aarch64-linux-android$API-clang++" \
        AR="$TC/llvm-ar" RANLIB="$TC/llvm-ranlib" STRIP="$TC/llvm-strip" \
        CPPFLAGS="-I$D/dxvk/include/vulkan/include -I$D/dxvk/include/spirv/include" &&
        make -j"$(nproc)" && make install)
fi

# nod: nod-ffi with the static compression features of the release packages
if [ ! -f "$P/lib/libnod.a" ] || [ ! -f "$P/include/nod.h" ]; then
    echo "== nod"
    rust=1.93.1
    rustup=$(command -v rustup || echo "$HOME/.cargo/bin/rustup")
    [ -x "$rustup" ] || fail "nod needs rustup: install it (https://rustup.rs), then start the script again"
    "$rustup" toolchain install $rust --profile minimal
    "$rustup" target add --toolchain $rust aarch64-linux-android
    [ -d "$D/nod-src" ] || git clone -q --depth 1 --branch v2.0.0-alpha.12 https://github.com/encounter/nod.git "$D/nod-src"
    [ "$(git -C "$D/nod-src" rev-parse HEAD)" = ebd80cac99b48a323200d84365e07a58cc27412d ] ||
        fail "nod: v2.0.0-alpha.12 is not the expected commit ebd80cac"
    # the path prefixes keep the build folders out of the library
    (cd "$D/nod-src" &&
        export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$TC/aarch64-linux-android$API-clang" \
            CC_aarch64_linux_android="$TC/aarch64-linux-android$API-clang" \
            CXX_aarch64_linux_android="$TC/aarch64-linux-android$API-clang++" \
            AR_aarch64_linux_android="$TC/llvm-ar" \
            CFLAGS_aarch64_linux_android="-ffile-prefix-map=$HOME/.cargo=/cargo -ffile-prefix-map=$D/nod-src=/nod" \
            CARGO_TARGET_AARCH64_LINUX_ANDROID_RUSTFLAGS="--remap-path-prefix=$HOME/.cargo=/cargo --remap-path-prefix=$D/nod-src=/nod" \
            CARGO_TARGET_DIR="$D/nod-target" &&
        "$rustup" run $rust cargo build --release --locked --target aarch64-linux-android -p nod-ffi --no-default-features \
            --features "compress-bzip2-static compress-lzma-static compress-zlib-static compress-zstd-static threading")
    cp "$D/nod-target/aarch64-linux-android/release/libnod.a" "$P/lib/libnod.a"
    mkdir -p "$P/include"
    cp "$D/nod-src/nod-ffi/include/nod.h" "$P/include/nod.h"
fi

# libadrenotools (BSD-2-Clause) loads Turnip in its own linker namespace. libmain.so links
# libadrenotools.a and liblinkernsbypass.a. ADRENOTOOLS_DRIVER_CUSTOM loads two hook libraries
# from the app's library folder: libhook_impl.so and libmain_hook.so (src/driver.cpp, src/hook/).
adt=$D/libadrenotools
adt_commit=8fae8ce254dfc1344527e05301e43f37dea2df80
lnb_commit=aa3975893d83ef1bc84c321ec60c65fbf1287887   # its submodule lib/linkernsbypass
if [ ! -d "$adt" ]; then
    git clone -q https://github.com/bylaws/libadrenotools.git "$adt"
    git -C "$adt" checkout -q $adt_commit
    git -C "$adt" submodule update -q --init
fi
[ "$(git -C "$adt" rev-parse HEAD)" = $adt_commit ] ||
    fail "libadrenotools: $adt is not at commit 8fae8ce2. Delete the folder and start the script again."
[ "$(git -C "$adt/lib/linkernsbypass" rev-parse HEAD 2> /dev/null)" = $lnb_commit ] ||
    fail "libadrenotools: lib/linkernsbypass is not at commit aa397589. Delete $adt and start the script again."
adrenotools_built() {
    for f in lib/libadrenotools.a lib/liblinkernsbypass.a lib/libhook_impl.so lib/libmain_hook.so \
        include/adrenotools/driver.h include/adrenotools/priv.h; do
        [ -f "$P/$f" ] || return 1
    done
}
if ! adrenotools_built; then
    echo "== libadrenotools"
    rm -rf "$D/adrenotools-build"
    # position-independent code: the static libraries go into libmain.so
    cmake -S "$adt" -B "$D/adrenotools-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
        -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    ninja -C "$D/adrenotools-build" adrenotools linkernsbypass hook_impl main_hook
    mkdir -p "$P/lib" "$P/include/adrenotools"
    cp "$D/adrenotools-build/libadrenotools.a" "$D/adrenotools-build/lib/linkernsbypass/liblinkernsbypass.a" \
        "$D/adrenotools-build/src/hook/libhook_impl.so" "$D/adrenotools-build/src/hook/libmain_hook.so" "$P/lib/"
    cp "$adt"/include/adrenotools/*.h "$P/include/adrenotools/"
    adrenotools_built || fail "libadrenotools: the build is not complete"
fi

# Turnip (Mesa, MIT): the Vulkan driver for Adreno GPUs, for phones whose own driver is too old for
# DXVK. mesa-26.3.2 is the first release with the Adreno 710.
mesa=$D/mesa
mesa_commit=959338a325b2ef29977b68cd67fd34df39a97093
[ -d "$mesa" ] || git clone -q --depth 1 --branch mesa-26.3.2 https://gitlab.freedesktop.org/mesa/mesa.git "$mesa"
[ "$(git -C "$mesa" rev-parse HEAD)" = $mesa_commit ] || fail "mesa: mesa-26.3.2 is not the expected commit 959338a3"
# android-strict=false: in strict mode Mesa hides each extension that Android allows only from a
# later API level than platform-sdk-version (VK_KHR_maintenance5 and VK_KHR_load_store_op_none are
# API 35, maintenance6 is newer). DXVK needs them, and the app loads Turnip itself, not through
# Android's driver list. Turnip builds for emulators turn strict mode off too.
mesa_options="-Dplatform-sdk-version=$API -Dandroid-strict=false"
mesa_stamp="$P/lib/libvulkan_freedreno.options"
if [ ! -f "$P/lib/libvulkan_freedreno.so" ] || [ "$(cat "$mesa_stamp" 2>/dev/null)" != "$mesa_options" ]; then
    echo "== Turnip (Mesa 26.3.2); logs: $D/mesa-configure.log, $D/mesa-build.log"
    cat > "$D/mesa-android-arm64.ini" <<EOF
[binaries]
ar = '$TC/llvm-ar'
c = ['$TC/aarch64-linux-android$API-clang']
cpp = ['$TC/aarch64-linux-android$API-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-static-libstdc++', '-Wno-c++11-narrowing']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$TC/llvm-strip'
pkg-config = ['/usr/bin/false']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF
    rm -rf "$D/mesa-build"
    # KGSL (the kernel interface of Qualcomm's Android kernels), only the Vulkan driver.
    # nofallback: no subprojects; the driver needs none, and meson would download the optional
    # libarchive and libxml2 of Mesa's decode tools.
    meson setup "$D/mesa-build" "$mesa" --cross-file "$D/mesa-android-arm64.ini" --wrap-mode=nofallback \
        -Dbuildtype=release -Db_ndebug=true \
        -Dplatforms=android $mesa_options -Dandroid-stub=true -Dandroid-libbacktrace=disabled \
        -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl -Degl=disabled -Dgles1=disabled -Dgles2=disabled \
        -Dopengl=false -Dglx=disabled -Dllvm=disabled -Dshared-glapi=disabled -Dvalgrind=disabled -Dlibunwind=disabled \
        -Dzstd=disabled -Dexpat=disabled -Dstrip=true > "$D/mesa-configure.log" 2>&1 ||
        { tail -n 40 "$D/mesa-configure.log" >&2; fail "mesa: meson setup failed (log: $D/mesa-configure.log)"; }
    ninja -C "$D/mesa-build" src/freedreno/vulkan/libvulkan_freedreno.so > "$D/mesa-build.log" 2>&1 ||
        { grep -E "error|FAILED" "$D/mesa-build.log" | head -n 40 >&2; fail "mesa: the build failed (log: $D/mesa-build.log)"; }
    turnip=$D/mesa-build/src/freedreno/vulkan/libvulkan_freedreno.so
    # Android's Vulkan loader finds the driver through the HMI symbol
    "$TC/llvm-nm" -D --defined-only "$turnip" | grep -q ' HMI$' || fail "mesa: $turnip has no HMI symbol"
    check_align "$turnip"
    cp "$turnip" "$P/lib/libvulkan_freedreno.so"
    printf '%s' "$mesa_options" > "$mesa_stamp"
fi
echo "dependencies: $P"

# ---------------------------------------------------------------- 2. runtime
R=$B/runtime
echo "== runtime"
# RECOMP_OUT: nothing of this build goes to the repository's out/ folder
cmake -S "$root" -B "$R" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static \
    -DRECOMP_DEPS="$P" -DRECOMP_OUT="$B/out" -DBKR_STATIC_GAME=OFF
BKR_VERSION=$version ninja -C "$R" MyRecompAgents
main=$R/libmain.so
[ -f "$main" ] || fail "no $main"
# Never package game code (BKR_STATIC_GAME links generated/ into the program)
if "$TC/llvm-nm" "$main" 2>/dev/null | grep -q ' g_ppcRegionCode$'; then fail "$main contains game code (g_ppcRegionCode)"; fi

# ---------------------------------------------------------------- 3. Gradle project
G=$B/gradle
T=$D/$sdl/android-project
echo "== Gradle project: $G"
rm -rf "$G"
mkdir -p "$G"
cp -R "$root/android/." "$G/"
rm -f "$G/make_icons.py"
mkdir -p "$G/app/src/main/java/org/libsdl" "$G/gradle/wrapper"
cp -R "$T/app/src/main/java/org/libsdl/app" "$G/app/src/main/java/org/libsdl/app"
cp "$T/gradlew" "$G/gradlew"
chmod +x "$G/gradlew"
cp "$T/gradle/wrapper/gradle-wrapper.jar" "$G/gradle/wrapper/gradle-wrapper.jar"
printf 'sdk.dir=%s\n' "$SDK" > "$G/local.properties"

# the libraries: SDLActivity loads libSDL3.so and libmain.so; libmain.so needs the others.
# libadrenotools loads Turnip and the two hook libraries from the app's library folder, where
# Android extracts them (useLegacyPackaging in android/app/build.gradle).
J=$G/app/src/main/jniLibs/arm64-v8a
libs="libSDL3.so libdxvk_dxgi.so libdxvk_d3d11.so libvkd3d-shader.so libvkd3d.so libvkd3d-utils.so
    libvulkan_freedreno.so libhook_impl.so libmain_hook.so"
mkdir -p "$J"
for l in $libs; do cp "$P/lib/$l" "$J/$l"; done
cp "$main" "$J/libmain.so"
system="libc.so libm.so libdl.so liblog.so libandroid.so libvulkan.so libz.so libEGL.so libGLESv1_CM.so libGLESv2.so
    libGLESv3.so libOpenSLES.so libaaudio.so libnativewindow.so"
# Turnip also needs these private libraries of the system: libadrenotools loads it in a linker
# namespace of the vendor's drivers, which reaches them
turnip_private="libhardware.so libsync.so"
for f in "$J"/*.so; do
    "$TC/llvm-strip" --strip-unneeded "$f"
    # libtool writes the dependency folder into the RUNPATH of vkd3d, and Mesa its stub folder into
    # the RUNPATH of Turnip: the APK does not need them
    if command -v patchelf > /dev/null && [ -n "$(patchelf --print-rpath "$f")" ]; then patchelf --remove-rpath "$f"; fi
    check_align "$f"
    # every library a library needs must be in the APK or in Android
    allowed=" $(echo $libs) libmain.so $(echo $system) "
    [ "$(basename "$f")" = libvulkan_freedreno.so ] && allowed="$allowed$turnip_private "
    for n in $("$TC/llvm-readelf" -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
        case $allowed in
            *" $n "*) ;;
            *) fail "$(basename "$f") needs $n, which is not in the APK or in Android" ;;
        esac
    done
done

# the shipped files: the runtime copies them to <data folder>/app/ when the manifest changes
A=$G/app/src/main/assets
mkdir -p "$A/fonts" "$A/licenses/SDL3" "$A/licenses/dxvk" "$A/licenses/vkd3d" "$A/licenses/imgui" "$A/licenses/nod" \
    "$A/licenses/mesa" "$A/licenses/libadrenotools" "$A/licenses/liblinkernsbypass"
cp "$root/packaging/fonts/NotoSansJP-Regular.otf" "$root/packaging/fonts/NotoSansJP-OFL.txt" "$A/fonts/"
cp "$root/LICENSE" "$A/LICENSE"
# its text says that the license folders are next to it
cp "$root/packaging/NOTICES-android.txt" "$A/licenses/NOTICES.txt"
cp "$D/$sdl/LICENSE.txt" "$A/licenses/SDL3/"
cp "$D/dxvk/LICENSE" "$A/licenses/dxvk/"
for f in LICENSE COPYING AUTHORS; do cp "$D/$vkd3d/$f" "$A/licenses/vkd3d/"; done
cp "$D/$vkd3d.tar.xz" "$A/licenses/vkd3d/"
cp "$R/_deps/imgui-src/LICENSE.txt" "$A/licenses/imgui/" || fail "no Dear ImGui license in $R/_deps"
cp "$root/packaging/nod-LICENSES-android.txt" "$A/licenses/nod/LICENSES.txt"
cp "$mesa/docs/license.rst" "$A/licenses/mesa/license.rst"
cp "$adt/LICENSE" "$A/licenses/libadrenotools/LICENSE"
cp "$adt/lib/linkernsbypass/LICENSE" "$A/licenses/liblinkernsbypass/LICENSE"
cat > "$A/licenses/README.txt" <<EOF
Third-party software in this app

lib/arm64-v8a/libdxvk_d3d11.so, lib/arm64-v8a/libdxvk_dxgi.so
    DXVK 3.1.1 (Direct3D 11 on Vulkan). zlib license: dxvk/LICENSE.
    Source code: https://github.com/doitsujin/dxvk/tree/v3.1.1. tools/android/dxvk-android.patch
    changes it for Android: DXVK opens SDL3 as libSDL3.so, makes the window surface from the
    Android window, and uses the Vulkan driver that the app chooses.

lib/arm64-v8a/libvulkan_freedreno.so
    Turnip, the Vulkan driver for Adreno GPUs, from Mesa 26.3.2. MIT license; mesa/license.rst
    lists the licenses of the parts of Mesa. Source code:
    https://gitlab.freedesktop.org/mesa/mesa/-/tree/mesa-26.3.2. tools/build_android.sh built it
    with the Android NDK 28.2.13676358.

lib/arm64-v8a/libhook_impl.so, lib/arm64-v8a/libmain_hook.so
    libadrenotools, which loads Turnip. libmain.so contains it too. BSD 2-Clause license:
    libadrenotools/LICENSE. Source code:
    https://github.com/bylaws/libadrenotools/tree/$adt_commit
    With liblinkernsbypass. BSD 2-Clause license: liblinkernsbypass/LICENSE. Source code:
    https://github.com/bylaws/liblinkernsbypass/tree/$lnb_commit

lib/arm64-v8a/libvkd3d-utils.so, lib/arm64-v8a/libvkd3d-shader.so, lib/arm64-v8a/libvkd3d.so
    vkd3d ${vkd3d#vkd3d-} (the shader compiler). GNU Lesser General Public License 2.1 or later:
    vkd3d/LICENSE, vkd3d/COPYING and vkd3d/AUTHORS. vkd3d/$vkd3d.tar.xz is the source code of
    these files. tools/build_android.sh built them with the Android NDK 28.2.13676358 and
    "./configure $vkd3d_configure". To use your own build, put it
    into the APK with tools/build_android.sh.

lib/arm64-v8a/libSDL3.so, the Java code in org.libsdl.app
    SDL 3.4.16, built from its source code by tools/build_android.sh. zlib license:
    SDL3/LICENSE.txt. Source code: https://github.com/libsdl-org/SDL/tree/release-3.4.16

lib/arm64-v8a/libmain.so (the program)
    Dear ImGui (the launcher and the settings). MIT license: imgui/LICENSE.txt.
    nod (the disc image reader), with the Rust crates and the C libraries in it (bzip2,
    liblzma, zstd; zlib is the one of Android): nod/LICENSES.txt.
    Source code: https://github.com/encounter/nod
    libadrenotools and liblinkernsbypass: see above.

fonts/NotoSansJP-Regular.otf
    Noto Sans JP. SIL Open Font License 1.1: ../fonts/NotoSansJP-OFL.txt.

NOTICES.txt
    The notices that the licenses of code from other projects in the files above require.
EOF
# first line: the version and a hash of the shipped files' names and contents, so a new build of the
# same version with changed files (a dev build) copies them again; then one path per line
rm -f "$A/manifest.txt"
hash=$(cd "$A" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum | cut -c1-16)
[ ${#hash} = 16 ] || fail "cannot hash the files in $A"
{
    echo "version $version files-sha256:$hash"
    (cd "$A" && find . -type f ! -path ./manifest.txt | sed 's|^\./||' | LC_ALL=C sort)
} > "$A/manifest.txt"

# ---------------------------------------------------------------- 4. APK
echo "== Gradle"
# --no-daemon: no Gradle process stays after the build
(cd "$G" && ./gradlew --no-daemon -PbkrVersion="$version" assembleDebug)
apk=$G/app/build/outputs/apk/debug/app-debug.apk
[ -f "$apk" ] || fail "Gradle made no $apk"
# the libraries are in the APK, and Android extracts them to files (libadrenotools needs that)
entries=$(unzip -Z1 "$apk")
for l in $libs libmain.so; do
    echo "$entries" | grep -qx "lib/arm64-v8a/$l" || fail "$apk has no lib/arm64-v8a/$l"
done
"$BT/aapt2" dump xmltree --file AndroidManifest.xml "$apk" | grep -q 'extractNativeLibs([^)]*)=true' ||
    fail "$apk: the manifest has no extractNativeLibs=true (useLegacyPackaging in android/app/build.gradle)"
"$BT/zipalign" -c -P 16 4 "$apk" || fail "$apk: zipalign -c -P 16 4 fails"
mkdir -p "$root/out/android"
out=$root/out/android/MyRecompAgents-$version-arm64-debug.apk
cp "$apk" "$out"
echo "built $out"
