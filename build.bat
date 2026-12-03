@echo off
setlocal
cd /d "%~dp0"

set VSPATH=
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VSPATH=%%i
if "%VSPATH%"=="" (
  echo [!] Visual Studio not found. Install the C++ desktop workload.
  exit /b 1
)
call "%VSPATH%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo >nul

if not exist bin mkdir bin
if not exist build mkdir build

echo [*] compiling resources
rc /nologo /fo build\app.res app.rc
if errorlevel 1 (
  echo [!] resource build failed
  exit /b 1
)

echo [*] compiling
cl /nologo /std:c++17 /EHsc /O2 /W3 /MT /DUNICODE /D_UNICODE /DNOMINMAX ^
   /Fe:bin\MRD-Accel.exe /Fo:build\ ^
   src\main.cpp src\ui.cpp src\app.cpp src\core.cpp build\app.res ^
   /link /SUBSYSTEM:WINDOWS ^
   gdiplus.lib shell32.lib user32.lib gdi32.lib ole32.lib advapi32.lib
if errorlevel 1 (
  echo [!] build failed
  exit /b 1
)

echo [*] core selftest
cl /nologo /std:c++17 /EHsc /O2 /W3 /MT /Fe:bin\selftest.exe /Fo:build\ tests\selftest.cpp src\core.cpp >nul
if errorlevel 1 (
  echo [!] selftest build failed
  exit /b 1
)
bin\selftest.exe
if errorlevel 1 exit /b 1

echo.
echo [+] bin\MRD-Accel.exe
