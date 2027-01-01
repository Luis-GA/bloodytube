param([string]$App, [string]$Out)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force $Out | Out-Null
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -Namespace Hand -Name Mouse -MemberDefinition @"
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint what, int x, int y, uint data, System.UIntPtr extra);
[DllImport("user32.dll")] public static extern bool PostMessage(System.IntPtr window, uint what, System.IntPtr a, System.IntPtr b);
"@

function Save-Screen([string]$Name) {
    $area = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $picture = New-Object System.Drawing.Bitmap $area.Width, $area.Height
    $brush = [System.Drawing.Graphics]::FromImage($picture)
    $brush.CopyFromScreen($area.Location, [System.Drawing.Point]::Empty, $area.Size)
    $picture.Save((Join-Path $Out "$Name.png"))
}

function Press-At([int]$X, [int]$Y) {
    [Hand.Mouse]::SetCursorPos($X, $Y) | Out-Null
    Start-Sleep -Milliseconds 200
    [Hand.Mouse]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 80
    [Hand.Mouse]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
}

function Look([string]$Name, [int]$After) {
    Start-Sleep -Seconds $After
    Save-Screen $Name
    $running.Refresh()
    if ($running.HasExited) { throw "BloodyTube closed by itself with code $($running.ExitCode)" }
    "${Name}: $([math]::Round($running.WorkingSet64 / 1MB)) MB, $([math]::Round($running.TotalProcessorTime.TotalSeconds, 1)) s of processor time"
}

function Get-Patch([string]$Name) {
    $picture = [System.Drawing.Bitmap]::FromFile((Join-Path $Out "$Name.png"))
    $sum = foreach ($x in 250, 400, 550, 700, 850) { foreach ($y in 200, 300, 400) { $picture.GetPixel($x, $y).ToArgb() } }
    $picture.Dispose()
    $sum -join ","
}

$home_dir = Join-Path $env:APPDATA "bloodytube"
New-Item -ItemType Directory -Force $home_dir | Out-Null
Copy-Item fixtures/offline/* $home_dir -Recurse -Force

$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$running = Start-Process (Join-Path $App "bin\BloodyTube.exe") -PassThru
Look "1-home" 10
$window = $running.MainWindowHandle
if (-not $window) { throw "BloodyTube shows no window" }
Press-At 110 325
Look "2-downloads" 2
Press-At 480 290
Look "3-video" 4
Look "4-video-later" 3
Press-At 872 560
Look "5-floating" 3
Look "6-floating-later" 2
$moves = (Get-Patch "3-video") -ne (Get-Patch "4-video-later")
[Hand.Mouse]::PostMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
if (-not $running.WaitForExit(10000)) { $running.Kill(); throw "BloodyTube did not close" }
"closed with code $($running.ExitCode)"
if (-not $moves) { throw "the picture does not move" }
"the video plays"
