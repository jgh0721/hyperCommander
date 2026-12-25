# Only in an isolated disposable Windows VM. Run in the logged-in split-token
# administrator's interactive scheduled task (RunLevel Highest), not directly
# over PowerShell Direct. Use conhost.exe --headless powershell.exe -NoProfile
# -ExecutionPolicy Bypass -File <absolute script path> -Stage all -IsolatedVm.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('prepare','install','approve','execute','reject','standard','copy','long','progress','cancel','move','permission','recursive','update','rollback','revoke','remove','cleanup','all')]
    [string]$Stage,
    [Parameter(Mandatory)][switch]$IsolatedVm
)
$ErrorActionPreference = 'Stop'
$Report = Join-Path $PSScriptRoot 'summary.json'
$Outcomes = [Collections.Generic.List[object]]::new()
$Deadline = [DateTime]::UtcNow.AddMinutes(8)
$Name = 'HyperCommanderAdminVmFixture'
$System = Get-CimInstance Win32_ComputerSystem
$Identity = [Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $IsolatedVm -or $System.Model -notmatch 'Virtual Machine|VMware|VirtualBox|KVM|QEMU' -or
    -not ([Security.Principal.WindowsPrincipal]$Identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Use an elevated shell in the test VM only.'
}
$Root = Join-Path $env:LOCALAPPDATA 'hc-admin-vm-d2'
$Marker = Join-Path $Root 'isolated-vm.fixture'
$Exe = Join-Path $Root 'hc_admin_vm.exe'
$Result = Join-Path $Root 'result.json'
$Program = Join-Path $env:ProgramFiles $Name
$Data = Join-Path $env:ProgramData $Name
$EventPath = "HKLM:\SYSTEM\CurrentControlSet\Services\EventLog\Application\$Name"
$TaskName = 'hc-admin-d2-' + [guid]::NewGuid().ToString('N')
function Assert-Fixture {
    if (-not (Test-Path -LiteralPath $Marker -PathType Leaf) -or
        (Get-Content -LiteralPath $Marker -Raw) -ne $Name -or
        ((Get-Item -LiteralPath $Root).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'The fixture directory has no valid ownership marker.'
    }
}
function Test-StandardUser {
    # Only inside this disposable VM. This principal never joins Administrators.
    $Alias = 'HcVm' + [guid]::NewGuid().ToString('N').Substring(0,10)
    $Secret = ConvertTo-SecureString ('Aa1!' + [guid]::NewGuid().ToString('N')) -AsPlainText -Force
    $Folder = Join-Path $env:ProgramData $Alias
    if (Test-Path -LiteralPath $Folder) { throw 'Unexpected standard client folder' }
    $Account = New-LocalUser -Name $Alias -Password $Secret -AccountExpires (Get-Date).AddHours(1)
    $Files = @('hc_admin_vm.exe','Qt6Core.dll','Qt6Network.dll','isolated-vm.fixture')
    try {
        $Users = Get-LocalGroup -SID 'S-1-5-32-545'
        if (-not (Get-LocalGroupMember -Group $Users | Where-Object SID -eq $Account.SID)) {
            Add-LocalGroupMember -Group $Users -Member $Account
        }
        New-Item -ItemType Directory -Path $Folder | Out-Null
        foreach ($Leaf in $Files) {
            Copy-Item -LiteralPath (Join-Path $Root $Leaf) -Destination $Folder
        }
        $Access = Get-Acl -LiteralPath $Folder
        $Access.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($Account.SID,'ReadAndExecute','ContainerInherit, ObjectInherit','None','Allow'))
        Set-Acl -LiteralPath $Folder -AclObject $Access
        $Login = [pscredential]::new("$env:COMPUTERNAME\$Alias", $Secret)
        $Client = Start-Process -FilePath (Join-Path $Folder 'hc_admin_vm.exe') -ArgumentList 'standard' -Credential $Login -WorkingDirectory $Folder -WindowStyle Hidden -PassThru
        $null = $Client.Handle
        if (-not $Client.WaitForExit(15000)) { $Client.Kill(); throw 'Standard user timeout' }
        if ($Client.ExitCode -ne 0) { throw 'Standard user rejection not verified' }
    } finally {
        try {
            $Sid = $Account.SID.Value
            $Deadline = [DateTime]::UtcNow.AddSeconds(10)
            do {
                $ProfileEntry = Get-CimInstance Win32_UserProfile -Filter "SID='$Sid'"
                if (-not $ProfileEntry -or -not $ProfileEntry.Loaded) { break }
                Start-Sleep -Milliseconds 200
            } while ([DateTime]::UtcNow -lt $Deadline)
            if ($ProfileEntry) {
                if ($ProfileEntry.Loaded -or $ProfileEntry.Special -or $ProfileEntry.SID -ne $Sid) { throw 'Unexpected or loaded test profile' }
                Remove-CimInstance -InputObject $ProfileEntry
            }
        } finally {
            Remove-LocalUser -SID $Account.SID
        }
        $Secret.Dispose()
        if (Test-Path -LiteralPath $Folder) {
            if ((Get-Item -LiteralPath $Folder).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected reparse point' }
            foreach ($Leaf in $Files) {
                $File = Join-Path $Folder $Leaf
                if (Test-Path -LiteralPath $File -PathType Leaf) { Remove-Item -LiteralPath $File -Force }
            }
            [IO.Directory]::Delete($Folder, $false)
        }
    }
}

function Invoke-Fixture([string]$Action) {
    Assert-Fixture
    if (Test-Path -LiteralPath $Result) { Remove-Item -LiteralPath $Result -Force }
    if ($Action -eq 'standard') { Test-StandardUser; return }
    if ($Action -in 'install','remove') {
        $Child = Start-Process -FilePath $Exe -ArgumentList $Action,'--result' -WorkingDirectory $Root -WindowStyle Hidden -PassThru
        $null = $Child.Handle
        if (-not $Child.WaitForExit(35000)) { $Child.Kill(); throw 'Maintenance timeout' }
        if ($Child.ExitCode -ne 0) { throw "Maintenance failed in $Action" }
    } else {
        $Run = New-ScheduledTaskAction -Execute $Exe -Argument "$Action --result" -WorkingDirectory $Root
        $User = New-ScheduledTaskPrincipal -UserId $Identity.Name -LogonType Interactive -RunLevel Limited
        $Options = New-ScheduledTaskSettingsSet -ExecutionTimeLimit (New-TimeSpan -Seconds 80) -AllowStartIfOnBatteries
        Register-ScheduledTask -TaskName $TaskName -Action $Run -Principal $User -Settings $Options | Out-Null
        try {
            Start-ScheduledTask -TaskName $TaskName
            $End = [DateTime]::UtcNow.AddSeconds(65)
            while (-not (Test-Path -LiteralPath $Result)) {
                if ([DateTime]::UtcNow -gt $End) { Stop-ScheduledTask -TaskName $TaskName; throw 'Interactive client timeout' }
                Start-Sleep -Milliseconds 100
            }
        } finally {
            Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false
        }
    }
    $Reply = Get-Content -LiteralPath $Result -Raw | ConvertFrom-Json
    if (-not $Reply.ok -or $Reply.stage -ne $Action) { throw "Fixture failed in $Action" }
}
function Invoke-Stage([string]$Action) {
    $Timer = [Diagnostics.Stopwatch]::StartNew()
    $Ok = $false
    $Events = @()
    $Problem = ''
    try {
        if ($Action -ne 'cleanup' -and [DateTime]::UtcNow -gt $Deadline) { throw 'VM test deadline' }
        if ($Action -eq 'prepare') {
            if ((Get-Service -Name $Name -ErrorAction SilentlyContinue) -or (Test-Path -LiteralPath $Root) -or
                (Test-Path -LiteralPath $Data) -or (Test-Path -LiteralPath $Program) -or (Test-Path -LiteralPath $EventPath)) {
                throw 'A previous fixture exists. Inspect it first.'
            }
            New-Item -ItemType Directory -Path $Root | Out-Null
            [IO.File]::WriteAllText($Marker, $Name)
            foreach ($Leaf in 'hc_admin_vm.exe','Qt6Core.dll','Qt6Network.dll') {
                Copy-Item -LiteralPath (Join-Path $PSScriptRoot $Leaf) -Destination $Root
            }
        }
        $Start = (Get-Date).AddSeconds(-1)
        if ($Action -eq 'cleanup') {
            if (-not (Test-Path -LiteralPath $Root)) { $Ok = $true; return }
            Assert-Fixture
            if (Get-Service -Name $Name -ErrorAction SilentlyContinue) { Invoke-Fixture 'remove' }
            if (Test-Path -LiteralPath (Join-Path $Root 'key.id')) { Invoke-Fixture 'cleanup' }
            if ((Test-Path -LiteralPath $Program) -or (Test-Path -LiteralPath $Data) -or (Test-Path -LiteralPath $EventPath)) {
                throw 'Protected service artifacts remain'
            }
            Start-Sleep -Milliseconds 250
            foreach ($Leaf in 'hc_admin_vm.exe','Qt6Core.dll','Qt6Network.dll','enroll','result.json','approval.dpapi',
                'product-inventory.json','fail-start.fixture','scope\input','scope\cancelled','scope\approved\moved','scope\approved\copy','scope\approved\long-copy') {
                $Path = Join-Path $Root $Leaf
                if (Test-Path -LiteralPath $Path -PathType Leaf) { Remove-Item -LiteralPath $Path -Force }
            }
            foreach ($Leaf in 'scope\approved','scope') {
                $Path = Join-Path $Root $Leaf
                if (Test-Path -LiteralPath $Path) { [IO.Directory]::Delete($Path, $false) }
            }
            Remove-Item -LiteralPath $Marker
            [IO.Directory]::Delete($Root, $false)
        } else {
            Invoke-Fixture $Action
        }
        if ($Action -in 'install','update','rollback') {
            $Expected = if ($Action -eq 'install') { '1.0.0.1' } else { '1.0.0.2' }
            do {
                Start-Sleep -Milliseconds 300
                $Service = Get-CimInstance Win32_Service -Filter "Name='$Name'"
                $Current = Get-Content -LiteralPath (Join-Path $Data 'version') -Raw -ErrorAction SilentlyContinue
                $Healthy = $Service.State -eq 'Running' -and $Current -eq $Expected -and
                    $Service.PathName -eq ('"' + $Program + '\' + $Expected + '\hc_admin_vm.exe" --admin-service')
                if ($Action -eq 'rollback') {
                    $Failure = Get-WinEvent -FilterHashtable @{LogName='Application';Id=1009;StartTime=$Start} -ErrorAction SilentlyContinue |
                        Where-Object ProviderName -eq $Name
                    $Healthy = $Healthy -and $null -ne $Failure -and -not (Test-Path -LiteralPath (Join-Path $Program '1.0.0.3'))
                }
            } until ($Healthy -or $Timer.Elapsed.TotalSeconds -gt 48)
            if (-not $Healthy) { throw 'SCM state, version or rollback mismatch' }
        }
        if ($Action -eq 'reject') {
            $Events = @(Get-WinEvent -FilterHashtable @{LogName='Application';Id=1003,1006;StartTime=$Start} |
                Where-Object ProviderName -eq $Name)
            if (@($Events | Where-Object Id -eq 1003).Count -ne 1 -or
                @($Events | Where-Object Id -eq 1006).Count -ne 1) {
                throw 'Expected exactly one registration denial and one approval denial'
            }
        }
        if ($Action -eq 'remove' -and ((Get-Service -Name $Name -ErrorAction SilentlyContinue) -or
            (Test-Path -LiteralPath $Program) -or (Test-Path -LiteralPath $Data) -or (Test-Path -LiteralPath $EventPath))) {
            throw 'Service cleanup incomplete'
        }
        if ($Action -eq 'long' -and $Timer.Elapsed.TotalSeconds -le 30) { throw 'Long operation too short' }
        if ($Action -eq 'standard') {
            $Events = @(Get-WinEvent -FilterHashtable @{LogName='Application';Id=1001,1004;StartTime=$Start} -ErrorAction SilentlyContinue |
                Where-Object ProviderName -eq $Name)
            if (!$Events.Count) { throw 'Missing standard user denial event' }
        }
        $Ok = $true
    } catch {
        $Problem = $_.Exception.Message
        throw
    } finally {
        $Row = [ordered]@{stage=$Action;ok=$Ok;elapsedMs=$Timer.ElapsedMilliseconds;events=@($Events | ForEach-Object { $_.Id });error=$Problem}
        $Outcomes.Add($Row)
        [IO.File]::WriteAllText($Report, (ConvertTo-Json -InputObject $Outcomes.ToArray() -Depth 5))
        $Row | ConvertTo-Json -Compress
    }
}
if ($Stage -eq 'all') {
    if (Test-Path -LiteralPath $Root) { throw 'A previous fixture exists. Inspect it first.' }
    try {
        Invoke-Stage 'prepare'
        foreach ($Action in 'install','approve','execute','reject','standard','copy','long','progress','cancel','move','permission','recursive','update','rollback','revoke','remove') { Invoke-Stage $Action }
    } finally { if (Test-Path -LiteralPath $Marker -PathType Leaf) { Invoke-Stage 'cleanup' } }
} else { Invoke-Stage $Stage }
