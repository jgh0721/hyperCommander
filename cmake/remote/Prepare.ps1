param([Parameter(Mandatory)][string]$Destination,[switch]$Offline)
$ErrorActionPreference='Stop'
Set-Location $Destination
New-Item -ItemType Directory -Force cache,src,out,gnupg | Out-Null
$Files=Get-Content -Raw source-lock.json | ConvertFrom-Json
foreach($Entry in $Files){
    $File="cache/$($Entry.file)"
    if(!(Test-Path $File)){
        if($Offline){throw "Missing $File"}
        & curl.exe -fSL --retry 2 --proto '=https' --proto-redir '=https' $Entry.url -o "$File.part"
        if($LASTEXITCODE -or (Get-FileHash "$File.part").Hash -ne $Entry.sha256){throw $File}
        Move-Item -LiteralPath "$File.part" -Destination $File
    }
    if((Get-FileHash $File).Hash -ne $Entry.sha256){throw "Digest failed $File"}
}
$Gpg='C:/Program Files/Git/usr/bin/gpg.exe'
& $Gpg --batch --no-autostart --homedir ./gnupg --import cache/key.asc
if($LASTEXITCODE){throw 'release key'}
$Check=& $Gpg --batch --no-autostart --homedir ./gnupg --status-fd 1 --verify cache/libssh-0.12.2.tar.xz.asc cache/libssh-0.12.2.tar.xz
if($LASTEXITCODE -or !($Check -match 'VALIDSIG 88A228D89B07C2C77D0C780903D5DF8CFDD3E8E7 ')){throw 'release signature'}
if(!(Test-Path src/libssh-0.12.2)){tar.exe -xf cache/libssh-0.12.2.tar.xz -C src; if($LASTEXITCODE){throw "libssh extraction"}}
