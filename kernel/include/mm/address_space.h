#ifndef _MM_ADDRESS_SPACE_H
#define _MM_ADDRESS_SPACE_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <arch/mmu.h>
#include <sys/list.h>
#include <sched/sync.h>

/**
 * @brief A range of user memory reserved by mmap: its pages are mapped as they are touched.
 */
typedef struct region
{
    list_t link;             // in address_space_t.regions
    uintptr_t start;         // page aligned
    uintptr_t end;           // page aligned, exclusive
    unsigned int protection; // PROT_READ | PROT_WRITE | PROT_EXEC, or PROT_NONE
} region_t;

/**
 * @brief A user address space: private user half, shared kernel half.
 *
 * Every page mapped in the user half belongs to the address spaces mapping
 * it: frames are counted, and freed with the last one.
 *
 * The threads of a process share one space, so its lock is held by every change and every
 * copy: the functions below take it themselves, except the ones whose note says the caller
 * holds it.
 */
typedef struct address_space
{
    mutex_t lock; // protects everything below: a process's threads share the space
    mmu_root_t *root;
    uintptr_t heap_start;
    uintptr_t brk;
    list_t regions; // region_t, sorted by start, never overlapping
} address_space_t;

/**
 * @brief Create an empty address space: no user pages, no regions.
 *
 * @return The address space, or NULL if out of memory.
 */
address_space_t *address_space_create(void);

/**
 * @brief Free an address space, every page mapped in it and its regions.
 *
 * @param space The address space, or NULL (nothing to do). It must not be active, and
 *              nothing else may use it any more: no lock is taken.
 */
void address_space_destroy(address_space_t *space);

/**
 * @brief Make a copy-on-write copy of an address space (fork): pages are shared until
 * written, and the regions and the heap's limits are copied.
 *
 * @param space The address space to copy. Its lock is held while it is read.
 * @return The copy, or NULL if out of memory.
 */
address_space_t *address_space_clone(address_space_t *space);

/**
 * @brief Map fresh zeroed pages covering [address, address + size) for user access.
 *
 * @param space The address space to map into.
 * @param address Page-aligned start, inside [USER_BASE, USER_TOP).
 * @param size Bytes to map (rounded up to whole pages).
 * @param flags MMU_WRITE / MMU_EXEC; MMU_USER is always added.
 * @return 0 on success, -1 on failure (nothing stays mapped).
 * @note The caller holds space->lock, or nothing else can reach the space yet.
 */
int address_space_map(address_space_t *space, uintptr_t address, size_t size, unsigned int flags);

/**
 * @brief Unmap the pages covering [address, address + size) and free their frames.
 * Pages never mapped are skipped.
 *
 * @param space The address space to unmap from.
 * @param address Page-aligned start, inside [USER_BASE, USER_TOP).
 * @param size Bytes to unmap (rounded up to whole pages).
 * @return 0 on success, -1 for an unaligned or invalid range.
 * @note The caller holds space->lock, or nothing else can reach the space yet.
 */
int address_space_unmap(address_space_t *space, uintptr_t address, size_t size);

/**
 * @brief Reserve [*address, *address + size) as a region (mmap): its pages are mapped as
 * they are touched.
 *
 * @param space The address space.
 * @param address In: the wanted start (a hint unless fixed). Out: the start chosen.
 * @param size Bytes to reserve (rounded up to whole pages).
 * @param protection PROT_READ | PROT_WRITE | PROT_EXEC, or PROT_NONE.
 * @param fixed Exactly there, replacing any region in the way (MAP_FIXED).
 * @return 0, -EINVAL (empty, or fixed and not page aligned) or -ENOMEM (no room, out of
 *         memory).
 */
int address_space_reserve(address_space_t *space, uintptr_t *address, size_t size, unsigned int protection, bool fixed);

