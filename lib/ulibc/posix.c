struct timezone;

#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <syscall.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>
#include <sys/times.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <dirent.h>
#include <termios.h>
#include <wchar.h>
#include <wctype.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <locale.h>
#include <sys/select.h>

int errno = 0;
char **environ = NULL;

#define ATEXIT_MAX 32

static void (*atexit_funcs[ATEXIT_MAX])(void);
static int atexit_count = 0;

static inline long syscall_errno(long ret) {
    if (ret < 0 && ret > -256) { errno = (int)-ret; return -1; }
    return ret;
}

static inline long syscall4(uint64_t n, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    register uint64_t r10 asm("r10") = a4;
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
                      : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

static inline long syscall0(uint64_t n) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

static inline long syscall1(uint64_t n, uint64_t a1) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n), "D"(a1) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

static inline long syscall2(uint64_t n, uint64_t a1, uint64_t a2) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

static inline long syscall3(uint64_t n, uint64_t a1, uint64_t a2, uint64_t a3) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

static inline long syscall5(uint64_t n, uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5) {
    register uint64_t r10 asm("r10") = a4;
    register uint64_t r8 asm("r8") = a5;
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret)
                      : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
                      : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

static inline long syscall6(uint64_t n, uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    register uint64_t r10 asm("r10") = a4;
    register uint64_t r8 asm("r8") = a5;
    register uint64_t r9 asm("r9") = a6;
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret)
                      : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
                      : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

const char *const sys_siglist[NSIG] = {
    [0] = "Signal 0",
    [SIGHUP] = "Hangup",
    [SIGINT] = "Interrupt",
    [SIGQUIT] = "Quit",
    [SIGILL] = "Illegal instruction",
    [SIGTRAP] = "Trace/breakpoint trap",
    [SIGABRT] = "Aborted",
    [SIGBUS] = "Bus error",
    [SIGFPE] = "Floating point exception",
    [SIGKILL] = "Killed",
    [SIGUSR1] = "User defined signal 1",
    [SIGSEGV] = "Segmentation fault",
    [SIGUSR2] = "User defined signal 2",
    [SIGPIPE] = "Broken pipe",
    [SIGALRM] = "Alarm clock",
    [SIGTERM] = "Terminated",
    [SIGSTKFLT] = "Stack fault",
    [SIGCHLD] = "Child exited",
    [SIGCONT] = "Continued",
    [SIGSTOP] = "Stopped (signal)",
    [SIGTSTP] = "Stopped",
    [SIGTTIN] = "Stopped (tty input)",
    [SIGTTOU] = "Stopped (tty output)",
    [SIGURG] = "Urgent I/O condition",
    [SIGXCPU] = "CPU time limit exceeded",
    [SIGXFSZ] = "File size limit exceeded",
    [SIGVTALRM] = "Virtual timer expired",
    [SIGPROF] = "Profiling timer expired",
    [SIGWINCH] = "Window changed",
    [SIGIO] = "I/O possible",
    [SIGPWR] = "Power failure",
    [SIGSYS] = "Bad system call",
    [34] = "Real-time signal 0",
    [35] = "Real-time signal 1",
    [36] = "Real-time signal 2",
    [37] = "Real-time signal 3",
    [38] = "Real-time signal 4",
    [39] = "Real-time signal 5",
    [40] = "Real-time signal 6",
    [41] = "Real-time signal 7",
    [42] = "Real-time signal 8",
    [43] = "Real-time signal 9",
    [44] = "Real-time signal 10",
    [45] = "Real-time signal 11",
    [46] = "Real-time signal 12",
    [47] = "Real-time signal 13",
    [48] = "Real-time signal 14",
    [49] = "Real-time signal 15",
    [50] = "Real-time signal 16",
    [51] = "Real-time signal 17",
    [52] = "Real-time signal 18",
    [53] = "Real-time signal 19",
    [54] = "Real-time signal 20",
    [55] = "Real-time signal 21",
    [56] = "Real-time signal 22",
    [57] = "Real-time signal 23",
    [58] = "Real-time signal 24",
    [59] = "Real-time signal 25",
    [60] = "Real-time signal 26",
    [61] = "Real-time signal 27",
    [62] = "Real-time signal 28",
    [63] = "Real-time signal 29",
    [64] = "Real-time signal 30",
};

