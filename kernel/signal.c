#include <proc.h>
#include <string.h>
#include <regs.h>
#include <znu/uaccess.h>
#include <fault.h>

void kernel_signal_raise(process_t* proc, int signum) {
    if (!proc || signum <= 0 || signum >= NSIG) return;
    if (proc->state == TASK_ZOMBIE) return;

    proc->pending_signals |= (1ULL << signum);

    if (proc->state == TASK_WAITING || proc->state == TASK_SLEEPING) {
        proc->state = TASK_READY;
    }
}

void signal_check_and_deliver(registers_t* regs) {
    process_t *p = current_process;
    if (!p || p->inside_signal_handler) return;

    uint64_t actionable = p->pending_signals & ~p->blocked_signals;
    if (!actionable) return;

    int signum = 0;
    for (int i = 1; i < NSIG; i++) {
        if (actionable & (1ULL << i)) {
            signum = i;
            break;
        }
    }
    if (!signum) return;

    p->pending_signals &= ~(1ULL << signum);

    uintptr_t handler = p->signal_handlers[signum];
    uint64_t flags = p->signal_flags[signum];

    if (handler == 1) return;

    if (handler == 0) {
        if (signum == SIGCHLD || signum == SIGURG || signum == SIGWINCH ||
            signum == SIGCONT || signum == SIGSTOP || signum == 20 ||
            signum == 21 || signum == 22) {
            return;
        }
        do_exit(128 + signum);
        return;
    }

    p->inside_signal_handler = true;
    memcpy(&p->saved_user_context, regs, sizeof(registers_t));

    uintptr_t sp = regs->rsp;
    if ((flags & SA_ONSTACK) && p->sigaltstack_sp && p->sigaltstack_size) {
        sp = p->sigaltstack_sp + p->sigaltstack_size;
    }
    sp = (sp - 128) & ~15ULL;

    uintptr_t *ret_addr = (uintptr_t *)(sp - 8);
    uintptr_t restorer = (flags & SA_RESTORER) ? p->signal_restorer[signum] : 0;
    takeout(ret_addr, &restorer, sizeof(restorer));

    regs->rsp = (uint64_t)ret_addr;
    regs->rip = handler;
    regs->rdi = (uint64_t)signum;
    regs->rax = 0;
}
