/* rad_win32.c -- the POSIX calls rad_win32.h declares, over Win32 and the UCRT.
 *
 * A static library linked into every executable and plugin. Nothing here keeps state a second
 * copy in another module could disagree with: mappings are identified by asking the kernel
 * (VirtualQuery), descriptors are the shared CRT's.
 */
#include "rad_win32.h"

#include <winsock2.h>
#include <windows.h>
#include <psapi.h>
#include <stdarg.h>

#undef rename
#undef stat
#undef fstat
#undef st_atime
#undef st_mtime
#undef st_ctime

/* ------------------------------------------------------------------ helpers */
static int win_errno(DWORD e) {
    switch (e) {
        case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME:
        case ERROR_MOD_NOT_FOUND:  return ENOENT;
        case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: return EACCES;
        case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return EEXIST;
        case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: case ERROR_COMMITMENT_LIMIT:
        case ERROR_WORKING_SET_QUOTA: return ENOMEM;
        case ERROR_INVALID_HANDLE: return EBADF;
        case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ENOSPC;
        case ERROR_NOT_SUPPORTED: return ENOSYS;
        case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY;
        case ERROR_INVALID_PARAMETER: case ERROR_INVALID_ADDRESS: return EINVAL;
        default: return EIO;
    }
}
static int fail_win(void) { errno = win_errno(GetLastError()); return -1; }

static HANDLE fd_handle(int fd) {
    intptr_t h = _get_osfhandle(fd);
    return h == -1 ? INVALID_HANDLE_VALUE : (HANDLE)h;
}

/* ------------------------------------------------------------------ files */
#define RAD_IO_CHUNK ((size_t)1 << 30)

ssize_t rad_w32_read(int fd, void* buf, size_t n) {
    return (ssize_t)_read(fd, buf, (unsigned)(n > RAD_IO_CHUNK ? RAD_IO_CHUNK : n));
}
ssize_t rad_w32_write(int fd, const void* buf, size_t n) {
    return (ssize_t)_write(fd, buf, (unsigned)(n > RAD_IO_CHUNK ? RAD_IO_CHUNK : n));
}
off_t rad_w32_lseek(int fd, off_t off, int whence) { return _lseeki64(fd, off, whence); }

/* Positioned I/O through OVERLAPPED, which leaves the descriptor's own position alone only on a
 * handle opened for overlapped I/O; on the CRT's synchronous handles the kernel moves it. The
 * tree's descriptors used with pread/pwrite are never also read sequentially, so that is fine. */
ssize_t pread(int fd, void* buf, size_t n, off_t off) {
    HANDLE h = fd_handle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)((unsigned long long)off & 0xffffffffu);
    ov.OffsetHigh = (DWORD)((unsigned long long)off >> 32);
    DWORD got = 0;
    if (!ReadFile(h, buf, (DWORD)(n > RAD_IO_CHUNK ? RAD_IO_CHUNK : n), &got, &ov)) {
        DWORD e = GetLastError();
        if (e == ERROR_HANDLE_EOF) return 0;
        errno = win_errno(e);
        return -1;
    }
    return (ssize_t)got;
}
ssize_t pwrite(int fd, const void* buf, size_t n, off_t off) {
    HANDLE h = fd_handle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)((unsigned long long)off & 0xffffffffu);
    ov.OffsetHigh = (DWORD)((unsigned long long)off >> 32);
    DWORD put = 0;
    if (!WriteFile(h, buf, (DWORD)(n > RAD_IO_CHUNK ? RAD_IO_CHUNK : n), &put, &ov)) return fail_win();
    return (ssize_t)put;
}

int rad_w32_rename(const char* from, const char* to) {
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) return 0;
    return fail_win();
}
int rad_w32_mkdir(const char* path) { return _mkdir(path); }

