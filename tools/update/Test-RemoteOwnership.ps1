param([Parameter(Mandatory=$true)][string]$CMake)
$ErrorActionPreference = 'Stop'
$Repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$Temp = Join-Path ([IO.Path]::GetTempPath()) ('hc-ownership-' + [guid]::NewGuid().ToString('N'))
try {
    foreach ($File in 'cmake/UpdateOwnershipPolicy.cmake','cmake/ProductLayout.cmake','commonLibs/layout/productLayout.hpp',
        'tools/update/ProductSigning.psm1','tools/update/signing-policy.json') {
        $Copy = Join-Path $Temp $File
        [void][IO.Directory]::CreateDirectory((Split-Path $Copy -Parent))
        Copy-Item -LiteralPath (Join-Path $Repo $File) -Destination $Copy
    }
    $Check = Join-Path $Temp 'check.cmake'
    [IO.File]::WriteAllLines($Check, @('cmake_minimum_required(VERSION 3.25)',
        'include("${CMAKE_CURRENT_LIST_DIR}/cmake/UpdateOwnershipPolicy.cmake")','hc_read_update_ownership()',
        'if(NOT "Addons/WFX/HyperSsh/HyperSsh.dll" IN_LIST HC_CARRIED_ROOT_FILES)','message(FATAL_ERROR "missing")','endif()'))
    $Cases = 'valid','missing','folder','case','duplicate','partial','extra','since','unexpected','tag','scalar','overflow'
    foreach ($Case in $Cases) {
        $Contract = Get-Content (Join-Path $PSScriptRoot 'update-contract.json') -Raw | ConvertFrom-Json
        $Entry = $Contract.ownership[-1]
        switch ($Case) {
            missing { $Contract.ownership = $Contract.ownership[0..($Contract.ownership.Count-2)] }
            folder { $Entry.directories = @('Addons/WFX/') }
            case { $Entry.carriedFiles[0] = $Entry.carriedFiles[0].ToLowerInvariant() }
            duplicate { $Entry.carriedFiles[0] = $Entry.carriedFiles[1] }
            partial { $Entry.carriedFiles = $Entry.carriedFiles[0..1] }
            extra { $Entry.carriedFiles += 'Addons/WFX/HyperSsh/extra.dll' }
            since { $Entry.since = '2026.12.24.1' }
            unexpected { $Entry | Add-Member -NotePropertyName rootFiles -NotePropertyValue @('other.exe') }
            scalar { $Entry.directories = $Entry.directories[0] }
            overflow { $Entry.since = '2026.12.25.65536' }
            tag { ($Contract.ownership | Where-Object since -eq '2026.12.15.1').carriedFiles[1] = $Entry.carriedFiles[1] }
        }
        [IO.File]::WriteAllText((Join-Path $Temp 'tools/update/update-contract.json'), ($Contract | ConvertTo-Json -Depth 20))
        $Module = Import-Module (Join-Path $Temp 'tools/update/ProductSigning.psm1') -PassThru -Force -DisableNameChecking
        try {
            $Accepted = $false
            try { $Accepted = (Get-UpdateFloor).carried -ccontains 'Addons/WFX/HyperSsh/HyperSsh.dll' } catch {}
        } finally { Remove-Module $Module.Name }
        & $CMake -P $Check *> (Join-Path $Temp 'cmake.log')
        if (($LASTEXITCODE -eq 0) -ne ($Case -eq 'valid') -or $Accepted -ne ($Case -eq 'valid')) {
            Get-Content (Join-Path $Temp 'cmake.log')
            throw "Policy mismatch $Case (PowerShell $Accepted, CMake $LASTEXITCODE)"
        }
        Write-Output "PASS $Case"
    }
    # A signed package must not be older than the package folder it owns, except a local installation.
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'update-contract.json') -Destination (Join-Path $Temp 'tools/update/update-contract.json') -Force
    $Since = ((Get-Content (Join-Path $PSScriptRoot 'update-contract.json') -Raw | ConvertFrom-Json).ownership | Where-Object { $_.directories -ccontains 'Addons/WFX/HyperSsh/' }).since
    foreach ($Build in @(@('older release', '2026.12.24.1', 'OFF', $false), @('local installation', '2026.12.24.1', 'ON', $true), @('first release', $Since, 'OFF', $true))) {
        & $CMake -DHC_SIGNING_SCRIPT=signed "-DPRODUCT_VERSION=$($Build[1])" "-DHC_LOCAL_INSTALL=$($Build[2])" -P $Check *> (Join-Path $Temp 'cmake.log')
        if (($LASTEXITCODE -eq 0) -ne $Build[3]) {
            Get-Content (Join-Path $Temp 'cmake.log')
            throw "Policy mismatch $($Build[0]) (CMake $LASTEXITCODE)"
        }
        Write-Output "PASS $($Build[0])"
    }
} finally {
    if (Test-Path -LiteralPath $Temp) { Remove-Item -LiteralPath $Temp -Recurse -Force }
}
exit 0
