# unvault.ps1 - open an MRD-Accel source vault produced by vault.ps1.
#
#   powershell -ExecutionPolicy Bypass -File vault\unvault.ps1 -In src.vault -Out .\restored
#
# Verifies the HMAC before touching the ciphertext, so a wrong passphrase or a
# modified file fails closed and nothing is written.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$In,
    [string]$Out,
    [string]$Password
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2.0

if (-not (Test-Path $In)) { throw "vault not found: $In" }
if (-not $Out) { $Out = Join-Path (Split-Path -Parent (Resolve-Path $In)) "restored" }

if (-not $Password) {
    $sec = Read-Host -AsSecureString "Vault passphrase"
    $bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($sec)
    try { $Password = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr) }
    finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr) }
}

$all = [IO.File]::ReadAllBytes((Resolve-Path $In))
if ($all.Length -lt 112) { throw "not a vault file (too short)" }
if ([Text.Encoding]::ASCII.GetString($all, 0, 8) -ne "MRDVAULT") { throw "not a vault file (bad magic)" }

$version    = [BitConverter]::ToUInt32($all, 8)
$iterations = [BitConverter]::ToUInt32($all, 12)
if ($version -ne 1) { throw "unsupported vault version $version" }

$salt = New-Object byte[] 16; [Array]::Copy($all, 16, $salt, 0, 16)
$iv   = New-Object byte[] 16; [Array]::Copy($all, 32, $iv, 0, 16)
$mac  = New-Object byte[] 32; [Array]::Copy($all, 48, $mac, 0, 32)
$ct   = New-Object byte[] ($all.Length - 80); [Array]::Copy($all, 80, $ct, 0, $ct.Length)

$kdf = New-Object System.Security.Cryptography.Rfc2898DeriveBytes(
    $Password, $salt, [int]$iterations, [System.Security.Cryptography.HashAlgorithmName]::SHA256)
$material = $kdf.GetBytes(64)
$kdf.Dispose()
$encKey = $material[0..31]
$macKey = $material[32..63]

$macInput = New-Object byte[] (48 + $ct.Length)
[Array]::Copy($all, 0, $macInput, 0, 48)
[Array]::Copy($ct, 0, $macInput, 48, $ct.Length)
$hmac = New-Object System.Security.Cryptography.HMACSHA256 -ArgumentList (,$macKey)
$expect = $hmac.ComputeHash($macInput)
$hmac.Dispose()

$diff = 0
for ($i = 0; $i -lt 32; $i++) { $diff = $diff -bor ($expect[$i] -bxor $mac[$i]) }
if ($diff -ne 0) { throw "wrong passphrase or the vault was modified" }

$aes = [Security.Cryptography.Aes]::Create()
$aes.Key = $encKey; $aes.IV = $iv; $aes.Mode = 'CBC'; $aes.Padding = 'PKCS7'
$dec = $aes.CreateDecryptor()
$zip = $dec.TransformFinalBlock($ct, 0, $ct.Length)
$dec.Dispose(); $aes.Dispose()

$tmpZip = Join-Path ([IO.Path]::GetTempPath()) ("mrdunvault-" + [guid]::NewGuid().ToString("N") + ".zip")
[IO.File]::WriteAllBytes($tmpZip, $zip)
try {
    Expand-Archive -Path $tmpZip -DestinationPath $Out -Force
} finally {
    Remove-Item $tmpZip -Force -ErrorAction SilentlyContinue
}

Write-Host "  restored: $Out" -ForegroundColor Green
Get-ChildItem $Out | Select-Object Name, Length | Format-Table -AutoSize