char *strsignal(int sig) {
    if (sig > 0 && sig < NSIG && sys_siglist[sig])
        return (char *)sys_siglist[sig];
    return "Unknown signal";
}

ssize_t read(int fd, void* buf, size_t count) {
    ssize_t ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(0), "D"(fd), "S"(buf), "d"(count) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

ssize_t write(int fd, const void* buf, size_t count) {
    ssize_t ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(1), "D"(fd), "S"(buf), "d"(count) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

int close(int fd) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(3), "D"(fd) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

int open(const char* pathname, int flags, ...) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(2), "D"(pathname), "S"(flags) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

int execve(const char* filename, char* const argv[], char* const envp[]) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(59), "D"(filename), "S"(argv), "d"(envp) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

int execv(const char *path, char *const argv[]) {
    char *env[] = { 0 };
    return execve(path, argv, env);
}

pid_t fork(void) {
    pid_t ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(57) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

pid_t vfork(void) {
    return fork();
}

int nanosleep(const struct timespec *req, struct timespec *rem) {
    (void)rem;
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(35), "D"(req), "S"(rem) : "rcx", "r11", "memory");
    return syscall_errno(ret);
}

unsigned int sleep(unsigned int seconds) {
    struct timespec req;
    req.tv_sec = (time_t)seconds;
    req.tv_nsec = 0;
    if (nanosleep(&req, NULL) < 0) return (unsigned int)req.tv_sec;
    return 0;
}

int usleep(unsigned int usec) {
    struct timespec req;
    req.tv_sec = usec / 1000000;
    req.tv_nsec = (long)(usec % 1000000) * 1000L;
    return nanosleep(&req, NULL);
}

pid_t getpid(void) {
    ssize_t ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(39) : "rcx", "r11", "memory");
    return (pid_t)syscall_errno(ret);
}

pid_t getppid(void) {
    return (pid_t)syscall0(110);
}

uid_t getuid(void) {
    return (uid_t)syscall0(102);
}

gid_t getgid(void) {
    return (gid_t)syscall0(104);
}

uid_t geteuid(void) {
    return (uid_t)syscall0(107);
}

gid_t getegid(void) {
    return (gid_t)syscall0(108);
}

int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact) {
    return (int)syscall4(13, (uint64_t)signum, (uint64_t)act, (uint64_t)oldact, 8);
}

int kill(pid_t pid, int sig) {
    return (int)syscall2(62, (uint64_t)pid, (uint64_t)sig);
}

int getgroups(int size, gid_t list[]) {
    return 0;
}

clock_t times(struct tms *buf) {
    return 0;
}

int atexit(void (*function)(void)) {
    if (atexit_count >= ATEXIT_MAX) {
        return -1; 
    }
    atexit_funcs[atexit_count++] = function;
    return 0;
}

void atexit_handle_exit(void) {
    while (atexit_count > 0) {
        atexit_funcs[--atexit_count]();
    }
}

int fstat(int fd, struct stat* statbuf) {
    return (int)syscall2(5, (uint64_t)fd, (uint64_t)statbuf);
}

int stat(const char* pathname, struct stat* statbuf) {
    return (int)syscall2(4, (uint64_t)pathname, (uint64_t)statbuf);
}

int lstat(const char* pathname, struct stat* statbuf) {
    return (int)syscall2(6, (uint64_t)pathname, (uint64_t)statbuf);
}

int isatty(int fd) {
    if (fd >= 0 && fd <= 2) return 1;
    return 0;
}

