.section .text
.global _start
.type _start, @function

# rbp = initial rsp, r12 = walker, r13 = argc, r14 = index
_start:
    mov %rsp, %rbp

    mov $banner, %rsi
    call print_str

    mov $msg_start, %rsi
    call print_str
    mov %rbp, %rdi
    call print_hex
    mov $msg_nl, %rsi
    call print_str

    mov $msg_align, %rsi
    call print_str
    mov %rbp, %rax
    and $15, %rax
    mov %rax, %rdi
    call print_hex
    mov $msg_nl, %rsi
    call print_str

    mov $msg_argc, %rsi
    call print_str
    mov (%rbp), %rdi
    call print_dec
    mov $msg_hexopen, %rsi
    call print_str
    mov (%rbp), %rdi
    call print_hex
    mov $msg_pclose, %rsi
    call print_str

    # ---- argv[] ----
    lea 8(%rbp), %r12
    mov (%rbp), %r13
    mov $msg_argv, %rsi
    call print_str
    xor %r14, %r14
argv_loop:
    cmp %r13, %r14
    jae argv_done
    call dump_ptr_entry
    mov $msg_nl, %rsi
    call print_str
    inc %r14
    jmp argv_loop
argv_done:
    mov $msg_entry, %rsi
    call print_str
    mov %r14, %rdi
    call print_dec
    mov $msg_arrow, %rsi
    call print_str
    mov (%r12,%r14,8), %rdi     # argv[argc] == NULL
    call print_hex
    mov $msg_termslot, %rsi
    call print_str
    lea (%r12,%r14,8), %rdi
    call print_hex
    mov $msg_pclose, %rsi
    call print_str

    add %r13, %r12
    lea 8(%r12), %r12           # r12 = &envp[0]

    # ---- envp[] ----
    mov $msg_env, %rsi
    call print_str
    xor %r14, %r14
env_loop:
    mov (%r12,%r14,8), %rax
    test %rax, %rax
    jz env_done
    call dump_ptr_entry
    mov $msg_nl, %rsi
    call print_str
    inc %r14
    jmp env_loop
env_done:
    mov $msg_entry, %rsi
    call print_str
    mov %r14, %rdi
    call print_dec
    mov $msg_arrow, %rsi
    call print_str
    mov (%r12,%r14,8), %rdi
    call print_hex
    mov $msg_termslot, %rsi
    call print_str
    lea (%r12,%r14,8), %rdi
    call print_hex
    mov $msg_pclose, %rsi
    call print_str

    lea (%r12,%r14,8), %r12
    add $8, %r12                # r12 = &auxv[0]

    # ---- auxv[] ----
    mov $msg_auxv, %rsi
    call print_str
aux_loop:
    mov (%r12), %rax            # a_type

    mov $msg_type, %rsi
    call print_str
    mov %rax, %rdi
    call print_hex
    mov $msg_paren, %rsi
    call print_str
    mov %rax, %rdi
    call get_auxv_name          # -> rsi = name (never NULL)
    call print_str
    mov $msg_pclose, %rsi
    call print_str

    mov $msg_val, %rsi
    call print_str
    mov 8(%r12), %rdi
    call print_hex
    mov $msg_nl, %rsi
    call print_str

    mov %rax, %rdi              # a_type
    mov 8(%r12), %rsi           # a_val
    call interp_auxv_val

    add $16, %r12
    test %rax, %rax             # loop until AT_NULL printed
    jnz aux_loop

    mov $msg_auxv_end, %rsi
    call print_str
    mov %r12, %rdi              # first byte past AT_NULL
    call print_hex
    mov $msg_nl, %rsi
    call print_str

    # ---- raw dump: rsp at entry -> top of [stack] VMA ----
    mov %rbp, %r12              # dump start

    mov $msg_tail, %rsi
    call print_str
    mov $msg_tailnote, %rsi
    call print_str
    mov $msg_from, %rsi
    call print_str
    mov %r12, %rdi
    call print_hex
    mov $msg_nl, %rsi
    call print_str

    # find top of [stack]: probe pages upward with mincore(2) == syscall 27;
    # it returns -ENOMEM for unmapped ranges.
    lea 4095(%r12), %rax
    and $-4096, %rax
    mov %rax, %r9               # candidate page
    mov $512, %r10              # probe cap (pages = 2 MiB)
