# Runs the tests of every package, or of the ones named: scripts\test.ps1 src model
# Windows PowerShell 5.1 and PowerShell 7+.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$utf8 = New-Object System.Text.UTF8Encoding $false
$OutputEncoding = $utf8
[Console]::OutputEncoding = $utf8

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$env:BLOOD_DEV_JIT = '0'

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

$names = @()
if ($args.Count -gt 0) {
    $names = @($args)
} else {
    $names = @(Get-ChildItem -LiteralPath (Join-Path $root 'pkg') -Directory | ForEach-Object { $_.Name })
}

$failed = @()
foreach ($name in $names) {
    $dir = Join-Path $root (Join-Path 'pkg' $name)
    $tests = @(Get-ChildItem -LiteralPath $dir -Filter '*_tests.blood' -ErrorAction SilentlyContinue)
    if ($tests.Count -eq 0) { continue }
    Write-Host "== $name"
    & $blood test "pkg/$name"
    if ($LASTEXITCODE -ne 0) { $failed += $name }
}

if ($failed.Count -gt 0) {
    [Console]::Error.WriteLine("failed:$($failed -join ' ')")
    exit 1
}
