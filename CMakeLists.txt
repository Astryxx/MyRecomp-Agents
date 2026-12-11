cmake_minimum_required(VERSION 3.21)

# Build with the presets in CMakePresets.json: clang-cl + Ninja on Windows (MSVC also
# works), clang + Ninja on Linux (docs/linux.md). Android: tools/build_android.sh with the
# NDK's toolchain file (docs/android.md).
project(MyRecompAgents LANGUAGES CXX)

# Windows builds go to out/, others to out/<system> (their own shader cache, config and saves).
# -DRECOMP_OUT=<folder> gives a second build its own folder (tools/build_sniper.sh).
if(NOT RECOMP_OUT)
    if(WIN32)
        set(RECOMP_OUT ${CMAKE_SOURCE_DIR}/out)
    else()
        string(TOLOWER ${CMAKE_SYSTEM_NAME} _system)
        set(RECOMP_OUT ${CMAKE_SOURCE_DIR}/out/${_system})
    endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# BKR_CALL_COUNTS: instrumented build counting calls to every game function, for
# frame-rate analysis with TAS scripts (docs/tas.md); the exe is MyRecompAgents_counts.
option(BKR_CALL_COUNTS "Count calls to every recompiled function" OFF)
if(BKR_CALL_COUNTS)
    add_compile_definitions(BKR_CALL_COUNTS)
endif()

# MSVC_FRONTEND: cl or clang-cl (MSVC-style flags); CLANG: clang-cl or clang
set(MSVC_FRONTEND ${MSVC})
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(CLANG ON)
endif()

# Visual Studio 2026 is recommended; 2022 (MSVC 19.30) is the oldest supported. clang-cl
# reports the version of the Visual Studio libraries it found.
if(MSVC_FRONTEND)
    if(CLANG)
        set(VS_LIB_VERSION ${CMAKE_CXX_SIMULATE_VERSION})
    else()
        set(VS_LIB_VERSION ${CMAKE_CXX_COMPILER_VERSION})
    endif()
    if(VS_LIB_VERSION VERSION_LESS 19.30)
        message(FATAL_ERROR "Visual Studio 2022 or newer is required (found MSVC ${VS_LIB_VERSION}); "
                            "install Visual Studio 2026 (Build Tools are enough) with the C++ workload")
    endif()
    # executables name their PDB without the build directory
    add_link_options(/PDBALTPATH:%_PDB%)
endif()

# ---------------------------------------------------------------- disc image installer
# nod (https://github.com/encounter/nod, MIT OR Apache-2.0, used under MIT) reads the
# user's disc image; the prebuilt package is downloaded at configure time.
include(FetchContent)
set(NOD_VERSION v2.0.0-alpha.12)
if(ANDROID)
    # Android: tools/build_android.sh builds SDL3, DXVK, vkd3d and nod (the same release, from
    # its source: there is no prebuilt package for Android) into this prefix.
    set(RECOMP_DEPS "$ENV{HOME}/myrecomp-deps-android/prefix" CACHE PATH "prefix with SDL3, DXVK-native, vkd3d and nod for Android")
    if(NOT EXISTS ${RECOMP_DEPS}/lib/libnod.a OR NOT EXISTS ${RECOMP_DEPS}/include/nod.h)
        message(FATAL_ERROR "no nod in RECOMP_DEPS (${RECOMP_DEPS}): run tools/build_android.sh (docs/android.md)")
    endif()
    add_library(nod::nod_static STATIC IMPORTED)
    set_target_properties(nod::nod_static PROPERTIES IMPORTED_LOCATION ${RECOMP_DEPS}/lib/libnod.a
                                                     INTERFACE_INCLUDE_DIRECTORIES ${RECOMP_DEPS}/include)
