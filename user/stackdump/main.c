#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t a_type;
    uint64_t a_val;
} auxv_t;

/* Standard Linux auxiliary vector type constants */
#define AT_NULL           0ULL
#define AT_IGNORE         1ULL
#define AT_EXECFD         2ULL
#define AT_PHDR           3ULL
#define AT_PHENT          4ULL
#define AT_PHNUM          5ULL
#define AT_PAGESZ         6ULL
#define AT_BASE           7ULL
#define AT_FLAGS          8ULL
#define AT_ENTRY          9ULL
#define AT_NOTELF         10ULL
#define AT_UID            11ULL
#define AT_EUID           12ULL
#define AT_GID            13ULL
#define AT_EGID           14ULL
#define AT_PLATFORM       15ULL
#define AT_HWCAP          16ULL
#define AT_CLKTCK         17ULL
#define AT_FPUCW          18ULL
#define AT_DCACHEBSIZE    19ULL
#define AT_ICACHEBSIZE    20ULL
#define AT_UCACHEBSIZE    21ULL
#define AT_IGNOREPPC      22ULL
#define AT_SECURE         23ULL
#define AT_BASE_PLATFORM  24ULL
#define AT_RANDOM         25ULL
#define AT_HWCAP2         26ULL
#define AT_EXECFN         31ULL
#define AT_SYSINFO_EHDR   33ULL
#define AT_MINSIGSTKSZ    51ULL
#define AT_RSEQ_FEATURE_SIZE 27ULL
#define AT_RSEQ_ALIGN     28ULL

static long sys_write(int fd, const void *buf, size_t len) {
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(1L), "D"((long)fd), "S"(buf), "d"(len)
        : "rcx", "r11", "memory"
    );
    return ret;
}

__attribute__((used, noreturn))
static void sys_exit(int code) {
    __asm__ volatile (
        "syscall"
        :
        : "a"(60L), "D"((long)code)
        : "rcx", "r11", "memory"
    );
    __builtin_unreachable();
}

static void put_str(const char *s) {
    size_t len = 0;
    while (s[len] != '\0') {
        len++;
    }
    if (len > 0) {
        (void)sys_write(1, s, len);
    }
}

static int is_on_stack(uint64_t sp_base, uint64_t addr, uint64_t len) {
    uint64_t stack_top = sp_base + 0x800000ULL;
    if (addr < sp_base || addr >= stack_top) {
        return 0;
    }
    if (len > stack_top - addr) {
        return 0;
    }
    return 1;
}

static void put_cstr_bounded(uint64_t sp_base, const char *s, size_t max_len) {
    uint64_t addr = (uint64_t)(uintptr_t)s;
    if (!is_on_stack(sp_base, addr, 1ULL)) {
        put_str("<outside-stack>");
        return;
    }
    size_t len = 0;
    uint64_t stack_top = sp_base + 0x800000ULL;
    while (len < max_len && (addr + len) < stack_top && s[len] != '\0') {
        len++;
    }
    if (len > 0) {
        (void)sys_write(1, s, len);
    }
}

static void put_hex64(uint64_t val) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[18];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        int shift = (15 - i) * 4;
        buf[2 + i] = hex[(val >> shift) & 0xFU];
    }
    (void)sys_write(1, buf, sizeof(buf));
}

static void put_hex64_ln(uint64_t val) {
    put_hex64(val);
    put_str("\n");
}

static void put_dec64(uint64_t val) {
    char buf[20];
    size_t idx = sizeof(buf);
    do {
        buf[--idx] = (char)('0' + (val % 10U));
        val /= 10U;
    } while (val > 0U);
    (void)sys_write(1, &buf[idx], sizeof(buf) - idx);
}

static void put_dec64_ln(uint64_t val) {
    put_dec64(val);
    put_str("\n");
}

