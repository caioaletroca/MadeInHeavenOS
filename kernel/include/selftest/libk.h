#ifndef _SELFTEST_LIBK_H_
#define _SELFTEST_LIBK_H_

/**
 * Self-test for libk's string functions: long strings and buffers give the right
 * answers and use little kernel stack. GCC can turn the loop inside strlen into a call to
 * strlen (libk/Makefile), which answers right and uses 16 bytes of stack per character.
 * Needs the scheduler and IRQs enabled. Panics on failure.
 */
void libk_selftest(void);

#endif // _SELFTEST_LIBK_H_
