#include <stdbool.h>
#include <asm/cpu.h>
#include <arch/context.h>
#include <sched/process.h>
#include <sched/scheduler.h>
#include <sched/thread.h>
#include <sched/signal.h>
#include <mm/kmalloc.h>
#include <mm/address_space.h>
#include <mihos/errno.h>
#include <mihos/signal.h>
#include <mihos/wait.h>
#include <syscall.h>
#include <kprintf.h>

#define WAIT_STATUS_STOPPED 0x7F // POSIX status: the low byte of a child that stopped

static spinlock_t pid_lock = SPINLOCK_INIT;
static uint32_t next_pid = PROCESS_INIT_PID + 1;

// Protects parent, children and sibling of every process. Lock order: this
// first, then a process's lock (never take this while holding p->lock).
static spinlock_t process_tree_lock = SPINLOCK_INIT;

// Every process, for kill to find by pid. Protected by process_tree_lock.
static list_t all_processes = {.next = &all_processes, .prev = &all_processes};

// /sbin/init once process_create_init made it; adopts orphans. Set before init
// can run, never cleared: init exiting panics the kernel (init_start).
static process_t *init_process;

/**
 * @brief Allocates a new process ID in a thread-safe manner.
 *
 * @return The newly allocated process ID.
 */
static uint32_t process_alloc_pid(void)
{
    guard(spinlock, &pid_lock);
    return next_pid++;
}

/**
 * @brief Closes all open file descriptors for the given process.
 *
 * @param p The process whose open file descriptors are to be closed.
 */
static void process_close_files(process_t *p)
{
    if (p == NULL)
        return;

    // Each one taken out under the lock and put after it: the last put of a file may sleep
    for (int fd = 0; fd < PROCESS_MAX_FILES; fd++)
        file_put(process_fd_remove(p, fd));
}

/**
 * @brief Releases the current working directory of the given process.
 *
 * @param p The process whose current working directory is to be released.
 */
static void process_cwd_put(process_t *p)
{
    vfs_node_t *cwd release_with(vfs_node_put_ref) = NULL;
    scoped_guard(spinlock, &p->files.lock)
    {
        cwd = p->files.cwd;
        p->files.cwd = NULL;
    }
}

process_t *process_create(address_space_t *space)
{
    process_t *p = kzalloc(sizeof(process_t));
    if (p == NULL)
        return NULL;

    p->pid = process_alloc_pid();
    p->state = PROCESS_RUNNING;
    p->exit_status = 0;
    p->killed_by = 0;
    p->refs = 1;
    p->space = space;
    p->tree.parent = NULL;
    p->tree.group = p->pid;
    p->tree.session = p->pid;
    list_init(&p->threads);
    list_init(&p->tree.children);
    list_init(&p->tree.sibling);
    wait_queue_init(&p->waiters);
    wait_queue_init(&p->child_exits);
    wait_queue_init(&p->stop.resume_waiters);
    wait_queue_init(&p->ending.alone);
    spinlock_init(&p->lock);
    spinlock_init(&p->files.lock);

    list_init(&p->tree.all_link);
    scoped_guard(spinlock, &process_tree_lock)
    {
        list_insert_before(&all_processes, &p->tree.all_link);
    }

    return p;
}

process_t *process_create_init(address_space_t *space)
{
    process_t *p = process_create(space);
    if (p != NULL)
    {
        p->pid = PROCESS_INIT_PID;
        p->tree.group = PROCESS_INIT_PID;
        p->tree.session = PROCESS_INIT_PID;
        p->files.umask = 022; // as Linux's init: only the owner writes
        init_process = p;
    }

    return p;
}

/**
 * @brief Looks up a process by its PID without taking a reference.
 *
 * @param pid The PID of the process to look up.
 * @return The process with the given PID, or NULL if not found.
 */
static process_t *process_lookup(uint32_t pid)
{
    list_t *pos;
    list_for_each(pos, &all_processes)
    {
        process_t *p = list_container(pos, process_t, tree.all_link);
        if (p->pid == pid)
            return p;
    }

    return NULL;
}

process_t *process_find(uint32_t pid)
{
    scoped_guard(spinlock, &process_tree_lock)
    {
        process_t *p = process_lookup(pid);
        if (p != NULL)
        {
            scoped_guard(spinlock, &p->lock)
            {
                p->refs++;
            }
        }

        return p;
    }

    return NULL;
}

/**
 * @brief Checks if a process group exists within a session.
 *
 * @param group The process group ID to check.
 * @param session The session ID to check within.
 * @return true if the process group exists, false otherwise.
 */
