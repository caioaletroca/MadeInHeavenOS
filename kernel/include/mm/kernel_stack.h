#ifndef _KERNEL_STACK_H_
#define _KERNEL_STACK_H_

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#define KERNEL_STACK_SIZE (16 * 1024)

/**
 * Allocates a kernel stack with an unmapped guard page below it: running past the
 * bottom faults at once instead of overwriting other memory.
 *
 * @return The stack's lowest address (its top is that + KERNEL_STACK_SIZE), or NULL.
 */
void *kernel_stack_alloc(void);

/**
 * Frees a stack from kernel_stack_alloc (NULL is fine).
 *
 * @param stack The stack's lowest address.
 */
void kernel_stack_free(void *stack);

/**
 * Whether an address is inside a kernel stack's guard page: a fault there is a stack overflow.
 *
 * @param address The faulting address.
 * @return true for a guard page, false anywhere else.
 */
bool kernel_stack_is_guard(uintptr_t address);

#endif // _KERNEL_STACK_H_