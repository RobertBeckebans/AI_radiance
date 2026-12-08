@echo off
rem radiance.cmd -- run a tool of the Windows build with the runtime libraries it loads on PATH
rem (the HIP runtime of the ROCm SDK and LLVM's OpenMP runtime).
rem   win\radiance.cmd --config win\qwen4-35b-a3b.radiance.yaml
rem   win\radiance.cmd rad-kbench ...        any other tool of build-win\bin, named first
setlocal EnableExtensions
call "%~dp0env.cmd" || exit /b 2
if not defined RAD_LLVM_ROOT set "RAD_LLVM_ROOT=C:\Program Files\LLVM"
set "PATH=%RAD_LLVM_ROOT%\bin;%PATH%"
if not defined RAD_BUILD set "RAD_BUILD=%~dp0..\build-win"
set "TOOL=radiance"
set "ARGS="
if "%~1"=="" goto run
if not exist "%RAD_BUILD%\bin\%~1.exe" goto args
set "TOOL=%~1"
shift
:args
if "%~1"=="" goto run
set ARGS=%ARGS% %1
shift
goto args
:run
"%RAD_BUILD%\bin\%TOOL%.exe" %ARGS%
exit /b %errorlevel%