top_probe:
    mov %r9, %rdi
    mov $4096, %rsi
    mov $mincorebuf, %rdx
    mov $27, %rax               # SYS_mincore
    syscall
    test %rax, %rax
    jnz top_found               # unmapped -> r9 is one past the VMA
    add $4096, %r9
    dec %r10
    jnz top_probe
    mov $msg_cap, %rsi
    call print_str
top_found:
    mov $msg_top, %rsi
    call print_str
    mov %r9, %rdi
    call print_hex
    mov $msg_nl, %rsi
    call print_str

    mov %r9, %rdx               # length = top - rsp
    sub %r12, %rdx
    mov %r12, %rsi
    call hexdump

    mov $msg_done, %rsi
    call print_str

    mov $60, %rax
    xor %rdi, %rdi
    syscall

.type dump_ptr_entry, @function
dump_ptr_entry:                 # prints "[i] = 0xptr -> string" (no trailing \n)
    push %rax
    push %rdi
    push %rsi

    mov $msg_entry, %rsi
    call print_str
    mov %r14, %rdi
    call print_dec
    mov $msg_arrow, %rsi
    call print_str
    mov (%r12,%r14,8), %rax
    mov %rax, %rdi
    call print_hex
    mov $msg_string, %rsi
    call print_str
    mov (%r12,%r14,8), %rsi
    call print_str

    pop %rsi
    pop %rdi
    pop %rax
    ret

.type get_auxv_name, @function
get_auxv_name:                  # rdi = a_type -> rsi = name (never NULL)
    push %rax
    push %rcx
    mov $auxv_names, %rcx
gan_loop:
    mov (%rcx), %rax
    cmp $-1, %rax
    je gan_unknown
    cmp %rdi, %rax
    je gan_found
    add $16, %rcx
    jmp gan_loop
gan_found:
    mov 8(%rcx), %rsi
    jmp gan_ret
gan_unknown:
    mov $msg_unknown, %rsi
gan_ret:
    pop %rcx
    pop %rax
    ret

.type interp_auxv_val, @function
interp_auxv_val:                # rdi = a_type, rsi = a_val -> optional extra line
    push %rax
    push %rdi
    push %rsi
    push %r10

    mov %rsi, %r10

    cmp $25, %rdi               # AT_RANDOM
    je iv_random
    cmp $15, %rdi               # AT_PLATFORM
    je iv_string
    cmp $31, %rdi               # AT_EXECFN
    je iv_string
    cmp $4, %rdi                # AT_PHENT
    je iv_dec
    cmp $5, %rdi                # AT_PHNUM
    je iv_dec
    cmp $6, %rdi                # AT_PAGESZ
    je iv_dec
    cmp $8, %rdi                # AT_FLAGS
    je iv_dec
    cmp $11, %rdi               # AT_UID
    je iv_dec
    cmp $12, %rdi               # AT_EUID
    je iv_dec
    cmp $13, %rdi               # AT_GID
    je iv_dec
    cmp $14, %rdi               # AT_EGID
    je iv_dec
    cmp $17, %rdi               # AT_CLKTCK
    je iv_dec
    cmp $23, %rdi               # AT_SECURE
    je iv_dec
    cmp $51, %rdi               # AT_MINSIGSTKSZ
    je iv_dec
    jmp iv_done

iv_dec:
    mov $msg_pad, %rsi
    call print_str
    mov %r10, %rdi
    call print_dec
    mov $msg_nl, %rsi
    call print_str
    jmp iv_done

iv_string:
    mov $msg_q1, %rsi
    call print_str
    mov %r10, %rsi
    call print_str
    mov $msg_q2, %rsi
    call print_str
    jmp iv_done

iv_random:
    mov $msg_pad2, %rsi
    call print_str
    mov %r10, %rsi
    mov $16, %rdx
    call print_bytes
    mov $msg_nl, %rsi
    call print_str

iv_done:
    pop %r10
    pop %rsi
    pop %rdi
    pop %rax
    ret

.type print_str, @function
print_str:                      # rsi = NUL-terminated string, printed exactly
    push %rax
    push %rdi
    push %rsi
    push %rdx
    push %r8

    mov %rsi, %r8
    xor %rdx, %rdx
ps_len:
    cmpb $0, (%r8,%rdx,1)
    je ps_write
    inc %rdx
    jmp ps_len
ps_write:
    mov $1, %rax
    mov $1, %rdi
    mov %r8, %rsi
    syscall

    pop %r8
    pop %rdx
    pop %rsi
    pop %rdi
    pop %rax
    ret