static void ft_to_ts(const FILETIME* ft, struct timespec* ts) {
    unsigned long long t = ((unsigned long long)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    if (t < 116444736000000000ULL) { ts->tv_sec = 0; ts->tv_nsec = 0; return; }
    t -= 116444736000000000ULL;
    ts->tv_sec = (time_t)(t / 10000000ULL);
    ts->tv_nsec = (long)((t % 10000000ULL) * 100);
}
static int stat_handle(HANDLE h, struct rad_w32_stat* out) {
    BY_HANDLE_FILE_INFORMATION bi;
    memset(out, 0, sizeof *out);
    if (!GetFileInformationByHandle(h, &bi)) {
        /* A pipe or the console: no file information, but still a descriptor. */
        DWORD t = GetFileType(h);
        if (t == FILE_TYPE_CHAR) { out->st_mode = _S_IFCHR | 0666; return 0; }
        if (t == FILE_TYPE_PIPE) { out->st_mode = _S_IFIFO | 0666; return 0; }
        return fail_win();
    }
    out->st_dev = bi.dwVolumeSerialNumber;
    out->st_ino = ((unsigned long long)bi.nFileIndexHigh << 32) | bi.nFileIndexLow;
    out->st_nlink = bi.nNumberOfLinks;
    out->st_size = (long long)(((unsigned long long)bi.nFileSizeHigh << 32) | bi.nFileSizeLow);
    out->st_blksize = 4096;
    out->st_blocks = (out->st_size + 511) / 512;
    if (bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) out->st_mode = _S_IFDIR | 0777;
    else out->st_mode = _S_IFREG | ((bi.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0444 : 0666);
    ft_to_ts(&bi.ftLastAccessTime, &out->st_atim);
    ft_to_ts(&bi.ftLastWriteTime, &out->st_mtim);
    ft_to_ts(&bi.ftCreationTime, &out->st_ctim);
    return 0;
}
int rad_w32_stat(const char* path, struct rad_w32_stat* out) {
    if (!path || !*path) { errno = ENOENT; return -1; }
    HANDLE h = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return fail_win();
    int rc = stat_handle(h, out);
    CloseHandle(h);
    return rc;
}
int rad_w32_fstat(int fd, struct rad_w32_stat* out) {
    HANDLE h = fd_handle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    return stat_handle(h, out);
}

int fsync(int fd) { return _commit(fd); }
int fdatasync(int fd) { return _commit(fd); }
int ftruncate(int fd, off_t len) {
    errno_t e = _chsize_s(fd, len);
    if (e) { errno = e; return -1; }
    return 0;
}
int truncate(const char* path, off_t len) {
    int fd = _open(path, _O_RDWR | _O_BINARY);
    if (fd < 0) return -1;
    int rc = ftruncate(fd, len);
    _close(fd);
    return rc;
}
int fallocate(int fd, int mode, off_t off, off_t len) {
    (void)mode;
    long long have = _filelengthi64(fd);
    if (have < 0) return -1;
    return have >= off + len ? 0 : ftruncate(fd, off + len);
}
int posix_fallocate(int fd, off_t off, off_t len) { return fallocate(fd, 0, off, len) == 0 ? 0 : errno; }
int posix_fadvise(int fd, off_t off, off_t len, int advice) {
    (void)fd; (void)off; (void)len; (void)advice;
    return 0;
}
ssize_t readlink(const char* path, char* buf, size_t cap) {
    /* The one link the tree reads is /proc/self/exe. */
    if (path && strcmp(path, "/proc/self/exe") == 0) {
        char tmp[MAX_PATH * 4];
        DWORD n = GetModuleFileNameA(NULL, tmp, (DWORD)sizeof tmp);
        if (!n || n >= sizeof tmp) { errno = ENOENT; return -1; }
        for (DWORD i = 0; i < n; ++i) if (tmp[i] == '\\') tmp[i] = '/';
        if (n > cap) n = (DWORD)cap;
        memcpy(buf, tmp, n);
        return (ssize_t)n;
    }
    errno = EINVAL;
    return -1;
}
int symlink(const char* target, const char* linkpath) {
    DWORD attr = GetFileAttributesA(target);
    DWORD flags = 0x2 /* SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE */;
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) flags |= SYMBOLIC_LINK_FLAG_DIRECTORY;
    if (CreateSymbolicLinkA(linkpath, target, flags)) return 0;
    return fail_win();
}
int link(const char* from, const char* to) {
    if (CreateHardLinkA(to, from, NULL)) return 0;
    return fail_win();
}
char* realpath(const char* path, char* resolved) {
    if (!path) { errno = EINVAL; return NULL; }
    char tmp[PATH_MAX];
    if (!_fullpath(tmp, path, sizeof tmp)) { errno = ENAMETOOLONG; return NULL; }
    if (GetFileAttributesA(tmp) == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return NULL; }
    for (char* c = tmp; *c; ++c) if (*c == '\\') *c = '/';
    if (!resolved) return _strdup(tmp);
    strcpy(resolved, tmp);
    return resolved;
}
static int fill_template(char* tmpl, unsigned seed) {
    size_t n = strlen(tmpl);
    if (n < 6 || strcmp(tmpl + n - 6, "XXXXXX") != 0) { errno = EINVAL; return -1; }
    static const char set[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    unsigned long long v = ((unsigned long long)GetCurrentProcessId() << 32) ^ GetTickCount64() ^ seed;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    v ^= (unsigned long long)q.QuadPart * 0x9E3779B97F4A7C15ULL;
    for (int i = 0; i < 6; ++i) { tmpl[n - 6 + i] = set[v % 36]; v /= 36; }
    return 0;
}
char* mkdtemp(char* tmpl) {
    size_t n = strlen(tmpl);
    for (unsigned t = 0; t < 100; ++t) {
        if (n >= 6) memcpy(tmpl + n - 6, "XXXXXX", 6);
        if (fill_template(tmpl, t) != 0) return NULL;
        if (_mkdir(tmpl) == 0) return tmpl;
        if (errno != EEXIST) return NULL;
    }
    return NULL;
}
int mkstemp(char* tmpl) {
    size_t n = strlen(tmpl);
    for (unsigned t = 0; t < 100; ++t) {
        if (n >= 6) memcpy(tmpl + n - 6, "XXXXXX", 6);
        if (fill_template(tmpl, t) != 0) return -1;
        int fd = _open(tmpl, _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (fd >= 0) return fd;
        if (errno != EEXIST) return -1;
    }
    return -1;
}
int pipe(int fds[2]) { return _pipe(fds, 65536, _O_BINARY); }

ssize_t getline(char** line, size_t* cap, FILE* f) {
    if (!line || !cap || !f) { errno = EINVAL; return -1; }
    if (!*line || !*cap) {
        *cap = 256;
        *line = (char*)realloc(*line, *cap);
        if (!*line) { errno = ENOMEM; return -1; }
    }
    size_t n = 0;
    for (;;) {
        int c = fgetc(f);
        if (c == EOF) break;
        if (n + 2 > *cap) {
            size_t nc = *cap * 2;
            char* p = (char*)realloc(*line, nc);
            if (!p) { errno = ENOMEM; return -1; }
            *line = p;
            *cap = nc;
        }
        (*line)[n++] = (char)c;
        if (c == '\n') break;
    }
    if (!n) return -1;
    (*line)[n] = '\0';
    return (ssize_t)n;
}

int flock(int fd, int op) {
    HANDLE h = fd_handle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    if (op & LOCK_UN) {
        UnlockFileEx(h, 0, MAXDWORD, MAXDWORD, &ov);
        return 0;
    }
    DWORD flags = ((op & LOCK_EX) ? LOCKFILE_EXCLUSIVE_LOCK : 0) | ((op & LOCK_NB) ? LOCKFILE_FAIL_IMMEDIATELY : 0);
    if (LockFileEx(h, flags, 0, MAXDWORD, MAXDWORD, &ov)) return 0;
    errno = GetLastError() == ERROR_LOCK_VIOLATION ? EWOULDBLOCK : win_errno(GetLastError());
    return -1;
}

static int vfs_of(const char* root, struct statvfs* out) {
    ULARGE_INTEGER avail, total, freeb;
    if (!GetDiskFreeSpaceExA(root, &avail, &total, &freeb)) return fail_win();
    memset(out, 0, sizeof *out);
    out->f_bsize = out->f_frsize = 4096;
    out->f_blocks = total.QuadPart / 4096;
    out->f_bfree = freeb.QuadPart / 4096;
    out->f_bavail = avail.QuadPart / 4096;
    out->f_namemax = 255;
    return 0;
}
int statvfs(const char* path, struct statvfs* out) {
    char full[PATH_MAX];
    if (!_fullpath(full, path, sizeof full)) { errno = ENOENT; return -1; }
    /* The directory that exists: the volume query wants one. */
    for (;;) {
        DWORD a = GetFileAttributesA(full);
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) break;
        char* s = strrchr(full, '\\');
        if (!s) { errno = ENOENT; return -1; }
        if (s == full + 2 && full[1] == ':') { s[1] = '\0'; break; }
        *s = '\0';
    }
    return vfs_of(full, out);
}
int fstatvfs(int fd, struct statvfs* out) {
    HANDLE h = fd_handle(fd);
    char full[PATH_MAX];
    if (h == INVALID_HANDLE_VALUE || !GetFinalPathNameByHandleA(h, full, sizeof full, FILE_NAME_NORMALIZED)) {
        errno = EBADF;
        return -1;
    }
    const char* p = strncmp(full, "\\\\?\\", 4) == 0 ? full + 4 : full;
    return statvfs(p, out);
}
int fstatfs(int fd, struct statfs* out) {
    struct statvfs v;
    if (fstatvfs(fd, &v) != 0) return -1;
    memset(out, 0, sizeof *out);
    out->f_type = 0x5346544e;      /* NTFS; never tmpfs */
    out->f_bsize = (long long)v.f_bsize;
    out->f_blocks = v.f_blocks;
    out->f_bfree = v.f_bfree;
    out->f_bavail = v.f_bavail;
    return 0;
}

/* ------------------------------------------------------------------ time */
static HANDLE hires_timer(void) {
    static __declspec(thread) HANDLE t = NULL;
    static __declspec(thread) int tried = 0;
    if (!tried) {
        tried = 1;
        t = CreateWaitableTimerExW(NULL, NULL, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    }
    return t;
}
static void sleep_ns(long long ns) {
    if (ns <= 0) { SwitchToThread(); return; }
    HANDLE t = hires_timer();
    if (t) {
        LARGE_INTEGER due;
        due.QuadPart = -(ns / 100 > 0 ? ns / 100 : 1);
        if (SetWaitableTimer(t, &due, 0, NULL, NULL, FALSE)) {
            WaitForSingleObject(t, INFINITE);
            return;
        }
    }
    Sleep((DWORD)((ns + 999999) / 1000000));
}
unsigned sleep(unsigned seconds) { Sleep(seconds * 1000u); return 0; }
int usleep(useconds_t us) { sleep_ns((long long)us * 1000); return 0; }
int nanosleep(const struct timespec* req, struct timespec* rem) {
    if (!req) { errno = EINVAL; return -1; }
    sleep_ns((long long)req->tv_sec * 1000000000LL + req->tv_nsec);
    if (rem) { rem->tv_sec = 0; rem->tv_nsec = 0; }
    return 0;
}
int clock_gettime(clockid_t id, struct timespec* out) {
    if (!out) { errno = EINVAL; return -1; }
    if (id == CLOCK_REALTIME) {
        FILETIME ft;
        GetSystemTimePreciseAsFileTime(&ft);
        unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        t -= 116444736000000000ULL;
        out->tv_sec = (time_t)(t / 10000000ULL);
        out->tv_nsec = (long)((t % 10000000ULL) * 100);
        return 0;
    }
    if (id == CLOCK_PROCESS_CPUTIME_ID || id == CLOCK_THREAD_CPUTIME_ID) {
        FILETIME c, e, k, u;
        BOOL ok = id == CLOCK_PROCESS_CPUTIME_ID ? GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)
                                                 : GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u);
        if (!ok) return fail_win();
        unsigned long long t = (((unsigned long long)k.dwHighDateTime << 32) | k.dwLowDateTime) +
                               (((unsigned long long)u.dwHighDateTime << 32) | u.dwLowDateTime);
        out->tv_sec = (time_t)(t / 10000000ULL);
        out->tv_nsec = (long)((t % 10000000ULL) * 100);
        return 0;
    }
    static LARGE_INTEGER freq;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    out->tv_sec = (time_t)(now.QuadPart / freq.QuadPart);
    out->tv_nsec = (long)((now.QuadPart % freq.QuadPart) * 1000000000LL / freq.QuadPart);
    return 0;
}
int gettimeofday(struct timeval* tv, void* tz) {
    (void)tz;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    tv->tv_sec = (long)ts.tv_sec;
    tv->tv_usec = (long)(ts.tv_nsec / 1000);
    return 0;
}
struct tm* localtime_r(const time_t* t, struct tm* out) { return localtime_s(out, t) == 0 ? out : NULL; }
struct tm* gmtime_r(const time_t* t, struct tm* out) { return gmtime_s(out, t) == 0 ? out : NULL; }
time_t timegm(struct tm* tm) { return _mkgmtime(tm); }

/* ------------------------------------------------------------------ process */
int setenv(const char* name, const char* value, int overwrite) {
    if (!overwrite && getenv(name)) return 0;
    return _putenv_s(name, value ? value : "") == 0 ? 0 : -1;
}
int unsetenv(const char* name) { return _putenv_s(name, "") == 0 ? 0 : -1; }
long long sysconf(int name) {
    switch (name) {
        case _SC_PAGESIZE: return 4096;
        case _SC_PHYS_PAGES: case _SC_AVPHYS_PAGES: {
            MEMORYSTATUSEX m;
            m.dwLength = sizeof m;
            if (!GlobalMemoryStatusEx(&m)) return -1;
            return (long long)((name == _SC_PHYS_PAGES ? m.ullTotalPhys : m.ullAvailPhys) / 4096);
        }
        case _SC_NPROCESSORS_ONLN: case _SC_NPROCESSORS_CONF:
            return (long long)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        case _SC_CLK_TCK: return 100;
        default: errno = EINVAL; return -1;
    }
}
int   getpagesize(void) { return 4096; }
uid_t getuid(void) { return 1000; }
uid_t geteuid(void) { return 1000; }
pid_t getppid(void) { return 0; }
pid_t gettid(void) { return (pid_t)GetCurrentThreadId(); }
int kill(pid_t pid, int sig) {
    HANDLE h = OpenProcess(sig == 0 ? PROCESS_QUERY_LIMITED_INFORMATION : PROCESS_TERMINATE, FALSE, (DWORD)pid);
    if (!h) { errno = GetLastError() == ERROR_ACCESS_DENIED ? EPERM : ESRCH; return -1; }
    int rc = 0;
    if (sig == 0) {
        DWORD code = 0;
        if (GetExitCodeProcess(h, &code) && code != STILL_ACTIVE) { errno = ESRCH; rc = -1; }
    } else if (!TerminateProcess(h, 128u + (unsigned)sig)) {
        rc = fail_win();
    }
    CloseHandle(h);
    return rc;
}
pid_t fork(void) { errno = ENOSYS; return -1; }
pid_t waitpid(pid_t pid, int* status, int options) {
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) { errno = ECHILD; return -1; }
    DWORD w = WaitForSingleObject(h, (options & WNOHANG) ? 0 : INFINITE);
    if (w == WAIT_TIMEOUT) { CloseHandle(h); return 0; }
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    if (status) *status = (int)((code & 0xff) << 8);
    return pid;
}
int getrlimit(int what, struct rlimit* out) {
    (void)what;
    out->rlim_cur = out->rlim_max = RLIM_INFINITY;
    return 0;
}
int setrlimit(int what, const struct rlimit* in) { (void)what; (void)in; return 0; }

