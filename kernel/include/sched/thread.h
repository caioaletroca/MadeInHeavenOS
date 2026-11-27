#ifndef _THREAD_H_
#define _THREAD_H_

#include <stddef.h>
#include <stdint.h>
#include <sys/list.h>
#include <asm/fpu.h>
#include <mm/kernel_stack.h>
#include <mihos/signal.h>

typedef void (*thread_entry_t)(void *arg);

// Default stack size for threads: a kernel stack, with its guard page below (mm/kernel_stack.c)
#define THREAD_STACK_SIZE KERNEL_STACK_SIZE

// The thread struct comes from kmalloc, its stack from kernel_stack_alloc; the reaper frees both
#define THREAD_FLAG_OWNED (1u << 0)

/**
 * @brief Thread states for the scheduler.
 */
typedef enum thread_state
{
    THREAD_READY,
    THREAD_RUNNING,
    THREAD_BLOCKED,
    THREAD_TERMINATED
} thread_state_t;

/**
 * @brief Forward declaration of the address space structure.
 */
struct address_space;

#define SYSCALL_NOT_RESTARTABLE (-1)

/**
 * A thread's own signals. Protected by its process's lock; the thread itself may read its
 * own blocked without it (no one else writes it).
 */
typedef struct
{
    sigset_t pending; // sent to this thread alone (thread_kill, a fault, SIGPIPE)
    sigset_t blocked; // its mask: these wait, here or in the process's pending
} thread_signals_t;

/**
 * @brief Thread structure representing a single thread in the system.
 */
typedef struct thread
{
    uint32_t id;
    uint32_t flags;
    void *stack;
    size_t stack_size;
    void *context; // Saved execution context (opaque, arch-defined)
    thread_entry_t entry;
    void *arg; // Argument to pass to the thread entry function
    thread_state_t state;
    uint64_t wake_tick;          // sleeping: the tick to wake at; a timed wait: its deadline
    bool timed_out;              // a timed wait ended by its deadline, not by a wake (scheduler state)
    bool interruptible;          // asleep in a sleep that a signal may end
    long syscall_number;         // the last one, or SYSCALL_NOT_RESTARTABLE. Its result overwrites the saved rax
    struct address_space *space; // The address space this thread belongs to. The thread does not take ownership of it.
    struct process *process;     // The process this thread belongs to. The thread does not take ownership of it.
    fpu_state_t fpu;             // user threads: their vector registers while off the CPU
    uintptr_t thread_pointer;    // user threads: their TLS pointer (x86-64: the FS base), 0 if none
    thread_signals_t signals;    // user threads: the mask and the signals sent to this thread

    list_t run_link;
    list_t timeout_link; // in the timeout queue during a timed wait; else points at itself
    list_t process_link; // user threads: in process->threads until thread_exit
} thread_t;

/**
 * @brief Initialize the threading system, including the thread reaper.
 */
void threads_init(void);

/**
 * @brief Create a new thread with the given entry point and argument.
 *
 * @param entry Entry point function for the thread.
 * @param arg Argument to pass to the thread entry function.
 *
 * @return Pointer to the newly created thread, or NULL on failure.
 */
thread_t *thread_create(thread_entry_t entry, void *arg);

/**
 * @brief Create a thread that starts in user mode.
 *
 * @param process The process the thread belongs to. The thread does not take ownership of the process.
 * @param entry User address where execution starts.
 * @param user_stack Initial user stack pointer.
 *
 * @return The new thread's id, or -ENOMEM. Not the thread itself: it may run, exit and be
 *         freed before the caller looks at it.
 */
long thread_create_user(struct process *process, uintptr_t entry, uintptr_t user_stack);

/**
 * @brief Create the thread of a forked process.
 *
 * @param process The child process. The thread does not take ownership of it.
 * @param parent The calling thread, inside its fork system call.
 *
 * @return The new thread's id, or -ENOMEM.
 */
long thread_create_fork(struct process *process, thread_t *parent);

/**
 * @brief Initialize a thread structure with the given stack, stack size, and entry point.
 *
 * @param thread Pointer to the thread structure to initialize.
 * @param stack Pointer to the stack memory for the thread.
 * @param stack_size Size of the stack memory for the thread.
 * @param entry Entry point function for the thread.
 * @param arg Argument to pass to the thread entry function.
 *
 * @return 0 on success, or a negative error code on failure.
 */
int thread_init(thread_t *thread, void *stack, size_t stack_size, thread_entry_t entry, void *arg);

/**
 * @brief Start the execution of the current thread. This function should never return.
 */
void thread_start(void);

__attribute__((noreturn)) void thread_exit(void);

/**
 * @brief Put the current thread to sleep for the specified number of ticks.
 *
 * @param ticks Number of ticks to sleep.
 */
void thread_sleep(uint64_t ticks);

#endif // _THREAD_H_