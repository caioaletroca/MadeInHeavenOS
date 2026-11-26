#ifndef _KERNEL_STACK_H_
#define _KERNEL_STACK_H_

#include <stddef.h>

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

#endif // _KERNEL_STACK_H_