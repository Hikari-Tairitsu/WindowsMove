@echo off
setlocal

rem Build WindowsMove.exe with the VS 2026 C++ toolchain (x64).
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

cl /nologo /EHsc /std:c++20 /utf-8 /W4 /WX /I"%~dp0src" /I"%~dp0include" ^
   /Fo:"%~dp0bin\\" /Fe:"%~dp0bin\\WindowsMove.exe" ^
   "%~dp0src\\main.cpp" "%~dp0src\\cli.cpp" "%~dp0src\\selftest.cpp" ^
   "%~dp0src\\platform\\win32\\system_win32.cpp" ^
   "%~dp0src\\platform\\win32\\window_win32.cpp" ^
   "%~dp0src\\platform\\win32\\file_win32.cpp" ^
   "%~dp0src\\platform\\win32\\canvas_win32.cpp" ^
   "%~dp0src\\platform\\win32\\stage_win32.cpp" ^
   "%~dp0src\\platform\\win32\\app_win32.cpp" ^
   "%~dp0src\\platform\\win32\\probe_win32.cpp" ^
   "%~dp0src\\platform\\win32\\ui_win32.cpp" ^
   "%~dp0src\\preproc.cpp" "%~dp0src\\comments.cpp" "%~dp0src\\plugin.cpp" "%~dp0src\\plugins.cpp" "%~dp0src\\builtin_plugins.cpp" "%~dp0src\\chart.cpp" "%~dp0src\\compiled.cpp" "%~dp0src\\cursor.cpp" "%~dp0src\\player.cpp" ^
   "%~dp0src\\diagnostics.cpp" ^
   "%~dp0src\\framesource.cpp" ^
   "%~dp0src\\shapepath.cpp" "%~dp0src\\shapegen.cpp" ^
   "%~dp0src\\shapemorph.cpp" ^
   "%~dp0src\\platform\\win32\\plugin_win32.cpp" ^
   /link /SUBSYSTEM:CONSOLE user32.lib gdi32.lib gdiplus.lib comctl32.lib comdlg32.lib shell32.lib winmm.lib dwmapi.lib

if errorlevel 1 (
  echo [ERROR] build failed
  exit /b 1
)

rem Plugins are separate DLLs, built against the public contract only: no import
rem library, no kernel source. Adding one means adding its line to plugins.txt.
if not exist "%~dp0bin\plugins" mkdir "%~dp0bin\plugins"
cl /nologo /EHsc /std:c++20 /utf-8 /W4 /WX /LD /I"%~dp0include" ^
   /Fo:"%~dp0bin\\plugins\\" /Fe:"%~dp0bin\\plugins\\basic-shapes.dll" ^
   "%~dp0plugins\\basic-shapes\\basic_shapes.cpp"
if errorlevel 1 (
  echo [ERROR] plugin build failed
  exit /b 1
)
cl /nologo /EHsc /std:c++20 /utf-8 /W4 /WX /LD /I"%~dp0include" ^
   /Fo:"%~dp0bin\\plugins\\" /Fe:"%~dp0bin\\plugins\\path-move.dll" ^
   "%~dp0plugins\\path-move\\path_move.cpp"
if errorlevel 1 (
  echo [ERROR] plugin build failed
  exit /b 1
)
cl /nologo /EHsc /std:c++20 /utf-8 /W4 /WX /LD /I"%~dp0include" ^
   /Fo:"%~dp0bin\\plugins\\" /Fe:"%~dp0bin\\plugins\\easings.dll" ^
   "%~dp0plugins\\easings\\easings.cpp"
if errorlevel 1 (
  echo [ERROR] plugin build failed
  exit /b 1
)
xcopy /Y /Q "%~dp0plugins\\plugins.txt" "%~dp0bin\\plugins\\" >nul

rem Libraries travel with the binary: #include <core> looks in <exe>\lib.
if exist "%~dp0lib" (
  if not exist "%~dp0bin\lib" mkdir "%~dp0bin\lib"
  xcopy /E /I /Y /Q "%~dp0lib" "%~dp0bin\lib" >nul
)

echo [OK] built %~dp0bin\WindowsMove.exe
exit /b 0