/* ------------------------------------------------------------------ signals */
int sigemptyset(sigset_t* s) { *s = 0; return 0; }
int sigfillset(sigset_t* s) { *s = ~0ULL; return 0; }
int sigaddset(sigset_t* s, int sig) { *s |= 1ULL << (sig & 63); return 0; }

static void (*g_siginfo[NSIG])(int, siginfo_t*, void*);
static void siginfo_bridge(int sig) {
    siginfo_t si;
    memset(&si, 0, sizeof si);
    si.si_signo = sig;
    if (sig >= 0 && sig < NSIG && g_siginfo[sig]) g_siginfo[sig](sig, &si, NULL);
}
int sigaction(int sig, const struct sigaction* act, struct sigaction* old) {
    if (old) memset(old, 0, sizeof *old);
    if (!act) return 0;
    switch (sig) {
        case SIGINT: case SIGTERM: case SIGABRT: case SIGSEGV: case SIGILL: case SIGFPE: case SIGBREAK:
            break;
        default:
            return 0;     /* a signal Windows never raises: accepted, never delivered */
    }
    if (act->sa_flags & SA_SIGINFO) {
        g_siginfo[sig] = act->sa_sigaction;
        return signal(sig, siginfo_bridge) == SIG_ERR ? -1 : 0;
    }
    return signal(sig, act->sa_handler) == SIG_ERR ? -1 : 0;
}

