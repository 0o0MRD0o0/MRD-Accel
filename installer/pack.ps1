# pack.ps1 - build MRD-Accel and wrap it in a single encrypted setup.exe
#
#   powershell -ExecutionPolicy Bypass -File installer\pack.ps1
#   powershell -ExecutionPolicy Bypass -File installer\pack.ps1 -WithDriver
#
# Output: dist\MRD-Accel-Setup-<version>.exe
#   - payload AES-256-CBC encrypted, HMAC-SHA256 authenticated
#   - carried as an RCDATA resource (no appended overlay, no crypter shape)
#   - VERSIONINFO metadata so the binary is not anonymous
#   - static CRT, no VC redist, no extra files

[CmdletBinding()]
param(
    [string]$Version = "1.0.0",
    [switch]$SkipBuild,
    [switch]$WithDriver,
    [switch]$Plain,
    [switch]$KeepStage
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2.0

$here  = $PSScriptRoot
$root  = Split-Path -Parent $here
$stage = Join-Path $here "staging"
$gen   = Join-Path $here "gen"
$dist  = Join-Path $root "dist"
$objA  = Join-Path $stage "obj-app"
$objS  = Join-Path $stage "obj-setup"

function Step($msg) { Write-Host "[*] $msg" -ForegroundColor Cyan }
function Fail($msg) { throw $msg }

# ---------------------------------------------------------------- toolchain
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { Fail "vswhere not found. Install Visual Studio with the C++ desktop workload." }
$vsPath = & $vswhere -latest -products * -property installationPath
if (-not $vsPath) { Fail "Visual Studio not found." }
$vcvars = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"

if ((Test-Path $stage) -and (-not $SkipBuild)) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage, $gen, $objA, $objS, $dist | Out-Null

# ---------------------------------------------------------------- app build
if (-not $SkipBuild) {
    Step "compiling MRD-Accel (hardened release)"
    $bat = @"
@echo off
call "$vcvars" -arch=x64 -no_logo >nul
cd /d "$root"
rc /nologo /fo "$stage\app.res" app.rc
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /GL /W3 /MT /GS /guard:cf /DUNICODE /D_UNICODE /DNOMINMAX ^
   /Fe:"$stage\MRD-Accel.exe" /Fo:"$objA\\" ^
   src\main.cpp src\ui.cpp src\app.cpp src\core.cpp "$stage\app.res" ^
   /link /LTCG /OPT:REF /OPT:ICF /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /GUARD:CF ^
   /SUBSYSTEM:WINDOWS /DEBUG:NONE ^
   gdiplus.lib shell32.lib user32.lib gdi32.lib ole32.lib advapi32.lib
exit /b %errorlevel%
"@
    $batPath = Join-Path $stage "build-app.bat"
    Set-Content -Path $batPath -Value $bat -Encoding ASCII
    cmd /c "`"$batPath`""
    if ($LASTEXITCODE -ne 0) { Fail "app build failed" }

    Step "building and running the core selftest"
    $stBat = @"
@echo off
call "$vcvars" -arch=x64 -no_logo >nul
cd /d "$root"
cl /nologo /std:c++17 /EHsc /O2 /MT /Fe:"$stage\selftest.exe" /Fo:"$objA\\" tests\selftest.cpp src\core.cpp
exit /b %errorlevel%
"@
    $stPath = Join-Path $stage "build-selftest.bat"
    Set-Content -Path $stPath -Value $stBat -Encoding ASCII
    cmd /c "`"$stPath`""
    if ($LASTEXITCODE -ne 0) { Fail "selftest build failed" }
    & (Join-Path $stage "selftest.exe")
    if ($LASTEXITCODE -ne 0) { Fail "selftest failed - refusing to package" }
}

if (-not (Test-Path (Join-Path $stage "MRD-Accel.exe"))) { Fail "MRD-Accel.exe missing in staging" }

# ---------------------------------------------------------------- payload files
Step "staging payload"
$dll = Join-Path $root "bin\interception.dll"
if (-not (Test-Path $dll)) { Fail "bin\interception.dll missing" }
Copy-Item $dll (Join-Path $stage "interception.dll") -Force
Copy-Item (Join-Path $root "bin\settings.json") (Join-Path $stage "settings.json") -Force

$items = @(
    [pscustomobject]@{ Kind = 0; Name = "MRD-Accel.exe";     Path = (Join-Path $stage "MRD-Accel.exe") }
    [pscustomobject]@{ Kind = 0; Name = "interception.dll"; Path = (Join-Path $stage "interception.dll") }
    [pscustomobject]@{ Kind = 1; Name = "settings.json";    Path = (Join-Path $stage "settings.json") }
)

# The kernel driver is deliberately not bundled by default: an unsigned setup that
# carries and runs a driver installer is what generic "dropper" verdicts key on.
# Pass -WithDriver for a private build that carries it.
$driverSrc = Join-Path $here "vendor\driver\install-interception.exe"
if ($WithDriver -and (Test-Path $driverSrc)) {
    Copy-Item $driverSrc (Join-Path $stage "install-interception.exe") -Force
    $items += [pscustomobject]@{ Kind = 2; Name = "driver\install-interception.exe"; Path = (Join-Path $stage "install-interception.exe") }
} else {
    Write-Host "[i] driver not bundled - setup opens the official release page instead" -ForegroundColor Yellow
}

# ---------------------------------------------------------------- archive
Step "packing archive"
$ms = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($ms)
$bw.Write([uint32]0x3144524D)   # 'MRD1'
$bw.Write([uint32]1)
$bw.Write([uint32]$items.Count)
foreach ($it in $items) {
    $name = [Text.Encoding]::UTF8.GetBytes($it.Name)
    $data = [IO.File]::ReadAllBytes($it.Path)
    $bw.Write([uint32]$it.Kind)
    $bw.Write([uint32]$name.Length)
    $bw.Write($name)
    $bw.Write([uint64]$data.Length)
    $bw.Write($data)
    Write-Host ("    {0,-34} {1,8} bytes  kind={2}" -f $it.Name, $data.Length, $it.Kind)
}
$bw.Flush()
$archiveBytes = $ms.ToArray()
$bw.Dispose(); $ms.Dispose()

# ---------------------------------------------------------------- encrypt
Step "encrypting payload (AES-256-CBC + HMAC-SHA256)"
$rng = [Security.Cryptography.RandomNumberGenerator]::Create()
$key   = New-Object byte[] 32
$macKey= New-Object byte[] 32
$iv    = New-Object byte[] 16
$rng.GetBytes($key); $rng.GetBytes($macKey); $rng.GetBytes($iv)

$aes = [Security.Cryptography.Aes]::Create()
$aes.Key = $key; $aes.IV = $iv; $aes.Mode = 'CBC'; $aes.Padding = 'PKCS7'
$enc = $aes.CreateEncryptor()
$ct = $enc.TransformFinalBlock($archiveBytes, 0, $archiveBytes.Length)
$enc.Dispose(); $aes.Dispose()

$macInput = New-Object byte[] (16 + $ct.Length)
[Array]::Copy($iv, 0, $macInput, 0, 16)
[Array]::Copy($ct, 0, $macInput, 16, $ct.Length)
$hmac = New-Object System.Security.Cryptography.HMACSHA256 -ArgumentList (,$macKey)
$mac = $hmac.ComputeHash($macInput)
$hmac.Dispose()

# resource body: 4-byte mode tag + payload. "ENC1" = AES/HMAC ciphertext,
# "PLN1" = the archive in the clear, so scanners can read what the setup carries.
$payloadBin = Join-Path $stage "payload.bin"
$body = if ($Plain) { $archiveBytes } else { $ct }
$tag  = [Text.Encoding]::ASCII.GetBytes($(if ($Plain) { "PLN1" } else { "ENC1" }))
$res  = New-Object byte[] (4 + $body.Length)
[Array]::Copy($tag, 0, $res, 0, 4)
[Array]::Copy($body, 0, $res, 4, $body.Length)
[IO.File]::WriteAllBytes($payloadBin, $res)

# key material, XOR-masked with (0x5A + i*37) & 0xFF - must match setup.cpp
function Mask-Bytes([byte[]]$src) {
    $o = New-Object byte[] $src.Length
    for ($i = 0; $i -lt $src.Length; $i++) { $o[$i] = $src[$i] -bxor ((0x5A + $i * 37) -band 0xFF) }
    return $o
}
function Hex-Array($name, [byte[]]$bytes) {
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.Append("static const unsigned char $name[$($bytes.Length)] = {")
    for ($i = 0; $i -lt $bytes.Length; $i++) {
        if ($i % 12 -eq 0) { [void]$sb.Append("`n    ") }
        [void]$sb.Append(("0x{0:X2}, " -f $bytes[$i]))
    }
    [void]$sb.Append("`n};`n")
    return $sb.ToString()
}

$keysH = @"
// generated by pack.ps1 - do not edit
#pragma once
$(Hex-Array 'kKeyX'    (Mask-Bytes $key))
$(Hex-Array 'kMacKeyX' (Mask-Bytes $macKey))
$(Hex-Array 'kIv'      $iv)
$(Hex-Array 'kMac'     $mac)
static const wchar_t kAppVersion[] = L"$Version";
"@
Set-Content -Path (Join-Path $gen "keys.h") -Value $keysH -Encoding ASCII

# ---------------------------------------------------------------- resources
Step "writing version info and payload resource"
$suffix = if ($Plain) { "-plain" } else { "" }
$outName = "MRD-Accel-Setup-$Version$suffix.exe"
$v = $Version.Split('.')
while ($v.Count -lt 4) { $v += '0' }
$v4 = ($v[0..3] -join ',')

$rc = @"
#define IDR_PAYLOAD 101
#define IDI_APPICON 1
IDI_APPICON ICON "mrd.ico"
IDR_PAYLOAD RCDATA "payload.bin"

1 VERSIONINFO
 FILEVERSION $v4
 PRODUCTVERSION $v4
 FILEFLAGSMASK 0x3fL
 FILEFLAGS 0x0L
 FILEOS 0x40004L
 FILETYPE 0x1L
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "CompanyName",      "MRD"
            VALUE "FileDescription",  "MRD-Accel Setup"
            VALUE "FileVersion",      "$Version"
            VALUE "InternalName",     "MRD-Accel-Setup"
            VALUE "LegalCopyright",   "Copyright (C) 2026 MRD"
            VALUE "OriginalFilename", "$outName"
            VALUE "ProductName",      "MRD-Accel"
            VALUE "ProductVersion",   "$Version"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END
"@
$rcPath = Join-Path $stage "setup.rc"
Set-Content -Path $rcPath -Value $rc -Encoding ASCII

Copy-Item (Join-Path $here "assets\mrd.ico") (Join-Path $stage "mrd.ico") -Force

# The linker-generated manifest has no <compatibility> block, and "binary with no
# supportedOS" is one of the features static ML scores as unknown/old. Merge one in.
$manifest = @'
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
      <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>
      <supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>
    </application>
  </compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">permonitorv2</dpiAwareness>
      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    </windowsSettings>
  </application>
</assembly>
'@
$manifestPath = Join-Path $stage "compat.manifest"
Set-Content -Path $manifestPath -Value $manifest -Encoding UTF8

# ---------------------------------------------------------------- compile stub
Step "compiling setup stub"
$setupBat = @"
@echo off
call "$vcvars" -arch=x64 -no_logo >nul
cd /d "$stage"
rc /nologo /fo setup.res setup.rc
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /W3 /MT /DUNICODE /D_UNICODE /DNOMINMAX /I"$gen" ^
   /Fe:"$stage\setup.exe" /Fo:"$objS\\" "$here\setup.cpp" setup.res ^
   /link /SUBSYSTEM:WINDOWS /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /OPT:REF /OPT:ICF ^
   /MANIFEST:EMBED /MANIFESTUAC:"level='requireAdministrator' uiAccess='false'" /MANIFESTINPUT:"$stage\compat.manifest" ^
   user32.lib gdi32.lib shell32.lib shlwapi.lib ole32.lib advapi32.lib bcrypt.lib comctl32.lib uuid.lib
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /W3 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DMRD_NO_ADMIN /I"$gen" ^
   /Fe:"$stage\verify.exe" /Fo:"$objS\\" "$here\setup.cpp" setup.res ^
   /link /SUBSYSTEM:WINDOWS /OPT:REF /MANIFEST:EMBED /MANIFESTINPUT:"$stage\compat.manifest" ^
   user32.lib gdi32.lib shell32.lib shlwapi.lib ole32.lib advapi32.lib bcrypt.lib comctl32.lib uuid.lib
exit /b %errorlevel%
"@
$setupBatPath = Join-Path $stage "build-setup.bat"
Set-Content -Path $setupBatPath -Value $setupBat -Encoding ASCII
cmd /c "`"$setupBatPath`""
if ($LASTEXITCODE -ne 0) { Fail "setup stub build failed" }

# ---------------------------------------------------------------- publish + verify
$outPath = Join-Path $dist $outName
Copy-Item (Join-Path $stage "setup.exe") $outPath -Force

Step "verifying decrypt path"
$verifyTxt = Join-Path $stage "verify.txt"
$vp = Start-Process -FilePath (Join-Path $stage "verify.exe") `
      -ArgumentList @("--verify", "`"$verifyTxt`"", "--payload", "`"$payloadBin`"") `
      -Wait -PassThru
if ($vp.ExitCode -ne 0) { Fail "payload verification failed" }
Get-Content $verifyTxt | Where-Object { $_.Trim() } | ForEach-Object { Write-Host "    $_" }

# ---------------------------------------------------------------- report
$hash = (Get-FileHash -Algorithm SHA256 $outPath).Hash
$size = (Get-Item $outPath).Length
Write-Host ""
Write-Host "  setup : $outPath" -ForegroundColor Green
Write-Host ("  size  : {0:N1} KB" -f ($size / 1KB))
Write-Host "  sha256: $hash"
Write-Host ""
Write-Host "  silent install : $outName /S"
Write-Host "  uninstall      : `"%ProgramFiles%\MRD-Accel\uninstall.exe`""
Write-Host "  sign it        : powershell -File installer\sign.ps1 -Pfx yourcert.pfx -File `"$outPath`""
Write-Host ""

if (-not $KeepStage) {
    Remove-Item (Join-Path $stage "obj-app"), (Join-Path $stage "obj-setup") -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item (Join-Path $stage "*.bat") -Force -ErrorAction SilentlyContinue
}
