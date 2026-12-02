# elevated-reset.ps1 - one-time elevated cleanup.
# 1. Stops any running MRD-Accel (the previous instance was launched elevated and
#    cannot be killed from a normal token, which blocks the linker).
# 2. Stops the rawaccel driver: it sits in the SAME UpperFilters list as the
#    Interception filter, so leaving it running multiplies its jump curve on top
#    of MRD-Accel's output. Restore later with:  sc start rawaccel
$ErrorActionPreference = 'Continue'
$log = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\elevated.log'
"=== $(Get-Date -Format o) ===" | Set-Content -Path $log -Encoding UTF8

Get-Process MRD-Accel -ErrorAction SilentlyContinue | ForEach-Object {
    try { $_.Kill(); "killed pid $($_.Id)" | Add-Content -Path $log }
    catch { "kill pid $($_.Id) failed: $($_.Exception.Message)" | Add-Content -Path $log }
}
Start-Sleep -Seconds 1

"--- rawaccel ---" | Add-Content -Path $log
(sc.exe stop rawaccel 2>&1 | Out-String).Trim() | Add-Content -Path $log
(sc.exe query rawaccel 2>&1 | Out-String).Trim() | Add-Content -Path $log

"--- done ---" | Add-Content -Path $log