/* ------------------------------------------------------------------ strings */
int strcasecmp(const char* a, const char* b) { return _stricmp(a, b); }
int strncasecmp(const char* a, const char* b, size_t n) { return _strnicmp(a, b, n); }
char* strndup(const char* s, size_t n) {
    size_t len = strnlen(s, n);
    char* p = (char*)malloc(len + 1);
    if (!p) return NULL;
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}
void* memmem(const void* hay, size_t hn, const void* needle, size_t nn) {
    if (!nn) return (void*)hay;
    if (hn < nn) return NULL;
    const unsigned char* h = (const unsigned char*)hay;
    const unsigned char* nd = (const unsigned char*)needle;
    const unsigned char* end = h + hn - nn;
    for (; h <= end; ++h) {
        h = (const unsigned char*)memchr(h, nd[0], (size_t)(end - h) + 1);
        if (!h) return NULL;
        if (memcmp(h, nd, nn) == 0) return (void*)h;
    }
    return NULL;
}
char* strcasestr(const char* hay, const char* needle) {
    size_t nn = strlen(needle);
    if (!nn) return (char*)hay;
    for (; *hay; ++hay)
        if (_strnicmp(hay, needle, nn) == 0) return (char*)hay;
    return NULL;
}
char* strsep(char** s, const char* delim) {
    char* start = *s;
    if (!start) return NULL;
    char* e = start + strcspn(start, delim);
    if (*e) { *e = '\0'; *s = e + 1; } else { *s = NULL; }
    return start;
}

