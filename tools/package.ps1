# Collects a playable build into dist/MyRecompAgents: no game code and no game data.
#   powershell -ExecutionPolicy Bypass -File tools/package.ps1
# On first run the exe asks for the player's disc image, installs the data into game/, and
# builds the game code from it with the bundled compiler (llvm/) into module/.
# -Version names the zip (default: the version the build was made with, "dev" without a tag).
param([string]$Version = "", [switch]$AllowVsLlvm)
$root = Split-Path $PSScriptRoot
$dist = Join-Path $root "dist\MyRecompAgents"
$exe = Join-Path $root "out\MyRecompAgents.exe"
if (-not (Test-Path $exe)) { throw "build first (cmake --build --preset windows-clang)" }
# Never package an exe with the game's code in it (BKR_STATIC_GAME links generated/)
$cache = Join-Path $root "build\windows-clang\CMakeCache.txt"
if (-not (Test-Path $cache) -or (Select-String -Path $cache -Pattern '^BKR_STATIC_GAME:BOOL=ON' -Quiet)) {
    throw "out\MyRecompAgents.exe was not built with BKR_STATIC_GAME=OFF: it may contain game code"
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
Write-Host "bundled: $((& $clang --version | Select-Object -First 1))"
# from scratch, so nothing of a test run (module/, nand/, logs) gets in
if (Test-Path $dist) { Remove-Item $dist -Recurse -Force }
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item $exe $dist -Force
Copy-Item (Join-Path $root "out\SDL3.dll") $dist -Force   # gamepads (zlib licence)
Copy-Item (Join-Path $root "README.md") $dist -Force
Copy-Item (Join-Path $root "LICENSE") $dist -Force   # GPL-2.0: the licence travels with the binary
# the compiler that builds the game code on the player's PC (LLVM: Apache-2.0 with LLVM exceptions)
New-Item -ItemType Directory -Force (Join-Path $dist "llvm\bin") | Out-Null
Copy-Item (Join-Path $root "out\llvm\bin\clang.exe"), (Join-Path $root "out\llvm\bin\lld-link.exe") (Join-Path $dist "llvm\bin") -Force
Copy-Item (Join-Path $root "packaging\LLVM-LICENSE.TXT") (Join-Path $dist "llvm") -Force
# the Japanese font of the launcher and F1 (Noto Sans JP, SIL Open Font License; its licence goes with it)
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

1. Extract this zip ("Extract All...") into a folder you own, such as Documents or
   Desktop. Not Program Files, and don't start the game from inside the zip.
2. Start MyRecompAgents.exe. The first time, press "Install from disc image..." and
   pick your own disc image of MySims Agents (USA, Europe or Japan; ISO, RVZ, WIA or
   WBFS). It copies the game data (about 2.2 GB, under a minute on most PCs) into
   your user folder: %LOCALAPPDATA%\MyRecompAgents. The image isn't needed afterwards.
   Tick "Portable install" first to keep everything in this folder instead (to carry
   it on a USB stick, say).
3. Then it builds the game for your PC from that data, with the compiler in the llvm
   folder. This takes about a minute on most PCs and a few minutes on a slow one, and
   happens again only after an update. Nothing else needs to be installed.
4. Press Play.

Settings: the launcher's Settings tab, or F1 in game.
Controls: listed in the launcher. Gamepads work; so do keyboard and mouse.
Wii Remote: F1 > Input > "Pair a Wii Remote", then the red SYNC button under the
   battery cover. Point with a sensor bar (a Wii's own, or a USB one).
Phone or gyro controller: F1 > Input > Motion controller (DSU); see README.md.
Saves and settings: in %LOCALAPPDATA%\MyRecompAgents (portable install: this folder);
   F1 > System > "Open data folder" shows it. Updates keep them.

No game files and no game code are included. You need your own copy of the game.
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
