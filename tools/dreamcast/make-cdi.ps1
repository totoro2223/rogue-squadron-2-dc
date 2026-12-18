# Configures, builds and packs build-dc\red_two_dc.cdi.
# -Data is the folder extract.py wrote from your own disc.
param([string]$Sdk = 'D:\DreamSDK', [string]$Build = 'build-dc', [string]$Data = "$PSScriptRoot\..\..\..\extracted\data",
      [string]$Pick = '',  # test discs: a selector entry number, or 'tour'
      [string]$Levels = '')  # repack only these levels ("l05 l12"); the rest of the disc stays as it is
$ErrorActionPreference = 'Stop'
$root = Resolve-Path "$PSScriptRoot\..\.."
$dc = "$Sdk\opt\toolchains\dc"
$env:PATH = "$Sdk\mingw64\bin;$Sdk\usr\bin;$env:PATH"
$env:KOS_BASE = "$dc\kos"
$env:KOS_CC_BASE = "$dc\sh-elf"
function Invoke-Tool($exe) { & $exe @args; if ($LASTEXITCODE) { throw "$exe failed ($LASTEXITCODE)" } }

$env:PYTHONDONTWRITEBYTECODE = '1'
if (-not $Levels) {
    Invoke-Tool python "$PSScriptRoot\pack.py" $Data "$root\$Build\disc\ships"
    Invoke-Tool python "$PSScriptRoot\effects.py" $Data "$root\$Build\disc"
    Invoke-Tool python "$PSScriptRoot\frontend.py" $Data "$root\$Build\disc\ships"
}
Invoke-Tool python "$PSScriptRoot\ui_assets.py" $Data "$root\$Build\disc"
if (-not (Test-Path "$root\$Build\disc\mus\t10.r2b")) { Invoke-Tool python "$PSScriptRoot\music.py" $Data "$root\$Build\disc" }
if (-not (Test-Path "$root\$Build\disc\hangar\hangar.bin")) { Invoke-Tool python "$PSScriptRoot\hangar.py" $Data "$root\$Build\disc" }
# every level (or those asked for)
Invoke-Tool python "$PSScriptRoot\world.py" $Data "$root\$Build\disc\lvl" @($Levels -split ' ' | Where-Object { $_ })
Remove-Item -ErrorAction SilentlyContinue "$root\$Build\disc\terrain.r2t", "$root\$Build\disc\pick.txt"
if ($Pick) { Set-Content -Encoding ascii "$root\$Build\disc\pick.txt" $Pick }
# the first mission: surface, fighters and trench
foreach ($p in '01', '02', '03') {
    Invoke-Tool python "$PSScriptRoot\level.py" "$Data\..\lvlPack00\l01" $p "$root\$Build\disc\phase$p.r2l"
}
Invoke-Tool cmake -S $root -B "$root\$Build" -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$root\cmake\toolchains\dreamcast.cmake"
Invoke-Tool cmake --build "$root\$Build"
Push-Location "$root\$Build"
try {
    Invoke-Tool "$dc\sh-elf\bin\sh-elf-objcopy.exe" -R .stack -O binary src\platform\dreamcast\red_two_dc.elf red_two_dc.bin
    New-Item -ItemType Directory -Force disc | Out-Null
    Invoke-Tool "$dc\kos\utils\scramble\scramble.exe" red_two_dc.bin disc\1ST_READ.BIN
    Invoke-Tool "$dc\kos\utils\makeip\makeip.exe" -f -g REDTWO IP.BIN
    # session layout of a self-booting CD-R (data track at LBA 11702)
    Invoke-Tool "$Sdk\usr\bin\mkisofs.exe" -quiet -C '0,11702' -V REDTWO -G IP.BIN -r -J -l -o red_two_dc.iso disc
    Invoke-Tool "$Sdk\usr\bin\cdi4dc.exe" red_two_dc.iso red_two_dc.cdi | Out-Null
    Write-Host "Built $root\$Build\red_two_dc.cdi"
} finally { Pop-Location }
