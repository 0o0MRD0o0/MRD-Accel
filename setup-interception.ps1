# setup-interception.ps1 - checks the Interception driver + DLL for MRD-Accel.
# Run elevated. Nothing is installed automatically; this reports state and stages the DLL.

param(
    [string]$InterceptionDir = ""   # folder containing the x64 interception.dll you extracted
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$bin  = Join-Path $root 'bin'
$ok   = $true

function Section($t) { Write-Host ""; Write-Host "== $t" -ForegroundColor Cyan }

# --- driver service ---------------------------------------------------------
Section "driver service"
$svc = Get-Service -Name 'interception' -ErrorAction SilentlyContinue
if ($svc) {
    Write-Host "  service:  $($svc.Status)"
    if ($svc.Status -ne 'Running') {
        Write-Host "  starting..."
        try { Start-Service 'interception'; Write-Host "  started" -ForegroundColor Green }
        catch { Write-Host "  could not start: $($_.Exception.Message)" -ForegroundColor Red; $ok = $false }
    } else {
        Write-Host "  running" -ForegroundColor Green
    }
} else {
    Write-Host "  service 'interception' not installed" -ForegroundColor Yellow
    Write-Host "  -> download https://github.com/oblitum/Interception/releases"
    Write-Host "  -> elevated cmd: install-interception.exe /install"
    Write-Host "  -> reboot, then run this script again"
    $ok = $false
}

# --- dll --------------------------------------------------------------------
Section "interception.dll"
$target = Join-Path $bin 'interception.dll'

if ($InterceptionDir -ne "") {
    $src = Join-Path $InterceptionDir 'interception.dll'
    if (Test-Path $src) {
        if (-not (Test-Path $bin)) { New-Item -ItemType Directory -Path $bin | Out-Null }
        Copy-Item $src $target -Force
        Write-Host "  copied $src -> $target" -ForegroundColor Green
    } else {
        Write-Host "  no interception.dll in $InterceptionDir" -ForegroundColor Red
        $ok = $false
    }
}

$found = $null
foreach ($candidate in @($target, (Join-Path $env:SystemRoot 'System32\interception.dll'))) {
    if (Test-Path $candidate) { $found = $candidate; break }
}
if (-not $found) {
    $onPath = ($env:PATH -split ';') | Where-Object { $_ -and (Test-Path (Join-Path $_ 'interception.dll')) } | Select-Object -First 1
    if ($onPath) { $found = Join-Path $onPath 'interception.dll' }
}

if ($found) {
    $ver = (Get-Item $found).VersionInfo.FileVersion
    Write-Host "  found:    $found" -ForegroundColor Green
    if ($ver) { Write-Host "  version:  $ver" }
} else {
    Write-Host "  not found next to the exe, in System32, or on PATH" -ForegroundColor Yellow
    Write-Host "  -> re-run with -InterceptionDir 'C:\path\to\Interception\x64'"
    $ok = $false
}

# --- exe --------------------------------------------------------------------
Section "MRD-Accel"
$exe = Join-Path $bin 'MRD-Accel.exe'
if (Test-Path $exe) {
    Write-Host "  $exe" -ForegroundColor Green
    $cfg = Join-Path $bin 'settings.json'
    if (Test-Path $cfg) {
        $j = Get-Content $cfg -Raw | ConvertFrom-Json
        Write-Host "  backend in config: $($j.backend)"
        if ($j.backend -ne 'interception') {
            Write-Host "  -> set `"backend`": `"interception`" in settings.json to use the driver" -ForegroundColor Yellow
        }
    } else {
        Write-Host "  no settings.json yet (written on first run)"
    }
} else {
    Write-Host "  not built - run build.bat first" -ForegroundColor Red
    $ok = $false
}

Section "result"
if ($ok) {
    Write-Host "  ready. Start MRD-Accel; the header pill should read FILTERING." -ForegroundColor Green
} else {
    Write-Host "  not ready. MRD-Accel will run in PREVIEW: charts and calibration work," -ForegroundColor Yellow
    Write-Host "  mouse movement is not modified." -ForegroundColor Yellow
}
