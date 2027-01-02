#include <generated/asm-offsets.h>   

default rel
[BITS 64]
global syscall_entry
extern syscall_handler
extern scheduler_dispatch
extern main_cpu_context

syscall_entry:
    ; Do NOT depend on swapgs/IA32_KERNEL_GS_BASE here: under KVM the
    ; MSR_KERNEL_GS_BASE MSR is not reliably restored across vmentry, so
    ; GS can be 0 at syscall entry and [gs:8] would store to linear 0x8.
    ; main_cpu_context is a single global (this kernel is CPU-local), so
    ; absolute addressing works identically on real hardware and under KVM.
    mov [main_cpu_context + 8], rsp   ; save user RSP into user_stack_scratch
    mov rsp, [main_cpu_context]       ; load kernel stack from kernel_stack

    push qword 0x1B         ; ss (User Data Segment)
    push qword [main_cpu_context + 8]   ; rsp (Original User RSP)
    push r11                ; rflags (sysret caches user flags in r11)
    push qword 0x23         ; cs (User Code Segment)
    push rcx                ; rip (sysret caches user instruction pointer in rcx)
    
    push qword 0            ; err_code
    push qword 0            ; int_no
    
    ; Push general purpose registers
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    
    ; Push data segments
    xor rax, rax
    mov ax, ds
    push rax
    mov ax, es
    push rax

    mov rdi, rsp

    mov rbp, rsp
    and rsp, -16
    
    call syscall_handler
    
    mov rsp, rbp

    cmp rax, 1
    je .block_current_process

    cmp rax, rsp
    jne .switch_to_new_context

.return_to_user:
    pop rax
    mov es, ax
    pop rax
    mov ds, ax

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax

    add rsp, 16             ; Skip int_no and err_code (2 * 8 bytes)

    ; Return via iretq so we can resume either ring 3 or ring 0 (idle/kthread).
    ; sysret only works for ring 3 and was causing kernel RIPs to run in user mode.
    test qword [rsp + 8], 3
    jz .ret_kernel
    swapgs
.ret_kernel:
    iretq

.block_current_process:
    mov rdi, rsp
    call scheduler_dispatch          ; Returns the registers_t* of the newly elected task
    
.switch_to_new_context:
    mov rsp, rax

    extern current_process
    mov rdi, [current_process] 
    mov rsi, [rdi + OFFSET_KSTACK_TOP]
    mov [main_cpu_context], rsi          ; kernel_stack = kstack_top

    jmp .return_to_user

section .note.GNU-stack noalloc noexec nowrite progbits
