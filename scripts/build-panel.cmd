@echo off
rem Builds the host panel (CameraTunnel.Panel.exe) into build\bin\Release\panel\.
rem Needs the .NET SDK on PATH. The restore runs in locked mode: it fails if the
rem packages would differ from host\panel\packages.lock.json. After changing a
rem package version on purpose, run "dotnet restore --force-evaluate" once in host\panel.
setlocal
set DOTNET_CLI_TELEMETRY_OPTOUT=1
set DOTNET_NOLOGO=1
set "PROJECT=%~dp0..\host\panel\CameraTunnel.Panel.csproj"
dotnet restore "%PROJECT%" --locked-mode || exit /b 1
dotnet build "%PROJECT%" -c Release --no-restore --nologo || exit /b 1
