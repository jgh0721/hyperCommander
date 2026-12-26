param(
    [string]$Destination = 'D:\Utils\HyperCommander',
    [switch]$SkipBuild,
    [string]$SourceDirectory
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent
Import-Module (Join-Path $PSScriptRoot 'update/ProductSigning.psm1') -Force -DisableNameChecking
# Root files the oldest supported updater does not own ship under the carrier folder.
$Floor = Get-UpdateFloor
$Ownership = Get-UpdateOwnership
$Kit = 'D:\Qt\Qt-6.12.1-VC2026-X64-H-MD-2026-11-26\bin\qt-cmake.bat'
if (-not $SkipBuild) {
    Push-Location $Root
    try {
        & $Kit --preset vc2026-local
        if ($LASTEXITCODE -ne 0) { throw "Local configuration failed: $LASTEXITCODE" }
        & $Kit --build --preset vc2026-local-release --parallel 1 -- /p:CL_MPCount=2 /p:BuildInParallel=false
        if ($LASTEXITCODE -ne 0) { throw "Release build failed: $LASTEXITCODE" }
    } finally { Pop-Location }
}
$Source = if ($SourceDirectory) { [IO.Path]::GetFullPath($SourceDirectory) } else { Join-Path $Root '_build/vc2026-local/Release' }
$Destination = [IO.Path]::GetFullPath($Destination).TrimEnd('\', '/')
if ($Destination -eq [IO.Path]::GetPathRoot($Destination).TrimEnd('\') -or
    $Destination.StartsWith($Root + '\', [StringComparison]::OrdinalIgnoreCase) -or $Destination -eq $Root) {
    throw 'Installation must use a dedicated directory outside the source tree.'
}
foreach ($Process in Get-Process) {
    if ($Process.Path -and $Process.Path.StartsWith($Destination + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Close the installed application before updating: $($Process.ProcessName) ($($Process.Id))"
    }
}
# CMake and this updater use the same explicit product inventory. Validate all
# source hashes before the first write so missing/tampered inputs cannot update
# a subset of a working installation.
$InventoryPath = Join-Path $Source 'product-inventory.json'
$InventoryBytes = [IO.File]::ReadAllBytes($InventoryPath)
$Product = [Text.Encoding]::UTF8.GetString($InventoryBytes) | ConvertFrom-Json
if ($Product.schemaVersion -ne 1 -or $Product.configuration -ne 'Release' -or @($Product.files).Count -lt 10) {
    throw 'Invalid Release product inventory.'
}
# The RHWP runtime shares the product ROOT; only its own folders are sealed against unlisted files.
$RhwpPins = [Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
if ($Product.rhwpInventorySha256) {
    $Rhwp = & (Join-Path $PSScriptRoot 'rhwp/Test-ProductRuntime.ps1') -RuntimeRoot $Source -SharedRoot -ExpectedSha256 $Product.rhwpInventorySha256 -DestinationRoot $Destination
    foreach ($Entry in $Rhwp.files) { $RhwpPins.Add($Entry.path, $Entry.sha256) }
}
$EpubPins = [Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
if ($Product.epubInventorySha256) {
    $Epub = & (Join-Path $PSScriptRoot 'epub/Test-ProductRuntime.ps1') -RuntimeRoot $Source -SharedRoot -ExpectedSha256 $Product.epubInventorySha256
    foreach ($Entry in $Epub.files) { $EpubPins.Add($Entry.path, $Entry.sha256) }
}
# Files of the previous installation, used to remove what the new layout no longer ships.
$PreviousInventory = Join-Path $Destination 'product-inventory.json'
$Previous = if (Test-Path -LiteralPath $PreviousInventory) { Get-Content -LiteralPath $PreviousInventory -Raw -Encoding UTF8 | ConvertFrom-Json } else { $null }
$OfficeFiles = @('office-engine.embed.js','index.html','office.js','editorAdapter.js','LICENSE.txt','THIRD_PARTY_LICENSES.txt') |
    ForEach-Object { 'Libs/Office/' + $_ }
$Files = [Collections.Generic.List[string]]::new()
$Hashes = [Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($Entry in $Product.files) {
    $Relative = [string]$Entry.path
    if (-not (Test-UpdateOwnedPath $Relative $Ownership) -or $Relative -match '(^/|^[A-Za-z]:|(^|/)\.\.(/|$))' -or $Relative.Contains('\') -or
        ($Relative -notmatch '^(HyperCommander(?:Admin|Updater)?\.exe|HyperEditor\.exe|Libs/RootFiles/(?:HyperCompare(?:Cli)?|hc-markdown-render|hc-rst-preview|hc-indexd|HyperEpubWeb)\.exe|QtWebEngineProcess\.exe|hc-(?:plugin-host-x64|plugin-inspect|search-index)\.exe|(?:Qt6|vcruntime|msvcp|concrt|d3dcompiler_|opengl32sw|pdfium)[A-Za-z0-9_.]*\.dll|Libs/(?:platforms|imageformats|iconengines|styles|generic|networkinformation|tls|sqldrivers|printsupport|multimedia|ffmpeg)/[A-Za-z0-9_.-]+\.dll|Libs/translations/[A-Za-z0-9_.-]+\.qm|Libs/(?:resources|translations/qtwebengine_locales)/[^:]+|Libs/Fonts/D2Coding\.rcc|Licenses/[^:]+|Addons/WCX/IsoImage/[^:]+|Libs/ExifTool/exiftool\.exe|Libs/ExifTool/exiftool_files/[^:]+|Libs/XMPToolkit/hc-xmp\.dll|Addons/WLX/HyperViewer/[^:]+|Third-Party/(?:SevenZip|AlzEgg)/[^:]+)$' -and $Relative -cne 'Libs/libheif/libheif.dll' -and $Relative -cne 'Libs/Chromaprint/chromaprint.dll' -and $Relative -cnotmatch '^Libs/ImageUpscale/(?:waifu2x-cunet-x2(?:-fp16)?|lama-manga-graph)\.onnx$' -and -not ($Relative.StartsWith($Floor.carrier) -and $Floor.carried -ccontains $Relative.Substring($Floor.carrier.Length)) -and $Relative -cnotin $OfficeFiles -and -not $RhwpPins.ContainsKey($Relative) -and -not $EpubPins.ContainsKey($Relative)) -or
        $Relative -match '(^|/)Qt6Test' -or $Relative -match '^Libs/ExifTool/exiftool_files/lib/(?:auto/)?Math/BigInt/GMP(?:/|\.pm$)' -or $Entry.sha256 -notmatch '^[A-Fa-f0-9]{64}$' -or $Hashes.ContainsKey($Relative)) {
        throw "Invalid product inventory entry: $Relative"
    }
    $InputFile = Join-Path $Source $Relative
    if (-not (Test-Path -LiteralPath $InputFile -PathType Leaf) -or (Get-FileHash -LiteralPath $InputFile -Algorithm SHA256).Hash -ne $Entry.sha256) {
        throw "Missing or changed product input: $Relative"
    }
    $Files.Add($Relative); $Hashes.Add($Relative, $Entry.sha256)
}
$ViewerPackage = 'Addons/WLX/HyperViewer/'
foreach ($Required in @(@('HyperCommander.exe','HyperEditor.exe','Libs/libheif/libheif.dll','Libs/Chromaprint/chromaprint.dll','Libs/ImageUpscale/waifu2x-cunet-x2.onnx','Libs/ImageUpscale/lama-manga-graph.onnx','Libs/XMPToolkit/hc-xmp.dll','Libs/ExifTool/exiftool.exe','Libs/ExifTool/exiftool_files/perl532.dll','Libs/ExifTool/exiftool_files/exiftool.pl','Licenses/HyperTag/NOTICE.txt','Libs/platforms/qwindows.dll','pdfium.dll',($ViewerPackage + 'hyperviewer.json'),($ViewerPackage + 'source-lock.json')) +
        @($Floor.carried | ForEach-Object { $Floor.carrier + $_ }))) {
    if (-not $Hashes.ContainsKey($Required)) { throw "Required product input is absent: $Required" }
}
foreach ($Name in $RhwpPins.Keys) {
    if (-not $Hashes.ContainsKey($Name) -or $Hashes[$Name] -ine $RhwpPins[$Name]) { throw "RHWP product inventory mismatch: $Name" }
}
foreach ($Name in $EpubPins.Keys) {
    $ProductName = if ($Name -eq 'HyperEpubWeb.exe') { $Floor.carrier + $Name } else { $Name }
    if (-not $Hashes.ContainsKey($ProductName) -or $Hashes[$ProductName] -ine $EpubPins[$Name]) { throw "EPUB product inventory mismatch: $Name" }
}
# The viewer manifest sits in its package folder; its binary and dependencies are ROOT-relative.
$ViewerManifest = Get-Content -LiteralPath (Join-Path $Source ($ViewerPackage + 'hyperviewer.json')) -Raw | ConvertFrom-Json
$ViewerHelpers = @()
if ($ViewerManifest.PSObject.Properties.Name -contains 'helpers') { $ViewerHelpers = @($ViewerManifest.helpers.PSObject.Properties) }
if ($ViewerManifest.id -ne 'builtin.hyperviewer' -or $ViewerManifest.binary -ne ($ViewerPackage + 'HyperViewer.dll') -or
    $ViewerHelpers.Count -ne 0) { throw 'Unexpected HyperViewer package identity.' }
$Pinned = @{ $ViewerManifest.binary = $ViewerManifest.sha256 }
foreach ($Property in $ViewerHelpers + @($ViewerManifest.dependencies.PSObject.Properties)) { $Pinned[$Property.Name] = $Property.Value }
foreach ($Name in $Pinned.Keys) {
    if (-not $Hashes.ContainsKey($Name) -or $Hashes[$Name] -ne $Pinned[$Name]) { throw "HyperViewer manifest hash mismatch: $Name" }
}
& (Join-Path $PSScriptRoot 'update/Test-ProductSignatures.ps1') -Root $Source
if (@($OfficeFiles | Where-Object { $Hashes.ContainsKey($_) }).Count -gt 0) {
    foreach ($Name in $OfficeFiles) {
        if (-not $Hashes.ContainsKey($Name)) { throw "Missing Office product input: $Name" }
    }
    $Helper = Start-Process -FilePath (Join-Path $Source 'HyperEditorWeb.exe') -ArgumentList '--verify-office-assets' -Wait -PassThru -WindowStyle Hidden
    if ($Helper.ExitCode -ne 0) { throw 'Office assets differ from the approved helper.' }
}
Assert-InspectorLayout $Source $Product -Local
$Files.Add('HyperInspector.exe')
$Hashes.Add('HyperInspector.exe', $Product.localInspectorSha256)
$Sha = [Security.Cryptography.SHA256]::Create()
try { $InventoryHash = [BitConverter]::ToString($Sha.ComputeHash($InventoryBytes)).Replace('-','') } finally { $Sha.Dispose() }
$Files.Add('product-inventory.json'); $Hashes.Add('product-inventory.json', $InventoryHash)
$Evidence = Join-Path $Root ('_build/install/' + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($Evidence) | Out-Null
$Changed = [Collections.Generic.List[object]]::new()
$Inventory = [Collections.Generic.List[object]]::new()
$Promoted = [Collections.Generic.List[string]]::new()
try {
    foreach ($Relative in $Files) {
        $InputFile = Join-Path $Source $Relative
        $Target = Join-Path $Destination $Relative
        $Hash = $Hashes[$Relative]
        if ((Get-FileHash -LiteralPath $InputFile -Algorithm SHA256).Hash -ne $Hash) { throw "Source changed during installation: $Relative" }
        $Existed = Test-Path -LiteralPath $Target
        if (-not $Existed -or (Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Hash) {
            $Backup = Join-Path $Evidence ('previous/' + $Relative)
            if ($Existed) {
                [IO.Directory]::CreateDirectory((Split-Path $Backup -Parent)) | Out-Null
                Copy-Item -LiteralPath $Target -Destination $Backup
            }
            $Changed.Add(@{target=$Target; backup=$Backup; existed=$Existed})
            [IO.Directory]::CreateDirectory((Split-Path $Target -Parent)) | Out-Null
            Copy-Item -LiteralPath $InputFile -Destination $Target -Force
        }
        if ((Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Hash) { throw "Installed hash mismatch: $Relative" }
        $Inventory.Add(@{path=$Relative; sha256=$Hash})
    }
    # Copy the carried files to ROOT with the product's rule (updatePromotion.cpp): replace a
    # missing or product-signed copy, never a user file. A program and its worker change
    # together; the contract lists the worker last, and it is replaced first.
    $Bundle = @($Floor.carried | Where-Object { $Hashes.ContainsKey($Floor.carrier + $_) }); [array]::Reverse($Bundle)
    $Foreign = @($Bundle | Where-Object {
        $Target = Join-Path $Destination $_
        Assert-UpdatePlainPath $Target
        (Test-Path -LiteralPath $Target) -and (Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Hashes[$Floor.carrier + $_] -and
            -not $(
                $Name = $_
                $PreviousCopy = @(if ($Previous -and $Name.Contains('/')) {
                    $Previous.files | Where-Object { $_.path -ceq ($Floor.carrier + $Name) }
                })
                $PreviousCopy.Count -eq 1 -and (Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -eq $PreviousCopy[0].sha256
            ) -and -not $(try { $null = Assert-UpdateSignature $Target $_; $true } catch { $false })
    })
    if ($Foreign.Count) { Write-Warning "Kept non-product files; Carried executables were not copied to the installation root: $($Foreign -join ', ')" }
    else {
        foreach ($Name in $Bundle) {
            $Target = Join-Path $Destination $Name; $Hash = $Hashes[$Floor.carrier + $Name]
            $Existed = Test-Path -LiteralPath $Target
            if (-not $Existed -or (Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Hash) {
                $Backup = Join-Path $Evidence ('previous/' + $Name)
                if ($Existed) {
                    [IO.Directory]::CreateDirectory((Split-Path $Backup -Parent)) | Out-Null
                    Copy-Item -LiteralPath $Target -Destination $Backup
                }
                $Changed.Add(@{target=$Target; backup=$Backup; existed=$Existed})
                [IO.Directory]::CreateDirectory((Split-Path $Target -Parent)) | Out-Null
                Copy-Item -LiteralPath (Join-Path $Destination ($Floor.carrier + $Name)) -Destination $Target -Force
            }
            if ((Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Hash) { throw "Promoted hash mismatch: $Name" }
            $Promoted.Add($Name)
        }
    }
} catch {
    foreach ($Change in $Changed) {
        if ($Change.existed) { Copy-Item -LiteralPath $Change.backup -Destination $Change.target -Force }
        elseif (Test-Path -LiteralPath $Change.target) { Remove-Item -LiteralPath $Change.target }
    }
    throw
}
# The carried copies are read only until every ROOT copy is current and no update awaits its health
# check; then they go, as the product removes them after an update (updatePromotion.cpp RetireCarriers).
$Retired = [Collections.Generic.List[string]]::new()
if (-not $Foreign.Count -and -not (Test-Path -LiteralPath (Join-Path $Destination '.update/active.json'))) {
    foreach ($Name in $Bundle) {
        $Relative = $Floor.carrier + $Name; $Carrier = Join-Path $Destination $Relative
        if ((Test-Path -LiteralPath $Carrier -PathType Leaf) -and (Get-FileHash -LiteralPath $Carrier -Algorithm SHA256).Hash -eq $Hashes[$Relative]) {
            try { Remove-Item -LiteralPath $Carrier; $Retired.Add($Relative) } catch { Write-Warning "Kept carried copy: $Relative ($($_.Exception.Message))" }
        }
    }
    $CarrierFolder = Join-Path $Destination $Floor.carrier.TrimEnd('/')
    if ((Test-Path -LiteralPath $CarrierFolder) -and -not (Get-ChildItem -LiteralPath $CarrierFolder -Force)) { Remove-Item -LiteralPath $CarrierFolder }
}
# Remove what the previous installation shipped and this one does not (e.g. an older directory layout).
# Only files still matching their recorded hash are removed; user-modified files and user files stay.
$Removed = [Collections.Generic.List[string]]::new()
if ($Previous -and $Previous.files) {
    $Folders = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($Entry in $Previous.files) {
        $Relative = [string]$Entry.path
        if (-not (Test-UpdateOwnedPath $Relative $Ownership)) { continue }
        # Earlier inventories listed HyperCompare at ROOT; that copy now comes from the carrier.
        if ($Hashes.ContainsKey($Relative) -or $Floor.carried -contains $Relative -or $Relative -match '(^/|^[A-Za-z]:|(^|/)\.\.(/|$))' -or $Relative.Contains('\')) { continue }
        $Target = Join-Path $Destination $Relative
        if (-not (Test-Path -LiteralPath $Target -PathType Leaf)) { continue }
        if ((Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Entry.sha256) { Write-Warning "Kept modified file: $Relative"; continue }
        try {
            $Backup = Join-Path $Evidence ('removed/' + $Relative)
            [IO.Directory]::CreateDirectory((Split-Path $Backup -Parent)) | Out-Null
            Copy-Item -LiteralPath $Target -Destination $Backup
            Remove-Item -LiteralPath $Target
            $Removed.Add($Relative)
            for ($Folder = Split-Path $Relative -Parent; $Folder; $Folder = Split-Path $Folder -Parent) { [void]$Folders.Add($Folder) }
        } catch { Write-Warning "Could not remove obsolete file: $Relative ($($_.Exception.Message))" }
    }
    # Deepest first, so emptied parents can follow; non-empty folders hold user files and stay.
    foreach ($Folder in ($Folders | Sort-Object { $_.Split([char[]]'\/').Count } -Descending)) {
        $Path = Join-Path $Destination $Folder
        if ((Test-Path -LiteralPath $Path) -and -not (Get-ChildItem -LiteralPath $Path -Force)) { Remove-Item -LiteralPath $Path }
    }
}
$Report = @{destination=$Destination; configuration='Release'; utc=[DateTime]::UtcNow.ToString('o'); files=$Inventory.ToArray(); promoted=$Promoted.ToArray(); retired=$Retired.ToArray(); removed=$Removed.ToArray()}
[IO.File]::WriteAllText((Join-Path $Evidence 'installed.json'), (($Report | ConvertTo-Json -Depth 5) -replace "`r?`n", "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output "Installed $($Files.Count) product files: $Destination"
if ($Promoted.Count) { Write-Output "Installation root copies match their carried files: $($Promoted -join ', ')" }
if ($Retired.Count) { Write-Output "Removed the carried copies after copying them to the installation root: $($Retired.Count)" }
if ($Removed.Count) { Write-Output "Removed $($Removed.Count) files the previous installation shipped" }
Write-Output "Verified SHA256 inventory and overwritten-file backups: $Evidence"
