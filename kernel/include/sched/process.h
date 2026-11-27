#ifndef _SCHED_PROCESS_H
#define _SCHED_PROCESS_H

#include <stdint.h>
#include <stdbool.h>
#include <sched/wait.h>
#include <sched/spinlock.h>
#include <mihos/signal.h>
#include <fs/file.h>
#include <fs/vfs.h>
#include <sys/list.h>

#define PROCESS_MAX_FILES 16

#define PROCESS_INIT_PID 1 // reserved for /sbin/init (Unix programs assume it)

typedef enum
{
    PROCESS_RUNNING,
    PROCESS_EXITED
} process_state_t;

/**
 * Where a process sits among the others: its family, group and session.
 * Protected by process_tree_lock, except exec_done.
 */
typedef struct
{
    struct process *parent; // NULL for processes the kernel started; init for orphans
    list_t children;        // spawned or adopted, not yet waited for; one reference each
    list_t sibling;         // link in parent->tree.children
    list_t all_link;        // link in the list of all processes
    uint32_t group;         // process group: the pid of its first member
    uint32_t session;       // session: the pid of its leader
    bool exec_done;         // ran exec: its parent may no longer move it to another group
} process_tree_t;

/**
 * Who a process runs as (Linux's struct cred, its first four fields): the
 * real ids say who started it, the effective ones are what permission checks
 * use. Inherited at fork and spawn, kept across exec. 0 is root, which every
 * process is until there are users.
 */
typedef struct process_identity
{
    uint32_t uid;  // real user
    uint32_t euid; // effective user
    uint32_t gid;  // real group
    uint32_t egid; // effective group
} process_identity_t;

/**
 * A process stopped by SIGSTOP, SIGTSTP, SIGTTIN or SIGTTOU.
 */
typedef struct
{
    bool stopped;                // asleep on resume_waiters until SIGCONT or SIGKILL. Protected by lock.
    bool reported;               // wait already told the parent about this stop
    int signal;                  // the signal that stopped it
    wait_queue_t resume_waiters; // a stopped process sleeps here
} process_stop_t;

/**
 * Ending every thread of a process but one: for exit and a fatal signal (none stays), and for
 * exec (its caller stays). Linux's group exit and de_thread. Protected by lock.
 */
typedef struct
{
    bool requested;        // the other threads end: now if asleep, else on their way to user space
    struct thread *keeper; // the thread that stays: exec's caller; NULL when the process ends
    wait_queue_t alone;    // exec's caller sleeps here until it is the only thread left
} process_ending_t;

/**
 * Signals sent to the process and what it does with each. Each thread has its own mask
 * (thread_t.signals). Protected by lock.
 */
typedef struct
{
    sigset_t pending;               // sent to the process: whichever thread does not block it takes it
    struct sigaction actions[NSIG]; // shared by every thread; zeroed: every signal starts as SIG_DFL
} process_signals_t;

/**
 * The process's open files and current directory.
 */
typedef struct
{
    struct file *open[PROCESS_MAX_FILES]; // indexed by fd
    spinlock_t lock;                      // protects open, close_on_exec and cwd: a process's threads share them
    uint32_t close_on_exec;               // bit n: close fd n at exec. Only meaningful for an open fd
    struct vfs_node *cwd;                 // where relative paths start (one reference); NULL: the root
    uint32_t umask;                       // permissions new files don't get (0777); exec keeps it
} process_files_t;

/**
 * Represents a process in the system.
 */
typedef struct process
{
    uint32_t pid;
    unsigned int refs;
    spinlock_t lock;
    struct address_space *space;
    list_t threads;            // thread_t.process_link: every thread still running. Protected by lock.
    unsigned int thread_count; // length of threads. Protected by lock.

    process_state_t state;
    int exit_status;
    int killed_by;            // the signal that killed it, 0 if it exited (set before EXITED)
    wait_queue_t waiters;     // process_wait sleeps here until it exits
    wait_queue_t child_exits; // the parent sleeps here in wait; every child's exit or stop wakes it
    uint64_t cpu_ticks;       // timer ticks that found this process running (written only by the tick)

    process_tree_t tree;
    process_stop_t stop;
    process_ending_t ending;
    process_signals_t signals;
    process_files_t files;
    process_identity_t identity;
} process_t;

/**
 * Create a new process.
 *
 * @param space The address space for the new process.
 * @return A pointer to the newly created process, or NULL on failure.
 */
process_t *process_create(struct address_space *space);

/**
 * Create the initial process, typically used for /sbin/init.
 *
 * @param space The address space for the new process.
 * @return A pointer to the newly created initial process, or NULL on failure.
 */
process_t *process_create_init(struct address_space *space);

