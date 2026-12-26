@echo off
rem Copies the plug-in to the VST3 folder of the current user.
setlocal
set "FROM=%~dp0Nyzyna.vst3"
set "TO=%LOCALAPPDATA%\Programs\Common\VST3\Nyzyna.vst3"
if not exist "%FROM%\Contents" (
  echo Nyzyna.vst3 was not found next to this file. Unpack the whole ZIP first.
  pause
  exit /b 1
)
robocopy "%FROM%" "%TO%" /MIR /NJH /NJS /NDL /NFL /NP >nul
if errorlevel 8 (
  echo The plug-in could not be copied. Close your DAW and try again.
  pause
  exit /b 1
)
echo Done: %TO%
echo Now let your DAW scan for new plug-ins.
pause
