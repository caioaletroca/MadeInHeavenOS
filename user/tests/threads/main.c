#include <sys/wait.h>
#include <mihos/syscall.h>
#include <unistd.h>
#include <test.h>

/*
 * Threads: several lines of execution inside one process, sharing its memory,
 * files and signal handlers. Grows with each step of the threads work; for now
 * one thread per process still, and what tells threads apart: gettid.
 *
 * gettid is the calling thread's id: never 0, the same for the whole life of
 * the thread, and unique among every thread alive, so a fork child (a new
 * thread in a new process) gets its own. mlibc's mutexes keep the owner's tid
 * in the lock word, which is why it has to be unique and nonzero.
 */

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

int main(void)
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

    return test_status();
}