/**
 * Install a file at the lowest free file descriptor from first up (fcntl's
 * F_DUPFD); process_fd_install is this from 0.
 *
 * @param p The process to install the file descriptor for.
 * @param file The file to associate with the process.
 * @param first The lowest descriptor it may use (0 to PROCESS_MAX_FILES - 1).
 * @param close_on_exec Whether the new descriptor is closed on exec
 * @return The file descriptor on success, or -EMFILE when none is free from first up.
 */
int process_fd_install_from(process_t *p, file_t *file, int first, bool close_on_exec);

/**
 * Install a file descriptor for the specified process.
 *
 * @param p The process to install the file descriptor for.
 * @param file The file to associate with the process.
 * @return The file descriptor index on success, or a negative error code on failure.
 */
int process_fd_install(process_t *p, struct file *file);

/**
 * The file open at a descriptor, with a reference of the caller's own: another thread may
 * close the descriptor meanwhile, and the file must outlive this call's use of it.
 *
 * @param p The process.
 * @param fd The descriptor (0 to PROCESS_MAX_FILES - 1).
 * @return The file (put it when done), or NULL when fd is not open.
 */
struct file *process_fd_get(process_t *p, int fd);

/**
 * Take the file out of a descriptor, which becomes free (close).
 *
 * @param p The process.
 * @param fd The descriptor (0 to PROCESS_MAX_FILES - 1).
 * @return The file, whose reference moves to the caller (put it), or NULL when fd is not open.
 */
struct file *process_fd_remove(process_t *p, int fd);

/**
 * Put a file at a descriptor, open or not, in one step (dup2). The new descriptor is not
 * closed on exec.
 *
 * @param p The process.
 * @param fd The descriptor (0 to PROCESS_MAX_FILES - 1).
 * @param file The file; the caller's reference moves into the table.
 * @return The file that was there (put it), or NULL.
 */
struct file *process_fd_replace(process_t *p, int fd, struct file *file);

/**
 * Whether a descriptor is closed on exec (fcntl F_GETFD).
 */
bool process_fd_close_on_exec(process_t *p, int fd);

/**
 * Set or clear a descriptor's close-on-exec flag (fcntl F_SETFD).
 */
void process_fd_close_on_exec_set(process_t *p, int fd, bool close_on_exec);

/**
 * Start the specified process by setting its entry point and user stack.
 *
 * @param p The process to start.
 * @param entry The entry point of the process.
 * @param user_stack The user stack pointer for the process.
 * @return 0 on success, or a negative error code on failure.
 */
int process_start(process_t *p, uintptr_t entry, uintptr_t user_stack);

/**
 * Start a forked process: its thread resumes where parent's system call returns.
 *
 * @param p The child process.
 * @param parent The calling thread, inside its fork system call.
 * @return 0 on success, or a negative error code on failure.
 */
int process_start_fork(process_t *p, struct thread *parent);

/**
 * Inherit open file descriptors from the parent process to the child process.
 *
 * @param child The child process.
 * @param parent The parent process.
 */
void process_files_inherit(process_t *child, process_t *parent);

/**
 * Give the child the parent's current directory (a reference of its own), as spawn does.
 *
 * @param child The child process.
 * @param parent The parent process.
 */
void process_cwd_inherit(process_t *child, process_t *parent);

/**
 * Make dir the process's current directory. Takes over the caller's reference
 * to dir and drops the one to the old directory.
 *
 * @param p The process.
 * @param dir A directory, with one reference for the process.
 */
void process_cwd_set(process_t *p, struct vfs_node *dir);

/**
 * The current directory, with a reference of the caller's own: another thread's chdir may
 * replace it meanwhile.
 *
 * @param p The process.
 * @return The directory (put it when done), or NULL for the root.
 */
struct vfs_node *process_cwd_get(process_t *p);

/**
 * Close every fd marked close-on-exec.
 *
 * @param p The process.
 */
void process_files_close_on_exec(process_t *p);

/**
 * Turn the calling process into a new program, which cannot fail: its address
 * space is replaced and its saved user registers rewritten, so the current
 * system call returns into the new program.
 *
 * @param space The new address space, taken over by the process.
 * @param entry User address where execution starts.
 * @param user_stack Initial user stack pointer.
 */
void process_exec(struct address_space *space, uintptr_t entry, uintptr_t user_stack);

/**
 * Add a child process to its parent's list of children.
 *
 * @param parent The parent process.
 * @param child The child process to add.
 */
void process_child_add(process_t *parent, process_t *child);

/**
 * Remove a child process from its parent's list of children.
 *
 * @param child The child process to remove.
 */
void process_child_remove(process_t *child);