int dup(int oldfd) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(32), "D"(oldfd) : "rcx", "r11", "memory");
    return ret;
}

int dup2(int oldfd, int newfd) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(33), "D"(oldfd), "S"(newfd) : "rcx", "r11", "memory");
    return ret;
}

int pipe(int pipefd[2]) {
    return -1;
}

int select(int nfds, fd_set *readfds, fd_set *writefds, 
           fd_set *exceptfds, struct timeval *timeout) {
    /* 
     * For now, we stub this to return 0 (timeout). 
     * This prevents the shell from hanging if it's in async mode.
     * In a real implementation, this would be a syscall:
     * return syscall(SYS_select, nfds, readfds, writefds, exceptfds, timeout);
     */
    return 0; 
}

void exit(int status) {
    // atexit_handle_exit();
    __asm__ volatile ("syscall" : : "a"(60), "D"(status) : "rcx", "r11", "memory");
    while(1);
}

void _exit(int status) {
    exit(status);
}

void abort(void) {
    exit(1);
}

int raise(int sig) {
    return kill(syscall0(39), sig);
}

int sigpending(sigset_t *set) {
    return (int)syscall2(127, (uint64_t)set, 8);
}

int sigaltstack(const void *ss, void *old_ss) {
    return (int)syscall2(131, (uint64_t)ss, (uint64_t)old_ss);
}

int sigsuspend(const sigset_t *mask) { return 0; }

char *stpncpy(char *dest, const char *src, size_t n) {
    size_t i;
    for (i = 0; i < n && src[i] != '\0'; i++)
        dest[i] = src[i];
    char *ret = dest + i;
    for (; i < n; i++)
        dest[i] = '\0';
    return ret;
}

int munmap(void *addr, size_t length) {
    return (int)syscall2(11, (uint64_t)addr, (uint64_t)length);
}

int mprotect(void *addr, size_t length, int prot) {
    return (int)syscall3(10, (uint64_t)addr, (uint64_t)length, (uint64_t)prot);
}

void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    long r = syscall6(9, (uint64_t)addr, (uint64_t)length, (uint64_t)prot,
                      (uint64_t)flags, (uint64_t)fd, (uint64_t)offset);
    return r < 0 && r > -256 ? MAP_FAILED : (void*)r;
}

int sigfillset(sigset_t *set) {
    if (set) *set = ~((sigset_t)0);
    return 0;
}

int sigemptyset(sigset_t *set) {
    if (set) *set = 0;
    return 0;
}

static sigset_t sig_bit(int signum) {
    if (signum < 1 || signum > 64) return 0;
    return (sigset_t)1ULL << (signum - 1);
}

int sigaddset(sigset_t *set, int signum) {
    if (!set || signum < 1 || signum > 64) { errno = EINVAL; return -1; }
    *set |= sig_bit(signum);
    return 0;
}

int sigdelset(sigset_t *set, int signum) {
    if (!set || signum < 1 || signum > 64) { errno = EINVAL; return -1; }
    *set &= ~sig_bit(signum);
    return 0;
}

int sigismember(const sigset_t *set, int signum) {
    if (!set || signum < 1 || signum > 64) { errno = EINVAL; return -1; }
    return (*set & sig_bit(signum)) != 0;
}

int gettimeofday(struct timeval *tv, struct timezone *tz) {
    if (tv) {
        tv->tv_sec = 0;
        tv->tv_usec = 0;
    }
    return 0;
}

int wait4(pid_t pid, int *status, int options, struct rusage *usage) {
    return (int)syscall3(61, (uint64_t)pid, (uint64_t)status, (uint64_t)options);
}

pid_t wait(int *status) {
    return wait4(-1, status, 0, NULL);
}

pid_t waitpid(pid_t pid, int *status, int options) {
    return wait4(pid, status, options, NULL);
}

pid_t wait3(int *status, int options, struct rusage *usage) {
    return wait4(-1, status, options, usage);
}

int access(const char *pathname, int mode) {
    return 0;
}

