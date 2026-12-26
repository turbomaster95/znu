#include <stddef.h>
#include <stdint.h>
#include <znu_syscalls.h>

static inline size_t sys_write(int fd, const void* buf, size_t count) {
    size_t ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(1), "D"(fd), "S"(buf), "d"(count)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline size_t sys_read(int fd, void* buf, size_t count) {
    size_t ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(0), "D"(fd), "S"(buf), "d"(count)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline size_t sys_reboot(void) {
    size_t ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(169)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline size_t sys_shutdown(void) {
    size_t ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(ZNU_SYS_shutdown)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline int sys_open(const char* path, int flags) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(2), "D"(path), "S"(flags) : "rcx", "r11", "memory");
    return ret;
}

static inline int sys_close(int fd) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(3), "D"(fd) : "rcx", "r11", "memory");
    return ret;
}

#define DT_UNKNOWN 0
#define DT_FIFO    1
#define DT_CHR     2
#define DT_DIR     4
#define DT_BLK     6
#define DT_REG     8
#define DT_LNK    10
#define DT_SOCK   12

struct linux_dirent64 {
    uint64_t       d_ino;
    int64_t        d_off;
    unsigned short d_reclen;
    unsigned char  d_type;
    char           d_name[];
};

static inline int sys_getdents(int fd, void* buf, size_t count) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(217), "D"(fd), "S"(buf), "d"(count) : "rcx", "r11", "memory");
    return ret;
}

struct sysinfo {
    long uptime;
    unsigned long loads[3];
    unsigned long totalram;
    unsigned long freeram;
    unsigned long sharedram;
    unsigned long bufferram;
    unsigned long totalswap;
    unsigned long freeswap;
    unsigned short procs;
    unsigned long totalhigh;
    unsigned long freehigh;
    unsigned int mem_unit;
    char _f[20-2*sizeof(long)-sizeof(int)];
};

static inline int sys_sysinfo(struct sysinfo* info) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(99), "D"(info) : "rcx", "r11", "memory");
    return ret;
}

static inline void sys_exit(int status) {
    __asm__ volatile ("syscall" : : "a"(60), "D"(status) : "rcx", "r11", "memory");
}

static inline int sys_spawn(const char* path, char** argv, char** envp) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(ZNU_SYS_spawn), "D"(path), "S"(argv), "d"(envp) : "rcx", "r11", "memory");
    return ret;
}

static inline int sys_wait(int pid, int* status) {
    int ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(61), "D"(pid), "S"(status), "d"(0) : "rcx", "r11", "memory");
    return ret;
}

static inline long sys_ioctl(int fd, unsigned long request, void* argp) {
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(16), "D"(fd), "S"(request), "d"(argp)
        : "rcx", "r11", "memory"
    );
    return ret;
}
