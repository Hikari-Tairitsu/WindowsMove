@echo off
setlocal

rem Build the v0.1 tree (wm01.exe). The old src\ tree keeps its own build.bat
rem until v0.1 is complete; these two targets do not share anything.
rem
rem 目录就是分层（docs/PLAYER.md）：
rem   common\   公共设施：诊断、符号表、Value（不含任何具体功能）
rem   feature\  功能：组件模式、组件默认值、时间读法、窗口语义、动词方案
rem   pre\      预处理器：对象表 + 名字检查（IR-0）
rem   link\     链接器：约定区登记（单元名、选取方式名、插件与预制件声明）
rem   parser\   解析器：词法 → 语法 → 表达式 → 编译进缓冲区（只提供接口）
rem   buffer\   缓冲区：数据契约 + 取值查询 + .wmb 读写
rem   render\   渲染器：把缓冲区的值搬到窗口上
rem   gen\      生成器：把值打包成 .wma / 自播 exe（不在播放链路上）
rem   app\      装配线：命令行、整条管线、自测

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

cl /nologo /EHsc /std:c++20 /utf-8 /W4 /WX ^
   /I"%~dp0src\common" /I"%~dp0src\feature" /I"%~dp0src\pre" /I"%~dp0src\link" /I"%~dp0src\parser" /I"%~dp0src\buffer" /I"%~dp0src\render" /I"%~dp0src\gen" /I"%~dp0src\app" ^
   /Fo:"%~dp0bin\\" /Fe:"%~dp0bin\\wm01.exe" ^
   "%~dp0src\common\diag.cpp" "%~dp0src\common\sym.cpp" ^
   "%~dp0src\feature\comp.cpp" "%~dp0src\feature\defaults.cpp" "%~dp0src\feature\timeunit.cpp" ^
   "%~dp0src\feature\modifier.cpp" "%~dp0src\feature\seeds.cpp" "%~dp0src\feature\pronouns.cpp" ^
   "%~dp0src\feature\animate.cpp" "%~dp0src\feature\verbs.cpp" "%~dp0src\feature\window.cpp" ^
   "%~dp0src\parser\lex.cpp" "%~dp0src\parser\parse.cpp" ^
   "%~dp0src\parser\expr.cpp" "%~dp0src\parser\compile.cpp" ^
   "%~dp0src\pre\pre.cpp" "%~dp0src\link\link.cpp" ^
   "%~dp0src\buffer\object.cpp" "%~dp0src\buffer\exprval.cpp" ^
   "%~dp0src\buffer\buffer.cpp" "%~dp0src\buffer\wmb.cpp" "%~dp0src\buffer\wma.cpp" ^
   "%~dp0src\render\render.cpp" ^
   "%~dp0src\gen\gen.cpp" ^
   "%~dp0src\app\main.cpp" "%~dp0src\app\pipeline.cpp" "%~dp0src\app\selftest.cpp" ^
   /link user32.lib gdi32.lib

exit /b %errorlevel%
