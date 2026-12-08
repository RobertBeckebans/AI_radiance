/* POSIX name for rad_win32.h; see that file. */
#include "../rad_win32.h"
#define major(d) ((unsigned)(((d) >> 32) & 0xffffffffu))
#define minor(d) ((unsigned)((d) & 0xffffffffu))
