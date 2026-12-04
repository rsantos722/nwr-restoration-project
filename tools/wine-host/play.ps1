# Play the original game natively on Windows (counterpart of play.sh).
#
#   tools\wine-host\play.ps1 [host | join <ip>] [KEY=VALUE ...]
#
# Needs build-wine-host\host.exe (from build.sh) and the game in unpacked\.
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path "$PSScriptRoot\..\..").Path

$Mode = 'host'; $Extra = @($args)
if ($Extra.Count -and $Extra[0] -eq 'host') { $Extra = @($Extra | Select-Object -Skip 1) }
elseif ($Extra.Count -and $Extra[0] -eq 'join') {
    if ($Extra.Count -lt 2) { throw 'usage: play.ps1 join <ip>' }
    $Mode = 'join'; $HostIp = $Extra[1]; $Extra = @($Extra | Select-Object -Skip 2)
}

$Game = "$Root\unpacked\Registered_NASCAR\NASCARHiQ\eanascrx.dll"
$HostExe = "$Root\build-wine-host\host.exe"
foreach ($f in $Game, $HostExe) { if (-not (Test-Path $f)) { throw "missing $f" } }

# DEP (NXCOMPAT) makes the engine crash on its heap-allocated ATL thunks.
$b = [IO.File]::ReadAllBytes($HostExe); $pe = [BitConverter]::ToInt32($b, 0x3c)
if ([BitConverter]::ToUInt16($b, $pe + 94) -band 0x100) {
    throw "$HostExe is linked with NXCOMPAT; rebuild with tools/wine-host/build.sh"
}

# The engine asks for HKLM\Software\EACom; host.exe redirects that to HKCU.
$Keys = @{
    'HKCU:\Software\EACom\Update\NascarHiQ' = "$Root\unpacked\NASCAR\NASCARHiQ"
    'HKCU:\Software\EACom\Update\GTShare'   = "$Root\unpacked\GTShare\GTShare"
}
foreach ($k in $Keys.Keys) {
    if (-not (Test-Path $k)) { New-Item -Force $k | Out-Null }
    Set-ItemProperty $k InstallDirectory $Keys[$k]
}

# The engine refuses to run unless the desktop is 16-bit.
$Layers = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers'
if (-not (Test-Path $Layers)) { New-Item -Force $Layers | Out-Null }
Set-ItemProperty $Layers $HostExe '~ 16BITCOLOR'

# The engine writes debug.txt/dbgparam.txt to its working directory.
$Session = "$Root\out\windows\$Mode"
New-Item -ItemType Directory -Force $Session | Out-Null
# Same defaults as play.sh; auth/score URLs point at a closed local port.
$Params = @(
    'WIDTH=640', 'HEIGHT=480', 'TRACKNAME=ATL', 'DRIVERID=1', 'DRIVERNAME=Player',
    'NUMLAPS=3', 'FIELDSIZE=2', 'DAMAGE=1', 'DRAWDIST=1', 'QUALIFY=0', 'FLATSHADED=0',
    'LEADERBOARD=0', 'INPUT=0', 'EAAUTHURL=http://127.0.0.1:9/Authorize', 'EACONTEXTID=0',
    'EASCOREURL=http://127.0.0.1:9/Score', 'EASCOREID=0'
)
$Params += if ($Mode -eq 'host') { 'MASTER=1' } else { "HOSTIP=$HostIp" }
$Params += $Extra
Set-Content -Encoding ascii "$Session\params.txt" $Params

Start-Process -WorkingDirectory $Session -FilePath $HostExe -ArgumentList `
    "--dll `"$Game`" --params `"$Session\params.txt`" --title `"NASCAR Web Racing ($Mode)`""