/* ------------------------------------------------------------------ memory
 *
 * Anonymous mappings are VirtualAlloc regions: PROT_NONE reserves, anything else commits. A
 * MAP_FIXED request inside a reservation commits (fresh zero pages) or, with PROT_NONE, decommits,
 * which is the reserve/back/unback pattern the tree's elastic ranges use. File mappings are views
 * of a section; the view starts at the 64 KiB boundary below the requested offset. */
static DWORD page_prot(int prot, int copy) {
    if (prot == PROT_NONE) return PAGE_NOACCESS;
    if (prot & PROT_WRITE) return copy ? PAGE_WRITECOPY : PAGE_READWRITE;
    return PAGE_READONLY;
}
static size_t page_up(size_t n) { return (n + 4095) & ~(size_t)4095; }

void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t off) {
    if (!len) { errno = EINVAL; return MAP_FAILED; }
    if (flags & MAP_ANONYMOUS) {
        void* p;
        if (flags & MAP_FIXED) {
            if (prot == PROT_NONE) {
                /* Give the pages back, keep the addresses. */
                if (!VirtualFree(addr, page_up(len), MEM_DECOMMIT)) { fail_win(); return MAP_FAILED; }
                return addr;
            }
            /* Fresh zero pages even over ones that were backed. */
            VirtualFree(addr, page_up(len), MEM_DECOMMIT);
            p = VirtualAlloc(addr, page_up(len), MEM_COMMIT, PAGE_READWRITE);
            if (!p) p = VirtualAlloc(addr, page_up(len), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        } else if (prot == PROT_NONE) {
            p = VirtualAlloc(NULL, page_up(len), MEM_RESERVE, PAGE_NOACCESS);
        } else {
            p = VirtualAlloc(NULL, page_up(len), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        }
        if (!p) { fail_win(); return MAP_FAILED; }
        if (prot != PROT_NONE && !(prot & PROT_WRITE)) {
            DWORD old;
            VirtualProtect(p, page_up(len), PAGE_READONLY, &old);
        }
        return p;
    }
    if (flags & MAP_FIXED) { errno = ENOSYS; return MAP_FAILED; }
    HANDLE h = fd_handle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return MAP_FAILED; }
    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(h, &fsz)) { fail_win(); return MAP_FAILED; }
    const int priv = (flags & MAP_PRIVATE) != 0;
    const int wr = (prot & PROT_WRITE) != 0;
    unsigned long long end = (unsigned long long)off + len;
    /* A shared writable mapping may reach past the end and grows the file, as ftruncate would
     * have had to on POSIX; any other is cut at the end of the file. */
    unsigned long long maxsz = 0;
    if (wr && !priv) {
        if (end > (unsigned long long)fsz.QuadPart) maxsz = end;
    } else if (end > (unsigned long long)fsz.QuadPart) {
        if ((unsigned long long)off >= (unsigned long long)fsz.QuadPart) { errno = EINVAL; return MAP_FAILED; }
        len = (size_t)((unsigned long long)fsz.QuadPart - (unsigned long long)off);
    }
    HANDLE sec = CreateFileMappingA(h, NULL, (wr && !priv) ? PAGE_READWRITE : PAGE_READONLY,
                                    (DWORD)(maxsz >> 32), (DWORD)(maxsz & 0xffffffffu), NULL);
    if (!sec) { fail_win(); return MAP_FAILED; }
    const unsigned long long base = (unsigned long long)off & ~0xffffULL;
    const size_t lead = (size_t)((unsigned long long)off - base);
    DWORD access = wr ? (priv ? FILE_MAP_COPY : FILE_MAP_WRITE) : FILE_MAP_READ;
    void* v = MapViewOfFile(sec, access, (DWORD)(base >> 32), (DWORD)(base & 0xffffffffu), len + lead);
    DWORD e = GetLastError();
    CloseHandle(sec);
    if (!v) { errno = win_errno(e); return MAP_FAILED; }
    if (prot == PROT_NONE) {
        DWORD old;
        VirtualProtect(v, len + lead, PAGE_NOACCESS, &old);
    }
    return (char*)v + lead;
}

