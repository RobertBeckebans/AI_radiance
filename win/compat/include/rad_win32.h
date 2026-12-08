/* rad_win32.h -- the POSIX surface the tree uses, on Windows.
 *
 * Force-included into every first-party translation unit of a Windows build (C, C++ and both
 * passes of HIP), and reachable under the POSIX header names through the stubs beside it
 * (<unistd.h>, <sys/mman.h>, <dlfcn.h> ...). It declares; win/compat/rad_win32.c implements.
 *
 * What it does not pretend: fork, Linux syscalls, /proc and /sys. Those sites are guarded in the
 * sources themselves.
 */
#ifndef RAD_WIN32_H
#define RAD_WIN32_H
#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _CRT_NONSTDC_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS
#endif
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif

/* off_t is 64 bits here. The CRT's own `_off_t` stays `long`, which its structs are laid out
 * with; only the POSIX spelling changes, and the stat family is redirected to the 64-bit forms
 * below so nothing pairs a 64-bit off_t with a 32-bit struct. */
#ifndef _OFF_T_DEFINED
#define _OFF_T_DEFINED
typedef long _off_t;
typedef long long off_t;
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <malloc.h>
#include <io.h>
#include <direct.h>
#include <process.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef long long ssize_t;
typedef int       pid_t;
typedef int       uid_t;
typedef int       gid_t;
typedef unsigned  mode_t;
typedef unsigned  useconds_t;
typedef int       clockid_t;
typedef unsigned long long rlim_t;

/* ------------------------------------------------------------------ files */
/* Every descriptor is binary: the tree never wants newline translation. */
#undef  O_RDONLY
#undef  O_WRONLY
#undef  O_RDWR
#define O_RDONLY   (_O_RDONLY | _O_BINARY)
#define O_WRONLY   (_O_WRONLY | _O_BINARY)
#define O_RDWR     (_O_RDWR   | _O_BINARY)
#define O_CLOEXEC  _O_NOINHERIT
#define O_DIRECT   0            /* buffered here; see win/README.md */
#define O_NOFOLLOW 0
#define O_NONBLOCK 0
#define O_SYNC     0
#define O_DSYNC    0
#define O_NOCTTY   0
#define O_DIRECTORY 0
#define O_LARGEFILE 0
#define O_NOATIME  0

/* stat with POSIX's fields: 64-bit sizes, nanosecond times, and a device and inode that identify
 * the file (the volume serial and the file index). `struct stat` and `stat()` both become
 * rad_w32_stat, the way POSIX shares the name between the two. */
struct rad_w32_stat {
    unsigned long long st_dev;
    unsigned long long st_ino;
    unsigned           st_mode;
    unsigned           st_nlink;
    int                st_uid, st_gid;
    unsigned long long st_rdev;
    long long          st_size;
    long long          st_blksize;
    long long          st_blocks;
    struct timespec    st_atim, st_mtim, st_ctim;
};
int rad_w32_stat(const char* path, struct rad_w32_stat* out);
int rad_w32_fstat(int fd, struct rad_w32_stat* out);
#undef  stat
#undef  fstat
#define stat     rad_w32_stat
#define fstat    rad_w32_fstat
#define lstat    rad_w32_stat
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec
#ifndef S_ISDIR
#define S_ISDIR(m)  (((m) & _S_IFMT) == _S_IFDIR)
#define S_ISREG(m)  (((m) & _S_IFMT) == _S_IFREG)
#define S_ISCHR(m)  (((m) & _S_IFMT) == _S_IFCHR)
#define S_ISLNK(m)  0
#define S_ISFIFO(m) (((m) & _S_IFMT) == _S_IFIFO)
#define S_ISBLK(m)  0
#define S_ISSOCK(m) 0
#endif
#ifndef S_IRUSR
#define S_IRUSR _S_IREAD
#define S_IWUSR _S_IWRITE
#define S_IXUSR 0
#define S_IRWXU (_S_IREAD | _S_IWRITE)
#define S_IRGRP 0
#define S_IWGRP 0
#define S_IXGRP 0
#define S_IRWXG 0
#define S_IROTH 0
#define S_IWOTH 0
#define S_IXOTH 0
#define S_IRWXO 0
#endif
#ifndef F_OK
#define F_OK 0
#define X_OK 0
#define W_OK 2
#define R_OK 4
#endif
#ifndef STDIN_FILENO
#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#endif
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

