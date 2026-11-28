#include <sys/wait.h>
#include <mihos/syscall.h>
#include <pthread.h>
#include <sched.h>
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
 *
 * Each thread has its own signal mask, and a new thread starts with its
 * creator's. A signal sent to the process goes to a thread that does not block
 * it; thread_kill (pthread_kill) sends one to a single thread, which keeps it
 * while it blocks it. A stop signal stops every thread, whichever one took it.
 *
 * Then pthreads, mlibc's threads on the kernel's: each thread has its own TLS
 * (errno, __thread), a mutex keeps counts whole while its holder gives the CPU
 * away, a condition variable hands values from one thread to another,
 * pthread_kill reaches main (mlibc must know main's real tid) and a worker,
 * pthread_sigmask changes one thread's mask, a stack overflow hits the guard
 * page, and main may end with pthread_exit while a worker goes on. Only main
 * runs CHECK: test_failures is not shared safely.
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

// ---- Signals: a mask per thread, and which thread takes a signal ----

#define SIGNAL_BIT(signal) (1ull << ((signal) - 1)) // the kernel's mask: bit n-1 is signal n
#define NOT_HANDLED_MS 100                          // how long a signal that must wait is given

static uint8_t signal_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static volatile int handled;          // how many times on_signal ran
static volatile long handled_by;      // the thread it last ran in
static volatile int signal_worker_up; // a futex word: 1 once the worker has set its mask
static volatile int signal_worker_stop;
static volatile long signal_worker_tid;
static volatile uint64_t inherited; // the mask the worker started with

static void on_signal(int signal)
{
    (void)signal;
    handled_by = raw_call(SYS_GETTID, 0, 0, 0);
    handled++;
}

// Blocks nothing, then sleeps in the kernel, where a signal wakes it, until told to stop
static __attribute__((noreturn)) void signal_worker(void)
{
    uint64_t none = 0;
    uint64_t old = 0;
    raw_call(SYS_SIGPROCMASK, SIG_SETMASK, (long)&none, (long)&old);
    inherited = old;
    signal_worker_tid = raw_call(SYS_GETTID, 0, 0, 0);

    signal_worker_up = 1;
    raw_call(SYS_FUTEX_WAKE, (long)&signal_worker_up, 1, 0);

    while (signal_worker_stop == 0)
        raw_call(SYS_FUTEX_WAIT, (long)&signal_worker_stop, 0, 0);
    raw_thread_exit();
}

// Whether on_signal has run count times within ms milliseconds
static bool handled_within(int count, int ms)
{
    struct timespec tick = {0, 10 * 1000000L};
    for (int waited = 0; handled < count && waited < ms; waited += 10)
        nanosleep(&tick, NULL);
    return handled >= count;
}

static long thread_kill(long tid, int signal)
{
    return test_syscall(SYS_THREAD_KILL, tid, signal, 0);
}

static void signals_reach_one_thread(void)
{
    struct sigaction action = {0};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    CHECK(sigaction(SIGUSR1, &action, NULL) == 0);
    CHECK(sigaction(SIGUSR2, &action, NULL) == 0);

    sigset_t both;
    sigemptyset(&both);
    sigaddset(&both, SIGUSR1);
    sigaddset(&both, SIGUSR2);
    CHECK(sigprocmask(SIG_BLOCK, &both, NULL) == 0);

    long main_tid = test_syscall(SYS_GETTID, 0, 0, 0);
    CHECK(start(signal_worker, signal_stack));
    while (signal_worker_up == 0)
        test_syscall(SYS_FUTEX_WAIT, (long)&signal_worker_up, 0, 0);

    // It started with main's mask, and changing its own left main's alone
    CHECK((inherited & SIGNAL_BIT(SIGUSR1)) != 0 && (inherited & SIGNAL_BIT(SIGUSR2)) != 0);
    sigset_t now;
    CHECK(sigprocmask(SIG_BLOCK, NULL, &now) == 0);
    CHECK(sigismember(&now, SIGUSR1) == 1);

    // To the process: main blocks it, so the worker takes it, woken from its futex
    CHECK(kill(getpid(), SIGUSR1) == 0);
    CHECK(handled_within(1, 1000));
    CHECK(handled_by == signal_worker_tid);

    // To main alone, which blocks it: it waits for main, and the worker does not take it
    CHECK(thread_kill(main_tid, SIGUSR2) == 0);
    CHECK(!handled_within(2, NOT_HANDLED_MS));
    sigset_t waiting;
    CHECK(sigpending(&waiting) == 0);
    CHECK(sigismember(&waiting, SIGUSR2) == 1);

    // Unblocked, it runs in main at once, on the way out of sigprocmask
    CHECK(sigprocmask(SIG_UNBLOCK, &both, NULL) == 0);
    CHECK(handled == 2);
    CHECK(handled_by == main_tid);

    // To the worker alone, though main blocks nothing now
    CHECK(thread_kill(signal_worker_tid, SIGUSR2) == 0);
    CHECK(handled_within(3, 1000));
    CHECK(handled_by == signal_worker_tid);

    // Signal 0 only checks the thread is there; a thread of another process is not found
    CHECK(thread_kill(signal_worker_tid, 0) == 0);
    CHECK(thread_kill(0, SIGUSR1) == -1 && errno == EINVAL);
    CHECK(thread_kill(main_tid, 64) == -1 && errno == EINVAL); // signals stop at 31
    CHECK(thread_kill(1, SIGUSR1) == -1 && errno == ESRCH);    // id 1 went to a kernel thread at boot

    signal_worker_stop = 1;
    test_syscall(SYS_FUTEX_WAKE, (long)&signal_worker_stop, 1, 0);

    action.sa_handler = SIG_DFL;
    CHECK(sigaction(SIGUSR1, &action, NULL) == 0);
    CHECK(sigaction(SIGUSR2, &action, NULL) == 0);
}

// ---- A stop signal stops every thread ----

#define STOP_MS 200 // how long the parent keeps the child stopped

static uint8_t timing_stack[WORKER_STACK_SIZE] __attribute__((aligned(16)));
static volatile long longest_gap_ms;
static volatile int timing_worker_up; // a futex word: 1 once the worker has read the clock

// CLOCK_MONOTONIC is 1 in both mlibc and the kernel
static long now_ms(void)
{
    struct timespec now;
    raw_call(SYS_CLOCK_GETTIME, CLOCK_MONOTONIC, (long)&now, 0);
    return now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

// Reads the clock over and over, a system call each time, and keeps the longest gap between
// two reads: the longest it did not run
static __attribute__((noreturn)) void timing_worker(void)
{
    long last = now_ms();
    timing_worker_up = 1;
    raw_call(SYS_FUTEX_WAKE, (long)&timing_worker_up, 1, 0);

    for (;;)
    {
        long now = now_ms();
        if (now - last > longest_gap_ms)
            longest_gap_ms = now - last;
        last = now;
    }
}

static void stop_stops_every_thread(void)
{
    pid_t pid = fork();
    if (pid == 0)
    {
        if (!start(timing_worker, timing_stack))
            _exit(SETUP_FAILED);

        // A new thread first runs when main gives up the CPU: until it has read the clock
        // once, a stop before it ran shows no gap
        while (timing_worker_up == 0)
            raw_call(SYS_FUTEX_WAIT, (long)&timing_worker_up, 0, 0);

        // Whichever thread takes it, both stop until the parent's SIGCONT
        raw_call(SYS_KILL, raw_call(SYS_GETPID, 0, 0, 0), SIGSTOP, 0);

        // The worker runs again meanwhile, and records how long it was stopped
        struct timespec pause = {0, WORKER_SLEEP_MS * 1000000L};
        raw_call(SYS_NANOSLEEP, (long)&pause, 0, 0);
        raw_call(SYS_EXIT, longest_gap_ms >= STOP_MS / 2 ? 0 : 1, 0, 0);
    }

    int status = 0;
    CHECK(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status));

    struct timespec pause = {0, STOP_MS * 1000000L};
    nanosleep(&pause, NULL);
    CHECK(kill(pid, SIGCONT) == 0);

    status = status_of(pid);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) != SETUP_FAILED); // the worker was there
    CHECK(WEXITSTATUS(status) == 0);            // and it stopped too
}

