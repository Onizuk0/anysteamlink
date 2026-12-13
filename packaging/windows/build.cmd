@echo off
setlocal
if not defined MSYS2_ROOT set "MSYS2_ROOT=C:\msys64"
if not exist "%MSYS2_ROOT%\msys2_shell.cmd" (
    echo Install MSYS2 from https://www.msys2.org/ or set MSYS2_ROOT to its directory.
    pause
    exit /b 1
)
pushd "%~dp0..\.."
call "%MSYS2_ROOT%\msys2_shell.cmd" -defterm -here -no-start -ucrt64 -c "bash packaging/windows/prepare.sh"
set "result=%errorlevel%"
popd
if "%result%"=="0" echo Package: build-win64\dist\AnySteamLink-Windows-x64.zip
pause
exit /b %result%
