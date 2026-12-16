@echo off
rem Camera Tunnel transport test, guest side. Run inside the VM from an
rem administrator Command Prompt while "vmci-spike host" runs on the host.
rem It runs the test twice: as you, and as LOCAL SERVICE (the account the
rem Windows camera service uses). Takes about 20 seconds.
setlocal

net session >nul 2>&1
if errorlevel 1 (
    echo Run this from an administrator Command Prompt.
    pause
    exit /b 1
)

set "DEST=C:\ProgramData\CameraTunnel"
if not exist "%DEST%" mkdir "%DEST%"
copy /y "%~dp0vmci-spike.exe" "%DEST%\" >nul
if errorlevel 1 (
    echo Could not copy vmci-spike.exe to %DEST%.
    pause
    exit /b 1
)
rem LOCAL SERVICE (S-1-5-19) needs to write its log here.
icacls "%DEST%" /grant "*S-1-5-19:(OI)(CI)M" >nul
del "%DEST%\spike-user.log" "%DEST%\spike-service.log" 2>nul

echo.
echo === Run 1: as %USERNAME% ===
"%DEST%\vmci-spike.exe" guest "%DEST%\spike-user.log"

echo.
echo === Run 2: as LOCAL SERVICE ===
schtasks /create /tn "CameraTunnelSpike" /tr "\"%DEST%\vmci-spike.exe\" guest \"%DEST%\spike-service.log\"" /sc once /st 00:00 /ru "NT AUTHORITY\LOCALSERVICE" /f >nul 2>&1
if errorlevel 1 (
    echo Could not create the scheduled task.
    pause
    exit /b 1
)
schtasks /run /tn "CameraTunnelSpike" >nul
timeout /t 12 /nobreak >nul
schtasks /delete /tn "CameraTunnelSpike" /f >nul
if exist "%DEST%\spike-service.log" (
    type "%DEST%\spike-service.log"
) else (
    echo No log was written: the task did not run or could not write to %DEST%.
)

echo.
echo Done. Copy everything above back to Claude.
pause
