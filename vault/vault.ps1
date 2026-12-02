# vault.ps1 - seal the MRD-Accel source tree into one encrypted container.
#
#   powershell -ExecutionPolicy Bypass -File vault\vault.ps1
#   powershell -ExecutionPolicy Bypass -File vault\vault.ps1 -Password "..." -Shred
#
# Format (all little-endian):
#   0   "MRDVAULT"
#   8   u32 version (1)
#   12  u32 PBKDF2 iterations
#   16  16-byte salt
#   32  16-byte IV
#   48  32-byte HMAC-SHA256 over bytes[0..48] + ciphertext
#   80  AES-256-CBC ciphertext of a ZIP of the source tree
#
# PBKDF2-HMAC-SHA256, 600000 iterations, 64 bytes: 32 for AES, 32 for the MAC.

[CmdletBinding()]
param(
    [string]$Source,
    [string]$Out,
    [string]$Password,
    [int]$Iterations = 600000,
    [switch]$Shred
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2.0

$here = $PSScriptRoot
$root = if ($Source) { (Resolve-Path $Source).Path } else { Split-Path -Parent $here }
if (-not $Out) { $Out = Join-Path $here "MRD-Accel-src.vault" }

$include = @(
    "src", "tests", "tools", "installer", "vault", "build.bat", "README.md", "setup-interception.ps1"
) | ForEach-Object { Join-Path $root $_ } | Where-Object { Test-Path $_ }

if (-not $include) { throw "nothing to seal under $root" }

if (-not $Password) {
    $sec = Read-Host -AsSecureString "Vault passphrase"
    $bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($sec)
    try { $Password = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr) }
    finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr) }
}
if ($Password.Length -lt 12) { throw "passphrase must be at least 12 characters" }

Write-Host "[*] collecting source tree"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$tmpZip = Join-Path ([IO.Path]::GetTempPath()) ("mrdvault-" + [guid]::NewGuid().ToString("N") + ".zip")
$skipDirs = @("\bin\", "\build\", "\dist\", "\installer\staging\", "\installer\gen\", "\installer\vendor\", "\.git\")
$keepExt  = @(".cpp", ".hpp", ".h", ".bat", ".ps1", ".md", ".json", ".txt", ".rc", ".manifest")

$files = Get-ChildItem $root -Recurse -File | Where-Object {
    $full = $_.FullName
    $rel  = $full.Substring($root.Length)
    ($keepExt -contains $_.Extension.ToLower()) -and
    (-not ($skipDirs | Where-Object { $rel.Contains($_) }))
}

$zip = [System.IO.Compression.ZipFile]::Open($tmpZip, 'Create')
foreach ($f in $files) {
    $rel = $f.FullName.Substring($root.Length + 1)
    [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
        $zip, $f.FullName, $rel, [System.IO.Compression.CompressionLevel]::Optimal)
}
$zip.Dispose()
Write-Host ("    {0} files" -f $files.Count)

$zipBytes = [IO.File]::ReadAllBytes($tmpZip)
Remove-Item $tmpZip -Force
Write-Host ("    archive: {0:N0} bytes" -f $zipBytes.Length)

Write-Host "[*] deriving key (PBKDF2-HMAC-SHA256, $Iterations iterations)"
$rng = [Security.Cryptography.RandomNumberGenerator]::Create()
$salt = New-Object byte[] 16
$iv   = New-Object byte[] 16
$rng.GetBytes($salt); $rng.GetBytes($iv)

$kdf = New-Object System.Security.Cryptography.Rfc2898DeriveBytes(
    $Password, $salt, $Iterations, [System.Security.Cryptography.HashAlgorithmName]::SHA256)
$material = $kdf.GetBytes(64)
$kdf.Dispose()
$encKey = $material[0..31]
$macKey = $material[32..63]

Write-Host "[*] encrypting (AES-256-CBC + HMAC-SHA256)"
$aes = [Security.Cryptography.Aes]::Create()
$aes.Key = $encKey; $aes.IV = $iv; $aes.Mode = 'CBC'; $aes.Padding = 'PKCS7'
$enc = $aes.CreateEncryptor()
$ct = $enc.TransformFinalBlock($zipBytes, 0, $zipBytes.Length)
$enc.Dispose(); $aes.Dispose()

$header = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($header)
$bw.Write([Text.Encoding]::ASCII.GetBytes("MRDVAULT"))
$bw.Write([uint32]1)
$bw.Write([uint32]$Iterations)
$bw.Write($salt)
$bw.Write($iv)
$bw.Flush()
$head = $header.ToArray()
$bw.Dispose(); $header.Dispose()

$macInput = New-Object byte[] ($head.Length + $ct.Length)
[Array]::Copy($head, 0, $macInput, 0, $head.Length)
[Array]::Copy($ct, 0, $macInput, $head.Length, $ct.Length)
$hmac = New-Object System.Security.Cryptography.HMACSHA256 -ArgumentList (,$macKey)
$mac = $hmac.ComputeHash($macInput)
$hmac.Dispose()

$outStream = New-Object System.IO.MemoryStream
$outStream.Write($head, 0, $head.Length)
$outStream.Write($mac, 0, 32)
$outStream.Write($ct, 0, $ct.Length)
[IO.File]::WriteAllBytes($Out, $outStream.ToArray())
$outStream.Dispose()

$hash = (Get-FileHash -Algorithm SHA256 $Out).Hash
Write-Host ""
Write-Host "  vault : $Out" -ForegroundColor Green
Write-Host ("  size  : {0:N1} KB" -f ((Get-Item $Out).Length / 1KB))
Write-Host "  sha256: $hash"
Write-Host ""
Write-Host "  open  : powershell -File vault\unvault.ps1 -In `"$Out`" -Out .\restored"
Write-Host ""

if ($Shred) {
    Write-Host "[!] -Shred: removing the plaintext tree" -ForegroundColor Yellow
    foreach ($p in $include) {
        $item = Get-Item $p
        if ($item.PSIsContainer) { Remove-Item $p -Recurse -Force }
        else { Remove-Item $p -Force }
    }
}