int munmap(void* addr, size_t len) {
    MEMORY_BASIC_INFORMATION mi;
    if (!addr || !VirtualQuery(addr, &mi, sizeof mi) || mi.State == MEM_FREE) { errno = EINVAL; return -1; }
    if (mi.Type == MEM_MAPPED || mi.Type == MEM_IMAGE) {
        if (!UnmapViewOfFile(mi.AllocationBase)) return fail_win();
        return 0;
    }
    /* The whole reservation: release it. A part of one: return the pages, keep the addresses. */
    char* base = (char*)mi.AllocationBase;
    char* p = base;
    for (;;) {
        MEMORY_BASIC_INFORMATION m2;
        if (!VirtualQuery(p, &m2, sizeof m2) || m2.AllocationBase != (void*)base) break;
        p += m2.RegionSize;
    }
    const size_t whole = (size_t)(p - base);
    if ((char*)addr == base && page_up(len) >= whole) {
        if (!VirtualFree(base, 0, MEM_RELEASE)) return fail_win();
        return 0;
    }
    if (!VirtualFree(addr, page_up(len), MEM_DECOMMIT)) return fail_win();
    return 0;
}

int mprotect(void* addr, size_t len, int prot) {
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(addr, &mi, sizeof mi)) { errno = EINVAL; return -1; }
    if (mi.Type == MEM_PRIVATE && prot != PROT_NONE) {
        /* Reserved-only pages become accessible by committing them. */
        if (!VirtualAlloc(addr, page_up(len), MEM_COMMIT, page_prot(prot, 0))) return fail_win();
        return 0;
    }
    DWORD old;
    const int copy = mi.Type == MEM_MAPPED && (mi.Protect & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)) != 0;
    if (!VirtualProtect(addr, len, page_prot(prot, copy), &old)) return fail_win();
    return 0;
}

int madvise(void* addr, size_t len, int advice) {
    if (advice == MADV_WILLNEED) {
        WIN32_MEMORY_RANGE_ENTRY r;
        r.VirtualAddress = addr;
        r.NumberOfBytes = len;
        PrefetchVirtualMemory(GetCurrentProcess(), 1, &r, 0);
    }
    return 0;
}
int posix_madvise(void* addr, size_t len, int advice) { return madvise(addr, len, advice); }
int msync(void* addr, size_t len, int flags) {
    (void)flags;
    return FlushViewOfFile(addr, len) ? 0 : fail_win();
}
int mlock(const void* addr, size_t len) {
    if (VirtualLock((void*)addr, len)) return 0;
    /* The working-set quota is the usual refusal; raise it by what was asked and retry once. */
    SIZE_T lo = 0, hi = 0;
    if (GetProcessWorkingSetSize(GetCurrentProcess(), &lo, &hi) &&
        SetProcessWorkingSetSize(GetCurrentProcess(), lo + len + (64u << 20), hi + len + (128u << 20)) &&
        VirtualLock((void*)addr, len))
        return 0;
    return fail_win();
}
int mlock2(const void* addr, size_t len, unsigned flags) {
    /* Lock-on-fault has no counterpart; the pages stay ordinary, which costs nothing but the
     * guarantee. */
    if (flags & MLOCK_ONFAULT) return 0;
    return mlock(addr, len);
}
int munlock(const void* addr, size_t len) {
    VirtualUnlock((void*)addr, len);
    return 0;
}
int mincore(void* addr, size_t len, unsigned char* vec) {
    const size_t pages = page_up(len) / 4096;
    for (size_t i = 0; i < pages; ++i) {
        PSAPI_WORKING_SET_EX_INFORMATION w;
        w.VirtualAddress = (char*)addr + i * 4096;
        w.VirtualAttributes.Flags = 0;
        vec[i] = (QueryWorkingSetEx(GetCurrentProcess(), &w, sizeof w) && w.VirtualAttributes.Valid) ? 1 : 0;
    }
    return 0;
}
void* mremap(void* old, size_t old_len, size_t new_len, int flags, ...) {
    (void)old; (void)old_len; (void)new_len; (void)flags;
    errno = ENOSYS;
    return MAP_FAILED;
}
int posix_memalign(void** out, size_t align, size_t n) {
    void* p = _aligned_malloc(n ? n : 1, align);
    if (!p) return ENOMEM;
    *out = p;
    return 0;
}

/* ------------------------------------------------------------------ dynamic loading */
static __declspec(thread) char g_dlerr[512];
static __declspec(thread) int  g_dlerr_set;