// ---- pthreads: mlibc's threads on the kernel's ----

#define COUNTING_THREADS 4
#define COUNTS_EACH 100000
#define HANDED_OVER 100         // values one thread hands to another, 1..100
#define SMALL_STACK (64 * 1024) // the overflowing thread's, so it reaches the guard fast

static __thread int per_thread = 1; // each thread starts with its own copy

struct worker_report
{
    long tid;
    int per_thread;
    int error; // its errno, after it set it
};

static void *report_worker(void *argument)
{
    struct worker_report *report = argument;
    per_thread++;
    errno = EDOM;
    report->tid = test_syscall(SYS_GETTID, 0, 0, 0);
    report->per_thread = per_thread;
    report->error = errno;
    return report;
}

static void create_and_join(void)
{
    struct worker_report report = {0};
    pthread_t worker;
    errno = ERANGE;
    CHECK(pthread_create(&worker, NULL, report_worker, &report) == 0);

    void *result = NULL;
    CHECK(pthread_join(worker, &result) == 0);
    CHECK(result == &report);

    CHECK(report.tid > 0 && report.tid != test_syscall(SYS_GETTID, 0, 0, 0));
    CHECK(report.per_thread == 2 && per_thread == 1); // its own __thread copy
    CHECK(report.error == EDOM && errno != EDOM);      // its own errno
}

