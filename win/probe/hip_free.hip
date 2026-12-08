// hip_free.hip -- does freeing pinned host memory that a kernel took as a pointer argument leave
// the runtime unable to submit later kernels?
#include <hip/hip_runtime.h>
#include <cstdio>
#include <cstring>

__global__ void k_copy_ptr(const unsigned* src, unsigned* dst, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) dst[i] = src[i] + 1u;
}
__global__ void k_copy_int(long long src, long long dst, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) ((unsigned*)dst)[i] = ((const unsigned*)src)[i] + 1u;
}

static bool run(hipStream_t s, const char* what, bool ptr, const unsigned* src, unsigned* dst) {
    if (ptr) hipLaunchKernelGGL(k_copy_ptr, dim3(1), dim3(256), 0, s, src, dst, 256);
    else hipLaunchKernelGGL(k_copy_int, dim3(1), dim3(256), 0, s, (long long)(uintptr_t)src, (long long)(uintptr_t)dst, 256);
    const hipError_t e = hipStreamSynchronize(s);
    if (e != hipSuccess) (void)hipGetLastError();
    std::printf("  %-64s %s%c", what, e == hipSuccess ? "ok" : hipGetErrorString(e), 10);
    return e == hipSuccess;
}

int main(int argc, char** argv) {
    const int mode = argc > 1 ? atoi(argv[1]) : 0;
    hipStream_t s = nullptr, s2 = nullptr;
    hipStreamCreate(&s);
    hipStreamCreate(&s2);
    unsigned *dev = nullptr, *pa = nullptr, *pb = nullptr;
    hipMalloc((void**)&dev, 4096);
    hipHostMalloc((void**)&pa, 1 << 20, hipHostMallocDefault);
    hipHostMalloc((void**)&pb, 1 << 20, hipHostMallocDefault);
    std::memset(pa, 1, 1 << 20);
    std::memset(pb, 2, 1 << 20);
    bool ok = true;
    std::printf("mode %d (%s)%c", mode, mode == 0 ? "pointer arguments" : "integer addresses", 10);
    ok &= run(s, "a kernel reads pinned A", mode == 0, pa, dev);
    (void)hipHostFree(pa);
    std::printf("  pinned A freed%c", 10);
    ok &= run(s, "the same stream: a kernel reads pinned B", mode == 0, pb, dev);
    ok &= run(s2, "another stream: a kernel reads pinned B", mode == 0, pb, dev);
    unsigned* pc = nullptr;
    hipHostMalloc((void**)&pc, 1 << 20, hipHostMallocDefault);
    std::memset(pc, 3, 1 << 20);
    ok &= run(s2, "another stream: a kernel reads a new pinned C", mode == 0, pc, dev);
    std::printf("%s%c", ok ? "all launched" : "KERNELS FAIL AFTER THE FREE", 10);
    return ok ? 0 : 1;
}
