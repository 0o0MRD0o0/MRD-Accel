@echo off
setlocal
cd /d "%~dp0"
set VSPATH=
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VSPATH=%%i
if "%VSPATH%"=="" ( echo [!] VS not found & exit /b 1 )
call "%VSPATH%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo >nul
cl /nologo /std:c++17 /EHsc /O2 /MT /Fe:bin\gaintest.exe /Fo:build\ ^
   tools\gaintest.cpp src\core.cpp
if errorlevel 1 ( echo [!] gaintest build failed & exit /b 1 )
bin\gaintest.exe
