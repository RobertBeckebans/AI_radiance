/* rad_port.h -- the few places where the platforms' C libraries differ in a way a plugin sees.
 *
 * Aligned memory: POSIX frees it with free(); the Windows CRT has its own pair and its free()
 * cannot take an aligned block. Allocate with rad_aligned_alloc and free with rad_aligned_free
 * wherever the block was over-aligned. */
#ifndef RAD_PORT_H
#define RAD_PORT_H
#include <stdlib.h>
#if defined(_WIN32)
#include <malloc.h>
static inline void* rad_aligned_alloc(size_t align, size_t bytes) { return _aligned_malloc(bytes ? bytes : 1, align); }
static inline void  rad_aligned_free(void* p) { _aligned_free(p); }
#else
static inline void* rad_aligned_alloc(size_t align, size_t bytes) { return aligned_alloc(align, bytes); }
static inline void  rad_aligned_free(void* p) { free(p); }
#endif
#endif
