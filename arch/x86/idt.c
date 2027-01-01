#include <idt.h>
#include <stdlib.h>
#include <string.h>
#include <pi.h>
#include <page.h>
#include <lapic.h>
#include <timekeeper.h>
#include <proc.h>
#include <kernel/display.h>
#include <symbols.h>
#include <misc.h>
#include <mailbox.h>
#include <regs.h>
#include <input.h>
#include <net.h>

extern void hcf(void);
struct idt_entry idt[256] ALIGNED(16);
struct idtr idtr_instance;

static int cnt = 0;

#define MAX_INTERRUPTS 256

typedef void (*isr_t)(registers_t*);
static isr_t interrupt_handlers[MAX_INTERRUPTS];

/* Externs from the ASM file */
extern void isr0(void);
extern void isr32(void);
extern void* isr_ptr_table[];

extern volatile uint64_t timer_ticks;
extern volatile bool lapic_timer_fired;
extern bool krnl_init_done;
extern bool vmm_ready;
extern volatile bool screen_lock;

#ifdef CONFIG_SMP
extern void smp_flush_logs_to_screen(void);
#endif

extern void nmi_panic_handler_stub(void);
extern void signal_check_and_deliver(registers_t* regs);

void idt_set_gate(uint8_t vector, void *isr, uint8_t ist_index) {
    uint64_t addr = (uint64_t)isr;
    idt[vector].isr_low    = (uint16_t)addr;
    idt[vector].kernel_cs  = 0x08;
    idt[vector].ist        = ist_index & 0x07;
    idt[vector].attributes = 0x8E; // Present, Ring 0, Interrupt Gate
    idt[vector].isr_mid    = (uint16_t)(addr >> 16);
    idt[vector].isr_high   = (uint32_t)(addr >> 32);
    idt[vector].reserved   = 0;
}

static int frame_count = 0;

void nmi_panic_handler_c(void) {
    serial_putchar('!');
    serial_putchar(get_cpu_id() + '0');
}


void register_interrupt_handler(uint8_t n, isr_t handler, const char* name) {
     interrupt_handlers[n] = handler;
     p_debug("idt", "Registered handler for %s", name);
}

