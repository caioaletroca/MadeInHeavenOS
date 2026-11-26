#include <sys/wait.h>
#include <mihos/syscall.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <test.h>

/*
 * Threads: several lines of execution inside one process, sharing its memory,
 * files and signal handlers. Grows with each step of the threads work.
 *
 * gettid is the calling thread's id: never 0, the same for the whole life of
 * the thread, and unique among every thread alive, so a fork child (a new
 * thread in a new process) gets its own. mlibc's mutexes keep the owner's tid
 * in the lock word, which is why it has to be unique and nonzero.
 *
 * thread_create starts a thread at an entry with a stack the program gives it.
 * Its thread pointer (TLS) is 0, and the libc keeps its block there (errno,
 * among others), so until mlibc's pthreads set one up the threads made here
 * run only raw system calls, on globals, and end with thread_exit. The last
 * thread of a process to end ends the process: with thread_exit, status 0;
 * with exit, its status.
 *
 * exit, a fatal signal and exec end every other thread: one spinning in user
 * space, one asleep in the kernel. exit's status, or the signal, is the
 * process's. exec waits until the others are gone: a thread left behind would
 * run on in the new program (the same binary here, at the same addresses). The
 * worker waits in the kernel for a byte only the new image sends; the new image
 * sends it and checks that nothing answers.
 */

#define WORKER_STACK_SIZE 16384
#define WORKER_SLEEP_MS 100
#define ANSWER_WAIT_MS 100 // how long the new image gives a thread left behind to answer
#define EXEC_FAILED 99     // a child's status if its exec came back
#define SETUP_FAILED 100   // a child's status if it could not set up its pipes or threads

static char *self;

// A system call with no libc around it: the kernel's result as it is (-errno on error)
static long raw_call(long number, long first, long second, long third)
{
    long result;
    __asm__ __volatile__("int $0x80"
                         : "=a"(result)
                         : "a"(number), "D"(first), "S"(second), "d"(third)
                         : "rcx", "r11", "memory");
    return result;
}

static __attribute__((noreturn)) void raw_thread_exit(void)
{
    raw_call(SYS_THREAD_EXIT, 0, 0, 0);
    __builtin_unreachable();
}

/*
 * The stack pointer a thread starts with: the top of its stack, 16-byte aligned, minus 8.
 * The entry is entered as if called, and a call leaves the stack 8 bytes off 16 (the return
 * address), which the compiler counts on for its aligned stores.
 */
static long stack_top(uint8_t *stack, size_t size)
{
    return (long)((((uintptr_t)stack + size) & ~(uintptr_t)15) - 8);
}

// ---- A thread shares the memory: what it writes, main reads ----

static uint8_t shared_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static volatile int shared_done; // a futex word: 1 once the worker has written everything
static volatile long shared_tid;
static volatile long shared_pid;
static volatile long shared_counter;

static __attribute__((noreturn)) void shared_worker(void)
{
    shared_tid = raw_call(SYS_GETTID, 0, 0, 0);
    shared_pid = raw_call(SYS_GETPID, 0, 0, 0);
    shared_counter++;

    shared_done = 1;
    raw_call(SYS_FUTEX_WAKE, (long)&shared_done, 1, 0);
    raw_thread_exit();
}

static void shares_memory(void)
{
    shared_counter = 41;

    long tid = test_syscall(SYS_THREAD_CREATE, (long)shared_worker, stack_top(shared_stack, sizeof(shared_stack)), 0);
    CHECK(tid > 0);
    if (tid <= 0)
        return;

    // Sleeps while the word is still 0; a wake, or the word already 1, ends the wait
    while (shared_done == 0)
        test_syscall(SYS_FUTEX_WAIT, (long)&shared_done, 0, 0);

    CHECK(shared_tid == tid);                          // its own id, the one create returned
    CHECK(shared_tid != test_syscall(SYS_GETTID, 0, 0, 0)); // not main's
    CHECK(shared_pid == getpid());                     // the same process
    CHECK(shared_counter == 42);                       // the same memory
}

// ---- Arguments the kernel refuses ----

static void refuses_bad_addresses(void)
{
    long stack = stack_top(shared_stack, sizeof(shared_stack));

    // The kernel's half, and an address that is not canonical: iretq would fault in the kernel
    CHECK(test_syscall(SYS_THREAD_CREATE, (long)0xFFFFFFFF80000000UL, stack, 0) == -1 && errno == EINVAL);
    CHECK(test_syscall(SYS_THREAD_CREATE, (long)0x8000000000000000UL, stack, 0) == -1 && errno == EINVAL);
    CHECK(test_syscall(SYS_THREAD_CREATE, (long)shared_worker, (long)0x8000000000000000UL, 0) == -1 && errno == EINVAL);
}