.type print_hex, @function
print_hex:                      # rdi = value -> "0x%016lx" (no newline)
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi

    mov %rdi, %rax
    mov $hexbuf+17, %rsi
    mov $16, %rcx
ph_loop:
    mov %rax, %rbx
    and $15, %ebx
    cmp $9, %ebx
    jbe 1f
    add $7, %ebx
1:  add $48, %ebx
    mov %bl, (%rsi)
    dec %rsi
    shr $4, %rax
    loop ph_loop

    mov $1, %rax
    mov $1, %rdi
    mov $hexbuf, %rsi
    mov $18, %rdx
    syscall

    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    ret

.type print_dec, @function
print_dec:                      # rdi = value -> decimal (no newline)
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi

    mov %rdi, %rax
    mov $decbuf+20, %rsi
    mov $10, %rbx
pd_loop:
    xor %rdx, %rdx
    div %rbx
    add $48, %dl
    dec %rsi
    mov %dl, (%rsi)
    test %rax, %rax
    jnz pd_loop

    lea decbuf+20(%rip), %rdx
    sub %rsi, %rdx
    mov $1, %rax
    mov $1, %rdi
    syscall                     # rsi already at first digit

    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    ret

.type print_bytes, @function
print_bytes:                    # rsi = base, rdx = count (1..20) -> "XX XX ..." no newline
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %r8
    push %r9

    mov %rsi, %r8
    mov %rdx, %r9
    xor %rcx, %rcx
pb_loop:
    cmp %r9, %rcx
    jae pb_write
    movzbl (%r8,%rcx,1), %eax

    mov %rcx, %rdi
    lea (%rdi,%rdi,2), %rdi     # 3*i

    mov %rax, %rbx              # high nibble
    shr $4, %rbx
    and $15, %ebx
    cmp $9, %ebx
    jbe 1f
    add $7, %ebx
1:  add $48, %ebx
    mov %bl, bytebuf(%rdi)

    mov %rax, %rbx              # low nibble
    and $15, %ebx
    cmp $9, %ebx
    jbe 2f
    add $7, %ebx
2:  add $48, %ebx
    mov %bl, bytebuf+1(%rdi)
    movb $32, bytebuf+2(%rdi)   # separator (last one trimmed below)

    inc %rcx
    jmp pb_loop
pb_write:
    mov $1, %rax
    mov $1, %rdi
    mov $bytebuf, %rsi
    lea (%r9,%r9,2), %rdx       # 3*count
    dec %rdx
    syscall

    pop %r9
    pop %r8
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    ret

.type hexdump, @function
hexdump:                        # rsi = base, rdx = length; 16 bytes/line, 88-char lines
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %r8
    push %r9
    push %r10

    mov %rsi, %r8               # current ptr
    mov %rdx, %r9               # remaining
hd_line:
    cmp $0, %r9
    je hd_done

    mov $16, %r10               # n = min(16, remaining)
    cmp %r9, %r10
    jbe 1f
    mov %r9, %r10
1:
    # "0x" + 16 address digits at dumpbuf[2..17]
    mov $dumpbuf+17, %rdi
    mov %r8, %rax
    mov $16, %rcx
2:  mov %rax, %rbx
    and $15, %ebx
    cmp $9, %ebx
    jbe 3f
    add $7, %ebx
3:  add $48, %ebx
    mov %bl, (%rdi)
    dec %rdi
    shr $4, %rax
    loop 2b

    xor %rcx, %rcx              # i = 0..15
4:  cmp $16, %rcx
    jae 9f
    cmp %r10, %rcx
    jae 8f                      # past end of data: blank slots

    movzbl (%r8,%rcx,1), %eax

    mov %rcx, %rdi
    lea (%rdi,%rdi,2), %rdi
    add $20, %rdi               # 20 + 3*i

    mov %rax, %rbx              # high nibble
    shr $4, %rbx
    and $15, %ebx
    cmp $9, %ebx
    jbe 5f
    add $7, %ebx
5:  add $48, %ebx
    mov %bl, dumpbuf(%rdi)

    mov %rax, %rbx              # low nibble
    and $15, %ebx
    cmp $9, %ebx
    jbe 6f
    add $7, %ebx
6:  add $48, %ebx
    mov %bl, dumpbuf+1(%rdi)
    movb $32, dumpbuf+2(%rdi)

    mov %rax, %rbx              # printable ASCII or '.'
    cmp $32, %ebx
    jb 7f
    cmp $126, %ebx
    jbe 11f
