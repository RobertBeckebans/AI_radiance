// hip_blit.hip -- the engine's own copy kernels (core/device/aql_blit.hip) under this runtime:
// each form the Windows backend launches, checked byte for byte.
#include <hip/hip_runtime.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" int rad_dev_chain_enabled(void) { return 0; }
#include "device/aql_blit.hip"

static int g_bad = 0;
static void check(const char* what, bool ok, hipStream_t s) {
    const hipError_t e = hipStreamSynchronize(s);
    if (e != hipSuccess) { ok = false; std::printf("    stream: %s\n", hipGetErrorString(e)); (void)hipGetLastError(); }
    std::printf("%-58s %s\n", what, ok ? "ok" : "WRONG");
    g_bad += !ok;
}

int main() {
    hipStream_t s = nullptr;
    hipStreamCreate(&s);
    const size_t RING = 5u << 20, SLAB = 320u << 10;
    unsigned char *ring = nullptr, *slab = nullptr, *pin2 = nullptr;
    hipHostMalloc((void**)&ring, RING, hipHostMallocDefault);
    hipHostMalloc((void**)&pin2, 1 << 16, hipHostMallocDefault);
    hipMalloc((void**)&slab, SLAB);
    for (size_t i = 0; i < RING; ++i) ring[i] = (unsigned char)(i * 7u + 3u);
    std::vector<unsigned char> back(SLAB);

    {   // the ranged upload, no ranges
        const size_t off = 0x1e300, prefix = 123392;
        (void)hipMemset(slab, 0, SLAB);
        int rc = rad_aql_blit_ranges(slab, ring + off, prefix, (const RadCopyRange*)(ring + off + prefix + 64), 0, s);
        (void)hipStreamSynchronize(s);
        (void)hipMemcpy(back.data(), slab, SLAB, hipMemcpyDeviceToHost);
        check("ranged upload: 123392-byte prefix, no ranges", rc == 0 && !std::memcmp(back.data(), ring + off, prefix), s);
    }
    {   // with ranges
        const size_t off = 0x40000, prefix = 123392;
        RadCopyRange* r = (RadCopyRange*)(ring + off + 0x30000);
        r[0] = { 0x21000, 0x46400, 4 };
        r[1] = { 0x21004, 0x46500, 4 };
        r[2] = { 0x21008, 0x46928, 260 };
        (void)hipMemset(slab, 0, SLAB);
        int rc = rad_aql_blit_ranges(slab, ring + off, prefix, r, 3, s);
        (void)hipStreamSynchronize(s);
        (void)hipMemcpy(back.data(), slab, SLAB, hipMemcpyDeviceToHost);
        bool ok = rc == 0 && !std::memcmp(back.data(), ring + off, prefix);
        for (int k = 0; k < 3; ++k) ok = ok && !std::memcmp(back.data() + r[k].dst, ring + off + r[k].src, (size_t)r[k].bytes);
        check("ranged upload: prefix and three ranges", ok, s);
    }
    {   // the engine's first upload, as it was issued: eight ranges, two of them long
        unsigned char* big = nullptr;
        hipMalloc((void**)&big, 8u << 20);
        unsigned char* dst = big + 0x100000;
        const size_t off = 0x30000, prefix = 123392;
        RadCopyRange* r = (RadCopyRange*)(ring + off + 129568);
        r[0] = { 123392, 123392, 4096 };
        r[1] = { 127488, 254720, 1024 };
        for (int k = 0; k < 6; ++k) r[2 + k] = { 128512 + 4 * k, 287744 + 256 * k, 4 };
        (void)hipMemset(big, 0, 8u << 20);
        int rc = rad_aql_blit_ranges(dst, ring + off, prefix, r, 8, s);
        const hipError_t e = hipStreamSynchronize(s);
        std::vector<unsigned char> b2(SLAB);
        (void)hipMemcpy(b2.data(), dst, SLAB, hipMemcpyDeviceToHost);
        bool ok = rc == 0 && e == hipSuccess && !std::memcmp(b2.data(), ring + off, prefix);
        for (int k = 0; k < 8; ++k) ok = ok && !std::memcmp(b2.data() + r[k].dst, ring + off + r[k].src, (size_t)r[k].bytes);
        check("ranged upload: the engine's first (8 ranges, 4096 and 1024 long)", ok, s);
    }
    {   // device -> pinned, 12 bytes at an odd place (the sampled ids)
        std::memset(pin2, 0, 64);
        int rc = rad_aql_blit_copy(pin2, slab + 0x100, 12, s, true);
        (void)hipStreamSynchronize(s);
        check("device -> pinned, 12 bytes", rc == 0 && !std::memcmp(pin2, back.data() + 0x100, 12), s);
    }
    {   // device -> pinned, 804 bytes (the step slots) and 40960 (a logits row)
        int rc = rad_aql_blit_copy(pin2 + 4096, slab + 0x200, 804, s, true);
        rc |= rad_aql_blit_copy(pin2 + 8192, slab + 0x1000, 40960, s, true);
        (void)hipStreamSynchronize(s);
        check("device -> pinned, 804 and 40960 bytes",
              rc == 0 && !std::memcmp(pin2 + 4096, back.data() + 0x200, 804) && !std::memcmp(pin2 + 8192, back.data() + 0x1000, 40960), s);
    }
    {   // pinned -> device, 288 bytes from an odd address (sampler rows)
        int rc = rad_aql_blit_copy(slab + 0x48000, ring + 0x777, 288, s, true);
        (void)hipStreamSynchronize(s);
        std::vector<unsigned char> b2(SLAB);
        (void)hipMemcpy(b2.data(), slab, SLAB, hipMemcpyDeviceToHost);
        int first = -1;
        for (int i = 0; i < 288 && first < 0; ++i) if (b2[0x48000 + i] != ring[0x777 + i]) first = i;
        if (first >= 0) std::printf("    first wrong byte at %d: got %02x, want %02x%c", first, b2[0x48000 + first], ring[0x777 + first], 10);
        check("pinned -> device 288 bytes, odd source address", rc == 0 && first < 0, s);
        rc = rad_aql_blit_copy(slab + 0x48000, ring + 0x780, 288, s, true);
        (void)hipStreamSynchronize(s);
        (void)hipMemcpy(b2.data(), slab, SLAB, hipMemcpyDeviceToHost);
        check("pinned -> device 288 bytes, aligned", rc == 0 && !std::memcmp(b2.data() + 0x48000, ring + 0x780, 288), s);
    }
    {   // device -> device
        std::vector<unsigned char> b1(SLAB), b2(SLAB);
        (void)hipMemcpy(b1.data(), slab, SLAB, hipMemcpyDeviceToHost);
        int rc = rad_aql_blit_copy(slab + 0x40000, slab, 65536, s, false);
        (void)hipStreamSynchronize(s);
        (void)hipMemcpy(b2.data(), slab, SLAB, hipMemcpyDeviceToHost);
        int first = -1;
        for (int i = 0; i < 65536 && first < 0; ++i) if (b2[0x40000 + i] != b1[i]) first = i;
        if (first >= 0) std::printf("    first wrong byte at %d: got %02x, want %02x%c", first, b2[0x40000 + first], b1[first], 10);
        check("device -> device 64 KiB", rc == 0 && first < 0, s);
    }
    {   // fill, aligned and not
        int rc = rad_aql_blit_fill(slab + 0x1000, 0xab, 4096, s);
        rc |= rad_aql_blit_fill(slab + 0x3001, 0x5c, 77, s);
        (void)hipStreamSynchronize(s);
        std::vector<unsigned char> b2(SLAB);
        (void)hipMemcpy(b2.data(), slab, SLAB, hipMemcpyDeviceToHost);
        bool ok = rc == 0;
        for (int i = 0; i < 4096; ++i) ok = ok && b2[0x1000 + i] == 0xab;
        for (int i = 0; i < 77; ++i) ok = ok && b2[0x3001 + i] == 0x5c;
        check("fill, aligned 4096 bytes and unaligned 77", ok, s);
    }
    {   // pitched copy
        int rc = rad_aql_blit_copy2d(slab + 0x10000, 128, ring + 0x2000, 256, 100, 30, s);
        (void)hipStreamSynchronize(s);
        std::vector<unsigned char> b2(SLAB);
        (void)hipMemcpy(b2.data(), slab, SLAB, hipMemcpyDeviceToHost);
        bool ok = rc == 0;
        for (int y = 0; y < 30; ++y) ok = ok && !std::memcmp(b2.data() + 0x10000 + y * 128, ring + 0x2000 + y * 256, 100);
        check("pitched copy pinned -> device, 100 x 30", ok, s);
    }
    std::printf("%s\n", g_bad ? "SOME COPY KERNELS FAILED" : "all copy kernels correct");
    return g_bad ? 1 : 0;
}