static pthread_mutex_t counter_lock = PTHREAD_MUTEX_INITIALIZER;
static long counter;

static void *counting_worker(void *argument)
{
    (void)argument;
    for (int i = 0; i < COUNTS_EACH; i++)
    {
        pthread_mutex_lock(&counter_lock);
        long seen = counter;

        // Now and then give the CPU away between the read and the write: the others find
        // the lock taken and sleep on it, and a broken lock would lose counts here
        if (i % 1000 == 0)
            sched_yield();

        counter = seen + 1;
        pthread_mutex_unlock(&counter_lock);
    }
    return NULL;
}

static void mutex_keeps_counts(void)
{
    pthread_t workers[COUNTING_THREADS];
    int started = 0;
    for (; started < COUNTING_THREADS; started++)
        if (pthread_create(&workers[started], NULL, counting_worker, NULL) != 0)
            break;
    CHECK(started == COUNTING_THREADS);

    for (int i = 0; i < started; i++)
        CHECK(pthread_join(workers[i], NULL) == 0);
    CHECK(counter == (long)started * COUNTS_EACH);
}

static pthread_mutex_t mailbox_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mailbox_changed = PTHREAD_COND_INITIALIZER;
static int mailbox; // 0 while empty

static void *receiving_worker(void *argument)
{
    long sum = 0;
    for (int received = 0; received < HANDED_OVER; received++)
    {
        pthread_mutex_lock(&mailbox_lock);
        while (mailbox == 0)
            pthread_cond_wait(&mailbox_changed, &mailbox_lock);
        sum += mailbox;
        mailbox = 0;
        pthread_cond_broadcast(&mailbox_changed);
        pthread_mutex_unlock(&mailbox_lock);
    }
    *(long *)argument = sum;
    return NULL;
}

static void condition_hands_over(void)
{
    long sum = 0;
    pthread_t receiver;
    CHECK(pthread_create(&receiver, NULL, receiving_worker, &sum) == 0);

    for (int value = 1; value <= HANDED_OVER; value++)
    {
        pthread_mutex_lock(&mailbox_lock);
        while (mailbox != 0)
            pthread_cond_wait(&mailbox_changed, &mailbox_lock);
        mailbox = value;
        pthread_cond_broadcast(&mailbox_changed);
        pthread_mutex_unlock(&mailbox_lock);
    }

    CHECK(pthread_join(receiver, NULL) == 0);
    CHECK(sum == HANDED_OVER * (HANDED_OVER + 1) / 2);
}