static void dl_fail(const char* what, const char* arg) {
    DWORD e = GetLastError();
    char msg[256] = "";
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0, msg, sizeof msg, NULL);
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r' || msg[n - 1] == ' ' || msg[n - 1] == '.')) msg[--n] = '\0';
    _snprintf_s(g_dlerr, sizeof g_dlerr, _TRUNCATE, "%s(%s): %s (error %lu)", what, arg ? arg : "", msg, (unsigned long)e);
    g_dlerr_set = 1;
}
void* dlopen(const char* path, int flags) {
    if (!path) return (void*)GetModuleHandleA(NULL);
    char win[PATH_MAX];
    size_t n = strlen(path);
    if (n >= sizeof win) { SetLastError(ERROR_FILENAME_EXCED_RANGE); dl_fail("dlopen", path); return NULL; }
    for (size_t i = 0; i <= n; ++i) win[i] = path[i] == '/' ? '\\' : path[i];
    if (flags & RTLD_NOLOAD) {
        HMODULE m = GetModuleHandleA(win);
        if (!m) {
            const char* leaf = strrchr(win, '\\');
            m = GetModuleHandleA(leaf ? leaf + 1 : win);
        }
        if (!m) { dl_fail("dlopen", path); return NULL; }
        /* A reference of our own, as a POSIX dlopen takes, so the caller's dlclose balances. */
        HMODULE again = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)m, &again);
        return (void*)m;
    }
    char full[PATH_MAX];
    const char* use = win;
    if (_fullpath(full, win, sizeof full) && GetFileAttributesA(full) != INVALID_FILE_ATTRIBUTES) use = full;
    /* The altered search path looks for the library's own dependencies beside it first. */
    HMODULE m = LoadLibraryExA(use, NULL, use == full ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
    if (!m) { dl_fail("dlopen", path); return NULL; }
    return (void*)m;
}
void* dlsym(void* handle, const char* name) {
    FARPROC p = NULL;
    if (handle == RTLD_DEFAULT || handle == RTLD_NEXT) {
        p = GetProcAddress(GetModuleHandleA(NULL), name);
        if (!p) {
            HMODULE mods[1024];
            DWORD need = 0;
            if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) {
                const DWORD n = need / sizeof(HMODULE) < 1024 ? need / sizeof(HMODULE) : 1024;
                for (DWORD i = 0; i < n && !p; ++i) p = GetProcAddress(mods[i], name);
            }
        }
    } else {
        p = GetProcAddress((HMODULE)handle, name);
    }
    if (!p) { dl_fail("dlsym", name); return NULL; }
    return (void*)(intptr_t)p;
}
int dlclose(void* handle) {
    if (!handle || handle == (void*)GetModuleHandleA(NULL)) return 0;
    if (!FreeLibrary((HMODULE)handle)) { dl_fail("dlclose", ""); return -1; }
    return 0;
}
char* dlerror(void) {
    if (!g_dlerr_set) return NULL;
    g_dlerr_set = 0;
    return g_dlerr;
}
int dladdr(const void* addr, Dl_info* out) {
    static __declspec(thread) char name[PATH_MAX];
    HMODULE m = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)addr, &m) || !m)
        return 0;
    DWORD n = GetModuleFileNameA(m, name, sizeof name);
    if (!n) return 0;
    for (DWORD i = 0; i < n; ++i) if (name[i] == '\\') name[i] = '/';
    out->dli_fname = name;
    out->dli_fbase = (void*)m;
    out->dli_sname = NULL;
    out->dli_saddr = NULL;
    return 1;
}

/* ------------------------------------------------------------------ directories */
struct rad_w32_dir {
    HANDLE           h;
    WIN32_FIND_DATAA fd;
    int              first;
    struct dirent    ent;
};
DIR* opendir(const char* path) {
    if (!path || !*path) { errno = ENOENT; return NULL; }
    char pat[PATH_MAX];
    size_t n = strlen(path);
    if (n + 3 >= sizeof pat) { errno = ENAMETOOLONG; return NULL; }
    memcpy(pat, path, n);
    if (pat[n - 1] != '/' && pat[n - 1] != '\\') pat[n++] = '\\';
    pat[n++] = '*';
    pat[n] = '\0';
    DIR* d = (DIR*)calloc(1, sizeof *d);
    if (!d) { errno = ENOMEM; return NULL; }
    d->h = FindFirstFileA(pat, &d->fd);
    if (d->h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        free(d);
        errno = e == ERROR_DIRECTORY ? ENOTDIR : win_errno(e);
        return NULL;
    }
    d->first = 1;
    return d;
}
struct dirent* readdir(DIR* d) {
    if (!d) { errno = EBADF; return NULL; }
    if (!d->first && !FindNextFileA(d->h, &d->fd)) return NULL;
    d->first = 0;
    d->ent.d_ino = 1;
    d->ent.d_type = (d->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? DT_DIR : DT_REG;
    strncpy(d->ent.d_name, d->fd.cFileName, sizeof d->ent.d_name - 1);
    d->ent.d_name[sizeof d->ent.d_name - 1] = '\0';
    return &d->ent;
}
int closedir(DIR* d) {
    if (!d) { errno = EBADF; return -1; }
    FindClose(d->h);
    free(d);
    return 0;
}

/* ------------------------------------------------------------------ threads and CPUs */
int rad_w32_cpu_count(const cpu_set_t* s) {
    int n = 0;
    for (int i = 0; i < 16; ++i) n += (int)__popcnt64(s->bits[i]);
    return n;
}
pthread_t pthread_self(void) { return (pthread_t)GetCurrentThread(); }
int pthread_setname_np(pthread_t t, const char* name) {
    typedef HRESULT (WINAPI *SetDesc)(HANDLE, PCWSTR);
    static SetDesc fn;
    static int looked;
    if (!looked) {
        looked = 1;
        HMODULE k = GetModuleHandleA("kernelbase.dll");
        if (k) fn = (SetDesc)(intptr_t)GetProcAddress(k, "SetThreadDescription");
    }
    if (!fn || !name) return 0;
    wchar_t w[64];
    int n = MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 64);
    if (n <= 0) return 0;
    fn((HANDLE)t, w);
    return 0;
}
int pthread_setaffinity_np(pthread_t t, size_t size, const cpu_set_t* set) {
    (void)size;
    if (!set->bits[0]) { errno = EINVAL; return EINVAL; }
    return SetThreadAffinityMask((HANDLE)t, (DWORD_PTR)set->bits[0]) ? 0 : EINVAL;
}
int pthread_getaffinity_np(pthread_t t, size_t size, cpu_set_t* set) {
    (void)t;
    return sched_getaffinity(0, size, set);
}
int sched_getaffinity(pid_t pid, size_t size, cpu_set_t* set) {
    (void)pid; (void)size;
    DWORD_PTR proc = 0, sys = 0;
    memset(set, 0, sizeof *set);
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys)) return fail_win();
    set->bits[0] = (unsigned long long)proc;
    return 0;
}
int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t* set) {
    (void)pid; (void)size;
    return SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)set->bits[0]) ? 0 : fail_win();
}
int sched_yield(void) { SwitchToThread(); return 0; }
int sched_getcpu(void) { return (int)GetCurrentProcessorNumber(); }

