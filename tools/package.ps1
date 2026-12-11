# Collects a playable build in dist/MyRecompAgents and makes the release zip. They contain no game
# code and no game data (docs/release.md).
#   powershell -ExecutionPolicy Bypass -File tools/package.ps1
# -Version sets the name of the zip. The default is the version of the build, or "dev" without a
# tag.
param([string]$Version = "", [switch]$AllowVsLlvm)
$root = Split-Path $PSScriptRoot
$dist = Join-Path $root "dist\MyRecompAgents"
$exe = Join-Path $root "out\MyRecompAgents.exe"
if (-not (Test-Path $exe)) { throw "build first (cmake --build --preset windows-clang)" }
# Never package an exe with the game's code in it (BKR_STATIC_GAME links generated/). Only an
# explicit false value in the cache passes (CMake keeps ON, 1, TRUE, ... as they were typed).
$cache = Join-Path $root "build\windows-clang\CMakeCache.txt"
$m = if (Test-Path $cache) { Select-String -Path $cache -Pattern '^BKR_STATIC_GAME:[A-Z]*=(.*)$' | Select-Object -First 1 } else { $null }
$static = if ($m) { $m.Matches[0].Groups[1].Value.Trim().ToUpper() } else { "" }
if ($static -notin @("OFF", "0", "FALSE", "NO", "N")) {
    throw "out\MyRecompAgents.exe was not built with BKR_STATIC_GAME=OFF (cache: '$static'): it may contain game code"
}
if ((Get-Item $exe).Length -gt 20MB) { throw "out\MyRecompAgents.exe is $([int]((Get-Item $exe).Length / 1MB)) MB: does it contain game code?" }
foreach ($t in "clang.exe", "lld-link.exe") {
    if (-not (Test-Path (Join-Path $root "out\llvm\bin\$t"))) { throw "out\llvm\bin\$t missing (the build copies it there)" }
}
# Releases bundle an official LLVM release (docs/release.md), not Visual Studio's copy,
# which Microsoft signs. Configure with -DBKR_LLVM_DIR=<official LLVM>\bin.
$clang = Join-Path $root "out\llvm\bin\clang.exe"
$signer = (Get-AuthenticodeSignature $clang).SignerCertificate
if (-not $AllowVsLlvm -and $signer -and $signer.Subject -like "*Microsoft*") {
    throw "out\llvm\bin\clang.exe is Visual Studio's LLVM; set BKR_LLVM_DIR to an official LLVM release (or pass -AllowVsLlvm for a local test zip)"
}
$clangVersion = (& $clang --version | Select-Object -First 1)
$lldVersion = (& (Join-Path $root "out\llvm\bin\lld-link.exe") --version | Select-Object -First 1)
Write-Host "bundled: $clangVersion"
# packaging\NOTICES-windows.txt lists the third-party code in the LLVM 23.1.7 release binaries
if (-not $AllowVsLlvm -and ($clangVersion -notlike "clang version 23.1.7 (*" -or $lldVersion -notlike "LLD 23.1.7 (*")) {
    throw "out\llvm\bin is not LLVM 23.1.7 ($clangVersion; $lldVersion): packaging\NOTICES-windows.txt describes the third-party code of LLVM 23.1.7 (docs/release.md)"
}
# the license files of the package (untracked files are not in a fresh clone of a tag)
foreach ($f in "LLVM-LICENSE.TXT", "nod-LICENSES.txt", "NOTICES-windows.txt", "fonts\NotoSansJP-OFL.txt", "fonts\NotoSansJP-Regular.otf") {
    if (-not (Test-Path (Join-Path $root "packaging\$f"))) { throw "packaging\$f is missing" }
}
# from scratch, so nothing of a test run (module/, nand/, logs) gets in
if (Test-Path $dist) { Remove-Item $dist -Recurse -Force }
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item $exe $dist -Force
Copy-Item (Join-Path $root "out\SDL3.dll") $dist -Force   # gamepads (zlib license)
Copy-Item (Join-Path $root "README.md") $dist -Force
Copy-Item (Join-Path $root "LICENSE") $dist -Force   # GPL-2.0: the license goes with the binary
# the compiler that builds the game code on the player's PC (LLVM: Apache-2.0 with LLVM exceptions)
New-Item -ItemType Directory -Force (Join-Path $dist "llvm\bin") | Out-Null
Copy-Item (Join-Path $root "out\llvm\bin\clang.exe"), (Join-Path $root "out\llvm\bin\lld-link.exe") (Join-Path $dist "llvm\bin") -Force
Copy-Item (Join-Path $root "packaging\LLVM-LICENSE.TXT") (Join-Path $dist "llvm") -Force
# the licenses of the libraries in the exe (Dear ImGui, nod) and of SDL3.dll, and the notices for
# the code of other projects in these files and in the LLVM binaries
$lic = Join-Path $dist "licenses"
foreach ($l in @(@("imgui", "imgui-src"), @("SDL3", "sdl3_prebuilt-src"))) {
    $src = Join-Path $root "build\windows-clang\_deps\$($l[1])\LICENSE.txt"
    if (-not (Test-Path $src)) { throw "no license file $src" }
    New-Item -ItemType Directory -Force (Join-Path $lic $l[0]) | Out-Null
    Copy-Item $src (Join-Path $lic $l[0]) -Force
}
New-Item -ItemType Directory -Force (Join-Path $lic "nod") | Out-Null
Copy-Item (Join-Path $root "packaging\nod-LICENSES.txt") (Join-Path $lic "nod\LICENSES.txt") -Force
Copy-Item (Join-Path $root "packaging\NOTICES-windows.txt") (Join-Path $lic "NOTICES.txt") -Force
@"
Third-party software in this package

