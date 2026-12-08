// hip_order.hip -- does an event recorded behind a copy complete only after the copy has run?
//
// The engine reuses a pinned staging span once the event recorded behind its upload has completed,
// and reads a pinned readback once the event behind the device-to-host copy has. Both need the
// event to cover the copy issued before it on the same stream.
#include <hip/hip_runtime.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

__global__ void k_slow_fill(unsigned* p, int n, unsigned v, int iters) {
    unsigned x = threadIdx.x + 1u;
    for (int i = 0; i < iters; ++i) x = x * 1664525u + 1013904223u;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) p[i] = v + (x & 0u);
}

static int run(const char* what, hipMemcpyKind kind, bool pinned, int n_copies) {
    const int N = 1 << 16;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *d0 = nullptr, *d1 = nullptr, *h = nullptr;
    hipMalloc((void**)&d0, N * 4);
    hipMalloc((void**)&d1, N * 4);
    if (pinned) hipHostMalloc((void**)&h, N * 4, hipHostMallocDefault);
    else h = (unsigned*)malloc(N * 4);
    hipEvent_t ev = nullptr;
    hipEventCreate(&ev);
    int late_up = 0, early_down = 0;
    for (int rep = 0; rep < 40; ++rep) {
        // upload: the event must not complete before the copy has read the source
        for (int i = 0; i < N; ++i) h[i] = 100u + (unsigned)rep;
        hipLaunchKernelGGL(k_slow_fill, dim3(N / 256), dim3(256), 0, s, d0, N, 1u, 300000);
        for (int c = 0; c < n_copies; ++c) (void)hipMemcpyAsync(d1, h, N * 4, kind, s);
        (void)hipEventRecord(ev, s);
        (void)hipEventSynchronize(ev);
        for (int i = 0; i < N; ++i) h[i] = 7u;                 // reuse the span, as the ring does
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        (void)hipStreamSynchronize(s);
        unsigned got[4] = {};
        (void)hipMemcpy(got, d1 + N - 4, 16, hipMemcpyDeviceToHost);
        if (got[3] != 100u + (unsigned)rep) ++late_up;

        // readback: the destination must hold the bytes when the event has completed
        for (int i = 0; i < N; ++i) h[i] = 0u;
        hipLaunchKernelGGL(k_slow_fill, dim3(N / 256), dim3(256), 0, s, d0, N, 500u + (unsigned)rep, 300000);
        for (int c = 0; c < n_copies; ++c) (void)hipMemcpyAsync(h, d0, N * 4, hipMemcpyDefault, s);
        (void)hipEventRecord(ev, s);
        (void)hipEventSynchronize(ev);
        if (h[N - 1] != 500u + (unsigned)rep || h[0] != 500u + (unsigned)rep) ++early_down;
        (void)hipStreamSynchronize(s);
    }
    std::printf("%-44s upload ran after its event %2d/40, readback missing at its event %2d/40\n", what, late_up,
                early_down);
    return late_up + early_down;
}


// A kernel that writes pinned host memory directly, an event behind it, and the host reading the
// memory once the event has completed (by a blocking wait, or by polling the query).
static int kernel_to_pinned(const char* what, bool poll, bool second_stream) {
    const int N = 1 << 16;
    hipStream_t s = nullptr, s2 = nullptr;
    hipStreamCreate(&s);
    hipStreamCreate(&s2);
    unsigned *h = nullptr, *d = nullptr;
    hipHostMalloc((void**)&h, N * 4, hipHostMallocDefault);
    hipMalloc((void**)&d, N * 4);
    hipEvent_t ev = nullptr;
    hipEventCreate(&ev);
    int missing = 0;
    for (int rep = 0; rep < 60; ++rep) {
        for (int i = 0; i < N; ++i) h[i] = 0u;
        hipLaunchKernelGGL(k_slow_fill, dim3(N / 256), dim3(256), 0, s, h, N, 900u + (unsigned)rep, 300000);
        (void)hipEventRecord(ev, s);
        if (second_stream) {
            // keep the first stream busy behind the record, as the next step's kernels do
            hipLaunchKernelGGL(k_slow_fill, dim3(N / 256), dim3(256), 0, s, d, N, 1u, 300000);
        }
        if (poll) {
            while (hipEventQuery(ev) != hipSuccess) { (void)hipGetLastError(); }
        } else {
            (void)hipEventSynchronize(ev);
        }
        if (h[0] != 900u + (unsigned)rep || h[N - 1] != 900u + (unsigned)rep) ++missing;
        (void)hipStreamSynchronize(s);
    }
    std::printf("%-58s host read missed the kernel's writes %2d/60\n", what, missing);
    return missing;
}


