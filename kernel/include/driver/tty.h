#ifndef _KERNEL_TTY_H_
#define _KERNEL_TTY_H_ 1

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <driver/screen.h>

/**
 * Write bytes to the screen and copy them to the platform's debug output.
 *
 * The bytes are UTF-8: a character may be split across calls, and malformed
 * sequences are drawn as U+FFFD. The screen is updated once per call, with
 * interrupts off so writers from interrupts and threads do not interleave.
 *
 * @param str   Bytes to write (UTF-8 text, not necessarily NUL-terminated)
 * @param n     Number of bytes
 * @return      n: every byte is taken
 */
size_t tty_write(const void *str, size_t n);

/**
 * Clear the screen and reset the UTF-8 decoder. Called once at boot, before
 * the first tty_write.
 */
void tty_init(void);

#endif