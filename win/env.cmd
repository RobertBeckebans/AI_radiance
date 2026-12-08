@echo off
rem env.cmd -- the Windows build environment: MSVC libraries, the ROCm SDK's clang, temp files off C:.
rem   RAD_ROCM_ROOT   a ROCm SDK root (bin\amdhip64_7.dll, lib\llvm\bin\clang++.exe). Default: the
rem                   private SDK of the Strata checkout beside this one.
rem   RAD_VCVARS      vcvars64.bat of a Visual Studio 2022 with the C++ workload.
if not defined RAD_ROCM_ROOT set "RAD_ROCM_ROOT=%~dp0..\..\Strata-Qwen4-35B-A3B\.rocm-win\Lib\site-packages\_rocm_sdk_devel"
for %%I in ("%RAD_ROCM_ROOT%") do set "RAD_ROCM_ROOT=%%~fI"
if not exist "%RAD_ROCM_ROOT%\lib\llvm\bin\clang++.exe" (
    echo ROCm SDK not found at %RAD_ROCM_ROOT% -- set RAD_ROCM_ROOT. 1>&2
    exit /b 2
)
if not defined RAD_VCVARS set "RAD_VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%RAD_VCVARS%" (
    echo vcvars64.bat not found -- set RAD_VCVARS. 1>&2
    exit /b 2
)
if not defined VSCMD_VER call "%RAD_VCVARS%" >nul || exit /b 2
if not defined RAD_TMP set "RAD_TMP=%~dp0..\build-win\tmp"
if not exist "%RAD_TMP%" mkdir "%RAD_TMP%"
set "TMP=%RAD_TMP%"
set "TEMP=%RAD_TMP%"
set "HIP_PLATFORM=amd"
set "HIP_PATH=%RAD_ROCM_ROOT%"
set "ROCM_PATH=%RAD_ROCM_ROOT%"
set "PATH=%RAD_ROCM_ROOT%\bin;%RAD_ROCM_ROOT%\lib\llvm\bin;%PATH%"
set "RAD_ROCM_F=%RAD_ROCM_ROOT:\=/%"
exit /b 0