static void put_hex_bytes(uint64_t sp_base, const uint8_t *p, size_t n) {
    static const char hex[] = "0123456789abcdef";
    uint64_t addr = (uint64_t)(uintptr_t)p;
    if (n > 32) {
        n = 32;
    }
    if (!is_on_stack(sp_base, addr, (uint64_t)n)) {
        put_str("<outside-stack>\n");
        return;
    }
    char buf[65];
    size_t pos = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = p[i];
        buf[pos++] = hex[(b >> 4) & 0x0FU];
        buf[pos++] = hex[b & 0x0FU];
    }
    buf[pos++] = '\n';
    (void)sys_write(1, buf, pos);
}

static const char *auxv_name(uint64_t type) {
    switch (type) {
        case AT_NULL:           return "AT_NULL";
        case AT_IGNORE:         return "AT_IGNORE";
        case AT_EXECFD:         return "AT_EXECFD";
        case AT_PHDR:           return "AT_PHDR";
        case AT_PHENT:          return "AT_PHENT";
        case AT_PHNUM:          return "AT_PHNUM";
        case AT_PAGESZ:         return "AT_PAGESZ";
        case AT_BASE:           return "AT_BASE";
        case AT_FLAGS:          return "AT_FLAGS";
        case AT_ENTRY:          return "AT_ENTRY";
        case AT_NOTELF:         return "AT_NOTELF";
        case AT_UID:            return "AT_UID";
        case AT_EUID:           return "AT_EUID";
        case AT_GID:            return "AT_GID";
        case AT_EGID:           return "AT_EGID";
        case AT_PLATFORM:       return "AT_PLATFORM";
        case AT_HWCAP:          return "AT_HWCAP";
        case AT_CLKTCK:         return "AT_CLKTCK";
        case AT_FPUCW:          return "AT_FPUCW";
        case AT_DCACHEBSIZE:    return "AT_DCACHEBSIZE";
        case AT_ICACHEBSIZE:    return "AT_ICACHEBSIZE";
        case AT_UCACHEBSIZE:    return "AT_UCACHEBSIZE";
        case AT_IGNOREPPC:      return "AT_IGNOREPPC";
        case AT_SECURE:         return "AT_SECURE";
        case AT_BASE_PLATFORM:  return "AT_BASE_PLATFORM";
        case AT_RANDOM:         return "AT_RANDOM";
        case AT_HWCAP2:         return "AT_HWCAP2";
        case AT_RSEQ_FEATURE_SIZE: return "AT_RSEQ_FEATURE_SIZE";
        case AT_RSEQ_ALIGN:     return "AT_RSEQ_ALIGN";
        case AT_EXECFN:         return "AT_EXECFN";
        case AT_SYSINFO_EHDR:   return "AT_SYSINFO_EHDR";
        case AT_MINSIGSTKSZ:    return "AT_MINSIGSTKSZ";
        default:                return "AT_UNKNOWN";
    }
}

static uint64_t track_ptr(uint64_t sp_base, uint64_t hi, uint64_t addr) {
    uint64_t stack_top = sp_base + 0x800000ULL;
    if (addr >= sp_base && addr < stack_top && addr > hi) {
        return addr;
    }
    return hi;
}

static uint64_t track_str_end(uint64_t sp_base, uint64_t hi, const char *s) {
    uint64_t addr = (uint64_t)(uintptr_t)s;
    uint64_t stack_top = sp_base + 0x800000ULL;
    if (addr < sp_base || addr >= stack_top) {
        return hi;
    }
    size_t i = 0;
    while (i < 0x10000ULL && (addr + i) < stack_top && s[i] != '\0') {
        i++;
    }
    uint64_t end_addr = addr + (uint64_t)i + 1ULL;
    return (end_addr > hi) ? end_addr : hi;
}

