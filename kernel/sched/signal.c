#include <sched/signal.h>
#include <arch/signal.h>
#include <mihos/signal.h>
#include <sched/process.h>
#include <sched/scheduler.h>
#include <sched/thread.h>

#define SIGNAL_STOPS (MIHOS_SIGNAL_BIT(SIGSTOP) | MIHOS_SIGNAL_BIT(SIGTSTP) | MIHOS_SIGNAL_BIT(SIGTTIN) | MIHOS_SIGNAL_BIT(SIGTTOU))

static bool signal_ignored_by_default(int signal)
{
    switch (signal)
    {
    case SIGCHLD:
    case SIGCONT:
    case SIGURG:
    case SIGWINCH:
        return true;
    default:
        return false;
    }
}

/**
 * @brief Whether a signal does nothing for a given process.
 *
 * @param p The process.
 * @param signal The signal.
 * @return true if the signal is ignored or has the default action and is ignored by default.
 */
static bool signal_does_nothing(process_t *p, int signal)
{
    void (*handler)(int) = p->signals.actions[signal].sa_handler;
    return handler == SIG_IGN || (handler == SIG_DFL && signal_ignored_by_default(signal));
}

void signal_send(process_t *p, int signal)
{
    if (p == NULL)
        return;

    guard(spinlock, &p->lock);

    // Its threads are gone once the process exited: state is set under this lock
    if (p->state == PROCESS_EXITED)
        return;

    // init takes only what it has a handler for: its exit panics the kernel
    if (p->pid == PROCESS_INIT_PID && p->signals.actions[signal].sa_handler == SIG_DFL)
        return;

    // These two act at once, whatever the signal's action: a stopped process runs nothing else
    if (signal == SIGCONT || signal == SIGKILL)
    {
        p->stop.stopped = false;
        wait_queue_wake_all(&p->stop.resume_waiters);
    }

    sigset_t bit = MIHOS_SIGNAL_BIT(signal);

    if (signal == SIGCONT)
        p->signals.pending &= ~SIGNAL_STOPS;
    else if ((SIGNAL_STOPS & bit) != 0)
        p->signals.pending &= ~MIHOS_SIGNAL_BIT(SIGCONT);

    // A blocked signal stays: the action may change before it is unblocked
    if ((p->signals.blocked & bit) == 0 && signal_does_nothing(p, signal))
        return;

    p->signals.pending |= bit;

    if ((p->signals.blocked & bit) != 0)
        return;

    // Any one thread can take it: wake the first one asleep in an interruptible sleep. None while
    // the process is being created; a running thread sees it on its way back to user space
    list_t *pos;
    list_for_each(pos, &p->threads)
    {
        thread_t *thread = list_container(pos, thread_t, process_link);
        if (thread->interruptible)
        {
            scheduler_wake(thread);
            return;
        }
    }
}

void signal_force(int signal)
{
    process_t *p = scheduler_current()->process;
    sigset_t bit = MIHOS_SIGNAL_BIT(signal);

    guard(spinlock, &p->lock);

    if ((p->signals.blocked & bit) != 0 ||
        p->signals.actions[signal].sa_handler == SIG_IGN)
    {
        p->signals.blocked &= ~bit;
        p->signals.actions[signal] = (struct sigaction){0};
    }

    p->signals.pending |= bit;
}

bool signal_pending(process_t *p)
{
    return p != NULL && (p->signals.pending & ~p->signals.blocked) != 0;
}

bool signal_refused(process_t *p, int signal)
{
    return (p->signals.blocked & MIHOS_SIGNAL_BIT(signal)) != 0 || p->signals.actions[signal].sa_handler == SIG_IGN;
}

void signal_action_set(process_t *p, int signal, const struct sigaction *action)
{
    guard(spinlock, &p->lock);

    p->signals.actions[signal] = *action;
    p->signals.actions[signal].sa_mask &= ~SIGNAL_UNBLOCKABLE;

    if (signal_does_nothing(p, signal))
        p->signals.pending &= ~MIHOS_SIGNAL_BIT(signal);
}

void signal_inherit(process_t *child, process_t *parent)
{
    for (int signal = 0; signal < NSIG; signal++)
        child->signals.actions[signal] = parent->signals.actions[signal];

    child->signals.blocked = parent->signals.blocked;
}

void signal_exec_reset(process_t *p)
{
    for (int signal = 0; signal < NSIG; signal++)
        if (p->signals.actions[signal].sa_handler != SIG_IGN)
            p->signals.actions[signal] = (struct sigaction){0};
}

void signal_deliver(void)
{
    thread_t *thread = scheduler_current();
    process_t *p = thread->process;

    while (process_thread_must_end(thread) || signal_pending(p))
    {
        // Another thread called exit or exec, or took a fatal signal: nothing else runs here
        if (process_thread_must_end(thread))
            process_thread_exit(0);

        // Bit 0 is signal 1
        int signal = __builtin_ctzll(p->signals.pending & ~p->signals.blocked) + 1;
        struct sigaction action = p->signals.actions[signal];
        p->signals.pending &= ~MIHOS_SIGNAL_BIT(signal);

        if (signal_does_nothing(p, signal))
            continue;

        if (action.sa_handler == SIG_DFL)
        {
            if ((SIGNAL_STOPS & MIHOS_SIGNAL_BIT(signal)) == 0)
                process_exit_signal(signal);

            // Nothing of the program runs, so it must not see EINTR
            arch_syscall_restart(thread->stack, thread->stack_size, thread->syscall_number);
            process_stop(signal);
            continue;
        }

        if ((action.sa_flags & SA_RESTART) != 0)
            arch_syscall_restart(thread->stack, thread->stack_size, thread->syscall_number);

        if (arch_signal_frame_push(
                thread->stack,
                thread->stack_size,
                p->space,
                signal,
                (uintptr_t)action.sa_handler,
                (uintptr_t)action.sa_restorer,
                p->signals.blocked) != 0)
            process_exit_signal(SIGSEGV);

        // Its own signal too, so a handler is not entered again while it runs
        sigset_t block = action.sa_mask;
        if ((action.sa_flags & SA_NODEFER) == 0)
            block |= MIHOS_SIGNAL_BIT(signal);

        p->signals.blocked |= block & ~SIGNAL_UNBLOCKABLE;

        if ((action.sa_flags & SA_RESETHAND) != 0)
            p->signals.actions[signal] = (struct sigaction){0};

        return;
    }
}