ssize_t rad_w32_read(int fd, void* buf, size_t n);
ssize_t rad_w32_write(int fd, const void* buf, size_t n);
ssize_t pread(int fd, void* buf, size_t n, off_t off);
ssize_t pwrite(int fd, const void* buf, size_t n, off_t off);
off_t   rad_w32_lseek(int fd, off_t off, int whence);
int     rad_w32_rename(const char* from, const char* to);
int     rad_w32_mkdir(const char* path);
int     fsync(int fd);
int     fdatasync(int fd);
int     ftruncate(int fd, off_t len);
int     truncate(const char* path, off_t len);
int     fallocate(int fd, int mode, off_t off, off_t len);
int     posix_fallocate(int fd, off_t off, off_t len);
int     posix_fadvise(int fd, off_t off, off_t len, int advice);
ssize_t readlink(const char* path, char* buf, size_t cap);
int     symlink(const char* target, const char* linkpath);
int     link(const char* from, const char* to);
char*   realpath(const char* path, char* resolved);
char*   mkdtemp(char* tmpl);
int     mkstemp(char* tmpl);
int     pipe(int fds[2]);
ssize_t getline(char** line, size_t* cap, FILE* f);
int     flock(int fd, int op);
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8
#define POSIX_FADV_NORMAL     0
#define POSIX_FADV_RANDOM     1
#define POSIX_FADV_SEQUENTIAL 2
#define POSIX_FADV_WILLNEED   3
#define POSIX_FADV_DONTNEED   4

/* POSIX rename replaces its destination; the CRT's refuses to. */
#define rename rad_w32_rename

struct statvfs {
    unsigned long long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail;
    unsigned long long f_fsid, f_flag, f_namemax;
};
struct statfs {
    long long f_type, f_bsize;
    unsigned long long f_blocks, f_bfree, f_bavail, f_files, f_ffree;
};
int statvfs(const char* path, struct statvfs* out);
int fstatvfs(int fd, struct statvfs* out);
int fstatfs(int fd, struct statfs* out);

/* ------------------------------------------------------------------ process, time, environment */
unsigned sleep(unsigned seconds);
int      usleep(useconds_t us);
int      nanosleep(const struct timespec* req, struct timespec* rem);
#define CLOCK_REALTIME           0
#define CLOCK_MONOTONIC          1
#define CLOCK_MONOTONIC_RAW      1
#define CLOCK_PROCESS_CPUTIME_ID 2
#define CLOCK_THREAD_CPUTIME_ID  3
int      clock_gettime(clockid_t id, struct timespec* out);
struct timeval;                            /* <winsock2.h> defines it, where a unit needs it */
int      gettimeofday(struct timeval* tv, void* tz);
struct tm* localtime_r(const time_t* t, struct tm* out);
struct tm* gmtime_r(const time_t* t, struct tm* out);
time_t   timegm(struct tm* tm);
int      setenv(const char* name, const char* value, int overwrite);
int      unsetenv(const char* name);
long long sysconf(int name);
#define _SC_PAGESIZE          1
#define _SC_PAGE_SIZE         1
#define _SC_PHYS_PAGES        2
#define _SC_AVPHYS_PAGES      3
#define _SC_NPROCESSORS_ONLN  4
#define _SC_NPROCESSORS_CONF  5
#define _SC_CLK_TCK           6
int      getpagesize(void);
uid_t    getuid(void);
uid_t    geteuid(void);
pid_t    getppid(void);
pid_t    gettid(void);
int      kill(pid_t pid, int sig);
pid_t    fork(void);                       /* always -1, ENOSYS */
pid_t    waitpid(pid_t pid, int* status, int options);
#define WNOHANG 1
#define WIFEXITED(s)   (((s) & 0x7f) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0)
#define WTERMSIG(s)    ((s) & 0x7f)