static bool process_group_exists(uint32_t group, uint32_t session)
{
    list_t *pos;
    list_for_each(pos, &all_processes)
    {
        process_t *p = list_container(pos, process_t, tree.all_link);
        if (p->tree.group == group && p->tree.session == session)
            return true;
    }

    return false;
}

void process_group_inherit(process_t *child, process_t *parent)
{
    guard(spinlock, &process_tree_lock);
    child->tree.group = parent->tree.group;
    child->tree.session = parent->tree.session;
}

void process_identity_inherit(process_t *child, process_t *parent)
{
    child->identity = parent->identity;
}

long process_group_set(process_t *caller, uint32_t pid, uint32_t group)
{
    guard(spinlock, &process_tree_lock);

    process_t *target = pid == 0 ? caller : process_lookup(pid);

    // Only yourself or your own child
    if (target == NULL || (target != caller && target->tree.parent != caller))
        return -ESRCH;

    if (target->tree.session != caller->tree.session)
        return -EPERM;

    // A running program cannot have its group changed under it
    if (target != caller && target->tree.exec_done)
        return -EACCES;

    // A leader stays in its own group: the session's name depends on it
    if (target->pid == target->tree.session)
        return -EPERM;

    if (group == 0)
        group = target->pid;

    // Joining needs an existing group of this session; only its own name can be new
    if (group != target->pid && !process_group_exists(group, caller->tree.session))
        return -EPERM;

    target->tree.group = group;
    return 0;
}

long process_group_get(process_t *caller, uint32_t pid)
{
    guard(spinlock, &process_tree_lock);

    process_t *p = pid == 0 ? caller : process_lookup(pid);
    if (p == NULL)
        return -ESRCH;

    return p->tree.group;
}

long process_session_create(process_t *p)
{
    guard(spinlock, &process_tree_lock);

    if (process_group_exists(p->pid, p->tree.session))
        return -EPERM;

    p->tree.session = p->pid;
    p->tree.group = p->pid;
    return p->pid;
}

long process_session_get(process_t *caller, uint32_t pid)
{
    guard(spinlock, &process_tree_lock);

    process_t *p = pid == 0 ? caller : process_lookup(pid);
    if (p == NULL)
        return -ESRCH;

    return p->tree.session;
}

bool process_group_in_session(uint32_t group, uint32_t session)
{
    guard(spinlock, &process_tree_lock);
    return process_group_exists(group, session);
}

bool process_session_leader_alive(uint32_t session)
{
    guard(spinlock, &process_tree_lock);

    process_t *leader = process_lookup(session);
    return leader != NULL && leader->state != PROCESS_EXITED;
}

long process_signal_group(uint32_t group, int signal)
{
    long result = -ESRCH;

    guard(spinlock, &process_tree_lock);

    list_t *pos;
    list_for_each(pos, &all_processes)
    {
        process_t *p = list_container(pos, process_t, tree.all_link);
        if (p->tree.group != group)
            continue;

        result = 0;
        if (signal != 0)
            signal_send(p, signal);
    }

    return result;
}

long process_signal_everyone(process_t *caller, int signal)
{
    long result = -ESRCH;

    guard(spinlock, &process_tree_lock);

    list_t *pos;
    list_for_each(pos, &all_processes)
    {
        process_t *p = list_container(pos, process_t, tree.all_link);
        if (p == caller || p->pid == PROCESS_INIT_PID)
            continue;

        result = 0;
        if (signal != 0)
            signal_send(p, signal);
    }

    return result;
}

int process_fd_install_from(process_t *p, file_t *file, int first, bool close_on_exec)
{
    if (p == NULL || file == NULL)
        return -EMFILE;

    guard(spinlock, &p->files.lock);

    for (int i = first; i < PROCESS_MAX_FILES; i++)
    {
        if (p->files.open[i] == NULL)
        {
            p->files.open[i] = file;
            if (close_on_exec)
                p->files.close_on_exec |= 1u << i;
            else
                p->files.close_on_exec &= ~(1u << i);
            return i;
        }
    }

    return -EMFILE;
}

int process_fd_install(process_t *p, file_t *file)
{
    return process_fd_install_from(p, file, 0, false);
}

file_t *process_fd_get(process_t *p, int fd)
{
    if (fd < 0 || fd >= PROCESS_MAX_FILES)
        return NULL;

    guard(spinlock, &p->files.lock);
    return file_get(p->files.open[fd]);
}

file_t *process_fd_remove(process_t *p, int fd)
{
    if (fd < 0 || fd >= PROCESS_MAX_FILES)
        return NULL;

    guard(spinlock, &p->files.lock);
    file_t *file = p->files.open[fd];
    p->files.open[fd] = NULL;
    return file;
}