__global__ void k_fill(unsigned* p, int n, unsigned v) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) p[i] = v;
}

// A copy out of a device buffer, then a kernel that overwrites that buffer: the copy must have
// taken the bytes from before the kernel.
static int copy_then_overwrite(const char* what, int dst_kind, bool slow_first, int n_bytes) {
    const int N = 1 << 16;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *d0 = nullptr, *d1 = nullptr, *hp = nullptr;
    hipMalloc((void**)&d0, N * 4);
    hipMalloc((void**)&d1, N * 4);
    hipHostMalloc((void**)&hp, N * 4, hipHostMallocDefault);
    unsigned* hg = (unsigned*)malloc(N * 4);
    unsigned* dst = dst_kind == 0 ? hp : dst_kind == 1 ? hg : d1;
    hipEvent_t ev = nullptr;
    hipEventCreate(&ev);
    int wrong = 0;
    const int n = n_bytes / 4;
    for (int rep = 0; rep < 200; ++rep) {
        const unsigned A = 1000u + (unsigned)rep, B = 5u;
        if (slow_first) hipLaunchKernelGGL(k_slow_fill, dim3(N / 256), dim3(256), 0, s, d0, N, A, 100000);
        else hipLaunchKernelGGL(k_fill, dim3(N / 256), dim3(256), 0, s, d0, N, A);
        (void)hipMemcpyAsync(dst, d0, (size_t)n_bytes, hipMemcpyDefault, s);
        (void)hipEventRecord(ev, s);
        hipLaunchKernelGGL(k_fill, dim3(N / 256), dim3(256), 0, s, d0, N, B);
        (void)hipEventSynchronize(ev);
        unsigned got = 0;
        if (dst_kind == 2) { (void)hipStreamSynchronize(s); (void)hipMemcpy(&got, d1 + n - 1, 4, hipMemcpyDeviceToHost); }
        else got = dst[n - 1];
        if (got != A) ++wrong;
        (void)hipStreamSynchronize(s);
    }
    std::printf("%-62s copy took the later kernel's bytes (or none) %3d/200\n", what, wrong);
    return wrong;
}


// The engine's readbacks: an interior pointer of a device arena into an interior pointer of a
// pinned ring, a few bytes, an event behind, more kernels behind that, and the host reading after
// the event.
static int interior_readback(const char* what, int n_bytes, int src_off, int dst_off, bool second_copy) {
    const int N = 1 << 20;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *d0 = nullptr, *hp = nullptr, *hq = nullptr;
    hipMalloc((void**)&d0, (size_t)N * 4);
    hipHostMalloc((void**)&hp, (size_t)N * 4, hipHostMallocDefault);
    hipHostMalloc((void**)&hq, (size_t)N * 4, hipHostMallocDefault);
    hipEvent_t ev = nullptr, ev2 = nullptr;
    hipEventCreate(&ev);
    hipEventCreate(&ev2);
    int wrong = 0;
    const int n = n_bytes / 4;
    unsigned* src = d0 + src_off;
    unsigned* dst = hp + dst_off;
    for (int rep = 0; rep < 300; ++rep) {
        const unsigned A = 1000u + (unsigned)rep, B = 5u;
        hipLaunchKernelGGL(k_fill, dim3(4), dim3(256), 0, s, src, 1024, A);
        (void)hipMemcpyAsync(dst, src, (size_t)n_bytes, hipMemcpyDefault, s);
        (void)hipEventRecord(ev, s);
        hipLaunchKernelGGL(k_fill, dim3(4), dim3(256), 0, s, src, 1024, B);
        if (second_copy) {
            (void)hipMemcpyAsync(hq + dst_off, src, (size_t)n_bytes, hipMemcpyDefault, s);
            (void)hipEventRecord(ev2, s);
            hipLaunchKernelGGL(k_slow_fill, dim3(4), dim3(256), 0, s, d0 + N / 2, 1024, 1u, 200000);
        }
        (void)hipEventSynchronize(ev);
        if (dst[n - 1] != A || dst[0] != A) ++wrong;
        if (second_copy) {
            (void)hipEventSynchronize(ev2);
            if (hq[dst_off] != B) ++wrong;
        }
        (void)hipStreamSynchronize(s);
    }
    std::printf("%-62s host read something else %3d/300\n", what, wrong);
    return wrong;
}


