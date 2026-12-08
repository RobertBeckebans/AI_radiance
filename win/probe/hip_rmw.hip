// hip_rmw.hip -- a small hipMemcpyAsync into the interior of a device buffer, issued while a kernel
// that writes elsewhere in the same buffer is still queued: does the copy leave the kernel's
// bytes alone?
//
// The kernel takes the buffer's address as an integer, as radiance's kernels do, so the runtime
// cannot tell which memory it writes.
#include <hip/hip_runtime.h>
#include <cstdio>
#include <cstring>
#include <vector>

__global__ void k_slow_write(long long addr, int first, int n, unsigned v, int iters) {
    unsigned x = threadIdx.x + 1u;
    for (int i = 0; i < iters; ++i) x = x * 1664525u + 1013904223u;
    unsigned* p = (unsigned*)addr;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) p[first + i] = v + (x & 0u);
}

static int run(const char* what, size_t buf_bytes, size_t copy_off, size_t copy_bytes, bool pinned_src, int iters,
               int kernels_before) {
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned char *dev = nullptr, *hp = nullptr;
    hipMalloc((void**)&dev, buf_bytes);
    hipHostMalloc((void**)&hp, 1 << 20, hipHostMallocDefault);
    unsigned char* hg = (unsigned char*)malloc(1 << 20);
    std::memset(hp, 0xee, 1 << 20);
    std::memset(hg, 0xee, 1 << 20);
    std::vector<unsigned> back(buf_bytes / 4);
    int lost = 0, copy_missing = 0;
    for (int rep = 0; rep < 100; ++rep) {
        (void)hipMemset(dev, 0, buf_bytes);
        const unsigned v = 1000u + (unsigned)rep;
        for (int k = 0; k < kernels_before; ++k)
            hipLaunchKernelGGL(k_slow_write, dim3(4), dim3(256), 0, s, (long long)(uintptr_t)dev, 256 * k, 1024, v, iters);
        (void)hipMemcpyAsync(dev + copy_off, pinned_src ? hp : hg, copy_bytes, hipMemcpyDefault, s);
        (void)hipStreamSynchronize(s);
        (void)hipMemcpy(back.data(), dev, buf_bytes, hipMemcpyDeviceToHost);
        bool ok = true;
        for (int i = 0; i < 1024 && ok; ++i) ok = back[256 * (kernels_before - 1) + i] == v;
        if (!ok) ++lost;
        if (((const unsigned char*)back.data())[copy_off] != 0xee) ++copy_missing;
    }
    std::printf("%-70s kernel's bytes lost %3d/100, copy missing %3d/100%c", what, lost, copy_missing, 10);
    return lost + copy_missing;
}

int main() {
    int bad = 0;
    bad += run("4 B pinned -> device, 280 KiB into a 320 KiB buffer", 320 << 10, 0x46400, 4, true, 200000, 1);
    bad += run("4 B pinned -> device, same, behind 6 queued kernels", 320 << 10, 0x46400, 4, true, 50000, 6);
    bad += run("123392 B pinned -> device at 64 KiB, kernel writes below", 320 << 10, 0x10000, 123392, true, 200000, 1);
    bad += run("288 B pinned -> device, same buffer", 320 << 10, 0x46400, 288, true, 200000, 1);
    bad += run("4 B pageable -> device, same buffer", 320 << 10, 0x46400, 4, false, 200000, 1);
    bad += run("4 B pinned -> device, 4 MiB into a 64 MiB buffer", 64 << 20, 4 << 20, 4, true, 200000, 1);
    std::printf("%s%c", bad ? "A COPY INTO A DEVICE BUFFER CAN UNDO A QUEUED KERNEL'S WRITES" : "copies leave kernels' bytes alone", 10);
    return bad ? 1 : 0;
}
