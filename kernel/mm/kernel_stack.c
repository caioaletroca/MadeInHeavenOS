#include <mm/kernel_stack.h>
#include <mm/frame.h>
#include <arch/mmu.h>
#include <asm/memory.h>
#include <sched/spinlock.h>
#include <cleanup.h>
#include <stdint.h>

#define KERNEL_STACK_PAGES (KERNEL_STACK_SIZE / PAGE_SIZE)
#define KERNEL_STACK_SLOT_SIZE (PAGE_SIZE + KERNEL_STACK_SIZE) // the guard page, then the stack
#define KERNEL_STACK_SLOTS 1024                                // the most stacks alive at once

static uint64_t slot_used[KERNEL_STACK_SLOTS / 64];
static spinlock_t slot_lock = SPINLOCK_INIT;

static int slot_take(void)
{
    guard(spinlock, &slot_lock);

    for (unsigned int i = 0; i < KERNEL_STACK_SLOTS / 64; i++)
    {
        if (slot_used[i] == UINT64_MAX)
            continue;

        unsigned int bit = __builtin_ctzll(~slot_used[i]);
        slot_used[i] |= 1ULL << bit;
        return (int)(i * 64 + bit);
    }

    return -1;
}

static void slot_give_back(unsigned int slot)
{
    guard(spinlock, &slot_lock);
    slot_used[slot / 64] &= ~(1ULL << (slot % 64));
}

static void stack_pages_free(uintptr_t stack, unsigned int count)
{
    mmu_root_t *root = arch_mmu_kernel_root();

    for (unsigned int i = 0; i < count; i++)
    {
        uintptr_t page = stack + i * PAGE_SIZE;
        physaddr_t physical;

        if (arch_mmu_translate(root, page, &physical) != 0)
            continue;

        arch_mmu_unmap(root, page);
        frame_free(physical, 0);
    }
}

void *kernel_stack_alloc(void)
{
    int slot = slot_take();
    if (slot < 0)
        return NULL;

    // The slot's first page stays unmapped: it is the guard
    uintptr_t stack = KERNEL_STACK_AREA_BASE + (uintptr_t)slot * KERNEL_STACK_SLOT_SIZE + PAGE_SIZE;
    mmu_root_t *root = arch_mmu_kernel_root();

    for (unsigned int i = 0; i < KERNEL_STACK_PAGES; i++)
    {
        physaddr_t physical = frame_alloc(0, 0);

        if (physical == 0 || arch_mmu_map(root, stack + i * PAGE_SIZE, physical, MMU_WRITE) != 0)
        {
            if (physical != 0)
                frame_free(physical, 0);

            stack_pages_free(stack, i);
            slot_give_back(slot);
            return NULL;
        }
    }

    return (void *)stack;
}

void kernel_stack_free(void *stack)
{
    if (stack == NULL)
        return;

    uintptr_t address = (uintptr_t)stack;
    unsigned int slot = (address - KERNEL_STACK_AREA_BASE) / KERNEL_STACK_SLOT_SIZE;

    stack_pages_free(address, KERNEL_STACK_PAGES);
    slot_give_back(slot);
}

bool kernel_stack_is_guard(uintptr_t address)
{
    const uintptr_t end = KERNEL_STACK_AREA_BASE + (uintptr_t)KERNEL_STACK_SLOTS * KERNEL_STACK_SLOT_SIZE;

    if (address < KERNEL_STACK_AREA_BASE || address >= end)
        return false;

    // Each slot starts with its guard page
    return (address - KERNEL_STACK_AREA_BASE) % KERNEL_STACK_SLOT_SIZE < PAGE_SIZE;
}