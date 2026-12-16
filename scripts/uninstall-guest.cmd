@echo off
rem Camera Tunnel: removes the virtual camera from this VM.
rem Right-click this file and choose "Run as administrator".
setlocal

net session >nul 2>&1
if errorlevel 1 (
    echo This needs administrator rights.
    echo Right-click uninstall-guest.cmd and choose "Run as administrator".
    goto :end
)

set "DEST=%ProgramFiles%\Camera Tunnel"
set "DATA=%ProgramData%\CameraTunnel"

if exist "%DEST%\cameratunnel-guest-setup.exe" "%DEST%\cameratunnel-guest-setup.exe" uninstall
if exist "%DEST%\cameratunnel-guest.dll" regsvr32 /u /s "%DEST%\cameratunnel-guest.dll"
net stop FrameServerMonitor /y >nul 2>&1
net stop FrameServer /y >nul 2>&1
if exist "%DEST%" rmdir /s /q "%DEST%"
if exist "%DATA%" rmdir /s /q "%DATA%"
echo Camera Tunnel is removed from this VM.

:end
echo.
pause