/**
 * @brief Remove the regions inside [address, address + size) and free their pages
 * (munmap). Parts of regions outside the range stay; memory outside regions is never
 * touched.
 *
 * @param space The address space.
 * @param address Page-aligned start, inside the user half.
 * @param size Bytes to release (rounded up to whole pages).
 * @return 0, -EINVAL (unaligned, empty or outside the user half) or -ENOMEM.
 */
int address_space_release(address_space_t *space, uintptr_t address, size_t size);

/**
 * @brief Change the protection of [address, address + size), which regions must cover
 * with no gap (mprotect). Regions are split where the range cuts them; pages already
 * mapped get the new protection at once, the rest when touched.
 *
 * @param space The address space.
 * @param address Page-aligned start, inside the user half.
 * @param size Bytes to change (rounded up to whole pages); 0 changes nothing.
 * @param protection PROT_READ | PROT_WRITE | PROT_EXEC, or PROT_NONE.
 * @return 0, -EINVAL (unaligned or outside the user half), -ENOMEM (a gap, or out of memory).
 */
int address_space_protect(address_space_t *space, uintptr_t address, size_t size, unsigned int protection);

/**
 * @brief Whether no region overlaps [start, end).
 *
 * @param space The address space.
 * @param start First address of the range.
 * @param end First address after the range.
 * @return true if the range holds no region, false if one overlaps it.
 * @note The caller holds space->lock.
 */
bool address_space_range_free(address_space_t *space, uintptr_t start, uintptr_t end);

/**
 * @brief Make a user page ready for an access, as a page fault would: a stack
 * page not touched yet is mapped, a shared one is copied before a write.
 *
 * @param space The address space.
 * @param address An address inside the page.
 * @param write Whether the access is a write.
 * @return 0 if the access can go ahead, -1 if it cannot.
 */
int address_space_fault(address_space_t *space, uintptr_t address, bool write);

/**
 * @brief Copy kernel data into user pages as a program's write would: read-only
 * pages refuse it, shared ones are copied first. Does not activate the space.
 *
 * @param space The address space to write into, or NULL (fails).
 * @param address Start, inside [USER_BASE, USER_TOP).
 * @param data Kernel buffer to copy from.
 * @param size Bytes to write.
 * @return 0 on success, -1 if part of the range cannot be written.
 */
int address_space_write(address_space_t *space, uintptr_t address, const void *data, size_t size);

/**
 * @brief Copy kernel data into mapped user pages, read-only ones too: for
 * loading a program into a space nothing runs in yet.
 *
 * @param space The address space to fill, or NULL (fails).
 * @param address Start, inside [USER_BASE, USER_TOP).
 * @param data Kernel buffer to copy from.
 * @param size Bytes to write.
 * @return 0 on success, -1 if part of the range is not mapped.
 */
int address_space_fill(address_space_t *space, uintptr_t address, const void *data, size_t size);

/**
 * @brief Copy data out of user pages as a program's read would, without activating the
 * space: pages not touched yet are mapped first.
 *
 * @param space The address space to read from, or NULL (fails).
 * @param address Start, inside [USER_BASE, USER_TOP).
 * @param data Kernel buffer to copy into.
 * @param size Bytes to copy.
 * @return 0 on success, -1 if part of the range is not readable user memory.
 */
int address_space_read(address_space_t *space, uintptr_t address, void *data, size_t size);

/**
 * @brief address_space_read for a caller that already holds space->lock: the futex reads
 * its word and queues itself with nothing changing the space in between.
 *
 * @param space The address space to read from.
 * @param address Start, inside [USER_BASE, USER_TOP).
 * @param data Kernel buffer to copy into.
 * @param size Bytes to copy.
 * @return 0 on success, -1 if part of the range is not readable user memory.
 * @note The caller holds space->lock.
 */
int address_space_read_locked(address_space_t *space, uintptr_t address, void *data, size_t size);

/**
 * @brief Make an address space the current one: its user half is what the CPU sees.
 *
 * @param space The address space, or NULL for the kernel alone.
 */
void address_space_activate(address_space_t *space);

#endif // _MM_ADDRESS_SPACE_H
