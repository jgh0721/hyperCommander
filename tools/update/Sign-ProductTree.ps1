param([Parameter(Mandatory=$true)][string]$Root,[string]$CacheRoot,[Parameter(Mandatory=$true)][string]$ExifPins)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'ProductSigning.psm1') -Force -DisableNameChecking
$Root = [IO.Path]::GetFullPath($Root)
if (-not $CacheRoot) { $CacheRoot = Join-Path $PSScriptRoot '../../_build/signing-cache' }
Assert-UpdatePlainPath $Root
$Names = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($Name in @('HyperCommander.exe','HyperCommanderAdmin.exe','HyperEditor.exe','HyperCompare.exe','HyperSearch.exe','HyperCompareCli.exe','HyperEditorWeb.exe','QtWebEngineProcess.exe','hc-plugin-host-x64.exe','hc-plugin-inspect.exe','hc-search-index.exe','hc-indexd.exe','hc-markdown-render.exe','hc-rst-preview.exe','HyperCommanderUpdater.exe','Everything64.dll')) {
    if (Test-Path -LiteralPath (Join-Path $Root $Name) -PathType Leaf) { [void]$Names.Add($Name) }
}
foreach ($Name in 'Addons/WFX/HyperSsh/HyperSsh.dll','Libs/ssh.dll','Libs/ghostty-vt.dll','Addons/WDX/HyperTag/hc_tag_core.dll','Libs/libheif/libheif.dll','Libs/Chromaprint/chromaprint.dll','Libs/XMPToolkit/hc-xmp.dll','Libs/onnxruntime/onnxruntime.dll','Libs/onnxruntime/DirectML.dll') {
    if (Test-Path -LiteralPath (Join-Path $Root $Name) -PathType Leaf) { [void]$Names.Add($Name) }
}
foreach ($File in Get-ChildItem -LiteralPath $Root -File) {
    if ($File.Name -match '^(Qt6|vcruntime|msvcp|concrt|d3dcompiler_|opengl32sw|pdfium)[A-Za-z0-9_.]*\.dll$' -and $File.Name -notmatch '^Qt6Test') { [void]$Names.Add($File.Name) }
}
foreach ($Folder in @('Libs/platforms','Libs/imageformats','Libs/iconengines','Libs/styles','Libs/generic','Libs/networkinformation','Libs/tls','Libs/sqldrivers','Libs/printsupport','Libs/multimedia','Libs/ffmpeg','Addons/WCX/IsoImage','Addons/WLX/HyperViewer','Third-Party/SevenZip','Third-Party/AlzEgg')) {
    $Directory = Join-Path $Root $Folder
    if (-not (Test-Path -LiteralPath $Directory)) { continue }
    Assert-UpdatePlainPath $Directory
    foreach ($File in Get-ChildItem -LiteralPath $Directory -File) {
        Assert-UpdatePlainPath $File.FullName
        if (Test-UpdatePe $File.FullName) { [void]$Names.Add($Folder + '/' + $File.Name) }
    }
}
# Only revisit the PE files staged and pinned by DeployTagExifTool.cmake.
foreach ($Line in Get-Content -LiteralPath $ExifPins -Encoding UTF8) {
    if ($Line -cnotmatch '^([0-9a-f]{64})  (Libs/ExifTool/[A-Za-z0-9_+./-]+)$') { throw 'Invalid ExifTool pin' }
    $Hash = $Matches[1]; $Name = $Matches[2]
    if ($Name -match '(^|/)\.{1,2}(/|$)') { throw "Invalid ExifTool path: $Name" }
    $Path = Join-Path $Root $Name
    Assert-UpdatePlainPath $Path
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ine $Hash) { throw "Changed ExifTool input: $Name" }
    if (Test-UpdatePe $Path) { [void]$Names.Add($Name) }
}
$Records = @()
foreach ($Name in ($Names | Sort-Object)) {
    $Record = Set-UpdateProductSignature (Join-Path $Root $Name) $Name $CacheRoot
    $Records += $Record
    Write-Output "Signature $($Record.action): $Name"
}
Write-UpdateJson (Join-Path $Root 'signing-report.json') ([ordered]@{schemaVersion=1;files=$Records})
