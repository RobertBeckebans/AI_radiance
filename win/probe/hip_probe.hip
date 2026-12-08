// hip_probe.hip -- what the Windows HIP runtime does with the things radiance's kernels assume.
//
//   1. a device address passed to a kernel as an integer argument
//   2. pinned host memory (hipHostMalloc) read and written by a kernel, passed as a pointer
//   3. the same, passed as an integer
//   4. addresses stored in a device-memory table and followed by the kernel
//   5. an event recorded on one stream and waited on by another
//   6. what a launch and a small copy cost
#include <hip/hip_runtime.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

__global__ void k_store_int(long long addr, int n, unsigned v) {
    unsigned* p = (unsigned*)addr;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) p[i] = v + (unsigned)i;
}
__global__ void k_copy_ptr(const unsigned* src, unsigned* dst, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) dst[i] = src[i] * 3u + 1u;
}
__global__ void k_follow(const long long* table, int n) {
    const unsigned* src = (const unsigned*)table[0];
    unsigned* dst = (unsigned*)table[1];
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) dst[i] = src[i] ^ 0xa5a5a5a5u;
}
__global__ void k_tiny(unsigned* p) { if (threadIdx.x == 0 && blockIdx.x == 0) p[0] += 1u; }
__global__ void k_slow(unsigned* p, int iters) {
    unsigned x = threadIdx.x;
    for (int i = 0; i < iters; ++i) x = x * 1664525u + 1013904223u;
    if (threadIdx.x == 0 && blockIdx.x == 0) p[0] = x | 1u;
}