void rad_w32_futex_wait(void* word, unsigned expected, long long ms) {
    WaitOnAddress(word, &expected, sizeof expected, ms < 0 ? INFINITE : (DWORD)ms);
}
void rad_w32_futex_wake_all(void* word) { WakeByAddressAll(word); }

int ioctl(int fd, unsigned long request, ...) {
    if (request == TIOCGWINSZ) {
        va_list ap;
        va_start(ap, request);
        struct winsize* ws = va_arg(ap, struct winsize*);
        va_end(ap);
        CONSOLE_SCREEN_BUFFER_INFO ci;
        HANDLE h = fd_handle(fd);
        if (h != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h, &ci)) {
            memset(ws, 0, sizeof *ws);
            ws->ws_col = (unsigned short)(ci.srWindow.Right - ci.srWindow.Left + 1);
            ws->ws_row = (unsigned short)(ci.srWindow.Bottom - ci.srWindow.Top + 1);
            return 0;
        }
    }
    errno = ENOTTY;
    return -1;
}

int backtrace(void** frames, int cap) {
    return (int)CaptureStackBackTrace(1, (DWORD)(cap > 62 ? 62 : cap), frames, NULL);
}
char** backtrace_symbols(void* const* frames, int n) {
    char** out = (char**)malloc((size_t)n * (sizeof(char*) + 24) + 1);
    if (!out) return NULL;
    char* text = (char*)(out + n);
    for (int i = 0; i < n; ++i) {
        out[i] = text + (size_t)i * 24;
        _snprintf_s(out[i], 24, _TRUNCATE, "%p", frames[i]);
    }
    return out;
}
void backtrace_symbols_fd(void* const* frames, int n, int fd) {
    for (int i = 0; i < n; ++i) {
        char line[512];
        Dl_info di;
        int len;
        if (dladdr(frames[i], &di))
            len = _snprintf_s(line, sizeof line, _TRUNCATE, "%s(+0x%llx) [%p]\n", di.dli_fname,
                              (unsigned long long)((char*)frames[i] - (char*)di.dli_fbase), frames[i]);
        else
            len = _snprintf_s(line, sizeof line, _TRUNCATE, "[%p]\n", frames[i]);
        if (len > 0) _write(fd, line, (unsigned)len);
    }
}

const char* rad_w32_exe_dir(void) {
    static char dir[PATH_MAX];
    if (!dir[0]) {
        char tmp[PATH_MAX];
        DWORD n = GetModuleFileNameA(NULL, tmp, sizeof tmp);
        if (!n || n >= sizeof tmp) return ".";
        for (DWORD i = 0; i < n; ++i) if (tmp[i] == '\\') tmp[i] = '/';
        char* s = strrchr(tmp, '/');
        if (s) *s = '\0';
        strcpy(dir, tmp);
    }
    return dir;
}

const char* rad_w32_default_home(void) {
    static char home[PATH_MAX];
    static int looked;
    if (!looked) {
        looked = 1;
        static const char* const rel[] = { "/../radiance_home", "/../share/radiance" };
        for (int i = 0; i < 2 && !home[0]; ++i) {
            char tmp[PATH_MAX], full[PATH_MAX];
            _snprintf_s(tmp, sizeof tmp, _TRUNCATE, "%s%s", rad_w32_exe_dir(), rel[i]);
            DWORD a = GetFileAttributesA(tmp);
            if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (!_fullpath(full, tmp, sizeof full)) continue;
            for (char* c = full; *c; ++c) if (*c == '\\') *c = '/';
            strcpy(home, full);
        }
    }
    return home[0] ? home : NULL;
}

/* ------------------------------------------------------------------ process-wide defaults
 * Binary streams by default (the tree opens "r"/"w" and means bytes), a 1 ms scheduler tick so
 * short sleeps are short, and UTF-8 on the console. Runs once per module that links this file;
 * all of it is idempotent. */
static void __cdecl rad_w32_init(void) {
    _set_fmode(_O_BINARY);
    HMODULE mm = LoadLibraryA("winmm.dll");
    if (mm) {
        typedef UINT (WINAPI *Tbp)(UINT);
        Tbp fn = (Tbp)(intptr_t)GetProcAddress(mm, "timeBeginPeriod");
        if (fn) fn(1);
    }
    SetConsoleOutputCP(CP_UTF8);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
}
#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU")) __attribute__((used)) void (__cdecl *rad_w32_init_)(void) = rad_w32_init;