int chdir(const char *path) {
    return 0;
}

char *getcwd(char *buf, size_t size) {
    if (buf && size > 0) {
        strncpy(buf, "/", size);
    }
    return buf;
}



int fcntl(int fd, int cmd, ...) {
    return 0;
}

off_t lseek(int fd, off_t offset, int whence) {
    return 0;
}

int ioctl(int fd, unsigned long request, ...) {
    void* argp;

    __builtin_va_list ap;
    __builtin_va_start(ap, request);
    argp = __builtin_va_arg(ap, void*);
    __builtin_va_end(ap);

    return (int)sys_ioctl(fd, request, argp);
}

DIR *opendir(const char *name) {
    return NULL;
}

struct dirent *readdir(DIR *dirp) {
    return NULL;
}

int closedir(DIR *dirp) {
    return 0;
}

int iswblank(wint_t wc) {
    return wc == L' ' || wc == L'\t';
}

static const char *const errno_names[134] = {
    [0] = "Success",
    [EPERM] = "Operation not permitted",
    [ENOENT] = "No such file or directory",
    [ESRCH] = "No such process",
    [EINTR] = "Interrupted system call",
    [EIO] = "Input/output error",
    [ENXIO] = "No such device or address",
    [E2BIG] = "Argument list too long",
    [ENOEXEC] = "Exec format error",
    [EBADF] = "Bad file descriptor",
    [ECHILD] = "No child processes",
    [EAGAIN] = "Resource temporarily unavailable",
    [ENOMEM] = "Cannot allocate memory",
    [EACCES] = "Permission denied",
    [EFAULT] = "Bad address",
    [ENOTBLK] = "Block device required",
    [EBUSY] = "Device or resource busy",
    [EEXIST] = "File exists",
    [EXDEV] = "Invalid cross-device link",
    [ENODEV] = "No such device",
    [ENOTDIR] = "Not a directory",
    [EISDIR] = "Is a directory",
    [EINVAL] = "Invalid argument",
    [ENFILE] = "Too many open files in system",
    [EMFILE] = "Too many open files",
    [ENOTTY] = "Inappropriate ioctl for device",
    [ETXTBSY] = "Text file busy",
    [EFBIG] = "File too large",
    [ENOSPC] = "No space left on device",
    [ESPIPE] = "Illegal seek",
    [EROFS] = "Read-only file system",
    [EMLINK] = "Too many links",
    [EPIPE] = "Broken pipe",
    [EDOM] = "Numerical argument out of domain",
    [ERANGE] = "Numerical result out of range",
    [EDEADLK] = "Resource deadlock avoided",
    [ENAMETOOLONG] = "File name too long",
    [ENOLCK] = "No locks available",
    [ENOSYS] = "Function not implemented",
    [ENOTEMPTY] = "Directory not empty",
    [ELOOP] = "Too many levels of symbolic links",
    [ENOMSG] = "No message of desired type",
    [EIDRM] = "Identifier removed",
    [ECHRNG] = "Channel number out of range",
    [EL2NSYNC] = "Level 2 not synchronized",
    [EL3HLT] = "Level 3 halted",
    [EL3RST] = "Level 3 reset",
    [ELNRNG] = "Link number out of range",
    [EUNATCH] = "Protocol driver not attached",
    [ENOCSI] = "No CSI structure available",
    [EL2HLT] = "Level 2 halted",
    [EBADE] = "Invalid exchange",
    [EBADR] = "Invalid request descriptor",
    [EXFULL] = "Exchange full",
    [ENOANO] = "No anode",
    [EBADRQC] = "Invalid request code",
    [EBADSLT] = "Invalid slot",
    [EBFONT] = "Bad font file format",
    [ENOSTR] = "Device not a stream",
    [ENODATA] = "No data available",
    [ETIME] = "Timer expired",
    [ENOSR] = "Out of streams resources",
    [ENONET] = "Machine is not on the network",
    [ENOPKG] = "Package not installed",
    [EREMOTE] = "Object is remote",
    [ENOLINK] = "Link has been severed",
    [EADV] = "Advertise error",
    [ESRMNT] = "Srmount error",
    [ECOMM] = "Communication error on send",
    [EPROTO] = "Protocol error",
    [EMULTIHOP] = "Multihop attempted",
    [EDOTDOT] = "RFS specific error",
    [EBADMSG] = "Bad message",
    [EOVERFLOW] = "Value too large for defined data type",
    [ENOTUNIQ] = "Name not unique on network",
    [EBADFD] = "File descriptor in bad state",
    [EREMCHG] = "Remote address changed",
    [ELIBACC] = "Can not access a needed shared library",
    [ELIBBAD] = "Accessing a corrupted shared library",
    [ELIBSCN] = ".lib section in a.out corrupted",
    [ELIBMAX] = "Attempting to link in too many shared libraries",
    [ELIBEXEC] = "Cannot exec a shared library directly",
    [EILSEQ] = "Invalid or incomplete multibyte or wide character",
    [ERESTART] = "Interrupted system call should be restarted",
    [ESTRPIPE] = "Streams pipe error",
    [EUSERS] = "Too many users",
    [ENOTSOCK] = "Socket operation on non-socket",
    [EDESTADDRREQ] = "Destination address required",
    [EMSGSIZE] = "Message too long",
    [EPROTOTYPE] = "Protocol wrong type for socket",
    [ENOPROTOOPT] = "Protocol not available",
    [EPROTONOSUPPORT] = "Protocol not supported",
    [ESOCKTNOSUPPORT] = "Socket type not supported",
    [EOPNOTSUPP] = "Operation not supported",
    [EPFNOSUPPORT] = "Protocol family not supported",
    [EAFNOSUPPORT] = "Address family not supported by protocol",
    [EADDRINUSE] = "Address already in use",
    [EADDRNOTAVAIL] = "Cannot assign requested address",
    [ENETDOWN] = "Network is down",
    [ENETUNREACH] = "Network is unreachable",
    [ENETRESET] = "Network dropped connection on reset",
    [ECONNABORTED] = "Software caused connection abort",
    [ECONNRESET] = "Connection reset by peer",
    [ENOBUFS] = "No buffer space available",
    [EISCONN] = "Transport endpoint is already connected",
    [ENOTCONN] = "Transport endpoint is not connected",
    [ESHUTDOWN] = "Cannot send after transport endpoint shutdown",
    [ETOOMANYREFS] = "Too many references: cannot splice",
    [ETIMEDOUT] = "Connection timed out",
    [ECONNREFUSED] = "Connection refused",
    [EHOSTDOWN] = "Host is down",
    [EHOSTUNREACH] = "No route to host",
    [EALREADY] = "Operation already in progress",
    [EINPROGRESS] = "Operation now in progress",
    [ESTALE] = "Stale file handle",
    [EUCLEAN] = "Structure needs cleaning",
    [ENOTNAM] = "Not a XENIX named type file",
    [ENAVAIL] = "No XENIX semaphores available",
    [EISNAM] = "Is a named type file",
    [EREMOTEIO] = "Remote I/O error",
    [EDQUOT] = "Disk quota exceeded",
    [ENOMEDIUM] = "No medium found",
    [EMEDIUMTYPE] = "Wrong medium type",
    [ECANCELED] = "Operation canceled",
    [ENOKEY] = "Required key not available",
    [EKEYEXPIRED] = "Key has expired",
    [EKEYREVOKED] = "Key has been revoked",
    [EKEYREJECTED] = "Key was rejected by service",
    [EOWNERDEAD] = "Owner died",
    [ENOTRECOVERABLE] = "State not recoverable",
    [ERFKILL] = "Operation not possible due to RF-kill",
    [EHWPOISON] = "Memory page has hardware error",
};

