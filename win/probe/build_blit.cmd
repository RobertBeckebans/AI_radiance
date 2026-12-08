@echo off
setlocal
call "%~dp0..\env.cmd" || exit /b 2
set "OUT=%~dp0..\..\build-win\probe"
if not exist "%OUT%" mkdir "%OUT%"
set "SRC=%~dp0..\.."
clang++ -x hip --offload-arch=gfx1201 "--rocm-path=%RAD_ROCM_F%" "--rocm-device-lib-path=%RAD_ROCM_F%/lib/llvm/amdgcn/bitcode" -O3 -std=c++20 -w -D__HIP_PLATFORM_AMD__=1 -DRAD_HAVE_HIP=1 -isystem "%RAD_ROCM_F%/include" -I "%SRC%\win\compat\include" -include rad_win32.h -I "%SRC%\core" -I "%SRC%\abi" "%~dp0hip_blit.hip" -o "%OUT%\hip_blit.exe" -x none "%RAD_ROCM_F%/lib/amdhip64.lib" "%SRC%\build-win\rad_win32.lib" -lpsapi -lsynchronization || exit /b 1
"%OUT%\hip_blit.exe"
exit /b %errorlevel%