__attribute__((used))
static void dump_stack(const uint64_t *sp) {
    uint64_t rsp_val = (uint64_t)(uintptr_t)sp;
    uint64_t hi_addr = rsp_val;
    uint64_t argc0 = sp[0];
    const char *const *argv0 = (const char *const *)(sp + 1);
    if (argc0 > 1 && argv0[1]) {
        const char *a = argv0[1];
        if ((a[0]=='-'&&a[1]=='h'&&a[2]==0) || (a[0]=='-'&&a[1]=='-'&&a[2]=='h'&&a[3]=='e'&&a[4]=='l'&&a[5]=='p'&&a[6]==0)) {
            put_str("Usage: stackdump\nDump initial process stack (debug)\n\nOptions:\n  -h, --help                Show this help and exit\n");
            return;
        }
    }

    put_str("\nInitial RSP: ");
    put_hex64_ln(rsp_val);

    put_str("RSP alignment: ");
    put_hex64_ln(rsp_val & 15ULL);

    uint64_t argc = sp[0];
    put_str("argc: ");
    put_hex64_ln(argc);

    const char *const *argv = (const char *const *)(sp + 1);
    put_str("\n--- ARGV ---\n");
    for (uint64_t i = 0; i < argc; i++) {
        const char *arg = argv[i];
        uint64_t arg_addr = (uint64_t)(uintptr_t)arg;
        put_str("[");
        put_dec64(i);
        put_str("] = ");
        put_hex64(arg_addr);
        hi_addr = track_ptr(rsp_val, hi_addr, arg_addr);

        put_str(" -> ");
        put_cstr_bounded(rsp_val, arg, 0x10000ULL);
        put_str("\n");
        hi_addr = track_str_end(rsp_val, hi_addr, arg);
    }

    const char *const *envp = argv + argc + 1;
    put_str("\n--- ENVP ---\n");
    size_t env_count = 0;
    for (; envp[env_count] != NULL; env_count++) {
        const char *env = envp[env_count];
        uint64_t env_addr = (uint64_t)(uintptr_t)env;
        put_str("[");
        put_dec64(env_count);
        put_str("] = ");
        put_hex64(env_addr);
        hi_addr = track_ptr(rsp_val, hi_addr, env_addr);

        put_str(" -> ");
        put_cstr_bounded(rsp_val, env, 0x10000ULL);
        put_str("\n");
        hi_addr = track_str_end(rsp_val, hi_addr, env);
    }

    const auxv_t *auxv = (const auxv_t *)(envp + env_count + 1);
    put_str("\n--- AUXV ---\n");
    for (size_t i = 0; ; i++) {
        uint64_t type = auxv[i].a_type;
        uint64_t val = auxv[i].a_val;

        put_str("[");
        put_dec64(i);
        put_str("] ");
        put_str(auxv_name(type));
        put_str(" (");
        put_hex64(type);
        put_str(") Value: ");
        put_hex64_ln(val);

        if (type == AT_RANDOM) {
            hi_addr = track_ptr(rsp_val, hi_addr, val);
            hi_addr = track_ptr(rsp_val, hi_addr, val + 16ULL);
            put_str("  AT_RANDOM bytes: ");
            put_hex_bytes(rsp_val, (const uint8_t *)(uintptr_t)val, 16);
        } else if (type == AT_PLATFORM || type == AT_BASE_PLATFORM || type == AT_EXECFN) {
            put_str("  str: ");
            put_cstr_bounded(rsp_val, (const char *)(uintptr_t)val, 0x10000ULL);
            put_str("\n");
            hi_addr = track_str_end(rsp_val, hi_addr, (const char *)(uintptr_t)val);
        }

        if (type == AT_NULL) {
            break;
        }
    }

    uint64_t end_aligned = (hi_addr + 7ULL) & ~7ULL;
    put_str("\n--- STACK QWORDS (RSP TO TOP OF REFERENCED DATA) ---\n");
    put_str("Start RSP:  ");
    put_hex64_ln(rsp_val);
    put_str("End Addr:   ");
    put_hex64_ln(end_aligned);
    put_str("Span bytes: ");
    put_dec64_ln(end_aligned - rsp_val);

    for (uint64_t addr = rsp_val; addr < end_aligned; addr += 8ULL) {
        put_hex64(addr);
        put_str(" -> ");
        put_hex64_ln(*(const uint64_t *)(uintptr_t)addr);
    }

    put_str("\n--- END ---\n");
}

__attribute__((used, naked, noreturn))
void _start(void) {
    __asm__ volatile (
        "mov %rsp, %rdi\n"
        "and $-16, %rsp\n"
        "call dump_stack\n"
        "xor %edi, %edi\n"
        "jmp sys_exit\n"
    );
}