registers_t* k_exception_handler(registers_t *regs) {
    uint8_t int_no = regs->int_no;

    if (int_no < 32) {
        if (int_no == 14) { // Page Fault
            uint64_t cr2;
            __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));

            bool not_present = !(regs->err_code & 0x01);
            bool is_user     =  (regs->err_code & 0x04) != 0;
	    bool is_fetch = (regs->err_code & 0x10) != 0;
            bool is_stack    = (cr2 >= 0x7FFFF0000000ULL && cr2 < 0x800000000000ULL);

	    if (not_present && is_user && !is_fetch && is_stack && (regs->cs & 3) == 3 && current_process && current_process != idle_process && cr2 >= current_process->stack_min && cr2 < regs->rsp) {
                extern void* palloc_zero(void);
                extern void map_page(uint64_t* pml4, uintptr_t virt,
                                     uint64_t phys, uint64_t flags);

                uintptr_t page_addr = cr2 & ~0xFFFULL;
                void* phys = palloc_zero();
                if (phys) {
                    map_page(current_process->pml4, page_addr,
                             (uint64_t)phys,
                             PTE_PRESENT | PTE_WRITABLE | PTE_USER);
                    current_process->stack_top = page_addr;
                    return regs;
                }
            }

            debugln("Page Fault at %p (err=0x%x)", (void*)cr2,
                    (unsigned)regs->err_code);

            if (current_process) {
                debugln("last syscall nr=%ld", (long)current_process->syscall_nr);
            }
        }

        /* A fault in ring 3 belongs to the process: kill it and keep the system.
         * Only kernel-mode faults (kernel bugs) are fatal. */
        if ((regs->cs & 3) == 3 && current_process && current_process != idle_process) {
            uint64_t fault_addr = 0;
            if (int_no == 14) __asm__ volatile("mov %%cr2, %0" : "=r"(fault_addr));
            int sig = (int_no == 6) ? 4 /* SIGILL */ : 11 /* SIGSEGV */;
            debugln("[fault] pid %lu killed (signal %d): vector %d at RIP %p addr %p err 0x%x%s",
                    (unsigned long)current_process->pid, sig, (int)int_no,
                    (void*)regs->rip, (void*)fault_addr, (unsigned)regs->err_code,
                    (int_no == 14 && fault_addr < 0x1000) ? " (NULL dereference)" : "");
            return do_exit_fault(sig);
        }

        lapic_broadcast_panic_nmi();
        debugln("\n--- CRITICAL CPU EXCEPTION at CPU %d : %d ---",
                get_cpu_id(), (int)int_no);
        debugln("Error Code: 0x%x | RIP: %p | RSP: %p",
                (unsigned)regs->err_code, (void*)regs->rip, (void*)regs->rsp);
        debugln("RAX: %p", (void*)regs->rax);

        if (int_no == 14) {
            uint64_t cr2;
            __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
            debugln("Faulting Address: %p", (void*)cr2);

            if (regs->rip >= 0xFFFF800000000000ULL &&
                regs->rip <  0xFFFFFFFFFFFFFFFFULL) {
                uint8_t *instruction = (uint8_t*)regs->rip;
                debugln("Opcode at RIP: %02x %02x %02x %02x",
                        instruction[0], instruction[1],
                        instruction[2], instruction[3]);
            } else {
                debugln("RIP is invalid, cannot read opcode");
            }
        }

        print_stacktrace((uint64_t*)regs->rbp, 20);

        __asm__ volatile("cli");
        while (1) {
            __asm__ volatile("hlt");
        }
	UNREACHABLE();
    } else if (int_no == LAPIC_TIMER_VECTOR) {
        timer_ticks++;
        lapic_timer_fired = true;

        timekeeper_on_tick();

        regs = scheduler_dispatch(regs);

	if (!regs) panic("[idt] scheduler returned NULL");

	//net_poll();
	cnt++;
	if (cnt == 1000) {
	    // p_trace("TICK!");
	    cnt = 0;
	}

	if (regs && (regs->cs & 0x3) == 3) {
            signal_check_and_deliver(regs);
        }

	#ifdef CONFIG_SMP
	smp_flush_logs_to_screen();
	#endif

	// entropy_garden();
        lapic_eoi();
    } else if (int_no == 0x30) {
        regs = scheduler_dispatch(regs);
	if (!regs) panic("[idt] scheduler returned NULL");

        if (regs && (regs->cs & 0x3) == 3) {
            signal_check_and_deliver(regs);
        }

	#ifdef CONFIG_SMP
        smp_flush_logs_to_screen();
        #endif

    } else if (int_no == 33 || int_no == 44) {
        /* Unified PS/2 drain. Keyboard and mouse share ONE 8042 output
           buffer; status bit 0x20 says which device the byte came from.
           Handlers that read port 0x60 unconditionally steal the other
           device's byte, leaving the 8042 IRQ lines stuck high with no
           new edges - which wedges ALL PS/2 input. Drain the whole
           queue on either IRQ and route each byte by its source bit. */
        for (;;) {
            uint8_t status = inb(0x64);
            if (!(status & 1)) break;
            uint8_t b = inb(0x60);
            if (status & 0x20) { /* mouse byte */
                static uint8_t pkt[3];
                static int idx = 0;
                if (idx != 0 || (b & 0x08)) {
                    pkt[idx++] = b;
                    if (idx == 3) {
                        keyboard_push_mouse_packet(pkt[0], pkt[1], pkt[2]);
                        idx = 0;
                    }
                }
            } else { /* keyboard scancode */
                static bool ctrl_pressed = false;
                if (b == 0x1D) ctrl_pressed = true;
                else if (b == 0x9D) ctrl_pressed = false; // Release
                if (ctrl_pressed && b == 0x2E) {
                    if (current_process && current_process->pid > 1) { // Don't kill init
                        extern void kernel_signal_raise(process_t* proc, int signum);
                        kernel_signal_raise(current_process, SIGINT);
                    }
                } else {
                    keyboard_handle_scancode(b);
                }
            }
        }
        if (int_no > 40) outb(0xA0, 0x20); /* slave EOI (IRQ12 cascade) */
        outb(0x20, 0x20); /* master EOI */
    } else if (int_no == IPI_WAKEUP_VECTOR) {
        serial_putchar('W');
        lapic_eoi();
    } else if (int_no >= 32 && int_no <= 47 && int_no != 33) {
	if (interrupt_handlers[int_no] != NULL) {
            interrupt_handlers[int_no](regs);
        } else {
            if (int_no > 40) outb(0xA0, 0x20);
            outb(0x20, 0x20);
        }
    } else {
        // We must issue an EOI to prevent the LAPIC from infinite-looping.
        lapic_eoi();
    }

    return regs;
}

void idt_init(void) {
    memset(idt, 0, sizeof(struct idt_entry) * 256);

    for (int i = 0; i < 256; i++) {
        idt_set_gate(i, isr_ptr_table[i], 0);
    }

    p_info("idt", "Set all IDT gates");

    idt_set_gate(8,  isr_ptr_table[8],  1); // Vector 8: #DF Double Fault
    idt_set_gate(14, isr_ptr_table[14], 1); // Vector 14: #PF Page Fault

    idtr_instance.limit = (sizeof(struct idt_entry) * 256) - 1;
    idtr_instance.base  = (uint64_t)&idt;

    asm volatile ("lidt %0" : : "m"(idtr_instance));

    p_info("idt", "Ran lidt!");

    pic_remap();

    outb(0x21, 0xFD);

    outb(0xA1, 0xFF);

    p_info("idt", "IDT initialized.");
}


void idt_global_init(void) {
    memset(idt, 0, sizeof(struct idt_entry) * 256);

    for (int i = 0; i < 256; i++) {
        idt_set_gate(i, isr_ptr_table[i], 0);
    }


    idt_set_gate(2, (void*)nmi_panic_handler_stub, 0);
    idt_set_gate(8,  isr_ptr_table[8],  1); // Vector 8: #DF Double Fault
    idt_set_gate(14, isr_ptr_table[14], 1); // Vector 14: #PF Page Fault

    idtr_instance.limit = (sizeof(struct idt_entry) * 256) - 1;
    idtr_instance.base  = (uint64_t)&idt;

    pic_remap();
    outb(0x21, 0xFD);
    outb(0xA1, 0xFF);
}

void idt_local_load(void) {
    asm volatile ("lidt %0" : : "m"(idtr_instance));
}

uint64_t get_timer_ticks(void) {
    return timer_ticks;
}
