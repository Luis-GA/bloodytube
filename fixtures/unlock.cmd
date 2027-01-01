@echo off
set "from=%~2"
set "to=%~3"
if "%~1"=="prepare" (
  copy /y "%from:/=\%" "%to:/=\%" >nul
  exit /b
)
if "%~1"=="unlock" if "%~3"=="locked" (
  echo open/%~3
  echo quick-%~4
  exit /b 0
)
exit /b 2
