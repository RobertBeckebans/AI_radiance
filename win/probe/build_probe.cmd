@echo off
setlocal
call "%~dp0..\env.cmd" || exit /b 2
set "OUT=%~dp0..\..\build-win\probe"
if not exist "%OUT%" mkdir "%OUT%"
clang++ -x hip --offload-arch=gfx1201 "--rocm-path=%RAD_ROCM_F%" "--rocm-device-lib-path=%RAD_ROCM_F%/lib/llvm/amdgcn/bitcode" -O2 -std=c++20 -D__HIP_PLATFORM_AMD__=1 -isystem "%RAD_ROCM_F%/include" "%~dp0hip_probe.hip" -o "%OUT%\hip_probe.exe" -x none "%RAD_ROCM_F%/lib/amdhip64.lib" || exit /b 1
"%OUT%\hip_probe.exe"
exit /b %errorlevel%