#define CHECK(call) do { hipError_t e_ = (call); if (e_ != hipSuccess) { \
    std::printf("  FAIL %s -> %s\n", #call, hipGetErrorString(e_)); (void)hipGetLastError(); ok = false; } } while (0)

static double now_us() {
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main() {
    int n_dev = 0;
    if (hipGetDeviceCount(&n_dev) != hipSuccess || n_dev <= 0) { std::printf("no HIP device\n"); return 2; }
    hipDeviceProp_t prop{};
    hipGetDeviceProperties(&prop, 0);
    int ver = 0;
    hipRuntimeGetVersion(&ver);
    size_t fr = 0, tot = 0;
    hipMemGetInfo(&fr, &tot);
    std::printf("device 0: %s [%s], HIP %d, VRAM %.1f / %.1f GiB free\n", prop.name, prop.gcnArchName, ver,
                fr / 1073741824.0, tot / 1073741824.0);
    const int N = 4096;
    hipStream_t s1 = nullptr, s2 = nullptr;
    hipStreamCreate(&s1);
    hipStreamCreate(&s2);
    unsigned *d0 = nullptr, *d1 = nullptr, *h0 = nullptr, *h1 = nullptr;
    long long* dtab = nullptr;
    hipMalloc((void**)&d0, N * 4);
    hipMalloc((void**)&d1, N * 4);
    hipMalloc((void**)&dtab, 64);
    std::vector<unsigned> back(N);
    int fails = 0;

    {   // 1
        bool ok = true;
        CHECK(hipMemsetAsync(d0, 0, N * 4, s1));
        hipLaunchKernelGGL(k_store_int, dim3(N / 256), dim3(256), 0, s1, (long long)(uintptr_t)d0, N, 1000u);
        CHECK(hipMemcpyAsync(back.data(), d0, N * 4, hipMemcpyDeviceToHost, s1));
        CHECK(hipStreamSynchronize(s1));
        for (int i = 0; i < N && ok; ++i) if (back[i] != 1000u + (unsigned)i) ok = false;
        std::printf("1 device address as an integer argument: %s (d0=%p)\n", ok ? "ok" : "WRONG", (void*)d0);
        fails += !ok;
    }
    {   // 2, 3
        bool ok = true;
        hipError_t e = hipHostMalloc((void**)&h0, N * 4, hipHostMallocDefault);
        hipError_t e2 = hipHostMalloc((void**)&h1, N * 4, hipHostMallocDefault);
        std::printf("  hipHostMalloc -> %s, %s (h0=%p)\n", hipGetErrorString(e), hipGetErrorString(e2), (void*)h0);
        hipPointerAttribute_t a{};
        if (hipPointerGetAttributes(&a, h0) == hipSuccess)
            std::printf("  attributes: type %d, device %p, host %p\n", (int)a.type, a.devicePointer, a.hostPointer);
        else (void)hipGetLastError();
        for (int i = 0; i < N; ++i) { h0[i] = (unsigned)i; h1[i] = 0; }
        hipLaunchKernelGGL(k_copy_ptr, dim3(N / 256), dim3(256), 0, s1, (const unsigned*)h0, h1, N);
        CHECK(hipStreamSynchronize(s1));
        hipError_t le = hipGetLastError();
        for (int i = 0; i < N && ok; ++i) if (h1[i] != (unsigned)i * 3u + 1u) ok = false;
        std::printf("2 pinned host memory through pointer arguments: %s (last error %s)\n", ok ? "ok" : "WRONG",
                    hipGetErrorString(le));
        fails += !ok;
        ok = true;
        hipLaunchKernelGGL(k_store_int, dim3(N / 256), dim3(256), 0, s1, (long long)(uintptr_t)h1, N, 77u);
        CHECK(hipStreamSynchronize(s1));
        for (int i = 0; i < N && ok; ++i) if (h1[i] != 77u + (unsigned)i) ok = false;
        std::printf("3 pinned host memory as an integer argument: %s\n", ok ? "ok" : "WRONG");
        fails += !ok;
    }
    {   // 4
        bool ok = true;
        long long tab[2] = { (long long)(uintptr_t)d0, (long long)(uintptr_t)d1 };
        CHECK(hipMemcpyAsync(dtab, tab, sizeof tab, hipMemcpyHostToDevice, s1));
        hipLaunchKernelGGL(k_follow, dim3(N / 256), dim3(256), 0, s1, (const long long*)dtab, N);
        CHECK(hipMemcpyAsync(back.data(), d1, N * 4, hipMemcpyDeviceToHost, s1));
        CHECK(hipStreamSynchronize(s1));
        for (int i = 0; i < N && ok; ++i) if (back[i] != ((1000u + (unsigned)i) ^ 0xa5a5a5a5u)) ok = false;
        std::printf("4 device addresses followed out of a device table: %s\n", ok ? "ok" : "WRONG");
        fails += !ok;
        ok = true;
        long long tab2[2] = { (long long)(uintptr_t)h0, (long long)(uintptr_t)d1 };
        for (int i = 0; i < N; ++i) h0[i] = (unsigned)(i * 7);
        CHECK(hipMemcpyAsync(dtab, tab2, sizeof tab2, hipMemcpyHostToDevice, s1));
        hipLaunchKernelGGL(k_follow, dim3(N / 256), dim3(256), 0, s1, (const long long*)dtab, N);
        CHECK(hipMemcpyAsync(back.data(), d1, N * 4, hipMemcpyDeviceToHost, s1));
        CHECK(hipStreamSynchronize(s1));
        for (int i = 0; i < N && ok; ++i) if (back[i] != ((unsigned)(i * 7) ^ 0xa5a5a5a5u)) ok = false;
        std::printf("4b pinned host address followed out of a device table: %s\n", ok ? "ok" : "WRONG");
        fails += !ok;
    }
    {   // 5
        bool ok = true;
        hipEvent_t ev = nullptr;
        CHECK(hipEventCreate(&ev));
        CHECK(hipMemsetAsync(d0, 0, 64, s1));
        hipLaunchKernelGGL(k_slow, dim3(1), dim3(64), 0, s1, d0, 20000000);
        CHECK(hipEventRecord(ev, s1));
        hipError_t q = hipEventQuery(ev);
        (void)hipGetLastError();
        CHECK(hipStreamWaitEvent(s2, ev, 0));
        hipLaunchKernelGGL(k_copy_ptr, dim3(1), dim3(64), 0, s2, (const unsigned*)d0, d1, 1);
        CHECK(hipMemcpyAsync(back.data(), d1, 4, hipMemcpyDeviceToHost, s2));
        CHECK(hipStreamSynchronize(s2));
        CHECK(hipStreamSynchronize(s1));
        unsigned src = 0;
        hipMemcpy(&src, d0, 4, hipMemcpyDeviceToHost);
        ok = ok && src != 0 && back[0] == src * 3u + 1u;
        std::printf("5 a stream waiting on another stream's event: %s (query right after record: %s)\n",
                    ok ? "ok" : "WRONG", q == hipSuccess ? "done" : hipGetErrorName(q));
        fails += !ok;
        hipEventDestroy(ev);
    }
    {   // 6
        hipMemsetAsync(d0, 0, 64, s1);
        hipStreamSynchronize(s1);
        const int R = 2000;
        double t0 = now_us();
        for (int i = 0; i < R; ++i) hipLaunchKernelGGL(k_tiny, dim3(1), dim3(64), 0, s1, d0);
        double t1 = now_us();
        hipStreamSynchronize(s1);
        double t2 = now_us();
        unsigned v = 0;
        hipMemcpy(&v, d0, 4, hipMemcpyDeviceToHost);
        std::printf("6 %d tiny launches: %.1f us each to issue, %.1f us each end to end (counted %u)\n", R,
                    (t1 - t0) / R, (t2 - t0) / R, v);
        if (h0) {
            t0 = now_us();
            for (int i = 0; i < R; ++i) hipMemcpyAsync(d1, h0, 2048, hipMemcpyHostToDevice, s1);
            t1 = now_us();
            hipStreamSynchronize(s1);
            t2 = now_us();
            std::printf("  %d 2 KB copies from pinned memory: %.1f us each to issue, %.1f us each end to end\n", R,
                        (t1 - t0) / R, (t2 - t0) / R);
        }
        t0 = now_us();
        for (int i = 0; i < 200; ++i) {
            hipLaunchKernelGGL(k_tiny, dim3(1), dim3(64), 0, s1, d0);
            hipStreamSynchronize(s1);
        }
        t1 = now_us();
        std::printf("  launch + synchronize: %.1f us each\n", (t1 - t0) / 200);
    }
    std::printf("%s\n", fails ? "SOME CHECKS FAILED" : "all checks passed");
    return fails ? 1 : 0;
}
