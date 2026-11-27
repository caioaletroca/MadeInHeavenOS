#include "internal.h"

// ---- The dispatch: a syscall number to its sys_* function ----

long syscall_dispatch(unsigned long number, unsigned long arg0, unsigned long arg1, unsigned long arg2, unsigned long arg3, unsigned long arg4, unsigned long arg5)
{
    switch (number)
    {
    case SYS_EXIT:
        return sys_exit((long)arg0);
    case SYS_BRK:
        return sys_brk((uintptr_t)arg0);
    case SYS_FORK:
        return sys_fork();
    case SYS_WRITE:
        return sys_write(arg0, arg1, arg2);
    case SYS_CLOSE:
        return sys_close(arg0);
    case SYS_READ:
        return sys_read(arg0, arg1, arg2);
    case SYS_SPAWN:
        return sys_spawn(arg0, arg1, arg2);
    case SYS_WAIT:
        return sys_wait((long)arg0, arg1, (int)arg2);
    case SYS_REBOOT:
        return sys_reboot((long)arg0);
    case SYS_GETPID:
        return sys_getpid();
    case SYS_GETPPID:
        return sys_getppid();
    case SYS_OPEN:
        return sys_open(arg0, (int)arg1, (uint32_t)arg2);
    case SYS_LSEEK:
        return sys_lseek((unsigned long)arg0, (long)arg1, (int)arg2);
    case SYS_GETDENTS:
        return sys_getdents(arg0, (uintptr_t)arg1, (size_t)arg2);
    case SYS_STAT:
        return sys_stat((uintptr_t)arg0, (uintptr_t)arg1);
    case SYS_FSTAT:
        return sys_fstat((unsigned long)arg0, (uintptr_t)arg1);
    case SYS_IOCTL:
        return sys_ioctl((unsigned long)arg0, (unsigned long)arg1, (uintptr_t)arg2);
    case SYS_FTRUNCATE:
        return sys_ftruncate((unsigned long)arg0, (long)arg1);
    case SYS_TRUNCATE:
        return sys_truncate(arg0, (long)arg1);
    case SYS_UNLINK:
        return sys_unlink((uintptr_t)arg0);
    case SYS_MKDIR:
        return sys_mkdir((uintptr_t)arg0, (uint32_t)arg1);
    case SYS_RMDIR:
        return sys_rmdir((uintptr_t)arg0);
    case SYS_CHDIR:
        return sys_chdir((uintptr_t)arg0);
    case SYS_GETCWD:
        return sys_getcwd((uintptr_t)arg0, (size_t)arg1);
    case SYS_DUP:
        return sys_dup((unsigned long)arg0);
    case SYS_DUP2:
        return sys_dup2((unsigned long)arg0, (unsigned long)arg1);
    case SYS_PIPE:
        return sys_pipe((uintptr_t)arg0);
    case SYS_FCNTL:
        return sys_fcntl(arg0, (int)arg1, (long)arg2);
    case SYS_EXEC:
        return sys_exec(arg0, arg1, arg2);
    case SYS_KILL:
        return sys_kill((long)arg0, (int)arg1);
    case SYS_SIGACTION:
        return sys_sigaction((int)arg0, arg1, arg2);
    case SYS_SIGPROCMASK:
        return sys_sigprocmask((int)arg0, arg1, arg2);
    case SYS_SIGRETURN:
        return sys_sigreturn();
    case SYS_SIGPENDING:
        return sys_sigpending(arg0);
    case SYS_PAUSE:
        return sys_pause();
    case SYS_SETPGID:
        return sys_setpgid((long)arg0, (long)arg1);
    case SYS_GETPGID:
        return sys_getpgid((long)arg0);
    case SYS_SETSID:
        return sys_setsid();
    case SYS_GETSID:
        return sys_getsid((long)arg0);
    case SYS_CLOCK_GETTIME:
        return sys_clock_gettime((int)arg0, (uintptr_t)arg1);
    case SYS_NANOSLEEP:
        return sys_nanosleep((uintptr_t)arg0, (uintptr_t)arg1);
    case SYS_MMAP:
        return sys_mmap((uintptr_t)arg0, (size_t)arg1, (unsigned int)arg2, (unsigned int)arg3, (long)arg4, (long)arg5);
    case SYS_MUNMAP:
        return sys_munmap((uintptr_t)arg0, (size_t)arg1);
    case SYS_MPROTECT:
        return sys_mprotect((uintptr_t)arg0, (size_t)arg1, (unsigned int)arg2);
    case SYS_SET_THREAD_POINTER:
        return sys_set_thread_pointer((uintptr_t)arg0);
    case SYS_FUTEX_WAIT:
        return sys_futex_wait((uintptr_t)arg0, (uint32_t)arg1, (uintptr_t)arg2);
    case SYS_FUTEX_WAKE:
        return sys_futex_wake((uintptr_t)arg0, (size_t)arg1);
    case SYS_GETUID:
        return sys_getuid();
    case SYS_GETEUID:
        return sys_geteuid();
    case SYS_GETGID:
        return sys_getgid();
    case SYS_GETEGID:
        return sys_getegid();
    case SYS_RENAME:
        return sys_rename((uintptr_t)arg0, (uintptr_t)arg1);
    case SYS_UTIMENSAT:
        return sys_utimensat((int)arg0, (uintptr_t)arg1, (uintptr_t)arg2, (int)arg3);
    case SYS_LSTAT:
        return sys_lstat((uintptr_t)arg0, (uintptr_t)arg1);
    case SYS_READLINK:
        return sys_readlink((uintptr_t)arg0, (uintptr_t)arg1, (long)arg2);
    case SYS_SYMLINK:
        return sys_symlink((uintptr_t)arg0, (uintptr_t)arg1);
    case SYS_FCHMODAT:
        return sys_fchmodat((int)arg0, (uintptr_t)arg1, (uint32_t)arg2, (int)arg3);
    case SYS_FCHOWNAT:
        return sys_fchownat((int)arg0, (uintptr_t)arg1, (uint32_t)arg2, (uint32_t)arg3, (int)arg4);
    case SYS_UMASK:
        return sys_umask((uint32_t)arg0);
    case SYS_GETTID:
        return sys_gettid();
    case SYS_THREAD_CREATE:
        return sys_thread_create((uintptr_t)arg0, (uintptr_t)arg1);
    case SYS_THREAD_EXIT:
        return sys_thread_exit();
    case SYS_THREAD_KILL:
        return sys_thread_kill((long)arg0, (int)arg1);
    default:
        return -ENOSYS;
    }
}