// The engine's kernels take addresses as integers and inside by-value structs, so the runtime
// cannot tell which memory a kernel touches. Does a copy issued behind such a kernel still wait
// for it? The kernel spins, then copies a[] to b[]; the copy behind it overwrites a[].
__global__ void k_slow_move_int(long long a_addr, long long b_addr, int n, int iters) {
    unsigned x = threadIdx.x + 1u;
    for (int i = 0; i < iters; ++i) x = x * 1664525u + 1013904223u;
    const unsigned* a = (const unsigned*)a_addr;
    unsigned* b = (unsigned*)b_addr;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) b[i] = a[i] + (x & 0u);
}
__global__ void k_slow_move_ptr(const unsigned* a, unsigned* b, int n, int iters) {
    unsigned x = threadIdx.x + 1u;
    for (int i = 0; i < iters; ++i) x = x * 1664525u + 1013904223u;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) b[i] = a[i] + (x & 0u);
}
static int copy_behind_hidden_kernel(const char* what, bool as_int, int src_kind, int iters) {
    const int N = 1 << 12;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *a = nullptr, *b = nullptr, *d2 = nullptr, *hp = nullptr;
    hipMalloc((void**)&a, N * 4);
    hipMalloc((void**)&b, N * 4);
    hipMalloc((void**)&d2, N * 4);
    hipHostMalloc((void**)&hp, N * 4, hipHostMallocDefault);
    unsigned* hg = (unsigned*)malloc(N * 4);
    std::vector<unsigned> oldv(N, 111u), newv(N, 999u);
    int jumped = 0;
    for (int rep = 0; rep < 200; ++rep) {
        (void)hipMemcpy(a, oldv.data(), N * 4, hipMemcpyHostToDevice);
        (void)hipMemcpy(d2, newv.data(), N * 4, hipMemcpyHostToDevice);
        for (int i = 0; i < N; ++i) { hp[i] = 999u; hg[i] = 999u; }
        if (as_int)
            hipLaunchKernelGGL(k_slow_move_int, dim3(N / 256), dim3(256), 0, s, (long long)(uintptr_t)a,
                               (long long)(uintptr_t)b, N, iters);
        else
            hipLaunchKernelGGL(k_slow_move_ptr, dim3(N / 256), dim3(256), 0, s, (const unsigned*)a, b, N, iters);
        const unsigned* src = src_kind == 0 ? hp : src_kind == 1 ? hg : d2;
        (void)hipMemcpyAsync(a, src, N * 4, hipMemcpyDefault, s);     // overwrites what the kernel reads
        (void)hipStreamSynchronize(s);
        unsigned got = 0;
        (void)hipMemcpy(&got, b + N - 1, 4, hipMemcpyDeviceToHost);
        if (got != 111u) ++jumped;
    }
    std::printf("%-66s copy ran ahead of the kernel %3d/200\n", what, jumped);
    return jumped;
}


