@echo off
rem Camera Tunnel: installs the virtual camera "NVIDIA Broadcast (Host)" in this VM.
rem Right-click this file and choose "Run as administrator".
rem Keep it in the same folder as cameratunnel-guest.dll and cameratunnel-guest-setup.exe.
setlocal

net session >nul 2>&1
if errorlevel 1 (
    echo This needs administrator rights.
    echo Right-click install-guest.cmd and choose "Run as administrator".
    goto :end
)

set "SRC=%~dp0"
set "DEST=%ProgramFiles%\Camera Tunnel"
set "DATA=%ProgramData%\CameraTunnel"

if not exist "%SRC%cameratunnel-guest.dll" (
    echo cameratunnel-guest.dll is not next to this script.
    goto :end
)
if not exist "%SRC%cameratunnel-guest-setup.exe" (
    echo cameratunnel-guest-setup.exe is not next to this script.
    goto :end
)

echo Step 1 of 4: removing any earlier version...
if exist "%DEST%\cameratunnel-guest-setup.exe" "%DEST%\cameratunnel-guest-setup.exe" uninstall >nul 2>&1
rem The camera services keep the DLL loaded; they restart on their own when needed.
net stop FrameServerMonitor /y >nul 2>&1
net stop FrameServer /y >nul 2>&1

echo Step 2 of 4: copying files to %DEST%...
if not exist "%DEST%" mkdir "%DEST%"
copy /y "%SRC%cameratunnel-guest.dll" "%DEST%\" >nul
if errorlevel 1 goto :copyfailed
copy /y "%SRC%cameratunnel-guest-setup.exe" "%DEST%\" >nul
if errorlevel 1 goto :copyfailed
rem Log folder, writable by LOCAL SERVICE (S-1-5-19), which the camera service runs as.
if not exist "%DATA%" mkdir "%DATA%"
icacls "%DATA%" /grant "*S-1-5-19:(OI)(CI)M" >nul

echo Step 3 of 4: registering the camera component...
regsvr32 /s "%DEST%\cameratunnel-guest.dll"
if errorlevel 1 goto :regfailed

echo Step 4 of 4: adding the camera to Windows...
"%DEST%\cameratunnel-guest-setup.exe" install
if errorlevel 1 goto :setupfailed

echo.
echo Installed. Open the Windows Camera app and switch to "NVIDIA Broadcast (Host)".
echo A dark grey picture means the camera works but the host program is not sending.
echo Log file: %DATA%\guest.log
goto :end

:copyfailed
echo Copying failed. If a camera app or browser tab is open, close it and run this again.
goto :end

:regfailed
echo Registering cameratunnel-guest.dll failed.
goto :end

:setupfailed
echo Adding the camera failed. Copy the lines above back to Claude.
goto :end

:end
echo.
pause
