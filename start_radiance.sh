#!/usr/bin/env bash
# Start the radiance server with a configuration file, from Git Bash on Windows. Stop with Ctrl+C.
#
#   ./start_radiance.sh CONFIG.yaml [radiance options]
#   ./start_radiance.sh win/qwen4-35b-a3b.radiance.yaml
#   ./start_radiance.sh my.yaml --check        validate the file, serve nothing
#
# The same as start_radiance.bat. radiance.exe needs two runtime libraries that are not part of
# Windows:
#
#   amdhip64_7.dll   the HIP runtime of the ROCm SDK the tree was built with (ROCm 10.x; a ROCm 6.x
#                    install has amdhip64_6.dll, which is a different library and does not do)
#   libomp.dll       LLVM's OpenMP runtime, for the host kernels
#
# Each is taken from the first place that has it:
#
#   1. beside radiance.exe
#   2. ROCM_ROOT, ROCM_PATH, HIP_PATH (the SDK root; its bin/ is used), LLVM_ROOT for libomp.dll.
#      Windows or POSIX spelling, either works.
#   3. a ROCm SDK installed as a Python package: .rocm-win in this folder (the layout
#      win/README.md describes), or rocm-sdk on PATH
#   4. PATH (for the HIP runtime that is usually the graphics driver's copy in System32),
#      $PROGRAMFILES/LLVM for libomp.dll
#
# RAD_BUILD names another build folder than build-win beside this file. The plugin home is found
# from where radiance.exe is; RADIANCE_HOME is not needed.
set -u
me=start_radiance.sh
here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

# A directory in POSIX spelling, whatever spelling it came in; empty stays empty.
posix() { [ -n "${1:-}" ] && cygpath -u "$1" 2>/dev/null || printf '%s' "${1:-}"; }
# The directory on PATH that holds file $1, or nothing.
on_path() {
    local d
    local IFS=:
    for d in $PATH; do [ -f "$d/$1" ] && { printf '%s' "$d"; return 0; }; done
    return 1
}

build="$(posix "${RAD_BUILD:-$here/build-win}")"
exe="$build/bin/radiance.exe"
if [ ! -f "$exe" ]; then
    echo "$me: $exe is missing. Build first (win\\build.cmd) or set RAD_BUILD." >&2
    exit 2
fi
if [ $# -lt 1 ]; then
    echo "usage: $me CONFIG.yaml [radiance options]" >&2
    echo "Configurations in win/:" >&2
    for f in "$here"/win/*.radiance.yaml; do [ -f "$f" ] && echo "  win/$(basename "$f")" >&2; done
    exit 2
fi
config="$1"
shift
if [ ! -f "$config" ]; then
    echo "$me: no such configuration file: $config" >&2
    exit 2
fi

# ---- the HIP runtime
# An SDK that is named or installed comes before whatever PATH has: the graphics driver puts an
# amdhip64_7.dll of its own into System32, which can be another build than the SDK's and is the
# last resort here.
hip_bin=""
if [ ! -f "$build/bin/amdhip64_7.dll" ]; then
    for root in "${ROCM_ROOT:-}" "${ROCM_PATH:-}" "${HIP_PATH:-}" "$here/.rocm-win/Lib/site-packages/_rocm_sdk_devel"; do
        r="$(posix "$root")"
        r="${r%/}"
        if [ -n "$r" ] && [ -f "$r/bin/amdhip64_7.dll" ]; then hip_bin="$r/bin"; break; fi
    done
    if [ -z "$hip_bin" ] && command -v rocm-sdk >/dev/null 2>&1; then
        r="$(posix "$(rocm-sdk path --root 2>/dev/null | tr -d '\r')")"
        [ -n "$r" ] && [ -f "$r/bin/amdhip64_7.dll" ] && hip_bin="$r/bin"
    fi
    if [ -n "$hip_bin" ]; then
        echo "$me: HIP runtime from $hip_bin" >&2
        PATH="$hip_bin:$PATH"
    elif d="$(on_path amdhip64_7.dll)"; then
        echo "$me: HIP runtime from PATH: $d/amdhip64_7.dll" >&2
    else
        echo "$me: amdhip64_7.dll (the ROCm 10 HIP runtime) was not found." >&2
        echo "Set ROCM_ROOT to the ROCm SDK whose bin/ holds it, or put that bin/ on PATH." >&2
        echo "A ROCm 6.x install does not have it. See win/README.md." >&2
        exit 2
    fi
fi

# ---- OpenMP
if [ ! -f "$build/bin/libomp.dll" ]; then
    omp_bin=""
    r="$(posix "${LLVM_ROOT:-}")"
    r="${r%/}"
    if [ -n "$r" ] && [ -f "$r/bin/libomp.dll" ]; then
        omp_bin="$r/bin"
    elif on_path libomp.dll >/dev/null; then
        :
    else
        r="$(posix "${PROGRAMFILES:-C:\\Program Files}")/LLVM"
        if [ -f "$r/bin/libomp.dll" ]; then
            omp_bin="$r/bin"
        else
            echo "$me: libomp.dll was not found." >&2
            echo "Install LLVM for Windows, or set LLVM_ROOT to an LLVM whose bin/ holds it." >&2
            exit 2
        fi
    fi
    [ -n "$omp_bin" ] && PATH="$omp_bin:$PATH"
fi
export PATH

exec "$exe" --config "$config" "$@"
