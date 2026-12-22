#ifndef _ZNU_SYSCALLS_H
#define _ZNU_SYSCALLS_H

//
// * znu-specific syscall numbers.
// *
// * Like Mach machine traps, znu extensions live at NEGATIVE syscall numbers so
// * they can never collide with a Linux syscall that exists today or is added
// * later.  Linux uses 0..~450 and positive numbers are considered its namespace;
// * we only claim -1 and below.
// *
// * Keep this file byte-identical to lib/ulibc/include/znu_syscalls.h.
//
#define ZNU_SYS_zipc             (-1L)    // native IPC (all ops via one trap)
#define ZNU_SYS_spawn            (-2L)    // spawn a process from a file
#define ZNU_SYS_zfilt            (-3L)    // znu filter engine

// proc_*: privileged process-construction traps (init / JO_F_SERVER only)
#define ZNU_SYS_proc_new         (-4L)
#define ZNU_SYS_proc_map         (-5L)
#define ZNU_SYS_proc_protect     (-6L)
#define ZNU_SYS_proc_set_tls     (-7L)
#define ZNU_SYS_proc_set_meta    (-8L)
#define ZNU_SYS_proc_start       (-9L)
#define ZNU_SYS_proc_exec_commit (-10L)
#define ZNU_SYS_proc_destroy     (-11L)
#define ZNU_SYS_shutdown         (-12L)   // halt the machine (no Linux equivalent)
#define ZNU_SYS_proc_list        (-13L)
#define ZNU_SYS_sysctl           (-14L)   // bsd sysctl
#define ZNU_SYS_sysctl_byname    (-15L)

#define ZNU_PROC_F_KTHREAD       (1U << 0)


// zipc request labels understood by the "elfd" service.
#define ZNU_ELFD_SPAWN       1L    // build + start a new process, reply with pid
#define ZNU_ELFD_EXEC        2L    // build a staged image, reply with proc handle
#define ELFD_SPAWN           ZNU_ELFD_SPAWN
#define ELFD_EXEC            ZNU_ELFD_EXEC

#endif  // _ZNU_SYSCALLS_H
