param([string]$App, [string]$Out)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force $Out | Out-Null
Add-Type -AssemblyName System.Windows.Forms, System.Drawing

function Save-Screen([string]$Name) {
    $area = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $picture = New-Object System.Drawing.Bitmap $area.Width, $area.Height
    $brush = [System.Drawing.Graphics]::FromImage($picture)
    $brush.CopyFromScreen($area.Location, [System.Drawing.Point]::Empty, $area.Size)
    $picture.Save((Join-Path $Out "$Name.png"))
}

$exe = Join-Path $App "bin\BloodyTube.exe"
$running = Start-Process $exe -PassThru
foreach ($second in 5, 15, 30) {
    Start-Sleep -Seconds $(if ($second -eq 5) { 5 } elseif ($second -eq 15) { 10 } else { 15 })
    Save-Screen "live-$second"
    $running.Refresh()
    if ($running.HasExited) { throw "BloodyTube closed by itself with code $($running.ExitCode)" }
    "after ${second}s: $([math]::Round($running.WorkingSet64 / 1MB)) MB, window '$($running.MainWindowTitle)'"
}
if (-not $running.MainWindowHandle) { throw "BloodyTube shows no window" }
$running.CloseMainWindow() | Out-Null
if (-not $running.WaitForExit(10000)) { $running.Kill(); throw "BloodyTube did not close" }
"closed with code $($running.ExitCode)"