char *strerror(int errnum) {
    if (errnum >= 0 && errnum < 134 && errno_names[errnum])
        return (char *)errno_names[errnum];
    return "Unknown error";
}

int atoi(const char *nptr) {
    return (int)strtoll(nptr, NULL, 10);
}

int fchmod(int fd, mode_t mode) {
    return 0; 
}

extern void __sigreturn_trampoline(void);

sighandler_t signal(int signum, sighandler_t handler) {
    struct sigaction act = {0}, old = {0};
    act.sa_handler = handler;
    act.sa_flags = SA_RESTORER;
    act.sa_restorer = __sigreturn_trampoline;
    if (sigaction(signum, &act, &old) < 0) return SIGERR;
    return old.sa_handler;
}

int tcgetattr(int fd, struct termios *termios_p) {
    return ioctl(fd, TCGETS, termios_p);
}

int tcsetattr(int fd, int optional_actions, const struct termios *termios_p) {
    (void)optional_actions;
    return ioctl(fd, TCSETS, (void*)termios_p);
}

pid_t tcgetpgrp(int fd) {
    return 0;
}

int tcsetpgrp(int fd, pid_t pgrp) {
    return 0;
}

pid_t getpgrp(void) {
    return 0;
}

int setpgid(pid_t pid, pid_t pgid) {
    return 0;
}

