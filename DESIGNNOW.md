# znu -> hybrid: ELF loader moves to userspace, jell-o stays in-kernel

## Today (from repo)
sys_spawn / sys_execve (arch/x86/syscall.c) read the file into kmalloc'd memory and call
create_process_from_elf / replace_process_with_elf (lib/libc/elf/load.c, 743 lines:
segments, PT_TLS, RELRO, NX, auxv, interp). No kernel IPC exists (kernel/mailbox.c is per-CPU IPI tasking).

## Target
Kernel keeps: PMM/VMM, scheduler, syscalls, VFS/devfs/procfs, drivers, jell-o loader.
`elfd` (userspace server, pid 2, started from /bin/init) owns: ELF parse, PT_INTERP, PIE bias,
TLS image, RELRO, auxv, stack layout.

## Kernel additions (minimal mechanism, no ELF knowledge)
1. Ports + sync IPC: port_create, ipc_call(port,msg,reply), ipc_recv, ipc_reply. Fixed 64-byte
   register-sized messages + optional one grant (page range) per message. Block via existing wait_channel.
2. Capability-ish privilege: JO_F_SERVER binary or init may `port_register("elfd")`.
3. Process-construction syscalls, callable only by the registered loader server:
   - proc_new()                         -> handle to empty process (new PML4, no threads)
   - proc_map(h, uva, len, prot, src)   -> map fresh zeroed pages, optionally copy from server buffer
   - proc_protect(h, uva, len, prot)    -> RELRO / NX fixups
   - proc_set_tls(h, base)              -> fs base (arch_prctl equivalent)
   - proc_start(h, entry, rsp)          -> make runnable
   The old PML4-switch atomicity trick from replace_process_with_elf becomes: elfd builds into a
   *new* proc handle, then `proc_exec_commit(old, new)` swaps address spaces atomically in-kernel.
4. spawn/execve become: read file -> sniff magic -> JO? load in-kernel : ipc_call(elfd, {path/buffer grant, argv, envp}).
   Fallback: if elfd is not up yet (early boot), kernel may only load .jo. So /bin/init and elfd are .jo files.

## Boot order
Limine initramfs -> kernel -> exec /bin/init (.jo) -> init spawns /bin/elfd (.jo, JO_F_SERVER)
-> elfd registers port -> later ELF programs (zline shell, musl binaries) go through elfd.
Self-hosting consequence: init, elfd and anything needed before elfd MUST be jell-o.

## Phases
A. Add jo.h + process_populate_from_jo + magic sniff in spawn/execve (this folder). Ship init as .jo.
B. Ports/IPC + grants.  C. proc_* syscalls.  D. Port load.c to userspace elfd (user/elfd/),
   using proc_map instead of hhdm_copy_to_user.  E. Delete ELF path from kernel (keep modl.c: .ko loading is separate).

## Pitfalls specific to znu
- execve atomicity + the open iretq #GP / kernel_stack-after-exec bug: fix that BEFORE phase D;
  an IPC-driven exec multiplies context switches through that path.
- do_wait must block at the syscall boundary (your earlier fix); ipc_call must too, never yield from ring 0.
- Server crash while a proc_new handle is live => kernel must reap half-built processes (handle owner = server pid).
- elfd reading user files needs VFS access: give it normal open/read, don't add kernel shortcuts.
- Sniff magic, not extension (.jo or none).

## Build a jell-o file
gcc -static -nostdlib -ffreestanding -fno-pic -no-pie -T scripts/jo.ld a.c -o a.elf
python3 scripts/mkjo.py a.elf a.jo [--stack 0x10000] [--server]
(mkjo = objcopy -O binary + 64-byte header: 8 u64 = magic, version, flags, load_vaddr, entry_off, image_size, mem_size, stack_size.)

