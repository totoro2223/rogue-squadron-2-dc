# Quick test series on a disc that make-cdi.ps1 already built: re-packs the ISO with each selector
# entry, runs it hidden and stops when the game says won/lost/FAILED. Writes build-dc\series.txt.
#   .\tools\dreamcast\quick-test.ps1 -Picks 3,15,6 -Seconds 40
param([int[]]$Picks, [int]$Seconds = 40, [string]$StopOn = 'won|lost|FAILED', [string]$Sdk = 'D:\DreamSDK', [int[]]$Shots = @())  # Shots: seconds at which F12 takes a screenshot
$ErrorActionPreference = 'Continue'
$root = Resolve-Path "$PSScriptRoot\..\.."; $sdk = $Sdk
$env:PATH = "$sdk\mingw64\bin;$sdk\usr\bin;$env:PATH"
Set-Location "$root\build-dc"
$out = "$root\build-dc\series.txt"
Remove-Item -ErrorAction SilentlyContinue $out
foreach ($n in $Picks) {
    if ($n -eq -1) { Remove-Item -ErrorAction SilentlyContinue disc\pick.txt } elseif ($n -eq -2) { Set-Content -Encoding ascii disc\pick.txt 'main' } elseif ($n -eq -3) { Set-Content -Encoding ascii disc\pick.txt 'opts' } elseif ($n -eq -4) { Set-Content -Encoding ascii disc\pick.txt 'menu' } else { Set-Content -Encoding ascii disc\pick.txt "$n" }  # -1: no pick, the title screen
    & "$sdk\usr\bin\mkisofs.exe" -quiet -C '0,11702' -V REDTWO -G IP.BIN -r -J -l -o red_two_dc.iso disc | Out-Null
    & "$sdk\usr\bin\cdi4dc.exe" red_two_dc.iso red_two_dc.cdi | Out-Null
    Set-Location $root
    & "$root\tools\dreamcast\run_flycast.ps1" -Seconds $Seconds -StopOn $StopOn -Shots $Shots | Out-Null
    Add-Content $out "=== entry $n"
    Get-Content "$root\build-dc\dc-serial.txt" | Where-Object { $_ -match 'FAILED|won|lost|rule of|level won|\.r2l' } | ForEach-Object { Add-Content $out $_ }
    $s = Get-Content "$root\build-dc\dc-serial.txt" | Where-Object { $_ -match 'state' } | Select-Object -Last 1
    $f = Get-Content "$root\build-dc\dc-serial.txt" | Where-Object { $_ -match 'fps' } | Select-Object -Last 1
    Add-Content $out $s; Add-Content $out $f
    Set-Location "$root\build-dc"
}
Add-Content $out 'DONE'
