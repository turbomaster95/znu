#ifndef _ZNU_SYSCALLS_H
#define _ZNU_SYSCALLS_H

#define ZNU_SYS_zipc             (-1L)
#define ZNU_SYS_spawn            (-2L)
#define ZNU_SYS_zfilt            (-3L)

#define ZNU_SYS_proc_new         (-4L)
#define ZNU_SYS_proc_map         (-5L)
#define ZNU_SYS_proc_protect     (-6L)
#define ZNU_SYS_proc_set_tls     (-7L)
#define ZNU_SYS_proc_set_meta    (-8L)
#define ZNU_SYS_proc_start       (-9L)
#define ZNU_SYS_proc_exec_commit (-10L)
#define ZNU_SYS_proc_destroy     (-11L)
#define ZNU_SYS_shutdown         (-12L)
#define ZNU_SYS_proc_list        (-13L)
#define ZNU_SYS_sysctl           (-14L)
#define ZNU_SYS_sysctl_byname    (-15L)

#define ZNU_PROC_F_KTHREAD       (1U << 0)


#define ZNU_ELFD_SPAWN       1L
#define ZNU_ELFD_EXEC        2L
#define ELFD_SPAWN           ZNU_ELFD_SPAWN
#define ELFD_EXEC            ZNU_ELFD_EXEC

#endif