MyRecompAgents.exe (linked into the program)
    Dear ImGui (the launcher and the settings). MIT license: imgui\LICENSE.txt.
    nod (the disc image reader), with the Rust crates and the C libraries in it (bzip2,
    liblzma, zlib, zstd): nod\LICENSES.txt. Source code: https://github.com/encounter/nod

SDL3.dll
    SDL 3. zlib license: SDL3\LICENSE.txt.

llvm\bin\clang.exe, llvm\bin\lld-link.exe
    LLVM. Apache License 2.0 with LLVM exceptions: ..\llvm\LLVM-LICENSE.TXT.

fonts\NotoSansJP-Regular.otf
    Noto Sans JP. SIL Open Font License 1.1: ..\fonts\NotoSansJP-OFL.txt.

NOTICES.txt
    The notices for code from other projects in the files above: the fonts of Dear
    ImGui, the FXAA and CAS shaders and the Unicode tables of the C++ standard library
    in the program, parts of SDL, the Rust standard library in nod, parts of LLVM and
    the Microsoft C runtime.
"@ -replace "`r?`n", "`r`n" | Set-Content -Encoding ascii (Join-Path $lic "README.txt")
# the Japanese font of the launcher and F1 (Noto Sans JP, SIL Open Font License; its license goes with it)
New-Item -ItemType Directory -Force (Join-Path $dist "fonts") | Out-Null
Copy-Item (Join-Path $root "packaging\fonts\NotoSansJP-Regular.otf"), (Join-Path $root "packaging\fonts\NotoSansJP-OFL.txt") (Join-Path $dist "fonts") -Force
# Ship a precompiled shader cache: the GX states recorded in data/shadercache (plus any the
# development build has seen in out/shadercache), compiled here with Microsoft's HLSL
# compiler. A fresh install then does not compile on first play, and under Wine/Proton the
# game does not depend on Wine's own HLSL compiler for these shaders.
$dstCache = Join-Path $dist "shadercache"
New-Item -ItemType Directory -Force $dstCache | Out-Null
Get-ChildItem $dstCache -Filter *.cso | Remove-Item   # blobs of an earlier package; rebuilt below
foreach ($k in "vs_keys.bin", "ps_keys.bin") {
    $bytes = [byte[]]@()
    foreach ($src in (Join-Path $root "data\shadercache\$k"), (Join-Path $root "out\shadercache\$k"), (Join-Path $dstCache $k)) {
        if (Test-Path $src) { $bytes += [IO.File]::ReadAllBytes($src) }
    }
    [IO.File]::WriteAllBytes((Join-Path $dstCache $k), $bytes)   # de-duplicated by the precompile step
}
if ((Get-Item (Join-Path $dstCache "vs_keys.bin")).Length -gt 0) {
    # piped, so PowerShell waits for the exe (a windowed program) and sets $LASTEXITCODE
    & $exe --precompile-shaders $dstCache | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "shader precompilation failed" }
} else { "no recorded shaders yet (play a while in the development build first)" }
# Plain text for players (Windows opens .md files awkwardly): the three steps, nothing else.
@"
MySims Agents - recompiled for PC (MyRecomp - Agents)

You need your own copy of the game. This package contains no game files and no game code.

INSTALLATION

1. Extract the zip file into a folder that you own, for example Documents. Do not use
   Program Files. Do not start the game from inside the zip file.
2. Start MyRecompAgents.exe.
3. To keep all data in this folder, for example on a USB drive, select "Portable install".
   If not, the data goes to %LOCALAPPDATA%\MyRecompAgents.
4. Press "Install from disc image..." and select your disc image of MySims Agents (USA,
   Europe or Japan; ISO, RVZ, WIA or WBFS). The installation needs 2.2 GB of disk space.
   You do not need the disc image after this step.
5. Wait while the launcher builds the game. This takes about one minute on most PCs. The
   launcher does this again only after an update.
6. Press Play.

USE

Settings:        the Settings tab of the launcher, or F1 in the game
Controls:        the launcher shows the controls for keyboard, mouse and gamepad
Wii Remote:      F1 > Input > "Pair a Wii Remote", then press the red SYNC button below the
                 battery cover. You need a sensor bar for the pointer.
Motion control:  F1 > Input > Motion controller (DSU). See README.md.
Saves:           F1 > System > "Open data folder". An update does not change your saves.
"@ | Set-Content (Join-Path $dist "HOW TO PLAY.txt")
"packaged to $dist"
# The zip players download: the folder above, nothing else (no game data, no debug info).
if (-not $Version) {
    $vfile = Get-ChildItem (Join-Path $root "build") -Recurse -Filter bkr_version.cpp -ErrorAction SilentlyContinue | Select-Object -First 1
    $Version = if ($vfile -and ((Get-Content $vfile.FullName -Raw) -match 'g_version\[\] = "([^"]*)"')) { $Matches[1] } else { "dev" }
}
$zip = Join-Path $root "dist\MyRecompAgents-$Version-windows-x64.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $dist -DestinationPath $zip
"zipped to $zip ($([math]::Round((Get-Item $zip).Length / 1MB, 1)) MB)"
# Its checksum, in sha256sum's format: the in-game updater (runtime/update_install.cpp) downloads
# both release files and installs the zip only if it matches. Upload both to the release.
$sum = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLowerInvariant()
$sumFile = "$zip.sha256"
[System.IO.File]::WriteAllText($sumFile, "$sum  $(Split-Path -Leaf $zip)`n", (New-Object System.Text.UTF8Encoding $false))
"checksum in $sumFile"
