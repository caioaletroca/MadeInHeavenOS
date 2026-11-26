#include <sys/wait.h>
#include <mihos/syscall.h>
#include <stdint.h>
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
 */

#define WORKER_STACK_SIZE 16384
#define WORKER_SLEEP_MS 100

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
            _exit(100);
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

int main(void)
{
    thread_ids();
    shares_memory();
    refuses_bad_addresses();
    last_thread_ends_process();

    return test_status();
}
