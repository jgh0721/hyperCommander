param([Parameter(Mandatory=$true)][string]$Root)
$ErrorActionPreference = 'Stop'
$Base = Join-Path ([IO.Path]::GetTempPath()) ('hc-loader-' + [guid]::NewGuid().ToString('N'))
$Package = 'Addons/WFX/HyperSsh'
try {
    [void][IO.Directory]::CreateDirectory("$Base/$Package")
    [void][IO.Directory]::CreateDirectory("$Base/Libs")
    foreach ($Name in 'hc_remote_2d_tests.exe','hc_remote_signed_loader.exe','Qt6Core.dll','Libs/ssh.dll',
        "$Package/HyperSsh.dll","$Package/HyperSsh.json","$Package/source-lock.json") {
        Copy-Item -LiteralPath "$Root/$Name" -Destination "$Base/$Name"
    }
    function Assert-Loader([string]$Stage, [bool]$Expected) {
        & "$Base/hc_remote_2d_tests.exe" unit
        if (($LASTEXITCODE -eq 0) -ne $Expected) { throw "Unexpected validation loader result: $Stage" }
        Write-Output "PASS $Stage"
    }
    Assert-Loader 'original' $true
    [void][IO.Directory]::CreateDirectory("$Base/.update")
    [IO.File]::WriteAllText("$Base/.update/active.json",'{}')
    Assert-Loader 'before health check' $false
    Remove-Item -LiteralPath "$Base/.update/active.json"
    Assert-Loader 'after health check' $true
    Remove-Item -LiteralPath "$Base/$Package/source-lock.json"
    Assert-Loader 'missing source lock' $false
    Copy-Item "$Root/$Package/source-lock.json" "$Base/$Package"
    # A harmless PE overlay represents a byte-different ABI-compatible library.
    [IO.File]::AppendAllText("$Base/Libs/ssh.dll",'replacement fixture')
    Assert-Loader 'replacement' $true
    [IO.File]::AppendAllText("$Base/$Package/HyperSsh.json",' ')
    Assert-Loader 'modified manifest' $false
    Copy-Item "$Root/$Package/HyperSsh.json" "$Base/$Package" -Force
    $Sign = Get-ChildItem 'C:/Program Files (x86)/Windows Kits/10/bin/*/x64/signtool.exe' | Select-Object -Last 1
    if (-not $Sign) { throw 'Windows SDK signtool required' }
    # This ephemeral test key never enters an OS certificate store or the product pins.
    $Key = [Security.Cryptography.RSA]::Create(2048)
    $Request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=HC isolated loader test',$Key,
        [Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $Usage = [Security.Cryptography.OidCollection]::new()
    [void]$Usage.Add([Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.3'))
    $Request.CertificateExtensions.Add([Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($Usage,$false))
    $Cert = $Request.CreateSelfSigned([DateTimeOffset]::Now.AddMinutes(-1),[DateTimeOffset]::Now.AddHours(1))
    try {
        [IO.File]::WriteAllBytes("$Base/test.pfx",$Cert.Export([Security.Cryptography.X509Certificates.X509ContentType]::Pfx))
        & $Sign.FullName sign /fd SHA256 /f "$Base/test.pfx" "$Base/$Package/HyperSsh.dll"
        if ($LASTEXITCODE) { throw 'Fixture signature failed' }
    } finally { $Cert.Dispose(); $Key.Dispose() }
    $Files = foreach ($Leaf in 'HyperSsh.dll','HyperSsh.json','source-lock.json') {
        $File = Get-Item "$Base/$Package/$Leaf"
        @{path="Libs/RootFiles/$Package/$Leaf";size=$File.Length;sha256=(Get-FileHash $File.FullName).Hash.ToLowerInvariant()}
    }
    [IO.File]::WriteAllText("$Base/product-inventory.json",(@{files=$Files} | ConvertTo-Json -Depth 4))
    & "$Base/hc_remote_signed_loader.exe" deny
    if ($LASTEXITCODE) { throw 'Untrusted test certificate accepted' }
    Write-Output 'PASS signed loader rejects untrusted certificate with matching inventory'
} finally {
    if (Test-Path -LiteralPath $Base) { Remove-Item -LiteralPath $Base -Recurse -Force }
}
