#include <sched/signal.h>
#include <arch/signal.h>
#include <mihos/signal.h>
#include <mihos/errno.h>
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
 * @brief Whether an action does nothing for a signal.
 *
 * @param action The signal's action.
 * @param signal The signal.
 * @return true if the signal is ignored or has the default action and is ignored by default.
 */
static bool signal_does_nothing(const struct sigaction *action, int signal)
{
    return action->sa_handler == SIG_IGN ||
           (action->sa_handler == SIG_DFL && signal_ignored_by_default(signal));
}

/**
 * Drop signals waiting anywhere in a process: sent to it, or to one of its threads.
 *
 * @param p The process, whose lock the caller holds.
 * @param set The signals to drop.
 */
static void signal_discard_locked(process_t *p, sigset_t set)
{
    p->signals.pending &= ~set;

    list_t *pos;
    list_for_each(pos, &p->threads)
    {
        thread_t *thread = list_container(pos, thread_t, process_link);
        thread->signals.pending &= ~set;
    }
}

/**
 * The thread that takes a signal sent to the whole process: one asleep where a signal ends
 * the sleep, so it takes it now; else any that does not block it, which sees it on its way
 * back to user space.
 *
 * @param p The process, whose lock the caller holds.
 * @param bit The signal's bit.
 * @return The thread, or NULL if every thread blocks it (or there is none yet).
 */
static thread_t *signal_taker_locked(process_t *p, sigset_t bit)
{
    thread_t *taker = NULL;

    list_t *pos;
    list_for_each(pos, &p->threads)
    {
        thread_t *thread = list_container(pos, thread_t, process_link);
        if ((thread->signals.blocked & bit) != 0)
            continue;

        if (thread->interruptible)
            return thread;

        if (taker == NULL)
            taker = thread;
    }

    return taker;
}

/**
 * Record a signal for a process or for one of its threads, and wake the thread that takes it.
 *
 * @param p The process, whose lock the caller holds.
 * @param thread The thread it is for, or NULL: for whichever thread does not block it.
 * @param signal The signal, 1..31.
 */
static void signal_send_locked(process_t *p, thread_t *thread, int signal)
{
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
        signal_discard_locked(p, SIGNAL_STOPS);
    else if ((SIGNAL_STOPS & bit) != 0)
        signal_discard_locked(p, MIHOS_SIGNAL_BIT(SIGCONT));

    thread_t *taker = thread != NULL ? thread : signal_taker_locked(p, bit);
    bool blocked = taker == NULL || (taker->signals.blocked & bit) != 0;

    // A blocked signal stays: the action may change before it is unblocked
    if (!blocked && signal_does_nothing(&p->signals.actions[signal], signal))
        return;

    if (thread != NULL)
        thread->signals.pending |= bit;
    else
        p->signals.pending |= bit;

    if (!blocked && taker->interruptible)
        scheduler_wake(taker);
}

void signal_send(process_t *p, int signal)
{
    if (p == NULL)
        return;

    guard(spinlock, &p->lock);
    signal_send_locked(p, NULL, signal);
}

long signal_send_thread(process_t *p, uint32_t thread_id, int signal)
{
    guard(spinlock, &p->lock);

    // A thread on the list stays alive while we hold the lock: it leaves the list under it
    list_t *pos;
    list_for_each(pos, &p->threads)
    {
        thread_t *thread = list_container(pos, thread_t, process_link);
        if (thread->id != thread_id)
            continue;

        if (signal != 0)
            signal_send_locked(p, thread, signal);
        return 0;
    }

    return -ESRCH;
}

void signal_force(int signal)
{
    thread_t *thread = scheduler_current();
    process_t *p = thread->process;
    sigset_t bit = MIHOS_SIGNAL_BIT(signal);

    guard(spinlock, &p->lock);

    if ((thread->signals.blocked & bit) != 0 ||
        p->signals.actions[signal].sa_handler == SIG_IGN)
    {
        thread->signals.blocked &= ~bit;
        p->signals.actions[signal] = (struct sigaction){0};
    }

    // To the faulting thread: the fault is in its code, its handler must run there
    thread->signals.pending |= bit;
}