7:  mov $46, %ebx               # '.'
11: mov %rcx, %rdi
    add $70, %rdi
    mov %bl, dumpbuf(%rdi)
    jmp 10f

8:  mov %rcx, %rdi
    lea (%rdi,%rdi,2), %rdi
    add $20, %rdi
    movb $32, dumpbuf(%rdi)
    movb $32, dumpbuf+1(%rdi)
    movb $32, dumpbuf+2(%rdi)
    mov %rcx, %rdi
    add $70, %rdi
    movb $32, dumpbuf(%rdi)

10: inc %rcx
    jmp 4b

9:  mov $1, %rax
    mov $1, %rdi
    mov $dumpbuf, %rsi
    mov $88, %rdx
    syscall

    add %r10, %r8
    sub %r10, %r9
    jmp hd_line

hd_done:
    pop %r10
    pop %r9
    pop %r8
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    ret

.section .rodata
banner:        .asciz "\n==== initial process stack dump ====\n"
msg_start:     .asciz "rsp at entry        : "
msg_align:     .asciz "rsp & 0xf           : "
msg_argc:      .asciz "argc                : "
msg_hexopen:   .asciz "  (hex: "
msg_pclose:    .asciz ")\n"
msg_nl:        .asciz "\n"
msg_argv:      .asciz "\n--- argv[] ---\n"
msg_env:       .asciz "\n--- envp[] ---\n"
msg_auxv:      .asciz "\n--- auxv[] ---\n"
msg_entry:     .asciz "["
msg_arrow:     .asciz "] = "
msg_string:    .asciz " -> "
msg_termslot:  .asciz "   <- NULL terminator (slot at "
msg_type:      .asciz "  a_type: "
msg_paren:     .asciz "  ("
msg_val:       .asciz "  a_val : "
msg_pad:       .asciz "        dec: "
msg_pad2:      .asciz "        bytes: "
msg_q1:        .asciz "        str: \""
msg_q2:        .asciz "\"\n"
msg_unknown:   .asciz "AT_?"
msg_auxv_end:  .asciz "auxv[] ends (past AT_NULL) at: "
msg_tail:      .asciz "\n--- raw dump: rsp at entry -> top of stack VMA ---\n"
msg_tailnote:  .asciz "(argv/envp/auxv arrays, align pad, AT_RANDOM, AT_PLATFORM,\n argv/env/AT_EXECFN strings, plus up to ~8 KiB of stale junk\n below the strings from arch_align_stack randomization)\n"
msg_from:      .asciz "dump from     : "
msg_top:       .asciz "stack VMA top : "
msg_cap:       .asciz "(mincore probe cap hit; stopping early)\n"
msg_done:      .asciz "\n==== end of dump ====\n"

n_AT_NULL:              .asciz "AT_NULL"
n_AT_IGNORE:            .asciz "AT_IGNORE"
n_AT_EXECFD:            .asciz "AT_EXECFD"
n_AT_PHDR:              .asciz "AT_PHDR"
n_AT_PHENT:             .asciz "AT_PHENT"
n_AT_PHNUM:             .asciz "AT_PHNUM"
n_AT_PAGESZ:            .asciz "AT_PAGESZ"
n_AT_BASE:              .asciz "AT_BASE"
n_AT_FLAGS:             .asciz "AT_FLAGS"
n_AT_ENTRY:             .asciz "AT_ENTRY"
n_AT_NOTELF:            .asciz "AT_NOTELF"
n_AT_UID:               .asciz "AT_UID"
n_AT_EUID:              .asciz "AT_EUID"
n_AT_GID:               .asciz "AT_GID"
n_AT_EGID:              .asciz "AT_EGID"
n_AT_PLATFORM:          .asciz "AT_PLATFORM"
n_AT_HWCAP:             .asciz "AT_HWCAP"
n_AT_CLKTCK:            .asciz "AT_CLKTCK"
n_AT_FPUCW:             .asciz "AT_FPUCW"
n_AT_DCACHEBSIZE:       .asciz "AT_DCACHEBSIZE"
n_AT_ICACHEBSIZE:       .asciz "AT_ICACHEBSIZE"
n_AT_UCACHEBSIZE:       .asciz "AT_UCACHEBSIZE"
n_AT_IGNOREPPC:         .asciz "AT_IGNOREPPC"
n_AT_SECURE:            .asciz "AT_SECURE"
n_AT_BASE_PLATFORM:     .asciz "AT_BASE_PLATFORM"
n_AT_RANDOM:            .asciz "AT_RANDOM"
n_AT_HWCAP2:            .asciz "AT_HWCAP2"
n_AT_RSEQ_FEATURE_SIZE: .asciz "AT_RSEQ_FEATURE_SIZE"
n_AT_RSEQ_ALIGN:        .asciz "AT_RSEQ_ALIGN"
n_AT_HWCAP3:            .asciz "AT_HWCAP3"
n_AT_HWCAP4:            .asciz "AT_HWCAP4"
n_AT_EXECFN:            .asciz "AT_EXECFN"
n_AT_SYSINFO:           .asciz "AT_SYSINFO"
n_AT_SYSINFO_EHDR:      .asciz "AT_SYSINFO_EHDR"
n_AT_L1I_CACHESIZE:     .asciz "AT_L1I_CACHESIZE"
n_AT_L1I_CACHEGEOMETRY: .asciz "AT_L1I_CACHEGEOMETRY"
n_AT_L1D_CACHESIZE:     .asciz "AT_L1D_CACHESIZE"
n_AT_L1D_CACHEGEOMETRY: .asciz "AT_L1D_CACHEGEOMETRY"
n_AT_L2_CACHESIZE:      .asciz "AT_L2_CACHESIZE"
n_AT_L2_CACHEGEOMETRY:  .asciz "AT_L2_CACHEGEOMETRY"
n_AT_L3_CACHESIZE:      .asciz "AT_L3_CACHESIZE"
n_AT_L3_CACHEGEOMETRY:  .asciz "AT_L3_CACHEGEOMETRY"
n_AT_MINSIGSTKSZ:       .asciz "AT_MINSIGSTKSZ"