/**
 * Wait for a child of parent to exit or, with WUNTRACED, to stop.
 *
 * @param parent The waiting process (the caller).
 * @param pid The child's pid, -1 for any child, 0 for a child in the caller's group, < -1 for a child in group -pid.
 * @param options WNOHANG, WUNTRACED, or 0.
 * @param out Set to an exited child, taken off the children list: the caller now owns its
 *            reference and releases it. Left alone otherwise.
 * @param stop_status Set to the POSIX status of a child that stopped.
 * @return The child's pid, 0 with WNOHANG if no child changed, or -ECHILD if no child matches.
 */
long process_wait_child(process_t *parent, long pid, int options, process_t **out, int *stop_status);

/**
 * Get the parent process ID of the specified process.
 *
 * @param p The process whose parent PID is to be retrieved.
 * @return The parent process ID, or 0 if the process has no parent.
 */
uint32_t process_parent_pid(process_t *p);

/**
 * End the calling thread. The last thread of its process to end ends the process too, with
 * status: its memory and files go, and its parent is told.
 *
 * @param status The process's exit status, if this is its last thread.
 */
__attribute__((noreturn)) void process_thread_exit(int status);

/**
 * End the calling process with the given status: every one of its threads ends. The first
 * exit (or fatal signal) sets how the process ended; one that comes while another exit or an
 * exec is ending the threads ends only the calling thread.
 *
 * @param status The exit status of the process.
 */
__attribute__((noreturn)) void process_exit(int status);

/**
 * End the calling process because of a signal, as process_exit does: every one of its threads
 * ends, and its parent's wait sees the signal.
 *
 * @param signal The signal causing the process to exit.
 */
__attribute__((noreturn)) void process_exit_signal(int signal);

/**
 * Whether a thread must end because another thread of its process called exit or exec, or
 * took a fatal signal. Checked on every return to user space and by every interruptible
 * sleep.
 *
 * @param thread The thread.
 * @return true if it must end now.
 */
bool process_thread_must_end(const struct thread *thread);

/**
 * Wait for the specified process to exit and return its exit status.
 *
 * @param p The process to wait for.
 * @return The exit status of the process, or -1 if the process is NULL.
 */
int process_wait(process_t *p);

/**
 * Release a reference to the specified process.
 *
 * @param p The process to release.
 */
void process_release(process_t *p);

/**
 * @brief Finds a process by pid, with a reference: process_release when done.
 *
 * @return The process, or NULL if no such process exists.
 */
process_t *process_find(uint32_t pid);

/**
 * Give the child the parent's group and session, as fork and spawn do.
 *
 * @param child The child process.
 * @param parent The parent process.
 */
void process_group_inherit(process_t *child, process_t *parent);

/**
 * Give the child the parent's user and group ids, as fork and spawn do.
 *
 * @param child The child process.
 * @param parent The parent process.
 */
void process_identity_inherit(process_t *child, process_t *parent);

/**
 * setpgid: move a process to a group.
 *
 * @param caller The calling process.
 * @param pid The process to move, 0 for the caller.
 * @param group The group to join, 0 for the one named after the process.
 * @return 0 on success, or a negative error code on failure.
 */
long process_group_set(process_t *caller, uint32_t pid, uint32_t group);

/**
 * @param caller The calling process.
 * @param pid The process, 0 for the caller.
 * @return Its group, or -ESRCH.
 */
long process_group_get(process_t *caller, uint32_t pid);

/**
 * setsid: make p the leader of a new session and of a new group inside it.
 *
 * @param p The calling process.
 * @return The new session, or -EPERM if a group already carries p's pid.
 */
long process_session_create(process_t *p);

/**
 * @param caller The calling process.
 * @param pid The process, 0 for the caller.
 * @return Its session, or -ESRCH.
 */
long process_session_get(process_t *caller, uint32_t pid);

/**
 * Send a signal to every member of a group.
 *
 * @param group The group.
 * @param signal The signal, 0 only checks that the group exists.
 * @return 0 on success, or -ESRCH if the group has no members.
 */
long process_signal_group(uint32_t group, int signal);

/**
 * Send a signal to every process except init and the caller.
 *
 * @param caller The calling process.
 * @param signal The signal, 0 only checks that someone exists.
 * @return 0 on success, or -ESRCH if nobody was found.
 */
long process_signal_everyone(process_t *caller, int signal);

/**
 * @param group The group.
 * @param session The session.
 * @return true if the group has a member in the session.
 */
bool process_group_in_session(uint32_t group, uint32_t session);

/**
 * @param session The session.
 * @return true if its leader has not exited.
 */
bool process_session_leader_alive(uint32_t session);

/**
 * Stop the current process: tell its parent, then sleep until SIGCONT or SIGKILL. Its other
 * threads stop on their way back to user space (process_stop_wait).
 *
 * @param signal The signal that stopped it.
 */
void process_stop(int signal);

/**
 * Sleep while the current process is stopped: how its other threads stop once one of them
 * took a stop signal.
 */
void process_stop_wait(void);

#endif // _SCHED_PROCESS_H