file_t *process_fd_replace(process_t *p, int fd, file_t *file)
{
    guard(spinlock, &p->files.lock);
    file_t *old = p->files.open[fd];
    p->files.open[fd] = file;
    p->files.close_on_exec &= ~(1u << fd);
    return old;
}

bool process_fd_close_on_exec(process_t *p, int fd)
{
    guard(spinlock, &p->files.lock);
    return (p->files.close_on_exec & (1u << fd)) != 0;
}

void process_fd_close_on_exec_set(process_t *p, int fd, bool close_on_exec)
{
    guard(spinlock, &p->files.lock);
    if (close_on_exec)
        p->files.close_on_exec |= 1u << fd;
    else
        p->files.close_on_exec &= ~(1u << fd);
}

int process_start(process_t *p, uintptr_t entry, uintptr_t user_stack)
{
    if (p == NULL)
        return -1;

    return thread_create_user(p, entry, user_stack) < 0 ? -1 : 0;
}

int process_start_fork(process_t *p, thread_t *parent)
{
    if (p == NULL)
        return -1;

    return thread_create_fork(p, parent) < 0 ? -1 : 0;
}

void process_files_inherit(process_t *child, process_t *parent)
{
    // The child is not running yet: only the parent's table needs its lock
    guard(spinlock, &parent->files.lock);

    for (int fd = 0; fd < PROCESS_MAX_FILES; fd++)
        if (parent->files.open[fd] != NULL)
            child->files.open[fd] = file_get(parent->files.open[fd]);

    child->files.close_on_exec = parent->files.close_on_exec;
    child->files.umask = parent->files.umask;
}

void process_files_close_on_exec(process_t *p)
{
    for (int fd = 0; fd < PROCESS_MAX_FILES; fd++)
    {
        file_t *file = NULL;
        scoped_guard(spinlock, &p->files.lock)
        {
            if ((p->files.close_on_exec & (1u << fd)) != 0)
            {
                file = p->files.open[fd];
                p->files.open[fd] = NULL;
            }
        }

        // After the lock: the last put of a file may sleep
        file_put(file);
    }

    scoped_guard(spinlock, &p->files.lock)
    {
        p->files.close_on_exec = 0;
    }
}

bool process_thread_must_end(const thread_t *thread)
{
    process_t *p = thread->process;

    // Read without the lock: set once, and checked again at the thread's next return to user
    // space or sleep
    return p != NULL && p->ending.requested && p->ending.keeper != thread;
}

/**
 * Start ending every thread of p but keeper. Those asleep where a signal would wake them
 * (read, wait, futex, nanosleep) wake and end now; a stopped process runs again to end; the
 * others end on their way back to user space (every switch to a thread passes signal_deliver).
 *
 * @param p The process, whose lock the caller holds.
 * @param keeper The thread that stays (exec's caller), or NULL when the whole process ends.
 * @return false if another exit or exec already started it: that one wins, and the caller
 *         must end too.
 */
static bool process_ending_start_locked(process_t *p, thread_t *keeper)
{
    if (p->ending.requested)
        return false;

    p->ending.requested = true;
    p->ending.keeper = keeper;

    p->stop.stopped = false;
    wait_queue_wake_all(&p->stop.resume_waiters);

    list_t *pos;
    list_for_each(pos, &p->threads)
    {
        thread_t *thread = list_container(pos, thread_t, process_link);
        if (thread->interruptible)
            scheduler_wake(thread);
    }

    return true;
}

void process_exec(address_space_t *space, uintptr_t entry, uintptr_t user_stack)
{
    thread_t *thread = scheduler_current();
    process_t *p = thread->process;

    // The other threads end first: they run the old program, whose memory goes below
    bool stays;
    scoped_guard(spinlock, &p->lock)
    {
        stays = process_ending_start_locked(p, thread);
        if (stays)
        {
            // Each thread that ends wakes us once only one is left
            while (p->thread_count > 1)
                wait_queue_sleep_locked(&p->ending.alone, &p->lock);

            p->ending.requested = false;
            p->ending.keeper = NULL;
        }
    }

    // Another exit or exec came first: this thread ends with the rest, its program unused
    if (!stays)
    {
        address_space_destroy(space);
        process_thread_exit(0);
    }

    address_space_t *old = p->space;
    p->space = space;
    thread->space = space;

    // The new program starts clean, not with the old one's registers
    fpu_init(&thread->fpu);
    fpu_restore(&thread->fpu);

    // The old program's TLS block is gone with its memory
    thread->thread_pointer = 0;
    cpu_thread_pointer_load(0);

    // The old space must not be active when it is destroyed
    address_space_activate(space);
    address_space_destroy(old);

    p->tree.exec_done = true;
    process_files_close_on_exec(p);
    signal_exec_reset(p);

    // A trap from ring 3 starts at the top of the kernel stack, so this
    // overwrites the frame of the running system call: its iretq enters the program
    arch_user_context_init(thread->stack, thread->stack_size, entry, user_stack);
}

