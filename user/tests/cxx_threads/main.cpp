#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <test.h>

/*
 * C++ threads: libstdc++ built with GCC's POSIX thread model, locking through
 * mlibc's pthreads. std::thread starts and joins, std::mutex keeps counts
 * whole while its holder gives the CPU away, std::condition_variable hands
 * values over, a local static is constructed once however many threads reach
 * it at the same time, shared_ptr counts survive copies from several threads,
 * std::async returns a value and carries an exception back, and a
 * thread_local object is destroyed when its thread ends.
 *
 * With the "single" thread model, std::thread does not exist and the local
 * static's guard takes no lock: a second thread arriving during the
 * construction is taken for a recursive initialization and the program ends.
 *
 * Only main runs CHECK: test_failures is not shared safely.
 */

#define COUNTING_THREADS 4
#define COUNTS_EACH 100000
#define HANDED_OVER 100
#define STATIC_THREADS 4
#define SHARING_THREADS 4
#define COPIES_EACH 100000

static void starts_and_joins(void)
{
    int result = 0;
    std::thread::id worker_id;
    std::thread worker([&] {
        worker_id = std::this_thread::get_id();
        result = 6 * 7;
    });
    CHECK(worker.joinable());
    worker.join();
    CHECK(!worker.joinable());
    CHECK(result == 42);
    CHECK(worker_id != std::thread::id() && worker_id != std::this_thread::get_id());
}

static void mutex_keeps_counts(void)
{
    std::mutex lock;
    long counter = 0;

    std::vector<std::thread> workers;
    for (int t = 0; t < COUNTING_THREADS; t++)
        workers.emplace_back([&] {
            for (int i = 0; i < COUNTS_EACH; i++)
            {
                std::lock_guard<std::mutex> held(lock);
                long seen = counter;

                // Now and then give the CPU away between the read and the write: the
                // others find the mutex taken, and a broken one would lose counts here
                if (i % 1000 == 0)
                    std::this_thread::yield();

                counter = seen + 1;
            }
        });
    for (std::thread &worker : workers)
        worker.join();

    CHECK(counter == (long)COUNTING_THREADS * COUNTS_EACH);
}

static void condition_hands_over(void)
{
    std::mutex lock;
    std::condition_variable changed;
    int mailbox = 0; // 0 while empty
    long sum = 0;

    std::thread receiver([&] {
        for (int received = 0; received < HANDED_OVER; received++)
        {
            std::unique_lock<std::mutex> held(lock);
            changed.wait(held, [&] { return mailbox != 0; });
            sum += mailbox;
            mailbox = 0;
            changed.notify_all();
        }
    });

    for (int value = 1; value <= HANDED_OVER; value++)
    {
        std::unique_lock<std::mutex> held(lock);
        changed.wait(held, [&] { return mailbox == 0; });
        mailbox = value;
        changed.notify_all();
    }
    receiver.join();

    CHECK(sum == HANDED_OVER * (HANDED_OVER + 1) / 2);
}

static std::atomic<int> slow_constructions;

struct Slow
{
    int value;

    // Long enough that the other threads arrive while it runs
    Slow() : value(7)
    {
        slow_constructions++;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
};

static Slow &shared_slow()
{
    static Slow slow; // the guard makes the others wait for the first construction
    return slow;
}

static void local_static_once(void)
{
    Slow *seen[STATIC_THREADS] = {};
    std::vector<std::thread> workers;
    for (int t = 0; t < STATIC_THREADS; t++)
        workers.emplace_back([&seen, t] { seen[t] = &shared_slow(); });
    for (std::thread &worker : workers)
        worker.join();

    CHECK(slow_constructions == 1);
    for (Slow *slow : seen)
        CHECK(slow == seen[0] && slow->value == 7);
}

static std::atomic<int> payloads_destroyed;

struct Payload
{
    ~Payload() { payloads_destroyed++; }
};

static void shared_pointer_counts(void)
{
    auto shared = std::make_shared<Payload>();

    std::vector<std::thread> workers;
    for (int t = 0; t < SHARING_THREADS; t++)
        workers.emplace_back([shared] {
            for (int i = 0; i < COPIES_EACH; i++)
            {
                std::shared_ptr<Payload> copy = shared;
                if (i % 1000 == 0)
                    std::this_thread::yield();
            }
        });
    for (std::thread &worker : workers)
        worker.join();

    // Every copy, and every thread's own captured one, is gone
    CHECK(shared.use_count() == 1);
    CHECK(payloads_destroyed == 0);
    shared.reset();
    CHECK(payloads_destroyed == 1);
}

static void async_returns_and_throws(void)
{
    std::future<int> answer = std::async(std::launch::async, [] { return 6 * 7; });
    CHECK(answer.get() == 42);

    std::future<int> failing = std::async(std::launch::async, []() -> int {
        throw std::runtime_error("from the worker");
    });
    bool caught = false;
    try
    {
        (void)failing.get();
    }
    catch (const std::runtime_error &error)
    {
        caught = std::string(error.what()) == "from the worker";
    }
    CHECK(caught);
}

static std::atomic<int> locals_constructed;
static std::atomic<int> locals_destroyed;

struct PerThread
{
    int value = 0;
    PerThread() { locals_constructed++; }
    ~PerThread() { locals_destroyed++; }
};

static thread_local PerThread per_thread;

static void thread_local_destroyed_at_thread_end(void)
{
    per_thread.value = 1; // main's own, constructed here
    int constructed_before = locals_constructed;

    int seen = -1;
    std::thread worker([&] {
        seen = per_thread.value; // a fresh copy, not main's
        per_thread.value = 2;
    });
    worker.join();

    CHECK(seen == 0);
    CHECK(per_thread.value == 1);
    CHECK(locals_constructed == constructed_before + 1);
    CHECK(locals_destroyed == 1); // the worker's, when it ended
}

int main()
{
    starts_and_joins();
    mutex_keeps_counts();
    condition_hands_over();
    local_static_once();
    shared_pointer_counts();
    async_returns_and_throws();
    thread_local_destroyed_at_thread_end();

    return test_status();
}
