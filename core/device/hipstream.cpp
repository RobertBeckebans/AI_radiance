/* hipstream.cpp -- the device backend on Windows: streams, events, copies and fills through HIP.
 *
 * On Linux the engine writes AQL packets into HSA queues it owns (aql.cpp) and kernel plugins'
 * hipLaunchKernel calls are intercepted into those queues. Windows has no HSA and no KFD: the
 * runtime under amdhip64 is a different one. So here a RadStream is a hipStream_t, an event a
 * hipEvent_t, and a plugin's hipLaunchKernel goes to the HIP runtime it links. Kernels on a
 * stream run in the order they were launched, and events order streams against each other and
 * against the host; that much is HIP's and holds (win/probe/hip_order.hip measures it).
 *
 * Copies and fills are the exception, and they are serialised here: the stream is drained, the
 * copy issued, and the stream drained again before the call returns. The reason is an observed
 * defect, not a design preference. With the step batch's ranged upload issued as plain
 * hipMemcpyAsync calls (the prefix, then a few four-byte block-table entries into the interior of
 * a slab the advance kernels patch), a verify step's acceptance kernel found the slab holding
 * another pass's upload: the drafter's check then stops the engine ("the card accepted 0
 * draft(s) ..."). A device-side trace placed the kernel's launch three operations ahead of that
 * upload. The same sequences run in order in isolation (win/probe/), so what in the engine's
 * state breaks the order is not established; with the stream idle around every copy the order no
 * longer depends on it.
 *
 * The AQL backend's way, copies as the engine's own kernels (aql_blit.hip), is the better one and
 * was tried: a weights load of 42,756 such copies ran clean, and then the first ranged upload on
 * the compute stream was refused at submission (PAL result -87) and the display driver reset
 * (Event 4101). Left for later; rad_memcpy_2d_cvt_async alone still uses those kernels.
 *
 * The cost is the overlap between the host staging a pass and the card running the one before.
 * Measured on a Radeon AI PRO R9700 with Qwen4-35B-A3B IQ4R-V4 and two MTP drafts (2026-12-08,
 * single requests): 207 tokens a second decoding greedily, 126 to 141 at temperature 0.6 to 0.7
 * where fewer drafts are accepted, 8,863 a second prefilling an 11,128-token prompt.
 *
 * Pinned host memory (hipHostMalloc) is at one address for host and card here, so kernels read
 * and write it in place, as the AQL backend's do.
 *
 * What the AQL backend adds beyond that is absent, and each absence is a null entry the layer
 * above already handles (device.h): recorded passes, elastic memory and parking, the DMA lane and
 * the expert prefetch, gates, chained launches. The engine sizes its pools once and issues every
 * pass.
 *
 * Compiles to nothing off Windows.
 */
#if defined(_WIN32)

#include "device.h"
#include "aql.h"
#include "../rad_internal.h"

#include <cstdlib>
#include <cstring>

namespace rad {
namespace aql {
/* No AQL queues here: no ride, no chain, nothing to profile. */
void set_profiling_enabled(bool) {}
bool ride_reusable(void*) { return false; }
int chain_probe(void*, unsigned*, unsigned*, unsigned, unsigned) { return RAD_E_UNSUPPORTED; }
int chain_marks(void*, unsigned*, unsigned) { return RAD_E_UNSUPPORTED; }
int chain_asks(void*, const void*, void*, uint64_t, unsigned*, unsigned) { return RAD_E_UNSUPPORTED; }
int chains(void*) { return 0; }
void stamps_at_exit() {}
bool profiling_enabled() { return false; }
int64_t signals_made() { return 0; }
bool chain_env_off() { return false; }
const char* chain_blocked_why() { return nullptr; }
}  // namespace aql
}  // namespace rad

#if defined(RAD_HAVE_HIP) && RAD_HAVE_HIP

#include <hip/hip_runtime.h>

#include <map>
#include <mutex>