bool signal_pending(const thread_t *thread)
{
    process_t *p = thread->process;
    return p != NULL && ((thread->signals.pending | p->signals.pending) & ~thread->signals.blocked) != 0;
}

void signal_mask_set(thread_t *thread, sigset_t blocked)
{
    guard(spinlock, &thread->process->lock);
    thread->signals.blocked = blocked & ~SIGNAL_UNBLOCKABLE;
}

bool signal_refused(const thread_t *thread, int signal)
{
    guard(spinlock, &thread->process->lock);
    return (thread->signals.blocked & MIHOS_SIGNAL_BIT(signal)) != 0 ||
           thread->process->signals.actions[signal].sa_handler == SIG_IGN;
}

void signal_action_set(process_t *p, int signal, const struct sigaction *action)
{
    guard(spinlock, &p->lock);

    p->signals.actions[signal] = *action;
    p->signals.actions[signal].sa_mask &= ~SIGNAL_UNBLOCKABLE;

    if (signal_does_nothing(&p->signals.actions[signal], signal))
        signal_discard_locked(p, MIHOS_SIGNAL_BIT(signal));
}

void signal_inherit(process_t *child, process_t *parent)
{
    for (int signal = 0; signal < NSIG; signal++)
        child->signals.actions[signal] = parent->signals.actions[signal];
}

void signal_exec_reset(process_t *p)
{
    for (int signal = 0; signal < NSIG; signal++)
        if (p->signals.actions[signal].sa_handler != SIG_IGN)
            p->signals.actions[signal] = (struct sigaction){0};
}

/**
 * Take the next signal the thread does not block: its own first (a fault is handled where it
 * happened), then the process's.
 *
 * @param thread The calling thread.
 * @param action Filled with the signal's action, as it was when taken.
 * @return The signal, or 0 if there is none.
 */
static int signal_take(thread_t *thread, struct sigaction *action)
{
    process_t *p = thread->process;
    guard(spinlock, &p->lock);

    sigset_t *from = &thread->signals.pending;
    if ((*from & ~thread->signals.blocked) == 0)
        from = &p->signals.pending;

    sigset_t ready = *from & ~thread->signals.blocked;
    if (ready == 0)
        return 0;

    // Bit 0 is signal 1
    int signal = __builtin_ctzll(ready) + 1;
    *from &= ~MIHOS_SIGNAL_BIT(signal);
    *action = p->signals.actions[signal];
    return signal;
}

void signal_deliver(void)
{
    thread_t *thread = scheduler_current();
    process_t *p = thread->process;

    for (;;)
    {
        // Another thread called exit or exec, or took a fatal signal: nothing else runs here
        if (process_thread_must_end(thread))
            process_thread_exit(0);

        // Another thread took a stop signal: this one stops too, until SIGCONT. Read without
        // the lock: process_stop_wait reads it again under it
        if (p->stop.stopped)
        {
            // Nothing of the program runs, so it must not see EINTR
            arch_syscall_restart(thread->stack, thread->stack_size, thread->syscall_number);
            process_stop_wait();
            continue;
        }

        struct sigaction action;
        int signal = signal_take(thread, &action);
        if (signal == 0)
            return;

        if (signal_does_nothing(&action, signal))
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
                thread->signals.blocked) != 0)
            process_exit_signal(SIGSEGV);

        // Its own signal too, so a handler is not entered again while it runs
        sigset_t block = action.sa_mask;
        if ((action.sa_flags & SA_NODEFER) == 0)
            block |= MIHOS_SIGNAL_BIT(signal);

        scoped_guard(spinlock, &p->lock)
        {
            thread->signals.blocked |= block & ~SIGNAL_UNBLOCKABLE;

            if ((action.sa_flags & SA_RESETHAND) != 0)
                p->signals.actions[signal] = (struct sigaction){0};
        }

        return;
    }
}