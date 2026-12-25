param(
    [string]$Destination = (Join-Path $PSScriptRoot '../../_build/remote-deps'),
    [string]$Kit = 'D:/Qt/Qt-6.12.1-VC2026-X64-H-MD-2026-11-26',
    [switch]$Offline
)
$ErrorActionPreference = 'Stop'
$Destination = [IO.Path]::GetFullPath($Destination)
New-Item -ItemType Directory -Force $Destination | Out-Null
foreach ($Name in 'Build-Ssh.ps1','Hybrid.cmake','agent.diff','NOTICE.txt') {
    # Restore the exact upstream patch bytes independently of core.autocrlf.
    $Text = [IO.File]::ReadAllText((Join-Path $PSScriptRoot $Name)).Replace([string][char]13,'')
    [IO.File]::WriteAllText((Join-Path $Destination $Name),$Text)
}
Copy-Item -LiteralPath "$PSScriptRoot/../../HyperCommanderBuiltInPlugin/HyperSsh/source-lock.json" -Destination $Destination
Push-Location $Destination
try {
    & "$PSScriptRoot/Prepare.ps1" -Destination $Destination -Offline:$Offline
    foreach ($Config in 'Release','Debug') {
        & "$Destination/Build-Ssh.ps1" -Kit $Kit -Config $Config
    }
    $Output = Join-Path $Destination 'notices/libssh'
    New-Item -ItemType Directory -Force $Output | Out-Null
    Copy-Item src/libssh-0.12.2/COPYING,src/libssh-0.12.2/AUTHORS,cache/libssh-0.12.2.tar.xz,cache/libssh-0.12.2.tar.xz.asc,cache/key.asc,cache/OpenSSL-LICENSE.txt,agent.diff,Hybrid.cmake,Build-Ssh.ps1,source-lock.json,NOTICE.txt -Destination $Output
} finally {
    Pop-Location
}