namespace rad {
namespace {

int hs_fail(hipError_t e, const char* who) {
    device_set_error("%s: %s (%s)", who, hipGetErrorString(e), hipGetErrorName(e));
    (void)hipGetLastError();
    switch (e) {
        case hipErrorOutOfMemory:      return RAD_E_NOMEM;
        case hipErrorInvalidValue:
        case hipErrorInvalidDevice:
        case hipErrorInvalidHandle:    return RAD_E_INVAL;
        case hipErrorNotSupported:     return RAD_E_UNSUPPORTED;
        default:                       return RAD_E_DEVICE;
    }
}
#define HS_TRY(call)                                                             \
    do { hipError_t _e = (call);                                                 \
         if (_e != hipSuccess) return hs_fail(_e, #call); } while (0)

/* The table hip.cpp fills: devices, properties and pageable memory. */
const DeviceBackend* g_base = nullptr;
DeviceBackend        g_table;

/* ------------------------------------------------------------------ where memory lives
 * The pinned host allocations, by base. The runtime reports pinned host memory as device memory
 * (at the same address), so its own query tells pageable from addressable but not pinned from
 * device. */
std::mutex                  g_pin_mu;
std::map<uintptr_t, size_t> g_pin;

bool is_pinned(const void* p) {
    std::lock_guard<std::mutex> lk(g_pin_mu);
    auto it = g_pin.upper_bound((uintptr_t)p);
    if (it == g_pin.begin()) return false;
    --it;
    return (uintptr_t)p < it->first + it->second;
}
/* Whether the card addresses `p`: device memory or pinned host memory. Anything else is pageable. */
bool addressable(const void* p) {
    if (is_pinned(p)) return true;
    hipPointerAttribute_t a{};
    const bool known = hipPointerGetAttributes(&a, p) == hipSuccess;
    if (!known) (void)hipGetLastError();        /* a miss is an answer, not an error to keep */
    return known;
}

/* ------------------------------------------------------------------ memory */
void* s_alloc(int64_t bytes, int kind) {
    if (kind != RAD_MEM_HOST_PINNED && kind != RAD_MEM_HOST_MAPPED) return g_base->alloc(bytes, kind);
    if (bytes <= 0) {
        device_set_error("rad_dev_alloc(%lld): size must be positive", (long long)bytes);
        return nullptr;
    }
    void* p = nullptr;
    const hipError_t e = hipHostMalloc(&p, (size_t)bytes, hipHostMallocDefault);
    if (e != hipSuccess || !p) {
        hs_fail(e == hipSuccess ? hipErrorOutOfMemory : e, "hipHostMalloc");
        return nullptr;
    }
    {
        std::lock_guard<std::mutex> lk(g_pin_mu);
        g_pin[(uintptr_t)p] = (size_t)bytes;
    }
    return p;
}
void s_free(void* p, int kind) {
    if (!p) return;
    if (kind != RAD_MEM_HOST_PINNED && kind != RAD_MEM_HOST_MAPPED) { g_base->free(p, kind); return; }
    {
        std::lock_guard<std::mutex> lk(g_pin_mu);
        g_pin.erase((uintptr_t)p);
    }
    const hipError_t e = hipHostFree(p);
    if (e != hipSuccess) {
        RAD_WARN("device: hipHostFree: %s", hipGetErrorString(e));
        (void)hipGetLastError();
    }
}

/* ------------------------------------------------------------------ streams */
int s_stream_create(RadStream* out, int /*high_priority*/) {
    if (!out) return RAD_E_INVAL;
    hipStream_t s = nullptr;
    HS_TRY(hipStreamCreate(&s));
    *out = (RadStream)s;
    return RAD_OK;
}
void s_stream_destroy(RadStream s) {
    if (!s) return;
    const hipError_t e = hipStreamDestroy((hipStream_t)s);
    if (e != hipSuccess) {
        RAD_WARN("device: hipStreamDestroy: %s", hipGetErrorString(e));
        (void)hipGetLastError();
    }
}
int s_stream_sync(RadStream s) {
    if (!s) { device_set_error("rad_stream_sync: null stream"); return RAD_E_INVAL; }
    HS_TRY(hipStreamSynchronize((hipStream_t)s));
    return RAD_OK;
}

/* ------------------------------------------------------------------ events */
int s_event_create(RadEvent* out, unsigned) {
    if (!out) return RAD_E_INVAL;
    hipEvent_t e = nullptr;
    HS_TRY(hipEventCreate(&e));
    *out = (RadEvent)e;
    return RAD_OK;
}
void s_event_destroy(RadEvent e) {
    if (e && hipEventDestroy((hipEvent_t)e) != hipSuccess) (void)hipGetLastError();
}
int s_event_record(RadEvent e, RadStream s) {
    if (!e || !s) { device_set_error("rad_event_record: null event or stream"); return RAD_E_INVAL; }
    HS_TRY(hipEventRecord((hipEvent_t)e, (hipStream_t)s));
    return RAD_OK;
}
int s_event_wait(RadStream s, RadEvent e) {
    if (!e || !s) { device_set_error("rad_event_wait: null event or stream"); return RAD_E_INVAL; }
    HS_TRY(hipStreamWaitEvent((hipStream_t)s, (hipEvent_t)e, 0));
    return RAD_OK;
}
int s_event_query(RadEvent e) {
    if (!e) return RAD_E_INVAL;
    const hipError_t r = hipEventQuery((hipEvent_t)e);
    if (r == hipSuccess) return 1;
    if (r == hipErrorNotReady) { (void)hipGetLastError(); return 0; }
    return hs_fail(r, "hipEventQuery");
}
int s_event_sync(RadEvent e) {
    if (!e) return RAD_E_INVAL;
    HS_TRY(hipEventSynchronize((hipEvent_t)e));
    return RAD_OK;
}
int s_event_elapsed_ms(RadEvent a, RadEvent b, float* out) {
    if (!a || !b || !out) return RAD_E_INVAL;
    HS_TRY(hipEventElapsedTime(out, (hipEvent_t)a, (hipEvent_t)b));
    return RAD_OK;
}
void s_host_wrote(void) {}

/* ------------------------------------------------------------------ copies and fills
 *
 * Every one runs with the stream idle before it and idle after it (see the head of this file), so
 * it is complete when the call returns. That is also what the engine expects of a copy to or from
 * pageable host memory on any backend (aql.cpp, pageable_copy): it reads a pageable destination
 * straight after the call and lets a pageable source go.
 *
 * Host memory on both sides (pinned or pageable) is moved here; anything with a side on the card
 * is the runtime's. */
bool on_host(const void* p, bool* pageable) {
    if (is_pinned(p)) { *pageable = false; return true; }
    *pageable = !addressable(p);
    return *pageable;
}
int idle(RadStream s) {
    HS_TRY(hipStreamSynchronize((hipStream_t)s));
    return RAD_OK;
}

/* One copy, the stream already idle; the caller drains behind it. */
int copy_now(void* dst, const void* src, int64_t bytes, RadStream s) {
    bool pg = false;
    const bool hd = on_host(dst, &pg), hs = on_host(src, &pg);
    if (hd && hs) { std::memmove(dst, src, (size_t)bytes); return RAD_OK; }
    HS_TRY(hipMemcpyAsync(dst, src, (size_t)bytes, hipMemcpyDefault, (hipStream_t)s));
    return RAD_OK;
}

int s_memcpy_async(void* dst, const void* src, int64_t bytes, RadStream s) {
    if (bytes == 0) return RAD_OK;
    if (!dst || !src || bytes < 0 || !s) {
        device_set_error("rad_memcpy_async: null pointer, null stream or negative size");
        return RAD_E_INVAL;
    }
    RAD_TRY(idle(s));
    RAD_TRY(copy_now(dst, src, bytes, s));
    return idle(s);
}

int s_memcpy_2d_async(void* dst, int64_t dpitch, const void* src, int64_t spitch, int64_t width,
                      int64_t height, RadStream s) {
    if (width == 0 || height == 0) return RAD_OK;
    if (!dst || !src || width < 0 || height < 0 || dpitch < width || spitch < width || !s) {
        device_set_error("rad_memcpy_2d_async: bad geometry (width %lld, height %lld, pitches %lld "
                         "and %lld)", (long long)width, (long long)height, (long long)dpitch,
                         (long long)spitch);
        return RAD_E_INVAL;
    }
    /* Rows that touch are one copy. */
    if (dpitch == width && spitch == width) return s_memcpy_async(dst, src, width * height, s);
    RAD_TRY(idle(s));
    bool pg = false;
    const bool hd = on_host(dst, &pg), hs = on_host(src, &pg);
    if (hd && hs) {
        for (int64_t y = 0; y < height; ++y)
            std::memmove((char*)dst + y * dpitch, (const char*)src + y * spitch, (size_t)width);
        return RAD_OK;
    }
    HS_TRY(hipMemcpy2DAsync(dst, (size_t)dpitch, src, (size_t)spitch, (size_t)width, (size_t)height,
                            hipMemcpyDefault, (hipStream_t)s));
    return idle(s);
}

int s_memset_async(void* dst, int value, int64_t bytes, RadStream s) {
    if (bytes == 0) return RAD_OK;
    if (!dst || bytes < 0 || !s) {
        device_set_error("rad_memset_async: null pointer, null stream or negative size");
        return RAD_E_INVAL;
    }
    bool pg = false;
    const bool host = on_host(dst, &pg);
    if (pg) {
        device_set_error("rad_memset_async: the destination is pageable host memory");
        return RAD_E_INVAL;
    }
    RAD_TRY(idle(s));
    if (host) { std::memset(dst, value, (size_t)bytes); return RAD_OK; }
    HS_TRY(hipMemsetAsync(dst, value, (size_t)bytes, (hipStream_t)s));
    return idle(s);
}

/* The prefix, then every range, the list read here: it is host memory the caller has finished
 * writing. One drain in front and one behind the lot. */
int s_memcpy_ranges_async(void* dst, const void* src, int64_t prefix, const RadCopyRange* ranges,
                          int n, RadStream s) {
    if (prefix <= 0 && n <= 0) return RAD_OK;
    if (!dst || !src || !s || (n > 0 && !ranges)) {
        device_set_error("rad_memcpy_ranges_async: null pointer or null stream");
        return RAD_E_INVAL;
    }
    RAD_TRY(idle(s));
    if (prefix > 0) RAD_TRY(copy_now(dst, src, prefix, s));
    for (int i = 0; i < n; ++i) {
        const RadCopyRange& r = ranges[i];
        if (r.bytes > 0) RAD_TRY(copy_now((char*)dst + r.dst, (const char*)src + r.src, r.bytes, s));
    }
    return idle(s);
}

int s_memcpy_2d_cvt_async(void* dst, int64_t dpitch, int dst_dtype, const void* src, int64_t spitch,
                          int src_dtype, int64_t n, int64_t height, RadStream s) {
    if (!addressable(dst) || !addressable(src)) {
        device_set_error("rad_memcpy_2d_cvt_async: neither side may be pageable host memory");
        return RAD_E_UNSUPPORTED;
    }
    RAD_TRY(idle(s));
    (void)hipGetLastError();        /* the launcher reports through it; start it clean */
    if (rad_aql_blit_cvt2d(dst, (uint64_t)dpitch, dst_dtype, src, (uint64_t)spitch, src_dtype, (uint64_t)n,
                           (uint64_t)height, s) < 0) {
        device_set_error("rad_memcpy_2d_cvt_async: the converting copy kernel could not be launched");
        return RAD_E_DEVICE;
    }
    return idle(s);
}

std::once_flag g_table_once;

}  /* namespace */

const DeviceBackend* aql_backend_if_present(void) {
    const DeviceBackend* base = hip_backend_if_present();
    if (!base) return nullptr;
    std::call_once(g_table_once, [base] {
        g_base = base;
        g_table = *base;
        g_table.name = "hip";
        g_table.alloc = s_alloc;
        g_table.free = s_free;
        g_table.stream_create = s_stream_create;
        g_table.stream_destroy = s_stream_destroy;
        g_table.stream_sync = s_stream_sync;
        g_table.event_create = s_event_create;
        g_table.event_destroy = s_event_destroy;
        g_table.event_record = s_event_record;
        g_table.event_wait = s_event_wait;
        g_table.event_query = s_event_query;
        g_table.event_sync = s_event_sync;
        g_table.event_elapsed_ms = s_event_elapsed_ms;
        g_table.host_wrote = s_host_wrote;
        g_table.memcpy_async = s_memcpy_async;
        g_table.memcpy_2d_async = s_memcpy_2d_async;
        g_table.memset_async = s_memset_async;
        g_table.memcpy_ranges_async = s_memcpy_ranges_async;
        g_table.memcpy_2d_cvt_async = s_memcpy_2d_cvt_async;
        g_table.vram_used = nullptr;       /* no driver counter readable outside the runtime */
    });
    return &g_table;
}

int    aql_force_host_kargs(void) { return RAD_E_UNSUPPORTED; }
size_t aql_code_registered(void) { return 0; }

}  /* namespace rad */

#endif /* RAD_HAVE_HIP */
#endif /* _WIN32 */
