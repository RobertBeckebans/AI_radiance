# RadWindows.cmake -- what a Windows build needs beyond the tree's own rules. Included by the
# top-level CMakeLists.txt after vendor/ (which carries its own Windows support and must not see
# the POSIX shim) and before every first-party directory.
#
# Three things differ from Linux:
#
#   1. POSIX. win/compat supplies the calls the tree uses (rad_win32.h, force-included).
#   2. Plugins binding back to the host. A .so resolves the engine's C ABI against whichever
#      executable loaded it; a DLL names its exporter at link time. So every plugin host exports
#      the C ABI (rad_export_host_abi), and plugins import it from the placeholder module
#      "radhost.exe" as a delay-load, which rad_win32_delayhook.c resolves to the running
#      executable at the first call.
#   3. Plugins exporting their entry points. A .so exports everything; a DLL nothing. Plugins are
#      built with WINDOWS_EXPORT_ALL_SYMBOLS.

set(RAD_WIN_DIR ${CMAKE_CURRENT_LIST_DIR})

add_library(rad_win32 STATIC ${RAD_WIN_DIR}/compat/rad_win32.c)
target_include_directories(rad_win32 PUBLIC ${RAD_WIN_DIR}/compat/include)
target_compile_options(rad_win32 PRIVATE -w)
target_link_libraries(rad_win32 PUBLIC psapi synchronization)

# vendor/ stays outside the shim, apart from the one POSIX time call its jinja runtime makes.
target_compile_options(rad_vendor_llama PRIVATE "SHELL:-include ${RAD_WIN_DIR}/compat/rad_vendor_time.h")

include_directories(BEFORE ${RAD_WIN_DIR}/compat/include)
add_compile_options(-include rad_win32.h
                    -Wno-unused-function -Wno-unknown-pragmas -Wno-deprecated-declarations
                    -Wno-microsoft-cast -Wno-nonportable-include-path)
link_libraries(rad_win32)

# compiler-rt's builtins: 128-bit division and the CPU model behind __builtin_cpu_supports. The
# GNU-style driver does not add them for an MSVC target.
execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-resource-dir
                OUTPUT_VARIABLE _rad_clang_res OUTPUT_STRIP_TRAILING_WHITESPACE)
file(TO_CMAKE_PATH "${_rad_clang_res}" _rad_clang_res)
find_library(RAD_CLANG_BUILTINS clang_rt.builtins-x86_64
             HINTS "${_rad_clang_res}/lib/windows" "${_rad_clang_res}/lib/x86_64-pc-windows-msvc"
             NO_DEFAULT_PATH REQUIRED)
link_libraries(${RAD_CLANG_BUILTINS})

# ---------------------------------------------------------------- OpenMP
# The ROCm SDK's clang ships no OpenMP runtime; an LLVM release for Windows does (libomp.lib,
# libomp.dll, omp.h), and the kmpc ABI is stable across them. Only omp.h is taken from its
# resource directory: the rest of that directory belongs to another clang.
if(NOT DEFINED RAD_LLVM_ROOT)
  set(RAD_LLVM_ROOT "C:/Program Files/LLVM")
endif()
file(GLOB _rad_omp_h "${RAD_LLVM_ROOT}/lib/clang/*/include/omp.h")
if(_rad_omp_h AND EXISTS "${RAD_LLVM_ROOT}/lib/libomp.lib")
  list(GET _rad_omp_h 0 _rad_omp_h)
  configure_file(${_rad_omp_h} ${CMAKE_BINARY_DIR}/omp/omp.h COPYONLY)
  foreach(lang C CXX)
    set(OpenMP_${lang}_FLAGS "-fopenmp=libomp -I${CMAKE_BINARY_DIR}/omp" CACHE STRING "" FORCE)
    set(OpenMP_${lang}_LIB_NAMES "libomp" CACHE STRING "" FORCE)
  endforeach()
  set(OpenMP_libomp_LIBRARY "${RAD_LLVM_ROOT}/lib/libomp.lib" CACHE FILEPATH "" FORCE)
  set(RAD_OMP_DLL "${RAD_LLVM_ROOT}/bin/libomp.dll")
  message(STATUS "radiance: OpenMP from ${RAD_LLVM_ROOT}")
else()
  message(STATUS "radiance: no libomp under ${RAD_LLVM_ROOT} (RAD_LLVM_ROOT) -- host kernels run single-threaded")
endif()

# ---------------------------------------------------------------- the host's C ABI
# radhost.def lists every C-linkage function the core defines; one import library made from it
# serves all plugins. Generated from the built archive, so it cannot drift from the sources.
find_program(RAD_LLVM_NM llvm-nm HINTS ENV ROCM_PATH PATH_SUFFIXES lib/llvm/bin REQUIRED)
find_program(RAD_LLVM_DLLTOOL llvm-dlltool HINTS ENV ROCM_PATH PATH_SUFFIXES lib/llvm/bin REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(RAD_HOST_DEF ${CMAKE_BINARY_DIR}/radhost.def)
set(RAD_HOST_LIB ${CMAKE_BINARY_DIR}/radhost.lib)

function(rad_win_host_abi)
  add_custom_command(
    OUTPUT ${RAD_HOST_DEF} ${RAD_HOST_LIB}
    COMMAND ${Python3_EXECUTABLE} ${RAD_WIN_DIR}/gen_hostdef.py --nm ${RAD_LLVM_NM}
            --out ${RAD_HOST_DEF} $<TARGET_FILE:rad_core>
    COMMAND ${RAD_LLVM_DLLTOOL} -m i386:x86-64 -d ${RAD_HOST_DEF} -D radhost.exe -l ${RAD_HOST_LIB}
    DEPENDS rad_core ${RAD_WIN_DIR}/gen_hostdef.py
    COMMENT "radhost.def: the host C ABI plugins import"
    VERBATIM)
  add_custom_target(rad_host_abi DEPENDS ${RAD_HOST_DEF} ${RAD_HOST_LIB})
  add_library(rad_host_import INTERFACE)
  add_dependencies(rad_host_import rad_host_abi)
  target_link_libraries(rad_host_import INTERFACE ${RAD_HOST_LIB} delayimp)
  target_link_options(rad_host_import INTERFACE "LINKER:/DELAYLOAD:radhost.exe")
  target_sources(rad_host_import INTERFACE ${RAD_WIN_DIR}/compat/rad_win32_delayhook.c)
endfunction()

# An executable that loads plugins: it exports the C ABI by name.
function(rad_export_host_abi tgt)
  add_dependencies(${tgt} rad_host_abi)
  target_link_options(${tgt} PRIVATE "LINKER:/DEF:${RAD_HOST_DEF}")
  set_property(TARGET ${tgt} APPEND PROPERTY LINK_DEPENDS ${RAD_HOST_DEF})
endfunction()
