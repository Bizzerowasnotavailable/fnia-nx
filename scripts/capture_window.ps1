param(
  [string]$out = "shot.png",
  [string]$proc = "eden",
  [int]$w = 1000,
  [int]$h = 720,
  [int]$clickX = -1,
  [int]$clickY = -1
)
# Show the emulator window, capture it, then minimize it again.
# Windows only.
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class CW {
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int hh, bool repaint);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
$p = Get-Process $proc -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $p) { Write-Output "no window"; exit 2 }
$hnd = $p.MainWindowHandle
[CW]::ShowWindow($hnd, 1) | Out-Null
Start-Sleep -Milliseconds 200
[CW]::MoveWindow($hnd, 0, 0, $w, $h, $true) | Out-Null
[CW]::SetWindowPos($hnd, [IntPtr](-1), 0, 0, 0, 0, 0x41) | Out-Null
[CW]::SetForegroundWindow($hnd) | Out-Null
Start-Sleep -Milliseconds 900
if ($clickX -ge 0) {
  [CW]::SetCursorPos($clickX, $clickY) | Out-Null
  Start-Sleep -Milliseconds 120
  [CW]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 80
  [CW]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 600
}
$r = New-Object CW+RECT
[CW]::GetWindowRect($hnd, [ref]$r) | Out-Null
$ww = $r.Right - $r.Left
$hh = $r.Bottom - $r.Top
$bmp = New-Object System.Drawing.Bitmap $ww, $hh
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)
$bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose()
$bmp.Dispose()
[CW]::SetWindowPos($hnd, [IntPtr](-2), 0, 0, 0, 0, 0x03) | Out-Null
[CW]::ShowWindow($hnd, 6) | Out-Null
Write-Output "$out ${ww}x${hh}"
