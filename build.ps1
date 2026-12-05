# Build local-agent single-file executables (no third-party libraries)
param(
    [ValidateSet('all', 'agent', 'import')]
    [string]$Target = 'all'
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

$gxx = (Get-Command g++.exe -ErrorAction SilentlyContinue)
if (-not $gxx) {
    $candidate = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Filter 'g++.exe' -Recurse -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($candidate) { $gxx = $candidate.FullName }
}
if (-not $gxx) {
    throw 'g++ was not found. Install MinGW-w64 (winget install BrechtSanders.WinLibs.POSIX.UCRT) or Visual Studio Build Tools.'
}

function Invoke-BuildTarget {
    param(
        [string]$SourceName,
        [string]$OutputName,
        [string[]]$Libraries
    )
    $source = Join-Path $root $SourceName
    $output = Join-Path $root $OutputName
    $arguments = @(
        '-std=c++20',
        '-O2',
        '-static',
        '-municode',
        '-static-libgcc',
        '-static-libstdc++',
        $source,
        '-o', $output
    ) + $Libraries

    Write-Host "Compiling $source -> $output"
    & $gxx @arguments
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $SourceName ($LASTEXITCODE)" }
    Get-Item $output | Select-Object FullName, Length, LastWriteTime
}

if ($Target -eq 'all' -or $Target -eq 'agent') {
    Invoke-BuildTarget -SourceName 'dsh_agent.cpp' -OutputName 'dsh-agent.exe' -Libraries @(
        '-lws2_32',
        '-lwinhttp',
        '-lcomctl32',
        '-lole32',
        '-luuid',
        '-lshell32',
        '-luser32',
        '-lgdi32',
        '-lcomdlg32',
        '-ladvapi32',
        '-liphlpapi'
    )
}

if ($Target -eq 'all' -or $Target -eq 'import') {
    Invoke-BuildTarget -SourceName 'dsh_desktop_import.cpp' -OutputName 'dsh-desktop-import.exe' -Libraries @()
}
