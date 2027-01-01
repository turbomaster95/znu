#include <termios.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <proc.h>
#include <devfs.h>
#include <kernel/tty.h>
#include <stdio.h>
#include <page.h>
#include <fcntl.h>

extern void terminal_backspace(void);
extern void terminal_putchar(char c);
extern void debug_putcharn(char c);

tty_t ttys[MAX_TTYS];
tty_device_t tty_devices[MAX_TTYS];

static vfs_node_t tty_nodes[MAX_TTYS];

int active_tty = 0;

static inline bool tty_buf_empty(tty_t* tty) {
    return tty->cooked_head == tty->cooked_tail;
}

static inline bool tty_buf_full(tty_t* tty) {
    return ((tty->cooked_head + 1) % TTY_BUF_SIZE)
        == tty->cooked_tail;
}

static inline void tty_buf_put(tty_t* tty, char c) {
    if (tty_buf_full(tty))
        return;

    tty->cooked_buf[tty->cooked_head] = c;
    tty->cooked_head =
        (tty->cooked_head + 1) % TTY_BUF_SIZE;
}

static inline char tty_buf_get(tty_t* tty) {
    char c = tty->cooked_buf[tty->cooked_tail];

    tty->cooked_tail =
        (tty->cooked_tail + 1) % TTY_BUF_SIZE;

    return c;
}

static void tty_wake_reader(tty_t* tty) {
    process_t* proc;

    if (!tty || !tty->waiting_reader)
        return;

    proc = tty->waiting_reader;
    tty->waiting_reader = NULL;

    if (proc->state != TASK_WAITING)
        return;

    if (proc->wait_reason != WAIT_TTY)
        return;

    if (proc->wait_channel != tty)
        return;

    proc->wait_reason = WAIT_NONE;
    proc->wait_channel = NULL;
    proc->wait_pid = -1;
    proc->state = TASK_READY;
    #ifdef KRNLDBG
    p_trace("tty", "waking pid=%llu state=%d", proc->pid, proc->state);
    #endif
}

size_t tty_read(tty_t* tty, char* buf, size_t count, bool nonblock) {
    if (!tty || !buf || count == 0)
        return 0;

    _uaccess_begin();
    size_t got = 0;

    #ifdef KRNLDBG
    p_trace("tty", "read enter pid=%llu tty=%p count=%zu nonblock=%d",
        current_process ? current_process->pid : 0,
        (void*)tty,
        count,
        (int)nonblock);

    #endif
    while (got < count) {
        while (tty_buf_empty(tty)) {
	    #ifdef KRNLDBG
            p_trace("tty", "empty pid=%llu nonblock=%d waiter=%p state=%d",
        	        current_process ? current_process->pid : 0,
                	(int)nonblock,
        	        (void*)tty->waiting_reader,
        	        tty->waiting_reader ? tty->waiting_reader->state : -1);
            #endif

            if (nonblock) {
                _uaccess_end();
                return got;
            }

            if (!current_process)
                break;

            tty->waiting_reader = current_process;
            current_process->wait_reason = WAIT_TTY;
            current_process->wait_channel = tty;
            current_process->wait_pid = -1;
            current_process->state = TASK_WAITING;

	    #ifdef KRNLDBG
       	    p_trace("tty", "blocking pid=%llu waiter=%p",
                	current_process ? current_process->pid : 0,
        	        (void*)tty->waiting_reader);
	    #endif

            arch_enable_interrupts();
            arch_ret_halt();
            arch_disable_interrupts();

	    #ifdef KRNLDBG
            p_trace("tty", "resumed pid=%llu state=%d head=%zu tail=%zu", current_process ? current_process->pid : 0, current_process ? current_process->state : -1, tty->cooked_head, tty->cooked_tail);
            #endif
	}

        if (tty_buf_empty(tty))
            break;

        buf[got++] = tty_buf_get(tty);

        if (tty->termios.c_lflag & ICANON) {
            if (buf[got - 1] == '\n')
                break;
        }
    }
    _uaccess_end();
    return got;
}

long tty_write(tty_t* tty, const char* buf, size_t count) {
    //debugln("tty_write called");
    if (!tty || !buf)
        return -1;

    _uaccess_begin(); // THIS FRICKS UP SMAP AND KILLS THE KERNEL PLS DONT REMOVE!!
    for (size_t i = 0; i < count; i++) {
       char c = buf[i];

       if ((tty->termios.c_oflag & OPOST) && (tty->termios.c_oflag & ONLCR) && c == '\n') {
	  debug_putcharn('\r');
       }

       terminal_putchar(c);
       debug_putcharn(c);
    }
    _uaccess_end(); // SAME AS _uaccess_begin();

    return (long)count;
}

static int tty_vfs_read(vfs_node_t* node,
                        void* buf,
                        size_t size,
                        size_t offset) {
    (void)offset;

    if (!node || !buf)
        return -1;

    tty_device_t* dev = (tty_device_t*)node->internal_data;
    if (!dev || !dev->tty)
        return -1;

    tty_t* target_tty = dev->tty;
    if (dev == &tty_devices[0]) {
        target_tty = &ttys[active_tty];
    }

    bool nonblock = false;

    if (current_process) {
        for (int i = 0; i < MAX_FILES; i++) {
            vfs_file_t* f = current_process->files[i];
            if (f && f->node == node) {
                nonblock = (f->flags & O_NONBLOCK) != 0;
                break;
            }
        }
    }

    return (int)tty_read(target_tty, buf, size, nonblock);
}