struct rlimit { rlim_t rlim_cur, rlim_max; };
#define RLIM_INFINITY (~0ULL)
#define RLIMIT_NOFILE  1
#define RLIMIT_MEMLOCK 2
#define RLIMIT_AS      3
#define RLIMIT_STACK   4
#define RLIMIT_CORE    5
int getrlimit(int what, struct rlimit* out);
int setrlimit(int what, const struct rlimit* in);

/* ------------------------------------------------------------------ signals */
#ifndef SIGHUP
#define SIGHUP  1
#endif
#ifndef SIGQUIT
#define SIGQUIT 3
#endif
#ifndef SIGKILL
#define SIGKILL 9
#endif
#ifndef SIGBUS
#define SIGBUS  10
#endif
#ifndef SIGUSR1
#define SIGUSR1 30
#define SIGUSR2 31
#endif
#ifndef SIGPIPE
#define SIGPIPE 13
#endif
#ifndef SIGALRM
#define SIGALRM 14
#endif
typedef unsigned long long sigset_t;
typedef struct { int si_signo, si_code, si_errno; void* si_addr; } siginfo_t;
struct sigaction {
    union {
        void (*sa_handler)(int);
        void (*sa_sigaction)(int, siginfo_t*, void*);
    };
    sigset_t sa_mask;
    int      sa_flags;
};
#define SA_SIGINFO   4
#define SA_RESTART   0x10000000
#define SA_RESETHAND 0x80000000
#define SA_NODEFER   0x40000000
#define SA_ONSTACK   0x08000000
int sigemptyset(sigset_t* s);
int sigfillset(sigset_t* s);
int sigaddset(sigset_t* s, int sig);
int sigaction(int sig, const struct sigaction* act, struct sigaction* old);

/* ------------------------------------------------------------------ strings */
int    strcasecmp(const char* a, const char* b);
int    strncasecmp(const char* a, const char* b, size_t n);
char*  strndup(const char* s, size_t n);
void*  memmem(const void* hay, size_t hn, const void* needle, size_t nn);
char*  strcasestr(const char* hay, const char* needle);
char*  strsep(char** s, const char* delim);
#define strtok_r strtok_s

/* ------------------------------------------------------------------ memory */
#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4
#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON      MAP_ANONYMOUS
#define MAP_NORESERVE 0x4000
#define MAP_POPULATE  0x8000
#define MAP_HUGETLB   0x40000
#define MAP_LOCKED    0x2000
#define MAP_FAILED    ((void*)(intptr_t)-1)
#define MADV_NORMAL     0
#define MADV_RANDOM     1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED   3
#define MADV_DONTNEED   4
#define MADV_FREE       8
#define MADV_DONTFORK   10
#define MADV_HUGEPAGE   14
#define MADV_NOHUGEPAGE 15
#define MADV_DONTDUMP   16
#define POSIX_MADV_NORMAL     MADV_NORMAL
#define POSIX_MADV_RANDOM     MADV_RANDOM
#define POSIX_MADV_SEQUENTIAL MADV_SEQUENTIAL
#define POSIX_MADV_WILLNEED   MADV_WILLNEED
#define POSIX_MADV_DONTNEED   MADV_DONTNEED
#define MS_ASYNC 1
#define MS_SYNC  4
#define MREMAP_MAYMOVE 1
#define MREMAP_FIXED   2
void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t off);
int   munmap(void* addr, size_t len);
int   mprotect(void* addr, size_t len, int prot);
int   madvise(void* addr, size_t len, int advice);
int   posix_madvise(void* addr, size_t len, int advice);
int   msync(void* addr, size_t len, int flags);
int   mlock(const void* addr, size_t len);
#define MLOCK_ONFAULT 1
int   mlock2(const void* addr, size_t len, unsigned flags);
int   munlock(const void* addr, size_t len);
int   mincore(void* addr, size_t len, unsigned char* vec);
void* mremap(void* old, size_t old_len, size_t new_len, int flags, ...);   /* always fails */

/* Aligned memory that rad_aligned_free (abi/rad_port.h) frees; the CRT's free() cannot. */
int   posix_memalign(void** out, size_t align, size_t n);