static void *signalled_worker(void *argument)
{
    int before = *(int *)argument;

    // A system call each round: the signal is taken on the way back from one
    while (handled == before)
        sched_yield();

    // This thread's mask alone; main checks its own after the join
    sigset_t second;
    sigemptyset(&second);
    sigaddset(&second, SIGUSR2);
    pthread_sigmask(SIG_BLOCK, &second, NULL);

    return (void *)test_syscall(SYS_GETTID, 0, 0, 0);
}

static void pthread_kill_reaches_one_thread(void)
{
    struct sigaction action = {0};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    CHECK(sigaction(SIGUSR1, &action, NULL) == 0);

    // To main: mlibc asked the kernel for main's tid (FutexTid). Without it mlibc says 1,
    // a kernel thread's id, and the call fails with ESRCH
    int before = handled;
    CHECK(pthread_kill(pthread_self(), SIGUSR1) == 0);
    CHECK(handled == before + 1);
    CHECK(handled_by == test_syscall(SYS_GETTID, 0, 0, 0));

    // To a worker, maybe before it first ran: it takes it then
    before = handled;
    pthread_t worker;
    CHECK(pthread_create(&worker, NULL, signalled_worker, &before) == 0);
    CHECK(pthread_kill(worker, SIGUSR1) == 0);
    void *worker_tid = NULL;
    CHECK(pthread_join(worker, &worker_tid) == 0);
    CHECK(handled == before + 1);
    CHECK(handled_by == (long)worker_tid);

    sigset_t now;
    CHECK(pthread_sigmask(SIG_BLOCK, NULL, &now) == 0);
    CHECK(sigismember(&now, SIGUSR2) == 0);

    action.sa_handler = SIG_DFL;
    CHECK(sigaction(SIGUSR1, &action, NULL) == 0);
}

// Deep enough to pass any stack we give it; the addition after the call keeps it a real call
static __attribute__((noinline)) int dig(int depth)
{
    volatile char frame[1024];
    frame[0] = (char)depth;
    if (depth == 1 << 20)
        return 0;
    return dig(depth + 1) + frame[0];
}

static void *overflowing_worker(void *argument)
{
    (void)argument;
    return (void *)(long)dig(0);
}

static void guard_page_stops_overflow(void)
{
    pid_t pid = fork();
    if (pid == 0)
    {
        pthread_attr_t attributes;
        pthread_t worker;
        if (pthread_attr_init(&attributes) != 0 ||
            pthread_attr_setstacksize(&attributes, SMALL_STACK) != 0 ||
            pthread_create(&worker, &attributes, overflowing_worker, NULL) != 0)
            _exit(SETUP_FAILED);
        pthread_join(worker, NULL);
        _exit(0); // not reached: the overflow ends the process
    }

    int status = status_of(pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);
}

static void *late_worker(void *argument)
{
    struct timespec pause = {0, WORKER_SLEEP_MS * 1000000L};
    nanosleep(&pause, NULL);

    char byte = 'x';
    write((int)(long)argument, &byte, 1);
    return NULL;
}

static void main_may_end_first(void)
{
    int ends[2];
    CHECK(pipe(ends) == 0);

    pid_t pid = fork();
    if (pid == 0)
    {
        close(ends[0]);
        pthread_t worker;
        if (pthread_create(&worker, NULL, late_worker, (void *)(long)ends[1]) != 0)
            _exit(SETUP_FAILED);
        pthread_exit(NULL);
    }
    close(ends[1]);

    // The worker wrote after main had left
    char byte = 0;
    CHECK(read(ends[0], &byte, 1) == 1 && byte == 'x');
    close(ends[0]);

    int status = status_of(pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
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
    signals_reach_one_thread();
    stop_stops_every_thread();
    create_and_join();
    mutex_keeps_counts();
    condition_hands_over();
    pthread_kill_reaches_one_thread();
    guard_page_stops_overflow();
    main_may_end_first();

    return test_status();
}