// The engine issues onto one stream from several host threads, one at a time (a rank thread issues
// the sampler chain, the step thread what follows). Is the stream's order the order of the calls
// when the calls come from different threads?
static int two_threads(const char* what, int src_kind, int iters, int n_kernels) {
    const int N = 1 << 12;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *a = nullptr, *b = nullptr, *d2 = nullptr, *hp = nullptr;
    hipMalloc((void**)&a, N * 4);
    hipMalloc((void**)&b, N * 4);
    hipMalloc((void**)&d2, N * 4);
    hipHostMalloc((void**)&hp, N * 4, hipHostMallocDefault);
    std::vector<unsigned> oldv(N, 111u), newv(N, 999u);
    int jumped = 0;
    for (int rep = 0; rep < 200; ++rep) {
        (void)hipMemcpy(a, oldv.data(), N * 4, hipMemcpyHostToDevice);
        (void)hipMemcpy(d2, newv.data(), N * 4, hipMemcpyHostToDevice);
        for (int i = 0; i < N; ++i) hp[i] = 999u;
        std::thread rank([&] {
            (void)hipSetDevice(0);
            for (int k = 0; k < n_kernels; ++k)
                hipLaunchKernelGGL(k_slow_move_int, dim3(N / 256), dim3(256), 0, s, (long long)(uintptr_t)a,
                                   (long long)(uintptr_t)b, N, iters);
        });
        rank.join();
        const unsigned* src = src_kind == 0 ? hp : d2;
        (void)hipMemcpyAsync(a, src, N * 4, hipMemcpyDefault, s);     // overwrites what the kernels read
        (void)hipStreamSynchronize(s);
        unsigned got = 0;
        (void)hipMemcpy(&got, b + N - 1, 4, hipMemcpyDeviceToHost);
        if (got != 111u) ++jumped;
    }
    std::printf("%-66s copy ran ahead of the kernel %3d/200\n", what, jumped);
    return jumped;
}


// The same with a thread that stays alive, as a rank thread does: it issues when told and hands
// back, and the step thread issues behind it.
#include <atomic>
static int two_threads_alive(const char* what, int src_kind, int iters, int n_kernels, bool struct_arg) {
    const int N = 1 << 12;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *a = nullptr, *b = nullptr, *d2 = nullptr, *hp = nullptr;
    hipMalloc((void**)&a, N * 4);
    hipMalloc((void**)&b, N * 4);
    hipMalloc((void**)&d2, N * 4);
    hipHostMalloc((void**)&hp, N * 4, hipHostMallocDefault);
    std::vector<unsigned> oldv(N, 111u), newv(N, 999u);
    std::atomic<int> go{0}, done{0};
    std::atomic<bool> quit{false};
    std::thread rank([&] {
        (void)hipSetDevice(0);
        int seen = 0;
        while (!quit.load()) {
            if (go.load() == seen) { std::this_thread::yield(); continue; }
            ++seen;
            for (int k = 0; k < n_kernels; ++k)
                hipLaunchKernelGGL(k_slow_move_int, dim3(N / 256), dim3(256), 0, s, (long long)(uintptr_t)a,
                                   (long long)(uintptr_t)b, N, iters);
            done.store(seen);
        }
    });
    int jumped = 0;
    for (int rep = 0; rep < 300; ++rep) {
        (void)hipMemcpy(a, oldv.data(), N * 4, hipMemcpyHostToDevice);
        (void)hipMemcpy(d2, newv.data(), N * 4, hipMemcpyHostToDevice);
        for (int i = 0; i < N; ++i) hp[i] = 999u;
        go.fetch_add(1);
        while (done.load() != rep + 1) std::this_thread::yield();
        const unsigned* src = src_kind == 0 ? hp : d2;
        (void)hipMemcpyAsync(a, src, N * 4, hipMemcpyDefault, s);     // overwrites what the kernels read
        (void)hipStreamSynchronize(s);
        unsigned got = 0;
        (void)hipMemcpy(&got, b + N - 1, 4, hipMemcpyDeviceToHost);
        if (got != 111u) ++jumped;
    }
    quit.store(true);
    rank.join();
    std::printf("%-66s copy ran ahead of the kernel %3d/300\n", what, jumped);
    return jumped;
}


