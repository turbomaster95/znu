#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t a_type;
    uint64_t a_val;
} auxv_t;

#define AT_NULL                0
#define AT_IGNORE              1
#define AT_EXECFD              2
#define AT_PHDR                3
#define AT_PHENT               4
#define AT_PHNUM               5
#define AT_PAGESZ              6
#define AT_BASE                7
#define AT_FLAGS               8
#define AT_ENTRY               9
#define AT_NOTELF              10
#define AT_UID                 11
#define AT_EUID                12
#define AT_GID                 13
#define AT_EGID                14
#define AT_PLATFORM            15
#define AT_HWCAP               16
#define AT_CLKTCK              17
#define AT_FPUCW               18
#define AT_DCACHEBSIZE         19
#define AT_ICACHEBSIZE         20
#define AT_UCACHEBSIZE         21
#define AT_IGNOREPPC           22
#define AT_SECURE              23
#define AT_BASE_PLATFORM       24
#define AT_RANDOM              25
#define AT_HWCAP2              26
#define AT_RSEQ_FEATURE_SIZE   27
#define AT_RSEQ_ALIGN          28
#define AT_HWCAP3              29
#define AT_HWCAP4              30
#define AT_EXECFN              31
#define AT_SYSINFO             32
#define AT_SYSINFO_EHDR        33
#define AT_L1I_CACHESIZE       40
#define AT_L1I_CACHEGEOMETRY   41
#define AT_L1D_CACHESIZE       42
#define AT_L1D_CACHEGEOMETRY   43
#define AT_L2_CACHESIZE        44
#define AT_L2_CACHEGEOMETRY    45
#define AT_L3_CACHESIZE        46
#define AT_L3_CACHEGEOMETRY    47
#define AT_MINSIGSTKSZ         51

#define PAGE_SIZE        4096ULL
#define PROBE_MAX_PAGES  512          /* 2 MiB cap on VMA-top probe */
#define WALK_MAX         65536
#define STR_MAX          (1ULL << 20)

/* ---- raw syscalls (no libc) ---- */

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

static long sys_mincore(void *addr, size_t len, unsigned char *vec) {
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(27L), "D"((long)(intptr_t)addr), "S"(len), "d"(vec)
        : "rcx", "r11", "memory"
    );
    return ret;                      /* 0 = mapped, -ENOMEM = unmapped */
}

/* ---- output helpers (none append newlines) ---- */

static void put_str(const char *s) {
    size_t len = 0;
    while (s[len] != '\0') len++;
    if (len) (void)sys_write(1, s, len);
}

static void put_hex64(uint64_t val) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[18];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; i++)
        buf[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xFU];
    (void)sys_write(1, buf, sizeof(buf));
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

/* ---- the initial stack is UNTRUSTED: every deref is bounds-checked ---- */

static uint64_t g_sp, g_top;         /* rsp at entry, first unmapped page */

static int in_stack(uint64_t addr, uint64_t len) {
    return addr >= g_sp && len <= g_top && addr <= g_top - len;
}

static void put_cstr_bounded(const char *s) {
    uint64_t a = (uint64_t)(uintptr_t)s;
    if (!in_stack(a, 1)) {
        put_str("<outside-stack>");
        return;
    }
    uint64_t n = 0;
    while (n < STR_MAX && a + n < g_top && s[n] != '\0') n++;
    if (n) (void)sys_write(1, s, (size_t)n);
}

static const char hexlow[] = "0123456789abcdef";

static void put_hex_bytes(const uint8_t *p, uint64_t n) {
    if (n > 32) n = 32;
    if (!in_stack((uint64_t)(uintptr_t)p, n)) {
        put_str("<outside-stack>");
        return;
    }
    char buf[65];
    uint64_t pos = 0;
    for (uint64_t i = 0; i < n; i++) {
        buf[pos++] = hexlow[(p[i] >> 4) & 0xFU];
        buf[pos++] = hexlow[p[i] & 0xFU];
    }
    buf[pos++] = '\n';
    (void)sys_write(1, buf, (size_t)pos);
}

