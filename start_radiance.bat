@echo off
REM Start the radiance server with a configuration file. Stop with Ctrl+C.
REM
REM   start_radiance.bat CONFIG.yaml [radiance options]
REM   start_radiance.bat win\qwen4-35b-a3b.radiance.yaml
REM   start_radiance.bat my.yaml --check        validate the file, serve nothing
REM
REM radiance.exe needs two runtime libraries that are not part of Windows:
REM
REM   amdhip64_7.dll   the HIP runtime of the ROCm SDK the tree was built with
REM                    (ROCm 10.x; a ROCm 6.x install has amdhip64_6.dll, which
REM                    is a different library and does not do)
REM   libomp.dll       LLVM's OpenMP runtime, for the host kernels
REM
REM Each is taken from the first place that has it:
REM
REM   1. beside radiance.exe
REM   2. ROCM_ROOT, ROCM_PATH, HIP_PATH (the SDK root; its bin\ is used),
REM      LLVM_ROOT for libomp.dll
REM   3. a ROCm SDK installed as a Python package: .rocm-win in this folder
REM      (the layout win\README.md describes), or rocm-sdk.exe on PATH
REM   4. PATH (for the HIP runtime that is usually the graphics driver's copy
REM      in System32), %ProgramFiles%\LLVM for libomp.dll
REM
REM RAD_BUILD names another build folder than build-win beside this file.
REM The plugin home is found from where radiance.exe is; RADIANCE_HOME is
REM not needed.

setlocal EnableExtensions
set "HERE=%~dp0"
if not defined RAD_BUILD set "RAD_BUILD=%HERE%build-win"
set "EXE=%RAD_BUILD%\bin\radiance.exe"
if not exist "%EXE%" goto no_exe
if "%~1"=="" goto usage
if not exist "%~1" goto no_config

REM ---- the HIP runtime
REM An SDK that is named or installed comes before whatever PATH has: the
REM graphics driver puts an amdhip64_7.dll of its own into System32, which can
REM be another build than the SDK's and is the last resort here.
set "HIP_BIN="
set "HIP_SEEN="
if exist "%RAD_BUILD%\bin\amdhip64_7.dll" goto hip_ok
if defined ROCM_ROOT if exist "%ROCM_ROOT%\bin\amdhip64_7.dll" set "HIP_BIN=%ROCM_ROOT%\bin"
if defined HIP_BIN goto hip_found
if defined ROCM_PATH if exist "%ROCM_PATH%\bin\amdhip64_7.dll" set "HIP_BIN=%ROCM_PATH%\bin"
if defined HIP_BIN goto hip_found
if defined HIP_PATH if exist "%HIP_PATH%\bin\amdhip64_7.dll" set "HIP_BIN=%HIP_PATH%\bin"
if defined HIP_BIN goto hip_found
set "SDK=%HERE%.rocm-win\Lib\site-packages\_rocm_sdk_devel"
if exist "%SDK%\bin\amdhip64_7.dll" set "HIP_BIN=%SDK%\bin"
if defined HIP_BIN goto hip_found
where /q rocm-sdk 2>nul || goto hip_path
for /f "delims=" %%R in ('rocm-sdk path --root 2^>nul') do if exist "%%R\bin\amdhip64_7.dll" set "HIP_BIN=%%R\bin"
if defined HIP_BIN goto hip_found
:hip_path
where /q amdhip64_7.dll 2>nul || goto no_hip
for /f "delims=" %%D in ('where amdhip64_7.dll') do if not defined HIP_SEEN set "HIP_SEEN=%%D"
echo start_radiance.bat: HIP runtime from PATH: %HIP_SEEN% 1>&2
goto hip_ok
:hip_found
echo start_radiance.bat: HIP runtime from %HIP_BIN% 1>&2
set "PATH=%HIP_BIN%;%PATH%"
:hip_ok

REM ---- OpenMP
set "OMP_BIN="
if exist "%RAD_BUILD%\bin\libomp.dll" goto omp_ok
if defined LLVM_ROOT if exist "%LLVM_ROOT%\bin\libomp.dll" set "OMP_BIN=%LLVM_ROOT%\bin"
if defined OMP_BIN goto omp_found
where /q libomp.dll 2>nul && goto omp_ok
if exist "%ProgramFiles%\LLVM\bin\libomp.dll" set "OMP_BIN=%ProgramFiles%\LLVM\bin"
if not defined OMP_BIN goto no_omp
:omp_found
set "PATH=%OMP_BIN%;%PATH%"
:omp_ok

set "CONFIG=%~1"
set "ARGS="
:args
shift
if "%~1"=="" goto run
set ARGS=%ARGS% %1
goto args
:run
"%EXE%" --config "%CONFIG%" %ARGS%
exit /b %errorlevel%

:usage
echo usage: start_radiance.bat CONFIG.yaml [radiance options] 1>&2
echo Configurations in win\: 1>&2
for %%F in ("%HERE%win\*.radiance.yaml") do echo   win\%%~nxF 1>&2
exit /b 2
:no_config
echo start_radiance.bat: no such configuration file: %~1 1>&2
exit /b 2
:no_exe
echo start_radiance.bat: %EXE% is missing. Build first (win\build.cmd) or set RAD_BUILD. 1>&2
exit /b 2
:no_hip
echo start_radiance.bat: amdhip64_7.dll (the ROCm 10 HIP runtime) was not found. 1>&2
echo Set ROCM_ROOT to the ROCm SDK whose bin\ holds it, or put that bin\ on PATH. 1>&2
echo A ROCm 6.x install does not have it. See win\README.md. 1>&2
exit /b 2
:no_omp
echo start_radiance.bat: libomp.dll was not found. 1>&2
echo Install LLVM for Windows, or set LLVM_ROOT to an LLVM whose bin\ holds it. 1>&2
exit /b 2
