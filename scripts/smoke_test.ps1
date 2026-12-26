# Headless smoke test: shot, pdf, inspect, then serve until /health and artboard.list answer.
# Uses a copy of examples\demo-deck. Windows PowerShell 5.1 and PowerShell 7+.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$utf8 = New-Object System.Text.UTF8Encoding $false
$OutputEncoding = $utf8
[Console]::OutputEncoding = $utf8

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$env:BLOOD_DEV_JIT = '0'

$napkin = Join-Path $root 'target\release\napkin.exe'
if (-not (Test-Path -LiteralPath $napkin)) {
    Write-Error "missing $napkin; run scripts\build.ps1 first"
    exit 1
}

$work = Join-Path ([System.IO.Path]::GetTempPath()) ("napkin-smoke-" + [System.Guid]::NewGuid().ToString('n'))
$deck = Join-Path $work 'deck'
$napkinHome = Join-Path $work 'home'
# `$deck` must not exist yet. Copy-Item into an existing directory nests the source
# (`deck\demo-deck\01-cover.html`) on both Windows PowerShell 5.1 and PowerShell 7.
# `$HOME` is read-only in Windows PowerShell 5.1 and PowerShell 7, so this is not `$home`.
New-Item -ItemType Directory -Force -Path $napkinHome | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'examples\demo-deck') -Destination $deck -Recurse
$env:NAPKIN_HOME = $napkinHome

$serve = $null
function Stop-Serve {
    if ($null -eq $serve) { return }
    if (-not $serve.HasExited) {
        Stop-Process -Id $serve.Id -ErrorAction SilentlyContinue
        $null = $serve.WaitForExit(5000)
        if (-not $serve.HasExited) { Stop-Process -Id $serve.Id -Force -ErrorAction SilentlyContinue }
    }
}

try {
    $cover = Join-Path $deck '01-cover.html'
    & $napkin shot $cover -o (Join-Path $work 'cover.png')
    if ($LASTEXITCODE -ne 0) { throw "shot exited $LASTEXITCODE" }
    if (-not (Test-Path -LiteralPath (Join-Path $work 'cover.png'))) { throw 'shot wrote no png' }

    & $napkin pdf $deck -o (Join-Path $work 'deck.pdf')
    if ($LASTEXITCODE -ne 0) { throw "pdf exited $LASTEXITCODE" }
    if (-not (Test-Path -LiteralPath (Join-Path $work 'deck.pdf'))) { throw 'pdf wrote no pdf' }

    & $napkin inspect $cover
    if ($LASTEXITCODE -ne 0) { throw "inspect exited $LASTEXITCODE" }

    $port = 4471
    $log = Join-Path $work 'serve.log'
    $serveArgs = 'serve "{0}" --port {1}' -f $deck, $port
    $serve = Start-Process -FilePath $napkin -ArgumentList $serveArgs -RedirectStandardOutput $log -RedirectStandardError (Join-Path $work 'serve.err') -PassThru -WindowStyle Hidden
    $health = "http://127.0.0.1:$port/health"
    $up = $false
    for ($i = 0; $i -lt 100; $i++) {
        if ($serve.HasExited) { throw "serve exited early with $($serve.ExitCode)" }
        try {
            $reply = Invoke-WebRequest -Uri $health -UseBasicParsing -TimeoutSec 2
            if ($reply.StatusCode -eq 200) { $up = $true; break }
        } catch {
            Start-Sleep -Milliseconds 100
        }
    }
    if (-not $up) { throw 'serve did not answer /health' }

    $list = Invoke-WebRequest -Uri "http://127.0.0.1:$port/api/artboard.list" -Method POST -ContentType 'application/json' -Body '{}' -UseBasicParsing -TimeoutSec 15
    if ($list.StatusCode -ne 200) { throw "artboard.list status $($list.StatusCode)" }
    if ($list.Content -notmatch '01-cover') { throw 'artboard.list did not name the cover' }

    Stop-Serve
    if ($null -eq $serve -or -not $serve.HasExited) { throw 'serve did not stop' }
    Write-Host 'ok: shot, pdf, inspect, serve'
} finally {
    Stop-Serve
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
}