mode_t umask(mode_t mask) {
    return 0;
}

uint32_t htonl(uint32_t hostlong) {
    return ((hostlong & 0xff000000) >> 24) |
           ((hostlong & 0x00ff0000) >> 8) |
           ((hostlong & 0x0000ff00) << 8) |
           ((hostlong & 0x000000ff) << 24);
}

char *setlocale(int category, const char *locale) {
    return "C";
}

size_t mbrlen(const char *s, size_t n, mbstate_t *ps) {
    if (s == NULL) return 0;
    return 1;
}

size_t mbrtowc(wchar_t *pwc, const char *s, size_t n, mbstate_t *ps) {
    if (s == NULL) return 0;
    if (pwc) *pwc = (wchar_t)*s;
    return 1;
}

wchar_t *wcschr(const wchar_t *wcs, wchar_t wc) {
    while (*wcs) {
        if (*wcs == wc) return (wchar_t *)wcs;
        wcs++;
    }
    return NULL;
}

int iswspace(wint_t wc) {
    return wc == L' ' || wc == L'\t' || wc == L'\n' || wc == L'\r';
}

size_t mbsrtowcs(wchar_t *dest, const char **src, size_t len, mbstate_t *ps) {
    size_t count = 0;
    const char *s = *src;
    while (*s && (!dest || count < len)) {
        if (dest) dest[count] = (wchar_t)*s;
        s++;
        count++;
    }
    if (dest && count < len) dest[count] = L'\0';
    *src = s;
    return count;
}

wctype_t wctype(const char *name) {
    return 0;
}

int iswctype(wint_t wc, wctype_t desc) {
    return 0;
}

char* getenv(const char* name) {
    if (!environ || !name) return NULL;
    size_t len = strlen(name);
    for (int i = 0; environ[i]; i++) {
        if (strncmp(environ[i], name, len) == 0 && environ[i][len] == '=') {
            return &environ[i][len + 1];
        }
    }
    return NULL;
}

int mount(const char *source, const char *target, const char *fstype) {
    long ret = (long)syscall3(165, (uint64_t)source, (uint64_t)target, (uint64_t)fstype);
    
    if (ret < 0) {
        return -1;
    }
    
    return 0;
}

int unlink(const char *pathname) {
    long ret = (long)syscall2(87, (uint64_t)pathname, 0);
    if (ret < 0) return -1;
    return 0;
}

int link(const char *oldpath, const char *newpath) {
    long ret = (long)syscall2(86, (uint64_t)oldpath, (uint64_t)newpath);
    if (ret < 0) return -1;
    return 0;
}