// ---- The last thread out ends the process ----

static uint8_t last_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static volatile long last_how; // in the child: how the worker ends

#define LAST_STATUS 7

// Outlives the thread that made it, then ends the process: main is gone by then
static __attribute__((noreturn)) void last_worker(void)
{
    struct timespec pause = {0, WORKER_SLEEP_MS * 1000000L};
    raw_call(SYS_NANOSLEEP, (long)&pause, 0, 0);

    if (last_how == SYS_EXIT)
        raw_call(SYS_EXIT, LAST_STATUS, 0, 0);
    raw_thread_exit();
}

/*
 * A child whose first thread starts a worker and ends at once with thread_exit: the process
 * must live on in the worker, and end with it. Returns the child's wait status, or -1.
 */
static int last_thread_status(long how)
{
    pid_t pid = fork();
    if (pid == 0)
    {
        last_how = how;
        if (raw_call(SYS_THREAD_CREATE, (long)last_worker, stack_top(last_stack, sizeof(last_stack)), 0) <= 0)
            _exit(SETUP_FAILED);
        raw_thread_exit();
    }

    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) != pid)
        return -1;
    return status;
}

static void last_thread_ends_process(void)
{
    int status = last_thread_status(SYS_EXIT);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == LAST_STATUS); // exit's status, from the worker

    status = last_thread_status(SYS_THREAD_EXIT);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0); // thread_exit's: 0
}

// ---- exit, a fatal signal and exec end the other threads ----

static uint8_t spinning_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t sleeping_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t faulting_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t left_behind_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static volatile int never;   // a futex word nobody sets: who waits on it sleeps until ended
static volatile long spins;

#define EXIT_STATUS 5
#define ANSWER_READ_FD 10 // a thread left behind by exec answers into this pipe
#define ANSWER_WRITE_FD 11
#define WAKE_READ_FD 12   // the new image wakes it through this one (fds stop at 15)
#define WAKE_WRITE_FD 13

// Runs in user space until it is ended
static __attribute__((noreturn)) void spinning_worker(void)
{
    for (;;)
        spins++;
}

// Asleep in the kernel until it is ended
static __attribute__((noreturn)) void sleeping_worker(void)
{
    for (;;)
        raw_call(SYS_FUTEX_WAIT, (long)&never, 0, 0);
}

// Writes to a null pointer: SIGSEGV, which kills the process
static __attribute__((noreturn)) void faulting_worker(void)
{
    struct timespec pause = {0, WORKER_SLEEP_MS * 1000000L};
    raw_call(SYS_NANOSLEEP, (long)&pause, 0, 0);

    *(volatile int *)0 = 1;
    raw_thread_exit();
}

/*
 * Waits in the kernel for a byte that only the new image sends. Not a timer: the exec
 * (reading this whole binary, sharing the CPU with the spinner) may take longer than any
 * sleep, and the worker must not answer before it. Left running by exec, it wakes in the
 * new program and answers.
 */
static __attribute__((noreturn)) void left_behind_worker(void)
{
    char byte;
    raw_call(SYS_READ, WAKE_READ_FD, (long)&byte, 1);

    raw_call(SYS_WRITE, ANSWER_WRITE_FD, (long)"x", 1);
    raw_thread_exit();
}

static bool start(void (*entry)(void), uint8_t *stack)
{
    return raw_call(SYS_THREAD_CREATE, (long)entry, stack_top(stack, WORKER_STACK_SIZE), 0) > 0;
}

// Waits for pid; returns its wait status, or -1
static int status_of(pid_t pid)
{
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) != pid)
        return -1;
    return status;
}

static void exit_ends_every_thread(void)
{
    pid_t pid = fork();
    if (pid == 0)
    {
        if (!start(spinning_worker, spinning_stack) || !start(sleeping_worker, sleeping_stack))
            _exit(SETUP_FAILED);
        raw_call(SYS_EXIT, EXIT_STATUS, 0, 0);
    }

    int status = status_of(pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_STATUS); // exit's status, nothing left
}

