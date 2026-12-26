Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Script:Repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$Script:Policy = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'signing-policy.json') -Raw -Encoding UTF8 | ConvertFrom-Json
function Write-UpdateJson([string]$Path, $Value) {
    [IO.Directory]::CreateDirectory((Split-Path $Path -Parent)) | Out-Null
    [IO.File]::WriteAllText($Path, (($Value | ConvertTo-Json -Depth 20) -replace "`r?`n", "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
}
function Assert-UpdatePlainPath([string]$Path) {
    $Current = [IO.Path]::GetFullPath($Path)
    while ($Current) {
        if ((Test-Path -LiteralPath $Current) -and ((Get-Item -LiteralPath $Current -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Linked update path: $Current" }
        $Parent = [IO.Directory]::GetParent($Current); $Current = if ($Parent) { $Parent.FullName } else { $null }
    }
}
# Path ownership entries are cumulative. A client accepts the union of the
# entries whose since is not newer than its own version (see update-contract.json).
function Get-UpdateOwnership {
    $Contract = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'update-contract.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    $Entries = @($Contract.ownership)
    if (-not $Entries.Count) { throw 'The update contract has no path ownership entries.' }
    for ($Index = 1; $Index -lt $Entries.Count; ++$Index) {
        if ([version]$Entries[$Index].since -le [version]$Entries[$Index - 1].since) { throw 'Update ownership entries need increasing versions.' }
    }
    $Expected = @('Addons/WDX/HyperTag/','Addons/WFX/HyperSsh/')
    foreach ($Entry in $Entries) {
        if ($Entry.since -cnotmatch '^[0-9]+[.][0-9]+[.][0-9]+[.][0-9]+$') { throw 'Invalid ownership version.' }
        $Directories = @(Get-UpdateOwnershipValues $Entry 'directories')
        $PluginFiles = @(Get-UpdateOwnershipValues $Entry 'carriedFiles')
        if (-not $Entry.PSObject.Properties['carriedFiles'] -and
            ([version]$Entry.since -le [version]$Contract.updaterFloor.version -or -not $Entry.PSObject.Properties['directories'])) { continue }
        if ($Entry.directories -isnot [array] -or $Entry.carriedFiles -isnot [array] -or
            @($Entry.since.Split('.') | Where-Object { [int]$_ -gt 65535 }).Count -or
            @($Entry.PSObject.Properties).Count -ne 3 -or $Directories.Count -ne 1 -or
            $Directories[0] -cnotin $Expected -or $PluginFiles.Count -ne 3) { throw "Invalid plugin ownership $($Entry.since)" }
        $Directory = $Directories[0]
        $Expected = @($Expected | Where-Object { $_ -cne $Directory })
        if ($Directory -ceq 'Addons/WDX/HyperTag/' -and $Entry.since -ceq '2026.12.15.1') {
            $Leaves = 'hc_tag_core.dll','hypertag.json','source-lock.json'
        } elseif ($Directory -ceq 'Addons/WFX/HyperSsh/' -and [version]$Entry.since -gt [version]'2026.12.24.1') {
            $Leaves = 'HyperSsh.dll','HyperSsh.json','source-lock.json'
        } else { throw "Invalid plugin version $($Entry.since)" }
        foreach ($Leaf in $Leaves) {
            if ($PluginFiles -cnotcontains ($Directory + $Leaf)) { throw "Missing carried plugin file: $Leaf" }
        }
    }
    if ($Expected.Count) { throw "Missing plugin ownership: $Expected" }
    return $Entries
}
function Get-UpdateOwnershipValues($Entry, [string]$Key) {
    $Property = $Entry.PSObject.Properties[$Key]
    if ($Property) { return @($Property.Value) } else { return @() }
}
$Script:ExcludedDirectories = @((Get-Content -LiteralPath (Join-Path $PSScriptRoot 'update-contract.json') -Raw -Encoding UTF8 | ConvertFrom-Json).excludedDirectories)
function Test-UpdateOwnedPath([string]$Path, $Entries) {
    foreach ($Directory in $Script:ExcludedDirectories) {
        if ($Path.StartsWith($Directory, [StringComparison]::OrdinalIgnoreCase)) { return $false }
    }
    foreach ($Entry in $Entries) {
        if ($Path.Contains('/')) {
            foreach ($Directory in (Get-UpdateOwnershipValues $Entry 'directories')) {
                if (-not $Path.StartsWith($Directory, [StringComparison]::Ordinal)) { continue }
                if ($Directory -cin @('Addons/WDX/HyperTag/','Addons/WFX/HyperSsh/')) { return (Get-UpdateOwnershipValues $Entry 'carriedFiles') -ccontains $Path }
                return $true
            }
        } else {
            if ((Get-UpdateOwnershipValues $Entry 'rootFiles') -ccontains $Path) { return $true }
            if ($Path.EndsWith('.dll', [StringComparison]::Ordinal)) {
                foreach ($Prefix in (Get-UpdateOwnershipValues $Entry 'rootDllPrefixes')) { if ($Path.StartsWith($Prefix, [StringComparison]::Ordinal)) { return $true } }
            }
        }
    }
    return $false
}
# The oldest client version whose updater accepts every path in the inventory.
function Get-UpdateMinimumFromVersion($Inventory) {
    $Entries = Get-UpdateOwnership; $Minimum = [version]$Entries[0].since
    foreach ($Name in @(@($Inventory.files | ForEach-Object { [string]$_.path }) + 'product-inventory.json')) {
        $Since = $null
        for ($Count = 1; $Count -le $Entries.Count; ++$Count) {
            if (Test-UpdateOwnedPath $Name $Entries[0..($Count - 1)]) { $Since = [version]$Entries[$Count - 1].since; break }
        }
        if ($null -eq $Since) { throw "Unowned product path: $Name. Add it to update-contract.json ownership." }
        if ($Since -gt $Minimum) { $Minimum = $Since }
    }
    return $Minimum.ToString()
}
# The oldest released updater every package must satisfy (update-contract.json updaterFloor).
# Root files owned only after it ship under rootCarrier and are copied to ROOT by newer code.
function Assert-UpdateCarrierVersion([version]$Since, [version]$PackageVersion) {
    if ($Since -le [version]'2026.12.13.1' -or ($PackageVersion -and $Since -gt $PackageVersion)) {
        throw "Invalid HyperTag ownership version $Since for package $PackageVersion."
    }
}
function Get-UpdateFloor([version]$PackageVersion) {
    $Contract = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'update-contract.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    $Floor = $Contract.updaterFloor; $Carrier = [string]$Contract.rootCarrier
    if (-not $Floor -or [string]$Floor.version -notmatch '^[0-9]+[.][0-9]+[.][0-9]+[.][0-9]+$' -or $Carrier -notmatch '^([A-Za-z0-9_.+-]+/)+$' -or
        @($Floor.productCertificateSha256).Count -lt 1 -or @($Floor.requiredFiles).Count -lt 1) { throw 'The update contract has no valid updaterFloor/rootCarrier.' }
    $Entries = Get-UpdateOwnership; $Version = [version]$Floor.version
    $Owned = @($Entries | Where-Object { [version]$_.since -le $Version }); $Carried = @()
    if (-not $Owned.Count) { throw 'The updater floor predates the first ownership entry.' }
    foreach ($Entry in @($Entries | Where-Object { [version]$_.since -gt $Version })) {
        foreach ($Key in @('rootDllPrefixes')) {
            if (@(Get-UpdateOwnershipValues $Entry $Key).Count) { throw "Ownership $($Entry.since) adds $Key after the updater floor $Version." }
        }
        $Carried += @(Get-UpdateOwnershipValues $Entry 'rootFiles')
        $PluginFiles = @(Get-UpdateOwnershipValues $Entry 'carriedFiles')
        $Directories = @(Get-UpdateOwnershipValues $Entry 'directories')
        if ($Directories.Count -or $PluginFiles.Count) {
            if ($PackageVersion -and [version]$Entry.since -gt $PackageVersion) { throw "Plugin version exceeds package version $PackageVersion" }
            $Carried += $PluginFiles
        }
    }
    if (-not (Test-UpdateOwnedPath ($Carrier + 'probe') $Owned)) { throw "The updater floor $Version does not own the root carrier $Carrier." }
    return [pscustomobject]@{version=[string]$Floor.version;ownership=$Owned;productCertificates=@($Floor.productCertificateSha256)
        vendorCertificates=$Floor.vendorCertificates;requiredFiles=@($Floor.requiredFiles);carrier=$Carrier;carried=$Carried}
}
# Fails with every violation when the floor updater would reject the package: an
# unowned path, a signer it does not pin, a missing required file or a misplaced
# carried file. $Signatures maps paths to signer pins already read by the caller.
function Assert-UpdateFloorCompatible([string]$Root, $Inventory, [hashtable]$Signatures = @{}) {
    $Floor = Get-UpdateFloor; $Problems = [Collections.Generic.List[string]]::new()
    $Minimum = Get-UpdateMinimumFromVersion $Inventory
    if ([version]$Minimum -gt [version]$Floor.version) { $Problems.Add("minimumFromVersion $Minimum is newer than the updater floor $($Floor.version)") }
    $Names = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($Entry in $Inventory.files) {
        if (-not $Names.Add([string]$Entry.path)) { $Problems.Add("Repeated inventory path: $($Entry.path)") }
    }
    foreach ($Entry in $Inventory.files) {
        $Name = [string]$Entry.path
        if (-not (Test-UpdateOwnedPath $Name $Floor.ownership)) {
            if ($Floor.carried -ccontains $Name) { $Problems.Add("${Name}: ship it as $($Floor.carrier)$Name") }
            else { $Problems.Add("${Name}: not owned by the updater floor $($Floor.version)") }
        }
        if ($Name.StartsWith($Floor.carrier, [StringComparison]::OrdinalIgnoreCase)) {
            $Carried = $Name.Substring($Floor.carrier.Length)
            if ($Floor.carried -cnotcontains $Carried) { $Problems.Add("${Name}: the carrier holds only declared files") }
            elseif ($Names.Contains($Carried)) { $Problems.Add("${Name}: also listed at ROOT") }
        }
        $Path = Join-Path $Root $Name
        if (-not (Test-Path -LiteralPath $Path -PathType Leaf) -or -not (Test-UpdatePe $Path)) { continue }
        $Pin = if ($Signatures.ContainsKey($Name)) { $Signatures[$Name] } else { (Get-UpdateSignature $Path).certificateSha256 }
        $Accepted = @($Floor.productCertificates)
        $Vendor = if ($Floor.vendorCertificates) { $Floor.vendorCertificates.PSObject.Properties[$Name] } else { $null }
        if ($Vendor) { $Accepted += @($Vendor.Value) }
        if ($Pin -notin $Accepted) { $Problems.Add("${Name}: signer certificate $Pin is not pinned by the updater floor") }
    }
    foreach ($Name in $Floor.carried) {
        if ($Name.Contains('/') -and -not $Names.Contains($Floor.carrier + $Name)) { $Problems.Add("Missing plugin carrier: $Name") }
    }
    foreach ($Required in $Floor.requiredFiles) { if (-not $Names.Contains($Required)) { $Problems.Add("${Required}: required by the updater floor") } }
    if ($Problems.Count) { throw ("Package is not accepted by the updater floor $($Floor.version):`n  " + ($Problems -join "`n  ")) }
}
function Test-UpdatePe([string]$Path) {
    $File = [IO.File]::OpenRead($Path)
    try {
        if ($File.Length -lt 64) { return $false }
        $Reader = [IO.BinaryReader]::new($File)
        if ($Reader.ReadUInt16() -ne 0x5a4d) { return $false }
        $File.Position = 60; $Offset = $Reader.ReadUInt32()
        if ($Offset -gt $File.Length - 6) { throw "Malformed PE: $Path" }
        $File.Position = $Offset
        if ($Reader.ReadUInt32() -ne 0x4550) { throw "Malformed PE: $Path" }
        return $true
    } finally { $File.Dispose() }
}
# Get-AuthenticodeSignature prefers a catalog of this Windows installation over the signature inside the file.
# The updater reads only the signature inside the file, so a file found in a catalog is read again that way.
function Get-UpdateEmbeddedSignature([string]$Path) {
    if (-not ('HyperCommander.EmbeddedSignature' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Security.Cryptography.X509Certificates;
namespace HyperCommander {
    public sealed class EmbeddedSignature {
        public int Status; public byte[] Certificate; public bool Timestamp;
        [StructLayout(LayoutKind.Sequential)] struct FileInfo { public uint Size; [MarshalAs(UnmanagedType.LPWStr)] public string Path; public IntPtr File; public IntPtr Subject; }
        [StructLayout(LayoutKind.Sequential)] struct TrustData { public uint Size; public IntPtr Policy, Sip; public uint Ui, Revocation, Choice; public IntPtr File; public uint Action; public IntPtr State, Url; public uint Flags, Context; public IntPtr Settings; }
        [StructLayout(LayoutKind.Sequential)] struct Signer { public uint Size, TimeLow, TimeHigh, CertificateCount; public IntPtr Certificates; public uint Type; public IntPtr Info; public uint Error, CounterCount; public IntPtr Counters, Chain; }
        [StructLayout(LayoutKind.Sequential)] struct ProviderCertificate { public uint Size; public IntPtr Context; }
        [DllImport("wintrust.dll", ExactSpelling = true)] static extern int WinVerifyTrust(IntPtr Window, ref Guid Action, ref TrustData Data);
        [DllImport("wintrust.dll", ExactSpelling = true)] static extern IntPtr WTHelperProvDataFromStateData(IntPtr State);
        [DllImport("wintrust.dll", ExactSpelling = true)] static extern IntPtr WTHelperGetProvSignerFromChain(IntPtr Provider, uint Index, [MarshalAs(UnmanagedType.Bool)] bool Counter, uint CounterIndex);
        public static EmbeddedSignature Read(string Path) {
            var Result = new EmbeddedSignature(); var Action = new Guid("00AAC56B-CD44-11d0-8CC2-00C04FC295EE");
            var Info = new FileInfo { Size = (uint)Marshal.SizeOf(typeof(FileInfo)), Path = Path };
            var File = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(FileInfo)));
            try {
                Marshal.StructureToPtr(Info, File, false);
                var Data = new TrustData { Size = (uint)Marshal.SizeOf(typeof(TrustData)), Ui = 2, Choice = 1, File = File, Action = 1 };
                Result.Status = WinVerifyTrust(IntPtr.Zero, ref Action, ref Data);
                try {
                    var Provider = Data.State == IntPtr.Zero ? IntPtr.Zero : WTHelperProvDataFromStateData(Data.State);
                    var Found = Provider == IntPtr.Zero ? IntPtr.Zero : WTHelperGetProvSignerFromChain(Provider, 0, false, 0);
                    if (Found != IntPtr.Zero) {
                        var First = (Signer)Marshal.PtrToStructure(Found, typeof(Signer));
                        if (First.CertificateCount > 0) {
                            var Leaf = (ProviderCertificate)Marshal.PtrToStructure(First.Certificates, typeof(ProviderCertificate));
                            Result.Certificate = new X509Certificate2(Leaf.Context).RawData;
                        }
                        Result.Timestamp = First.CounterCount > 0;
                    }
                } finally { Data.Action = 2; WinVerifyTrust(IntPtr.Zero, ref Action, ref Data); }
            } finally { Marshal.DestroyStructure(File, typeof(FileInfo)); Marshal.FreeHGlobal(File); }
            return Result;
        }
    }
}
'@
    }
    return [HyperCommander.EmbeddedSignature]::Read([IO.Path]::GetFullPath($Path))
}
function Get-UpdateSignature([string]$Path) {
    $Signature = Get-AuthenticodeSignature -LiteralPath $Path
    $Status = $Signature.Status.ToString(); $Type = $Signature.SignatureType.ToString(); $Stamped = $null -ne $Signature.TimeStamperCertificate
    $Raw = if ($Signature.SignerCertificate) { $Signature.SignerCertificate.RawData } else { $null }
    if ($Type -eq 'Catalog') {
        $Embedded = Get-UpdateEmbeddedSignature $Path
        if ($Embedded.Certificate) {
            $Status = if ($Embedded.Status -eq 0) { 'Valid' } else { 'NotTrusted' }
            $Type = 'Authenticode'; $Raw = $Embedded.Certificate; $Stamped = $Embedded.Timestamp
        }
    }
    $Pin = ''
    if ($Raw) {
        $Sha = [Security.Cryptography.SHA256]::Create()
        try { $Pin = [BitConverter]::ToString($Sha.ComputeHash($Raw)).Replace('-','').ToLowerInvariant() } finally { $Sha.Dispose() }
    }
    return [pscustomobject]@{status=$Status;certificateSha256=$Pin;timestampPresent=$Stamped;signatureType=$Type}
}
function Assert-UpdateSignature([string]$Path, [string]$RelativePath = '') {
    $Signature = Get-UpdateSignature $Path
    $Accepted = @($Script:Policy.productCertificateSha256)
    $Property = if ($RelativePath) { $Script:Policy.vendorCertificates.PSObject.Properties[$RelativePath] } else { $null }
    if ($Property) { $Accepted += @($Property.Value) }
    if ($Signature.status -ne 'Valid' -or $Signature.signatureType -ne 'Authenticode' -or
        $Signature.certificateSha256 -notin $Accepted -or ($Script:Policy.requireTimestamp -and -not $Signature.timestampPresent)) { throw "Rejected signature: $RelativePath ($($Signature.status), $($Signature.signatureType))" }
    return $Signature
}
function Invoke-UpdateSigner([string]$Path, [int]$TimeoutSeconds = 180) {
    $Wrapper = Join-Path $Script:Repo 'tools/CertWithEV.cmd'
    if (-not (Test-Path -LiteralPath $Wrapper -PathType Leaf) -or -not (Test-Path -LiteralPath (Join-Path $Script:Repo 'tools/SignotaurTool.exe'))) { throw 'Local code signing tools are missing.' }
    $Text = [IO.File]::ReadAllText($Wrapper)
    $Secrets = @([regex]::Matches($Text, '(?im)^\s*SET\s+(?:API|SERVER)\s*=\s*(.+)$') | ForEach-Object { $_.Groups[1].Value.Trim() })
    $Start = [Diagnostics.ProcessStartInfo]::new()
    $Start.FileName = $env:ComSpec; $Start.Arguments = '/d /s /c ""' + $Wrapper + '" "' + $Path + '""'
    $Start.UseShellExecute = $false; $Start.CreateNoWindow = $true
    $Start.RedirectStandardOutput = $true; $Start.RedirectStandardError = $true
    $Process = [Diagnostics.Process]::new(); $Process.StartInfo = $Start
    try {
        [void]$Process.Start()
        $Out = $Process.StandardOutput.ReadToEndAsync(); $Err = $Process.StandardError.ReadToEndAsync()
        if (-not $Process.WaitForExit($TimeoutSeconds * 1000)) {
            & taskkill.exe /PID $Process.Id /T /F *> $null
            $Process.WaitForExit(); throw 'Code signing timed out.'
        }
        $Output = $Out.GetAwaiter().GetResult() + "`n" + $Err.GetAwaiter().GetResult()
        foreach ($Value in $Secrets) { if ($Value) { $Output = $Output.Replace($Value,'[REDACTED]'); try { $Output = $Output.Replace(([Uri]$Value).Host,'[REDACTED]') } catch {} } }
        $Output = $Output -replace '(?i)(--api-key\s+)\S+', '$1[REDACTED]'
        # The .cmd can mask a nonzero signer exit. Actual trust is checked separately.
        if ($Process.ExitCode -ne 0) { throw "Code signing failed ($($Process.ExitCode))." }
        return $Output
    } finally { $Process.Dispose() }
}
function Set-UpdateProductSignature([string]$Path, [string]$RelativePath, [string]$CacheRoot) {
    $Path = [IO.Path]::GetFullPath($Path); $CacheRoot = [IO.Path]::GetFullPath($CacheRoot)
    $BuildRoot = Join-Path $Script:Repo '_build'
    foreach ($Target in @($Path,$CacheRoot)) {
        if (-not $Target.StartsWith($BuildRoot + '\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Signing must use a private repository build directory.' }
        Assert-UpdatePlainPath $Target
    }
    if (-not (Test-UpdatePe $Path) -and [IO.Path]::GetExtension($Path) -ine '.cat') { throw "Not a signing input: $RelativePath" }
    $Before = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    $Current = Get-UpdateSignature $Path
    # Released updaters pin only the product certificate. A vendor library listed in the policy is
    # signed again, but only while it still carries exactly the certificate pinned there.
    $Resigned = if ($RelativePath) { $Script:Policy.resignedVendorCertificates.PSObject.Properties[$RelativePath] } else { $null }
    $Resign = $Resigned -and $Current.status -eq 'Valid' -and $Current.signatureType -eq 'Authenticode' -and $Current.certificateSha256 -in @($Resigned.Value)
    if ($Current.status -eq 'Valid' -and -not $Resign) {
        $Result = Assert-UpdateSignature $Path $RelativePath
        return [pscustomobject]@{path=$RelativePath;sha256=$Before;originalSha256=$Before;signature=$Result;action='preserved'}
    }
    if ($Current.status -ne 'NotSigned' -and -not $Resign) { throw "Refusing to overwrite invalid signature: $RelativePath ($($Current.status))" }
    [IO.Directory]::CreateDirectory($CacheRoot) | Out-Null
    $Key = $Script:Policy.productCertificateSha256[0] + '-' + $Before
    $Mutex = [Threading.Mutex]::new($false,('Local\hc-sign-' + $Key)); $Locked = $false
    try {
        try { $Locked = $Mutex.WaitOne(240000) } catch [Threading.AbandonedMutexException] { $Locked = $true }
        if (-not $Locked) { throw 'Code signing cache lock timed out.' }
        $Cached = Join-Path $CacheRoot ($Key + [IO.Path]::GetExtension($Path))
        if (Test-Path -LiteralPath $Cached) {
            Assert-UpdatePlainPath $Cached; $null = Assert-UpdateSignature $Cached
            Copy-Item -LiteralPath $Cached -Destination $Path -Force; $Action = 'cached'
        } else {
            $Log = Invoke-UpdateSigner $Path; $null = Assert-UpdateSignature $Path
            Copy-Item -LiteralPath $Path -Destination $Cached
            [IO.File]::WriteAllText(($Cached + '.log'),$Log,[Text.UTF8Encoding]::new($false)); $Action = 'signed'
        }
        $Result = Assert-UpdateSignature $Path
        return [pscustomobject]@{path=$RelativePath;sha256=(Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant();originalSha256=$Before;signature=$Result;action=$Action}
    } finally { if ($Locked) { $Mutex.ReleaseMutex() }; $Mutex.Dispose() }
}

# Check the actual payload as well as the inventory. The carried Compare executable
# is the copy included in the portable package and promoted by the installer.
function Assert-InspectorLayout([string]$Root, $Inventory, [switch]$Local) {
    $Tool = Join-Path $Root 'HyperInspector.exe'
    $Marked = $null -ne $Inventory.PSObject.Properties['localInspectorSha256']
    if ($Local) {
        if (-not $Marked -or $Inventory.localInspectorSha256 -notmatch '^[0-9a-fA-F]{64}$') {
            throw 'Expected vc2026-local-release. Run Install-HyperCommander.ps1 without -SkipBuild.'
        }
        Assert-UpdatePlainPath $Tool
        if ((Get-FileHash -LiteralPath $Tool -Algorithm SHA256).Hash -ine $Inventory.localInspectorSha256) {
            throw 'HyperInspector hash mismatch.'
        }
        $null = Assert-UpdateSignature $Tool 'HyperInspector.exe'
    } elseif ($Marked -or (Test-Path -LiteralPath $Tool)) {
        throw 'Local HyperInspector builds cannot be published. Use vc2026-release.'
    }
    $Compare = (Get-UpdateFloor).carrier + 'HyperCompare.exe'
    foreach ($Name in 'HyperCommander.exe','HyperEditor.exe',$Compare,'Addons/WLX/HyperViewer/HyperViewer.dll') {
        $Path = Join-Path $Root $Name
        Assert-UpdatePlainPath $Path
        # These two strings are used by the probe to locate and connect to the local tool.
        $Image = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($Path))
        if ($Image.Contains('HyperInspector-v') -ne $Local.IsPresent -or $Image.Contains('HyperInspector.exe') -ne $Local.IsPresent) {
            throw "Unexpected HyperInspector probe configuration in $Name."
        }
        $Image = $null
    }
}
Export-ModuleMember -Function Assert-InspectorLayout,Write-UpdateJson,Assert-UpdatePlainPath,Get-UpdateOwnership,Test-UpdateOwnedPath,Get-UpdateMinimumFromVersion,Get-UpdateFloor,Assert-UpdateFloorCompatible,Test-UpdatePe,Get-UpdateSignature,Assert-UpdateSignature,Set-UpdateProductSignature
