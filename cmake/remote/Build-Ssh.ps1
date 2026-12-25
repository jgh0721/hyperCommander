param([switch]$PatchOnly,[string]$Kit='D:/Qt/Qt-6.12.1-VC2026-X64-H-MD-2026-11-26',[ValidateSet('Release','Debug')]$Config='Release')
$ErrorActionPreference='Stop'
Set-Location $PSScriptRoot
$env:PSModulePath='C:\Windows\System32\WindowsPowerShell\v1.0\Modules;C:\Program Files\WindowsPowerShell\Modules'
$Cmake="$Kit/bin/qt-cmake.bat"
$Root=$PSScriptRoot.Replace('\','/')
$env:GIT_CEILING_DIRECTORIES="$PSScriptRoot\src"
$Stamp = '/* HyperCommander 2026-12-25: Windows agent support and MSVC build adjustments. */' + [char]10
$Inputs = 'src/libssh-0.12.2/src/agent.c','src/libssh-0.12.2/include/libssh/agent.h','src/libssh-0.12.2/CMakeLists.txt'
foreach ($Item in $Inputs) {
    $File = Join-Path $Root $Item
    $Marker = if ($File.EndsWith('.txt')) { '#' + $Stamp } else { $Stamp }
    $Text = [IO.File]::ReadAllText($File)
    if ($Text.StartsWith($Marker)) { [IO.File]::WriteAllText($File,$Text.Substring($Marker.Length)) }
}
if((Get-FileHash agent.diff).Hash -ne '71A3FB8029320C64783DE115E8E6500958FB2027129E543CB6E53717765C3F35'){throw 'invalid agent.diff'}
if(!(Select-String -Quiet -Path src/libssh-0.12.2/src/agent.c -Pattern 'agent_connect_named_pipe')){
    git -C src/libssh-0.12.2 apply --verbose ../../agent.diff
    if($LASTEXITCODE -or !(Select-String -Quiet -Path src/libssh-0.12.2/src/agent.c -Pattern 'agent_connect_named_pipe')){throw 'pipe patch'}
}
$List="$Root/src/libssh-0.12.2/CMakeLists.txt"
$Text=[IO.File]::ReadAllText($List)
if($Text.Contains('if(NOT(hasParent))')){
    [IO.File]::WriteAllText($List,$Text.Replace('if(NOT(hasParent))','if(FALSE) # HC: no compile_commands symlink for VS'))
}
if((Get-FileHash src/libssh-0.12.2/src/agent.c).Hash -ne '8CC49BC91970F0F16DA5A5E2CC72C86464345F13A9EEF17CAE2E382A6E2520DB' -or
   (Get-FileHash src/libssh-0.12.2/include/libssh/agent.h).Hash -ne 'E57A5B5342D0427F8A713B667D01F70397B5EAEC1C6493D2C226367355D5A07A' -or
   (Get-FileHash $List).Hash -ne '3A76876B21A9C81DC0826928F7BA7A8179E76F783896C9F7F35FD6BFCDD633A7'){throw 'unexpected patched sources'}
foreach ($Item in $Inputs) {
    $File = Join-Path $Root $Item
    $Marker = if ($File.EndsWith('.txt')) { '#' + $Stamp } else { $Stamp }
    [IO.File]::WriteAllText($File, $Marker + [IO.File]::ReadAllText($File))
}
# libssh 0.12.2 has no public accessor for the initial exchange hash.
$Session = "$Root/src/libssh-0.12.2/src/session.c"
$Accessor = @(
    '/* HyperCommander 2026-12-25: copy the RFC 4253 session identifier for HC-Pair/v1. */',
    '__declspec(dllexport) size_t hc_ssh_session_id(ssh_session s, unsigned char *out, size_t size)',
    '{',
    '    if (!s || !out || !s->current_crypto || !s->current_crypto->session_id ||',
    '        s->current_crypto->session_id_len > size) return 0;',
    '    memcpy(out, s->current_crypto->session_id, s->current_crypto->session_id_len);',
    '    return s->current_crypto->session_id_len;',
    '}', ''
) -join [char]10
$Source = [IO.File]::ReadAllText($Session)
if ($Source.EndsWith($Accessor)) { $Source = $Source.Substring(0, $Source.Length - $Accessor.Length) }
if ([Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($Source))) -ne
    '9E229C8A30CED85465CB673BC28B214D3BF22F9F6E579EDE03584048400C4D73') { throw 'unexpected session.c' }
[IO.File]::WriteAllText($Session, $Source + $Accessor)
if ($PatchOnly) { return }
& $Cmake -S src/libssh-0.12.2 -B build-vs -G 'Visual Studio 18 2026' -A x64 "-DCMAKE_GENERATOR_INSTANCE=C:/Program Files/Microsoft Visual Studio/18/Professional" "-DCMAKE_PROJECT_INCLUDE=$Root/Hybrid.cmake" '-DCMAKE_POLICY_VERSION_MINIMUM=3.16' -DCMAKE_EXPORT_COMPILE_COMMANDS=OFF "-DOPENSSL_ROOT_DIR=$Kit" "-DOPENSSL_INCLUDE_DIR=$Kit/include" "-DOPENSSL_CRYPTO_LIBRARY=$Kit/lib/libcrypto.lib" "-DOPENSSL_SSL_LIBRARY=$Kit/lib/libssl.lib" "-DGLOBAL_CLIENT_CONFIG=C:/ProgramData/ssh/ssh_config" "-DGLOBAL_BIND_CONFIG=C:/ProgramData/ssh/libssh_server_config" -DOPENSSL_USE_STATIC_LIBS=ON -DWITH_SERVER=ON -DWITH_SFTP=ON -DBUILD_SHARED_LIBS=ON -DWITH_EXAMPLES=OFF -DWITH_ZLIB=OFF -DWITH_GSSAPI=OFF -DWITH_PCAP=OFF -DWITH_NACL=OFF -DWITH_SYMBOL_VERSIONING=OFF -DWITH_DEBUG_CALLTRACE=OFF
if($LASTEXITCODE){throw 'configure'}
& $Cmake --build build-vs --config $Config --target ssh --parallel 3
if($LASTEXITCODE){throw 'compile'}
& $Cmake --install build-vs --config $Config --prefix "$Root/out/libssh/$Config"
if($LASTEXITCODE){throw 'install'}
