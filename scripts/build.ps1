# Builds target\release\napkin.exe. Needs Blood (blood-lang.org) and a C compiler.
# Windows PowerShell 5.1 and PowerShell 7+.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$utf8 = New-Object System.Text.UTF8Encoding $false
$OutputEncoding = $utf8
[Console]::OutputEncoding = $utf8

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Find-Blood {
    foreach ($dir in @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Blood\bin'),
        (Join-Path $env:USERPROFILE '.blood\bin')
    )) {
        $candidate = Join-Path $dir 'blood.exe'
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }
    $cmd = Get-Command blood -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

$blood = Find-Blood
if (-not $blood) {
    Write-Error 'Blood is not installed. See https://blood-lang.org'
    exit 1
}

New-Item -ItemType Directory -Force -Path (Join-Path $root 'target\release') | Out-Null
if (-not (Test-Path -LiteralPath (Join-Path $root '.blood\pkgs'))) {
    & $blood pkg fetch
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$out = Join-Path $root 'target\release\napkin.exe'
& $blood build --release pkg/napkin -o $out
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