// A long backlog, as a forward pass leaves (over a thousand kernels queued): every kernel adds
// a[] into b[]; then a copy overwrites a[]. In order, b = backlog * 111.
__global__ void k_accum_int(long long a_addr, long long b_addr, int n, int iters) {
    unsigned x = threadIdx.x + 1u;
    for (int i = 0; i < iters; ++i) x = x * 1664525u + 1013904223u;
    const unsigned* a = (const unsigned*)a_addr;
    unsigned* b = (unsigned*)b_addr;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) b[i] += a[i] + (x & 0u);
}
static int backlog(const char* what, int src_kind, int n_kernels, int iters, bool event_first, int N = 1 << 10) {
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *a = nullptr, *b = nullptr, *d2 = nullptr, *hp = nullptr;
    hipMalloc((void**)&a, N * 4);
    hipMalloc((void**)&b, N * 4);
    hipMalloc((void**)&d2, N * 4);
    hipHostMalloc((void**)&hp, N * 4, hipHostMallocDefault);
    hipEvent_t ev = nullptr;
    hipEventCreate(&ev);
    std::vector<unsigned> oldv(N, 111u), newv(N, 999u), zero(N, 0u);
    int jumped = 0;
    unsigned worst = 0;
    for (int rep = 0; rep < 30; ++rep) {
        (void)hipMemcpy(a, oldv.data(), N * 4, hipMemcpyHostToDevice);
        (void)hipMemcpy(b, zero.data(), N * 4, hipMemcpyHostToDevice);
        (void)hipMemcpy(d2, newv.data(), N * 4, hipMemcpyHostToDevice);
        for (int i = 0; i < N; ++i) hp[i] = 999u;
        for (int k = 0; k < n_kernels; ++k)
            hipLaunchKernelGGL(k_accum_int, dim3((N + 255) / 256), dim3(256), 0, s, (long long)(uintptr_t)a,
                               (long long)(uintptr_t)b, N, iters);
        if (event_first) (void)hipEventRecord(ev, s);
        const unsigned* src = src_kind == 0 ? hp : d2;
        (void)hipMemcpyAsync(a, src, N * 4, hipMemcpyDefault, s);
        (void)hipStreamSynchronize(s);
        unsigned got = 0;
        (void)hipMemcpy(&got, b + N - 1, 4, hipMemcpyDeviceToHost);
        const unsigned want = 111u * (unsigned)n_kernels;
        if (got != want) { ++jumped; const unsigned k = (got - want) / 888u; if (k > worst) worst = k; }
    }
    std::printf("%-62s copy overtook kernels %2d/30 (up to %u of them)\n", what, jumped, worst);
    return jumped;
}

// Whether a copy from host memory reads its source when it is issued or when it runs.
static void when_read(const char* what, bool pinned) {
    const int N = 1 << 16;
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    unsigned *d0 = nullptr, *d1 = nullptr, *h = nullptr;
    hipMalloc((void**)&d0, N * 4);
    hipMalloc((void**)&d1, N * 4);
    if (pinned) hipHostMalloc((void**)&h, N * 4, hipHostMallocDefault);
    else h = (unsigned*)malloc(N * 4);
    int late = 0;
    for (int rep = 0; rep < 40; ++rep) {
        for (int i = 0; i < N; ++i) h[i] = 100u;
        hipLaunchKernelGGL(k_slow_fill, dim3(N / 256), dim3(256), 0, s, d0, N, 1u, 300000);
        (void)hipMemcpyAsync(d1, h, N * 4, hipMemcpyDefault, s);
        for (int i = 0; i < N; ++i) h[i] = 7u;
        (void)hipStreamSynchronize(s);
        unsigned got = 0;
        (void)hipMemcpy(&got, d1 + N - 1, 4, hipMemcpyDeviceToHost);
        if (got != 100u) ++late;
    }
    std::printf("%-44s source read when the copy ran (not when issued) %2d/40\n", what, late);
}