void process_cwd_inherit(process_t *child, process_t *parent)
{
    child->files.cwd = process_cwd_get(parent);
}

void process_cwd_set(process_t *p, vfs_node_t *dir)
{
    vfs_node_t *old release_with(vfs_node_put_ref) = NULL;
    scoped_guard(spinlock, &p->files.lock)
    {
        old = p->files.cwd;
        p->files.cwd = dir;
    }
}

vfs_node_t *process_cwd_get(process_t *p)
{
    guard(spinlock, &p->files.lock);
    if (p->files.cwd != NULL)
        vfs_node_get(p->files.cwd);
    return p->files.cwd;
}

void process_child_add(process_t *parent, process_t *child)
{
    scoped_guard(spinlock, &process_tree_lock)
    {
        list_insert_before(&parent->tree.children, &child->tree.sibling);
        child->tree.parent = parent;
    }
}

void process_child_remove(process_t *child)
{
    scoped_guard(spinlock, &process_tree_lock)
    {
        list_remove(&child->tree.sibling);
        child->tree.parent = NULL;
    }
}

/**
 * Checks if a child process matches the given wait criteria.
 *
 * @param parent The parent process.
 * @param child The child process to check.
 * @param pid The PID or process group to match against.
 * @return true if the child matches the criteria, false otherwise.
 */
static bool process_wait_matches(process_t *parent, process_t *child, long pid)
{
    if (pid == -1)
        return true;
    if (pid > 0)
        return (long)child->pid == pid;

    uint32_t group = pid == 0 ? parent->tree.group : (uint32_t)-pid;
    return child->tree.group == group;
}

long process_wait_child(process_t *parent, long pid, int options, process_t **out, int *stop_status)
{
    scoped_guard(spinlock, &process_tree_lock)
    {
        int interrupted = 0;
        for (;;)
        {
            bool found = false;

            list_t *pos;
            list_for_each(pos, &parent->tree.children)
            {
                process_t *p = list_container(pos, process_t, tree.sibling);
                if (!process_wait_matches(parent, p, pid))
                    continue;

                found = true;

                if (p->state == PROCESS_EXITED)
                {
                    list_remove(&p->tree.sibling);
                    list_remove(&p->tree.all_link);
                    p->tree.parent = NULL;
                    *out = p;
                    return p->pid;
                }

                if ((options & WUNTRACED) != 0 && p->stop.stopped && !p->stop.reported)
                {
                    p->stop.reported = true;
                    *stop_status = (p->stop.signal << 8) | WAIT_STATUS_STOPPED;
                    return p->pid;
                }
            }

            if (!found)
                return -ECHILD;

            if ((options & WNOHANG) != 0)
                return 0;

            // A second pass, after the scan: the child that woke us beats the signal that came with it
            if (interrupted < 0)
                return interrupted;

            // Releases the lock while asleep, retakes it before returning; then scan again
            interrupted = wait_queue_sleep_interruptible(&parent->child_exits, &process_tree_lock);
        }
    }

    return -ECHILD;
}

uint32_t process_parent_pid(process_t *p)
{
    scoped_guard(spinlock, &process_tree_lock)
    {
        return p->tree.parent ? p->tree.parent->pid : 0;
    }

    return 0; // Unreachable, but required to satisfy the compiler
}

/**
 * End the calling process: start ending its other threads, then end this one. The process
 * itself ends with whichever thread is last.
 *
 * @param status The exit status.
 * @param signal The signal that killed it, or 0 for an exit.
 */
static __attribute__((noreturn)) void process_end(int status, int signal)
{
    process_t *p = scheduler_current()->process;

    scoped_guard(spinlock, &p->lock)
    {
        // The first to end the process sets how it ended
        if (process_ending_start_locked(p, NULL))
        {
            p->exit_status = status;
            p->killed_by = signal;
        }
    }

    process_thread_exit(status);
}

__attribute__((noreturn)) void process_exit(int status)
{
    process_end(status, 0);
}

