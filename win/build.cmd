@echo off
rem build.cmd -- configure and build radiance on Windows.
rem   win\build.cmd            HIP build for gfx1201 in build-win\
rem   win\build.cmd --no-hip   host (CPU) backend only, in build-win-host\
rem   extra arguments go to cmake's configure step; RAD_TARGETS names the targets to build,
rem   RAD_NINJA_ARGS goes to ninja (-k 0 to keep going).
setlocal EnableExtensions
call "%~dp0env.cmd" || exit /b 2
set "SRC=%~dp0.."
set "BUILD=%SRC%\build-win"
set "HIP=ON"
set "EXTRA="
:args
if "%~1"=="" goto run
if "%~1"=="--no-hip" (set "HIP=OFF" & set "BUILD=%SRC%\build-win-host" & shift & goto args)
set "EXTRA=%EXTRA% %1"
shift
goto args
:run
if defined RAD_BUILD set "BUILD=%RAD_BUILD%"
if not defined RAD_GPU_TARGETS set "RAD_GPU_TARGETS=gfx1201"
set "HIPARGS=-DRAD_WITH_HIP=OFF"
if "%HIP%"=="ON" set HIPARGS=-DRAD_WITH_HIP=ON -DRAD_GPU_TARGETS=%RAD_GPU_TARGETS% "-DCMAKE_HIP_COMPILER=%RAD_ROCM_F%/lib/llvm/bin/clang++.exe" "-DCMAKE_HIP_COMPILER_ROCM_ROOT=%RAD_ROCM_F%" "-DCMAKE_HIP_FLAGS=--rocm-path=%RAD_ROCM_F% --rocm-device-lib-path=%RAD_ROCM_F%/lib/llvm/amdgcn/bitcode"
cmake -G Ninja -S "%SRC%" -B "%BUILD%" -DCMAKE_BUILD_TYPE=Release -DRAD_BUILD_TESTS=OFF "-DCMAKE_C_COMPILER=%RAD_ROCM_F%/lib/llvm/bin/clang.exe" "-DCMAKE_CXX_COMPILER=%RAD_ROCM_F%/lib/llvm/bin/clang++.exe" "-DCMAKE_PREFIX_PATH=%RAD_ROCM_F%" %HIPARGS% %EXTRA% || exit /b 1
if not defined RAD_JOBS set "RAD_JOBS=12"
set "TGT="
if defined RAD_TARGETS set "TGT=--target %RAD_TARGETS%"
cmake --build "%BUILD%" -j %RAD_JOBS% %TGT% -- %RAD_NINJA_ARGS%
exit /b %errorlevel%
