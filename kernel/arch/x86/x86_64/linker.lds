#include <asm/memory.h>

ENTRY(_start)
OUTPUT_FORMAT(elf64-x86-64)

physical = 1M;
offset = KERNEL_VIRTUAL_ADDRESS;
virtual = offset + physical;

/* One segment per kind of access (the flags are Unix permission bits: 4 R, 2 W, 1 X), so no
   segment is writable and executable. GRUB ignores the flags and boot.S maps the whole image
   with 2 MiB RWX pages, so nothing enforces them yet. */
PHDRS
{
	rodata PT_LOAD FLAGS(4);
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
}

SECTIONS
{
	. = virtual;
 
	_kernel_start = .;

	.rodata ALIGN(4K) : AT(ADDR(.rodata) - offset)
	{
		*(.multiboot)
		*(.rodata)
		*(.rodata*)
		*(.eh_frame)
	} :rodata

	.text ALIGN(4K) : AT(ADDR(.text) - offset)
	{
		*(.text)
		*(.text*)
	} :text
 
	.data ALIGN(4K) : AT(ADDR(.data) - offset)
	{
		*(.data)
	} :data
 
	.bss ALIGN(4K) : AT(ADDR(.bss) - offset)
	{
		*(COMMON)
		*(.bss)
	}
	_bss = .;
	
	_kernel_physical_end = . + 0x1000 - offset;
}