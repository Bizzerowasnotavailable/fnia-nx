param(
  [Parameter(Mandatory = $true)][string]$exe,
  [Parameter(Mandatory = $true)][string]$out
)
# Save the icon of the game exe as a PNG, for the NRO icon.
Add-Type -AssemblyName System.Drawing
$icon = [System.Drawing.Icon]::ExtractAssociatedIcon($exe)
if (-not $icon) { Write-Output "no icon in $exe"; exit 2 }
$bitmap = $icon.ToBitmap()
$bitmap.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
Write-Output "$out $($bitmap.Width)x$($bitmap.Height)"