static const char *auxv_name(uint64_t type) {
    switch (type) {
        case AT_NULL:              return "AT_NULL";
        case AT_IGNORE:            return "AT_IGNORE";
        case AT_EXECFD:            return "AT_EXECFD";
        case AT_PHDR:              return "AT_PHDR";
        case AT_PHENT:             return "AT_PHENT";
        case AT_PHNUM:             return "AT_PHNUM";
        case AT_PAGESZ:            return "AT_PAGESZ";
        case AT_BASE:              return "AT_BASE";
        case AT_FLAGS:             return "AT_FLAGS";
        case AT_ENTRY:             return "AT_ENTRY";
        case AT_NOTELF:            return "AT_NOTELF";
        case AT_UID:               return "AT_UID";
        case AT_EUID:              return "AT_EUID";
        case AT_GID:               return "AT_GID";
        case AT_EGID:              return "AT_EGID";
        case AT_PLATFORM:          return "AT_PLATFORM";
        case AT_HWCAP:             return "AT_HWCAP";
        case AT_CLKTCK:            return "AT_CLKTCK";
        case AT_FPUCW:             return "AT_FPUCW";
        case AT_DCACHEBSIZE:       return "AT_DCACHEBSIZE";
        case AT_ICACHEBSIZE:       return "AT_ICACHEBSIZE";
        case AT_UCACHEBSIZE:       return "AT_UCACHEBSIZE";
        case AT_IGNOREPPC:         return "AT_IGNOREPPC";
        case AT_SECURE:            return "AT_SECURE";
        case AT_BASE_PLATFORM:     return "AT_BASE_PLATFORM";
        case AT_RANDOM:            return "AT_RANDOM";
        case AT_HWCAP2:            return "AT_HWCAP2";
        case AT_RSEQ_FEATURE_SIZE: return "AT_RSEQ_FEATURE_SIZE";
        case AT_RSEQ_ALIGN:        return "AT_RSEQ_ALIGN";
        case AT_HWCAP3:            return "AT_HWCAP3";
        case AT_HWCAP4:            return "AT_HWCAP4";
        case AT_EXECFN:            return "AT_EXECFN";
        case AT_SYSINFO:           return "AT_SYSINFO";
        case AT_SYSINFO_EHDR:      return "AT_SYSINFO_EHDR";
        case AT_L1I_CACHESIZE:     return "AT_L1I_CACHESIZE";
        case AT_L1I_CACHEGEOMETRY: return "AT_L1I_CACHEGEOMETRY";
        case AT_L1D_CACHESIZE:     return "AT_L1D_CACHESIZE";
        case AT_L1D_CACHEGEOMETRY: return "AT_L1D_CACHEGEOMETRY";
        case AT_L2_CACHESIZE:      return "AT_L2_CACHESIZE";
        case AT_L2_CACHEGEOMETRY:  return "AT_L2_CACHEGEOMETRY";
        case AT_L3_CACHESIZE:      return "AT_L3_CACHESIZE";
        case AT_L3_CACHEGEOMETRY:  return "AT_L3_CACHEGEOMETRY";
        case AT_MINSIGSTKSZ:       return "AT_MINSIGSTKSZ";
        default:                   return "AT_UNKNOWN";
    }
}

static void interp_auxv(uint64_t type, uint64_t val) {
    if (type == AT_RANDOM) {
        put_str("        bytes: ");
        put_hex_bytes((const uint8_t *)(uintptr_t)val, 16);
        return;
    }
    if (type == AT_PLATFORM || type == AT_BASE_PLATFORM || type == AT_EXECFN) {
        put_str("        str: \"");
        put_cstr_bounded((const char *)(uintptr_t)val);
        put_str("\"\n");
        return;
    }
    if (type == AT_PHENT || type == AT_PHNUM || type == AT_PAGESZ ||
        type == AT_FLAGS || type == AT_UID || type == AT_EUID ||
        type == AT_GID || type == AT_EGID || type == AT_CLKTCK ||
        type == AT_SECURE || type == AT_MINSIGSTKSZ ||
        type == AT_L1I_CACHESIZE || type == AT_L1D_CACHESIZE ||
        type == AT_L2_CACHESIZE || type == AT_L3_CACHESIZE) {
        put_str("        dec: ");
        put_dec64(val);
        put_str("\n");
    }
}