int main() {
    int bad = 0;
    bad += kernel_to_pinned("kernel -> pinned, event wait", false, false);
    bad += kernel_to_pinned("kernel -> pinned, event polled", true, false);
    bad += kernel_to_pinned("kernel -> pinned, event wait, more work queued behind", false, true);
    bad += kernel_to_pinned("kernel -> pinned, event polled, more work queued behind", true, true);
    bad += copy_then_overwrite("device -> pinned 16 B, then the source overwritten", 0, false, 16);
    bad += copy_then_overwrite("device -> pinned 16 B, slow writer first", 0, true, 16);
    bad += copy_then_overwrite("device -> pinned 256 KiB, then the source overwritten", 0, false, 1 << 18);
    bad += copy_then_overwrite("device -> pageable 16 B, then the source overwritten", 1, false, 16);
    bad += copy_then_overwrite("device -> pageable 16 B, slow writer first", 1, true, 16);
    bad += copy_then_overwrite("device -> device 16 B, then the source overwritten", 2, false, 16);
    bad += copy_then_overwrite("device -> device 16 B, slow writer first", 2, true, 16);
    bad += interior_readback("readback 8 B, base pointers", 8, 0, 0, false);
    bad += interior_readback("readback 8 B, interior pointers", 8, 4099, 771, false);
    bad += interior_readback("readback 152 B, interior pointers", 152, 4099, 771, false);
    bad += interior_readback("readback 8 B, interior, a second readback behind", 8, 4099, 771, true);
    bad += interior_readback("readback 152 B, interior, a second readback behind", 152, 4099, 771, true);
    bad += copy_behind_hidden_kernel("pinned -> device behind a kernel with pointer arguments", false, 0, 200000);
    bad += copy_behind_hidden_kernel("pinned -> device behind a kernel with integer addresses", true, 0, 200000);
    bad += copy_behind_hidden_kernel("pinned -> device behind a quick kernel, integer addresses", true, 0, 0);
    bad += copy_behind_hidden_kernel("pageable -> device behind a kernel with integer addresses", true, 1, 200000);
    bad += copy_behind_hidden_kernel("device -> device behind a kernel with integer addresses", true, 2, 200000);
    bad += two_threads("kernel from another thread, then pinned -> device", 0, 200000, 1);
    bad += two_threads("quick kernel from another thread, then pinned -> device", 0, 0, 1);
    bad += two_threads("8 quick kernels from another thread, then pinned -> device", 0, 0, 8);
    bad += two_threads("kernel from another thread, then device -> device", 1, 200000, 1);
    bad += two_threads_alive("kernel from a live thread, then pinned -> device", 0, 200000, 1, false);
    bad += two_threads_alive("quick kernel from a live thread, then pinned -> device", 0, 0, 1, false);
    bad += two_threads_alive("8 quick kernels from a live thread, then pinned -> device", 0, 0, 8, false);
    bad += two_threads_alive("kernel from a live thread, then device -> device", 1, 200000, 1, false);
    bad += backlog("pinned -> device 16 KiB behind 3 queued kernels", 0, 3, 20000, false, 1 << 12);
    bad += backlog("pinned -> device 64 KiB behind 3 queued kernels", 0, 3, 20000, false, 1 << 14);
    bad += backlog("pinned -> device 120 KiB behind 3 queued kernels", 0, 3, 20000, false, 30848);
    bad += backlog("pinned -> device 256 KiB behind 3 queued kernels", 0, 3, 20000, false, 1 << 16);
    bad += backlog("pinned -> device 1 MiB behind 3 queued kernels", 0, 3, 20000, false, 1 << 18);
    bad += backlog("device -> device 1 MiB behind 3 queued kernels", 1, 3, 20000, false, 1 << 18);
    bad += backlog("pinned -> device 120 KiB behind 2000 queued kernels", 0, 2000, 2000, false, 30848);
    bad += backlog("pinned -> device behind 64 queued kernels", 0, 64, 2000, false);
    bad += backlog("pinned -> device behind 2000 queued kernels", 0, 2000, 2000, false);
    bad += backlog("pinned -> device behind 2000 queued quick kernels", 0, 2000, 0, false);
    bad += backlog("device -> device behind 2000 queued kernels", 1, 2000, 2000, false);
    bad += backlog("pinned -> device behind 2000 kernels and an event record", 0, 2000, 2000, true);
    when_read("pinned source", true);
    when_read("pageable source", false);
    bad += run("pinned, hipMemcpyDefault, 1 copy", hipMemcpyDefault, true, 1);
    bad += run("pinned, hipMemcpyHostToDevice, 1 copy", hipMemcpyHostToDevice, true, 1);
    bad += run("pinned, hipMemcpyDefault, 4 copies", hipMemcpyDefault, true, 4);
    bad += run("pageable, hipMemcpyDefault, 1 copy", hipMemcpyDefault, false, 1);
    std::printf("%s\n", bad ? "EVENTS DO NOT COVER COPIES" : "events cover copies");
    return bad ? 1 : 0;
}
