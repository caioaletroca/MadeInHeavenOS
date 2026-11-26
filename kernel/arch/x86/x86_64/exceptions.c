#include <panic.h>
#include <x86/exceptions.h>
#include <x86/isr.h>
#include <x86/cpu.h>
#include <x86/vectors.h>
#include <mm/kernel_stack.h>
#include <sched/scheduler.h>
#include <sched/process.h>
#include <logger.h>
#include <sched/signal.h>
#include <mihos/signal.h>
#include <stdbool.h>

static const char *const exception_messages[32] = {
    "Division by zero",
    "Debug",
    "Non-maskable Interrupt",
    "Breakpoint",
    "Overflow",
    "Bound range exceeded",
    "Invalid opcode",
    "Device not available",
    "Double Fault",
    "(Reserved exception 9)",
    "Invalid TSS",
    "Segment not present",
    "Stack-Segment fault",
    "General Protection Fault",
    "Page Fault",
    "(Reserved exception 15)",
    "x87 Floating-Point",
    "Alignment check",
    "Machine check",
    "SIMD Floating-Point",
    "Virtualization",
    "Control Protection",
    "(Reserved exception 22)",
    "(Reserved exception 23)",
    "(Reserved exception 24)",
    "(Reserved exception 25)",
    "(Reserved exception 26)",
    "(Reserved exception 27)",
    "Hypervisor Injection",
    "VMM Communication",
    "Security",
    "(Reserved exception 31)"};

// Signal that kills a user thread for each exception, as Linux maps them; 0 means SIGKILL
static const int exception_signals[32] = {
    [0] = SIGFPE,   // Division by zero
    [1] = SIGTRAP,  // Debug
    [3] = SIGTRAP,  // Breakpoint
    [4] = SIGSEGV,  // Overflow
    [5] = SIGSEGV,  // Bound range exceeded
    [6] = SIGILL,   // Invalid opcode
    [7] = SIGSEGV,  // Device not available (no FPU state handling yet)
    [10] = SIGSEGV, // Invalid TSS
    [11] = SIGBUS,  // Segment not present
    [12] = SIGBUS,  // Stack-Segment fault
    [13] = SIGSEGV, // General Protection Fault
    [14] = SIGSEGV, // Page Fault (handled in paging.c)
    [16] = SIGFPE,  // x87 Floating-Point
    [17] = SIGBUS,  // Alignment check
    [19] = SIGFPE,  // SIMD Floating-Point
    [21] = SIGSEGV, // Control Protection
};

/**
 * Check if an exception is considered fatal.
 *
 * @param int_no The interrupt number.
 * @return true if the exception is fatal, false otherwise.
 */
static bool exception_is_fatal(uint8_t int_no)
{
    return int_no == 2 || int_no == 8 || int_no == 18;
}

/**
 * Handle exceptions that occur in user mode.
 *
 * @param regs The ISR context.
 * @param int_no The interrupt number.
 */
static void exception_user_handler(isr_context_t *regs, uint8_t int_no)
{
    log_info("user exception: %s (thread %u)\n",
             exception_messages[int_no], scheduler_current()->id);
    log_info("\trip: %p, rsp: %p, err_code: %u\n",
             (void *)regs->rip, (void *)regs->rsp, (unsigned int)(regs->info & 0xFFFFFFFF));

    int signal = exception_signals[int_no] != 0 ? exception_signals[int_no] : SIGKILL;

    signal_force(signal);
}

/**
 * Panics with a clear message when a double fault comes from a kernel stack overflow: the
 * page fault before it hit a guard page (its address is still in CR2). Returns otherwise.
 * Runs on the double fault's own stack (the IST), as the thread's one is unusable.
 *
 * @param regs The ISR context.
 */
static void double_fault_check(const isr_context_t *regs)
{
    uintptr_t address = fault_address_read();
    if (!kernel_stack_is_guard(address))
        return;

    thread_t *thread = scheduler_current();
    uintptr_t stack = thread != NULL ? (uintptr_t)thread->stack : 0;

    panic("Kernel stack overflow: thread %u ran into the guard page at %p\n"
          "\trip: %p, rsp: %p, stack: %p to %p",
          thread != NULL ? thread->id : 0, (void *)address,
          (void *)regs->rip, (void *)regs->rsp, (void *)stack, (void *)(stack + KERNEL_STACK_SIZE));
}

/**
 * Handle all exceptions.
 *
 * @param regs The ISR context.
 */
static void exception_handler(isr_context_t *regs)
{
    uint8_t int_no = (uint8_t)(regs->info >> 32) & 0xFF;

    if (int_no < 32)
    {
        if (int_no == VECTOR_EXCEPTION_DOUBLE_FAULT)
            double_fault_check(regs);

        if (isr_from_user(regs) && !exception_is_fatal(int_no))
        {
            exception_user_handler(regs, int_no);
            return;
        }

        panic(
            "Exception: %s\n"
            "\trip: %p, rsp: %p\n"
            "\tint_no: %u, err_code: %u",
            exception_messages[int_no],
            (void *)regs->rip,
            (void *)regs->rsp,
            int_no, (unsigned int)(regs->info & 0xFFFFFFFF));
    }
    else
    {
        log_warning("IRQ: %u\n", int_no);
    }
}

void exception_init()
{
    for (uint8_t i = 0; i < 32; i++)
    {
        isr_info_t info = {
            .type = ISR_EXCEPTION,
            .handler = exception_handler,
        };

        isr_set_info(i, &info);
    }
}