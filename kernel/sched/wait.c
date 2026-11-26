#include <sched/wait.h>
#include <sched/scheduler.h>
#include <sched/signal.h>
#include <sched/process.h>
#include <asm/irq_flags.h>
#include <mihos/errno.h>

/**
 * Whether an interruptible sleep ends: a signal to take, or the thread must end.
 *
 * @param self The calling thread.
 * @return true if it ends (the sleep returns -EINTR).
 */
static bool sleep_interrupted(thread_t *self)
{
    return signal_pending(self->process) || process_thread_must_end(self);
}

void wait_queue_init(wait_queue_t *queue)
{
    list_init(&queue->threads);
}

void wait_queue_sleep_locked(wait_queue_t *queue, spinlock_t *lock)
{
    spinlock_release(lock);
    scheduler_block(&queue->threads);
    spinlock_acquire(lock);
}

int wait_queue_sleep_interruptible(wait_queue_t *queue, spinlock_t *lock)
{
    thread_t *self = scheduler_current();

    if (sleep_interrupted(self))
        return -EINTR;

    self->interruptible = true;
    wait_queue_sleep_locked(queue, lock);
    self->interruptible = false;

    return sleep_interrupted(self) ? -EINTR : 0;
}

int wait_queue_sleep_interruptible_timeout(wait_queue_t *queue, spinlock_t *lock, uint64_t ticks)
{
    thread_t *self = scheduler_current();

    if (sleep_interrupted(self))
        return -EINTR;

    self->interruptible = true;
    bool woken = wait_queue_sleep_locked_timeout(queue, lock, ticks);
    self->interruptible = false;

    if (sleep_interrupted(self))
        return -EINTR;

    return woken ? 0 : -ETIMEDOUT;
}

bool wait_queue_sleep_locked_timeout(wait_queue_t *queue, spinlock_t *lock, uint64_t ticks)
{
    spinlock_release(lock);
    bool woken = scheduler_block_timeout(&queue->threads, ticks);
    spinlock_acquire(lock);
    return woken;
}

bool wait_queue_wake_one(wait_queue_t *queue)
{
    irq_flags_t flags = irq_save();
    bool woken = false;

    if (!list_empty(&queue->threads))
    {
        scheduler_wake(list_container(queue->threads.next, thread_t, run_link));
        woken = true;
    }

    irq_restore(flags);
    return woken;
}

size_t wait_queue_wake_all(wait_queue_t *queue)
{
    irq_flags_t flags = irq_save();
    size_t count = 0;

    // scheduler_wake() unlinks the thread, so the queue shrinks every iteration
    while (!list_empty(&queue->threads))
    {
        scheduler_wake(list_container(queue->threads.next, thread_t, run_link));
        count++;
    }

    irq_restore(flags);
    return count;
}