#ifndef _KMAIN_H_
#define _KMAIN_H_

#include <stdint.h>

/**
 * The kernel's C entry point, called by the arch entry code (boot64.S on x86_64).
 *
 * @param boot_handoff Value the entry code passes on (on PC: the multiboot2 information)
 */
void kmain(uintptr_t boot_handoff);

#endif