#include <selftest/libk.h>
#include <sched/thread.h>
#include <sched/scheduler.h>
#include <sched/sync.h>
#include <string.h>
#include <panic.h>

// A function calling itself per byte needs at least 16 bytes of stack for each: these many
// bytes take 8 KiB of it, past the limit and still inside the stack
#define LIBK_TEST_LENGTH 512
#define LIBK_TEST_STACK_LIMIT (4 * 1024)
#define LIBK_TEST_PAINT 0xA5

static thread_t libk_thread;
static uint8_t libk_stack[THREAD_STACK_SIZE] __attribute__((aligned(16)));
static semaphore_t libk_done;

static char libk_text[LIBK_TEST_LENGTH + 1];
static char libk_copy[LIBK_TEST_LENGTH + 1];

// Not constants to the compiler, so every call below really calls libk
static volatile size_t libk_length = LIBK_TEST_LENGTH;
static const char *volatile libk_string = libk_text;
static const char *volatile libk_wrong; // the function that answered wrong

static void libk_expect(bool right, const char *function)
{
    if (!right)
        libk_wrong = function;
}

static void libk_worker(void *arg)
{
    (void)arg;

    size_t length = libk_length;

    memset(libk_text, 'a', length);
    libk_text[length] = '\0';
    memcpy(libk_copy, libk_text, length + 1);
    libk_expect(memcmp(libk_text, libk_copy, length + 1) == 0, "memset, memcpy or memcmp");

    memmove(libk_copy + 1, libk_copy, length - 1);
    libk_expect(memcmp(libk_text, libk_copy, length + 1) == 0, "memmove forwards");
    memmove(libk_copy, libk_copy + 1, length - 1);
    libk_expect(memcmp(libk_text, libk_copy, length + 1) == 0, "memmove backwards");

    libk_expect(strlen(libk_string) == length, "strlen");
    libk_expect(strnlen(libk_string, length + 1) == length, "strnlen");
    libk_expect(strcmp(libk_string, libk_copy) == 0, "strcmp");
    libk_expect(strncmp(libk_string, libk_copy, length) == 0, "strncmp");
    libk_expect(strchr(libk_string, 'b') == NULL, "strchr");
    libk_expect(strcspn(libk_string, "b") == length, "strcspn");
    libk_expect(strlcpy(libk_copy, libk_string, sizeof(libk_copy)) == length, "strlcpy");

    semaphore_up(&libk_done);
}

void libk_selftest(void)
{
    semaphore_init(&libk_done, 0);
    memset(libk_stack, LIBK_TEST_PAINT, sizeof(libk_stack));

    if (thread_init(&libk_thread, libk_stack, sizeof(libk_stack), libk_worker, NULL) != 0)
        panic("libk: failed to initialize the test thread\n");
    if (scheduler_add(&libk_thread) != 0)
        panic("libk: failed to add the test thread to the scheduler\n");

    semaphore_down(&libk_done);

    if (libk_wrong != NULL)
        panic("libk: %s is wrong for %u bytes\n", libk_wrong, LIBK_TEST_LENGTH);

    // The stack grows down: what is still painted from the bottom was never used
    size_t unused = 0;
    while (unused < sizeof(libk_stack) && libk_stack[unused] == LIBK_TEST_PAINT)
        unused++;

    if (sizeof(libk_stack) - unused > LIBK_TEST_STACK_LIMIT)
        panic("libk: the string functions used %u bytes of stack for %u bytes: one calls itself?\n",
              (unsigned int)(sizeof(libk_stack) - unused), LIBK_TEST_LENGTH);
}
