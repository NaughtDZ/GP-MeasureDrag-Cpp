@echo off
setlocal

set VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VCVARS%" (
  echo vcvars64.bat not found: %VCVARS%
  exit /b 1
)

call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

if not exist build mkdir build

cl /nologo /LD /EHsc /O2 /std:c++17 /utf-8 /I sdk ^
   src\main.cpp ^
   /link /OUT:build\reaper_gp_measuredrag.dll user32.lib gdi32.lib
if errorlevel 1 exit /b 1

echo.
echo Built: build\reaper_gp_measuredrag.dll
endlocal