ssize_t getrandom(void *buf, size_t buflen, unsigned int flags) {
    long ret = syscall3(318, (long)buf, (long)buflen, (long)flags);
    
    if (ret < 0) {
        return -1;
    }
    
    return (ssize_t)ret;
}

char *basename(char *path) {
    if (!path || !*path) {
        return ".";
    }

    char *p = path + strlen(path) - 1;

    // Strip trailing slashes
    while (p > path && *p == '/') {
        *p-- = '\0';
    }

    // Find the last remaining slash
    while (p >= path && *p != '/') {
        p--;
    }

    return (p < path) ? path : p + 1;
}

char *dirname(char *path) {
    if (!path || !*path) {
        return ".";
    }

    char *p = path + strlen(path) - 1;

    // Strip trailing slashes
    while (p > path && *p == '/') {
        *p-- = '\0';
    }

    // Find the last slash remaining
    while (p >= path && *p != '/') {
        p--;
    }

    if (p < path) {
        return ".";
    }

    if (p == path) {
        return "/";
    }

    *p = '\0';
    return path;
}

#include <sys/un.h>

int socket(int domain, int type, int protocol) {
    return (int)syscall3(41, domain, type, protocol);
}

int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen) {
    return (int)syscall3(49, sockfd, (uint64_t)addr, addrlen);
}

int listen(int sockfd, int backlog) {
    return (int)syscall2(50, sockfd, backlog);
}

int accept(int sockfd, struct sockaddr *restrict addr, socklen_t *restrict addrlen) {
    return (int)syscall3(43, sockfd, (uint64_t)addr, (uint64_t)addrlen);
}

int connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen) {
    return (int)syscall3(42, sockfd, (uint64_t)addr, addrlen);
}

ssize_t recv(int sockfd, void *buf, size_t len, int flags) {
    return (ssize_t)syscall6(45, sockfd, (uint64_t)buf, len, flags, 0, 0);
}

ssize_t send(int sockfd, const void *buf, size_t len, int flags) {
    return (ssize_t)syscall6(44, sockfd, (uint64_t)buf, len, flags, 0, 0);
}

ssize_t recvfrom(int sockfd, void *restrict buf, size_t len, int flags,
                 struct sockaddr *restrict src_addr, socklen_t *restrict addrlen) {
    return (ssize_t)syscall6(45, sockfd, (uint64_t)buf, len, flags,
                             (uint64_t)src_addr, (uint64_t)addrlen);
}

ssize_t sendto(int sockfd, const void *buf, size_t len, int flags,
               const struct sockaddr *dest_addr, socklen_t addrlen) {
    return (ssize_t)syscall6(44, sockfd, (uint64_t)buf, len, flags,
                             (uint64_t)dest_addr, addrlen);
}

ssize_t recvmsg(int sockfd, struct msghdr *msg, int flags) {
    return (ssize_t)syscall3(47, sockfd, (uint64_t)msg, flags);
}

ssize_t sendmsg(int sockfd, const struct msghdr *msg, int flags) {
    return (ssize_t)syscall3(46, sockfd, (uint64_t)msg, flags);
}

int setsockopt(int sockfd, int level, int optname, const void *optval, socklen_t optlen) {
    return (int)syscall5(54, sockfd, level, optname, (uint64_t)optval, optlen);
}

int getsockopt(int sockfd, int level, int optname, void *optval, socklen_t *optlen) {
    return (int)syscall5(55, sockfd, level, optname, (uint64_t)optval, (uint64_t)optlen);
}

int shutdown(int sockfd, int how) {
    return (int)syscall2(48, sockfd, how);
}

int socketpair(int domain, int type, int protocol, int sv[2]) {
    return (int)syscall4(53, domain, type, protocol, (uint64_t)sv);
}

#include <poll.h>

int poll(struct pollfd *fds, nfds_t nfds, int timeout) {
    return (int)syscall3(7, (uint64_t)fds, nfds, timeout);
}