elseif(WIN32)
    FetchContent_Declare(nod_prebuilt
        URL https://github.com/encounter/nod/releases/download/${NOD_VERSION}/libnod-windows-x86_64.tar.gz
        URL_HASH SHA256=c9dfecf8e52066a5222f3cb1cad18d0740c958ce65bf60cb84e780a3856ed881
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
else()
    FetchContent_Declare(nod_prebuilt
        URL https://github.com/encounter/nod/releases/download/${NOD_VERSION}/libnod-linux-x86_64.tar.gz
        URL_HASH SHA256=920adb1d2386c8728e0521f8d52809057c04bd46913433a0000ee0931d08d69f
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
endif()
if(NOT ANDROID)
    FetchContent_MakeAvailable(nod_prebuilt)
endif()
block()
    if(NOT ANDROID)
        find_package(nod REQUIRED CONFIG PATHS ${nod_prebuilt_SOURCE_DIR} NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    endif()

    # with the host helpers and SHA-1, which the runtime gets through this library too
    add_library(bkr_installer STATIC runtime/install/install.cpp runtime/install/verify.cpp runtime/install/releases.cpp
                                     runtime/kernel/host.cpp runtime/kernel/sha1.cpp)
    target_include_directories(bkr_installer PUBLIC runtime)
    if(WIN32)
        target_compile_definitions(bkr_installer PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
        target_link_libraries(bkr_installer PUBLIC winmm)   # kernel/host.cpp: timeBeginPeriod
    else()
        target_compile_options(bkr_installer PRIVATE -include ${CMAKE_SOURCE_DIR}/runtime/compat.h)
    endif()
    target_link_libraries(bkr_installer PUBLIC nod::nod_static)
    if(ANDROID)
        # The Rust standard library in libnod.a needs these; bionic's libc has the threads and
        # the rt functions. On Android, nod's zlib crate uses the zlib of the system (libz.so).
        target_link_libraries(bkr_installer PUBLIC ${CMAKE_DL_LIBS} m z)
        # install.cpp and host.cpp include SDL3's headers, which are in RECOMP_DEPS on Android
        target_include_directories(bkr_installer PRIVATE ${RECOMP_DEPS}/include)
    elseif(NOT WIN32)
        # The Rust standard library in libnod.a and kernel/host.cpp need these, after libnod.a.
        # glibc 2.34 and later has them in libc; older glibc (the sniper SDK: 2.31) has separate
        # libraries.
        find_package(Threads REQUIRED)
        target_link_libraries(bkr_installer PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m rt)
    endif()
    if(MSVC_FRONTEND)
        target_compile_options(bkr_installer PRIVATE /EHsc /utf-8)
        # the C dependencies of nod use the DLL runtime, but this project links the static runtime
        target_link_options(bkr_installer INTERFACE /NODEFAULTLIB:msvcrt /IGNORE:4217)
    endif()

    # bkr_install <image>: installs game/extracted/DATA before the first build_generated.py
    # (a development tool: not on Android)
    if(NOT ANDROID)
        add_executable(bkr_install tools/bkr_install/main.cpp)
        target_link_libraries(bkr_install PRIVATE bkr_installer)
        if(MSVC_FRONTEND)
            target_compile_options(bkr_install PRIVATE /EHsc /utf-8)
        endif()
        set_target_properties(bkr_install PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RECOMP_OUT}
                                                     RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${RECOMP_OUT}
                                                     RUNTIME_OUTPUT_DIRECTORY_RELEASE ${RECOMP_OUT})
    endif()
endblock()

# ---------------------------------------------------------------- Dear ImGui (launcher, settings overlay)
# https://github.com/ocornut/imgui (MIT), downloaded at configure time
block()
    FetchContent_Declare(imgui
        URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.9b.tar.gz
        URL_HASH SHA256=21d8a0a565e85dce943e375db00812c2f3f0ab21f3f0f7964e364a63422d7f99
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
    FetchContent_MakeAvailable(imgui)
    add_library(imgui STATIC ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
                             ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
                             ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
    target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
    target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
endblock()

# ---------------------------------------------------------------- SDL3 (gamepads of any brand)
# https://github.com/libsdl-org/SDL (zlib), prebuilt Visual C++ package downloaded at configure time
if(WIN32)
    FetchContent_Declare(sdl3_prebuilt
        URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/SDL3-devel-3.4.16-VC.zip
        URL_HASH SHA256=1a784cb2a5c64d56fe7a62090fe9d242d9865f235e4ea9678f1a6ba4e693e7de
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
    FetchContent_MakeAvailable(sdl3_prebuilt)
    find_package(SDL3 REQUIRED CONFIG PATHS ${sdl3_prebuilt_SOURCE_DIR}/cmake NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
elseif(ANDROID)
    # built from the SDL source by tools/build_android.sh; android/ uses the Java code of the same source
    find_package(SDL3 REQUIRED CONFIG PATHS ${RECOMP_DEPS}/lib/cmake/SDL3 NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
else()
    find_package(SDL3 REQUIRED CONFIG)   # the distribution's (libsdl3-dev)
endif()
target_link_libraries(imgui PUBLIC SDL3::SDL3)   # the ImGui SDL3 backend

# ---------------------------------------------------------------- Linux: D3D11 on Vulkan
# DXVK's native build (https://github.com/doitsujin/dxvk, zlib) implements D3D11/DXGI on
# Vulkan and presents to SDL windows; vkd3d-utils (https://gitlab.winehq.org/wine/vkd3d,
# LGPL-2.1+) provides D3DCompile for the generated HLSL. Both are built into
# RECOMP_DEPS (see docs/linux.md; Android: docs/android.md).
if(NOT WIN32)
    if(ANDROID)
        # the NDK's toolchain file searches only in its sysroot without NO_CMAKE_FIND_ROOT_PATH
        find_library(DXVK_D3D11 dxvk_d3d11 PATHS ${RECOMP_DEPS}/lib REQUIRED NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
        find_library(DXVK_DXGI dxvk_dxgi PATHS ${RECOMP_DEPS}/lib REQUIRED NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
        find_library(VKD3D_UTILS vkd3d-utils PATHS ${RECOMP_DEPS}/lib REQUIRED NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    else()
        set(RECOMP_DEPS "$ENV{HOME}/myrecomp-deps/prefix" CACHE PATH "prefix with DXVK-native and vkd3d")
        find_library(DXVK_D3D11 dxvk_d3d11 PATHS ${RECOMP_DEPS}/lib64 ${RECOMP_DEPS}/lib/x86_64-linux-gnu ${RECOMP_DEPS}/lib REQUIRED NO_DEFAULT_PATH)
        find_library(DXVK_DXGI dxvk_dxgi PATHS ${RECOMP_DEPS}/lib64 ${RECOMP_DEPS}/lib/x86_64-linux-gnu ${RECOMP_DEPS}/lib REQUIRED NO_DEFAULT_PATH)
        find_library(VKD3D_UTILS vkd3d-utils PATHS ${RECOMP_DEPS}/lib REQUIRED NO_DEFAULT_PATH)
    endif()
    add_library(d3d11_native INTERFACE)
    target_include_directories(d3d11_native INTERFACE ${RECOMP_DEPS}/include/dxvk)
    # vkd3d's compiler uses the ms_abi convention: callers go through runtime/gx/d3dcompiler_posix.cpp
    target_compile_definitions(d3d11_native INTERFACE D3DCompile=Host_D3DCompile D3DCreateBlob=Host_D3DCreateBlob)
    target_link_libraries(d3d11_native INTERFACE ${DXVK_D3D11} ${DXVK_DXGI} ${VKD3D_UTILS})
    target_link_libraries(imgui PUBLIC d3d11_native)
endif()

# ---------------------------------------------------------------- recompiled game code
# No game code is built into the exe. The exe recompiles the player's own main.dol and
# builds the game module (a DLL, or a .so on Linux) on their PC with the bundled clang
# (runtime/module/). BKR_STATIC_GAME links the code generated by tools/build_generated.py
# into the exe instead, for comparisons in development. Such a build contains game code:
# never publish it.
option(BKR_STATIC_GAME "link generated/ into the exe instead of building the game module on first start" OFF)
if(BKR_STATIC_GAME)
if(NOT EXISTS ${CMAKE_SOURCE_DIR}/generated/sources.cmake)
    # Reconfigure by itself once tools/build_generated.py has filled generated/
    file(MAKE_DIRECTORY ${CMAKE_SOURCE_DIR}/generated)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/generated)
    message(WARNING "generated/ is empty: only bkr_install is built. Install the game data "
                    "(out/bkr_install <disc image>), run tools/build_generated.py, then build again.")
    return()
endif()
include(${CMAKE_SOURCE_DIR}/generated/sources.cmake)
add_library(ppcrecomp OBJECT ${PPC_RECOMP_SOURCES})
target_include_directories(ppcrecomp PUBLIC runtime/cpu generated)
if(MSVC_FRONTEND)
    # always optimized, also in Debug: unoptimized recompiled code is far too slow
    target_compile_options(ppcrecomp PRIVATE /O2 /Ob2 /GS- /EHs-c- /std:c++latest)
    if(CLANG)
        target_compile_options(ppcrecomp PRIVATE -Wno-unused-label -Wno-unused-variable)
    else()
        target_compile_options(ppcrecomp PRIVATE /bigobj /wd4102 /wd4244 /wd4146 /wd4018)
    endif()
else()
    target_compile_options(ppcrecomp PRIVATE -O2 -fno-exceptions -fno-strict-aliasing -w)
endif()
endif()   # BKR_STATIC_GAME

# ---------------------------------------------------------------- runtime
file(GLOB_RECURSE RUNTIME_SOURCES CONFIGURE_DEPENDS runtime/*.cpp)
list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/runtime/install/")
list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/runtime/module/embed/")   # compiled into the game module only
list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/runtime/kernel/(host|sha1)\.cpp$")   # in bkr_installer
if(WIN32)
    list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "_posix\\.cpp$")
else()
    list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "_win32\\.cpp$")
endif()
if(NOT ANDROID)
    list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/runtime/android/")   # android/gpu_driver.cpp: Android only
endif()
if(ANDROID)
    # libmain.so: SDL's Java activity (android/) loads it and calls SDL_main
    add_library(MyRecompAgents SHARED ${RUNTIME_SOURCES})
else()
    add_executable(MyRecompAgents ${RUNTIME_SOURCES})
endif()
if(WIN32)
    # the exe's icon (packaging/MyRecompAgents.ico); SDL uses it for the windows too
    enable_language(RC)
    target_sources(MyRecompAgents PRIVATE ${CMAKE_SOURCE_DIR}/packaging/MyRecompAgents.rc)
    # the .rc also embeds packaging/MyRecompAgents.manifest (UTF-8 code page); no second one
    target_link_options(MyRecompAgents PRIVATE /MANIFEST:NO)
    set_property(SOURCE ${CMAKE_SOURCE_DIR}/packaging/MyRecompAgents.rc APPEND PROPERTY OBJECT_DEPENDS
                 ${CMAKE_SOURCE_DIR}/packaging/MyRecompAgents.manifest ${CMAKE_SOURCE_DIR}/packaging/MyRecompAgents.ico)
endif()
target_include_directories(MyRecompAgents PRIVATE runtime runtime/cpu)
if(BKR_STATIC_GAME)
    target_include_directories(MyRecompAgents PRIVATE generated)
    target_sources(MyRecompAgents PRIVATE $<TARGET_OBJECTS:ppcrecomp>)
    target_compile_definitions(MyRecompAgents PRIVATE BKR_STATIC_GAME)
endif()
# the game module's support files and the recompiler's hash (runtime/module/module.cpp)
set(BKR_MODULE_SOURCES_CPP ${CMAKE_BINARY_DIR}/bkr_module_sources.cpp)
file(GLOB BKR_FUNC_TABLES ${CMAKE_SOURCE_DIR}/runtime/module/functions_*.inc)
add_custom_command(OUTPUT ${BKR_MODULE_SOURCES_CPP}
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -DOUT=${BKR_MODULE_SOURCES_CPP}
            -P ${CMAKE_SOURCE_DIR}/tools/embed_module.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/embed_module.cmake ${CMAKE_SOURCE_DIR}/runtime/cpu/ppc_context.h
            ${CMAKE_SOURCE_DIR}/runtime/cpu/ppc_module_abi.h ${CMAKE_SOURCE_DIR}/runtime/module/embed/ppc_module_rt.cpp
            ${CMAKE_SOURCE_DIR}/runtime/module/recompiler.cpp ${CMAKE_SOURCE_DIR}/runtime/module/recompiler.h ${BKR_FUNC_TABLES}
    VERBATIM)
target_sources(MyRecompAgents PRIVATE ${BKR_MODULE_SOURCES_CPP})
# the launcher's and the settings' translations (runtime/ui/i18n.cpp)
set(BKR_TRANSLATIONS_CPP ${CMAKE_BINARY_DIR}/bkr_translations.cpp)
add_custom_command(OUTPUT ${BKR_TRANSLATIONS_CPP}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/runtime/ui/translations.txt -DOUT=${BKR_TRANSLATIONS_CPP}
            -DNAME=g_translationsText -P ${CMAKE_SOURCE_DIR}/tools/embed_text.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/embed_text.cmake ${CMAKE_SOURCE_DIR}/runtime/ui/translations.txt
    VERBATIM)
target_sources(MyRecompAgents PRIVATE ${BKR_TRANSLATIONS_CPP})
# version shown in the launcher and the overlay, refreshed on every build
set(BKR_VERSION_CPP ${CMAKE_BINARY_DIR}/bkr_version.cpp)
add_custom_target(bkr_version
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -DVERSION_OUT=${BKR_VERSION_CPP}
            -P ${CMAKE_SOURCE_DIR}/tools/version.cmake
    BYPRODUCTS ${BKR_VERSION_CPP} VERBATIM)
target_sources(MyRecompAgents PRIVATE ${BKR_VERSION_CPP})
add_dependencies(MyRecompAgents bkr_version)
if(WIN32)
    target_link_libraries(MyRecompAgents PRIVATE bkr_installer imgui SDL3::SDL3 d3d11 dxgi d3dcompiler winmm ole32 uuid shell32 dbghelp advapi32)
    # SDL3.dll next to the exe. Loaded on first use, so main() can explain a missing DLL (the
    # exe started from inside the zip, or copied out alone) instead of Windows' bare error.
    target_link_options(MyRecompAgents PRIVATE "/DELAYLOAD:SDL3.dll")
    target_link_libraries(MyRecompAgents PRIVATE delayimp)
    add_custom_command(TARGET MyRecompAgents POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:MyRecompAgents>)
    # The compiler that builds the game module on the player's PC: clang and lld-link of the
    # LLVM that built the exe, in llvm/bin next to it, as in the release zip (tools/package.ps1).
    get_filename_component(BKR_LLVM_BIN ${CMAKE_CXX_COMPILER} DIRECTORY)
    set(BKR_LLVM_DIR "${BKR_LLVM_BIN}" CACHE PATH "LLVM bin directory whose clang.exe and lld-link.exe build the game module")
    if(NOT EXISTS ${BKR_LLVM_DIR}/clang.exe OR NOT EXISTS ${BKR_LLVM_DIR}/lld-link.exe)
        message(WARNING "no clang.exe and lld-link.exe in BKR_LLVM_DIR (${BKR_LLVM_DIR}): the game module cannot be built")
    endif()
    add_custom_command(TARGET MyRecompAgents POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:MyRecompAgents>/llvm/bin
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BKR_LLVM_DIR}/clang.exe ${BKR_LLVM_DIR}/lld-link.exe
                $<TARGET_FILE_DIR:MyRecompAgents>/llvm/bin
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/packaging/LLVM-LICENSE.TXT
                $<TARGET_FILE_DIR:MyRecompAgents>/llvm)
elseif(ANDROID)
    # The APK holds all the libraries in one folder (tools/build_android.sh), so no rpath. The
    # phone does not build the game module: the PC builds it (--build-module --target android-arm64).
    # android/gpu_driver.cpp loads Turnip with libadrenotools (tools/build_android.sh builds it
    # into RECOMP_DEPS). liblinkernsbypass comes after libadrenotools; both need libdl and liblog.
    foreach(adt_file lib/libadrenotools.a lib/liblinkernsbypass.a include/adrenotools/driver.h)
        if(NOT EXISTS ${RECOMP_DEPS}/${adt_file})
            message(FATAL_ERROR "no ${adt_file} in RECOMP_DEPS (${RECOMP_DEPS}): run tools/build_android.sh (docs/android.md)")
        endif()
    endforeach()
    target_include_directories(MyRecompAgents PRIVATE ${RECOMP_DEPS}/include)   # adrenotools/driver.h
    target_link_libraries(MyRecompAgents PRIVATE bkr_installer imgui SDL3::SDL3 d3d11_native
                          ${RECOMP_DEPS}/lib/libadrenotools.a ${RECOMP_DEPS}/lib/liblinkernsbypass.a ${CMAKE_DL_LIBS} log android)
    # The symbols of the static libraries (nod, libc++, Dear ImGui, libadrenotools) stay in libmain.so; SDL_main stays visible.
    target_link_options(MyRecompAgents PRIVATE -Wl,--exclude-libs,ALL)
else()
    target_link_libraries(MyRecompAgents PRIVATE bkr_installer imgui SDL3::SDL3 d3d11_native pthread dl)
    # find DXVK and vkd3d next to the binary (lib/) or in the build prefix
    set_target_properties(MyRecompAgents PROPERTIES BUILD_RPATH "$ORIGIN/lib;${RECOMP_DEPS}/lib;${RECOMP_DEPS}/lib64;${RECOMP_DEPS}/lib/x86_64-linux-gnu"
                                                    INSTALL_RPATH "$ORIGIN/lib")
    # The compiler that builds the game module: links in llvm/bin to the clang and ld.lld that
    # build the game. tools/package_linux.sh puts real files there for a release.
    get_filename_component(BKR_LLVM_BIN ${CMAKE_CXX_COMPILER} REALPATH)
    get_filename_component(BKR_LLVM_BIN ${BKR_LLVM_BIN} DIRECTORY)
    set(BKR_LLVM_DIR "${BKR_LLVM_BIN}" CACHE PATH "LLVM bin directory whose clang and ld.lld build the game module")
    if(NOT EXISTS ${BKR_LLVM_DIR}/clang OR NOT EXISTS ${BKR_LLVM_DIR}/ld.lld)
        message(WARNING "no clang and ld.lld in BKR_LLVM_DIR (${BKR_LLVM_DIR}): the game module cannot be built")
    endif()
    add_custom_command(TARGET MyRecompAgents POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:MyRecompAgents>/llvm/bin
        COMMAND ${CMAKE_COMMAND} -E create_symlink ${BKR_LLVM_DIR}/clang $<TARGET_FILE_DIR:MyRecompAgents>/llvm/bin/clang
        COMMAND ${CMAKE_COMMAND} -E create_symlink ${BKR_LLVM_DIR}/ld.lld $<TARGET_FILE_DIR:MyRecompAgents>/llvm/bin/ld.lld)
endif()
# the scripts in tools/ and the shader cache expect the game in out/
set_target_properties(MyRecompAgents PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RECOMP_OUT}
                                                   RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${RECOMP_OUT}
                                                   RUNTIME_OUTPUT_DIRECTORY_RELEASE ${RECOMP_OUT})
if(BKR_CALL_COUNTS)
    set_target_properties(MyRecompAgents PROPERTIES OUTPUT_NAME MyRecompAgents_counts)
endif()
if(ANDROID)
    set_target_properties(MyRecompAgents PROPERTIES OUTPUT_NAME main)   # SDLActivity loads "main"
endif()
if(WIN32)
    target_compile_definitions(MyRecompAgents PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(MyRecompAgents PRIVATE -Wno-unused-function -Wno-unused-variable -fno-strict-aliasing
                                                  -include ${CMAKE_SOURCE_DIR}/runtime/compat.h)
endif()
# The game module uses -fsigned-char -ffp-contract=off on ARM64 (runtime/module/module.cpp): there,
# char is unsigned and clang fuses multiply-adds by default. The runtime uses the same flags, so
# its results match the x86-64 builds.
if(NOT MSVC_FRONTEND AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    target_compile_options(MyRecompAgents PRIVATE -fsigned-char -ffp-contract=off)
    target_compile_options(bkr_installer PRIVATE -fsigned-char -ffp-contract=off)
endif()
if(MSVC_FRONTEND)
    target_compile_options(MyRecompAgents PRIVATE /EHsc /std:c++latest /utf-8 $<$<CONFIG:RelWithDebInfo>:/Ob2>)
    if(CLANG)
        target_compile_options(MyRecompAgents PRIVATE -Wno-unused-function -Wno-unused-variable)
    else()
        target_compile_options(MyRecompAgents PRIVATE /wd4611)
    endif()
    # a windowed program: no console window for players. main() stays the entry point; it
    # attaches to the terminal it was started from, if any (runtime/main.cpp)
    target_link_options(MyRecompAgents PRIVATE /STACK:268435456 /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
endif()
