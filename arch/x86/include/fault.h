#ifndef _FAULT_H
#define _FAULT_H

enum x86_exception_vector {
    EXC_DE = 0,   /* Divide Error */
    EXC_DB = 1,   /* Debug */
    EXC_NMI = 2,  /* Non-Maskable Interrupt */
    EXC_BP = 3,   /* Breakpoint */
    EXC_OF = 4,   /* Overflow */
    EXC_BR = 5,   /* Bound Range Exceeded */
    EXC_UD = 6,   /* Invalid Opcode */
    EXC_NM = 7,   /* Device Not Available */
    EXC_DF = 8,   /* Double Fault */
    EXC_CSO = 9,  /* Coprocessor Segment Overrun (reserved) */
    EXC_TS = 10,  /* Invalid TSS */
    EXC_NP = 11,  /* Segment Not Present */
    EXC_SS = 12,  /* Stack-Segment Fault */
    EXC_GP = 13,  /* General Protection Fault */
    EXC_PF = 14,  /* Page Fault */
    EXC_RES15 = 15,
    EXC_MF = 16,  /* x87 Floating-Point Exception */
    EXC_AC = 17,  /* Alignment Check */
    EXC_MC = 18,  /* Machine Check */
    EXC_XM = 19,  /* SIMD Floating-Point Exception */
    EXC_VE = 20,  /* Virtualization Exception */
    EXC_CP = 21,  /* Control Protection Exception */
    EXC_RES22 = 22, EXC_RES23 = 23, EXC_RES24 = 24,
    EXC_RES25 = 25, EXC_RES26 = 26, EXC_RES27 = 27,
    EXC_HV = 28,  /* Hypervisor Injection Exception */
    EXC_VC = 29,  /* VMM Communication Exception */
    EXC_SX = 30,  /* Security Exception */
    EXC_RES31 = 31,
};

#ifndef SIGILL
#define SIGILL  4
#endif
#ifndef SIGTRAP
#define SIGTRAP 5
#endif
#ifndef SIGABRT
#define SIGABRT 6
#endif
#ifndef SIGBUS
#define SIGBUS  7
#endif
#ifndef SIGFPE
#define SIGFPE  8
#endif
#ifndef SIGSEGV
#define SIGSEGV 11
#endif

#define PFEC_P    (1ULL << 0)  /* 0 = not present, 1 = protection violation */
#define PFEC_WR   (1ULL << 1)  /* 0 = read, 1 = write */
#define PFEC_US   (1ULL << 2)  /* 0 = supervisor, 1 = user */
#define PFEC_RSVD (1ULL << 3)  /* 1 = reserved PTE bit set */
#define PFEC_ID   (1ULL << 4)  /* 1 = instruction fetch */
#define PFEC_PK   (1ULL << 5)  /* 1 = protection-key violation */
#define PFEC_SGX  (1ULL << 15) /* 1 = SGX violation */

#define USER_STACK_REGION_START 0x7FFFF0000000ULL
#define USER_STACK_REGION_END   0x800000000000ULL
#define KERNEL_CANONICAL_START  0xFFFF800000000000ULL
#define PAGE_SIZE_4K            0x1000ULL
#define PAGE_MASK_4K            (~(PAGE_SIZE_4K - 1ULL))

typedef enum {
    EXC_CLASS_FAULT,
    EXC_CLASS_TRAP,
    EXC_CLASS_ABORT,
    EXC_CLASS_INTERRUPT,
    EXC_CLASS_RESERVED,
} exc_class_t;

typedef struct {
    const char *mnemonic;
    const char *name;
    exc_class_t cls;
    bool has_error_code;
} exc_info_t;

static const exc_info_t k_exc_table[32] = {
    [EXC_DE]    = { "#DE", "Divide Error",                  EXC_CLASS_FAULT,     false },
    [EXC_DB]    = { "#DB", "Debug",                         EXC_CLASS_TRAP,      false },
    [EXC_NMI]   = { "NMI", "Non-Maskable Interrupt",        EXC_CLASS_INTERRUPT, false },
    [EXC_BP]    = { "#BP", "Breakpoint",                    EXC_CLASS_TRAP,      false },
    [EXC_OF]    = { "#OF", "Overflow",                      EXC_CLASS_TRAP,      false },
    [EXC_BR]    = { "#BR", "Bound Range Exceeded",          EXC_CLASS_FAULT,     false },
    [EXC_UD]    = { "#UD", "Invalid Opcode",                EXC_CLASS_FAULT,     false },
    [EXC_NM]    = { "#NM", "Device Not Available",          EXC_CLASS_FAULT,     false },
    [EXC_DF]    = { "#DF", "Double Fault",                  EXC_CLASS_ABORT,     true  },
    [EXC_CSO]   = { "CSO", "Coprocessor Segment Overrun",   EXC_CLASS_RESERVED,  false },
    [EXC_TS]    = { "#TS", "Invalid TSS",                   EXC_CLASS_FAULT,     true  },
    [EXC_NP]    = { "#NP", "Segment Not Present",           EXC_CLASS_FAULT,     true  },
    [EXC_SS]    = { "#SS", "Stack-Segment Fault",           EXC_CLASS_FAULT,     true  },
    [EXC_GP]    = { "#GP", "General Protection Fault",      EXC_CLASS_FAULT,     true  },
    [EXC_PF]    = { "#PF", "Page Fault",                    EXC_CLASS_FAULT,     true  },
    [EXC_RES15] = { "RSV", "Reserved (15)",                 EXC_CLASS_RESERVED,  false },
    [EXC_MF]    = { "#MF", "x87 Floating-Point Exception",  EXC_CLASS_FAULT,     false },
    [EXC_AC]    = { "#AC", "Alignment Check",               EXC_CLASS_FAULT,     true  },
    [EXC_MC]    = { "#MC", "Machine Check",                 EXC_CLASS_ABORT,     false },
    [EXC_XM]    = { "#XM", "SIMD Floating-Point Exception", EXC_CLASS_FAULT,     false },
    [EXC_VE]    = { "#VE", "Virtualization Exception",      EXC_CLASS_FAULT,     false },
    [EXC_CP]    = { "#CP", "Control Protection Exception",  EXC_CLASS_FAULT,     true  },
    [EXC_RES22] = { "RSV", "Reserved (22)",                 EXC_CLASS_RESERVED,  false },
    [EXC_RES23] = { "RSV", "Reserved (23)",                 EXC_CLASS_RESERVED,  false },
    [EXC_RES24] = { "RSV", "Reserved (24)",                 EXC_CLASS_RESERVED,  false },
    [EXC_RES25] = { "RSV", "Reserved (25)",                 EXC_CLASS_RESERVED,  false },
    [EXC_RES26] = { "RSV", "Reserved (26)",                 EXC_CLASS_RESERVED,  false },
    [EXC_RES27] = { "RSV", "Reserved (27)",                 EXC_CLASS_RESERVED,  false },
    [EXC_HV]    = { "#HV", "Hypervisor Injection Exception",EXC_CLASS_INTERRUPT, false },
    [EXC_VC]    = { "#VC", "VMM Communication Exception",   EXC_CLASS_FAULT,     true  },
    [EXC_SX]    = { "#SX", "Security Exception",            EXC_CLASS_FAULT,     true  },
    [EXC_RES31] = { "RSV", "Reserved (31)",                 EXC_CLASS_RESERVED,  false },
};

#endif