static int tty_vfs_write(vfs_node_t* node,
                         const void* buf,
                         size_t size,
                         size_t offset) {
    (void)offset;

    if (!node || !buf)
        return -1;

    tty_device_t* dev = (tty_device_t*)node->internal_data;
    if (!dev || !dev->tty)
        return -1;

    tty_t* target_tty = dev->tty;
    if (dev == &tty_devices[0]) {
        target_tty = &ttys[active_tty];
    }

    return (int)tty_write(target_tty, (const char*)buf, size);
}

static int tty_vfs_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    (void)node;
    return tty_ioctl(request, argp);
}

static vfs_ops_t tty_vfs_ops = {
    .read = tty_vfs_read,
    .write = tty_vfs_write,
    .ioctl = tty_vfs_ioctl
};

void tty_init(void) {
    memset(ttys, 0, sizeof(ttys));
    memset(tty_devices, 0, sizeof(tty_devices));
    memset(tty_nodes, 0, sizeof(tty_nodes));

    vfs_node_t* dev = vfs_path_to_node("/dev");

    for (int i = 0; i < MAX_TTYS; i++) {

        tty_t* tty = &ttys[i];

        tty->termios.c_lflag =
            ICANON | ECHO | ISIG;

        tty->termios.c_iflag = ICRNL;

        tty->termios.c_oflag = OPOST | ONLCR; 

        tty_device_t* devobj =
            &tty_devices[i];

        devobj->tty = tty;

        vfs_node_t* node =
            &tty_nodes[i];

        snprintf(
            node->name,
            sizeof(node->name),
            "tty%d",
            i
        );

        node->type = VFS_DEVICE;
        node->ops = &tty_vfs_ops;
        node->internal_data = devobj;

        devobj->node = node;

        vfs_add_child(dev, node);
    }

    /* Aliases for the active console: /dev/tty and /dev/console */
    {
        vfs_node_t* node = vfs_create_node("tty", VFS_DEVICE);
        if (node) { node->ops = &tty_vfs_ops; node->internal_data = &tty_devices[0]; vfs_add_child(dev, node); }
        node = vfs_create_node("console", VFS_DEVICE);
        if (node) { node->ops = &tty_vfs_ops; node->internal_data = &tty_devices[0]; vfs_add_child(dev, node); }
    }
}

void tty_input_char(int id, char c) {
    tty_t *tty = &ttys[id];

    if ((tty->termios.c_iflag & ICRNL) && c == '\r')
        c = '\n';

    if (!(tty->termios.c_lflag & ICANON)) {

       if (tty->termios.c_lflag & ECHO) {

          if (c == 127) {
              terminal_backspace();
          } else {
              terminal_putchar(c);
              debug_putcharn(c);
          }
       }

       size_t next = (tty->cooked_head + 1) % TTY_BUF_SIZE;

       if (next != tty->cooked_tail) {
          tty->cooked_buf[tty->cooked_head] = c;
          tty->cooked_head = next;
       }

       tty_wake_reader(tty);
       return;
    }

    if (c == 127) {
        if (tty->line_len > 0) {
            tty->line_len--;

            if (tty->termios.c_lflag & ECHO) {
		terminal_backspace();
	    }
        }
        return;
    }

    if (tty->termios.c_lflag & ECHO) {
        terminal_putchar(c);
        debug_putcharn(c);
    }

    if (tty->line_len >= (TTY_BUF_SIZE - 1)) {
        tty->line_len = 0;
        return;
    }

    tty->line_buf[tty->line_len++] = c;

    if (c == '\n') {

        for (size_t i = 0; i < tty->line_len; i++) {

            size_t next = (tty->cooked_head + 1) % TTY_BUF_SIZE;

            if (next == tty->cooked_tail)
                break;

            tty->cooked_buf[tty->cooked_head] =
                tty->line_buf[i];

            tty->cooked_head = next;
        }

        tty->line_len = 0;

        tty_wake_reader(tty);
    }
}

int tty_ioctl(unsigned long request, void* argp) {
    tty_t* tty = &ttys[active_tty];
    // p_trace("tty_ioctl req=%lx", request);
    if (!argp)
        return -1;

    switch (request) {

        case 0x5401:
            memcpy(
                argp,
                &tty->termios,
                sizeof(struct termios)
            );
            return 0;

        case 0x5402:
        case 0x5403:
        case 0x5404:
            memcpy(
                &tty->termios,
                argp,
                sizeof(struct termios)
            );
            return 0;

        case 0x5413: {
            uint16_t* ws =
                (uint16_t*)argp;

            ws[0] = 25;
            ws[1] = 80;
            ws[2] = 0;
            ws[3] = 0;

            return 0;
        }
    }

    return -1;
}

vfs_file_t* tty_open_file(int id, int flags) {
    if (id < 0 || id >= MAX_TTYS)
        return NULL;

    vfs_file_t* file =
        kmalloc(sizeof(vfs_file_t));

    if (!file)
        return NULL;

    memset(file, 0, sizeof(vfs_file_t));

    file->node = tty_devices[id].node;
    file->flags = flags;
    file->pos = 0;

    return file;
}
