@echo off
setlocal

rem Build the v0.1 tree (wm01.exe). The old src\ tree keeps its own build.bat
rem until v0.1 is complete; these two targets do not share anything.

set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [ERROR] vcvars64.bat not found at "%VCVARS%"
  exit /b 1
)

call "%VCVARS%" >nul
if errorlevel 1 (
  echo [ERROR] failed to initialize the MSVC environment
  exit /b 1
)

if not exist "%~dp0bin" mkdir "%~dp0bin"

cl /nologo /EHsc /std:c++20 /utf-8 /W4 /WX /I"%~dp0src" ^
   /Fo:"%~dp0bin\\" /Fe:"%~dp0bin\\wm01.exe" ^
   "%~dp0src\\main.cpp" "%~dp0src\\diag.cpp" "%~dp0src\\lex.cpp" "%~dp0src\\sym.cpp" ^
   "%~dp0src\\comp.cpp" "%~dp0src\\parse.cpp" "%~dp0src\\sema.cpp" ^
   "%~dp0src\\expr.cpp" "%~dp0src\\compile.cpp" ^
   "%~dp0src\\wmb.cpp" "%~dp0src\\player.cpp" "%~dp0src\\pipeline.cpp" "%~dp0src\\selftest.cpp" ^
   /link user32.lib gdi32.lib

exit /b %errorlevel%