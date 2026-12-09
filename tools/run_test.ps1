# Runs the game for a fixed time with the given arguments, then makes sure it is closed.
param(
    [int]$Seconds = 30,
    [string]$GameArgs = "--nobox --skip-launcher",
    [string]$Exe = ""
)
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot "..\out\MyRecompAgents.exe" }
$exe = $Exe
$dir = Split-Path $exe
Get-Process MyRecompAgents* -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Resolve-Path $Exe).Path } | Stop-Process -Force
Remove-Item (Join-Path $dir "shot_*") -ErrorAction SilentlyContinue
# The window opens in the foreground (scripted runs ignore real keyboard and mouse input), unless
# another app is fullscreen (a game, a video, a presentation): then it starts minimized.
Add-Type -Namespace RunTest -Name Win -MemberDefinition @'
[DllImport("shell32.dll")] public static extern int SHQueryUserNotificationState(out int state);
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hwnd, int cmd);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
'@
$state = 0
[void][RunTest.Win]::SHQueryUserNotificationState([ref]$state)
# 2 busy (fullscreen app), 3 Direct3D fullscreen, 4 presentation mode
$fullscreen = $state -in 2, 3, 4
$style = if ($fullscreen) { "Minimized" } else { "Normal" }
$p = Start-Process -FilePath $exe -ArgumentList $GameArgs -WorkingDirectory $dir -PassThru -WindowStyle $style
if (-not $fullscreen) {
    for ($i = 0; $i -lt 100 -and $p.MainWindowHandle -eq 0 -and -not $p.HasExited; $i++) { Start-Sleep -Milliseconds 100; $p.Refresh() }
    if ($p.MainWindowHandle -ne 0) {
        [void][RunTest.Win]::ShowWindow($p.MainWindowHandle, 9)   # SW_RESTORE
        [void][RunTest.Win]::SetForegroundWindow($p.MainWindowHandle)
    }
} else { "another app is fullscreen: the game window starts minimized" }
if (-not $p.WaitForExit($Seconds * 1000)) {
    $p.Refresh()
    $cpu = $p.TotalProcessorTime.TotalSeconds
    Stop-Process -Id $p.Id -Force
    "stopped after $Seconds s, {0:N1} s CPU time" -f $cpu
} else {
    "exited with code $($p.ExitCode)"
}
Get-Process MyRecompAgents* -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Resolve-Path $Exe).Path } | Stop-Process -Force