static void fatal_signal_ends_every_thread(void)
{
    // A fault in a worker, main asleep
    pid_t pid = fork();
    if (pid == 0)
    {
        if (!start(spinning_worker, spinning_stack) || !start(faulting_worker, faulting_stack))
            _exit(SETUP_FAILED);
        for (;;)
            raw_call(SYS_FUTEX_WAIT, (long)&never, 0, 0);
    }

    int status = status_of(pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);

    // SIGKILL from outside, every thread asleep or spinning
    int ready[2];
    CHECK(pipe(ready) == 0);
    pid = fork();
    if (pid == 0)
    {
        close(ready[0]);
        if (!start(spinning_worker, spinning_stack) || !start(sleeping_worker, sleeping_stack))
            _exit(SETUP_FAILED);
        raw_call(SYS_WRITE, ready[1], (long)"r", 1);
        for (;;)
            raw_call(SYS_FUTEX_WAIT, (long)&never, 0, 0);
    }

    close(ready[1]);
    char byte;
    CHECK(read(ready[0], &byte, 1) == 1);
    close(ready[0]);
    CHECK(kill(pid, SIGKILL) == 0);

    status = status_of(pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
}

// The new image: wakes anything exec left behind; 0 if nothing answers
static int after_exec(void)
{
    if (write(WAKE_WRITE_FD, "w", 1) != 1)
        return 2;

    struct timespec pause = {0, ANSWER_WAIT_MS * 1000000L};
    nanosleep(&pause, NULL);

    // Our end gone, a read sees the end of the pipe unless something answered first
    close(ANSWER_WRITE_FD);
    char byte;
    return read(ANSWER_READ_FD, &byte, 1) == 0 ? 0 : 1;
}

// Gives a new pipe's ends the fds read_fd and write_fd
static bool pipe_at(int read_fd, int write_fd)
{
    int ends[2];
    if (pipe(ends) != 0 || dup2(ends[0], read_fd) < 0 || dup2(ends[1], write_fd) < 0)
        return false;
    close(ends[0]);
    close(ends[1]);
    return true;
}

static void exec_ends_other_threads(void)
{
    pid_t pid = fork();
    if (pid == 0)
    {
        if (!pipe_at(ANSWER_READ_FD, ANSWER_WRITE_FD) || !pipe_at(WAKE_READ_FD, WAKE_WRITE_FD))
            _exit(SETUP_FAILED);

        if (!start(spinning_worker, spinning_stack) || !start(left_behind_worker, left_behind_stack))
            _exit(SETUP_FAILED);

        char *argv[] = {self, "after-exec", NULL};
        execve(self, argv, NULL);
        _exit(EXEC_FAILED);
    }

    int status = status_of(pid);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) != SETUP_FAILED); // the pipes and the threads were there
    CHECK(WEXITSTATUS(status) != EXEC_FAILED);  // the exec happened
    CHECK(WEXITSTATUS(status) != 1);            // nothing left behind answered
    CHECK(WEXITSTATUS(status) == 0);            // the new program ran alone
}

// ---- gettid ----

static long thread_id(void)
{
    return test_syscall(SYS_GETTID, 0, 0, 0);
}

// The child's tid comes back through a pipe: its exit status holds only 8 bits
static long child_thread_id(void)
{
    int ends[2];
    if (pipe(ends) != 0)
        return -1;

    pid_t pid = fork();
    if (pid == 0)
    {
        close(ends[0]);
        long tid = thread_id();
        int stable = thread_id() == tid;
        write(ends[1], &tid, sizeof(tid));
        _exit(stable ? 0 : 1);
    }

    close(ends[1]);
    long tid = -1;
    if (pid < 0 || read(ends[0], &tid, sizeof(tid)) != (ssize_t)sizeof(tid))
        tid = -1;
    close(ends[0]);

    int status = 0;
    if (pid > 0 && (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0))
        tid = -1;
    return tid;
}

static void thread_ids(void)
{
    long tid = thread_id();
    CHECK(tid > 0);
    CHECK(thread_id() == tid); // the same thread, the same id

    long first = child_thread_id();
    long second = child_thread_id();
    CHECK(first > 0);
    CHECK(second > 0);
    CHECK(first != tid);    // the child is another thread
    CHECK(second != first); // and each child its own

    CHECK(thread_id() == tid); // unchanged by the forks
}

int main(int argc, char **argv)
{
    self = argv[0];
    if (argc > 1 && strcmp(argv[1], "after-exec") == 0)
        return after_exec();

    thread_ids();
    shares_memory();
    refuses_bad_addresses();
    last_thread_ends_process();
    exit_ends_every_thread();
    fatal_signal_ends_every_thread();
    exec_ends_other_threads();

    return test_status();
}
