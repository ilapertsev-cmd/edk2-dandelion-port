[CmdletBinding()]
param(
    [string]$OutputImage = "$PSScriptRoot\..\output\winpe.img",
    [string]$WorkRoot = "C:\winpe_work"
)

$ErrorActionPreference = "Stop"
$adkRoots = @(
    "${env:ProgramFiles(x86)}\Windows Kits\10\Assessment and Deployment Kit",
    "$env:ProgramFiles\Windows Kits\10\Assessment and Deployment Kit"
)

$winpeWim = $null
$bootAarch64 = $null
foreach ($adkRoot in $adkRoots) {
    if (-not (Test-Path $adkRoot)) { continue }

    $candidateWims = @(
        "$adkRoot\Windows Preinstallation Environment\amd64\en-us\winpe.wim",
        "$adkRoot\Windows Preinstallation Environment\arm64\en-us\winpe.wim"
    )
    foreach ($candidate in $candidateWims) {
        if (Test-Path $candidate) { $winpeWim = $candidate; break }
    }

    $candidateBoot = "$adkRoot\Windows Preinstallation Environment\arm64\en-us\bootaa64.efi"
    if (Test-Path $candidateBoot) { $bootAarch64 = $candidateBoot }
    if ($winpeWim -and $bootAarch64) { break }
}

if (-not $winpeWim) {
    throw "WinPE WIM not found. Install a supported Windows 10 ADK 21H2/22H2 WinPE add-on."
}
if (-not $bootAarch64) {
    throw "bootaa64.efi not found. Install the ARM64 Windows 10 WinPE add-on."
}

$winpeWimInfo = dism.exe /English /Get-WimInfo /WimFile:"$winpeWim"
if (($winpeWimInfo -join "`n") -match "(24H2|23H2|25H2|26100|26200)") {
    throw "Windows 11/24H2-or-newer WinPE detected. This build requires Windows 10 1809/1909/2004/21H2."
}

New-Item -ItemType Directory -Force $WorkRoot | Out-Null
$mountDir = Join-Path $WorkRoot "mount"
$sourcesDir = Join-Path $WorkRoot "sources"
$mediaDir = Join-Path $WorkRoot "media"
New-Item -ItemType Directory -Force $mountDir,$sourcesDir,$mediaDir | Out-Null

$sourceWim = Join-Path $sourcesDir "boot.wim"
$minWim = Join-Path $sourcesDir "boot_min.wim"
Copy-Item $winpeWim $sourceWim -Force

dism.exe /English /Mount-Image /ImageFile:"$sourceWim" /Index:1 /MountDir:"$mountDir" /ReadOnly:N
if ($LASTEXITCODE -ne 0) { throw "Failed to mount WinPE WIM" }

$startNet = Join-Path $mountDir "Windows\System32\startnet.cmd"
Set-Content -Path $startNet -Encoding ASCII -Value @(
    "@echo off"
    "wpeinit"
    "start cmd.exe"
    "start taskmgr.exe"
) 

dism.exe /English /Unmount-Image /MountDir:"$mountDir" /Commit
if ($LASTEXITCODE -ne 0) { throw "Failed to commit WinPE WIM" }

dism.exe /English /Export-Image /SourceImageFile:"$sourceWim" /SourceIndex:1 /DestinationImageFile:"$minWim" /Compress:max
if ($LASTEXITCODE -ne 0) { throw "Failed to export compressed WinPE WIM" }

$wimSize = (Get-Item $minWim).Length
if ($wimSize -gt 280MB) {
    throw "Compressed boot.wim is $wimSize bytes; expected 220-280 MB."
}

$vhd = Join-Path $WorkRoot "winpe320.vhd"
Remove-Item $vhd -Force -ErrorAction SilentlyContinue
$diskpartScript = Join-Path $WorkRoot "winpe-diskpart.txt"
@"
create vdisk file="$vhd" maximum=320 type=fixed
select vdisk file="$vhd"
attach vdisk
create partition primary
format fs=fat32 quick
assign
"@ | Set-Content -Encoding ASCII $diskpartScript
$diskpartOutput = & diskpart.exe /s $diskpartScript
$diskpartOutput | ForEach-Object { Write-Host $_ }

$volume = Get-PSDrive -PSProvider FileSystem | Where-Object {
    $_.Free -ge 300MB -and (Test-Path (Join-Path $_.Root "EFI")) -eq $false
} | Select-Object -Last 1
if (-not $volume) { throw "Could not find attached WinPE VHD drive" }
$driveRoot = $volume.Root

New-Item -ItemType Directory -Force (Join-Path $driveRoot "EFI\Boot"),(Join-Path $driveRoot "EFI\Microsoft\Boot"),(Join-Path $driveRoot "sources") | Out-Null
Copy-Item $bootAarch64 (Join-Path $driveRoot "EFI\Boot\bootaa64.efi") -Force
Copy-Item $minWim (Join-Path $driveRoot "sources\boot.wim") -Force

$bcd = Join-Path $driveRoot "EFI\Microsoft\Boot\BCD"
bcdedit.exe /createstore $bcd
bcdedit.exe /store $bcd /create {bootmgr} /d "WinPE ARM64"
bcdedit.exe /store $bcd /set {bootmgr} displayorder "{default}"
bcdedit.exe /store $bcd /set {bootmgr} timeout 2

$ramOptions = (bcdedit.exe /store $bcd /create "{ramdiskoptions}" /d "Ramdisk options").Split()[2]
bcdedit.exe /store $bcd /set $ramOptions ramdisksdidevice boot
bcdedit.exe /store $bcd /set $ramOptions ramdisksdipath "\boot\boot.sdi"

$default = (bcdedit.exe /store $bcd /create /d "WinPE ARM64" /application osloader).Split()[2]
bcdedit.exe /store $bcd /set $default device "ramdisk=[boot]\sources\boot.wim,{$ramOptions}"
bcdedit.exe /store $bcd /set $default osdevice "ramdisk=[boot]\sources\boot.wim,{$ramOptions}"
bcdedit.exe /store $bcd /set $default path "\Windows\System32\boot\winload.efi"
bcdedit.exe /store $bcd /set $default systemroot "\Windows"
bcdedit.exe /store $bcd /set $default winpe yes
bcdedit.exe /store $bcd /set $default nointegritychecks yes
bcdedit.exe /store $bcd /set $default testsigning yes
bcdedit.exe /store $bcd /set $default nx OptIn
bcdedit.exe /store $bcd /set {bootmgr} default $default

@"
select vdisk file="$vhd"
detach vdisk
"@ | Set-Content -Encoding ASCII (Join-Path $WorkRoot "winpe-detach.txt")
& diskpart.exe /s (Join-Path $WorkRoot "winpe-detach.txt") | Out-Host

New-Item -ItemType Directory -Force (Split-Path $OutputImage) | Out-Null
$bytes = [long](320MB)
$in = [System.IO.File]::OpenRead($vhd)
$out = [System.IO.File]::Create($OutputImage)
$buffer = New-Object byte[] 4MB
$remaining = $bytes
while ($remaining -gt 0) {
    $toRead = [Math]::Min($buffer.Length, $remaining)
    $read = $in.Read($buffer, 0, $toRead)
    if ($read -le 0) { break }
    $out.Write($buffer, 0, $read)
    $remaining -= $read
}
$in.Dispose()
$out.Dispose()

$imageSize = (Get-Item $OutputImage).Length
Write-Host "WINPE_IMAGE=$OutputImage"
Write-Host "WINPE_IMAGE_SIZE=$imageSize"