/* ------------------------------------------------------------------ dynamic loading */
#define RTLD_LAZY    1
#define RTLD_NOW     2
#define RTLD_LOCAL   0
#define RTLD_GLOBAL  0x100
#define RTLD_NOLOAD  4
#define RTLD_DEFAULT ((void*)0)
#define RTLD_NEXT    ((void*)(intptr_t)-1)
void* dlopen(const char* path, int flags);
void* dlsym(void* handle, const char* name);
int   dlclose(void* handle);
char* dlerror(void);
typedef struct { const char* dli_fname; void* dli_fbase; const char* dli_sname; void* dli_saddr; } Dl_info;
int   dladdr(const void* addr, Dl_info* out);

/* ------------------------------------------------------------------ directories */
#define DT_UNKNOWN 0
#define DT_DIR     4
#define DT_REG     8
#define DT_LNK     10
struct dirent {
    unsigned long long d_ino;
    unsigned char      d_type;
    char               d_name[780];
};
typedef struct rad_w32_dir DIR;
DIR*           opendir(const char* path);
struct dirent* readdir(DIR* d);
int            closedir(DIR* d);

/* ------------------------------------------------------------------ threads and CPUs */
typedef void* pthread_t;        /* a thread HANDLE, which std::thread::native_handle() is */
typedef struct { unsigned long long bits[16]; } cpu_set_t;
#define CPU_SETSIZE 1024
#define CPU_ZERO(s)      memset((s), 0, sizeof(cpu_set_t))
#define CPU_SET(c, s)    ((s)->bits[(c) / 64] |= (1ULL << ((c) % 64)))
#define CPU_CLR(c, s)    ((s)->bits[(c) / 64] &= ~(1ULL << ((c) % 64)))
#define CPU_ISSET(c, s)  ((int)(((s)->bits[(c) / 64] >> ((c) % 64)) & 1))
int       rad_w32_cpu_count(const cpu_set_t* s);
#define CPU_COUNT(s)     rad_w32_cpu_count(s)
pthread_t pthread_self(void);
int       pthread_setname_np(pthread_t t, const char* name);
int       pthread_setaffinity_np(pthread_t t, size_t size, const cpu_set_t* set);
int       pthread_getaffinity_np(pthread_t t, size_t size, cpu_set_t* set);
int       sched_getaffinity(pid_t pid, size_t size, cpu_set_t* set);
int       sched_setaffinity(pid_t pid, size_t size, const cpu_set_t* set);
int       sched_yield(void);
int       sched_getcpu(void);

/* A futex's two halves over WaitOnAddress: wait while *word == expected, at most `ms`; wake every
 * waiter on `word`. */
void      rad_w32_futex_wait(void* word, unsigned expected, long long ms);
void      rad_w32_futex_wake_all(void* word);

struct winsize { unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel; };
#define TIOCGWINSZ 0x5413
int       ioctl(int fd, unsigned long request, ...);   /* TIOCGWINSZ on a console; else ENOTTY */

int       backtrace(void** frames, int cap);
char**    backtrace_symbols(void* const* frames, int n);
void      backtrace_symbols_fd(void* const* frames, int n, int fd);

/* Where the running executable lives ("C:/x/bin"), forward slashes, no trailing one. */
const char* rad_w32_exe_dir(void);
/* The plugin home of a relocatable tree: <exe>/../radiance_home (a build tree) or
 * <exe>/../share/radiance (an install), whichever exists; null when neither does. */
const char* rad_w32_default_home(void);

#ifdef __cplusplus
}  /* extern "C" */

/* The CRT declares read/write/lseek with 32-bit counts and offsets and mkdir without a mode.
 * These overloads take the POSIX argument types, so a call written for POSIX picks them; a call
 * whose arguments fit neither exactly is ambiguous and fails to compile rather than truncating. */
inline ssize_t read(int fd, void* buf, size_t n)        { return rad_w32_read(fd, buf, n); }
inline ssize_t write(int fd, const void* buf, size_t n) { return rad_w32_write(fd, buf, n); }
inline off_t   lseek(int fd, off_t off, int whence)     { return rad_w32_lseek(fd, off, whence); }
inline int     mkdir(const char* path, int)             { return rad_w32_mkdir(path); }
#endif

#endif /* _WIN32 */
#endif /* RAD_WIN32_H */