__attribute__((noreturn)) void process_thread_exit(int status)
{
    thread_t *thread = scheduler_current();
    process_t *current = thread->process;

    // Off the list first, under the lock that counts: of two threads leaving at once, exactly
    // one sees the count reach 0. A signal must not wake a thread that is gone
    bool last;
    scoped_guard(spinlock, &current->lock)
    {
        list_remove(&thread->process_link);
        last = --current->thread_count == 0;

        // exec's caller waits to be the only thread left
        if (current->thread_count == 1)
            wait_queue_wake_all(&current->ending.alone);
    }

    // The others keep the process: only this thread ends
    if (!last)
        thread_exit();

    // The memory goes now, on this process's own CPU time and before its parent can see it
    // exited (Linux's exit_mm). Left for the last process_release, it ran on the reaper:
    // after a fork of a big heap, seconds later and charged to whatever ran next.
    // The kernel root first: the active page tables must not be destroyed.
    address_space_t *space = current->space;
    thread->space = NULL;
    current->space = NULL;
    address_space_activate(NULL);
    address_space_destroy(space);

    scoped_guard(spinlock, &current->lock)
    {
        // An exit or a fatal signal already set it, for whichever thread ends last
        if (!current->ending.requested)
            current->exit_status = status;
        current->state = PROCESS_EXITED;
        wait_queue_wake_all(&current->waiters);
    }

    list_t *pos, *next, orphans;
    list_init(&orphans);
    scoped_guard(spinlock, &process_tree_lock)
    {
        // The parent may be asleep in wait for this child (or any child)
        if (current->tree.parent != NULL)
        {
            wait_queue_wake_all(&current->tree.parent->child_exits);
            signal_send(current->tree.parent, SIGCHLD);
        }

        // Remaining children go to init with their reference; init reaps them with wait(-1).
        // No adopter before init exists (kernel self-tests) or when init itself exits (the
        // kernel panics next): those children are dropped instead.
        process_t *adopter = (init_process != NULL && current != init_process) ? init_process : NULL;
        bool wake_adopter = false;

        list_for_each_safe(pos, next, &current->tree.children)
        {
            process_t *child = list_container(pos, process_t, tree.sibling);
            list_remove(&child->tree.sibling);
            if (adopter != NULL)
            {
                child->tree.parent = adopter;
                list_insert_before(&adopter->tree.children, &child->tree.sibling);
                // A zombie already exited: no later exit will wake init for it
                if (child->state == PROCESS_EXITED)
                    wake_adopter = true;
            }
            else
            {
                child->tree.parent = NULL;
                list_insert_before(&orphans, &child->tree.sibling);
            }
        }

        if (wake_adopter)
            wait_queue_wake_all(&adopter->child_exits);
    }

    // One thread per process: only this thread touches the table now (needs a lock with threads)
    process_close_files(current);

    // Release the current working directory of the process
    process_cwd_put(current);

    // Dropped children: release our reference after the lock; each is freed once it exits too
    list_for_each_safe(pos, next, &orphans)
    {
        process_t *child = list_container(pos, process_t, tree.sibling);
        process_release(child);
    }

    thread_exit();
}

__attribute__((noreturn)) void process_exit_signal(int signal)
{
    process_end(SIGNAL_EXIT_STATUS(signal), signal);
}

void process_stop(int signal)
{
    process_t *current = scheduler_current()->process;

    scoped_guard(spinlock, &process_tree_lock)
    {
        scoped_guard(spinlock, &current->lock)
        {
            current->stop.stopped = true;
            current->stop.reported = false;
            current->stop.signal = signal;
        }

        if (current->tree.parent != NULL)
        {
            wait_queue_wake_all(&current->tree.parent->child_exits);
            signal_send(current->tree.parent, SIGCHLD);
        }
    }

    process_stop_wait();
}

void process_stop_wait(void)
{
    process_t *current = scheduler_current()->process;

    guard(spinlock, &current->lock);
    while (current->stop.stopped)
        wait_queue_sleep_locked(&current->stop.resume_waiters, &current->lock);
}

int process_wait(process_t *p)
{
    if (p == NULL)
        return -1;

    scoped_guard(spinlock, &p->lock)
    {
        while (p->state != PROCESS_EXITED)
            wait_queue_sleep_locked(&p->waiters, &p->lock);
    }

    return p->exit_status;
}

void process_release(process_t *p)
{
    if (p == NULL)
        return;

    bool last = false;

    // Tree lock first: kill must never find a process that is being freed
    scoped_guard(spinlock, &process_tree_lock)
    {
        scoped_guard(spinlock, &p->lock)
        {
            last = (--p->refs == 0);
        }
        if (last)
            list_remove(&p->tree.all_link);
    }

    if (last)
    {
        process_cwd_put(p);
        process_close_files(p);
        address_space_destroy(p->space);
        kfree(p);
    }
}