.align 8
auxv_names:
    .quad 0,  n_AT_NULL
    .quad 1,  n_AT_IGNORE
    .quad 2,  n_AT_EXECFD
    .quad 3,  n_AT_PHDR
    .quad 4,  n_AT_PHENT
    .quad 5,  n_AT_PHNUM
    .quad 6,  n_AT_PAGESZ
    .quad 7,  n_AT_BASE
    .quad 8,  n_AT_FLAGS
    .quad 9,  n_AT_ENTRY
    .quad 10, n_AT_NOTELF
    .quad 11, n_AT_UID
    .quad 12, n_AT_EUID
    .quad 13, n_AT_GID
    .quad 14, n_AT_EGID
    .quad 15, n_AT_PLATFORM
    .quad 16, n_AT_HWCAP
    .quad 17, n_AT_CLKTCK
    .quad 18, n_AT_FPUCW
    .quad 19, n_AT_DCACHEBSIZE
    .quad 20, n_AT_ICACHEBSIZE
    .quad 21, n_AT_UCACHEBSIZE
    .quad 22, n_AT_IGNOREPPC
    .quad 23, n_AT_SECURE
    .quad 24, n_AT_BASE_PLATFORM
    .quad 25, n_AT_RANDOM
    .quad 26, n_AT_HWCAP2
    .quad 27, n_AT_RSEQ_FEATURE_SIZE
    .quad 28, n_AT_RSEQ_ALIGN
    .quad 29, n_AT_HWCAP3
    .quad 30, n_AT_HWCAP4
    .quad 31, n_AT_EXECFN
    .quad 32, n_AT_SYSINFO
    .quad 33, n_AT_SYSINFO_EHDR
    .quad 40, n_AT_L1I_CACHESIZE
    .quad 41, n_AT_L1I_CACHEGEOMETRY
    .quad 42, n_AT_L1D_CACHESIZE
    .quad 43, n_AT_L1D_CACHEGEOMETRY
    .quad 44, n_AT_L2_CACHESIZE
    .quad 45, n_AT_L2_CACHEGEOMETRY
    .quad 46, n_AT_L3_CACHESIZE
    .quad 47, n_AT_L3_CACHEGEOMETRY
    .quad 51, n_AT_MINSIGSTKSZ
    .quad -1, 0

.section .data
hexbuf:  .ascii "0x0000000000000000"      # print_hex scratch (18 bytes)
dumpbuf: .ascii "0x0000000000000000  "    # hexdump line: 0x + 16 addr digits + 2 sp
         .space 48                        # 16 x "XX "
         .ascii " |"
         .space 16                        # ascii gutter
         .ascii "|\n"

.section .bss
.align 16
decbuf:     .skip 20
bytebuf:    .skip 64
mincorebuf: .skip 64

.section .note.GNU-stack,"",@progbits
