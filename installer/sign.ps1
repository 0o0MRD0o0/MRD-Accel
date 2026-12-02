# sign.ps1 - Authenticode-sign the installer and the app with your code-signing cert.
#
#   powershell -File installer\sign.ps1 -Pfx C:\certs\mrd.pfx -File dist\MRD-Accel-Setup-1.0.0.exe
#   powershell -File installer\sign.ps1 -Pfx ... -File installer\staging\MRD-Accel.exe   # before packing
#
# An unsigned installer is the whole reason VirusTotal lights up. A standard OV
# certificate removes most heuristic hits and builds SmartScreen reputation over
# time; an EV certificate clears SmartScreen immediately.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Pfx,
    [string]$Password,
    [Parameter(Mandatory = $true)][string[]]$File,
    [string]$Timestamp = "http://timestamp.digicert.com",
    [string]$Description = "MRD-Accel"
)

$ErrorActionPreference = "Stop"

if (-not $Password) {
    $sec = Read-Host -AsSecureString "PFX password"
    $bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($sec)
    try { $Password = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr) }
    finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr) }
}

$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -match '\\x64\\' } |
    Sort-Object FullName -Descending |
    Select-Object -First 1 -ExpandProperty FullName

if (-not $signtool) { throw "signtool.exe not found. Install the Windows SDK." }

foreach ($f in $File) {
    if (-not (Test-Path $f)) { throw "missing: $f" }
    Write-Host "[*] signing $f"
    & $signtool sign /fd SHA256 /f $Pfx /p $Password /tr $Timestamp /td SHA256 /d $Description $f
    if ($LASTEXITCODE -ne 0) { throw "sign failed: $f" }
    & $signtool verify /pa $f
    if ($LASTEXITCODE -ne 0) { throw "verify failed: $f" }
    $h = (Get-FileHash -Algorithm SHA256 $f).Hash
    Write-Host "    sha256: $h"
}
Write-Host "  signed." -ForegroundColor Green
