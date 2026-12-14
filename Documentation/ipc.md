# zipc - native IPC

Small enough to learn in five minutes, general enough to build servers on
(this is the substrate for moving the ELF loader, VFS, drivers into userspace).

## Concepts

| thing | what it is |
|-------|-----------|
| **port** | kernel object: a bounded FIFO (64 messages) |
| **handle** | per-process capability to a port. A small integer, unforgeable, generation-checked (a stale id after close/reuse is `-EBADF`, never a different port) |
| **rights** | `SEND`, `RECV`, `GRANT` (may be dup'd / sent in a message), `REPLY` (one-shot) |
| **message** | `label` + 6 words + <= 4 KiB payload + <= 4 handles |
| **call** | send + one-shot reply capability + wait, in one syscall |
| **name** | tiny registry for bootstrap: `register("fs")` / `lookup("fs")` |

One syscall, **401** (`zipc`), with an op code. New features are new ops, not new syscall numbers.
Errors are `-errno`. Timeouts are `ZIPC_FOREVER` (-1), `ZIPC_NOWAIT` (0) or milliseconds.

## Using it

```c
#include <zipc.h>

/* server */
long port = zipc_port();
zipc_register(port, "demo.calc");
zipc_serve(port, handler, ctx, buf, sizeof buf);   /* recv -> handler -> reply loop */

/* client */
long svc = zipc_lookup("demo.calc");
struct zipc_msg m = ZIPC_MSG(OP_ADD);  m.w[0] = 40; m.w[1] = 2;
zipc_call(svc, &m, &m, ZIPC_FOREVER);              /* m.w[0] == 42 */
```

`user/ipcdemo` is a complete example (fork, serve, call, payloads).

### Operations

`port` `close` `dup(h, rights)` `send` `recv` `call` `poll` `register` `unregister` `lookup` `stat` `info`
(see `include/sys/zipc.h`, which is the whole ABI).

### RPC (call / reply)

`call` creates a private reply port, sends your request carrying a one-shot `SEND|REPLY`
handle, and sleeps on the reply. The server sees that handle in `msg.reply` and answers with
`zipc_reply()` (a plain send; the handle is consumed). If the server closes the handle or dies
without replying, the caller gets `-EPIPE` instead of hanging forever.

### Capabilities

* Handles are the only authority. You can only talk to ports you hold handles to.
* `dup` can only *reduce* rights, and only for handles with `GRANT`.
* Send handles inside a message (`nhandles`, `handles[]`); they must have `GRANT`. Default is copy;
  `ZIPC_MSG_MOVE` moves them. The receiver gets fresh handle ids in `msg.handles[]`.
* `msg.sender` is filled in by the kernel (pid), so servers can identify clients.
* Handles survive `execve`, are not inherited by `fork`. Bootstrap with the name registry
  (or pass a handle in a message).

### Failure semantics

* All send handles gone and queue empty: `recv` -> `-EPIPE`; poll reports `IN|HUP`.
* Receive side gone: `send` -> `-EPIPE`; queued messages are discarded (their handles released).
* Process exit closes every handle immediately, so peers learn about it at exit, not at reap.
* Registered names disappear when the service port loses its last receiver.
* Receive buffer too small: `-EMSGSIZE`, `data_len` is set to the needed size, message stays queued.
* Receiver handle table full: `-ENOSPC`, message stays queued.

### poll

`zipc_poll(fds, n, timeout)` waits on up to 32 handles: `IN` (message or hangup), `OUT`
(send won't block), `HUP`, `ERR` (bad handle). Returns the number ready.

## Extending

* **New protocol** (fs, net, loader): pick labels, define the words/payload layout in a header. No kernel change.
* **New kernel feature**: add an `enum zipc_op` value and an `op_*` function in `kernel/ipc.c`. Messages carry
  `size`, so `struct zipc_msg` can grow at the end: old binaries keep working (missing fields read as 0).
* **Policy**: `op_register` has a marked hook to restrict names (e.g. `sys.*`) to trusted pids.

## Implementation notes (kernel/ipc.c)

* One global irq-safe spinlock; user memory is validated as mapped *before* the lock, copied with stac/clac inside it.
* Blocking = **syscall restart**: the task is parked and `rip -= 2` so `syscall` re-executes on wake. All copying
  therefore happens in the caller's own address space; wakeups are "mark runnable, retry decides", so spurious wakeups
  are harmless. Timeouts use `TASK_SLEEPING` + `sleep_deadline`; the deadline is kept across restarts.
* Wait channels are the port pointer (and a global channel for `poll`); wakeups scan `processes[]` (MAX 64).
* Limits: 64 handles/process, 64 queued messages/port, 4 KiB payload, 32 names.
* Known limits: a handle cycle (port A's queue holding a handle to A) leaks until reboot; the scheduler's
  existing park-then-save window (same as `tty`/`do_wait`) applies on SMP.
* Tests: the logic was exercised on the host against stubs (call/reply, EPIPE, timeouts, queue full, EMSGSIZE,
  handle move, stale ids, exit cleanup) and is ASan-clean.
