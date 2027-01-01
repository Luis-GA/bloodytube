param([string]$App, [string]$Out)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force $Out | Out-Null
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -Namespace Hand -Name Mouse -MemberDefinition @"
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint what, int x, int y, uint data, System.UIntPtr extra);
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

$running = Start-Process (Join-Path $App "bin\BloodyTube.exe") -PassThru
Look "1-home" 10
if (-not $running.MainWindowHandle) { throw "BloodyTube shows no window" }
Press-At 470 240
Look "2-video" 8
Look "3-video-later" 6
$running.CloseMainWindow() | Out-Null
if (-not $running.WaitForExit(10000)) { $running.Kill(); throw "BloodyTube did not close" }
"closed with code $($running.ExitCode)"
