# radiance on Windows

A native Windows 10/11 build for one AMD RDNA4 card, without Docker or WSL. It serves
Qwen4-35B-A3B on a Radeon AI PRO R9700; nothing else has been run on it.

## What you need

- Visual Studio 2022 with the C++ workload (the MSVC libraries and the Windows SDK).
- CMake 3.21 or later and Ninja.
- A ROCm SDK for Windows whose clang can build the tree. Validated: ROCm 10.2.0a20260930 (AMD clang
  24), installed as a Python package:

  ```
  uv venv --python 3.12 .rocm-win
  uv pip install --python .rocm-win\Scripts\python.exe --index-url https://nightly.repo.amd.com/rocm/whl-next/ "rocm[libraries,devel,device-gfx1201]==10.2.0a20260930"
  .rocm-win\Scripts\rocm-sdk.exe init
  ```

  `RAD_ROCM_ROOT` names its `_rocm_sdk_devel` directory. The default is the SDK of a
  `Strata-Qwen4-35B-A3B` checkout beside this one.
- An LLVM release for Windows under `C:\Program Files\LLVM` (`RAD_LLVM_ROOT`) for OpenMP: the ROCm
  SDK's clang ships no `libomp`. Without it the host kernels run single-threaded.
- Python 3 on `PATH` (a build step lists the host's C ABI).

## Build

```
win\build.cmd              the HIP build for gfx1201, in build-win\
win\build.cmd --no-hip     host (CPU) backend only, in build-win-host\
```

`RAD_GPU_TARGETS` names other architectures, `RAD_JOBS` the parallel jobs (12), `RAD_TARGETS` the
targets to build. Temporary files go to `build-win\tmp`, not to `%TEMP%`. A full build takes
about half an hour: two DeepSeek kernel files of libr4d take fifteen minutes each.

Tests are not built (`-DRAD_BUILD_TESTS=OFF`): they use fork, sockets and `/proc`, and have not
been ported.

## Run Qwen4-35B-A3B

The container is
[davetha/Qwen4-35B-A3B-Radiance-IQ4R-V4](https://huggingface.co/davetha/Qwen4-35B-A3B-Radiance-IQ4R-V4)
(42.7 GB; sha256 `3e76979973a51a92...`). Give radiance a local path: fetching by repo id runs a
shell script and is not available here.

```
win\radiance.cmd --config win\qwen4-35b-a3b.radiance.yaml
```

`radiance.cmd` puts the HIP runtime and `libomp.dll` on `PATH`; any other tool of `build-win\bin`
is named first (`win\radiance.cmd rad-info model.rad`). The plugin home is found from where the
executable is, so `RADIANCE_HOME` is not needed. A list of homes is separated by `;`.

The server listens on `http://127.0.0.1:8060` with the OpenAI and Anthropic APIs and the
dashboard. The model needs about 18.7 GiB of the card and 21 GiB of pinned host RAM (the n-gram
table and the token embedding).

Measured on 2026-12-08: Radeon AI PRO R9700 32 GB, Ryzen 9 3950X, 64 GB RAM, Windows 10, driver
32.0.31019.2002, `tp: 1`, int8 KV, two MTP drafts, single requests.

| | |
|---|---|
| Load | 34 s, the container read at 2.8 GB/s |
| Decode, greedy | 207 tok/s (150 tokens, 95 of 108 drafts accepted) |
| Decode, temperature 0.6 | 141 tok/s (837 tokens, 388 of 896 drafts accepted) |
| Decode, greedy, no speculation | 110 tok/s |
| Prefill | 8,863 tok/s over an 11,128-token prompt |

A tool call, streaming, reasoning, a needle in the 11,128-token prompt and a prefix-cache hit
(10,240 of 11,128 tokens) all answered correctly. `rad-kbench` against `kernels_moe.rkb` passes
1,863 of 1,863 checks. Against `data\fixtures\qwen3.8-next-flash-iqr-v4_kvi8.rkb` 67 of 2,613
fail; the reference library fails the same cases against the recording, so that is the recording
and this platform's math library, not the device kernels.

## What differs from Linux

- **The device backend** (`core/device/hipstream.cpp`). Linux writes AQL packets into HSA queues
  through the amdgpu driver's interface, which Windows does not have. Here streams and events are
  HIP's, and plugins launch through the HIP runtime they link. Every copy and fill runs with its
  stream drained before and after; the file's head says why. Absent: recorded passes, elastic
  memory and parking (so no model swapping under memory pressure), the DMA lane, the expert
  prefetch, chained launches. Only `tp: 1` has run.
- **`long` is `long long`** throughout (`win/fix_long.py`). The tree holds sizes, offsets and
  addresses in `long`, which is 32 bits on Windows. The rewrite is mechanical and still correct on
  Linux; run the script again after merging upstream changes:

  ```
  python win\fix_long.py abi arch core kernelcommon libavx libgeneric libquant libr4d libref plugin tools tests libhalo libr3d libv20 libcdna libr2d
  ```

  Never over `win\`. A line marked `fix_long: keep` is left alone.
- **POSIX** comes from `win/compat` (`rad_win32.h`, force-included). Files are opened buffered
  (`O_DIRECT` is 0), `fork` fails, Linux system calls and `/proc` are compiled out at their sites.
- **Plugins are DLLs.** They export every symbol, and import the engine's C ABI from the
  executable that loaded them through a delay-load (`win/RadWindows.cmake`).
- **Aligned memory** is freed with `rad_aligned_free` (`abi/rad_port.h`): the CRT's `free` cannot.
- Not built: media decoding (no FFmpeg, so no image, video or audio input: the vision tower is not
  loaded), `r4d_selftest`, the test suite.

## Probes

`win/probe` holds small HIP programs that measure what the runtime does, each with a
`build_*.cmd` that builds and runs it: `hip_probe` (addresses as integers, pinned memory in
kernels, events, launch cost), `hip_order` (the order of kernels, copies and events on a stream),
`hip_blit` (the engine's copy kernels), `hip_pin`, `hip_free`, `hip_rmw`.

## Open

- Copies as kernels, as on Linux, instead of drained runtime copies: the first ranged upload on
  the compute stream is refused at submission and the display driver resets. See
  `core/device/hipstream.cpp`.
- Why plain `hipMemcpyAsync` uploads lose their place among the engine's kernels, when the same
  sequences keep it in `win/probe/hip_order.hip`.
- A kernel that runs longer than two seconds resets the display driver (Windows' TDR). None of
  the kernels Qwen4 uses does.
