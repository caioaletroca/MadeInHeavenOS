#ifndef _SCHED_SIGNAL_H_
#define _SCHED_SIGNAL_H_

#include <stdbool.h>
#include <sched/process.h>
#include <sched/thread.h>

#define SIGNAL_UNBLOCKABLE (MIHOS_SIGNAL_BIT(SIGKILL) | MIHOS_SIGNAL_BIT(SIGSTOP))

/**
 * @brief Sends a fault to the current thread. A fault cannot be refused: the
 * instruction would fault forever, so blocked or ignored becomes the default action.
 *
 * @param signal The signal for the fault.
 */
void signal_force(int signal);

/**
 * @brief Replaces a signal's action. Ignoring it drops one already waiting.
 */
void signal_action_set(process_t *p, int signal, const struct sigaction *action);

/**
 * @brief What a new process takes from its parent: the actions. Not pending signals, and not
 * the mask: its thread takes that from the thread that created it.
 */
void signal_inherit(process_t *child, process_t *parent);

/**
 * @brief exec: handlers live in the old program, so they go back to the default.
 * Ignored signals, the mask and pending signals stay.
 */
void signal_exec_reset(process_t *p);

/**
 * @brief Records a signal for a process: one of its threads that does not block it takes it,
 * woken if it is asleep where a signal ends the sleep.
 *
 * Does nothing for init without a handler, for a process that already exited, and, unless it is blocked, for a signal
 * that would do nothing.
 *
 * @param p The target process.
 * @param signal The signal, 1..31.
 */
void signal_send(process_t *p, int signal);

/**
 * @brief Records a signal for one thread of a process, as signal_send does for the process:
 * only that thread takes it. Its action is still the process's, so a fatal one ends them all.
 *
 * @param p The process.
 * @param thread_id The thread's id.
 * @param signal The signal, 1..31, or 0 to only check that the thread exists.
 * @return 0, or -ESRCH if p has no thread with that id.
 */
long signal_send_thread(process_t *p, uint32_t thread_id, int signal);

/**
 * @brief Whether a thread has a signal waiting that it does not block: its own or its process's.
 *
 * @param thread The thread. A kernel thread has none.
 * @return true if a signal is pending, false otherwise.
 */
bool signal_pending(const thread_t *thread);

/**
 * @brief Sets the signals a thread blocks; SIGKILL and SIGSTOP never are.
 *
 * @param thread The calling thread.
 * @param blocked Its new mask.
 */
void signal_mask_set(thread_t *thread, sigset_t blocked);

/**
 * @brief Acts on the current thread's pending signals, if any, and stops it while its process
 * is stopped. Call only on the thread's own stack, on the way back to user mode. Does not
 * return when a signal ends the process.
 */
void signal_deliver(void);

/**
 * @brief Whether a thread blocks or its process ignores a signal, so sending it would change nothing now.
 *
 * @param thread The thread.
 * @param signal The signal.
 * @return true if it is blocked or ignored.
 */
bool signal_refused(const thread_t *thread, int signal);

#endif // _SCHED_SIGNAL_H_