@echo off
rem CyInstaller process adapter tests. No network or installation.
setlocal
set VSWHERE="%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`%VSWHERE% -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSDIR=%%i
if not defined VSDIR exit /b 1
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set CHECK_DIR=%~dp0..\build\CyInstallerCheck
cmake -S "%~dp0.." -B "%CHECK_DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSX_BUILD_UPDATE_TESTS=ON || exit /b 1
cmake --build "%CHECK_DIR%" --target ShaderixelUpdateTests ShaderixelCyInstallerFixture --parallel 6 || exit /b 1
ctest --test-dir "%CHECK_DIR%" -R "^shaderixel_updates$" --output-on-failure || exit /b 1
exit /b %ERRORLEVEL%
