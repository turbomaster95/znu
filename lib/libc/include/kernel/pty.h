#ifndef _KERNEL_PTY_H
#define _KERNEL_PTY_H

#include <vfs.h>
#include <stdint.h>
#include <stdbool.h>

#define MAX_PTYS 16

void pty_init(void);

// Returns true if node is /dev/ptmx.
bool pty_is_ptmx(vfs_node_t* node);

// Allocates a new pty pair and returns the master node, or NULL.
vfs_node_t* pty_open_master(void);

// Poll revents for a pty master or slave node.
short pty_poll_node(vfs_node_t* node);

#endif
