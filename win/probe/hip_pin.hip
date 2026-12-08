// hip_pin.hip -- how much pinned host memory can kernels reach, and does one large allocation
// change what a later small one is?
#include <hip/hip_runtime.h>
#include <cstdio>
#include <cstring>
#include <vector>

__global__ void k_sum_int(long long addr, long long out, int n) {
    const unsigned* p = (const unsigned*)addr;
    unsigned* o = (unsigned*)out;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) o[i] = p[i] + 1u;
}

__global__ void k_copy_ptr(const unsigned* src, unsigned* dst, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) dst[i] = src[i] + 1u;
}
// The same read through pointer arguments, which the runtime resolves to its memory objects.
static bool reach_ptr(hipStream_t s, const void* src, unsigned* dev, const char* what) {
    hipLaunchKernelGGL(k_copy_ptr, dim3(1), dim3(256), 0, s, (const unsigned*)src, dev, 256);
    const hipError_t e = hipStreamSynchronize(s);
    if (e != hipSuccess) (void)hipGetLastError();
    std::printf("  %-52s %s%c", what, e == hipSuccess ? "launched and ran" : hipGetErrorString(e), 10);
    return e == hipSuccess;
}

static bool reach(hipStream_t s, const void* host, unsigned* dev, const char* what) {
    (void)hipMemset(dev, 0, 1024);
    hipLaunchKernelGGL(k_sum_int, dim3(1), dim3(256), 0, s, (long long)(uintptr_t)host, (long long)(uintptr_t)dev, 256);
    const hipError_t e = hipStreamSynchronize(s);
    unsigned got[256] = {};
    bool ok = e == hipSuccess;
    if (ok) {
        (void)hipMemcpy(got, dev, 1024, hipMemcpyDeviceToHost);
        for (int i = 0; i < 256 && ok; ++i) ok = got[i] == ((const unsigned*)host)[i] + 1u;
    } else {
        (void)hipGetLastError();
    }
    std::printf("  %-52s %s\n", what, ok ? "reached" : e != hipSuccess ? hipGetErrorString(e) : "WRONG DATA");
    return ok;
}

int main(int argc, char** argv) {
    const size_t big_gib = argc > 1 ? (size_t)atoi(argv[1]) : 20;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned* dev = nullptr;
    hipMalloc((void**)&dev, 4096);
    unsigned* small0 = nullptr;
    hipHostMalloc((void**)&small0, 5u << 20, hipHostMallocDefault);
    for (int i = 0; i < 1024; ++i) small0[i] = 1000u + i;
    std::printf("a 5 MiB pinned allocation at %p, before anything large:\n", (void*)small0);
    bool ok = reach(s, small0, dev, "its start");
    ok &= reach(s, (char*)small0 + (4u << 20), dev, "4 MiB in");

    unsigned char* big = nullptr;
    const hipError_t e = hipHostMalloc((void**)&big, big_gib << 30, hipHostMallocDefault);
    std::printf("a %zu GiB pinned allocation: %s, at %p\n", big_gib, hipGetErrorString(e), (void*)big);
    if (e == hipSuccess) {
        for (size_t g = 0; g < big_gib; g += (big_gib > 8 ? 4 : 1)) {
            unsigned* p = (unsigned*)(big + (g << 30));
            for (int i = 0; i < 256; ++i) p[i] = (unsigned)(g * 100 + i);
            char what[64];
            std::snprintf(what, sizeof what, "%zu GiB in", g);
            ok &= reach(s, p, dev, what);
        }
        unsigned* last = (unsigned*)(big + (big_gib << 30) - 4096);
        for (int i = 0; i < 256; ++i) last[i] = 7u + i;
        ok &= reach(s, last, dev, "its last page");
    }
    unsigned* dev2 = nullptr;
    hipMalloc((void**)&dev2, 4096);
    std::printf("kernels with pointer arguments, with the large allocation live:%c", 10);
    ok &= reach_ptr(s, dev2, dev, "device <- device");
    ok &= reach_ptr(s, small0, dev, "device <- the first small pinned one");
    if (big) ok &= reach_ptr(s, big + (1u << 20), dev, "device <- the large pinned one");
    unsigned* small1 = nullptr;
    hipHostMalloc((void**)&small1, 5u << 20, hipHostMallocDefault);
    for (int i = 0; i < 1024; ++i) small1[i] = 5000u + i;
    std::printf("a 5 MiB pinned allocation at %p, after it:\n", (void*)small1);
    ok &= reach(s, small1, dev, "its start");
    ok &= reach(s, (char*)small1 + (4u << 20), dev, "4 MiB in");
    ok &= reach(s, small0, dev, "the first small one again");
    std::printf("%s\n", ok ? "all reached" : "SOME PINNED MEMORY IS OUT OF THE KERNELS' REACH");
    return ok ? 0 : 1;
}