/* top of [stack] VMA = first page mincore rejects */
static unsigned char mc_vec;
static uint64_t find_stack_top(uint64_t rsp) {
    uint64_t page = (rsp + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    for (uint32_t i = 0; i < PROBE_MAX_PAGES; i++) {
        if (sys_mincore((void *)(uintptr_t)page, (size_t)PAGE_SIZE, &mc_vec) != 0)
            return page;
        page += PAGE_SIZE;
    }
    return page;
}

static void hexdump(uint64_t lo, uint64_t hi) {
    static const char hex[] = "0123456789ABCDEF";
    char line[88];
    line[0] = '0';  line[1] = 'x';
    line[18] = ' '; line[19] = ' ';
    line[68] = ' '; line[69] = '|';
    line[86] = '|'; line[87] = '\n';
    for (uint64_t a = lo; a < hi; a += 16) {
        for (int i = 0; i < 16; i++)
            line[2 + i] = hex[(a >> ((15 - i) * 4)) & 0xFU];
        uint64_t n = (hi - a) < 16 ? (hi - a) : 16;
        for (uint64_t i = 0; i < 16; i++) {
            char *cell = line + 20 + i * 3;
            if (i < n) {
                uint8_t b = *(const uint8_t *)(uintptr_t)(a + i);
                cell[0] = hex[(b >> 4) & 0xFU];
                cell[1] = hex[b & 0xFU];
                cell[2] = ' ';
                line[70 + i] = (b >= 0x20 && b <= 0x7e) ? (char)b : '.';
            } else {
                cell[0] = ' '; cell[1] = ' '; cell[2] = ' ';
                line[70 + i] = ' ';
            }
        }
        (void)sys_write(1, line, 88);
    }
}

__attribute__((used))
static void dump_stack(const uint64_t *sp) {
    g_sp  = (uint64_t)(uintptr_t)sp;
    g_top = find_stack_top(g_sp);

    put_str("\nInitial RSP: ");   put_hex64(g_sp);    put_str("\n");
    put_str("RSP alignment: ");   put_hex64(g_sp & 15ULL); put_str("\n");
    put_str("stack VMA top: ");   put_hex64(g_top);   put_str("\n");

    uint64_t argc = sp[0];
    if (argc > WALK_MAX) argc = WALK_MAX;        /* paranoia */
    put_str("argc: ");
    put_dec64(argc);
    put_str(" (");
    put_hex64((uint64_t)(uintptr_t)0 + argc);
    put_str(")\n");

    const char *const *argv = (const char *const *)(sp + 1);

    put_str("\n--- ARGV ---\n");
    for (uint64_t i = 0; i < argc; i++) {
        if (!in_stack((uint64_t)(uintptr_t)(argv + i), 8)) {
            put_str("(argv[] walk left the stack window)\n");
            break;
        }
        const char *arg = argv[i];
        put_str("[");
        put_dec64(i);
        put_str("] = ");
        put_hex64((uint64_t)(uintptr_t)arg);
        put_str(" -> ");
        put_cstr_bounded(arg);
        put_str("\n");
    }
    put_str("[");
    put_dec64(argc);
    put_str("] = 0x0000000000000000   <- NULL terminator (slot at ");
    put_hex64((uint64_t)(uintptr_t)(argv + argc));
    put_str(")\n");

    const char *const *envp = argv + argc + 1;
    put_str("\n--- ENVP ---\n");
    uint64_t env_count = 0;
    while (env_count < WALK_MAX &&
           in_stack((uint64_t)(uintptr_t)(envp + env_count), 8) &&
           envp[env_count] != NULL) {
        const char *env = envp[env_count];
        put_str("[");
        put_dec64(env_count);
        put_str("] = ");
        put_hex64((uint64_t)(uintptr_t)env);
        put_str(" -> ");
        put_cstr_bounded(env);
        put_str("\n");
        env_count++;
    }
    if (in_stack((uint64_t)(uintptr_t)(envp + env_count), 8) &&
        envp[env_count] == NULL) {
        put_str("[");
        put_dec64(env_count);
        put_str("] = 0x0000000000000000   <- NULL terminator (slot at ");
        put_hex64((uint64_t)(uintptr_t)(envp + env_count));
        put_str(")\n");
    } else {
        put_str("(envp[] walk stopped: no NULL found inside stack window)\n");
    }

    const auxv_t *auxv = (const auxv_t *)(envp + env_count + 1);
    put_str("\n--- AUXV ---\n");
    uint64_t i = 0;
    for (; i < WALK_MAX; i++) {
        if (!in_stack((uint64_t)(uintptr_t)(auxv + i), 16))
            break;
        uint64_t type = auxv[i].a_type;
        put_str("  a_type: ");
        put_hex64(type);
        put_str("  (");
        put_str(auxv_name(type));
        put_str(")\n  a_val : ");
        put_hex64(auxv[i].a_val);
        put_str("\n");
        interp_auxv(type, auxv[i].a_val);
        if (type == AT_NULL)
            break;
    }
    put_str("auxv[] ends (past AT_NULL) at: ");
    put_hex64((uint64_t)(uintptr_t)(auxv + i + 1));
    put_str("\n");

    put_str("\n--- RAW STACK (rsp -> top of stack VMA) ---\n");
    put_str("dump from     : "); put_hex64(g_sp);  put_str("\n");
    put_str("dump to       : "); put_hex64(g_top); put_str("\n");
    hexdump(g_sp, g_top);

    put_str("\n--- END ---\n");
}

__attribute__((used, naked, noreturn))
void _start(void) {
    __asm__ volatile (
        "mov %rsp, %rdi\n"
        "and $-16, %rsp\n"
        "call dump_stack\n"
        "xor %edi, %edi\n"
        "mov $60, %eax\n"
        "syscall\n"
        "ud2\n"
    );
}
