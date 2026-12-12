/* rad_vendor_time.h -- the POSIX time calls vendor/ uses, for a Windows build.
 *
 * vendor/ is built without the POSIX shim (rad_win32.h): it carries its own Windows support, and
 * the shim must not change it. llama.cpp's jinja runtime (vendor/llama/common/jinja/value.cpp,
 * strftime_now) calls localtime_r since radiance 2.7; this header, force-included into
 * rad_vendor_llama only (win/RadWindows.cmake), supplies it from the CRT's localtime_s. */
#pragma once
#include <time.h>

static inline struct tm* localtime_r(const time_t* t, struct tm* out) {
    return localtime_s(out, t) == 0 ? out : NULL;
}
