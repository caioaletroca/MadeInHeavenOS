#include <mihos/signal.h>
#include <mihos/errno.h>
#include <sched/signal.h>
#include <arch/signal.h>
#include "internal.h"

/**
 * kill(pid, signal): sends a signal to a process, to the caller's group (pid 0),
 * to group -pid (pid < -1), or to everyone but init and the caller (pid -1).
 * Signal 0 sends nothing and only checks that the target exists.
 */
long sys_kill(long pid, int signal)
{
    if (signal < 0 || signal >= NSIG)
        return -EINVAL;

    process_t *caller = scheduler_current()->process;

    if (pid == -1)
        return process_signal_everyone(caller, signal);

    if (pid == 0)
        return process_signal_group((uint32_t)process_group_get(caller, 0), signal);

    if (pid < 0)
        return process_signal_group((uint32_t)-pid, signal);

    process_t *p = process_find((uint32_t)pid);
    if (p == NULL)
        return -ESRCH;

    if (signal != 0)
        signal_send(p, signal);

    process_release(p);
    return 0;
}

/**
 * sys_sigaction(signal, action, old): examines or changes the action taken by a process on receipt of a specific signal.
 */
long sys_sigaction(int signal, uintptr_t action, uintptr_t old)
{
    process_t *p = scheduler_current()->process;

    if (signal <= 0 || signal >= NSIG)
        return -EINVAL;

    if (action != 0 && (SIGNAL_UNBLOCKABLE & MIHOS_SIGNAL_BIT(signal)) != 0)
        return -EINVAL;

    struct sigaction incoming;
    if (action != 0 && address_space_read(syscall_space(), action, &incoming, sizeof(incoming)) != 0)
        return -EFAULT;

    if (old != 0 && address_space_write(syscall_space(), old, &p->signals.actions[signal], sizeof(struct sigaction)) != 0)
        return -EFAULT;

    if (action != 0)
        signal_action_set(p, signal, &incoming);

    return 0;
}

/**
 * thread_kill(tid, signal): sends a signal to one thread of the calling process (pthread_kill).
 * That thread takes it, or keeps it while it blocks it. What it does is the process's action,
 * so a fatal one still ends every thread. Signal 0 sends nothing and only checks that the
 * thread exists.
 *
 * @return 0, -EINVAL (a bad id or signal), or -ESRCH (no such thread in this process).
 */
long sys_thread_kill(long tid, int signal)
{
    if (tid <= 0 || tid > UINT32_MAX || signal < 0 || signal >= NSIG)
        return -EINVAL;

    return signal_send_thread(scheduler_current()->process, (uint32_t)tid, signal);
}

/**
 * sys_sigprocmask(how, set, old): examines or changes the signals the calling thread blocks.
 * Each thread has its own mask (pthread_sigmask).
 */
long sys_sigprocmask(int how, uintptr_t set, uintptr_t old)
{
    thread_t *thread = scheduler_current();

    // Only this thread writes its mask, so it reads it without the lock
    sigset_t current = thread->signals.blocked;
    sigset_t blocked = current;

    if (set != 0)
    {
        sigset_t incoming;
        if (address_space_read(syscall_space(), set, &incoming, sizeof(incoming)) != 0)
            return -EFAULT;

        switch (how)
        {
        case SIG_BLOCK:
            blocked |= incoming;
            break;
        case SIG_UNBLOCK:
            blocked &= ~incoming;
            break;
        case SIG_SETMASK:
            blocked = incoming;
            break;
        default:
            return -EINVAL;
        }
    }

    if (old != 0 && address_space_write(syscall_space(), old, &current, sizeof(current)) != 0)
        return -EFAULT;

    signal_mask_set(thread, blocked);
    return 0;
}

/**
 * sys_sigreturn(): returns from a signal handler, restoring the previous signal mask and return value.
 */
long sys_sigreturn(void)
{
    thread_t *thread = scheduler_current();
    process_t *p = thread->process;
    uint64_t blocked;
    long result;

    // No system call of the program ends here, whatever the restored rax says
    thread->syscall_number = SYSCALL_NOT_RESTARTABLE;

    if (arch_signal_frame_pop(
            thread->stack,
            thread->stack_size,
            p->space,
            &blocked,
            &result) != 0)
    {
        signal_force(SIGSEGV);
        return 0;
    }

    signal_mask_set(thread, blocked);
    return result;
}

/**
 * sys_sigpending(set): returns the signals waiting for the calling thread because it blocks
 * them: its own, and the process's.
 */
long sys_sigpending(uintptr_t set)
{
    thread_t *thread = scheduler_current();
    process_t *p = thread->process;
    sigset_t waiting;

    scoped_guard(spinlock, &p->lock)
    {
        waiting = (thread->signals.pending | p->signals.pending) & thread->signals.blocked;
    }

    if (address_space_write(syscall_space(), set, &waiting, sizeof(waiting)) != 0)
        return -EFAULT;

    return 0;
}

/**
 * sys_pause(): suspends the calling process until a signal is received.
 */
long sys_pause(void)
{
    thread_t *thread = scheduler_current();
    thread->syscall_number = SYSCALL_NOT_RESTARTABLE;

    wait_queue_t nobody;
    wait_queue_init(&nobody);
    spinlock_t lock = SPINLOCK_INIT;

    guard(spinlock, &lock);
    while (wait_queue_sleep_interruptible(&nobody, &lock) == 0)
        ;

    return -EINTR;
}