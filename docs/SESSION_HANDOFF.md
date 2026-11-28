# Session Handoff — MadeInHeavenOS

Where the project is going (end goal, phases, the POSIX/libc strategy, repository layout target):
see [`ROADMAP.md`](ROADMAP.md). This file describes where it is now.

## Current state

Working x86-64 PC kernel with:

- Docker generic → custom MiHOS cross-toolchain pipeline (build only runs inside the Docker image)
- Companion repositories in the GitHub organization `MiH-Operating-System` (2026-11-14):
  `gcc` and `binutils` (the `x86_64-mihos` target on branches `mihos-16`, GCC 16.2.0, and
  `mihos-2.47`, binutils 2.47: each a release tarball import plus the target patch;
  `compilers/cross/Dockerfile` clones them as `mihos-gcc`/`mihos-binutils`) and `mlibc` (a fork of managarm/mlibc for phase D's sysdeps).
  This repository stays under `caioaletroca`.
- mlibc is a git submodule at `mlibc/` (2026-11-15), user space's only libc since the cut
  (D10d, 2026-11-17), a component next to `kernel/`, `libk/` (was `libc/`; builds only the
  kernel's `libk.a`, the old libc's user side kept there unbuilt) and `user/`, inside the
  repository because the build container mounts only this repository. The fork's `master`
  follows managarm (`upstream` remote); our sysdeps go on `mihos` (`branch = mihos` in
  `.gitmodules`). A fresh clone needs `--recursive` (or `git submodule update --init`), and the
  submodule then sits on a bare commit: `git checkout mihos` inside it before committing there.
  A change is two commits: one in `mlibc/` (pushed to the fork), then the new pointer here.
  Submodule settings on Windows: `core.autocrlf false` (its scripts run in the Linux
  container) and `core.symlinks true` (each port's `include/abi-bits/*.h` are symlinks into
  `abis/`; without it git writes them as text files holding the path). Real symlinks need
  Windows Developer Mode; the container follows them through the mount. After turning
  `core.symlinks` on in a clone that has the text files, `git checkout -- sysdeps` rewrites them.
- GRUB/Multiboot2 boot, higher-half kernel
- Physical memory map, zones, buddy allocator, early boot allocator
- `kmalloc`/`kfree` on slab size classes (16–1024 B) with buddy pages above that
- 4 KiB page map/unmap/translate behind an arch-neutral MMU contract
- Per-process address spaces: private user half, shared kernel half (`address_space_t`)
- Ring-3 GDT segments and a loaded TSS (RSP0 + IST stacks); identity map removed after boot
- User-mode threads preempted by the timer; `int 0x80` syscalls `write`, `read`, `close`, `exit`,
  `brk`, `spawn` and `wait` with user pointer validation
- Programs start with `argc`/`argv`/`envp` on a System V initial stack; parents spawn children
  (programs found by path in the initramfs) and wait for one or any of them with a POSIX
  wait status
- User heap after the ELF image (`brk`), a user stack that grows on demand up to 8 MiB,
  anonymous `mmap`/`munmap`/`mprotect` (regions mapped as touched, between the heap and the
  stack)
- Processes (`process_t`) owning their address space and fd table, waitable, refcounted; faults in
  ring 3 kill the process with 128 + signal instead of panicking
- Open files (`file_t` + `file_ops_t`), `/dev/console` behind fds 0–2
- **VFS**: `vfs_node_t` per file or directory, path lookup (`.`, `..`, repeated `/`), the
  initrd (one ustar archive GRUB loads as the `initrd` module) mounted as `/` as a tree of nodes;
  `open`/`lseek` on files, `getdents` on directories, `stat`/`fstat`; mounts, with devfs
  mounted at `/dev` with `/dev/null`, `/dev/zero` and `/dev/console`; `ioctl` (`TIOCGWINSZ`);
  a **current directory** per process (relative paths, `chdir`, `getcwd`, inherited at spawn)
- **ELF64 loader**: user programs built separately (`user/`), validated and mapped by `elf_load`
- **The root on a disk or the initrd**: the kernel command line's leading words are the
  kernel's (`root=hdb1`, `selftests`), the rest is init's (see "The root file system"). `root=` mounts the ext2 on that block
  device as `/` (failing → a panic listing the block devices); without it the initrd is `/`.
  Two boots from the CD: "live" (the initrd) and "from disk" (`part.img`'s partition 1, the
  installed system, no initrd loaded); `./run-tests.sh` runs the tests in both
- **`/sbin/init` as pid 1**: the only program the kernel starts (the kernel command line, after
  the kernel's words, is its arguments); `once <command>` (the test entries) runs it and halts the system through `reboot`,
  `respawn <command>` (the shell entry) restarts it forever, printing `/etc/issue` before each
  start (getty's greeting; `user/etc/` is installed into the sysroot's `etc/`). Init never exits (the kernel panics)
- **User test programs** in `user/tests/` (`hello`, `stdio`, `brk`, `malloc`, `abort`,
  `stdin`, `args`, `spawn`, `printf`, `reboot`, `cxx`, `files`, `dirs`, `stat`, `tty`, `devices`, `ioctl`, `disks`, `ext2`, `cwd`, `dup`, `pipe`, `shell`, `fork`, `exec`, `cow`, `stack`, `signal`, `sigaction`, `groups`, `terminal`, `stop`, `termios`, `editing`, `history`, `string`, `vectors`, `time`, `calendar`, `streams`, `memory`, `interrupts`, `concurrent`, `tls`, `futex`, `threads`, `cxx_threads`; `mlibc_hello` from `user/mlibc/`, on mlibc; `stdin_interactive` from a second GRUB entry), run by `/usr/tests/run`
- **A shell** (`/bin/sh`, third GRUB entry): builtins `cd`/`exit`/`fg`/`help`/`history`/`jobs`/`pwd`, the
  directory in the prompt (`mihos:/mnt>`), a ring-buffer
  history with `!!`/`!n`/`!-n`, quotes and `\` escapes, `$?`/`$$`/`$NAME`, `PATH` search,
  pipelines of programs (`a | b | c`); `/bin/cat` (files, stdin, `-`);
  `/bin/echo` as the first command; `/bin/ls` (`-a`, several paths, `/` after directories,
  `.` without arguments); `/bin/date` (`-u`, `+FORMAT`)
- **uapi headers** (`<mihos/syscall.h>`, `<mihos/errno.h>`, `<mihos/signal.h>`, `<mihos/fcntl.h>`,
  `<mihos/dirent.h>`, `<mihos/stat.h>`): the only kernel
  headers installed into the sysroot
- **Own libc**: `libk.a` (kernel) and `libc.a` + `crt0.o` (user) from one tree; inline-asm syscall
  layer, `errno`, `write`/`read`/`close`/`_exit`/`brk`/`sbrk`, `exit`/`abort`; buffered stdio over
  fds with `printf`, `fgetc`/`fgets`/`ungetc`; `malloc`/`free`/`calloc`/`realloc` on `sbrk`;
  `atexit`; `open` (with a mode)/`creat`/`lseek`/`unlink`, `mkdir`/`rmdir`, `chdir`/`getcwd`, `dup`/`dup2`, `pipe`, `opendir`/`readdir`/`rewinddir`/`closedir`; a freestanding C++
  runtime (global constructors and destructors, `operator new`)
- **Disks:** a block layer (`block_read`/`block_write` with range checks, `block_flush`) and an
  ATA PIO driver (IRQ-driven: a command sleeps until the drive's IRQ 14/15, one command per
  channel; 28-bit LBA, reads, writes and cache flushes) finding `hda`…`hdd`; an ext2 test disk (`disk.img`) attached in the emulators;
  MBR primary partitions as block devices of their own (`hdb1`, a second test disk `part.img`
  whose partition 1 holds the installed system, an ext2 of the initrd's tree);
  each disk and partition as a block device in `/dev` (`/dev/hda`, `S_IFBLK`, seekable, read and written at
  byte offsets through `block_read_bytes`/`block_write_bytes`); a **block cache** (`block_cache_get`/`block_cache_put`: 64
  leased 4 KiB buffers, hash lookup, LRU eviction, write-back of dirty buffers on eviction and
  `block_cache_sync`, run at halt) under every disk read
- **ext2:** the first ext2 disk mounted on `/mnt` at boot; directories, file reads
  through direct and indirect blocks (holes read as zeros), real modes, times and link counts;
  one cached node per inode, freed after the last reference; files written anywhere: holes
  filled and files grown through a block allocator (bitmaps, free counts, new indirect
  tables), truncated, and created (`O_CREAT`: an inode allocator, names added to
  directories), deleted (`unlink`, freed at the last close), appended to (`O_APPEND`),
  directories made and removed (`mkdir`/`rmdir`), checked by `e2fsck` after every `./run-tests.sh`
- Intrusive `list.h` and an hlist `hashtable.h` (multiplicative `hash_64`) shared by kernel and libc
- PIC/PIT timer at 100 Hz, generic IRQ registration layer; a wall clock from the CMOS RTC and a
  monotonic clock, both advanced by the timer
- **Preemptive** round-robin scheduler (timer-driven), voluntary yield via software interrupt
- Dynamic kernel threads (`thread_create`), idle thread, reaper for exited threads
- Blocking primitives: wait queues (also with a timeout), `thread_sleep`, semaphores, mutexes
- `spinlock_t` (IRQs off + misuse checks on one CPU) and scope guards (`guard()`/`scoped_guard()`
  in `cleanup.h`); sleeping with a lock held goes through `wait_queue_sleep_locked`
- Generic input events; PS/2 scancode set 2 decoder feeding the console thread
- Console: US and ABNT2 keymaps with dead keys, line discipline, blocking `console_read()`
- UTF-8 tty drawing CP437 glyphs on VGA text mode with a hardware cursor; `kprintf` is atomic per call
- Kernel split into generic code, arch contracts and platform contracts, enforced by the build
- Guard, hash table, MM, preemption, sync, libk, console, user-mode, VFS, block, partition, ext2 and ELF self-tests and the user test programs
  passing in Bochs (stdin_interactive by hand); keyboard verified in Bochs and QEMU

Latest commits:

```text
d5f477f test(interrupts): calibrate on tick edges and let the slack grow with the call
52dd16b docs(architecture): record the sigaction fixes and D10c's end in handoff
bb6439e fix(mlibc): take the fork's signal() and signal set fixes
7864ca9 test(sigaction): ask the kernel for EFAULT and restart the stdio writes
3aac3d9 fix(exec): mark the process exec'd before closing its close-on-exec fds
c313912 docs(architecture): record the mlibc calendar fixes and the exec race in handoff
7a420a9 fix(mlibc): take the fork's calendar fixes
9c272ef test(calendar): check C's fields and bytes, not a libc's layout choices
7fae839 docs(architecture): record the mlibc stream fixes in handoff
8f6c186 fix(mlibc): take the fork's stream fixes
e13a6b6 test(streams): accept either libc's flush of a filled setvbuf buffer
e0cfdd2 docs(architecture): record the mlibc stdio fixes in handoff
a5bb1e7 fix(mlibc): take the fork's ungetc and fread error fixes
e3c1299 docs(architecture): record the mlibc allocator fix and frigg's overflow debt in handoff
5fabcee fix(mlibc): take the fork's allocator fix for sizes that cannot be given
cf35b6b test(malloc): keep the huge-size blocks in a volatile
7e73d09 docs(architecture): record the D10c test rewrites and mlibc's side in handoff
757a721 test: replace malloc_abort with abort and take strerror's words from libc
0db2969 test(malloc): check what C and POSIX promise, not our heap layout
5551ad0 test(spawn): drop the check that file actions are ENOSYS
dff09fa test(stdio): accept any nonnegative fputs result
305a9aa test(printf): check %p by its value and drop unknown conversions
685b5a5 test(args): check that the strings are on the stack, not the vectors
91f24f3 test(brk): measure the initial break from the program's end
24fa213 docs(architecture): record D10c's first rewrites and what is left in handoff
45a7580 test(tls): change the thread pointer only in raw-call children
0dc6bf4 test(time): check EFAULT with raw calls and accept sleep's rounding
630bb4e test(stdin): read a write-only file stream, not stdout
f19e34d docs(architecture): record D10b as done in handoff
34d8217 build(mlibc): move to the reboot and sigaction fixes
472b964 docs(architecture): record D10 batch 3 and the mlibc run's findings in handoff
e79277e build(mlibc): move to the sysdeps for files, memory and time
a670fda build(user): link mlibc programs with -z separate-code
667ef0b docs(architecture): record D10 batch 2 and what the mlibc run shows in handoff
b9f300a build(mlibc): move to the sysdeps for posix_spawn, signals and the shell
8657ad9 test(shell): fit a static mlibc program in the binary pipe test
5f8f4d3 fix(abi): drop the old sa_flags values from signal.h
3564e9f docs(architecture): record D10 batch 1 and O_CLOEXEC in handoff
ae13082 build(mlibc): move to the sysdeps for init and the test runner
f4fa1f9 test(exec): check that O_CLOEXEC marks the fd at open
e405079 feat(sys): accept O_CLOEXEC in open
34318b5 docs(architecture): document D10a, the LIBC=mlibc test bed, in handoff
18c1474 build(user): build every program against mlibc with LIBC=mlibc
d5ff394 test: make the tests build on mlibc too
b35c9f8 build(disk): grow the root partition to 128 MiB
aa4c9fb docs(architecture): record the exit-time memory free in handoff
222a556 fix(sched): free a process's memory when it exits
b61ebda docs(build): add a bootstrap guide from a fresh clone
03bcd8f docs(architecture): document the mlibc port in handoff
5435a38 test: run a first program on mlibc
f3e58e2 build(user): link the programs in user/mlibc against mlibc
6949413 build(toolchain): drop nasm from the image
d838f24 build(mlibc): give the sysdeps the kernel's system call numbers
95d1c93 build(mlibc): build mlibc with meson beside our libc
2070a7a docs(architecture): document the mlibc submodule's place and settings in handoff
e7212a2 build: move the mlibc submodule to the repository root
d9a822e docs(architecture): document the mlibc submodule in handoff
988c6de build(libc): add the mlibc fork as a submodule
c91059f docs(architecture): document the GCC 16.2 toolchain in handoff
caf2b43 build(toolchain): move to GCC 16.2 and binutils 2.47
f673c9d test: run a real idiv in the sigaction divide test
fe5ef05 docs(architecture): document the Linux ABI values in handoff
e3a3516 test: cover the Linux ABI values
faa3937 feat(abi): move the kernel ABI to Linux's values for mlibc
b2bdfc4 build: track sysroot headers in dependency files
94ee529 build(toolchain): clone gcc and binutils from the MiH-Operating-System org
48326f2 test: cover the futex
ff53482 feat(sched): add futex wait and wake
bcaeccd test: cover the thread pointer
8a19003 feat(sched): add a thread pointer per thread for TLS
7794757 test: cover system calls with IRQs on
ecc9760 feat(x86): run system calls with IRQs on
9015f92 test: cover no-execute pages
4349faf feat(x86): turn on no-execute pages
1124288 test: cover mprotect
f1f79ef feat(mm): add mprotect
1b2ea0e test: cover mmap and munmap
5b97fe6 feat(mm): add anonymous mmap and munmap
732c0ef test: cover commands reading the rest of a script
f668978 fix(sh): read a script's stdin one byte at a time
621de25 fix(libc): give stderr's static entry its buffer size
b7356d5 test: cover setvbuf, setbuf and long printf
9f68fe2 feat(libc): add setvbuf and setbuf, and printf past 512 bytes
1351313 test: cover fread, fseek, ftell and rewind
083f057 feat(libc): add fread, fseek, ftell and rewind
cb209ff test: cover fopen, fdopen, fileno and fclose
6119001 feat(libc): add fopen, fdopen, fileno and fclose
f2b0396 test: cover clock and the CPU-time clock
583c611 feat(sys): add the process CPU-time clock and clock()
e7243a2 test: cover gmtime, timegm, strftime and date
891f1c1 feat(libc): add gmtime, timegm, strftime and a date program
98cd75a test: cover the ext2 timestamps
49cc3b0 feat(ext2): keep real atime, mtime and ctime
e0bb35f test: cover clock_gettime, nanosleep and sleep
058b30a feat(sys): add clock_gettime and nanosleep
20fee50 test: cover the clocks with a kernel self-test
b7e2f74 feat(driver): add a wall clock and a monotonic clock
fc766e3 docs(roadmap): plan packages on GitHub and reshape C7 as time and files
c23faed docs(architecture): document the saved vector registers in handoff
9229503 test: cover the vector registers across switches, fork, signals and exec
db4715b feat(sched): save the vector registers of user threads
c02889f docs(architecture): describe the grouped process_t in handoff
0d72a6a refactor(sched): group process_t fields by what they belong to
4e49c8f docs(architecture): document user libraries and line editing in handoff
bcd6df7 test: cover line editing, the history and memmove
827463a feat(sh): edit lines with arrows, Home, End and history
727f60b feat(lib): add a line editing library with history
1dc4458 feat(lib): add a typed ring buffer
b50c00e build(user): build user libraries from user/lib
6bdbf52 fix(libc): copy back to front when memmove moves bytes right
258e305 docs(architecture): document terminal settings and raw mode in handoff
e55e9d2 test: cover terminal settings and the keys with no character
6db44c9 feat(libc): add tcgetattr, tcsetattr and cfmakeraw
ab1761e feat(driver): add terminal settings with raw mode
4bc28a3 docs(architecture): document stops, background groups and jobs in handoff
eacd7f5 test: cover stopping, resuming and background groups
6da1b1a feat(sh): keep stopped pipelines as jobs, add fg and jobs
0f16f48 feat(driver): add Ctrl+Z and keep background groups off the terminal
dfd9e23 feat(sched): add stop signals and wait's options
d935ec9 docs(architecture): document the foreground group in handoff
9342cfa test: cover the foreground group and keyboard signals
9527412 feat(sh): run each pipeline in a foreground group of its own
2358a74 feat(init): start commands in a session owning the console
9e6ce65 feat(libc): add tcgetpgrp and tcsetpgrp
2c3f945 feat(driver): send keyboard signals to the foreground group
76a2ef3 docs(architecture): document process groups and sessions in handoff
6847548 test: cover process groups and sessions
8abce1f feat(libc): add setpgid, getpgid, getpgrp, setsid and getsid
b64432c feat(sched): add process groups and sessions
3c1c25d docs(sched): correct the stack parameters of the signal frame
0ccab48 docs(architecture): document the end of signals in handoff
15c9790 test: cover SIGPIPE, SIGCHLD and restartable system calls
6898f5f feat(sh): stay silent when SIGPIPE ends a program
7d1aed6 feat(sched): add SIGPIPE, SIGCHLD and restartable system calls
0c51e97 docs(architecture): document signal handlers in handoff
24adae0 test: cover signal handlers
5818cdf feat(sched): run signal handlers in user mode
745bb41 docs(architecture): document kill and default signal actions in handoff
ee2b951 test: cover kill and default signal actions
4e0820a feat(sched): add kill, default signal actions and interruptible sleep
b8635ad docs(architecture): document stack growth in handoff
3665006 test: cover stack growth
27c8fbb feat(mm): grow the user stack on demand
4bff018 docs(architecture): document copy-on-write in handoff
21554b6 test: cover copy-on-write
289f271 feat(mm): share pages at fork and copy them on write
9d2a99f docs(architecture): record a zombie's memory as debt
86b15f7 docs(architecture): document the shell on fork and exec in handoff
f959568 feat(sh): run commands with fork and exec
844ffdc docs(architecture): document exec and close-on-exec in handoff
18262db docs(sched): the fd table needs a lock only with threads
041ad76 test: cover exec and close-on-exec
fc28efb feat(libc): add execve, execv, execvp and fcntl
67812ad feat(sys): add exec and fcntl
1bb9126 feat(sched): add close-on-exec and replace a process's program
f7c83cb docs(architecture): document fork in handoff
a016097 test: cover fork
7e59598 feat(libc): add fork
efc559c feat(sys): add fork
5ed369e feat(sched): start a process from a copy of the caller's frame
37f5da9 feat(mm): copy an address space
3d1899f docs(arch): comment page_map
1f6b6d1 docs(sh): comment pipeline_run and builtin_run's result
487924e docs(architecture): document pipelines and cat in handoff
1666a7e test: run pipelines in the shell test
ba99a09 feat(sh): run pipelines
4b73a53 feat(cat): add cat
998c7e6 docs(architecture): document the non-interactive shell and its tests in handoff
9a39c17 test: check stdio's output order through a pipe
108d6c0 test: run the shell on scripts through pipes
88e0969 feat(sh): run non-interactively when stdin is not a terminal
6dbddcd docs(architecture): document pipes in handoff
c2419df test: cover pipes
9134062 feat(libc): add pipe and EPIPE
999fca3 feat(sys): add pipe
eee6bc0 feat(fs): add pipes
838474a feat(fs): add FIFO nodes
e290439 docs(architecture): document dup, the sys/ split and the phase C plan in handoff
30961f0 refactor(sys): move reboot into power.c, leaving the dispatch in syscall.c
c99bbec refactor(sys): split brk into memory.c
ab1acf7 refactor(sys): split the process calls into processes.c
4bd311f refactor(sys): split stat and fstat into stat.c
032be4d refactor(sys): split the directory calls into directories.c
3d795b2 refactor(sys): split the calls on open files into files.c
a375e80 refactor(sys): move the user-memory helpers into user_copy.c
3d3563e test: cover dup and dup2
932bdbf feat(libc): add dup and dup2
d07c7bf feat(sys): add dup and dup2
029e74f docs(architecture): document the current directory and cd in handoff
982ea85 feat(ls): list the current directory without arguments
2ad715b feat(sh): add cd and pwd, and show the directory in the prompt
30bab22 test: cover getcwd
6928dad feat(libc): add getcwd
f8d1646 feat(sys): add getcwd and ERANGE
074f662 feat(fs): rebuild the current directory's path
6817b91 test: cover chdir
4e70364 feat(libc): add chdir
5b5ff48 feat(sys): add chdir
3b21ff5 feat(fs): look up relative paths from the current directory
3c3bbba docs(architecture): document the root on the disk and the two test boots in handoff
162efc4 test: run the tests live and from the disk
7efed25 build(grub): boot the tests and the shell from the disk
3ec18da test: tell the user tests which file system / is
31ad553 test: run the kernel self-tests with the root on a disk too
ab936a9 fix(fs): refuse rmdir of a mount point
1700d79 feat(fs): skip the root's disk when mounting /mnt
3cc1a7b feat(fs): mount the root file system from root=
490752d feat(libc): add ENODEV
1c14483 refactor(fs): return the initrd's root instead of mounting it
dc1d6ca refactor(driver): open /dev/console apart from starting the console
65c5534 refactor(fs): mount devfs apart from creating it
378bbf3 feat(kernel): give leading name=value words of the command line to the kernel
197ec65 docs: document the build/<target>/ layout
83a8989 build: put every output under build/<target>/
81b3725 docs(architecture): document the root partition and the R2 decision in handoff
641a72b build: install the root file system on part.img's partition 1
9825e91 docs(roadmap): record the kernel shape, hardware targets and root-on-disk plan
a7d2936 docs(architecture): document MBR partitions and part.img in handoff
8b0d5f9 test(driver): check MBR partitions against part.img
c92a64c feat(driver): register MBR partitions as block devices
187881b build: add a partition test disk, part.img
d869edd build: attach the ext2 test disk in run.bat
2335999 docs(architecture): document IRQ-driven ATA and the timed wait in handoff
4b83925 test(block): read the disk from two threads at once
f9ac69b feat(ata): sleep until the drive's IRQ instead of polling
6393245 fix(pic): unmask the cascade line for slave PIC IRQs
7f1487f test(sched): check timed waits expire and wake
a07b4e1 feat(sched): add a timed wait
c708ead test: make e2fsck part of every run-tests.sh run
cd60060 test: drop ext2's inode write-back test and ext2_inode_write
7d8dc17 test: drop the raw user-mode programs the libc tests cover
d0c8ac7 test: move the kernel-address EFAULT and hlt checks into user tests
cbd70d3 docs(architecture): document the full-disk test and W6's end in handoff
30d8da8 test: fill the disk
abc1c1c fix(fs): clear i_links_count when ext2 frees an inode
e8fad0d docs(architecture): document mkdir and rmdir in handoff
b53f81d test: cover mkdir and rmdir
21248bc feat(libc): add mkdir and rmdir
3073dfb feat(sys): add mkdir and rmdir
f3f0f77 feat(fs): mkdir and rmdir on ext2
9fe3ebd feat(fs): add mkdir and rmdir to the VFS
64d03d9 docs(architecture): document the fs/ext2/ layout in handoff
a10f718 refactor(fs): move what is left of ext2.c, mounting, into mount.c
fefae0f refactor(fs): split ext2's create, unlink and the release into namespace.c
e0ad82a refactor(fs): split ext2's file reads, writes and truncates into file_data.c
485bb19 refactor(fs): split ext2's directories into directory.c
ec5cff5 refactor(fs): split ext2's file block mapping into file_blocks.c
e9e9b36 refactor(fs): split ext2's inodes, nodes and the ops tables into inode.c
7343c9b refactor(fs): split ext2's block and inode allocation into allocation.c
1077e3d refactor(fs): split ext2's disk access into disk.c
418999d refactor(fs): move ext2 into fs/ext2/
38e0ee8 docs(architecture): document unlink and O_APPEND in handoff
7e9114f test: cover unlink and O_APPEND
98a12b0 feat(fs): add O_APPEND
2ccd035 feat(libc): add unlink
6f09911 feat(sys): add unlink
2136b65 feat(fs): unlink ext2 files
ec624fc feat(fs): add unlink to the VFS
8312956 docs(architecture): document the inode allocator and creating files in handoff
812e84c test: cover creating files
301e8c9 feat(libc): read open's mode and add creat
20896e9 feat(fs): create ext2 files
d4b8431 feat(fs): add create to the VFS and O_CREAT/O_EXCL
1ceb91f docs(architecture): document truncate in handoff
be350f9 test: cover truncate
d516063 feat(libc): add ftruncate and truncate
484ec54 feat(sys): add ftruncate and truncate
bc6e544 feat(fs): truncate ext2 files
8fb1dd9 feat(fs): add truncate to the VFS and O_TRUNC
856b1c7 docs(architecture): document halt hooks and ext2's s_state in handoff
35df6cc test(fs): cover ext2's s_state
782c837 feat(fs): mark ext2 volumes not clean while mounted writable
cf8373c feat(sys): add halt hooks
56e5bf3 docs(architecture): document ext2 allocation and fsck-test.sh in handoff
230fc2a build: make fsck-test.sh executable
5ba9c1c test: run e2fsck on a disk the tests wrote
4496112 test(fs): cover ext2 allocation
6bf5dba feat(fs): grow ext2 files
743813a build: add files for the tests to grow to the test disk
2bf9e6d feat(libc): add EFBIG
0284433 feat(fs): allocate and free ext2 blocks
18913d0 feat(fs): check ext2 groups fit their bitmaps
8412aa3 refactor(fs): order ext2.c bottom-up, in sections
04b28bd docs(architecture): document ext2 inode write-back in handoff
2778f7d test(fs): cover ext2 inode write-back
38d3cf4 feat(fs): write ext2 inodes back
998eef0 refactor(fs): find ext2 inodes with ext2_inode_byte
f1a5f12 docs(architecture): document ext2 overwrites in handoff
d6b1056 test(fs): cover ext2 overwrites
8d74a1f feat(fs): overwrite ext2 file data
98a7a77 feat(fs): give ext2 nodes a lock
1f35c29 docs(architecture): document writable block devices in handoff
5c2e489 test: cover writing /dev/<disk>
5ce0df4 fix(sys): count the bytes write returned
7a8b286 feat(driver): write block devices through /dev
b7579b6 feat(fs): write files through the VFS
376354c feat(driver): add block_write_bytes
cce9373 feat(libc): add ENOSPC
ac37841 docs(architecture): document the cache's write-back in handoff
35bde4a test(block): cover dirty buffers, write-back and sync
299dc4c feat(sys): sync the block cache at halt
a8c63af feat(driver): add block_cache_sync
63996e2 feat(driver): write dirty cache buffers back on eviction
7862149 refactor(driver): rename the cache's fill_lock to data_lock
c378688 docs(architecture): document ATA writes and the writing plan in handoff
a6f8068 test(block): cover writes and flushes
f5dd637 feat(platform): write and flush ATA disks
568f6e1 refactor(platform): share the ATA command setup
53bf336 feat(driver): add block_write and block_flush
46c823b docs(architecture): add naming rules and the new names to handoff
14ba902 refactor(fs): rename ext2's internals plainly
91ea15a refactor(fs): name mount fields and node links plainly
0635a36 refactor(driver): rename bcache to block_cache
f7734af docs(architecture): document ext2 in handoff
5060b51 test: cover ext2
beb4b3b feat(fs): mount the first ext2 disk at /mnt
9d8ebf1 feat(fs): read ext2 files
1928bba feat(fs): list and look up ext2 directories
8219ac0 feat(fs): add ext2 inodes and the node cache
e08c80d feat(fs): read the ext2 superblock and group descriptors
29a49d4 build: keep the test disk's files byte-exact in git
fb49d44 build: add /mnt and a richer ext2 test disk
89c64df refactor(libc): name list and hlist operations consistently
e9d610b test: cover the hash table and the block cache
ec8c250 refactor(driver): read block devices through the cache
878b25a feat(driver): add the block cache
d279f2f fix(sched): declare mutex_lock before the mutex guard uses it
d9afb83 feat(libc): add list_move_after
0ba5040 feat(libc): replace the hash table with hlist and a multiplicative hash
d452e51 docs(architecture): document block device nodes in handoff
3bce5df test: cover block devices
beb1f9d feat(libc): add S_IFBLK, S_ISBLK and DT_BLK
0ce32df feat(driver): register block devices in devfs
efb5943 feat(driver): read block devices at byte offsets
ff81743 feat(fs): add block device nodes
97fb16c docs(architecture): document the block layer and the ATA driver in handoff
c66eb53 test(block): add a block self-test on the test disk
996ab12 feat(platform): add an ATA PIO disk driver
9acb8ee feat(driver): add the block layer
383d442 build: add an ext2 test disk
839d667 docs(architecture): document ioctl and the end of /dev in handoff
0e16d70 test: cover ioctl and the terminal check in isatty
4237875 feat(libc): add ioctl and ask the terminal in isatty
abd2fc3 feat(driver): answer TIOCGWINSZ on the console
2911485 feat(sys): add ioctl
80d890b docs(architecture): document /dev/console in handoff
ebca23e test(user): cover /dev/console
6646fd1 refactor(fs): drop fstat's node-less special case
37bcb4c feat(driver): open the console through /dev/console
67c3e1c docs(architecture): document character devices, null and zero in handoff
6f880fe test: cover character devices
e969784 feat(libc): add DT_CHR and sys/sysmacros.h
bff3748 feat(driver): add /dev/null and /dev/zero
7cc9d4e feat(fs): register devices in devfs
a190f82 feat(fs): add character device nodes
360cc70 refactor(fs): put a file's node in file_put
46f8010 docs(architecture): document mounts and devfs in handoff
ec25f8b test: cover mounts and devfs
6e91058 feat(fs): add devfs, mounted at /dev
e56c63c build(grub): add an empty dev/ to the initrd as a mount point
7e440ce feat(fs): mount file systems on directories
c8e3fc9 docs(architecture): document isatty and stdout's buffering in handoff
59f8345 test(user): cover isatty and stdout's buffering decision
dcba28d feat(ls): list files given as arguments
95b7fee feat(libc): line-buffer stdout only on a terminal
053b6c3 feat(libc): add isatty
7445614 docs(architecture): document stat and fstat in handoff
2054c10 test(user): cover stat and fstat
819610f feat(libc): add stat and fstat
e68b9cf test(fs): cover stat in the VFS self-test
2eb1660 feat(fs): add stat and fstat
7db0e29 refactor(sys): copy user paths in one helper
c1e1b10 docs(architecture): document the self-listing test runner in handoff
d9d7384 refactor(test): find the tests with readdir
8e96296 docs(architecture): document ls and strerror in handoff
ef5edda feat(ls): add ls
637130b feat(libc): define EXIT_SUCCESS and EXIT_FAILURE in stdlib.h
65b1c4a feat(libc): add strerror
8346705 docs(architecture): document readdir, getdents and dirent in handoff
4dc2f6d test(user): cover opendir, readdir and getdents
5c9bb1a feat(libc): add opendir, readdir, rewinddir, closedir and getdents
11f981e test(fs): cover readdir and getdents in the VFS self-test
cb2437e feat(fs): list directories with getdents and O_DIRECTORY
d784a00 docs(architecture): document open, lseek and file positions in handoff
eb29388 test(user): cover open, read, lseek and close on files
dba75da feat(libc): add open and lseek
9f7697b feat(fs): open files through the VFS and seek in them
a1945bd feat(sched): add a mutex guard
f14129e docs(architecture): document the VFS core and the initrd tree in handoff
e0f666d test(user): spawn of a directory, a file with '/' and a relative path
654ab46 feat(fs): mount the initrd as a VFS tree and find programs by path
f899388 feat(fs): add the VFS core
6c28da3 docs(architecture): document the initramfs in handoff
2dbb6a3 feat(exec): load programs from an initramfs
b4e3e2a feat(fs): add an initrd reader for ustar archives
ac14f64 feat(libc): add strnlen
68d6605 docs(libc): document atexit in stdlib.h
1de9855 docs(architecture): document the C++ runtime and the end of phase A in handoff
d2df97b test(user): add a C++ runtime test
5447b68 feat(libc): add the freestanding C++ runtime
cc2901a feat(libc): run global constructors and exit handlers
87d9b30 fix(libc): make stdbool.h and unistd.h usable from C++
7beaa43 build: compile C++ for user space and collect constructor arrays
3deb87f refactor(mm): keep mmap's private helpers out of its header
a5d8aa7 docs(architecture): document the shell tokenizer and expansions in handoff
a85b547 feat(sh): expand !!, !n and !-n from the history
089736d refactor(sh): check a variable name's first character once
df44eb9 feat(sh): split commands with a quote-aware tokenizer and expand $
a02dc21 test: add run-tests.sh, a headless QEMU test run
f2b6c0c docs(architecture): document power off, the debug console and getpid in handoff
554cb4f test(user): cover getpid, getppid and adoption by init
1fbb87a feat(sys): add getpid and getppid
e73d622 feat(platform): mirror console output to the 0xE9 debug port
418c311 feat(platform): power off Bochs and QEMU on halt
5109905 fix(arch): use the operand's width in the port I/O helpers
330c95d docs(architecture): document orphans going to init in handoff
12789bb feat(sched): hand orphans to init
9cb20ad build(grub): show the boot menu for 5 seconds
1f04740 docs(architecture): document reboot and init's once and respawn modes in handoff
ae1ee7b test(user): add the reboot permission test
cc2bae7 feat(init): add once and respawn modes; init never exits
509a9a8 feat(libc): add reboot
2b13247 feat(sys): add SYS_REBOOT, allowed only for init
6cbe22d docs(architecture): document wait for any child and the quiet tests in handoff
1d20f15 test(user): cover wait and waitpid(-1) in the spawn test
d42b444 refactor(test): print only failures and one line per passing test
965ce0f feat(libc): add wait
1bc19f3 feat(sys): wait for any child with pid -1
a2a78d1 docs(architecture): document the printf test and the hh/h fix in handoff
937a1e8 test(user): add a printf test for vsnprintf
5a71556 fix(libc): narrow hh and h arguments in vsnprintf
7a8759b docs(architecture): document the shell, the new vsnprintf and the ISR fix in handoff
6d65c61 feat(sh): add a shell with builtins, history and PATH search, and echo
12e3d59 feat(libc): rewrite vsnprintf with C99 semantics and add snprintf
3f99584 feat(libc): add strspn, strcspn, strpbrk, strchr, strncmp, strtok, strdup, getenv
d05aa8a fix(arch): align the stack for C in interrupts and keep SSE out of the kernel
ed27d4a docs(architecture): document /sbin/init and the user-space test runner in handoff
ef89e4a feat(init): start /sbin/init as pid 1 and run the tests from user space
b9cb7ce docs(architecture): document the initial stack, spawn and wait in handoff
66134b6 feat(sys): add spawn and wait
122c426 feat(exec): pass argc, argv and envp on the initial stack
771202b docs(architecture): document stdio input and the stdin tests in handoff
8201ee2 test(user): add stdin tests, interactive ones in their own GRUB entry
a40d4c9 feat(libc): add stdio input (fgetc, fgets, ungetc, feof, clearerr)
d2c534e docs(architecture): document the user/ layout and the test runner in handoff
0884fb3 test(user): turn the stdio, brk and malloc checks into test programs
8f65e7c refactor(user): group programs by category and run them all as tests
b386b3d docs(architecture): document brk, the user heap and malloc in handoff
f429a19 feat(libc): add malloc, free, calloc and realloc
87bde28 feat(libc): add brk and sbrk
0fbb27a feat(sys): add the brk syscall with the heap after the ELF image
5cea546 feat(exec): map a 64 KiB user stack
82ae59a feat(mm): add address_space_unmap and roll back failed maps
b1f3b43 docs(architecture): record the stdio ordering test in handoff
0031357 feat(libc): add ferror
f7e1942 feat(libc): add buffered stdio over file descriptors
02e12fd feat(libc): build libc.a for user programs with syscall wrappers
1d3b986 feat(libc): add strlcpy and strcmp, terminate strcpy
cd7b843 refactor(driver): protect the console ring with a spinlock
8f5f1d8 refactor(sched): put semaphores, mutexes and thread lists on spinlocks
```

## Architecture

### Layers

```text
libc/                             # libk.a (kernel) + libc.a + crt0.o (user); see "Userland libc"
user/                             # user.ld, include/ (test.h), bin/ sbin/ tests/<program>/
grub/                             # grub.cfg + ISO build (kernel + initrd.tar)
kernel/
├── include/                      # GENERIC: no asm, no x86, no PC
│   ├── arch/                     # contract every arch implements
│   │   ├── arch.h                #   arch_init()
│   │   ├── context.h             #   arch_thread_context_init(), arch_yield()
│   │   ├── irq.h                 #   irq_register(irq, handler)
│   │   └── mmu.h                 #   arch_mmu_init/kernel_root/map/unmap/translate,
│   │                             #   arch_mmu_root_create/destroy/activate, MMU_* flags
│   ├── platform/platform.h       # contract every board implements
│   ├── boot_info.h               # protocol-independent boot data
│   ├── unicode.h                 # codepoint_t
│   ├── driver/                   # input, keymap, console, tty, screen, timer
│   ├── cleanup.h                 # guard() / scoped_guard() mechanism
│   ├── exec/                     # elf.h (ELF64 format), exec.h
│   └── sched/ mm/ fs/ ...        # sched/spinlock.h: spinlock_t + irq/spinlock guards
├── arch/x86/
│   ├── include/asm/              # PUBLIC arch interface: irq_flags.h cpu.h memory.h elf.h
│   ├── common/include/x86/       # PRIVATE: cpu gdt idt io isr paging tss vectors exceptions
│   └── x86_64/                   # boot, ISR stubs, gdt64.S, tss.c, arch.c, context.c, isr.c, paging.c
├── platform/pc/                  # pic, pit, ps2, keyboard, vga, screen (CP437), multiboot2, ata, platform.c
├── sched/ mm/ driver/ sys/ fs/ exec/ selftest/
├── init.c                        # init_start: starts /sbin/init (pid 1), panics if it exits
├── kernel_args.c                 # the command line's kernel words (root=, selftests, quiet, loglevel=), a table of parameters
├── logger.c                      # log levels: log_error … log_debug, the console's cutoff
└── kmain.c
```

### Build order

```text
headers (kernel uapi → sysroot) → libc (libk.a, libc.a, crt0.o) → kernel → user → grub (ISO)
```

The kernel includes its uapi headers through `-Iinclude/uapi`; `install-headers` copies only
`include/uapi/`, so user code and libc see `<mihos/...>` and never kernel internals. Kernel code uses
`CFLAGS` (`ARCH_CFLAGS`: `-mcmodel=kernel -mno-red-zone -mgeneral-regs-only`: no SSE/x87 in the
kernel, so the vector registers always hold the last user thread's values and are saved only
when threads switch: see "Vector registers"); ring-3 code (libc.a, `user/`) uses
`USER_CFLAGS` from `common.mk` (freestanding, no PIE, small code model, no unwind tables).
C++ (`.cpp` in programs and in `libc/cxx/`) is compiled with `$(CXX)` and `USER_CXXFLAGS`: the
same shared `USER_COMMON_FLAGS` plus `-std=gnu++20 -fno-exceptions -fno-rtti
-fno-threadsafe-statics` (no unwinder, no typeinfo, no `__cxa_guard_*`). Programs still link with
`gcc -nostdlib`.

### Include rules (enforced in `kernel/Makefile`)

| Code in | Can include |
|---|---|
| every directory | `include/` and `<asm/...>` |
| `arch/` and `platform/` only | additionally `<x86/...>` |

A generic file including `<x86/...>` fails to compile. Inline asm must not appear outside `arch/`.
Platform-private headers (`pic.h`, `vga.h`, `ps2.h`, `keyboard.h`, `multiboot2.h`) are quote-included
from the same directory.

### Naming

1. **Standards keep their names:** on-disk formats (ext2's `s_*`/`i_*`/`bg_*` fields, `rec_len`,
   `EXT2_FT_*`, `EXT2_MAGIC`, `EXT2_GOOD_OLD_REV`), the POSIX/ABI vocabulary (`ino`, `dev`,
   `rdev`, `mode`, `nlink`, `st_*`, `d_*`, `O_*`, errno names, `getdents`), and the usual OS words
   (`vfs`, `inode`, `superblock`, `mount`, `sector`, `block`). The spec and the man pages use
   the same words as the code.
2. **Our own names:** a module prefix (`ext2_`, `block_`, `block_cache_`, `vfs_`, `devfs_`,
   `initrd_`, `list_`/`hlist_`) and plain words after it; no abbreviation that is not in rule 1's
   vocabulary (`ext2_file_block`, not `bmap`; `ext2_volume_t`, not `ext2_fs_t`).
3. **Reference verbs, one meaning each:** `get` (a new reference), `put` (drop mine; the last one
   frees), `tryget` (a reference only if it is still alive), `release` (the callback after the
   last put), `free` (destroy, no counting). A function returning something "with a reference"
   hands its put to the caller.
4. **Intrusive links end in `_link`** (`child_link`, `device_link`, `lru_link`, `hash_link`,
   `cache_link`); list heads and tables are plural nouns (`children`, `nodes`). The embedded
   `vfs_node_t` in a file system's node struct is `base` (`n->base.size`).
5. **Lock fields name what they protect** (`position_lock`, `data_lock`; a plain `lock` guards
   the struct it is in).

### Arch contract (what a new arch must provide)

| Piece | x86_64 implementation |
|---|---|
| Entry → `kmain(uintptr_t boot_handoff)` | `boot.S`, `boot64.S` (passes Multiboot2 address in `%rdi`) |
| Linker script defining `_kernel_physical_end` | `x86_64/linker.lds` |
| `<asm/memory.h>`: `PAGE_SIZE`, `KERNEL_VIRTUAL_ADDRESS`, `KERNEL_DIRECT_MAP_SIZE`, `KERNEL_SELFTEST_VIRTUAL_BASE`, `KERNEL_STACK_AREA_BASE`, `USER_BASE`, `USER_STACK_TOP`, `USER_TOP` | `arch/x86/include/asm/memory.h` |
| `<asm/irq_flags.h>`: `irq_save/restore/enable/disable/enabled`, `irq_flags_t` | inline `pushfq/cli/sti` |
| `<asm/cpu.h>`: `cpu_idle/cpu_halt/cpu_breakpoint` | inline `hlt`, Bochs magic breakpoint |
| `<asm/elf.h>`: `ELF_MACHINE` (the ELF `e_machine` this arch runs) | `62` (`EM_X86_64`) |
| `arch_init()` | `arch.c`: TSS, IDT, exceptions, page fault handler, yield vector |
| `arch_thread_context_init()`, `arch_yield()` | `context.c` + `thread_entry.S` trampoline |
| `irq_register()` + dispatch to `scheduler_on_interrupt()` | `isr.c` |
| `arch_mmu_*` (incl. root create/destroy/activate) | `paging.c` (`struct mmu_root { top, top_physical }`) |
| Toolchain flags | `config/<ARCH>.mk` (`ARCH_CFLAGS`) |

### Platform contract

`platform_boot_info_init(handoff, info)`, `platform_init()`, `platform_timer_init(hz)` (returns
the real tick length in ns), `platform_date_read(date)` (the battery-backed clock, UTC),
`platform_irq_enable(irq)`, `platform_irq_eoi(irq)`, `platform_debug_write(s, n)`,
`platform_power_off()` (returns if it could not), plus a `screen` backend.

- **PC power off** (`platform/pc/power.c`): `SLP_EN` with sleep type 0 (S5) to the ACPI PM1a
  control register of both QEMU machines (`q35`: `0x604`; `pc`, the default: `0xB004`, where
  SeaBIOS puts the PM base), then `"Shutdown"` to Bochs's port `0x8900`. Real hardware needs the
  register from the ACPI tables (FADT): not yet, so it returns and the CPU halts.
- **Debug console** (`platform/pc/debugcon.c`): `platform_debug_write` copies bytes to port
  `0xE9`, which Bochs (`port_e9_hack: enabled=1`) and QEMU (`-debugcon`) send to the host.

### Boot sequence (`kmain`)

```text
tty_init → platform_boot_info_init → kernel_args_parse [root=, selftests, quiet/loglevel=; init's words]
→ logger_set_console_level [before the first message] → arch_init [TSS first]
→ input_init → platform_init (PIC, PS/2, keyboard IRQ, ATA disks)
→ mm_init(&boot_info) [mmap_init + kmalloc_init + arch_mmu_init]
→ devfs_init [its root, not mounted yet: devices can register] → mem_devices_init [/dev/null, /dev/zero]
→ scheduler_init [idle thread]
→ threads_init [reaper] → console_init(&keymap_abnt2) [registers /dev/console, console thread]
→ block_cache_init [64 buffers] → timer_init(TIMER_FREQUENCY_HZ) → clock_init [reads the RTC]
→ irq_enable
→ partition_init [hdb1…: reads each disk's MBR, so after irq_enable]
→ block_devfs_init [/dev/hda…, /dev/hdb1…: the disks platform_init found and their partitions]
→ root_init [/: ext2 on root=, or the initrd; a disk needs irq_enable, so here] → devfs_mount [/dev]
→ console_open [/dev/console: init's fds 0-2] → ext2_init(root_device) [first other ext2 disk on /mnt]
→ selftests_run(root_device), only with selftests on the command line (GRUB's test entries):
  kernel_args_selftest → clock_selftest → guard_selftest → hashtable_selftest → mm_selftest
  → scheduler_selftest [+ sync tests] → libk_selftest → console_selftest → user_selftest
  → vfs_selftest(root_device)
  → block_selftest → partition_selftest → ext2_selftest(root_device) → elf_selftest
→ init_start(init_args) [starts /sbin/init, waits; init exiting = panic; init halts via SYS_REBOOT]
```

## Memory management

```text
boot_info regions ──▶ mmap_init ──▶ zones (one buddy system each) ──▶ frame_alloc/free (physaddr_t)
                        │                                                  │
                        └─ boot_alloc: zone_t, frame_t[], bitmaps          ├─▶ slab caches ─▶ kmalloc ≤ 1024 B
                           (sealed by kmalloc_init)                        └─▶ kmalloc > 1024 B (2^order pages)
```

- **Physical layout:** `[kernel image][boot modules][boot metadata][usable memory …]`. The boot
  metadata reservation is computed from the memory map (`mmap_metadata_size`), not a fixed size. Only
  memory inside `KERNEL_DIRECT_MAP_SIZE` (1 GiB) is handed to zones.
- **Boot modules:** GRUB puts modules right after the kernel, in memory the firmware map reports as
  available. `mmap_init` places the metadata after the kernel *and* every module (`image_end`), and
  everything below `usable_start` stays reserved, so modules are never handed out as free frames.
  A module ending above the direct map panics (`phys_to_kern` could not reach it). Today there is
  one module, the initrd.
- **Bootstrap:** zones start fully allocated (`refs = 1`); `mmap_release_regions` frees every frame
  to build the free lists.
- **Boot allocator** (`mm/boot_alloc.c`): zeroed, permanent bump allocations for allocator metadata.
  `boot_alloc_seal()` (called by `kmalloc_init`) makes later use panic.
- **Frame API:** `frame_alloc/frame_free` take and return `physaddr_t` (0 = failure; frame 0 is never
  in a zone). `frame_lookup(phys)` returns the `frame_t`, which records `order` (head of a page
  allocation) and `slab` (owning slab page).
- **Slab:** one-page slabs with the `slab_t` header at offset 0 of its own page; objects start at
  `cache->offset`. Owner lookup is O(1) through `frame_lookup(...)->slab`. Double frees are detected.
- **kmalloc:** classes 16, 32, …, 1024 B (16-byte aligned); larger sizes use whole buddy blocks
  (page aligned). `kfree` tries `slab_free` first, then frees the page block by its recorded order.
  Slab objects are never page aligned, page allocations always are.
- Address helpers: `phys_to_kern()` / `kern_to_phys()` (direct map at `KERNEL_VIRTUAL_ADDRESS`).
- **Locking:** `kmalloc/kfree/kzalloc` and `frame_alloc/frame_free` run under `irq_save`, so they are
  preemption-safe and callable from IRQ handlers (single CPU).
- **Zones:** `mmap_split_region` cuts every available region into power-of-two zones (largest first,
  remainders under 16 frames are dropped). `frame_alloc` tries zones newest-first, i.e. the small
  zones at the top of RAM. The buddy bitmap holds one bit per pair (XOR of both halves' free state).

### Virtual memory and address spaces

```text
L4[0..255]   user half    private per address space, pages counted (a fork shares them)
L4[256..511] kernel half  shared: arch_mmu_init gives every entry an L3 table at boot,
                          arch_mmu_root_create copies the 256 entries into each new root
```

- The boot identity map (`L4[0]`) is removed in `boot64_high`, after GDTR is reloaded with the GDT's
  virtual address (`gdt64_pointer_high`). Low physical memory is reachable only through the direct map.
- **User layout** (`<asm/memory.h>`): `USER_BASE` 4 MiB (page 0 stays unmapped for NULL),
  `USER_STACK_TOP` `0x00007FFFFFFFF000`, `USER_TOP` `0x0000800000000000` (canonical limit),
  `USER_STACK_MAX` 8 MiB.
  ```text
  USER_BASE  text | rodata | data+bss | heap (heap_start .. brk, grows up) ...
             ... regions (mmap, placed top-down) | USER_MAP_TOP | guard | stack (up to USER_STACK_MAX, mapped as touched) | USER_STACK_TOP
  ```
- `address_space_t` (`mm/address_space.c`): `root`, `heap_start`, `brk`; `create` (zeroed: no heap
  until `exec_load`), `map` (fresh zeroed frames, `MMU_USER` added; on failure unmaps what it mapped,
  so nothing stays), `unmap` (translate, unmap, `frame_free`; skips holes), `write`/`read`/`fill` (copy
  through the direct map, no activation needed), `activate` (NULL = kernel root), `destroy`.
  `write` is a program's write: the direct map ignores page protection, so it runs
  `arch_mmu_prepare_write` on each page first (read-only `-1`, shared pages copied). `fill` skips
  that, for the ELF loader writing `.text` into a space nothing runs in yet.
  **Ownership rule:** every frame in a user half is counted in `frame_t.refs` and freed with the last
  space mapping it, so kernel frames must never be mapped there. `heap_start`/`brk` and the
  regions have no lock (one thread per process, like the fd table).
- **Regions** (D1, `mmap`/`munmap`): `address_space_t.regions` is a list of `region_t`
  (`start`, `end`, `protection` as `PROT_*`), sorted by start, never overlapping: ranges
  reserved by `mmap`, whose pages are mapped only when touched. `address_space_reserve` places
  one top-down from `USER_MAP_TOP` (`USER_STACK_TOP - USER_STACK_MAX - PAGE_SIZE`, a guard page
  below the stack's reservation) into the highest gap above the heap's last page
  (`ALIGN_UP(brk)`); a hint is taken when it is aligned, inside that range and free;
  `MAP_FIXED` releases what is in the way first (`ENOMEM` outside the range, `EINVAL`
  unaligned). `address_space_release` trims a region's head or tail, removes it whole, or cuts
  its middle out (the second piece allocated before anything changes, so `ENOMEM` leaves all
  as it was), unmapping only the pages inside regions: the heap, the stack and the image are
  not regions, so `munmap` never touches them. `address_space_fault` maps a region's page on
  its first touch with the region's protection (`PROT_NONE`, or a write to a region without
  `PROT_WRITE`, is a `SIGSEGV`; `PROT_EXEC` means nothing until NX is on). `brk` refuses to
  grow over a region (`address_space_range_free`). `clone` copies the list (the pages are
  shared copy-on-write like any other), `destroy` frees it. System calls: `mmap`
  (`SYS_MMAP` 43, six arguments: the first call to use `r9`) and `munmap` (`SYS_MUNMAP` 44) in
  `sys/memory.c`; only `MAP_PRIVATE | MAP_ANONYMOUS` (and `MAP_FIXED`); a file or `MAP_SHARED`
  is `ENODEV`, an unknown flag or protection bit `EINVAL`. Linux's values in
  `<mihos/mman.h>`; libc `<sys/mman.h>` with `MAP_FAILED`. The `memory` test.
- **Protection changes** (D2, `mprotect`, `SYS_MPROTECT` 45): `address_space_protect` first
  checks that regions cover the whole range with no gap (`ENOMEM` otherwise, nothing
  changed; length 0 is 0, as POSIX says), then splits a region at each end of the range
  (`region_split`; both spare regions allocated first), sets the protection of every region
  inside, and changes each page already mapped through `arch_mmu_protect(root, page, flags)`
  (the arch contract's new call; pages not touched yet get it at their first fault). The x86
  entry keeps its frame and gets the flags from `mmu_flags_to_pte`, so NX (D3) will reach it
  unchanged. Two cases: **`PROT_NONE`** keeps the frame (the data survives NONE → RW) and
  drops the user bit, so any ring-3 access is a protection fault; the kernel reaches the page
  through the direct map, which ignores that bit, so `address_space_fault` refuses a mapped
  page in a `PROT_NONE` region too (`write(fd, guard_page, n)` is `EFAULT`, nothing leaks).
  **Writable on a shared frame** (`refs` > 1 after a fork) sets the copy-on-write bit, not
  `WRITE`: the first write copies, and the other process keeps its data. Regions never merge
  back. The `memory` test (a guard page, a region split in three, a shared page made writable
  after fork).
- **No-execute** (D3): `arch_mmu_init` asks `cpuid` (leaf `0x80000001`, EDX bit 20) and, when
  the CPU has NX, sets `EFER.NXE` (bit 11) before any user page exists; `mmu_flags_to_pte`
  then gives every page mapped without `MMU_EXEC` `PAGE_TABLE_ENTRY_NO_EXECUTE` (bit 63). The
  flags were already right everywhere: ELF segments turn `PF_X` into `MMU_EXEC` (`user.ld`
  keeps text R+X, rodata R, data R+W apart), the stack and the heap map `MMU_WRITE` only,
  regions map `PROT_EXEC`, and copy-on-write and `arch_mmu_protect` keep bit 63. Only the
  program's text and `PROT_EXEC` mappings run; a fetch from any other page is a protection
  fault with the instruction-fetch bit (`exec protection violation` in the log), a `SIGSEGV`.
  Without NX the kernel prints `mmu: no NX support` and every page stays executable (bit 63
  would be a reserved-bit fault). `page_map` took its entry bits as `unsigned int`, which cut
  bit 63 off silently: the first bit above 31; it takes `uint64_t` now. `<x86/cpu.h>` has
  `cpuid`, `msr_read` and `msr_write`. The `memory` test (code on the stack, heap, `.data`
  and `.rodata` faults; a JIT page runs only while `PROT_EXEC`).
- **Faults that are not errors:** `address_space_fault(space, address, write)` makes a page ready as
  the access needs: mapped → `arch_mmu_prepare_write` for a write, else nothing; not mapped inside
  the stack's reservation → `address_space_map` of that one zeroed page (the stack grows, gaps
  stay until touched); anywhere else → -1. `page_fault_handler` calls it for a not-present fault or a
  write, below `USER_TOP`, and returns so the instruction runs again. `address_space_copy` calls
  it for `write` and `read`: the kernel goes through the direct map, so no fault would do this for
  it, and a system call may be first to touch a stack page. `fill` does not.
- **Copy-on-write:** `page_table_copy` copies tables but shares pages (`frame_share`, `refs`
  +1). Writable pages lose `WRITE` and gain `PAGE_TABLE_ENTRY_COPY_ON_WRITE` (bit 9, ignored by the
  CPU) in both spaces; that bit is what tells them from pages read-only for good. Read-only pages
  are only shared. `arch_mmu_root_copy` then reloads CR3 even after a failure, or the parent's TLB
  would keep allowing writes into shared frames. `arch_mmu_prepare_write` (the walk is
  `page_entry_find`): writable → 0; no bit → -1; `refs` > 1 → copy into a new frame and
  `frame_free` the old one; the last user keeps its frame; then `WRITE` back, the bit off, `invlpg`.
  A failure ends in `SIGSEGV` like any bad access.
- `arch_mmu_root_destroy` walks `L4[0..255]` and frees pages and tables; it panics on the active root.
  `arch_mmu_activate` skips the CR3 reload when the root is already active.
- Intermediate tables get the USER bit when the mapping has `MMU_USER` (`page_table_next`); the kernel
  half's L4 entries never do, so ring 3 cannot reach it. SMAP is off, so the kernel reads user pages
  directly.

### GDT and TSS (`gdt64.S`, `tss.c`)

| Index | Selector | Descriptor |
|---|---|---|
| 1 | `0x08` | kernel code |
| 2 | `0x10` | kernel data |
| 3 | `0x1B` | user data (DPL 3) |
| 4 | `0x23` | user code (DPL 3) |
| 5–6 | `0x28` | TSS (16-byte system descriptor) |

- User data precedes user code because `sysret` loads SS = base + 8 and CS = base + 16.
- `tss_init()` (first thing in `arch_init`) fills the TSS descriptor base, sets IST1/IST2 to the top of
  their stacks (no IDT gate uses them yet), `iomap_base = sizeof(tss)` (no ring-3 port I/O), and runs
  `ltr`. `tss_set_kernel_stack(top)` sets RSP0, the stack the CPU loads on an interrupt from ring 3.

### User mode and syscalls

- `thread_create_user(process, entry, user_stack)` (called only by `process_start`): kernel stack +
  `arch_user_context_init` frame (`cs = 0x23`, `ss = 0x1B`, `RFLAGS_USER_THREAD` = IF, IOPL 0).
  Entering ring 3 is just the normal `isr_common` → `iretq`. The thread gets `process` and caches
  `process->space` in `thread_t.space` for the switch; both are NULL for kernel threads.
- On every switch `scheduler_on_interrupt` calls `arch_thread_switch` (RSP0 = top of the kernel stack,
  user threads only) and `address_space_activate(next->space)` (kernel threads run on the kernel root,
  so a dead process's root is never active when it is destroyed).
- **Vector registers** (`asm/fpu.h`): `fpu_state_t` is the 512 bytes `fxsave64` writes (x87,
  MXCSR, xmm0-xmm15; 16-byte aligned), one per thread in `thread_t.fpu`. The kernel never uses
  them, so they hold the last user thread's values: when the thread changes,
  `scheduler_on_interrupt` saves the previous one's (`fpu_save`) and loads the next one's
  (`fpu_restore`), user threads only (`space != NULL`); kernel threads skip both ways. Eager, as
  Linux since 2018 (lazy saving through `CR0.TS` leaked values: LazyFP). `fpu_init` is the reset
  state (x87 control `0x037F`, MXCSR `0x1F80`: every exception masked, so `1.0 / 0.0` is `inf`;
  all zeros would unmask them): `thread_init`, `thread_create_user`, and `process_exec` (which
  also loads it). `thread_create_fork` saves the live registers into the child (the parent is
  in its fork call), before `scheduler_add`. Signals: see "Handlers".
- **Syscall ABI** (`include/syscall.h`, shared with assembly via `__ASSEMBLER__`): `int $0x80`
  (DPL 3 interrupt gate, IRQs off on entry, on for the call itself), `rax` = number, `rdi rsi rdx r10 r8 r9` = arguments,
  `rax` = result or `-errno` (Linux values). `r10` instead of `rcx` keeps the ABI valid for a later
  `syscall`/`sysret`.
- **IRQs on during a call** (D4): the gate stays an interrupt gate, so the entry stub and the way
  out (`isr_handler`'s reschedule check, `isr_return`'s signal delivery, `iretq`) run with IRQs
  off; `syscall_handler` runs `irq_enable()` before `syscall_dispatch` and `irq_disable()` after
  it (Linux's order: on in C, not in the entry). A timer IRQ in the middle of a call works as it
  does in a kernel thread: a nested frame on the thread's kernel stack, `scheduler_on_interrupt`
  switches, the call resumes later. Before, a long call kept every IRQ out: the PIC holds one
  pending timer interrupt, so a 200 ms call moved the clocks one tick, and nothing else ran.
  Shared state already had locks of its own (a call could already sleep in the middle, on the
  disk): ext2, the block cache, pipes, files, VFS nodes, the process tree and signals;
  `kmalloc`, frames, the input ring and `tty_write` take `irq_save` themselves; the fd table,
  the address space and its regions belong to the process's one thread. After the call,
  `KASSERT(irq_enabled())`: IRQs still off mean a spinlock was taken and never released. The
  `interrupts` test (a long write to `/dev/null` against the cycle counter: the monotonic clock
  and CPU time keep up) and the `concurrent` test (four processes creating, checking and
  deleting files in one ext2 directory and appending to one `O_APPEND` file).
- **The thread pointer** (D5, TLS): `thread_t.thread_pointer`, x86-64's FS base, the block a
  thread's `%fs`-relative loads reach (`__thread` variables, `errno` in mlibc; the ABI puts a
  pointer to the block itself in its first word). `set_thread_pointer(pointer)`
  (`SYS_SET_THREAD_POINTER` 46, `sys/processes.c`; Linux's `arch_prctl(ARCH_SET_FS)`, mlibc's
  `sys_tcb_set`) refuses `USER_TOP` and above with `EINVAL` (a non-canonical address makes
  `wrmsr` fault inside the kernel), 0 clears it. It writes the field, then the MSR
  (`cpu_thread_pointer_load` in `<asm/cpu.h>`, `MSR_FS_BASE` 0xC0000100): an IRQ between the
  two switches back in with the field's new value. `scheduler_on_interrupt` loads it when a user
  thread switches in, next to the vector registers; nothing saves it at switch-out, since user
  mode cannot change it (`wrfsbase` is off). A new process starts with 0, `fork` copies the
  parent's (its memory is a copy), `process_exec` clears it (the old block is gone). No libc
  wrapper: our libc has no TLS. The `tls` test (switches, fork, a signal handler, exec).
- **The futex** (D6; `sched/futex.c`, `sys/futex.c`): `futex_wait(address, expected, timeout)`
  (`SYS_FUTEX_WAIT` 47) sleeps while the 32-bit word at `address` holds `expected`;
  `futex_wake(address, count)` (`SYS_FUTEX_WAKE` 48) wakes up to `count` sleepers and returns
  how many (Linux's `FUTEX_WAIT_PRIVATE`/`FUTEX_WAKE_PRIVATE`, mlibc's `sys_futex_wait` and
  `sys_futex_wake`). The key is (address space, address): a fork child's copy of the word is
  another key. A waiter (`futex_waiter_t`) lives on its own kernel stack, with a wait queue of
  its own, in a table of 64 `hlist` buckets (`hash_64(space ^ address)`), all under one
  `futex_lock`. The word is read and the waiter queued under that lock, and a waker changes the
  word before it takes the lock to wake: either the wait sees the change (`EAGAIN`, new in
  `errno.h`, 11) or the wake finds the waiter. The read may map a page touched for the first
  time, but never sleeps. The time limit is relative (a `timespec`, NULL for none); zero only
  checks the word. A wake that came with a signal or the time limit still returns 0: the waker
  counted it. `EINTR` is never restarted, even under `SA_RESTART` (as `nanosleep`): lock code
  checks the word again itself. `EINVAL` for an unaligned word or a bad `timespec`, `EFAULT`
  for an unreadable one. No libc wrapper (mlibc's sysdeps make the calls). The scheduler
  self-test (two kernel threads: a real wake, a bystander in the same bucket left asleep) and the
  `futex` test (the time limits, `EINTR` under `SA_RESTART`, a fresh page, fork, errors).
- **The ABI on Linux's values** (D7, for mlibc, which reuses Linux's ABI headers): the uapi
  headers were already Linux's x86-64 numbers (errno, `O_*`, signal numbers, `MAP_*`,
  `struct stat`, clocks, `WNOHANG`, the kernel's `struct termios` with 19 `c_cc`); four places
  moved. `getdents` records are `getdents64`'s: `d_ino`, `d_off` (the position after the
  record: the next entry's index, so `lseek` to it resumes there), `d_reclen`, `d_type`, the
  name (a 19-byte header: `.` takes 24 bytes). The tty ioctls are Linux's plain numbers
  (`TCGETS` 0x5401 … `TIOCGWINSZ` 0x5413, older than the `_IOC` encoding): `sys_ioctl` finds
  their copy direction and size in `ioctl_legacy` (`sys/files.c`), any other request in its
  `_IOC` bits (Linux copies inside each driver instead). Signals: `SA_RESTART` 0x10000000,
  `SA_NODEFER` 0x40000000, `SA_RESETHAND` 0x80000000, `SA_RESTORER` 0x04000000 (libc sets
  it; the kernel uses `sa_restorer` regardless); `sigset_t` is 64 bits with bit n-1 for
  signal n (`MIHOS_SIGNAL_BIT`; delivery takes `__builtin_ctzll + 1`); `struct sigaction` is
  `rt_sigaction`'s (handler, `unsigned long` flags, restorer, mask). `dev_t` is Linux's
  encoding (`MIHOS_MKDEV`: the minor's low byte in bits 0-7, the major's low 12 bits in 8-19,
  the rest above); a partition is its disk's minor plus the slot. Covered by `dirs`,
  `sigaction`, `devices` and `ioctl`. The build tracks the sysroot's headers now (`-MD`, not
  `-MMD`: those come in with `-isystem`, and a changed uapi header rebuilt only the kernel;
  D7 showed it as a stale `readdir.o` spinning in `/usr/tests/run`).
- **The toolchain on GCC 16.2 and binutils 2.47** (D8: mlibc is C++23 and refuses GCC below
  13.1). The target patch moved over from GCC 11.2: `mihos.h` (`-lc`, `crt0.o crti.o
  crtbegin.o` / `crtend.o crtn.o`, `__mihos__`), the `no-red-zone` multilib, libgcc's entry
  in `config.host`'s main table (in 16.2 the anchor line also sits in a small
  `enable_execute_stack` case, where configure reported the target unsupported), and
  `crtstuff` without the pic fragments (libgcc is built with `-mcmodel=kernel`, which refuses
  `-fpic`). gcov is off (`--disable-gcov`: libgcov calls `sprintf`/`strcat` undeclared, an
  error since GCC 14). The build scripts run under `set -e`: before, a failed libgcc left
  an image with no `crtbegin.o`. GCC 14+ makes implicit declarations errors (one missing
  include in `mmap.c`), and GCC 16 drops a division by zero it can see (`1 / x` became
  compares), so the `sigaction` test runs its `idivl` in inline asm. `mihos.h` defines
  `_GNU_SOURCE` for C++ (`CPLUSPLUS_CPP_SPEC`, as `gnu-user.h` on Linux): mlibc's C++ and
  libstdc++ use the GNU extensions of the C headers.
- **mlibc's MiHOS port** (D9, `mlibc/sysdeps/mihos/` on the fork's `mihos` branch): mlibc's
  top `meson.build` picks it for `system = 'mihos'` (`config/x86_64-mihos.cross`). Options
  posix, glibc and bsd (every port enables the last two; mlibc's posix code assumes them),
  not linux. ABI headers: symlinks into `abis/linux` (54, ethereal's set), except
  `abi-bits/ioctls.h`, ours: Linux's port takes the tty numbers from Linux's headers under
  the linux option, so the x86-64 values are listed (the ones `<mihos/ioctl.h>` uses).
  `crt1.S` hands the entry stack to `__mlibc_entry`; `syscall.cpp` is `int $0x80` with
  Linux's argument registers, results as is (`-errno`); `sysdeps.cpp` has the 16 mandatory
  sysdeps plus `Isatty` (stdio asks it for every stream) and `Dup2` (`openpty`), each on its
  MiHOS call, the numbers from the kernel's `<mihos/syscall.h>` (`-I kernel/include/uapi`
  on the meson setup line: mlibc builds with `-nostdinc`). `make mlibc` (meson + ninja,
  before `user`) builds a static `libc.a` into `build/<target>/mlibc-sysroot`, apart from
  our libc's sysroot; `make mlibc-clean` starts over (needed after changing the setup line
  or the compiler). The first build downloads mlibc's meson subprojects (frigg,
  libsmarter, the freestanding headers) into `mlibc/subprojects/`. Programs on mlibc live
  in `user/mlibc/<name>/`, linked `crt1.o crti.o crtbegin.o … -lc -lgcc crtend.o crtn.o`
  (`crtbegin.o` defines `__dso_handle`) with the toolchain's default linker script, not
  `user.ld` (mlibc's static startup reads the program headers through `__ehdr_start`,
  which needs the ELF header in a loaded segment), `-z noexecstack`, installed as
  `/usr/tests/mlibc_<name>` without debug info (1.4 MB instead of 23). Options also
  `linux-reboot` (`<sys/reboot.h>`, Linux's `RB_*` values, as zinnia), and the port ships
  `<sys/sysmacros.h>` (the linux option's copy, as ethereal and zinnia: `major`/`minor`;
  our `dev_t` is Linux's encoding). The kernel's `<mihos/...>` headers are installed into
  mlibc's sysroot too, beside mlibc's (as `<linux/...>` beside glibc's).
- **`make LIBC=mlibc`** (D10, the switch's test bed): every program in `bin/`, `sbin/`,
  `tests/` and the libraries in `lib/` built against mlibc instead of ours, objects in
  `objects/user-mlibc/` (`COMPONENT` set before `common.mk`), installed stripped of debug
  info into the same sysroot paths; the default stays ours. `objects/user-libc` holds the
  last `LIBC` and every installed program depends on it, so switching reinstalls them
  all. `tests/cxx` waits for libstdc++ (its runtime is our libc's `cxx/`): on mlibc it is
  not built and its old copy is removed, so the image never mixes two libcs.
  `./run-tests.sh` on that build is the gate for the switch; mlibc logs each sysdep it
  misses (`__ensure(Library function fails due to missing sysdep)` and the tag).
- **Tests on either libc** (D10): `test.h` has `test_syscall` (`int $0x80`, `-errno` →
  `errno`), `test_directory_records` (the kernel's getdents: ours calls it `getdents`,
  mlibc `getdents64`) and `test_break_set`/`test_break_move` (brk/sbrk on the kernel's
  brk: mlibc's `sbrk` only reports the break, its malloc maps memory). Tests declare
  `environ` themselves (POSIX), take `struct winsize` from `<termios.h>`, and the ioctl
  test spells the kernel's request encoding itself (`<mihos/ioctl.h>` brings
  `<mihos/termios.h>`, whose `struct termios` would meet mlibc's). sigaction reads a
  set's first 64 bits (mlibc's `sigset_t` is 1024 bits, as glibc's).
- `SYS_EXIT` 0 (`process_exit`), `SYS_WRITE` 1 (256-byte chunks), `SYS_READ` 2 (one chunk),
  `SYS_WAIT` 5, `SYS_CLOSE` 10, `SYS_BRK` 11, `SYS_SPAWN` 12, `SYS_REBOOT` 13, `SYS_FORK` 3, `SYS_GETPID` 6, `SYS_GETPPID` 14, `SYS_OPEN` 15, `SYS_LSEEK` 16, `SYS_GETDENTS` 17, `SYS_STAT` 18, `SYS_FSTAT` 19, `SYS_IOCTL` 20, `SYS_FTRUNCATE` 21, `SYS_TRUNCATE` 22, `SYS_UNLINK` 23, `SYS_MKDIR` 24, `SYS_RMDIR` 25, `SYS_CHDIR` 26, `SYS_GETCWD` 27, `SYS_DUP` 28, `SYS_DUP2` 29 (4, 7–9 reserved). Read and write
  look the fd up in the process's table and call the file's ops; an empty slot, an out-of-range fd
  or a missing `FILE_READ`/`FILE_WRITE` flag gives `-EBADF`. x86 `syscall.c` unpacks the frame
  and calls the generic `syscall_dispatch`. User pointers are `uintptr_t` in every
  `sys_*` function, never C pointers: only `address_space_read/write` touch them.
- **`kernel/sys/`, one file per topic** (split like ext2, bodies moved unchanged):
  ```text
  syscall.c      syscall_dispatch only: a switch, number → sys_*
  internal.h     what sys/ shares (ext2's pattern): the common includes, the helpers and every
                 sys_* the dispatch calls, grouped by file; nothing outside sys/ includes it
  user_copy.c    syscall_space, user_string_copy, user_path_copy
  files.c        sys_file (fd → file_t); open read write lseek close dup dup2 ioctl truncate ftruncate utimensat
                 fchmodat fchownat umask pipe fcntl
  directories.c  getdents unlink mkdir rmdir rename symlink chdir getcwd
  stat.c         stat lstat fstat readlink
  processes.c    exit spawn fork exec wait getpid getppid (child_create, program_load, spawn_args_t,
                 user_vector_copy and wait_status_encode static there)
  memory.c       brk
  power.c        reboot, next to system_halt and the halt hooks
  ```
  A new syscall: its `SYS_*` in uapi `<mihos/syscall.h>`, the `sys_*` in its topic's file (a
  new file for a new topic: `signals.c` in C5), the declaration in `internal.h`, a `case` in
  the dispatch. What only one file uses stays `static` in it.
- **`dup(fd)`** → the lowest free fd for the same `file_t` (`file_get`, `process_fd_install`;
  the reference put back on `-EMFILE`): one open file, one offset, as POSIX. **`dup2(oldfd,
  newfd)`**: `oldfd` not open or `newfd` outside the table → `-EBADF` (checked first, so a
  refused `dup2` leaves `newfd` alone, and `dup2(5, 5)` on a closed 5 is `-EBADF`); equal fds →
  `newfd`, untouched; else the file goes into the slot before the old one is put (its release
  may run). Both give a clear `FD_CLOEXEC`; equal fds keep theirs (see `fcntl`).
- **`pipe(fds)`** (`SYS_PIPE` 30, `sys_pipe` in `files.c`): `pipe_create` (`-ENOMEM`), the
  read end installed at the lowest free fd, then the write end (so fds 3 and 4 in a fresh
  process), then the pair `address_space_write`n out. Nothing is left behind on a failure:
  `-EMFILE` on the read end puts both files; on the write end the read end's fd is
  `sys_close`d (it owns its reference by then) and the write file put; a bad pointer
  `sys_close`s both fds and gives `-EFAULT` (Linux). libc `pipe(int fds[2])` in `<unistd.h>`.
- **`fcntl(fd, command, arg)`** (`SYS_FCNTL` 31, `sys_fcntl` in `files.c`; Linux's values):
  `F_GETFD` and `F_SETFD` for the one flag, `FD_CLOEXEC`; `-EBADF` for a closed fd, `-EINVAL` for
  any other command. The flag is a bit per fd in `process_t.close_on_exec`, not in `file_t`: it
  belongs to the slot, so two fds of one open file differ. `process_fd_install` and `dup2` clear
  it, `process_files_inherit` copies it. D10g added the open file's side: `F_GETFL` → the
  access mode (from `FILE_READ`/`FILE_WRITE`) and `O_APPEND` (`file_status_flags`);
  `F_SETFL` changes only `FILE_APPEND`, under `position_lock` (what `vfs_file_write` holds),
  ignoring the other bits as Linux (`O_NONBLOCK` too). These live in `file_t.flags`, so every
  `dup` and fork copy sees them. `F_DUPFD`/`F_DUPFD_CLOEXEC` (0 and 1030) → the lowest free
  fd ≥ `arg` (`process_fd_install_from`; `process_fd_install` is it from 0), `-EINVAL` for
  an `arg` outside the table, `-EMFILE` when none is free from there; the `_CLOEXEC` one
  marks the new fd. A `guard` under a `case` needs its own braces: otherwise the labels
  after it jump into its scope and its cleanup unlocks garbage on return (the first
  try page-faulted at boot). `open` sets it too with `O_CLOEXEC` (Linux's `02000000`, D10): `sys_open`
  keeps the flag from `vfs_open` (it is the fd's, not the file's) and marks the new fd in the
  same call, so no fork and exec come between.
- **`spawn(path, argv, envp)`** → child pid or `-ENOENT`/`-ENOEXEC`/`-E2BIG`/`-EFAULT`/`-ENOMEM`.
  `program_load` (shared with `exec`, touches nothing of the caller) copies into a `kmalloc`'d
  `spawn_args_t`: the path (≤ 64 bytes, `-E2BIG` beyond), then each
  vector (≤ 64 entries, all strings together ≤ 4 KiB; a NULL `envp` is an empty environment),
  byte by byte through `address_space_read` (`user_string_copy`, `user_vector_copy`).
  `vfs_read_file(path)` (a kmalloc'd copy; `-EISDIR` becomes `-EACCES`, as POSIX exec) →
  `exec_load` → `kfree` of the copy → `process_create` → `process_files_inherit` (same fd numbers, one file
  reference each) → link as a child (the `process_create` handle is the parent's reference) →
  `process_files_close_on_exec` (spawn is a fork and an exec in one) → `process_start`. Order
  matters: the child is complete before it can run.
- **`fork()`** → the child's pid in the parent, 0 in the child, or `-ENOMEM`. Every user page
  is shared copy-on-write (`address_space_clone` → `arch_mmu_root_copy` → `page_table_copy`, see
  "Copy-on-write"; it allocates a frame per table; each table is linked before it is filled, so
  `address_space_destroy` undoes a partial copy), with `heap_start` and `brk`. `child_create`
  (shared with spawn): `process_create`, fds and directory inherited, linked as a child.
  `process_start_fork` → `thread_create_fork` → `arch_user_context_fork`: the first context of
  the child's kernel stack is a copy of the parent's system call frame, with `rax` 0. That
  frame needs no pointer: a trap from ring 3 starts at RSP0, so it is the first thing on the
  kernel stack (Linux's `task_pt_regs`). The child's first run is the normal `isr_common` →
  `iretq`, landing after the parent's `int $0x80`. The fd table is copied, not shared; the
  `file_t`s are, with their offsets. libc `fork` in `<unistd.h>`.
- **`exec(path, argv, envp)`** (`SYS_EXEC` 4) → no return on success, else the errors of `spawn`
  with the caller untouched: `program_load` does everything that can fail, in a new address
  space, before anything of the caller changes. Then `process_exec`, which cannot fail: the space
  swapped in `process_t` and `thread_t`, activated, the old one destroyed (it must not be the
  active one), `process_files_close_on_exec`, and `arch_user_context_init` on the thread's own
  stack. That writes where the running system call's frame is (the same place `fork` copies
  from), so the `iretq` enters the new program; the syscall's 0 lands in its `rax`. Stays: pid,
  parent, children, directory, fds and offsets. Goes: memory, break, registers, marked fds.
  libc `execve`, `execv` (`environ`) and `execvp` in `<unistd.h>`; `execvp` searches `PATH` like
  the shell, a name with `'/'` is used as given, no `PATH` is `ENOENT`, and `EACCES` from any
  entry beats "not found" (glibc). Any other error stops the search.
- **`wait(pid, status, options)`** → the reaped child's pid, or `-ECHILD` (no matching child: not a
  child, already waited for, no children). `WUNTRACED` reports a child that stopped, once per stop
  (status `(signal << 8) | 0x7F`, the child stays); `WNOHANG` returns 0 instead of sleeping, leaving
  `status` alone; anything else is `-EINVAL`.
  `pid` -1 is any child, 0 a child in the caller's group, `< -1` a child in group `-pid`.
  `process_wait_child` returns the child unlinked; `sys_wait` stores the POSIX
  status (`signal`, or `(exit_status & 0xFF) << 8`) if `status != 0` (`-EFAULT` after reaping on a
  bad pointer) and `process_release`s it.
- **`reboot(command)`**: only pid 1, else `-EPERM` (checked before the command); `REBOOT_HALT`
  (uapi `<mihos/syscall.h>`) → `system_halt()` (`sys/power.c`: the halt hooks, the block
  cache synced, IRQs off, `system halted`, `platform_power_off()`, `cpu_halt` if that
  returned), anything else `-EINVAL`. **Halt hooks** (`<power.h>`, Linux's reboot notifiers):
  a `halt_hook_t` (`run`, `link`) embedded in its owner, found back with `list_container`;
  `halt_hook_add` puts it at the front of a static list (boot and mount time only, no lock,
  never removed); `system_halt` runs them newest first, before the cache sync, so what they
  write goes out with it. libc:
  `<sys/reboot.h>`, `reboot(RB_HALT_SYSTEM)`.
- **`chdir(path)`**: `user_path_copy`, `vfs_lookup` (relative from the current directory),
  not a directory → `-ENOTDIR`, then `process_cwd_set` keeps the lookup's reference. Every
  refusal leaves the directory where it was. **`getcwd(buffer, size)`** → the path's length
  with its `'\0'`, or `-errno`: `vfs_getcwd` into a `kmalloc`'d `VFS_PATH_MAX` buffer (never the
  user's size: the kernel buffer is what it writes), longer than `size` → `-ERANGE`, then one
  `address_space_write` (`-EFAULT`). libc returns the buffer or NULL; `size` 0 → `EINVAL` in
  libc (glibc would allocate one; we do not). `ERANGE` is 34, as Linux.
- **`getpid()`** → the caller's pid (no lock: it never changes). **`getppid()`** → the parent's pid
  read under `process_tree_lock` (`process_parent_pid`), 0 without one (init, like Linux).
- **`getuid()`/`geteuid()`/`getgid()`/`getegid()`** (`SYS_GETUID` 49 to `SYS_GETEGID` 52,
  D10g) → the caller's `process_identity_t` (real and effective user and group: the first
  fields of Linux's `struct cred`). `child_create` copies the parent's
  (`process_identity_inherit`, no lock: only the process itself will write its own), exec keeps
  them, and every process is root (0) because `process_create` zeroes it and nothing sets it
  yet. No `setuid` and no permission checks yet.
- **`brk(address)`** always returns the current break, never `-errno` (Linux semantics; libc turns
  "did not move" into `ENOMEM`). It moves only for `heap_start <= address <= limit`, `limit` =
  `USER_STACK_TOP - USER_STACK_MAX - PAGE_SIZE` (one page below the stack's reservation); `brk(0)` is the
  query. Growing maps `[ALIGN_UP(brk), ALIGN_UP(address))` writable and keeps the old break on
  failure; shrinking unmaps and frees the pages above `ALIGN_UP(address)`. The break itself is exact
  to the byte. Processes not built by `exec_load` (self-tests) have `heap_start = 0`: growing fails
  on the range check.
- User memory is only touched through `address_space_read/write` (direct map, user half, mapped
  pages only), so kernel pointers fail with `-EFAULT` instead of leaking.
- `exit` and blocking `read` work from inside a syscall: `int 0x81` nests a second frame on the
  thread's kernel stack.
- **User faults** (`exceptions.c`, `paging.c`): when the saved CS has RPL 3 (`isr_from_user`, in
  `x86/isr.h`), the handler prints the fault and calls `process_exit(SIGNAL_EXIT_STATUS(sig))`;
  in ring 0 it still panics. NMI, `#DF` and `#MC` always panic. `exception_signals[]` follows Linux:
  `#DE`/x87/SIMD → SIGFPE, `#DB`/`#BP` → SIGTRAP, `#UD` → SIGILL, `#NP`/`#SS`/`#AC` → SIGBUS, the
  rest (incl. `#GP`, `#PF`) → SIGSEGV, unlisted → SIGKILL. Returning instead would re-run the
  faulting instruction forever.
- Self-test (`selftest/user_program.S`, `selftest/user.c`): one position-independent program
  copied to `USER_BASE`, started as a process with the console on fds 0–2: `loop` counts until
  the kernel sets `stop` (read and written through the address space), then exits 0. It proves a
  ring-3 loop that never makes a syscall is preempted, which no libc test can check (nothing in
  user space could stop a looping child). What the other raw programs checked is in the libc
  tests now: a `write` from a kernel address `EFAULT` (`files`), the `#PF` and `#GP` kills with
  `SIGSEGV` (`spawn`'s `segv` and `hlt` children), the fd table's `EBADF`s, closing twice and
  stdout after `close(2)` (`files`, `stdio`).

### Processes (`sched/process.c`)

```text
process_create(space) ──▶ process_fd_install(p, file) ×N ──▶ process_start(p, entry, stack)
     refs = 1 (handle)                                          refs++ (thread), then the thread runs
```

- `process_t`: `pid`, `refs`, `lock`, `space`, `thread` (one per process), `state`
  (`RUNNING`/`EXITED`), `exit_status`, `killed_by` (the signal that killed it, 0 if it exited),
  `waiters`, `child_exits`, and four groups embedded by value (one struct each, no pointer):
  `tree` (`process_tree_t`: `parent`, `children`, `sibling`, `all_link`, `group`, `session`,
  `exec_done`; under `process_tree_lock`), `stop` (`process_stop_t`: `stopped`, `reported`,
  `signal`, `resume_waiters`), `signals` (`process_signals_t`: `pending`, `blocked`,
  `actions[NSIG]`; under `lock`) and `files` (`process_files_t`: `open[16]`, `close_on_exec`,
  `cwd`, `umask`). So `p->tree.parent`, `p->signals.blocked`, `p->files.open[fd]`, and
  `list_container(pos, process_t, tree.sibling)`. The text below names fields without their
  group. Allocated with `kzalloc`.
- **Current directory:** `cwd` is a `vfs_node_t` with one reference, NULL meaning the root (so
  kernel-started processes and init need nothing set). `process_cwd_inherit` (spawn, next to
  `process_files_inherit`) gets the parent's; `process_cwd_set` installs the new directory
  *before* putting the old one (the old may be its parent: never a moment without a
  reference); `process_cwd_put` runs at exit (with the fds) and at the last release (a process
  that never ran). No lock: only the process itself changes it (one thread per process). A
  removed directory stays usable as `.` until the last reference goes, as on Linux.
- **Parent and children:** `parent` is NULL for processes the kernel started (they are not on any
  list; their creator holds the handle). `children` holds spawned, not yet waited-for children, one
  reference each (`process_child_add` at spawn, `process_child_remove` if it cannot start). An
  exited child stays (a zombie) until `wait`. `parent`, `children` and `sibling` of every process are
  protected by the global `process_tree_lock` (taken *before* a `p->lock`, never inside one).
- **Waiting for children** (`process_wait_child(parent, pid, &child)`): one Mesa loop under the tree
  lock scans `children` for a match (`pid`, or any for -1): an exited match is unlinked, its
  `parent` cleared, and returned (the caller now owns the reference); matches all running → sleep
  on the parent's `child_exits` and scan again; no match → `-ECHILD`. `process_exit` sets `EXITED`,
  then wakes `parent->child_exits` under the tree lock. A child dereferences `parent` only under that
  lock, and the parent clears it (wait, exit) under the same lock, so a woken parent is never freed.
- **Orphans go to init:** `process_create_init` remembers init (`init_process`, never cleared).
  In the same tree-lock section that wakes its own parent, `process_exit` moves every remaining
  child onto init's `children` with its reference (`parent = init`): a running one wakes init when
  it exits, an already exited one makes `process_exit` wake `init->child_exits` right away. Init
  reaps them in its `wait(-1)` loops. Without an adopter (before init exists: kernel self-tests;
  or init itself exiting, which panics next) children are dropped: moved to a local list,
  `parent` cleared, `process_release`d after the lock (one still running is freed when it exits,
  one already exited right there: its space is not the active one).
- **Ownership:** the process owns its space (destroyed with it) and one reference on each file in its
  table. `process_fd_install` takes the caller's file reference on success (lowest free fd, POSIX);
  on `-EMFILE` the caller keeps it.
- Create and start are split so fds are installed before the program can run. `process_start` takes
  the thread's reference *before* creating the thread (it can exit before `thread_create_user`
  returns) and drops it again if creation fails; the process is then still valid and not running.
- `process_exit(status)`: first destroys the address space (Linux's `exit_mm`): clears
  `thread->space` and `p->space`, switches to the kernel root (the active tables must not be
  destroyed), then `address_space_destroy`, on the process's own CPU time and before the parent can
  see it exited. Then records the status, closes every fd (at exit, not release, so pipes can see
  EOF later), wakes waiters, `thread_exit()`.
- The **reaper** drops the thread's reference after freeing stack and struct. `process_release` at
  `refs == 0` closes any remaining fds and destroys any space left (a process that never ran; NULL
  after an exit) and frees the struct; only the decrement runs with IRQs off.
- `process_wait(p)` (kernel callers waiting for a parentless process: `init_start`, self-tests):
  Mesa loop on `waiters` until `EXITED` (`wait_queue_sleep_locked` on `p->lock`),
  returns `exit_status`. The struct and space stay valid until the caller's `process_release`, so tests
  can read the program's variables.
- **Locking:** `p->lock` protects `refs`, `state` and `exit_status`; `process_exit` sets the status
  and wakes waiters under it. The last release and the teardown run *after* the lock is dropped, never
  freeing a held lock. pids come from `pid_lock`, starting at 2: `PROCESS_INIT_PID` (1) is reserved
  for `/sbin/init` (`process_create_init`), since Unix programs assume init is pid 1.
- **Exit status:** `exit_status` is the value passed to `exit` (full `int`), or 128 + signal for
  faults and signals (see "Signals"); the kernel self-tests and
  the runner compare it. Faults go through `process_exit_signal(sig)`, which also records `signal`,
  so `wait` can encode "killed by a signal" apart from "exited 139". Only `wait` truncates to 8 bits.
- The fd table has no lock: with one thread per process only the creator (before start) and the
  process itself touch it; `fork` copies the table before the child runs, so only threads
  would need one.

### Process groups and sessions (`sched/process.c`, `sys/processes.c`)

A **group** is the set of processes a signal can reach together, a pipeline being one. A **session**
holds groups, roughly one login. Each is a number in `process_t`, under `process_tree_lock`: a
group is named after the pid of its first member, a session after its leader's. There is no group
object: a group exists while any process, exited ones included until they are waited for, carries
its number, so it outlives its first member. Lookups walk `all_processes`.

```text
session 12 (the shell, pid 12, is its leader)
|-- group 12: sh
`-- group 30: cat (pid 30), cat (pid 31), cat (pid 32)
```

- **Start:** `process_create` gives a process its own pid as both; init is set to 1 after its pid
  is overwritten. `child_create` copies the parent's (`process_group_inherit`), for fork and spawn.
  exec keeps them. init starts each command in a session of its own (see "Foreground group").
- **`setpgid(pid, group)`** (`SYS_SETPGID` 37; 0 means the caller, 0 for `group` the one named after
  the process): negative → `-EINVAL`; neither the caller nor its child → `-ESRCH`; another session
  → `-EPERM`; a child that ran exec → `-EACCES` (`exec_done`, set by `process_exec` and `sys_spawn`:
  a running program's group does not change under it); a session leader → `-EPERM`; a group that
  does not exist in this session, unless it is the process's own → `-EPERM`.
- **`getpgid(pid)`** (38), **`getsid(pid)`** (40): 0 is the caller, negative or unknown → `-ESRCH`.
  libc also has `getpgrp`, which is `getpgid(0)`.
- **`setsid()`** (39): a new session and a new group, both named after the caller. `-EPERM` if a
  group with its pid exists: that group would be left behind in the old session with the caller's
  name on it.
- **`kill`:** `pid` 0 is the caller's group, sender included, `< -1` is group `-pid`, -1 everyone but
  init and the caller (Linux's choice). `-ESRCH` when nobody matched; signal 0 only checks.
  `process_signal_group` and `process_signal_everyone` call `signal_send` under the tree lock, as
  `process_exit` does: the order is that lock, then `p->lock`.
- **`wait`:** `process_wait_matches` decides, under the tree lock, on each scan.
- **Foreground group** (`driver/console.c`): the console keeps `console_session`, the session that
  owns it, and `console_foreground`, the group keyboard signals reach; 0 is nobody. Requests:
  `TIOCSCTTY` (a session leader takes the terminal, `-EPERM` otherwise or while another living
  leader holds it; the caller's group becomes the foreground; there is no hook at exit, the check
  asks `process_session_leader_alive`), `TIOCGPGRP`, `TIOCSPGRP` (`tcgetpgrp`/`tcsetpgrp`, `-ENOTTY`
  from another session, `-EINVAL` for a group `<= 0`, `-EPERM` for one outside the session) and
  `TIOCSTI` (pushes a byte through `console_input`, as if typed; `-EPERM` from another session; how
  the `terminal` test presses keys).
- **Who owns it:** init's `start` is fork, `setsid`, `TIOCSCTTY`, exec: what getty does for a login.
  So each command init starts, the shell or the test runner, leads a session of its own. It is
  fork and exec, not spawn, since both calls belong in the child; a failed exec exits with 127,
  which `run_respawn` counts as a crash.
- **`sh -c [--] string`** (D10g): `options_read` in `main.c` sets `sh.script`; the string is
  the script, read by `command_read` one line at a time (its end is EOF), so `exit`, `$?` and
  the final status work as for stdin. stdin is never read then (it is the commands'), and the
  shell is never interactive with `-c`, even on a terminal (POSIX). mlibc's `popen` (`sh -c
  command`) and `system` (`sh -c -- command`) run through it, and with them Lua's `io.popen`
  and `os.execute`. Errors, status 2 as bash: `-c` without a string (`sh: -c: option requires
  an argument`), another option (`sh: -z: invalid option`), a script file (`sh: f: script
  files are not supported yet`). The words after the string ($0, $1...) are ignored.
- **The shell:** only when interactive (POSIX: a script leaves groups alone). `terminal_setup` takes
  the foreground, catches `SIGINT` with an empty handler and no `SA_RESTART`, so `read` ends with
  `EINTR` and the prompt comes back with status 130, and ignores `SIGQUIT` and `SIGTTOU`. Each
  pipeline is a group named after its first stage. Parent and child both call `setpgid`, whichever
  runs first (a child past exec answers `EACCES`, and it is already done). The parent then calls
  `tcsetpgrp`, and takes the terminal back after the waits. A stage resets the three signals:
  `SIG_IGN` survives exec, and a builtin in a pipeline has no exec. `SIGINT`'s end prints no line.
- **Background groups:** `console_background_check`, for a caller in the owning session and outside
  the foreground. A `read` sends the caller's group `SIGTTIN`, a `TIOCSPGRP` sends `SIGTTOU`, and
  either returns `-EINTR`, so a stop reruns the call once resumed. If the signal is refused
  (`signal_refused`: blocked or ignored), `read` fails with `-EIO`, since nothing would resume it,
  and `TIOCSPGRP` goes on: that is how a shell takes the terminal back. Ctrl+Z sends `SIGTSTP`,
  dropping input as Ctrl+C does.
- **Jobs (`user/bin/sh/run.c`):** a `job_t` is a pipeline with what is needed to go on waiting for
  it: its group, pids, how many were waited for, the command as typed. `job_wait` waits with
  `WUNTRACED` when interactive and returns 1 at the first stop. `job_keep` puts a stopped job on
  `sh->jobs` (`JOBS_MAX` 8; past that the job is killed). `fg` takes the last one (`job_resume`:
  `tcsetpgrp`, `SIGCONT` to the group, `job_wait` again from where it left off); `jobs` lists them.
  `jobs_hang_up` sends `SIGHUP` and `SIGCONT` when the shell leaves, since nothing else would
  resume them. A stage's copy of the shell empties its list. The shell ignores `SIGINT`, `SIGTSTP` and
  `SIGQUIT`: its prompt reads with `ISIG` off (the line library), so there Ctrl+C is a key that
  drops the line and sets `$?` to 130, and Ctrl+Z and Ctrl+\ do nothing.

### Signals (`sched/signal.c`, `sys/signals.c`)

A signal is a bit in the target's `signals_pending`; sending acts on nothing. The target acts on
it itself, on its own stack, on its way back to ring 3. Linux numbers (`uapi/mihos/signal.h`),
`NSIG` 32. The mask and the pending set live in the process: one thread each.

- **`kill(pid, signal)`** (`SYS_KILL` 7): `signal` outside 0..31 → `-EINVAL`; `pid` 0, -1
  and `< -1` name groups and everyone (see "Process groups and sessions"); unknown pid → `-ESRCH`;
  signal 0 only checks that the process exists. A zombie still exists until it is waited for: 0, no effect. libc: `kill`,
  `raise`; `abort` raises `SIGABRT`, keeping `_exit(134)` behind it.
- **`process_find(pid)`** walks `all_processes` (a link in every `process_t`, under
  `process_tree_lock`) and returns with a reference. `process_wait_child` unlinks a reaped child
  at once: the reaper may not have run yet, and `kill` must already say `-ESRCH`.
  `process_release` takes the tree lock, then `p->lock`, and unlinks the last reference for
  processes never waited for, so `kill` cannot find one being freed.
- **`signal_send(p, signal)`** drops the signal for an exited process (`p->thread` is gone;
  `state` is set under `p->lock`), for init without a handler for it (its exit panics) and, unless
  it is blocked, for anything that would do nothing: `SIG_IGN`, or a default action of nothing
  (`SIGCHLD`, `SIGCONT`, `SIGURG`, `SIGWINCH`). A blocked signal
  stays, since its action may change. Otherwise it sets the bit and, if unblocked, wakes the
  thread when `thread->interruptible`.
- **Delivery:** `isr_common` calls `isr_return(ctx)` right after `movq %rax, %rsp`, on the stack
  of the thread about to resume. Not inside `isr_handler`: `scheduler_on_interrupt` changes the
  current thread while still on the old thread's stack. `isr_return` acts only on a return to
  ring 3: a system call, a fault, or a resumed thread. On one CPU a target that is not the sender
  is never on the CPU, so a thread paused by the timer dies when picked, before another user
  instruction, and a new thread before its first.
- **Interruptible sleep:** `wait_queue_sleep_interruptible` returns `-EINTR` when a signal is
  pending, before sleeping or after waking; callers leave their wait loop. Used where backing out
  is safe and the wait may never end: `pipe_read`, `pipe_write` (partial count kept),
  `console_read`, `process_wait_child`. Mutexes, semaphores and disk waits keep the plain sleep,
  since their callers have no error path: the signal waits until the sleep ends.
  `process_wait` (kernel self-tests) stays plain too. A handler's frame saves `rax` = `-EINTR`, so
  the program sees `EINTR` after the handler; `write` with bytes already moved returns their
  count, and stdio's `__write_all` retries.
- **Handlers** (`arch/signal.h`, `arch/x86/x86_64/signal.c`): `sigaction` (`SYS_SIGACTION` 32)
  stores `struct sigaction` per signal in `process_t`; libc fills `sa_restorer` with
  `__signal_restore` (`libc/arch/x86_64/signal_restore.S`), which calls `sigreturn`
  (`SYS_SIGRETURN` 34). `signal_deliver` takes the lowest unblocked signal, skips what does
  nothing, exits for a default action, or pushes a frame: below the user `rsp` and the 128-byte
  red zone, aligned as `call` leaves it, holding the return address (the restorer), the mask and
  the whole `isr_context_t`, then the vector registers (`fpu_save`, so about 700 bytes). The
  handler starts with the reset ones (`fpu_init` loaded, as Linux). Then it sets `rip` to the handler, `rsp` to the frame, `rdi` to the
  signal, clears DF, and blocks `sa_mask` plus the signal itself. One frame per return to ring 3;
  the next signal waits for the next way out. A frame that cannot be written ends the process
  with `SIGSEGV`. A handler may nest under a signal it does not block.
- **`sigreturn`** finds the frame at `rsp - 8` (the handler's `ret` popped the return address).
  The frame is user memory and any program can call this with no signal: `rip` or `rsp` at or past
  `USER_TOP` is refused (`iretq` to a bad `rip` faults in the kernel, which would panic), `cs`, `ss`
  and `info` stay the kernel's, only CF PF AF ZF SF DF OF are taken from the saved flags, and
  `SIGKILL`/`SIGSTOP` cannot enter the mask. An MXCSR with a bit outside `FPU_MXCSR_VALID` is
  refused too (`fxrstor` would fault in the kernel); else `fpu_restore` loads the saved
  registers. A refused frame is `signal_force(SIGSEGV)`.
  `sys_sigreturn` returns the saved `rax`, since the dispatch writes its result over `rax`.
- **`sigprocmask`** (`SYS_SIGPROCMASK` 33): a blocked signal waits in `signals_pending` and runs on
  the way out of the call that unblocks it. Bits, not a queue: two sent while blocked run once.
  libc: `sigemptyset`, `sigfillset`, `sigaddset`, `sigdelset`, `sigismember`.
- **Inheritance:** `child_create` copies actions and mask, never pending signals. `exec` and
  `spawn` (`signal_exec_reset`) put handlers back to the default, since they live in the old
  program; ignored signals and the mask stay, and after `exec` so do pending signals.
- **Faults:** `page_fault_handler` and `exception_user_handler` call `signal_force` and return, and
  `isr_return` delivers it, so a program can catch a fault. Blocked or ignored becomes the default
  action: returning would run the same instruction into the same fault forever.
- **Restart:** `SA_RESTART` makes the kernel do a program's retry loop. `syscall_handler` keeps the
  number in `thread->syscall_number`, since the result overwrites `rax`. When a handler with the flag
  is entered on a return from a system call (the vector, since a tick can land with -4 in `rax`)
  ending in `-EINTR`, `arch_syscall_restart` puts the number back in `rax` and takes 2 off `rip`,
  before the frame is saved: after the handler, `int $0x80` simply runs again. Two calls set
  `SYSCALL_NOT_RESTARTABLE`: `pause`, whose purpose is to end at a signal, and `sigreturn`, where
  a restored `-EINTR` and a second signal would otherwise run `sigreturn` again.
- **Stops:** `SIGSTOP`, `SIGTSTP`, `SIGTTIN` and `SIGTTOU` stop by default (`SIGNAL_STOPS`).
  `signal_deliver` calls `process_stop`, which marks the process (`stopped`, `stop_signal`,
  `stop_reported`), wakes the parent's `child_exits`, sends it `SIGCHLD`, and sleeps on
  `resume_waiters`, uninterruptibly, so no other signal wakes it. Sleeping there is safe: the `int`
  that switches threads comes from ring 0, so the nested `isr_return` delivers nothing. `signal_send`
  resumes on `SIGCONT` and `SIGKILL`, before looking at the action, so a blocked or ignored `SIGCONT`
  still resumes. Anything else stays pending until the process runs. The newest of a stop and a
  resume wins: `SIGCONT` drops pending stops, a stop drops a pending `SIGCONT`. A stop runs nothing
  of the program, so `arch_syscall_restart` rewinds the interrupted system call first: no `EINTR`.
- **`SIGPIPE`:** `pipe_write` sends it to the writer when no reader is left, also after a partial
  write, then returns as before: `EPIPE` for a program that ignores or catches it. **`SIGCHLD`:**
  `process_exit` sends it to the parent under `process_tree_lock`. `process_wait_child` returns
  `EINTR` only after scanning again, so the child that woke it wins over the signal that came
  with it.
- **Flags and the rest:** `SA_NODEFER`, `SA_RESETHAND`; `pause` (`SYS_PAUSE` 36, a sleep on a queue
  nothing wakes), `sigpending` (`SYS_SIGPENDING` 35), libc's `signal` (BSD's behaviour, as glibc:
  `SA_RESTART`, the handler stays). `abort` raises, then sets the default, unblocks and raises
  again, so it ends the program past a handler that returns, a block or `SIG_IGN`. The shell prints
  no "killed by signal" line for `SIGPIPE`, as bash.

### Files (`fs/file.c`)

```text
process->files[fd] ──▶ file_t { ops, flags, refs, private, node, offset } ──▶ ops->read / write / release
```

- An fd is an index into the process's table; a `file_t` is an open file (POSIX open file
  description) that several fds can share. `file_ops_t` takes **kernel** buffers and returns bytes or
  `-errno`; the syscall layer does every user copy, so backends never see user pointers.
- `file_create(ops, flags, private)` (refs = 1), `file_get`, `file_put` (at 0: optional `release`,
  then the node put if `node` is set, then `kfree`: the file owns that reference whatever its
  ops are, since a device's driver knows nothing about nodes). Refs are protected by the file's embedded `lock`; `release` runs without locks held,
  once, after the last reference is gone. `file_create` also sets `node = NULL`, `offset = 0` and
  initializes `position_lock`.
- **Position:** `node` is the `vfs_node_t` a VFS file reads (one reference, NULL for devices like
  the console), `offset` the next byte. `offset` is protected by `position_lock`, a **mutex** held
  across a read and its offset update (`vfs_file_read`) and across `lseek`: an open file can be
  shared (fds inherited by `spawn`), and two readers must never get the same bytes. A mutex, not
  the spinlock, because a disk read will sleep (Linux's `f_pos_lock`).
- **VFS files** (`fs/vfs.c`): `vfs_open(path, flags, &file)`: unknown flags → `-EINVAL`, then
  `vfs_lookup` (so a missing path is `-ENOENT` before any access check), `O_DIRECTORY` on a
  non-directory → `-ENOTDIR`, then the access for every node, a value in `flags & O_ACCMODE`
  (`O_RDONLY` 0 → `FILE_READ`, `O_WRONLY` → `FILE_WRITE`, `O_RDWR` → both, 3 → `-EINVAL`;
  `O_RDONLY` is 0, so it cannot be tested as a bit). **A device** (`VFS_CHARDEV`):
  `file_create(node->device_ops, access)`. **Anything else** (files, directories, disks): write
  access to a directory → `-EISDIR`, to a node without a `write` op → `-EROFS` (the initrd,
  ext2 until W4), then `file_create(&vfs_file_ops, access)`: exactly the access asked for, so
  an `O_WRONLY` file reads `-EBADF`. Either way the lookup's reference moves into
  `file->node`. `vfs_file_ops`: `read` = `vfs_read` at `offset`, `write` = `vfs_write` at
  `offset` (`vfs_file_write`, the same `position_lock`), each advancing it by what it moved; no
  `release` (`file_put` puts the node). `vfs_write`: a directory → `-EISDIR`, no `write` op →
  `-EROFS`; the op returns the count written (fewer at the end of a disk) or `-errno`.
  **`O_TRUNC`** (`0x200`): accepted by `vfs_open`; after the file is made (and holds the node),
  a regular file opened with write access is `vfs_truncate`d to 0 (a failure `file_put`s it);
  ignored without write access and on devices. **`vfs_truncate(node, size)`**: a directory →
  `-EISDIR`, a character or block device or a FIFO → `-EINVAL` (its size is the device's), no `truncate`
  op → `-EROFS`, else the op. **`ftruncate(fd, length)`** (`sys_ftruncate`): `-EBADF`; not open
  for writing, no node or a negative length → `-EINVAL` (Linux); the offset never moves.
  **`truncate(path, length)`**: a negative length `-EINVAL`, `user_path_copy`, `vfs_lookup`,
  `vfs_truncate`. libc: `ftruncate`/`truncate` in `<unistd.h>`. **`O_CREAT`** (`0x40`) /
  **`O_EXCL`** (`0x80`), Linux's values: `vfs_open(path, flags, mode, &file)` takes the
  permissions of a created file. A lookup giving `-ENOENT` with `O_CREAT` → `vfs_create(path,
  mode)`: a trailing `/` → `-EISDIR`; the last component is the name (a pointer into the path
  and a length, over `VFS_NAME_MAX` → `-ENAMETOOLONG`), the rest (its `/` kept) is copied into
  a `kmalloc`'d string and looked up (through mounts); not a directory → `-ENOTDIR`, no
  `create` node op → `-EROFS` (initrd, devfs), else `create(dir, name, length, mode & 07777,
  &node)`. A create giving `-EEXIST` without `O_EXCL` (made meanwhile) is retried as a lookup
  once: a dangling symlink is `-ENOENT` to look up and `-EEXIST` to create (its name is
  taken), so a loop would never end (Linux creates the file the link names: debt). An existing file with `O_CREAT | O_EXCL` → `-EEXIST`; `O_EXCL`
  alone is ignored (POSIX leaves it undefined, Linux ignores it). The new node then goes
  through the usual checks (`O_TRUNC` on it is a no-op). `sys_open` and `sys_mkdir` take the umask's bits off the mode first. libc: `open` reads its
  `mode_t` with `va_arg` only with `O_CREAT`; `creat(path, mode)` = `open(path, O_WRONLY |
  O_CREAT | O_TRUNC, mode)` (an existing file keeps its mode). **`vfs_unlink(path)`**
  (`sys_unlink`, libc `unlink`): a path ending in `/` is looked up whole (a file → the
  lookup's `-ENOTDIR`, a directory → `-EISDIR`); else `vfs_lookup_parent` (shared with
  `vfs_create`: the last component as a pointer and a length, the parent looked up through
  mounts, `-ENOENT` for an empty path, `-EISDIR` for a trailing `/`, `-ENAMETOOLONG`,
  `-ENOTDIR`), then the parent's
  `unlink` node op (`-EROFS` without one: initrd, devfs). A name is removed; the file goes
  when it has no names and no references (an open file stays usable). **`O_APPEND`**
  (`0x400`, Linux's 02000): a regular file's open gets `FILE_APPEND`; `vfs_file_write` then
  passes `VFS_APPEND` (`UINT64_MAX`) as the offset, which the file system turns into the
  size under its own lock (two appenders never write at the same place), and sets the
  offset to the size after the write. Ignored on devices and disks. **`vfs_mkdir(path,
  mode)`** / **`vfs_rmdir(path)`** (`sys_mkdir`/`sys_rmdir`, libc `mkdir` in `<sys/stat.h>`,
  `rmdir` in `<unistd.h>`): a trailing `/` suits both (`vfs_path_trimmed` copies the path
  without it, `"/"` staying `"/"`), then `vfs_lookup_parent` and the parent's `mkdir`/`rmdir`
  node op (`-EROFS` without one). `mkdir` of a path that already looks up → `-EEXIST` first
  (also `/` and the initrd's directories). `rmdir`: `"/"` → `-EBUSY`, a last name `.` →
  `-EINVAL` (POSIX), `..` → `-ENOTEMPTY` (Linux), decided by the VFS so a file system is
  never asked to remove a directory from itself (ext2 would lock the same node twice).
  **`vfs_rename(old, new)`** (`sys_rename`, `SYS_RENAME` 53, D10g; mlibc's `Rename` sysdep,
  C's `rename` in `<stdio.h>`): both paths trimmed; `"/"` → `-EBUSY`; a trailing `/` on
  either → `old` must be a directory (`-ENOTDIR`); both parents by `vfs_lookup_parent`; a last
  name `.` or `..` → `-EBUSY` (Linux); different `dev` → `-EXDEV` (18, "Invalid cross-device
  link": `mv` copies instead); no `rename` op → `-EROFS` (initrd, devfs); a mount point on
  either side → `-EBUSY`; then the old parent's `rename` op. A node's `parent` can change now,
  so it is read and held under the node's spinlock (`vfs_node_parent`, used by `vfs_lookup`'s
  `..` and `vfs_getcwd`) and swapped the same way (`vfs_node_set_parent`, the old parent put
  after the lock). **`vfs_set_attributes(node, attributes)`** (D10g; Linux's `setattr`): a
  `vfs_attributes_t` with a `which` mask (`VFS_SET_ATIME`, `_MTIME`, `_MODE`, `_UID`, `_GID`)
  and the fields it names; `which` 0 → 0, nothing changes; no
  `set_attributes` op → `-EROFS` (initrd, devfs, read-only ext2); else the VFS sets `ctime` to
  `clock_seconds()` on a copy and calls the op. **`utimensat(dirfd, path, times, flags)`**
  (`sys_utimensat`, `SYS_UTIMENSAT` 54, `files.c`; mlibc's `Utimensat` sysdep, which `utime`,
  `utimes`, `futimes`, `futimens` and `utimensat` all reach): an unknown flag → `-EINVAL`;
  `times` 0 → both now, else two `mihos_timespec`s (`-EFAULT`), each `MIHOS_UTIME_NOW` → now,
  `MIHOS_UTIME_OMIT` → its bit cleared, else `tv_nsec` outside 0–999 999 999 → `-EINVAL`, the
  seconds kept (`utime_make`); checked before the lookup, as Linux. The node
  (`path_node`, shared with chmod and chown; `fd_node` for an fd's own): a NULL path
  (futimens, only here) or `""` with `AT_EMPTY_PATH` → `dirfd`'s file (`-EBADF`); a relative path from a real `dirfd` → `-ENOSYS` (no `*at` lookups); else
  `vfs_lookup` (`""` → `-ENOENT`); with `AT_SYMLINK_NOFOLLOW`, `vfs_lookup_link`: a symlink
  as the last name gets the times itself (ext2; the initrd's is `-EROFS`). `AT_FDCWD` (-100), `AT_SYMLINK_NOFOLLOW` (0x100), `AT_EMPTY_PATH` (0x1000,
  `_GNU_SOURCE` in mlibc's `<fcntl.h>`) are in `uapi/mihos/fcntl.h`, `MIHOS_UTIME_*` in
  `uapi/mihos/stat.h`, all Linux's values. **`fchmodat(dirfd, path, mode, flags)`** (58) and
  **`fchownat(dirfd, path, uid, gid, flags)`** (59; D10g batch 8): one call per family, as Linux's
  `fchmodat2` and `fchownat` (mlibc's `chmod`/`fchmod`/`fchmodat` and
  `chown`/`lchown`/`fchown`/`fchownat`); a NULL path → `-EFAULT`. chmod takes 07777 and refuses
  a symlink itself (`-EOPNOTSUPP`, as Linux); chown leaves an id given as -1 (both: nothing
  changes, not even ctime, where Linux sets it; POSIX allows either). A file's new owner or
  group clears set-user-id, and set-group-id if the group may execute it, root included (Linux's
  rule; in `ext2_set_attributes`, under the node's lock). **`umask(mask)`** (60): 0777 kept, the
  old one returned; `process_create_init` sets 022, fork and spawn copy it
  (`process_files_inherit`), exec keeps it. Directories open (listed with
  `getdents`); reading one gives `-EISDIR`. `vfs_read`: a directory → `-EISDIR`, a node without
  a `read` op (character devices, read through their `file_ops`) → `-EINVAL`. A block device is
  read like a file: `lseek` works on it, since only `VFS_CHARDEV` is refused.
- **`open(path, flags, mode)`** (`sys_open`, the mode passed on to `vfs_open`): the path copied into a `kmalloc`'d `VFS_PATH_MAX` (4096)
  buffer (`-E2BIG` → `-ENAMETOOLONG`, `-EFAULT`), freed on every path; `vfs_open` (`O_DIRECTORY`:
  a file gives `-ENOTDIR`, for `opendir`; without it directories and files both open);
  `process_fd_install` (lowest free fd, `-EMFILE` → `file_put`, which frees the file and puts the
  node). **`lseek(fd, offset, whence)`** (`sys_lseek`): `-EBADF`, `-ESPIPE` without a node, on
  a character device or a pipe (Linux lets `/dev/null` "seek"; one rule is simpler); under
  `position_lock`, base 0 / `offset` / `node->size` (bad whence → `-EINVAL`); a result below 0 is
  `-EINVAL`, checked before adding (`offset < 0 && -(offset + 1) >= base`); past the end is allowed
  (reads give 0). `read` and `close` are unchanged: `sys_read` reads one 256-byte chunk per call (a
  short read).
- **`getdents(fd, buffer, size)`** (`sys_getdents`): `-EBADF`, `-ENOTDIR` without a node (the
  console) or on a file. A directory's `offset` is an **entry index** (not bytes), so `lseek` to 0
  rewinds it. `size` is capped at a page (a short result) and the records are built in a
  **`kzalloc`'d** buffer (the padding is copied out too: no stale kernel bytes). Under
  `position_lock`: `vfs_file_getdents(file, buffer, size, &next)` (in `vfs.c`, never sees user
  pointers) packs entries from `offset` on, `address_space_write`, and only then `offset = next`,
  so `-EFAULT` loses no entries. Record (uapi `<mihos/dirent.h>`, `struct mihos_dirent`):
  `d_ino` (u64), `d_reclen` (u16), `d_type` (u8: `MIHOS_DT_CHR` 2 / `MIHOS_DT_DIR` 4 / `MIHOS_DT_BLK` 6 /
  `MIHOS_DT_REG` 8), `d_name`
  `'\0'`-terminated at offset 11; `d_reclen = ALIGN_UP(11 + length + 1, 8)` so every `d_ino` is
  8-aligned. Returns bytes, 0 at the end, `-EINVAL` if the first record does not fit (Linux).
- **`stat(path, st)` / `lstat(path, st)` / `fstat(fd, st)`** (`sys_stat`, `sys_lstat`
  (`SYS_LSTAT` 55), `sys_fstat`): `stat` and `lstat` share `stat_path(path, st, follow)`: the
  path copied with `user_path_copy` (shared with `sys_open`: a `kmalloc`'d `VFS_PATH_MAX`
  buffer, `-E2BIG` → `-ENAMETOOLONG`), `vfs_lookup` (stat) or `vfs_lookup_link` (lstat: a
  symlink as the last name is reported itself, `MIHOS_S_IFLNK` 0120000, its size the
  target's length), `vfs_stat` into a kernel `struct mihos_stat`, then `address_space_write`
  (`-EFAULT`); the path and node go through `release_with`. mlibc's `Stat` sysdep takes
  `SYS_LSTAT` for `AT_SYMLINK_NOFOLLOW`. **`readlink(path, buffer, size)`** (`sys_readlink`,
  `SYS_READLINK` 56; mlibc's `Readlink` sysdep, which `realpath` uses with lstat): `size` ≤ 0
  → `-EINVAL`; `vfs_lookup_link`; not a symlink → `-EINVAL`; the target cut to `size`, no
  `'\0'`, returns the bytes written (Linux). `fstat`: `-EBADF`, then `vfs_stat` of
  `file->node` (every open file has one; a pipe's is its anonymous `VFS_FIFO` node).
  The ABI (uapi `<mihos/stat.h>`): fixed-width fields with an explicit `__pad0`, Linux's x86-64
  `struct stat` layout; `MIHOS_S_IFMT`/`IFDIR`/`IFCHR`/`IFBLK`/`IFREG`/`IFIFO` (octal, Linux values) in the high
  bits of `st_mode`, permissions in the low 12. **`vfs_stat(node, st)`** zeroes everything, then
  `st_ino`, `st_mode` = type bits | `node->mode`, `st_nlink` = `node->nlink` (1 for the initrd and devfs; also what tools
  read as "not counted" for directories), `st_size` (0 for character and block devices, as on
  Linux: a disk's size comes from `lseek(SEEK_END)`, which uses `node->size`), `st_blksize` =
  `PAGE_SIZE`, `st_blocks` in 512-byte units (0 for devices), `st_atim`/`st_mtim`/`st_ctim` = `node->atime`/`mtime`/`ctime` (seconds, `tv_nsec` 0), `st_dev` = `node->dev`,
  `st_rdev` = `node->rdev`, `st_uid`/`st_gid` = `node->uid`/`gid` (0 outside ext2).
- **Console backend** (`driver/console.c`): `console_init` registers `console` in devfs (5:1,
  `0600`, Linux's numbers and mode) with the console's `file_ops`; `console_open`, once `/`
  and `/dev` are mounted (Linux's `console_on_rootfs`), `vfs_open`s
  `/dev/console` read-write for itself and keeps that reference forever. `console_file()`
  (a panic before `console_open`) returns a new reference to that one file; init gets it three times, as fds 0, 1 and 2 (one
  open file shared, as if `dup`ed: Linux opens `/dev/console` once for init and dups it).
  Its `ioctl` answers `TIOCGWINSZ` (`SCREEN_HEIGHT` × `SCREEN_WIDTH`, no pixels) and gives
  `-ENOTTY` for anything else, like Linux's tty layer.
- **Pipes** (`fs/pipe.c`, `include/fs/pipe.h`):
  ```text
  fds[0] ──▶ file_t (FILE_READ)  ─┐  private, node  ┌──▶ pipe_t { base: vfs_node_t VFS_FIFO,
  fds[1] ──▶ file_t (FILE_WRITE) ─┘ ───────────────┘     lock, buffer[4096] ring, read_count,
                                                         write_count, readers, writers,
                                                         readable, writable (wait queues) }
  ```
  A `pipe_t` embeds its node (`base`, `PIPE(node)` back): `VFS_FIFO`, mode `0600`, `st_dev` from
  one `vfs_dev_alloc` at boot (`pipe_init`, after `mem_devices_init`: Linux's hidden `pipefs`),
  `ino` from a counter under `pipe_ino_lock`; no name, never in a directory. Both ends use
  `pipe_file_ops` with `private` = the pipe; each holds one node reference (`vfs_node_init`'s
  for the reader, `vfs_node_get` for the writer). The ring: `read_count`/`write_count` only
  grow (empty: equal; full: 4096 apart; index `% PIPE_SIZE`), all under the pipe's spinlock,
  sleeping through `wait_queue_sleep_locked` (the console's pattern). **Read:** `count` 0 → 0;
  waits while empty and `writers > 0`; takes what is there (a short read), wakes `writable`;
  empty with no writer → 0, EOF. **Write:** a write of up to `PIPE_ATOMIC` (4096, POSIX's
  `PIPE_BUF`) waits until all of it fits, so it never interleaves with another; a bigger one
  goes in as room appears (one byte is enough); no reader → `-EPIPE`, or the bytes written so
  far; wakes `readable`. `readers`/`writers` count open **`file_t`** ends, not fds (`dup` and
  spawn share one): `pipe_file_release` (the file's last put) lowers its count and wakes the
  other side, so a blocked reader sees EOF and a blocked writer `EPIPE`. `file_put` then puts
  the node; the last one runs `pipe_node_release`, freeing the buffer and the pipe. A pipe
  refuses `lseek` (`-ESPIPE`), `truncate` (`-EINVAL`), `getdents` (`-ENOTDIR`), `ioctl`
  (`-ENOTTY`, so `isatty` 0). `EPIPE` 32 added (`"Broken pipe"`).
- **`ioctl(fd, request, arg)`** (`sys_ioctl`): `-EBADF`; no `ioctl` op in the file's ops →
  `-ENOTTY` (initrd files, directories, `/dev/null`, `/dev/zero`). A request encodes its
  argument (uapi `<mihos/ioctl.h>`, Linux's asm-generic `_IOC` layout: bits 31–30 direction,
  `MIHOS_IOC_WRITE` 1 user → kernel, `MIHOS_IOC_READ` 2 kernel → user; 29–16 size; 15–8 a type
  letter; 7–0 a number; `MIHOS_IOR`/`MIHOS_IOW` build them), so the syscall layer does every
  copy: a zeroed `IOCTL_ARG_MAX` (256) stack buffer (bigger → `-EINVAL`), copied in for WRITE,
  the op called with that kernel buffer, copied out for READ only when it returned `>= 0`
  (`-EFAULT`). Requests: `MIHOS_TIOCGWINSZ` = `MIHOS_IOR('T', 0x13, struct mihos_winsize)`
  (`ws_row`, `ws_col`, `ws_xpixel`, `ws_ypixel`, `uint16_t` each).

### Programs and the ELF loader (`exec/`, `init.c`, `user/`)

```text
user/tests/hello ─build─▶ <build/x86_64-pc/>sysroot/usr/tests/hello ─grub/Makefile─▶ initrd.tar (usr/tests/hello)
  ─ISO /boot/initrd.tar─▶ module "initrd" ─▶ initrd_init: tree of nodes ─▶ root_init mounts it as "/"
  (or, with root=, part.img's partition 1 holds the same tree as ext2: staging/root, mke2fs -d)
  ─▶ vfs_lookup("/usr/tests/hello") / vfs_read_file (kmalloc'd copy)
init_start ─▶ vfs_read_file("/sbin/init") ─▶ argv = {"/sbin/init", init's words} ─▶ exec_load
           ─▶ process_create_init (pid 1) + console fds 0-2 + start ─▶ process_wait ─▶ halt
/sbin/init ─fork, exec─▶ /usr/tests/run ─spawn─▶ each test ─waitpid─▶ compare with its table
```

- **User build** (`user/Makefile`): every directory under `bin/`, `sbin/` and `tests/` is a program
  (discovered, no list), one static ELF each, linked as `crt0.o` (first: holds `_start`) + the
  program's objects + `-lc -lgcc`, with `USER_CFLAGS` and `max-page-size=4096`. `user/include/` is on
  the include path (shared headers such as `test.h`). `user.ld` puts text (RX), rodata (R) and
  data+bss (RW) in separate `PHDRS` segments, each on its own page at `USER_BASE`.
- **Install by category:** `bin/x` → `<sysroot>/bin/x`, `sbin/x` → `<sysroot>/sbin/x`,
  `tests/x` → `<sysroot>/usr/tests/x` (the build tree keeps `.elf`; installed programs have none).
- **Initrd build** (`grub/Makefile`): `bin/`, `sbin/` and `usr/tests/` of the sysroot (not headers
  or libraries; leftover `*.elf` skipped) are copied to a staging folder and packed with
  `tar --format=ustar --owner=0 --group=0 --numeric-owner --sort=name`, together with the empty
  `MOUNT_POINTS` directories (`dev/`, mode 0755). The top-level operands go through
  `$(sort ...)`: `--sort=name` only orders what is inside each one, and the initrd lists
  entries in archive order (the tests expect `bin dev sbin usr`). The Makefile is a
  prerequisite of the archive, so a layout change repacks it. The ISO is rebuilt from
  scratch: `/boot/mihos.kernel`, `/boot/initrd.tar`, `/boot/grub/grub.cfg`.
- **`grub.cfg`**: each entry is `multiboot2 /boot/mihos.kernel [name=value ...] <init's
  arguments>` (GRUB passes the words after the kernel path as the command line, without the
  path) and, live, `module2 /boot/initrd.tar initrd`. A new program needs no line. Entries by
  `--id`: `tests` (the default), `interactive`, `shell`, and from the disk (`root=hdb1`, no
  module) `tests-disk` (`once /usr/tests/run disk`) and `shell-disk`. A scripted run picks
  one with no menu: GRUB's `smbios` reads the SMBIOS product name (type 1, string 5), and
  `mihos-entry:<id>` (QEMU's `-smbios type=1,product=...`, `run-tests.sh`) sets `default`
  to that id and `timeout` 0; Bochs and real machines have another name, so they get the menu.
  `hdb1` is QEMU's name; with part.img as Bochs's `ata1-master` it is `hdc1` (edit the entry).
- **Modules** (`boot_info.modules[]`, Multiboot2 tag 3): physical `[start, end)` plus the whole module
  string as `name`, copied with `strlcpy` (the Multiboot2 structure is not protected after boot).
- **Initrd** (`fs/initrd.c`): `initrd_init(info)` (called by `root_init`, only without
  `root=`) finds the module named `initrd` (first word of its string; none → `NULL`), then walks every ustar header once: magic `ustar`, checksum (the 512 bytes summed
  with the checksum field counted as spaces), octal size (`tar_parse_octal`: optional leading spaces,
  digits up to a NUL/space), and data inside the module (`size > initrd_size - data` → panic). A
  corrupt archive panics, so the build trusts it: `tar_next` steps header + data rounded to 512,
  stopping at a zero block. Then the tree: `initrd_node_t` embeds a `vfs_node_t` (`INITRD_NODE`
  = `list_container`) plus a `kmalloc`'d name, `data` (files: a pointer into the archive, never
  copied or freed) and `children`/`child_link` lists. `initrd_add_entry` rebuilds each entry's path
  (`prefix/name`, `%.*s` since a full 100-byte field has no NUL), walks it with `vfs_path_next`
  looking one component ahead: every component before the last is a directory, found or created
  (`initrd_find_or_create_dir`, `mkdir -p`: tar lists `usr/tests/` but never `usr/`), the last is the file
  (type `'0'`/`'\0'`), directory (`'5'`) or symlink (`'2'`: a `VFS_SYMLINK` node whose
  `data` points at the header's `linkname`, its size `strnlen` of the 100 bytes; read by
  `initrd_readlink`); other types are skipped; a name that is both a file
  and a directory, or a file listed twice, panics. The root is its own parent, returned with
  one reference (the caller mounts it).
  Ops: `lookup` (linear search of `children`, returns a new reference), `read` (copies
  `min(count, size - offset)` from `data`), `readdir` (index 0 `.` = the node, 1 `..` =
  `parent`, then the children in archive order, walking the list from the start each call), no
  `release` (the tree lives for the whole run). Each entry's `mode` (`& 07777`) and `mtime`
  (both octal, `tar_parse_octal`; bad → panic) go to the node the entry describes, set after the path
  walk, so a directory made by "mkdir -p" (`usr/` before `usr/tests/`) gets its own values when
  its `'5'` entry comes; directories never listed (`/usr`) and the root get `0755`, mtime 0.
  Inode numbers come from a counter in
  `initrd_node_create` (root 1); a name longer than `VFS_NAME_MAX` panics.
- **VFS** (`fs/vfs.c`, `include/fs/vfs.h`):
  ```text
  fd ─▶ file_t (open file: ops, flags; offset later) ─▶ vfs_node_t (the file) ─▶ file system
  ```
  `vfs_node_t`: `type` (`VFS_FILE`/`VFS_DIRECTORY`), `size`, `ino` (inode number), `mode`
  (permission bits only; `vfs_stat` adds the type), `mtime` (seconds since 1970, 0 unknown),
  `dev` (the file system's id from `vfs_dev_alloc`, never 0; `st_dev`), `mounted_root` (on a mount
  point: the root mounted there), `mount_point` (on a mounted root: the directory it hides), `ops`,
  `parent` (for `..`), `refs` under `lock`; no name: a name belongs to the directory entry, not
  the file (hard links later). `vfs_node_ops_t`: `lookup(dir, name, length, &child)` (name not
  terminated: a pointer into the path), `read(file, buffer, count, offset)` (bytes, 0 at the end,
  or -errno), `readdir(dir, index, &entry)` (entry number `index` into a `vfs_dirent_t` {`ino`,
  `type`, `length`, `name[256]`}: 1, 0 past the last, or -errno; each file system emits `.` and
  `..` itself at 0 and 1, as ext2 stores them on disk; no nodes are created for a listing),
  `release` (after the last `put`; NULL: never freed). `vfs_node_put` decrements under the lock
  and calls `release` after it. `vfs_node_tryget` takes a reference only if there is one (a
  cache's lookup: at 0 the release is on its way, so a node never comes back from 0 and each
  `release` runs once; Linux's `igrab`). `nlink` (1 unless the file system counts links, as
  ext2 does) goes to `st_nlink`. `vfs_path_next(&p, &length)`: skips any `/`, returns a component
  as pointer + length, no copy (a non-writing `strtok_r`). `vfs_lookup(path, &node)`: starts
  at `vfs_lookup_start(path)`, the root for an absolute path or a kernel thread, else the
  calling process's `cwd` (`""` → `-ENOENT`, POSIX); `vfs_lookup_parent` gives a bare name
  the parent `.`, so `open("x", O_CREAT)`, `mkdir`, `unlink` and `rmdir` work relative too.
  `vfs_getcwd(buffer, size)` rebuilds the path from the end of the buffer: from `cwd` up, it
  climbs out of a mounted root through `mount_point`, finds its name in the parent's
  `readdir` by inode number (the dots skipped; the same file system after the climb), and
  puts `/name` in front; a directory that is no longer in its parent (removed) →
  `-ENOENT`, too long → `-ENAMETOOLONG`; at the root itself the path is `/`. Holds exactly one
  reference per step (gets the next node, puts the current one, a single `put` on every exit);
  `.` keeps the node, `..` takes `parent`; a component longer than `VFS_NAME_MAX` (255) →
  `-ENAMETOOLONG`, a file before another component → `-ENOTDIR`, a file with a trailing `/` →
  `-ENOTDIR` (POSIX). Returns a new reference. `vfs_read` checks the type (`-EISDIR`),
  `vfs_readdir` too (`-ENOTDIR`).
  **Symlinks** (D10g batch 5): `VFS_SYMLINK` nodes with a `readlink` op (`vfs_readlink`: not a
  link → `-EINVAL`; `MIHOS_DT_LNK` 10 in listings). `vfs_lookup` and `vfs_lookup_link` are
  both `vfs_walk(path, follow_last)`: a link met before the last name, or as the last with
  `follow_last` (lookup) or a `/` after it (`link/`), is replaced in the path by its target
  (`vfs_link_path`: target + the rest, a new `kmalloc`'d path, the old one freed), and the
  walk goes on from the link's directory (relative target) or the root (absolute). An empty
  target → `-ENOENT`; past `VFS_LINKS_MAX` (40, Linux's) → `-ELOOP` (40); too long →
  `-ENAMETOOLONG`. A loop, not recursion: 40 nested walks on a 16 KiB kernel stack were the
  risk. The trailing-`/` check applies to the final path, so `hello/` through a link is
  `-ENOTDIR` too. Everything else follows (open, chdir, mkdir's "exists" check); unlink,
  rmdir and rename act on the link's own name through `vfs_lookup_parent`.
  **`vfs_symlink(target, path)`** (`sys_symlink`, `SYS_SYMLINK` 57, D10g batch 6; mlibc's
  `Symlink` sysdep, `symlink()`, busybox `ln -s`): an empty target or path → `-ENOENT`; the
  name looked up without following (`vfs_lookup_link`) → `-EEXIST` first, before `-EROFS`, as
  Linux (a dangling link's name is taken too); a trailing `/` → `-ENOENT` (a link is never a
  directory); `vfs_lookup_parent`; no `symlink` op → `-EROFS` (initrd, devfs); then the
  directory's `symlink(dir, name, length, target, target_length)` op. The target is never
  looked up. ext2's `ext2_symlink` (writable volumes only): a target of a block or more
  (≥ 1024 here: it and its `'\0'` must fit one block) → `-ENAMETOOLONG`; under the
  directory's lock the same refusals as create (`EXT2_INDEX_FL` → `-EROFS`, removed →
  `-ENOENT`, taken → `-EEXIST`); `ext2_inode_alloc`, `ext2_inode_init(EXT2_S_IFLNK | 0777, 1
  link)` (Linux ignores a link's mode), `ext2_node_get`; the target stored
  (`ext2_symlink_store`: ≤ 59 characters into `i_block`, a fast link, the rest of the 60
  bytes left 0; longer through `ext2_write` into a data block, a slow link), then the name
  (`EXT2_FT_SYMLINK`), so no record points at a link without its target. A failure after
  the node exists marks it (`nlink` 0, `free_on_release`) and the put, after the directory's
  lock, frees it.
  `vfs_read_file(path, &data, &size)`, relative paths included (spawn runs `./hello`): the whole file in a `kmalloc`'d buffer (loops on `read`;
  0 before the end → `-EIO`), the outputs set only on success. Open files: see Files.
  **Mounts:** `vfs_mount(path, root)` looks the directory up (`-ENOENT`/`-ENOTDIR` pass
  through; a file → `-ENOTDIR`; `/` or an already mounted directory → `-EBUSY`: lookup has
  crossed into the existing root, so "mounted" shows as landing on a node with `mount_point`), then
  `point->mounted_root = root`, `root->mount_point = point`, and keeps a reference on both forever (no
  unmount; mounts happen at boot, so no lock). A mount point cannot be removed: `vfs_rmdir`
  answers `-EBUSY` when the path looks up to a node with `mount_point` (`vfs_is_mount_point`),
  after the read-only check (`-EROFS` first, as Linux; on a writable root `/mnt` and `/dev`
  are empty directories ext2 would remove). `vfs_lookup` crosses **down** after every step
  (`while (node->mounted_root)`: get the root, put the point; stacked mounts work), and `..` first
  climbs **out** (`while (up->mount_point) up = up->mount_point`, no references needed: pinned by the
  mounts), then takes `parent`. Readdir does not follow mounts: `/` lists the initrd's `dev`
  (its inode), and devfs's `..` is its own root, as on Linux.
  ```text
  initrd /            devfs (st_dev 2)
  ├── bin/ sbin/ usr/
  └── dev/ ─mounted_root─▶ (root, ino 1) ─mount_point─▶ dev/
  ```
- **devfs** (`fs/devfs.c`, `include/fs/devfs.h`): `devfs_init()` after `mm_init`
  takes a dev id, makes a static root (`VFS_DIRECTORY`, ino 1, `0755`, its own
  parent, never released); devices register into it from then on. `devfs_mount()`, after
  `root_init` (the mount point is in the root), `vfs_mount`s it on `/dev` (panics if that fails). `lookup` →
  `-ENOENT` and `readdir` → `.`/`..` only, until devices register (step (b)).
  **Devices:** `devfs_register(name, mode, rdev, &file_ops)` (boot time, no lock): `NULL`,
  empty, over `VFS_NAME_MAX` or containing `/` → `-EINVAL`, already there → `-EEXIST`; a
  `kzalloc`'d `devfs_node_t` (embeds the `vfs_node_t`, plus a `kmalloc`'d name and a `device_link`
  link) of type `VFS_CHARDEV` with devfs's `dev`, the next inode (from 2), `mode & 07777`,
  `rdev`, `device_ops` = the driver's ops, parent the root, appended to `devfs_devices`. Device
  nodes have an all-NULL ops table (the VFS never looks up, reads or lists through a device;
  never freed). `lookup` and the duplicate check share `devfs_find`; `readdir` lists the dots
  (directories), then the devices from index 2 in registration order.
- **Character devices** (`VFS_CHARDEV`): `vfs_node_t.rdev` (`MIHOS_MKDEV(major, minor)`: major
  in the high 32 bits, uapi `<mihos/stat.h>`) and `device_ops` (Linux's `i_fop`). `vfs_stat`:
  `S_IFCHR` + `st_rdev`, size 0; `getdents`: `MIHOS_DT_CHR` (2). Two helpers map the node type,
  `vfs_mode_type` (`st_mode` bits) and `vfs_dirent_type` (`d_type`): the two number the types
  differently. `read`/`write` need nothing new: they dispatch through `file->ops`.
- **Memory devices** (`driver/mem.c`, Linux's major 1): `mem_devices_init()` after
  `devfs_init` registers `null` (1,3: reads 0, swallows writes) and `zero` (1,5: reads zeros,
  swallows writes), both `0666`; failing panics. The drivers see kernel buffers only
  (`sys_read`/`sys_write` copy in 256-byte chunks).
- **`elf_load(space, image, size, &entry, &end)`** (`exec/elf.c`): validates `ELF64`, little-endian,
  version, `ET_EXEC`, `e_machine == ELF_MACHINE` and that the program header table is inside the
  image; for every non-empty `PT_LOAD` (empty ones, e.g. an unused RW segment, are skipped) checks the
  file range and that memory lies in `[USER_BASE, USER_TOP)`, maps whole pages (`PF_W`/`PF_X` →
  `MMU_WRITE`/`MMU_EXEC`; readable is implied) and copies `p_filesz` bytes to `p_vaddr` (`.bss` stays
  zero: frames are zeroed). The entry must be inside an executable segment. Returns `-ENOEXEC` /
  `-ENOMEM`, sets `entry` and `end` (page-aligned end of the highest segment) only on success, never
  creates a process. On error the caller destroys the
  space. Every bound is a subtraction after a `<=` check; `p_vaddr > USER_TOP` is rejected **before**
  `USER_TOP - p_vaddr`, which would wrap and let a segment map into the kernel half.
- **`exec_load(image, size, argv, envp, &space, &entry, &stack)`** (`exec/exec.c`): new space +
  `elf_load` + `stack_build` (its `address_space_write`s create the stack's first pages, so a
  failure there is `-ENOMEM`; strings and vectors together ≤ `ARGS_MAX`, 16 KiB); on success
  `heap_start = brk = end`, so the heap starts empty on the page after `.bss`. `argv`/`envp` are
  kernel vectors of kernel strings (constants from the runner, copies from `spawn`). Frees
  everything on error.
- **Initial stack** (`stack_build`, System V x86-64):
  ```text
  USER_STACK_TOP  argv and envp strings (packed, in order)
                  padding
                  0, 0                 auxiliary vector: AT_NULL only
                  NULL, envp[envc-1] .. envp[0]
                  NULL, argv[argc-1] .. argv[0]
  rsp (16-aligned) argc
  ```
  Strings at the top, `sp = ALIGN_DOWN(strings - words * 8, 16)`; the pointer vector is built in a
  `kmalloc`'d buffer (string addresses are known while writing the strings) and written once.
  Everything ≤ `ARGS_MAX` (a quarter of the stack) or `-E2BIG`.
- **`init_start(arguments)`** (`init.c`): `vfs_read_file("/sbin/init")` (error → panic; the copy is
  never freed: `program_run` returns only when init exits, then the kernel panics), copies
  init's part of the command line (`kernel_args.init_args`) into a `BOOT_CMDLINE_MAX` buffer, `argv[0] = "/sbin/init"`, then splits the
  copy in place at spaces into `&argv[1]` (`args_split`, at most `INIT_ARGS_MAX - 1` words; 8
  entries with the path), `program_run`s it (cannot start → panic) and panics if it ever returns
  (`init exited with status N`): init stops the system only through `SYS_REBOOT`.
  `program_run(image, size, argv, &status)` = `exec_load` (`envp = {"PATH=/bin"}`) +
  `process_create_init` + console on fds 0–2 + start at the built stack + wait + release; returns a
  negative errno (cleaning up) when the program cannot start.
- **`/sbin/init`** (`user/sbin/init`, pid 1): `argv[1]` is the mode, `&argv[2]` the command
  (already NULL-terminated), started with init's `envp`. Never returns from `main`: everything ends
  in `halt()` (`fflush`, `reboot(RB_HALT_SYSTEM)`; if refused, prints `errno` and spins).
  - `once`: start, `wait(-1)` until the command's pid comes back (other pids are reaped orphans),
    print `init: <command> exited with status N` (or `killed by signal N`), halt.
  - `respawn`: the same wait loop, then start again: quietly after an exit (`exit`, Ctrl+D: a new
    shell, like a new login), with a message after a kill; `CRASHES_MAX` (5) kills or failed
    starts (status 127) in a row (reset by a clean exit) → `keeps crashing, giving up` and halt.
  - Unknown mode or no command → usage line and halt. A failing `fork` or `wait` → halt.
  - Orphans the kernel hands to init come back through the same `wait(-1)` loops and are reaped.
- **`/usr/tests/run`** (`user/tests/run`): the automatic set is every regular file in
  `/usr/tests` (found with `readdir`, sorted by name with an insertion sort) except `.`-names,
  `run` and the `interactive[]` names, which run only with the `interactive` argument. Expected
  status 0 unless listed in `special[]` (`hello` 42, `abort` 134, `cxx` 42); a new test
  needs no line. Names are `strdup`'d and the directory closed **before** the first spawn (tests
  inherit fds; `files`/`dirs` expect fd 3 free). An unopenable or empty directory, more than
  `TESTS_MAX` (64) tests, or a `special[]` name not found is a `FAIL` (so `0 passed, 0 failed`
  never passes). Spawns each test with `argv = {path}` and `environ`, passes
  when `WIFEXITED` and `WEXITSTATUS == expected` (so expected statuses are 0..255), prints
  `test <path>: ok` / `FAIL (...)` and `tests: N passed, M failed`, exits with the failures.
- **Test programs** (`user/tests/`, `user/include/test.h`): `CHECK(expr)` prints
  `FAIL line N: expr` to stdout and counts; `main` returns `test_status()` = failed checks.
  - `hello`: prints nothing, returns `status + zero` from a `.data` 42 and a `.bss` 0 (expected 42: checks the copy
    and the zeroing).
  - `stdio`: the body runs twice. First in a child (itself, `child`) whose stdout and stderr
    are one pipe, read back and compared exactly: a pipe is not a terminal, so stdout is fully
    buffered (`3 stderr first`, then the rest at exit's flush, `5 flushed by exit` last). Then
    on the console, line-buffered, checked by eye (`1`, `3`, `2 no newline... 4`, `checks: …`,
    `5 flushed by exit` last, only via `exit`). Return values, `ferror` + `EBADF` after `close(2)`.
  - `shell`: `/bin/sh` on 35 scripts, each written into a pipe that becomes its stdin (written
    and its write end closed before the spawn, or the shell would inherit it and never see
    EOF), stdout and stderr in a pipe each, `PATH=/bin` and `GREETING` in its environment; both
    outputs and the status compared exactly. No banner or prompt; quotes and escapes; `$NAME`,
    `"$NAME"`, unset, a lone `$`, `$$` (the spawned pid); `$?` after `hello` (42), not found
    (127, the message on stderr) and `abort` (134, with its "killed by signal 6"
    line); errors that carry `strerror(ENOENT)` expect the libc's own words; `pwd`/`cd`/`echo` interleaved in order (the shell's flush); failing builtins and
    the last status at EOF; `exit 7` stopping the script, `exit` keeping 127; blank lines and
    a last line without `'\n'`; `!!` left alone; an unmatched quote skipping one line; an
    empty script. Pipelines: into `cat`, with and without spaces, chains up to the longest (8),
    a quoted or escaped `|` as a word, a script piped into `sh`, `cat /dev/null - /dev/null`,
    the order with the commands around it, the last command's status (`echo x | hello` 42,
    `hello | cat` 0), not found first (0) and last (127), `cat`'s error and status 1, the three
    syntax errors with the script going on, 9 commands refused. A directory as a command (126).
    Builtins in a pipeline: `pwd | cat` with nothing printed twice, `cd` and `exit` changing only
    their copy of the shell, `cd`'s failure through `wait`. `cat hello | nope` ends, `SIGPIPE`
    killing `cat` silently (a regression hangs the suite here). `/usr/tests/hello` (28 KB, over a pipe's buffer, full
    of `'\0'`) through three `cat`s, byte for byte. fd 3 free at the end.
  - `brk`: heap on the page after the program's end (`_end`, which `user.ld` provides), exact unaligned break, zeroed pages after shrink and regrow,
    `ENOMEM` past the limit / on wrap / below `heap_start`, a 32 KiB stack array.
  - `malloc`: what C and POSIX promise on any allocator (D10c): the alignment promised for the
    size and no overlap over 15 sizes, 1000 rounds of malloc/free, a 100 KiB block, `calloc`
    zeroing recycled dirty memory, `realloc` keeping the contents, NULL with `ENOMEM` for
    `SIZE_MAX`, 2^47 and a wrapping `calloc`. Not the heap's layout, `malloc(0)`, `realloc(p, 0)`.
  - `abort`: `abort()` kills with `SIGABRT`, which the runner counts as 134 (until D10c it was
    `malloc_abort`, a double free our allocator catches; undefined in C, and mlibc does not).
  - `sigaction`: handlers, `sa_mask`, nesting, stack alignment, the mask, errors, registers and
    the red zone surviving a signal at any instruction (a helper process, the poker, sends
    `SIGUSR1` until stopped), a handler needing stack growth, `EINTR` in `read`, `write` and
    `wait`, stdio's retry, fork, exec and spawn, caught and unrefusable faults, no stack for a
    handler, forged `sigreturn` frames, then `SA_RESTART` on `read` and `wait` (and not after
    `sigreturn`), `pause`, `SIGPIPE`, `SIGCHLD`, `SA_NODEFER`, `SA_RESETHAND`, `sigpending`,
    `signal`, `abort`.
  - `signal`: every fatal signal sent to itself, `raise`, `abort`, the ignored signals, a
    target in a loop and asleep in `read`, `write`, `wait` and on stdin, an ignored signal
    leaving a sleep alone, fds closed by dying, a child killing its parent, `kill`'s errors,
    a zombie, init, 200 rounds.
  - `stdin`: pushback (incl. a negative `char` coming back as 0..255, `fgets` with `n` 2 and 1),
    `fgetc(stdout)` → `EOF` + `ferror`, closed stdin → `EOF` + `EBADF` + `ferror`, `fgets` NULL.
  - `stdin_interactive` (second GRUB menu entry, picked within the 5-second timeout): prompts
    without `'\n'` (seeing them checks the flush before `read`), a whole line, a line split over
    `fgets` calls, `getchar`, `abc` + Ctrl+D twice → `"abc"` then `feof`, sticky EOF, `clearerr`.
  - `args`: `argc == 1`, `argv[0]` its path, `envp = {"PATH=/bin"}`, `environ == envp`, vectors
    and strings on the stack, a 16-aligned frame in `main`.
  - `reboot`: `reboot` from a non-init process returns `EPERM`, also for an unknown command (a
    missing check halts the machine mid-run instead).
  - `cxx` (C++): global constructors in declaration order before `main`, a local static built
    once, virtual calls and `delete` through a virtual destructor, `dynamic_cast`/`typeid`,
    `new` aligned for the object's size (C++17: mlibc gives an `int` 8 bytes, glibc 16),
    `new[]`/`delete[]` over 10 objects; exceptions (caught by a base class, unwinding through
    destructors 6 frames deep, rethrow, `std::bad_alloc` from a refused `new`,
    `vector::at`); the library (`sort`, `string`, `map`, string streams, smart pointers,
    `std::function`) and `thread_local`. An `atexit` handler from `main` runs before the
    global destructors, which run in reverse; the last one calls `_exit(42)` (1 on a
    failure), so missing destructors show as `main`'s 0. Expected status 42.
  - `fork`: stdout flushed before every fork, each child reporting through its exit status. Both
    returns, `getpid`/`getppid`, an exit status, `ECHILD` after the wait; `fork` 50 calls deep
    with both sides returning through every frame; a global, `.bss`, a local and an 8-page heap
    block private in both directions (a pipe orders the writes); the break private; writing a
    `const` in the child gives `SIGSEGV` (flags copied; one `user page fault` line on the
    console); `close` private and the offset shared; a pipe with the child's stdout `dup2`'d
    into it, EOF at its exit; `chdir` private; 4 children reaped with `wait`; a grandchild
    adopted by init (`getppid` 1); 200 forks in a row. fd 3 free at the end.
  - `exec`: execs itself with a mode in `argv[1]`, so the new image checks what it got and
    reports through its exit status. A fork also copies `test_failures`: a child that does not
    exec must not exit with `test_status()` (one failure would count twice). Same pid and parent,
    a global and `.bss` back to their values, `argv` and environment replaced, the break back
    down; `hello`'s 42 through `wait`; `ENOENT`, `EACCES` (a directory), `EFAULT` (path, `argv`),
    a marked fd still open after a failed exec; `fcntl`'s flag through `dup`, `dup2`, a used
    slot, `fork`, `EBADF`, `EINVAL`; an offset kept, a marked fd closed, a pipe end kept; `spawn`
    honouring the flag; a reader's EOF while the exec'd holder of the marked write end lives; the
    directory; reaping the old program's child; 50 execs in one process; `execv` (`environ`);
    `execvp` (a missing `PATH` entry skipped, `argv[0]` as passed, a `'/'` name, `ENOENT`,
    `EACCES`, no `PATH`). fd 3 free at the end. No `ENOEXEC` case (neither root has a non-ELF file).
  - `cow`: `fork_flushed` resets the child's `test_failures`, so each reports only its own. 16
    children alive over a 128 MiB block (2 GiB as copies, on 1 GiB: only sharing fits), each writing
    its own page; the parent writing first, to a page it just used (the TLB flush); the child
    first, then the parent as last user; three generations on one page. The kernel's writes into
    shared pages (`read` across two pages, `stat`, `getcwd`, `pipe`, `waitpid`'s status) leave the
    parent's alone. `read` into a `const` and into code `EFAULT`, before and after a fork; a write
    to a kernel address `SIGSEGV` (a regression hangs the suite here: the fault would retry
    forever). The break shrunk on shared pages; 200 rounds with `_exit` and `exec`. fd 3 free.
    The boot's `mm_selftest` reads the counts directly: three clones (`refs` 3), a write gets a
    new frame, the last user keeps its own, read-only pages stay shared and refuse, 0 at the end.
  - `stack`: reset `test_failures` in children, as `cow`. A read as the first touch (zeros) and the
    kernel as the first touch (`read` across two pages, `stat`, `getcwd`, `write` from an untouched
    page) run first, while the pages are new. 6,000 nested calls of 1 KiB, checked on the way
    back, twice; a 6 MiB local touched at three points; the lowest page works, the one below is
    `SIGSEGV` and `EFAULT`; endless recursion `SIGSEGV`. Grown pages shared at a fork, each side
    growing its own; `exec` starts on a clean stack; 256 children of 4 MiB (1 GiB in all: a leak
    runs the machine out). `mm_selftest` adds: `fill` creates nothing, a write and a read do, a
    new page is zero, one page past either end refused.
  - `spawn`: spawns itself with a mode in `argv[1]` (no extra modules): exit 7 / 300 (→ 44) /
    SIGSEGV through the `W*` macros, `argv`/`envp` passed exactly, NULL `envp`, two children waited
    in reverse order, waiting twice → `ECHILD`, 20 rounds, `ENOENT`/`EFAULT`/`E2BIG`/`ENOSYS`/
    `ECHILD`/`EINVAL`, `EACCES` for a directory, `ENOTDIR` for `hello/`, a relative path
    spawned from the current directory, an orphaned grandchild (adopted by init, not waitable), a child's read on an
    inherited fd moving the parent's offset (10), fd numbers kept across a closed fd
    0. `wait`/`waitpid(-1)`: `ECHILD` with no children, a still-running child (sleep and rescan),
    three children reaped once each with their own status, `waitpid(pid)` then `wait` for the
    other, `ECHILD` for `pid` 0 and -2 with a child alive.
  - `files`: `open` of `/usr/tests/hello` gets fd 3 and reads the ELF header; reads continue at
    the offset, return 0 at the end (again), pieces of 7 or 300 bytes add up to `lseek(SEEK_END)`;
    `lseek` from each origin, `SEEK_CUR` 0 as "where am I", the same byte from the start and from
    the end, past the end reads 0; `EINVAL` (before 0, `INT64_MIN`, bad whence) leaves the offset;
    `ESPIPE` on stdin, `EBADF` on a bad fd; two opens have independent offsets; a relative
    `open` from `/` is the same file; `open` errors `ENOENT` (missing, `""`), `ENOTDIR`, `EROFS` (`O_WRONLY`/`O_RDWR`), `EINVAL` (unknown
    flag), `EFAULT`, `ENAMETOOLONG` (5000 bytes); `write` to a read-only fd → `EBADF`; a directory
    opens but reads `EISDIR`; a closed fd → `EBADF`; 13 opens fill the 16-entry table, then
    `EMFILE`, and after closing `open` gets 3 again.
  - `dirs`: `/usr/tests` lists `.` then `..`, `hello`/`run`/`dirs` once each, `DT_DIR` for the
    dots and `DT_REG` for the rest, NULL with `errno` 0 at and past the end; `rewinddir` gives
    the same listing; inode numbers agree across directories (`.` of `/usr/tests` = `tests` in
    `/usr`, `..` = `.` of `/usr`, the root's dots equal); `opendir` `ENOTDIR` (a file, `hello/`),
    `ENOENT` (missing, `""`), a relative `usr` opens; `open` without `O_DIRECTORY` takes both kinds. Raw `getdents`
    on `/`: `EINVAL` into 8 bytes, exactly one 16-byte record, the other 64 bytes, 0 twice;
    `EFAULT` after `lseek` 0 loses nothing (80 bytes next); zero padding; 40-byte buffers resume
    and add up to `readdir`'s count; `ENOTDIR` on stdin and a file, `EBADF` on closed and
    unopened fds; fd 3 free again at the end.
  - `stat`: `hello` is `S_ISREG`, `0755`, one link, blocks = size/512 rounded up, `st_mtime`
    (the macro) = `st_mtim.tv_sec` ≥ 2023 and equal to the other two times; size = `lseek`
    end, inode = `readdir`'s `d_ino`, `fstat` of the open file byte-identical to `stat` (both
    zeroed first: `struct stat` has padding after `st_mode`), two paths one inode. Directories
    (`/usr/tests`, with a trailing `/`, `/`, the never-listed `/usr`) `S_ISDIR` and `0755`;
    `fstat` of an open directory; fds 0–2 `S_ISCHR` with `/dev/console`'s inode, `st_dev` and
    `st_rdev` (5:1, `0600`). A relative `usr` is `/usr`'s inode. `ENOENT` (missing, `""`), `ENOTDIR`,
    `ENAMETOOLONG`, `EFAULT` (path), `EBADF` (99, -1, closed). A bad `struct stat *` is not
    tested: libc copies into it itself (crashes there, like glibc).
  - `devices`: `/dev/null` (`O_WRONLY`) takes writes of 5, 1000 (more than a chunk) and 0
    bytes, reads `EBADF`; `O_RDONLY` reads 0 twice without touching the buffer, writes `EBADF`.
    `/dev/zero` (`O_RDWR`): 500 bytes read in a loop are zeros, byte 500 untouched, writes
    swallowed. `stat`: `S_ISCHR`, `0666`, `major`/`minor`/`makedev` 1:3 and 1:5, devfs's
    `st_dev`, size 0, `fstat` byte-identical. `/dev` lists the dots (`DT_DIR`) and `null`/`zero`
    (`DT_CHR`, `d_ino` = `st_ino`; the disks, `DT_BLK`, are the `disks` test's). `ESPIPE` (`lseek`), `ENOTDIR` (`getdents`, `opendir`,
    `O_DIRECTORY`, `/dev/null/`, `/dev/null/x`), `ENOENT` (`/dev/nope`), `EROFS` outside `/dev`;
    fd 3 free at the end. `/dev` lists `console` as `DT_CHR`; `/dev/console` opened by name
    takes a 0-byte write, is a tty and is fd 0's node. `isatty` is checked only there until the
    terminal check (step (d)).
  - `ioctl`: `TIOCGWINSZ` on fd 0 into a `0xA5`-filled struct gives 25×80 with the pixels
    zeroed and `errno` unchanged, the same through `/dev/console` by name; `ENOTTY` for an
    unknown request and on an initrd file, a directory, `/dev/null`, `/dev/zero`; `EFAULT`
    (bad pointer), `EINVAL` (a request claiming 1000 bytes), `EBADF` (99, -1).
  - `disks`: the first `DT_BLK` entry in `/dev` (`hda` on QEMU, `hdb` on Bochs; its `d_ino` =
    `st_ino`). `stat`: `S_ISBLK`, `0660`, major 3 or 22, minor 0 or 64, size and blocks 0,
    devfs's `st_dev`, `fstat` of the open disk byte-identical. `lseek(SEEK_END)` = 4 MiB; the
    ext2 magic at byte 1080 and the label at 1144; 1 KiB at 512 equals 300 bytes and then the
    rest read on from where the first read stopped (offset 1536 after it); 100 bytes at 10 before
    the end give 10 (canary kept), then 0, and 0 after seeking past the end. `read` moves at most
    256 bytes per call, so the test loops (`read_full`). Writes (sectors 7000…, free; all
    restored): one `write` of 5000 bytes from 100 bytes into sector 7000 across a cache block,
    the position right after it, read back through the same and a second fd; an `O_WRONLY` fd
    writes, `read` on it `EBADF`; 16 bytes at 10 before the end write 10, at and past the end
    `ENOSPC`, 0 bytes 0. `EINVAL` (mode 3), `EISDIR` (`/dev` for writing), `ENOTDIR`
    (`O_DIRECTORY`, `getdents`), `EBADF` (write), `ENOTTY` (`TIOCGWINSZ`), `isatty` 0; fd 3 free at
    the end.
  - `tty`: `isatty` 0 + `ENOTTY` on `/dev/null` and `/dev/zero`, 1 on `/dev/console`; and
    `isatty` 1 on fds 0–2 with `errno` untouched, 0 + `ENOTTY` on a file and a
    directory, 0 + `EBADF` on closed, 99 and -1. Then, before stdout's first write, fd 1 is
    replaced by a read-only file: `printf("x\n")` returns 2 with no stream error (fully
    buffered), and `fflush` fails with `EOF`/`EBADF`/`ferror` (line buffering would fail at the
    `printf`). Afterwards stdout is that file, so that part reports on stderr.
  - `dup`: a `dup`'d fd shares the offset (an `lseek` or `read` on one moves the other) and
    survives the original's `close`; the lowest free fd (3, not 5); `dup2` onto an open fd
    closes it and reads the file at the shared offset, `dup2(fd, fd)` keeps it, onto a free
    fd 10 works; `EBADF` (99, -1, an unopened slot, `newfd` 16 or -1, `dup2(5, 5)` closed, a
    refused `dup2` leaving `newfd` open, a closed fd); 13 copies fill the table, then
    `EMFILE`, while `dup2` onto a used slot still works. stdout sent to `/dev/null` and back
    (`dup`, `dup2`, raw `write`, results checked after the restore since `CHECK` prints to
    stdout): 1:3 while redirected, the console (5:1) and `isatty` after. fd 3 free at the end.
  - `pipe`: the ends are fds 3 and 4, `S_ISFIFO`, `0600`, one inode on an `st_dev` not the
    root's, size 0, a second pipe another inode; `EBADF` reading the write end or writing the
    read end. Data: a short read, order across writes, 3×3000 bytes across the ring's wrap,
    exactly 4096 bytes with no one reading. Buffered bytes still read after the writer's
    close, then EOF twice; `EPIPE` with no reader; a `dup`'d read end keeps the pipe open. It
    spawns itself (`reader`/`writer`/`drop`, the end to close in `argv[2]`, since spawn passes
    every fd): 20000 bytes into a child's stdin, checked byte by byte, then EOF; a child's
    stdout read to EOF; a full pipe's writer woken with `EPIPE` when the child holding the
    last read end exits. Refused: `lseek` `ESPIPE`, `ftruncate` `EINVAL`, `getdents`
    `ENOTDIR`, `ioctl` and `isatty` `ENOTTY`; `pipe((int *)1)` `EFAULT` and `EMFILE` with one
    free slot, each leaving no fd behind. fd 3 free at the end.
  - `cwd` (on the test disk in `/mnt`, the same in both boots): starts at `/`; `chdir` into
    `/mnt` reads `hello.txt` by its bare name; relative steps (`docs`, `deep/nested`, `../..`,
    `..`), `..` out of the mounted root onto `/`, `mnt/` and `.`; refusals that leave the
    directory alone: `ENOENT` (`nope`, `""`), `ENOTDIR` (a file, `hello.txt/`, `/dev/null`),
    `EFAULT`. Relative `open(O_CREAT)`, `mkdir`, `chdir` into it, `rmdir(".")` `EINVAL`,
    `rmdir("..")` `ENOTEMPTY`, `rmdir` and `unlink` by bare names. `getcwd` gives `/`, `/mnt`
    (a mount point's name), nested and `..` paths, `/usr/tests`, `/dev`, and the clean path
    for `//mnt/./docs/../docs/`; exactly the path and `'\0'` fits, one byte less `ERANGE`, 0
    `EINVAL`, a bad pointer `EFAULT`; a removed current directory `ENOENT` while `.` still
    stats. A spawned child (itself, `child`) starts in `/mnt/docs`, and its `chdir("/")` does
    not move the parent. `here_is(path)` compares `.`'s and the path's inode and device.
  - `printf`: `vsnprintf` through an `EXPECT(expected, format, ...)` helper that compares output
    and returned length and prints what it got. Every conversion, flag and length (`hh`/`h`
    narrowing, `%ld` above 2^32, `INT64_MIN`, 22-digit octal), `*` width/precision (negative ones),
    `%.3s` on an unterminated array, unknown conversions and a trailing `%`; the C99 contract with
    `#` canaries: cut mid-text/padding/number, exact fit, one short, size 1, size 0 with NULL,
    `%300d` returning 300.
- **VFS self-test** (`selftest/vfs.c`, before the ELF one): types of `/`, `/usr`, `/usr/tests`
  (also with a trailing `/`), `/sbin/init`, `/bin/sh`; `//usr///tests/hello`,
  `/./usr/./tests/./hello`, `/usr/tests/../tests/hello`, `/bin/../usr/tests/hello` give the same
  node pointer, and so does the relative `usr/tests/hello` (a kernel thread starts at the
  root), `/..` and `/usr/..` the root; `ENOENT` (`/nope`, `/usr/nope/hello`,
  `""`, `hell`, `hello.elf`), `ENOTDIR` (`hello/`, `/sbin/init/x`, `/sbin/init/.`), a 255-char
  component is `ENOENT`, 256 `ENAMETOOLONG`, a failed lookup never sets the node;
  `vfs_read_file` size equals the node's and starts with an ELF header; `vfs_read` at 0 and 100
  matches it, across the end returns the rest, at or past the end 0; `EISDIR` from `vfs_read` and
  `vfs_read_file` on a directory. `readdir`: the root lists exactly `.`, `..`, `bin`, `sbin`,
  `usr` (dots = the root), `/usr`'s `..` is the root, `hello` once in `/usr/tests` with lookup's
  inode number, `entry.length` set (poisoned before), past the end 0, a file `-ENOTDIR`.
  `vfs_file_getdents` on `/` (opened with `O_DIRECTORY`; a file gives `-ENOTDIR`): 80 bytes and
  `next` 5, then 0; `sbin` into exactly 16 bytes leaves a canary after them; 15 bytes `-EINVAL`.
  `vfs_stat` (into a `0xA5`-filled struct: every field and `__pad0` written): `hello` and
  `/usr/tests` are `0755` with an mtime between 2023 and 2100, `/usr` and `/` `0755` with mtime
  0 (catches a file's values leaking onto its parents); an open `hello`'s `file->node` is its
  lookup's node; `/dev/console` is `S_IFCHR | 0600`, 5:1, on devfs, and `console_file()` is that
  node opened read-write with the console's ops. `/dev` lists its dots, `null`, `zero`,
  `console`, then only `VFS_BLOCKDEV` entries (the disks) until the end.
  The root's and `hello`'s reference counts are unchanged after all of it (a missing `put` in
  lookup fails here).
- **ELF self-test** (`selftest/elf.c`): `exec_load` of `/usr/tests/hello` (read with
  `vfs_read_file`, freed at the end) must succeed with the header's entry;
  ten broken copies (magic, class, machine, `ET_DYN`, truncated, program headers out of bounds,
  `p_filesz > p_memsz`, segment in the kernel half, segment wrapping past 2^64, entry outside every
  segment) must return `-ENOEXEC` without setting the entry. The valid load passes
  `argv = {"elf", "selftest"}`, `envp = {"A=1"}` and checks the initial stack from the kernel side
  (16-aligned, `argc`, the NULLs, `AT_NULL`, the strings behind `argv[1]` and `envp[0]`).

### Block devices (`driver/block.c`, `driver/block_cache.c`, `platform/pc/ata.c`)

```text
read(fd) ─▶ vfs_file_ops ─▶ vfs_read(node, offset) ─▶ devfs_block_read ─▶ block_read_bytes(dev, buf, count, offset)
                                                     per 4 KiB block: block_cache_get ─ memcpy slice ─ block_cache_put ─┘
ext2 (step 4) ─▶ block_cache_get ─ read buf->data in place ─ block_cache_put
block cache, on a miss ─▶ block_read(dev, sector, count, buf) ─range check─▶ dev->ops->read
                                                       ATA PIO: ports, an IRQ per sector, inw ×256
```

- **Block layer** (`include/driver/block.h`): `block_device_t` = `name[16]` (`hda`…),
  `sector_count`, `rdev` (`MIHOS_MKDEV`, chosen by the driver), `const block_ops_t *ops`
  (`read(dev, sector, count, buffer)` and `write(dev, sector, count, const buffer)`: kernel
  buffers of `count * BLOCK_SECTOR_SIZE` (512) bytes, 0 or -errno; `flush(dev)`; `write` NULL:
  read-only, `flush` NULL: no write cache), `private` (the driver's data).
  `block_register` (static table of `BLOCK_DEVICES_MAX` 8; duplicate → `-EEXIST`, full →
  `-ENOMEM`; boot time, no lock; the device lives forever), `block_find(name)`, `block_read`:
  `count` 0 → 0, `sector >= sector_count || count > sector_count - sector` → `-EINVAL` (cannot
  wrap), then the driver. The range check lives only here. **Only the cache calls
  `block_read`** (and the block self-test, to compare): a read around it would miss cached
  data and, once there are writes, see stale data. `block_write`: the same checks, then no
  `write` op → `-EROFS` (after the range check: a bad range is `-EINVAL` on any disk), then the
  driver; also only for the cache (a write around it leaves a cached copy stale).
  `block_flush(dev)`: no `flush` op → 0, else the driver's result.
- **Byte reads** (`block_read_bytes(dev, buffer, count, offset)`): `offset` at or past the end →
  0, `count` cut to `size - offset` (a subtraction, so nothing wraps); then per step: `index =
  position / 4096`, `within = position % 4096`, `chunk = MIN(count - done, 4096 - within)`,
  `block_cache_get`, `memcpy` of the slice, `block_cache_put` right away (copy-out: the caller has its
  own bytes). A `block_cache_get` error is returned as is, never a short count (it would hide the
  error). Returns the bytes read.
- **Byte writes** (`block_write_bytes(dev, buffer, count, offset)`): `count` 0 → 0 (also at
  the end), `offset` at or past the end → `-ENOSPC`, `count` cut to `size - offset` (a short
  write); per 4 KiB block `block_cache_get` (which still fills it from the disk, even when the
  slice is the whole block), `begin_write`, `memcpy` in, `end_write`, `put`. The bytes reach the
  disk at eviction or the next sync. Errors as `block_read_bytes`: returned as is.
- **Block cache** (`include/driver/block_cache.h`, `driver/block_cache.c`): `BLOCK_CACHE_BUFFERS` 64 buffers of
  `BLOCK_CACHE_BLOCK_SIZE` = `PAGE_SIZE` (8 sectors; 1/2/4 KiB ext2 blocks are slices of one),
  256 KiB, allocated by `block_cache_init` (`kmalloc`, page aligned; failure panics).
  `block_cache_buf_t` = key `dev` + `index`, `refs`, `lru_link` (`list_t`), `hash_link` (`hlist_node_t`),
  `data_lock` (mutex), `valid`, `dirty`, `data`. **Leases:** `block_cache_get(dev, index, &buf)` → a referenced,
  filled buffer, or `-EINVAL` (index past `ceil(sector_count / 8)`), `-ENOBUFS` (every buffer
  leased), the disk's error; `block_cache_put(buf)` (a put at 0 references panics). A buffer with
  references is never reused, so a holder may read `data` until its put. **Claim**
  (`block_cache_claim`, under `block_cache_lock`, a spinlock never held during I/O): look the key up in
  `block_cache_hash` (16 buckets, `hash_64((uintptr_t)dev ^ index, 4)`, keys compared in the
  bucket walk) → `refs++`, a hit; else walk the LRU from the back (least recent) for the first
  `refs == 0` buffer, `hlist_remove` it from its old bucket, set the key, `valid = false` (safe
  without `data_lock`: at 0 references nobody is inside it), `refs = 1`, add it to the new bucket, a
  miss; none free → `-ENOBUFS` (no sleeping: a leak shows as an error, not a hang). **Fill**
  (after the lock, under `data_lock`): if `!valid`, read `block_cache_sectors` (`min(8, sector_count - index * 8)`)
  sectors (the disk's partial last block zero-filled past the end), `valid = ret == 0`; a
  failed read puts the buffer and returns the error (the next get retries). A second reader of
  the same block hits, waits on `data_lock`, finds it valid: one disk read for both. **Put:** under
  the lock, `refs--`; at 0 `list_move_after(&block_cache_lru, ...)` (the front: most recent).
  `block_cache_stats(&hits, &misses)`: claims that found the key and claims that took a buffer (a
  retry after a failed read counts as a hit).
- **Writes and write-back:** `data_lock` guards `data`, `valid` and `dirty`; it is held for a
  fill, a write-back, and by a writer between `block_cache_begin_write(buf)` (a held buffer) and
  `block_cache_end_write(buf)` (sets `dirty`). Only a holder sets `dirty`, only a write-back
  clears it, both under `data_lock`, so at 0 references it cannot change and claim reads it
  under the spinlock. One `data_lock` at a time (two could deadlock). Readers take no lock:
  consistency of concurrent reads and writes is the file system's job. **Eviction:** when the
  oldest free buffer is dirty, claim sets `refs = 1` under its old key (a get of that block
  still hits it and waits: the only correct copy is never lost) and returns
  `BLOCK_CACHE_WRITE_BACK`; `block_cache_get` runs `block_cache_write_back` (under `data_lock`:
  dirty again checked, all of `block_cache_sectors` written, `dirty = false` on success),
  `block_cache_unpin` (`refs--` without moving it: it stays at the back, the first the retry
  takes), and claims again from scratch (its own block may have been cached meanwhile, or the
  victim dirtied again); a failed write-back fails the get, the buffer stays dirty.
  **`block_cache_sync()`:** every buffer with a `dev` is pinned (`refs++`, so claim skips it;
  held ones too, since only the write-back reads `dirty` reliably), written back, unpinned;
  then `block_flush` on every registered disk; goes on after errors, returns the first.
  `system_halt` calls it before `irq_disable` (it takes mutexes) and logs a failure; `panic`
  does not sync.
- **Block devices in `/dev`:** the disks are found in `platform_init`, before `kmalloc` and
  devfs exist, so `block_devfs_init()` (in `kmain`, after `console_init`: `/dev` lists `null`,
  `zero`, `console`, then the disks) walks the table and calls `devfs_register_block(name,
  0660, dev)` for each (failure panics). devfs: `devfs_add(name, type, mode, rdev, ops, &node)`
  holds what both registrations share (name checks, `kzalloc`'d `devfs_node_t`, inode number,
  list insert; boot time only, so inserting before the caller fills in the rest is safe);
  `devfs_register` adds `device_ops`, `devfs_register_block` sets `block` (in `devfs_node_t`)
  and `node.size = sector_count * 512`. The node's ops are `read` (`devfs_block_read` →
  `block_read_bytes`) and `write` (`devfs_block_write` → `block_write_bytes`). Opened like a
  file (`vfs_file_ops`, with the access asked for), so `lseek` and `SEEK_END` work; `ioctl` → `ENOTTY`; `stat` → `S_IFBLK | 0660`,
  size 0, `st_rdev`. Numbers: Linux's IDE ones, major 3 (`IDE0_MAJOR`, primary) or 22
  (`IDE1_MAJOR`, secondary), minor `slave * 64` (64 minors per drive for its partitions).
- **ATA PIO** (`platform/pc/ata.c`, PC ports, so `platform/`; `ata.h` declares only
  `ata_init`): `ata_init()` at the end of `platform_init` (before `mm_init`: two static
  `ata_channel_t` and four static `ata_drive_t` slots `{io, control, slave, channel, block}`, no
  `kmalloc`). A **channel** is one cable: its master and slave share the ports and the IRQ
  (primary 14, secondary 15), so it holds `lock` (a mutex: one command at a time on the
  channel), `irq_lock` (spinlock, also taken by the handler) guarding `irq_pending` and
  `irq_status`, the `irq_waiters` queue and `has_drives`. `ata_init` sets up both channels and
  writes nIEN (`ATA_CONTROL_NIEN` `0x02`) to their control ports (IDENTIFY polls), then per slot (primary `0x1F0`/`0x3F6`,
  secondary `0x170`/`0x376`, master/slave) `ata_identify`: select (`0xA0 | slave << 4`),
  delay, zero count/LBA, `IDENTIFY` (`0xEC`); status 0 or `0xFF` → no drive; wait for not-BSY;
  LBA mid/high non-zero → ATAPI (the boot CD), skipped; then 256 words, words 60–61 = the 28-bit
  LBA sector count (0 → no LBA, skipped). A disk is registered as `hda`…`hdd` by position and
  logged (`ata: hda, 4 MiB`), and its channel gets `has_drives`. At the end, per channel with
  drives: `irq_register(irq, ata_irq_handler)` (unmasks the slave PIC line and, in
  `pic_irq_enable`, the master's cascade line 2) and nIEN cleared. The CPU takes them once
  `kmain` runs `irq_enable`; a leftover IRQ from IDENTIFY only sets `irq_pending`.
- **IRQs:** `ata_irq_handler(irq)` takes `irq_lock`, reads STATUS (reading it, not the
  alternate status, acknowledges the drive), saves it, sets `irq_pending` and wakes all
  waiters. `ata_irq_clear` sets `irq_pending = false` right before a command goes out, so the
  next IRQ is that command's (forgetting a late one from a timed-out command). `ata_wait_irq`
  under `irq_lock`: while `!irq_pending`, `wait_queue_sleep_locked_timeout` for
  `ATA_IRQ_TIMEOUT_TICKS` (5 s); timed out with no IRQ → `-EIO` (only the handler wakes the
  queue, after setting the flag, so the deadline does not restart); then the flag cleared and
  the saved status, ERR/DF → `-EIO`. A syscall's disk read sleeps there and other threads run.
- **Helpers:** `ata_delay` reads the alternate status (the control port, no side effects) 4
  times, about 400 ns, after every drive select and after a command; `ata_wait_ready` spins
  while BSY (limit 1,000,000 polls → `-EIO`) and returns the status, ignoring ERR (IDENTIFY on
  a CD aborts on purpose); `ata_wait_data` = ready, then ERR/DF → `-EIO`, no DRQ → `-EIO`;
  `ata_read_data` waits for data and copies `size / 2` words with `inw`; `ata_write_data` waits
  for data (DRQ: the drive takes the sector) and sends `size / 2` words with `outw` (no `rep
  outsw`: real drives may need the gaps).
- **`ata_command(drive, lba, n, command)`:** `ata_wait_ready` (not `_data`: an idle drive has
  no DRQ), select `0xE0 | slave << 4 | LBA[24..27]`, delay, count (`n & 0xFF`, 0 = 256), LBA
  bytes 0–23, `ata_irq_clear`, the command, delay.
- **`ata_read`:** past 2^28 sectors → `-EINVAL` (LBA48 is debt), then the channel's mutex
  for the whole call. Per command of `n` ≤ 256 sectors: `ata_command(READ SECTORS 0x20)`, then
  per sector `ata_wait_irq` (the drive has the sector: DRQ) and `ata_read_data` of 512 bytes
  (its poll passes at once), the
  `uint16_t *` advancing 256 words. The driver runs on the caller's thread (no thread of its
  own: a disk only answers when asked).
- **`ata_write`:** the mutex, then the same loop with `WRITE SECTORS` (`0x30`): per sector
  `ata_write_data` (the first sector has no IRQ before it: its DRQ is polled) and then
  `ata_wait_irq`, one IRQ after each sector; the last one comes when the drive has stored the
  data, its ERR/DF → `-EIO` (the end of the data phase is not the end of the write; without the
  check a failed write looks fine). **`ata_flush`:** the mutex, wait ready, select
  `0xE0 | slave << 4` (no address), `ata_irq_clear`, `CACHE FLUSH` (`0xE7`), one `ata_wait_irq`
  (ERR/DF → `-EIO`); no data phase.
- **Test disk** (`Makefile`): `disk.img` (in `build/<target>/images/`), 4 MiB ext2 with 1 KiB
  blocks, label `mihos-test`, root-owned, `mke2fs -q -F -t ext2 -b 1024 -L mihos-test -E
  root_owner=0:0 -d <staging>/disk`, rebuilt when a file in `disk/` or the Makefile changes;
  `make clean` deletes it with the rest of `build/<target>/`. `staging/disk` is `disk/` (`hello.txt`, `empty`, `docs/README`, `docs/deep/nested/file.txt`;
  `.gitattributes` keeps them byte-exact, `-text`) plus generated files: `big.txt` (300 KiB of
  `"%07d\n"` lines holding their own number: direct, single and double indirect blocks),
  `sparse` (`"start"`, a hole to 16384, `"end"`: holes in `i_block[1..11]` and inside the
  single-indirect block), a 255-character name, `link` (a symlink), and `grow/` (files only
  the growth tests touch, since nothing can shrink a file back yet: `small` 5 bytes, `empty`,
  `holes` with `sparse`'s layout, `long` with `big.txt`'s content, `user` for the `ext2`
  test). What `mke2fs` makes of
  it: revision 1, 256-byte inodes, incompat `FILETYPE` only, compat `0x38`, ro_compat
  `0x3`, one group, root directory in block 276. QEMU (`run-tests.sh`, and `run.bat` for
  interactive runs): IDE primary master (`hda`), `-snapshot`. Bochs (local `.bochsrc`):
  `ata0-slave: type=disk, path=disk.img, mode=flat` (`hdb`: the CD is `ata0-master` there).
- **Partitioned disk** (`Makefile`, `disk-tools/partition-disk.sh`): `part.img`, 132 MiB
  (270336 sectors, sparse), an MBR written with `printf` (octal escapes: dash has no `\x`) and `dd` (the
  build image has no `sfdisk`). Slot 1 Linux (`0x83`) at 2048, 262144 sectors (128 MiB, since
  programs link mlibc statically, ~1.4 MB each): **the
  installed system**, an ext2 (1 KiB blocks, label `mihos-root`, owner 0) holding the
  initrd's tree (`initrd.tar` unpacked into `staging/root`, then `mke2fs -E offset=1048576 -d`,
  which writes inside the partition and leaves the rest of the image alone); the root of the
  "from disk" boot (`root=hdb1`). Slot 2 empty; slot 3 extended (`0x05`) at 264192; slot 4 Linux at
  266240, 2047 sectors, text markers at its first and last sector (`mihos-part4 first`/`last`);
  sectors 268287 and up are in none. Rebuilt when the initrd changes. e2fsck reads the
  partition as `'part.img?offset=1048576'`; dumpe2fs takes that for a `LABEL=`-style tag, so
  `run-tests.sh` copies the partition out with `dd` (`skip=1 count=128` MiB) and checks the
  copy. QEMU: the primary slave (`hdb`), a fresh copy per run in `run-tests.sh`
  (`test/test-part.img`), `-snapshot` in `run.bat`. Bochs: `ata1-master` (`hdc`) if added to the
  local `.bochsrc`; without it the partition self-test skips.
- **Block self-test** (`selftest/block.c`, after the VFS one): the first of `hda`…`hdd` (none
  → panic), 8192 sectors; sector 2 is the ext2 superblock (magic `0xEF53` at 56, block-size
  exponent 0 at 24, label at 120); a 2-sector read and a 300-sector read (two commands) equal
  single reads, also at sectors 255/256/257; 0 sectors does nothing; the last sector reads;
  past the end, from the last sector for 2, `UINT64_MAX` and `UINT32_MAX` → `-EINVAL`; a
  second `block_register` → `-EEXIST`. Concurrent reads (`block_test_concurrent_reads`):
  300 sectors at 0 and at 3000 read alone (they must differ), then two threads read them at
  once, 4 rounds each, and each gets its own bytes: while one sleeps until its IRQ the other
  runs and waits for the channel's mutex (without it, its command would overwrite the
  registers in the middle of the other's read). Writes (`block_test_writes`, sectors 7000…7299: free
  ext2 blocks 3500…3649 nothing else reads, so no cached copy goes stale): 300 sectors (two
  commands), each with its own pattern (`sector * 31 + byte`), read back sector by sector; one
  sector at 7100 changes only itself; 0 sectors → 0, the same past-the-end cases → `-EINVAL`;
  `block_flush` 0; an unregistered device without `write` → `-EROFS`, a bad range on it still
  `-EINVAL`, its flush 0; the original sectors written back and compared (a persistent disk
  stays unchanged). Then the cache (`block_test_cache`, on blocks nothing
  else reads): two gets of block 1 share one buffer (`refs` 2; one miss, then one hit), its
  data equals its 8 sectors, after both puts it is still cached; with block 2 held, 64 new
  blocks (600…663) evict exactly the oldest free one: the held buffer keeps its key and data,
  663 hits, 600 misses again; 64 leases (700…763) make a new block `-ENOBUFS` (`out` untouched)
  while a cached one still hits, every `refs` 0 afterwards; block 1024 and `UINT64_MAX`
  `-EINVAL`, the last block fine. Then `/dev/<disk>`: `VFS_BLOCKDEV` with the driver's
  `rdev` (an IDE major) and the disk's size; `vfs_stat` `S_IFBLK | 0660`, size and blocks 0;
  `O_RDONLY`/`O_WRONLY`/`O_RDWR` open with the same node and exactly `FILE_READ`/`FILE_WRITE`/both,
  mode 3 `-EINVAL`; seven `vfs_read`s
  equal a 300-sector `block_read` with a canary after each (a whole sector, 2 bytes inside one,
  across sectors 1–2, head + 2 sectors + tail, 270 sectors from 512, everything from byte 3,
  around the 256-sector command boundary); the magic at byte 1080; 100 bytes at 10 before the
  end give the last 10 (canary kept); at the end, past it, at `UINT64_MAX` and for 0 bytes 0;
  64 KiB at block 200 read twice: 16 misses, then 16 hits and none; the node's references
  unchanged. Write-back (`block_test_write_back`, after the cache section, on cache blocks 875
  and 876 = the write section's sectors): a written buffer is `dirty` and the disk keeps the old
  bytes until `block_cache_sync`, then holds the new ones; a dirty block evicted by 64 new
  blocks (920…983) is on the disk, and its next get misses and reads it back; a held dirty
  buffer is written by a sync and keeps `refs` 1; after a sync 64 uncached blocks (300…363) are
  leased at once (a reference leaked by the sync would give `-ENOBUFS`); both blocks restored
  through the cache.
- **Hash table self-test** (`selftest/hashtable.c`, right after the guard one): one bucket by
  hand (every `next`/`pprev` after inserts at the front and removes of the middle, first and only
  node; `hlist_linked`; an emptied bucket takes a node again); 100 keys in 4 buckets found
  exactly once by comparing keys, missing keys not found, the odd keys left after removing the
  even ones, every bucket empty at the end; `hash_64` below `2^bits` for 1–16 bits, the plain
  product at 64, 1024 consecutive keys 48–80 per bucket of 16; `list_move_after` from the back
  and the middle (both link directions), and of the first item (no change).
- **libk self-test** (`selftest/libk.c`, after the scheduler one: it runs in a thread): the
  `mem*`/`str*` functions on 512 bytes give the right answers and use at most 4 KiB of a
  stack painted `0xA5` beforehand. A `strlen` that calls itself (it did
  until `048e4b8`) uses 8328 bytes and panics the boot.

### Partitions (`driver/partition.c`, `include/driver/partition.h`)

- **MBR:** sector 0, four 16-byte entries at byte 446 (`mbr_entry_t`: status, CHS start,
  type, CHS end, `first_sector`, `sector_count`, little-endian; `_Static_assert` 16 bytes),
  `55 AA` at 510. A **partition** (`partition_t`) is a block device that is a range of a disk:
  `{block, disk, first_sector}`; its ops forward to the disk at `first_sector + sector`
  (`block_read`/`block_write` already checked the range against the partition's size, so it
  stays inside it; flush flushes the disk). In C# terms a decorator, like a sub-stream.
- **`partition_init()`** (after `irq_enable`: it reads the disks; before `block_devfs_init`):
  counts the registered disks first, then scans only those (partitions are registered into the
  same table). `partition_scan(disk)`: sector 0 through `block_read_bytes` (the cache), into a
  static buffer (512 bytes off the boot stack); no `55 AA` → no table, silently (`disk.img`: an
  ext2 over the whole disk starts with zeros). The four entries are copied out (`memcpy`) and
  all checked **before any is added**: a status other than `0x00`/`0x80` → not a table (a FAT
  boot sector also ends in `55 AA`), nothing added; a type `0xEE` (GPT's protective entry) →
  logged, nothing added. Then `partition_add(disk, slot, entry)`: empty (`0x00`) → nothing;
  extended (`0x05`, `0x0F`, `0x85`) → logged and skipped; `first_sector` 0 (the table), 0
  sectors, starting at or past the disk's end, or `sector_count > disk sectors - first`
  (a subtraction: no wrap) → logged, skipped. Else a `kzalloc`'d partition (lives forever)
  named `<disk><slot>` (`hdb1`), `rdev` = the disk's + slot (minor 64 + 1 for `hdb1`: the 64
  minors per IDE drive), registered, logged (`partition: hdb1, 128 MiB at sector 2048`).
- **Partition self-test** (`selftest/partition.c`, after the block one): the first of
  `hda`…`hdd` that has a `<name>1` (none → logged, skipped). `hdb1` 24576 sectors, `hdb4`
  2047, each `rdev` = the disk's + slot, same major; no `hdb2` (empty) or `hdb3` (extended).
  `hdb1` holds ext2 (the magic `0xEF53` at byte 1080, read through the partition); `hdb4`'s
  first and last sectors start with the markers; for both, a read at the end, 2 sectors from
  the last one and a write at the end → `-EINVAL`. On `hdb4` (only markers: no file system a
  test write could disturb): a 2-sector read of its last sectors equals `hdb`'s 30717 and
  30718; a write to its sector 100 is at `hdb`'s 28772, then put back and flushed.
  `/dev/hdb1` and `/dev/hdb4`: `VFS_BLOCKDEV`, the partition's `rdev` and size.

### The root file system (`kernel_args.c`, `fs/root.c`)

```text
GRUB: multiboot2 mihos.kernel root=hdb1 once /usr/tests/run disk
        kernel_args_parse ─▶ root "hdb1" │ init_args "once /usr/tests/run disk"
root_init: root "" ─▶ initrd_init ─▶ "/" = the initrd (live)        none ─▶ panic
           root "hdb1" ─▶ block_find ─▶ ext2_mount ─▶ "/" = ext2     fails ─▶ panic + device list
```

- **The command line** (`kernel_args_parse`, right after `platform_boot_info_init`):
  `word_next` reads one word as a view into the line (`name`/`value` pointers plus lengths,
  nothing copied; `value` NULL for a bare word) and moves a `const char **` cursor past it.
  The kernel knows its parameters from a table, `kernel_arg_specs[]`: a name, whether it is a
  switch, and a setter (Linux's `kernel_param` with its `ops->set`); a new parameter is a
  setter plus a line there. A kernel word is `name=value`, or the bare name of a switch
  (`selftests` = `selftests=1`); switches take `1`/`on`/`yes` and `0`/`off`/`no`, the last
  word wins. `root=` is copied into `kernel_args.root` (`BLOCK_NAME_MAX`; longer → panic).
  An unknown `name=value`, a value a parameter cannot take and a missing value for a
  non-switch are printed (`kernel: unknown parameter 'foo', ignored`, `bad value`, `needs a
  value`) and skipped. The first bare word the kernel does not know, and everything after
  it, are init's; `--` ends the kernel's words explicitly (so init can get `selftests` or
  `a=b` as its first word). `init_args` points into `boot_info.cmdline` (static, lives
  forever), no copy. `root=` with an empty value means no `root=`.
- **Self-tests** run only with `selftests` on (`selftests_run` in `kmain.c`); the two test
  entries pass `selftests=1`, the shell entries boot straight to init.
  `selftest/kernel_args.c` runs 31 lines through the parser, every field checked (first of
  the self-tests; its bad lines print their warnings).
- **Log levels** (`logger.c`, `include/logger.h`): Linux's eight with plain names
  (`LOG_EMERGENCY` … `LOG_DEBUG`, 0 to 7), through `log_message(level, fmt, ...)` and
  `log_error`/`log_warning`/`log_notice`/`log_info`/`log_debug`. The console shows a message
  when its level is below one cutoff: 7 by default (all but debug), 4 with `quiet` (errors and
  worse), N with `loglevel=N` (0 to 8; 8 shows debug). `quiet` and `loglevel=` write the same
  field, `kernel_args.console_level`, so the later word wins; kmain hands it to
  `logger_set_console_level` right after the parse. Levels follow Linux's for the same
  messages: `MiHOS` notice (the version banner), disks, partitions and mounts info, user
  faults info (Linux's `segfault at`), failures error, `system halted` emergency (shown even
  quiet, as Linux's `pr_emerg`). The debugcon log is filtered as the screen is (one console).
  Each shown line starts with Linux's uptime stamp, `[    5.123456] ` (`clock_monotonic`,
  `0.000000` before `timer_init`; it moves in ticks, ~10 ms): stamp and text are formatted
  into one 512-byte buffer (`snprintf`, then `vsnprintf` after it) and written with one
  `tty_write`, so they stay whole under IRQs. A message not ending its line leaves
  `line_open` set and the next one continues it without a stamp (Linux's `KERN_CONT`, here
  implicit); one call per line, so a message with a `\n` inside would stamp only its first.
  `run-tests.sh` matches `system halted` after a stamp.
  `kprintf` stays unfiltered and unstamped for `panic` and the self-tests. The shell entries pass `quiet`:
  the screen shows only `/etc/issue` and the prompt; the test entries show every message.
- **`root_init(args, info)`** (after `block_devfs_init`: a disk needs `irq_enable`; before
  anything looks up a path): no `root=` → `initrd_init` (no `initrd` module → panic `no root=
  and no initrd`); `root=` → `block_find`, `ext2_mount` (a missing device is `-ENODEV`, a
  whole MBR disk `-EINVAL`); a failure prints `cannot mount root=NAME: ERR` and every block
  device with its size in KiB, then panics (Linux's "VFS: Unable to mount root fs"). No
  fallback: the "from disk" entry has no initrd, and the rescue is the live entry. Then
  `vfs_mount_root` (takes its own reference) and the put of the creator's. Returns the root's
  block device (`NULL` for the initrd), which kmain hands to `ext2_init` (it skips that
  device: a second mount would be a second volume with its own bitmaps on the same disk) and
  to the VFS and ext2 self-tests. The ext2 root is writable from the start (no read-only
  mount, fsck and remount as Linux does: debt), marked not clean while mounted and clean
  again at the halt (the halt hook), like `/mnt`.
- **Order** (kmain): `devfs_init` and `console_init` only register; `devfs_mount` and
  `console_open` come after `root_init`, since `/dev` and `/dev/console` are paths in the root.
- **Tests per boot:** the kernel self-tests get `root_device`; the user tests get `TEST_ROOT`
  (`disk`/`initrd`) from `/usr/tests/run`, which learns it from its argument (`disk`, in the
  `tests-disk` entry): only grub.cfg knows which boot it chose. `test_root_on_disk()` in
  `test.h`. What is the initrd's own is checked live only: its root listing (the disk's has
  `lost+found`, in mke2fs's order), the tar headers' modes and times, `EROFS` on `/usr` and
  `/sbin` (on the disk's root those calls would truncate or delete the tests and init).
  Listings that must match exactly use `/usr` (only `tests`, the same in both). From disk:
  `files` writes, reads back and removes `/files-test` on the root itself; `rmdir` of `/mnt`
  and `/dev` is `EBUSY` (`EROFS` live), in the ext2 self-test and the `dirs` test.

### ext2 (`fs/ext2/`, `include/fs/ext2.h`)

```text
fs/ext2/
├── internal.h     private to the folder: the volume and node structs, what one file calls in another
├── disk_format.h  the on-disk structures (ext2_super_t, ext2_group_t, ext2_inode_t, ext2_dirent_t)
├── disk.c         disk access: ext2_block_get/write/zero, ext2_disk_write/zero
├── allocation.c   block and inode bitmaps, free counts: block_alloc/free, inode_alloc/init/free
├── inode.c        the ops tables, inode_byte, inode_store, links_store, node_get
├── file_blocks.c  slot, file_block, truncate_branch
├── directory.c    record checks, the directory cursor, dir_lookup, dir_add/remove/set, dir_empty, readdir, lookup
├── file_data.c    read, write, truncate
├── namespace.c    create, unlink, mkdir, rmdir, release (frees an unlinked node at its last put), rename
└── mount.c        superblock checks, group table, s_state, halt hook, mount, init
```

Only `include/fs/ext2.h` (`ext2_mount`, `ext2_init`) is seen outside the
folder. A function another file of the folder calls is not `static` (it keeps the `ext2_`
prefix) and is declared in `internal.h`, grouped by the file defining it; the rest is
`static`. Each file is in the bottom-up order of the single file it came from (every
function after what it calls).

```text
/ (initrd) ─ mnt ── mounted ──▶ ext2 root (inode 2) ─ hello.txt (inode 20)
                                                    └ docs (14) ─ deep ─ nested ─ file.txt
read(/mnt/big.txt) ─▶ ext2_read ─ per ext2 block: ext2_file_block ─▶ ext2_block_get ─▶ block cache lease ─ memcpy
lookup(dir, name) ─▶ ext2_dir_lookup ─ cursor over records in leased blocks ─▶ ext2_node_get(ino) ─▶ node cache
```

- **On-disk format** (`fs/ext2/disk_format.h`, private to the folder): `ext2_super_t` (1024 bytes at byte
  1024 of the disk), `ext2_group_t` (32), `ext2_inode_t` (the first 128 bytes of an inode),
  `ext2_dirent_t` (8-byte header + name), with `_Static_assert`s on sizes and offsets (an owner's
  high 16 bits are in `i_uid_high`/`i_gid_high`, 120 and 122, Linux's use of osd2); read in
  place from cache buffers, little-endian like x86 (a big-endian arch needs conversions).
  `ext2_super_t` names `s_min_extra_isize`/`s_want_extra_isize` (348, 350) between two unused
  ranges; `EXT2_INODE_EXTRA_ISIZE` (128: a large inode's `i_extra_isize`), `EXT2_INDEX_FL`
  (`0x1000`, an htree directory), `EXT2_DIRENT_SIZE(name_len)` (8 + the name, rounded up to 4).
- **Mount** (`ext2_mount(disk, &root)`): copies the superblock from cache block 0, then
  `ext2_check_superblock`: no magic, revision ≠ 1, an incompat feature other than `FILETYPE` or no
  `FILETYPE`, blocks over 4 KiB (they would straddle cache buffers), an inode size not a power of
  two in 128..block size → `-EINVAL` ("not ours"); zero blocks or inodes per group, the first
  data block past the end, more blocks than the disk, groups too few for `s_inodes_count` →
  `-EIO` (inconsistent). Compat features are ignored; a `ro_compat` one other than
  `SPARSE_SUPER`/`LARGE_FILE` (`EXT2_FEATURE_RO_COMPAT_KNOWN`), or a disk without a `write`
  op (nothing could be written back), makes the volume `read_only` (Linux's three-tier rule).
  A group with more blocks or inodes per group than its one-block bitmap has bits → `-EIO`;
  `s_first_ino` at or below the root (2) or past `s_inodes_count` → `-EIO`. `want_extra_isize`
  for large inodes: `s_want_extra_isize`, at least `s_min_extra_isize`, 32 when both are 0
  (an old `mke2fs`; Linux's default); 0 with 128-byte inodes.
  `max_file_size`: what 12 + p + p² + p³ blocks hold (p = block size / 4; 16 GiB with 1 KiB
  blocks), under 1 TiB (`i_blocks` is 32-bit 512-byte units), under 2 GiB without
  `LARGE_FILE`. `ext2_read_groups` copies the descriptor table (from block
  `s_first_data_block + 1`, over as many blocks as needed) into a `kmalloc`'d array and checks
  every group's inode table lies inside the file system, so `ext2_node_get` trusts it. Then
  `mutex_init` of both locks, the free counts from the superblock, `vfs_dev_alloc`, and the
  root (`ext2_node_get(2)`; not a directory → `-EIO`).
  `ext2_volume_t` = the disk, `dev`, block size, block/inode counts, inodes per group, inode size,
  groups, `first_data_block`, `blocks_per_group`, `first_ino`, `want_extra_isize`,
  `read_only`, `max_file_size`, the group
  table, `free_blocks`/`free_inodes` and `allocation_lock` (the bitmaps, the group table's
  counters and those two), `lock` (the node cache) and the node hash (`nodes[64]`, `kzalloc`'d:
  empty). The files follow the old single file's sections (see the tree above); the ops
  tables are in `inode.c`, with `ext2_node_get`, their only user, and every op is declared in
  `internal.h`.
- **Disk access** (`ext2_block_get(volume, block, &lease, &data)`): the only way to the disk; block 0
  or past the end → `-EIO` (a corrupt pointer); otherwise `block_cache_get` of the cache block
  holding it and `data` = its first byte there (a block never straddles two cache buffers).
  Every caller puts the lease right after use; at most one is held at a time.
  `ext2_block_write(volume, block, within, data, count)`: the same lease, `begin_write`, the
  slice copied in, `end_write`, put (the pair in one place, so no caller holds a buffer's write
  across another lease). `ext2_disk_write(volume, byte, data, count)`: any byte range of the
  file system through `block_write_bytes` (a short write → `-EIO`), for metadata outside the
  data blocks or smaller than one (the superblock is in block 0 with 4 KiB blocks, which
  `ext2_block_get` refuses; descriptors; inode fields). `ext2_block_zero`: a range of a block
  zeroed in its buffer (no 4 KiB zero buffer on the stack). `ext2_disk_zero(volume, byte,
  count)`: zeros anywhere, written from a static 128-byte zero array as many times as needed
  (an inode slot is up to a block).
- **Block allocation** (under `allocation_lock`): `ext2_bitmap_find(bitmap, from, bits)` (the
  first clear bit in `[from, bits)`, bit 0 = the lowest bit of byte 0, `-ENOSPC` if none),
  `ext2_bitmap_set(bitmap, bit, used)` (the byte read, the lease put, the byte written back;
  a bit already as wanted → `-EIO`), `ext2_group_store` (the descriptor from the in-memory
  table into the primary table at block `first_data_block + 1`), `ext2_super_store_counts`
  (`s_free_blocks_count` and `s_free_inodes_count`, adjacent, into the primary superblock).
  `ext2_block_alloc(volume, goal, &block)`: no free blocks → `-ENOSPC`; a goal outside the
  data area → the first data block; `groups + 1` rounds from the goal's group (the goal's
  group from the goal, the others from 0, the goal's group again from 0: a block before the
  goal is found last instead of never), groups with no free blocks skipped, the last group's
  real size; found → the bit set, both counters −1, descriptor and counts written, the block
  zeroed; nothing found despite the counters → `-EIO`. Block = `first_data_block` + group ×
  `blocks_per_group` + bit. `ext2_block_free(volume, block)`: outside the data area or already
  free → `-EIO`; the bit cleared, both counters +1, both written. Only the primary superblock
  and descriptors (the `sparse_super` backups go stale, as on Linux).
- **Inodes on the disk:** `ext2_inode_byte(volume, ino)` = the group's `bg_inode_table` ×
  block size + slot × `inode_size`, the one formula for reads (`ext2_node_get` splits it into
  block and place) and writes. `ext2_inode_store(n)` (caller holds `n->lock`) writes
  `i_size`, `i_blocks`, `i_block` and, for regular files only, `i_size_high` (a directory's is
  `i_dir_acl`), field by field through `ext2_disk_write`: nothing is read, and fields it does
  not own (links, times) are never rewritten (`ext2_links_store` writes `i_links_count`).
- **Nodes** (`ext2_node_t` = `vfs_node_t` (as `base`) + `volume`, `ino`, a copy of `i_block[15]`,
  `blocks` (`i_blocks`), `flags` (`i_flags`), `free_on_release` (its last name was
  removed), `lock` (a mutex: `block[]`, `blocks`, `base.size` and `nlink`, and a directory's
  records: held by `ext2_read`, `ext2_write`, `ext2_truncate`, `ext2_readdir`,
  `ext2_lookup`'s walk, `ext2_create` and `ext2_unlink`; a directory's lock before its
  children's; lock order
  `n->lock` → `volume->lock` → the cache's), `cache_link`; ops `ext2_ops`, or
  `ext2_read_only_ops` (no `write`: the VFS refuses write opens with `-EROFS`) on a `read_only`
  volume):
  `ext2_node_get(volume, ino, parent, &node)`, under `volume->lock` (a mutex: it may read the disk; taken
  before the cache's locks, never inside them): ino 0 or past `s_inodes_count` → `-EIO`; a cached
  node is returned only through `vfs_node_tryget` (at 0 it is dying: unhashed, and a fresh one is
  read); otherwise the inode is found at group `(ino-1) / inodes_per_group`, slot `(ino-1) %
  inodes_per_group`, `inode_size` bytes each, from the group's `bg_inode_table`; only regular
  files and directories become nodes (`-ENOENT` otherwise). The node gets `mode & 07777`,
  `mtime`, `nlink` (`i_links_count`), `size` (`i_size`, plus `i_size_high << 32` for files:
  large_file), `parent` (the directory it was found in, with a reference, so `..` stays valid;
  the root is its own parent). **Release:** unhash under the lock if still linked, `kfree`, then
  put the parent after the lock (that may release it in turn: a chain of releases up the tree).
- **Inode allocation** (bitmaps and counts under `allocation_lock`):
  `ext2_inode_alloc(volume, parent, directory, &ino)`: no free inodes → `-ENOSPC`; the parent's
  group first, then each other group once (`groups` rounds: an inode has a goal group, not a
  goal bit, so every group is searched from its start), groups with no free inodes skipped;
  group 0 from bit `first_ino - 1` (a reserved inode is never given out, even with its bit
  clear), the last group's real size; found → the bit set, both counters −1 (and
  `bg_used_dirs_count` +1 for a directory), descriptor and counts written; ino = group ×
  `inodes_per_group` + bit + 1 (inodes count from 1); nothing found → `-EIO`. The slot is not
  touched: `ext2_inode_init(volume, ino, mode, links, time)` zeroes all `inode_size` bytes (a
  reused slot keeps its last owner's block map, `i_dtime` and in-inode extended attributes,
  `ext_attr` being on), writes an `ext2_inode_t` with the mode, the links and the three times,
  and `want_extra_isize` at byte 128. `ext2_inode_free(volume, ino, directory)` (called by
  `ext2_release`): below `first_ino` or past the count → `-EIO`; `i_dtime` = now
  first, outside the lock (non-zero means deleted to `e2fsck`, 0 an orphan; and one below
  `s_inodes_count` is read as the next inode of the orphan list, a "corrupted orphan list",
  so it is at least `s_inodes_count`, which matters with a clock stuck in 1970), and `i_links_count` 0 (e2fsck calls an inode with links in use whatever its bit says;
  a create or mkdir failing after `ext2_inode_init` gives back a slot still saying 1 or 2:
  the full-disk test found it), then the bit cleared (already
  clear → `-EIO`), the counters +1 (`bg_used_dirs_count` −1), both written. On the test disk:
  `first_ino` 11, the first free inode 29, `want_extra_isize` 32.
- **`ext2_slot(volume, n, table, index, goal, create, &block)`:** one block pointer: `n->block[index]`
  (table 0) or entry `index` of table block `table`. With `create` and a 0 there:
  `ext2_block_alloc(*goal)`, linked at once (in `n->block[]`, or written into the table; if that
  write fails the block is freed again), `n->blocks += block_size / 512` (tables count, as in
  `i_blocks`). `*goal` moves past every block seen (NULL: not tracked; readers).
- **`ext2_file_block(volume, n, logical, goal, create, &block)`:** 12 direct pointers, then
  `i_block[12..14]` with 1, 2, 3 levels of tables of `block_size / 4` entries (256 with 1 KiB
  blocks: +256 KiB, +64 MiB, +16 GiB); walks down one slot per level like a page table; without
  `create` 0 anywhere is a hole, with it every missing table and the data block are created on
  the way down; past the triple range `-EFBIG`.
- **Directories:** the one loop over a directory's records is the **cursor**
  (`ext2_dir_cursor_t`, C#'s `IEnumerator`; the caller holds `dir->lock` for its whole life):
  `ext2_dir_cursor(dir)` starts it, declared `release_with(ext2_dir_cursor_close)` so the
  block's lease goes back however the function leaves. It holds the logical block, its lease,
  the current record's `offset` and the one before it (`previous`, `UINT32_MAX` first in a
  block). `ext2_dir_next_record` steps one record (unused ones too: `ext2_dir_add` looks for
  room in them), block by block, holes skipped; `ext2_dir_next` skips inode 0 (deleted);
  `ext2_dir_find(c, name, length)` stops at a used record with that name (exact,
  case-sensitive); all return 1 at a record (`c->entry`), 0 past the last, -errno.
  `ext2_dir_writable(c, offset)` is the current block's record to change between
  `begin_write`/`end_write`. Each record is checked first (`ext2_record_bad`): 8 bytes of
  header left in the block, `rec_len` ≥ 8, a multiple of 4, inside the block, holding `8 +
  name_len` → else `-EIO` (never a loop or a read past the block). `ext2_dir_lookup(dir, name,
  length, &ino, &file_type)` (either may be NULL) → 1/0/-errno with the cursor closed on
  return, so `ext2_node_get` (volume lock, disk reads) can follow with no lease held; create,
  unlink, mkdir, rmdir and rename's `ext2_rename_get` all find names through it. `readdir`
  counts shown entries (regular files and directories: others are skipped and not counted,
  so indexes stay dense) up to `index`; `.` and `..` come from the disk. `lookup` is
  `ext2_dir_lookup` under the lock, then `ext2_node_get`; a match that is not a file or
  directory is `-ENOENT`. `ext2_dir_empty`: 0 at any used name but `.`/`..`, else 1.
  Linux's ext2 works the same way (`ext2_find_entry` returns the record and its page); it also
  keeps positions across calls (rename finds each name once), where ours searches by name
  again inside `ext2_dir_remove`/`_set`: a kept position would need `remove` to rescan its
  block for `previous`, since an `ext2_dir_add` meanwhile can split the record before it.
  `ext2_dir_add(dir, name, length, ino, file_type)` (lock held, the name checked absent): the
  first record whose `rec_len` minus what it uses (`EXT2_DIRENT_SIZE(name_len)`, 0 for a
  deleted one) holds the new record is split: it keeps what it uses, the new record takes the
  rest, so the chain still ends at the block's end (the test disk's root: `sparse` at 396 has
  `rec_len` 628 for 16 used bytes); written in place in the leased buffer between
  `begin_write`/`end_write`. No room: a new block past the end (`ext2_file_block` with create:
  zeroed, counted, a table if needed) holding one record that covers it, the size +1 block,
  the inode stored. **Create** (`ext2_create(dir, name, length, mode, &child)`, the `create`
  node op, writable volumes only): under the directory's lock; `EXT2_INDEX_FL` → `-EROFS`
  (adding a record without updating the hash index would hide it from Linux's lookups); the
  name found by `ext2_dir_lookup` (any type: `link`, a symlink, too) →
  `-EEXIST`; `ext2_inode_alloc` (the directory's group), `ext2_inode_init(EXT2_S_IFREG | mode
  & 07777, 1 link, now)`, then `ext2_dir_add` (`EXT2_FT_REG_FILE`): the name
  last, so no record points at an unprepared inode; a failure of either gives the inode back.
  Then `ext2_node_get` (its error returned; the file stays on the disk). The directory's
  links stay (a file adds no `..`); its mtime and ctime become the same now. `ext2_create` must not call
  `ext2_lookup` (it takes the same, non-recursive lock). `ext2_dir_remove(dir, name,
  length)` (lock held): the record found by name is swallowed by the record before it in its
  block (its `rec_len` grows by the removed one's: the test disk's `link`, 12 → 640 if
  `sparse` went), or, first in its block, gets inode 0 (`previous` follows one record behind,
  deleted ones included); `-ENOENT`, `-EIO` for a corrupt record. A directory never shrinks.
- **Deleting** (its own section, after "File data"): `ext2_unlink(dir, name, length)` (the
  `unlink` node op, writable volumes only), under the directory's lock: `EXT2_INDEX_FL` →
  `-EROFS`; `ext2_dir_lookup` (not found, or a kind the VFS cannot show (a fifo, socket or
  device file) → `-ENOENT`); symlinks unlink like files; the node read *before* anything changes (`ext2_node_get`: a failure later
  never leaves a nameless file with a link); a directory → `-EISDIR` (rmdir's); 0 links
  already → `-EIO`; `ext2_dir_remove`; then under the file's lock `nlink` −1 and
  `i_links_count` written (a `uint16_t`, 2 bytes), at 0 `free_on_release` set (even if the
  write failed: the name is gone either way). The node is put after the directory's lock.
  **`ext2_release`** (moved here, after what it calls): with `free_on_release`,
  `ext2_truncate(node, 0)` and `ext2_inode_free` first (a failure is logged and leaks:
  `e2fsck` mends a leak), then the unhash, `kfree` and the parent's put as before. Only the
  flag frees, never `nlink == 0` alone (a corrupt record pointing at a 0-link inode must
  not free it on a lookup). Freeing before the unhash is safe: a create that reuses the
  inode meanwhile finds the dying node at 0 references and reads the new one.
- **Directories made and removed** (`namespace.c`). A directory has 2 links when empty (its
  name and its `.`); its parent one more per subdirectory (the child's `..`; the test disk's
  root: 5); `bg_used_dirs_count` counts them per group (6 on the test disk). `ext2_mkdir(dir,
  name, length, mode)`, under the parent's lock: `EXT2_INDEX_FL` → `-EROFS`, a removed parent
  (`nlink` 0) → `-ENOENT`, `EXT2_LINK_MAX` (32000) links → `-EMLINK`, the name taken →
  `-EEXIST`; `ext2_inode_alloc(…, directory = true)`, `ext2_inode_init(EXT2_S_IFDIR | mode, 2
  links, now)`, `ext2_node_get`; then under the new directory's lock two
  `ext2_dir_add`s on the empty node: `.` (the first block, one record covering it) and `..`
  split off it, `grow/`'s layout (`.` 12 bytes, `..` the rest); then its name in the parent
  (`EXT2_FT_DIR`) and the parent's `nlink` +1 (`ext2_links_store`, which writes
  `i_links_count` from `nlink`; unlink uses it too). A failure before the node exists frees the
  inode; after, the node is marked (`nlink` 0, `free_on_release`) and the put frees its block
  and inode. `ext2_rmdir(dir, name, length)`: the name looked up like unlink's (`-ENOENT`), the
  node read, not a directory → `-ENOTDIR`; under its own lock (parent before child, so no
  create can slip in) `ext2_dir_empty` (stops at any name but `.`/`..`) → else
  `-ENOTEMPTY`, `ext2_dir_remove`, its links to 0 (both at once, as Linux) and
  `free_on_release`; then the parent's `nlink` −1. The last put frees it (`ext2_inode_free`
  with `directory`: `bg_used_dirs_count` −1). `ext2_create` and `ext2_mkdir` refuse a parent
  with `nlink` 0 (`-ENOENT`): a directory removed while still held takes no new names.
- **Rename** (`ext2_rename`, `namespace.c`, D10g): one at a time per volume
  (`volume->rename_lock`, Linux's `s_vfs_rename_mutex`): so only a rename ever holds two
  directories' locks, and no `parent` changes while one walks them. `ext2_lock_two` takes an
  ancestor's lock before its descendant's (`ext2_is_under` walks `parent` up to the volume's
  root), the same directory once; it is used as the `ext2_dirs` guard. Every release is
  scoped (`rename_lock` guard, `source`/`target` `release_with(vfs_node_put_ref)`, the
  `ext2_dirs` guard in an inner block), so each step is `return_on_error`; they release in
  reverse: directories, nodes, `rename_lock`. The steps are helpers: `ext2_rename_get` (find
  and take a node), `ext2_rename_check` (every refusal, one `return` each),
  `ext2_rename_move_dotdot`, `ext2_rename_drop_target`, `ext2_rename_store`. Every check
  before any write: source missing → `-ENOENT`; a target the VFS can't show (a fifo, socket or
  device file) → `-EEXIST`; both names one inode → 0, nothing done; new directory removed → `-ENOENT`; a
  directory into its own subtree →
  `-EINVAL`; a target holding the source (`mv a/b/x a/b`, where the target *is* the old
  directory, already locked) → `-ENOTEMPTY`, checked before the target's lock; directory onto
  file → `-ENOTDIR`, file onto directory → `-EISDIR`; a directory into a new parent at
  `EXT2_LINK_MAX` → `-EMLINK`; a non-empty target directory → `-ENOTEMPTY`. Then the writes,
  new name first and old name last (a crash leaves two names, never none): a new name is
  `ext2_dir_add`, a replaced one `ext2_dir_set` (`directory.c`: the record's inode and type
  rewritten in place, so the name never disappears); a directory changing parent gets its `..`
  rewritten in place too (it must stay the second record), old parent `nlink` −1 and new +1;
  `ext2_dir_remove` of the old name; a replaced target loses its name (a directory both links,
  and its `..` from the new parent) and is freed at its last put (`free_on_release`); the
  source's ctime, both directories' links and times stored once. After the directory locks,
  still under `rename_lock`, the source's node moves under its new parent
  (`vfs_node_set_parent`), so `..` and `getcwd` from inside a moved directory follow it.
- **Read** (`ext2_read`): clamped to the size; per ext2 block: `ext2_file_block`, a hole → `memset` 0,
  else the slice copied from the leased block; errors are returned as is.
- **Write** (`ext2_write`, under `n->lock`): 0 bytes → 0; at or past `max_file_size` → `-EFBIG`,
  cut to it; the goal starts after the block before `offset` (else at the inode's group's first
  block); per ext2 block `ext2_file_block` with create (a 0 block with success → `-EIO`), then
  `ext2_block_write`. Errors leave the loop instead of returning: the size grows to what was
  written, and if the size or `blocks` changed the inode is stored (`ext2_inode_store`), so
  blocks linked before an error are in the inode (consistent, maybe unused); returns the bytes
  written, or the error if none were. Any bytes written set mtime and ctime (`ext2_times_store`). `VFS_APPEND` as the offset is
  replaced by the size right after the lock is taken (`O_APPEND`).
- **Truncate** (`ext2_truncate`, under `n->lock`): past `max_file_size` `-EFBIG`; growing or
  the same size only sets the size (a hole) and stores the inode. Shrinking: the new last
  block's bytes past the new end are zeroed (`ext2_block_zero` takes a range), so they read
  as zeros if the file grows again; `keep` = the blocks that stay (`ceil(size / block size)`);
  the direct pointers from `keep` on and each tree go through `ext2_truncate_branch(volume,
  n, &slot, depth, span, from)`: a depth-0 slot is a data block (freed), a table's entries
  are walked (read through `ext2_slot` without create), each subtree from its relative cut
  (`from - start`, or 0 when entirely past it), an entry written back only when it became 0,
  and a table left with no pointers freed too (children before their table). A freed block's
  pointer is cleared and `blocks` counted down whether the free succeeded or not (a leak is
  mended by `e2fsck`, a block with two owners loses data). The size is set and the inode
  stored whatever happened; the first error is returned.
- **Boot mount** (`ext2_init`, after `block_cache_init`): for each `block_at(i)` (the block table in
  registration order) `ext2_mount`; `-EINVAL` skips quietly, other errors are logged; the first
  one is `vfs_mount`ed on `/mnt` (an empty directory of the initrd, `MOUNT_POINTS` in
  `grub/Makefile`), its reference put (the mount keeps one), and logged (`ext2: hda mounted on
  /mnt`); none: `ext2: no disk to mount`.
- **`s_state`:** `ext2_mount` of a writable volume, as its last step: a clear `EXT2_VALID_FS` or
  a set `EXT2_ERROR_FS` prints `ext2: hda was not cleanly unmounted or has errors: run e2fsck`
  (it mounts anyway, like Linux); `ext2_state_store` clears `EXT2_VALID_FS` on the disk (a
  failure puts the root and frees the volume); the volume's `halt_hook` (`ext2_halt`, which
  sets the bit again) is added only then, when nothing can fail. A crash or panic leaves the
  bit clear. Read-only volumes leave `s_state` alone. `volume->state` keeps the value.
- **ext2 self-test** (`selftest/ext2.c`, after the block one, whose exact cache counts it
  would disturb): `/mnt` is inode 2, a mount, on its own `st_dev`, `0755`, plausible mtime,
  `..` is `/`; the listing in disk order (`.`, `..`, `lost+found`, the 255-character name,
  `big.txt`, `docs`, `empty`, `grow`, `hello.txt`, `sparse`; `link` not shown) and `nlink` = 2 +
  subdirectories; readdir's inode = lookup's. Lookups: `link`, a prefix, a longer name, other
  case → `ENOENT`, 256 characters → `ENAMETOOLONG`, `..` inside the file system reaching the
  same nodes. Nodes: two lookups one node (`refs` 2, parent `/mnt`, `/mnt` +1); the last put
  frees it and lets `/mnt` go; a fresh node after; `docs` holds `/mnt`, a held `file.txt` holds
  `docs` through `nested` and `deep`, putting it releases the chain. Reads: three small files
  exactly, `empty` 0 bytes, `big.txt` whole (every line) and seven pieces across direct /
  single / double-indirect boundaries and the end equal to it with a canary, 0 at and past the
  end; `sparse`'s hole zeros; `hello.txt` opens `O_RDWR` with both flags, a directory opens and
  reads `EISDIR`. Writes (`ext2_test_write`): six overwrites of `big.txt` (one byte, across
  blocks 0–1, direct → single, one single-indirect block, single → double, inside double) read
  back with the bytes around them unchanged; the last 5 bytes exactly, 0 bytes 0 (also at the
  end), `UINT64_MAX` `-EFBIG`; `sparse`'s blocks 0 and 16 overwritten up to its hole, the hole
  still zeros; `empty` 0 bytes 0, `docs` `-EISDIR`; everything restored, no size changes (the
  `ext2` test reads these files later). Broken disks: an
  overlay block device reads the test disk through `block_read` and patches 1–4 bytes, one
  device per case (the cache is keyed by device): unchanged mounts, read-only (overlays have
  no `write`); an unknown `ro_compat` bit (`0x400`) mounts and reads, `hello.txt` has no
  `write` op and `vfs_write` gives `-EROFS`; no magic, revision 0, an
  unknown incompat feature, no `FILETYPE`, 8 KiB blocks, 200-byte inodes → `-EINVAL`; more
  blocks than the disk, no inodes per group, more inodes than the groups, an inode table at
  block 0 → `-EIO`; a regular-file root → `-EIO`; a zero / unaligned / too long `rec_len` and a
  name longer than its record in the root directory → mount works, `readdir` and `lookup` give
  `-EIO`. Mounted overlays stay allocated (no unmount). Growth (`ext2_test_grow`, on
  `grow/`; after each write a sync, then the raw inode's `i_size`/`i_blocks` and both free
  counts, the superblock's and group 0's): `small` +1100 bytes at 5 (`i_blocks` 4, 1 block);
  `holes` at 2000 (a direct hole: 8, 1) and at logical 13 (inside the table: 10, 1), the rest
  still zeros; `empty` 13 KiB at once (12 direct, the table and one more: 28, 14); 1 byte at
  the largest file's size `-EFBIG` (0 blocks); `long` 8 bytes at logical 524 (a new
  second-level table and its block: 610, 2), the gap after its old end zeros, its old last line
  intact. Truncate (`ext2_test_truncate`, the same checks, blocks coming back): `long` to 300 KiB
  (606, 2 back), to 13 KiB + 100 (30, 288 back: 254 single-indirect blocks, the double tree's
  32 and its 2 tables; the single table kept), up to 14 KiB + 50 (a hole, 0 blocks; the cut
  block's tail and the hole read as zeros), to 0 (15 back); `small` to 5 and a write at 1100
  (5..1099 read as zeros), to 5 again; `holes` to 1 KiB (4 back) and its `end` written again;
  `empty` to 0 (14 back); the free count at the end = before the growth test + `long`'s 303;
  `-EFBIG`, `-EISDIR`, `-EINVAL` for `/dev/hda`. Create (`ext2_test_create`, in `grow/`):
  `grow/new` with `O_RDWR | O_CREAT | O_EXCL` and `0640` is an empty file in inode 29 with
  one link, `dev`, all three times the create's second (between the clock before and after,
  `grow/`'s mtime and ctime the same); on the disk both free inode counts −1, bit 28 of
  the inode bitmap set, `bg_used_dirs_count` unchanged, the raw slot: mode `0x8000 | 0640`,
  the three times, size, `i_dtime`, `i_blocks` 0, zeros elsewhere, `i_extra_isize` 32 and zeros after it;
  written and read back; `O_EXCL` again `-EEXIST`, `O_CREAT` alone opens it (inode 29, size
  7); 90 more names (`f000`…, 12-byte records) give `grow/` a second block (size 2048,
  `i_blocks` 4 on the disk), each looks up to inode 30 + i, 91 inodes and 2 blocks taken in
  all; refusals: `grow/dir/` `-EISDIR`, a missing parent `-ENOENT`, `hello.txt/new`
  `-ENOTDIR`, `/usr/new` and `/dev/new` `-EROFS`, `link` `-ENOENT` (`-EEXIST` with `O_EXCL`),
  `docs` opens read-only and is `-EISDIR` for writing, a 256-byte name `-ENAMETOOLONG`, and
  no inode taken by any of them. Unlink (`ext2_test_unlink`): `grow/new` opened, then
  unlinked: lookup `-ENOENT`, `nlink` 0 and `i_links_count` 0 on the disk, still written and
  read (13 bytes), no inode or block back while open; the close gives back its inode and
  block (both counts), bit 28 clear, `i_dtime` between the clock before and after the close; a create then gets
  inode 29 again, and unlinking it closed frees it at once; the 90 `f…` names go (91 inodes
  back in all); the free counts equal those before the creates but for `grow/`'s second
  block, and `grow/` lists 7 entries again; refusals: `docs`, `docs/`, `docs/.`, `docs/..`
  and `/` `-EISDIR`, `hello.txt/` `-ENOTDIR`, a missing name and `link` `-ENOENT`,
  `/sbin/init` `-EROFS`, none changing the counts. e2fsck after a run: 28 inodes and
  609 blocks used (`grow/`'s second block stays), e2fsck clean. The `-EFBIG` write test uses
  `VFS_APPEND - 1` (`UINT64_MAX` appends). `disk_u32`'s sector is `static`: inlined into every
  caller with its own 512 bytes, it once took `ext2_test_unlink`'s frame to 15 KB of the 16 KB
  boot stack, and the calls below ran past its end (random `ENOENT`/`EIO`/`ENOTDIR`).
  Directories (`ext2_test_dirs`, in `grow/`): `grow/sub` is inode 29, a `0755` directory with 2
  links, size 1024, parent `grow/`, listing `.` (29) and `..` (20); on the disk its mode,
  links and `i_blocks` 2; `grow/` 3 links (node and disk), `bg_used_dirs_count` +1, one inode
  and one block taken; `sub/..` is `grow/`'s node; `slash/` made and removed with trailing
  slashes; `sub/inner` with a file: `ENOTEMPTY` for both until the file and `inner` go, `sub`
  back to 2 links; `sub` opened, removed: lookup `ENOENT`, `nlink` 0, `grow/` 2 links again,
  still lists `.`/`..`, its `create` and `mkdir` ops `-ENOENT`, still counted until the close,
  then every count back; refusals: `EEXIST` (`grow/small`, `docs`, `link`, `/`), `EROFS`
  (`/usr/new`; rmdir of `/usr` and of `/mnt`, whose parent is the initrd), `ENOENT`,
  `ENOTDIR`, `ENOTEMPTY` (`docs`, `docs/..`), `EINVAL` (`docs/.`), `EBUSY` (`/`). A full disk
  (`ext2_test_full`, about 3 s of the run): `grow/full` written 4 KiB per call until the disk
  runs out (a short write, then `-ENOSPC`), its size what was written, both free counts 0 on
  the disk, one more byte `-ENOSPC`; full, a create works (no block needed) but writing to it
  is `-ENOSPC`, a `mkdir` is `-ENOSPC` and keeps neither its inode nor the used-directories
  count; every chunk's number reads back, every 64th chunk byte for byte; unlinked while open
  it keeps its blocks until the close, then every block and inode is back. e2fsck after it:
  clean (it first caught freed inodes keeping their link count).
- **`ext2` test** (`user/tests/ext2`): the listing with types and the dots as inode 2, `link`
  absent, `hello.txt`'s `d_ino` = `st_ino`, `docs/deep/nested` lists `file.txt`, `/mnt/..` lists
  `usr`; `stat`: `/mnt` `0755`, inode 2, `nlink` 5, `st_dev` unlike `/` and `/dev`, `hello.txt`
  21 bytes one link, a path through `..` the same inode, `big.txt` `0644` with its size,
  `fstat` byte-identical; reads of the small files, `empty`, all of `big.txt` through 256-byte
  `read`s, `lseek` to lines 0/127/128/1535/1536/34303/34304/38399 (both sides of each block-kind
  boundary), `SEEK_END`, the last 5 bytes; `sparse`'s zeros; writes: `HELLO` over `hello.txt`
  through `O_RDWR` (position 5), read back through a second fd, 6 bytes at 15 (up to the end
  exactly), 0 bytes 0, `st_size` unchanged, restored; `big.txt` `O_WRONLY` across lines
  1535/1536 (direct → single), `read` on it `EBADF`, read back through another fd, restored;
  growth on `grow/user`: one 3000-byte `write`, `fstat` 3000, an append at `SEEK_END`, read back
  through a second fd, 3 bytes at 10000 (size 10003, the gap zeros); truncate on `grow/user`:
  `ftruncate` to 3003 (the kept bytes) and up to 5000 (zeros, the offset unmoved), `truncate`
  to 100, `O_RDONLY | O_TRUNC` ignored, `O_WRONLY | O_TRUNC` empties; `EINVAL` (a read-only
  fd, a negative length, `/dev/null`), `EISDIR`, `EROFS` (the initrd), `ENOENT`; create:
  `grow/made` with `O_CREAT | O_EXCL` and `0600`, written, `stat` (`S_IFREG`, `0600`, 19 bytes,
  one link), read back; `O_EXCL` again `EEXIST`; `creat` empties it and keeps `0600`;
  `made/` `ENOTDIR`, `newdir/` `EISDIR`, a missing parent and `link` `ENOENT`, `creat` on the
  initrd `EROFS`; unlink: `grow/made` (then `ENOENT`), a temp file unlinked right after its
  open, written, read back, `st_nlink` 0, gone after the close; `O_APPEND` through two fds,
  one seeked back to 0: `aaaabbbbcccc`, the offset 12 after; `EISDIR`, `ENOTDIR`, `ENOENT`
  (missing, `link`), `EROFS`; directories: `mkdir` of `grow/udir` `0700` (`stat`: a directory,
  2 links; `grow/` 3), listed as `.` and `..` only, a file inside, `rmdir` `ENOTEMPTY` (and
  its `strerror`), then `udir/` removed, `grow/` 2 again; `EEXIST`, `EROFS`, `ENOTDIR`,
  `EINVAL`, `EBUSY`;
  `ENOENT` (`link`, missing), `ENOTDIR` (`hello.txt/`, `opendir` of a file, `getdents` on a
  file), `EISDIR`, `EBADF` (write); fd 3 free at the end.

### Userland libc (`libc/`)

Our own libc until the start of roadmap phase D, then mlibc in user space (see `ROADMAP.md`).

- **Two libraries, one tree** (`libc/Makefile`): `libk.a` (kernel flags, `-D__is_libk`) and `libc.a`
  (`USER_CFLAGS`, `-D__is_libc`), each with its own object tree. In `subdir.mk`, `local_sources` go
  into both, `hosted_local_sources` (syscalls, stdio streams, `errno`, `exit`, `malloc`) only into
  `libc.a`.
  `libk.a` = `mem*`/`str*` (incl. `strlcpy`, `strcmp`, `strncmp`, `strchr`, `strspn`, `strcspn`,
  `strpbrk`, `strtok_r`), `vsnprintf`/`snprintf`, `abs`/`atoi`. User-only: `strtok` (hidden static
  position), `strdup` (`malloc`), `getenv` (`environ`), `strerror` (a table indexed by errno with
  designated initializers, NULL gaps and out-of-range codes → `"Unknown error"`; a new code in
  `<mihos/errno.h>` needs a line there). `<stdlib.h>` defines `EXIT_SUCCESS`/`EXIT_FAILURE`.
- **`crt0.o`** (`libc/arch/x86_64/crt0.S`) is built and installed on its own, not inside `libc.a`
  (archive members are only pulled for undefined symbols, and nothing references `_start`):
  `xor %ebp`; `argc = (%rsp)`, `argv = rsp + 8`, `envp = rsp + 16 + argc * 8` into
  `rdi`/`rsi`/`rdx`, `call __libc_start_main` (never returns). Assembly so the call gets the SysV
  `RSP + 8` alignment (the kernel starts it at a 16-aligned `rsp`).
- **Process start and exit** (`libc/stdlib/`, declarations in `internal/libc.h`):
  `__libc_start_main(argc, argv, envp)` sets `environ` (first: constructors may call `getenv`),
  runs `.init_array` in order, then `exit(main(argc, argv, envp))`. `exit` runs the
  `atexit`/`__cxa_atexit` table newest first (`__run_exit_handlers`, decrementing before each call
  so a handler calling `exit` never reruns one), then `.fini_array` backwards, then
  `__stdio_exit()`, then `_exit`. The table holds 32 `{function, arg}` entries (POSIX's minimum);
  `atexit(f)` stores `f` cast to take a `void *` (not portable C, fine on x86-64, as in musl).
  `__dso_handle` is defined in `atexit.c` (no toolchain `crtbegin.o`); never compared.
- **Constructor arrays** (`user.ld`): `.init_array`/`.fini_array` (and `.ctors`/`.dtors`, in
  case GCC emits the older form), prioritized entries first, between `__init_array_start/end` and
  `__fini_array_start/end` (hidden), in the data segment. C programs have empty arrays.
- **C++ runtime** (`libc/cxx/`, in `libc.a` so it leaves with our libc at phase D): `operator
  new`/`new[]` on `malloc` (size 0 → 1; out of memory prints and `abort`s: no `std::bad_alloc`),
  `delete`/`delete[]` and their sized variants on `free`, `__cxa_pure_virtual` (prints, aborts).
  No `<new>` header yet (no placement new). `stdbool.h` defines `bool` only for C; `_exit` uses
  `__attribute__((noreturn))` instead of `_Noreturn`, so every libc header works from C++.
- **Processes:** `posix_spawn` (`<spawn.h>`, `libc/spawn/`): POSIX signature, only NULL file
  actions and attributes (`ENOSYS` otherwise); returns the error number, not `-1` + `errno`
  (`__syscall`). `waitpid` (`<sys/wait.h>`, `libc/wait/`): options must be 0 (`EINVAL`), `-1` +
  `errno` otherwise. `WEXITSTATUS`/`WTERMSIG`/`WIFEXITED`/`WIFSIGNALED` decode the status.
  `environ` is in `libc/unistd/environ.c`.
- **`vsnprintf`** (`libc/stdio/vsnprintf.c`, C99 semantics, shared with the kernel): every
  character goes through `output_char`, which writes only while `length + 1 < size` and always
  counts; so the output never overruns, is terminated when `size > 0` (size 0 writes nothing, `str`
  may be NULL), and the return value is the full length (`>= size` means cut). `spec_parse` reads
  flags `- 0 + space`, width and precision (digits or `*`), lengths `hh h l ll z` (`hh`/`h` read an `int` and narrow it back to `char`/`short`, C11 7.21.6.1);
  `output_number` builds digits backwards in a local buffer, applies precision (minimum digits;
  `%.0d` of 0 prints nothing), sign and padding (`0` only without `-` and precision, zeros after
  the sign); magnitudes as `0ULL - value` (no overflow at `LLONG_MIN`). Conversions `d i u x X o p
  c s %`; `%p` is 16 zero-padded hex digits without `0x` (as the kernel always printed); `%s` NULL
  prints `(null)`; unknown conversions print as written. The helpers take a `va_list *` of a
  `va_copy`: a parameter's address is not a `va_list *` on x86-64 (array type). `snprintf` wraps
  it; `kvprintf` and `vfprintf` clamp the returned length to their buffers.
- **Private headers** (never installed, `-Iinternal -Iarch/$(ARCH)`): `internal/syscall.h`
  (`__syscall(...)` counts its arguments and picks `__syscallN`; `syscall(...)` turns `-errno` into
  `-1` + `errno` via `__syscall_ret`, Linux convention `-4095..-1`) and `arch/x86_64/syscall_arch.h`
  (inline asm per argument count: `int $0x80`, `rdi rsi rdx`, `r10 r8 r9` bound with register
  variables, only a `"memory"` clobber since the kernel preserves every register but `rax`; cast
  macros named like the functions so pointers can be passed). `internal/FILE.h` holds stdio's
  internals, `internal/malloc.h` the allocator's. Shared internals are `__`-prefixed, one per file,
  declared (and `extern` for data) in the internal header, defined once.
- `errno` is a plain global (thread-local once user threads exist). `unistd`: `write`, `read`,
  `close`, `lseek`, `_exit`, `brk`, `sbrk`, `isatty` (musl's: `ioctl(fd, TIOCGWINSZ)` succeeds;
  `ENOTTY`/`EBADF` come from the kernel), one function per file; `open` in `libc/fcntl/`
  (`<fcntl.h>`, variadic for a later `O_CREAT` mode). `O_*` and `SEEK_*` come from the uapi
  `<mihos/fcntl.h>` (also included by `<stdio.h>` and `<unistd.h>`); `off_t` is `long` (64-bit).
  `exit`: see process start and exit;
  `abort` raises `SIGABRT` (see "Signals"; no destructors run).
- **`brk`/`sbrk`:** `brk` uses `__syscall` (the kernel returns an address, not `-errno`) and sets
  `ENOMEM` when the answer differs from the request. `sbrk` asks the kernel for the break on every
  call (no cache to go stale after a direct `brk`), rejects increments that wrap, returns the old
  break or `(void *)-1`.
- **stdio** (output side done): `FILE` is opaque in `<stdio.h>`; `struct _FILE` has `fd`, `flags`
  (`F_READ/F_WRITE`, `F_EOF/F_ERR` indicators, `F_LINEBUF/F_NOBUF`), `mode` (none/read/write: what
  the one buffer holds), `buffer`/`size`/`pos`/`len`, `ungot`, `next` (list of open streams from
  `__stdio_head`). Static `BUFSIZ` buffers: `stdin` line-buffered, `stdout` line-buffered **only
  on a terminal** (`F_TTYCHECK`: its first `__fwritex` asks `isatty` once, drops `F_LINEBUF` for
  a file or pipe, and restores `errno` around the check), `stderr` unbuffered. `__fwritex` is the only code that fills the
  output buffer: pending bytes always leave first; line-buffered streams flush up to the last `'\n'`;
  unbuffered or oversized data is written directly in one go. `__write_all` loops over short writes
  (`<= 0` → `F_ERR`), `__fflush_one` writes pending output and empties the buffer (dropped on error).
  `fflush(NULL)` walks the stream list. `ferror` reads `F_ERR`. Public functions are thin wrappers: `fputc`, `fputs`,
  `puts`, `putchar`, `fwrite`, `printf`/`fprintf`/`vprintf`/`vfprintf` (formats into a `BUFSIZ`
  stack buffer, or the heap when longer, then one `__fwritex`).
- **stdio input:** in `MODE_READ` the buffer holds `[pos, len)` unread bytes from the last `read`.
  `__fillbuf` (returns 0 or `EOF`) is the only reader: not readable → `F_ERR`; `F_EOF` set → `EOF`
  without reading (sticky until `clearerr`); flushes the stream's own pending output before taking
  the buffer; flushes every line-buffered stream in `MODE_WRITE` (a prompt without `'\n'` shows
  before blocking, C11 7.21.3); `read(fd, buffer, size)` (the console returns at most one line):
  0 → `F_EOF`, < 0 → `F_ERR`. `fgetc`: `ungot` first, then the buffer, refilling when
  `pos == len`; returns 0..255 or `EOF`. `getc`/`getchar` wrap it. `ungetc`: one byte, stored as
  `unsigned char` (also the return value), clears `F_EOF`. `fgets`: loops `fgetc` until the `'\n'`
  (kept), `n - 1` characters or `EOF`; NULL for `EOF` before any character or a read error; a cut
  line continues in the next call. `feof`/`clearerr` on the flags. Ctrl+D mid-line hands over the
  typed bytes; a second one on the empty line is the end of file.
- **Streams on files** (C7b step 1): `fopen(path, mode)` turns the mode into `F_READ`/`F_WRITE`
  and `open` flags (`__mode_flags`: `r` `O_RDONLY`; `w` `O_CREAT | O_TRUNC`; `a`
  `O_CREAT | O_APPEND`, the kernel finds the end; `+` makes it `O_RDWR` without creating or
  emptying more than its letter does; `x` adds `O_EXCL` to `w`/`a`; `b` and the rest ignored;
  another first letter `EINVAL`), opens with `0666`, then `__stream_new`: one `malloc` holding
  the `FILE` and its `BUFSIZ` buffer right after it (`(unsigned char *)(f + 1)`, one `free`),
  `F_LINEBUF | F_TTYCHECK` (fully buffered unless the first write finds a terminal, as C asks),
  pushed on the front of the list (`__stdio_head` is no longer `const`). `fdopen` checks the fd
  with `fcntl(F_GETFD)` (`EBADF`) and never creates or empties. `fileno`. `fclose` flushes,
  closes the fd, unlinks the stream through a pointer to the slot holding it (`FILE **link`:
  the head or a `next`, no special case for the first) and frees it, `EOF` if the flush or the
  close failed; `stdin`/`stdout`/`stderr` are `F_STATIC`: never freed, left with no direction,
  so a `printf` after `fclose(stdout)` fails instead of writing to whatever gets fd 1. The
  `streams` test (files in `/mnt`).
- **Positions** (C7b step 2): the fd runs ahead of the stream. Reading, one `read` fills the
  buffer, so the stream is `len - pos` (plus 1 for an `ungetc` byte) behind the fd's offset;
  writing, it is `pos` pending bytes past it. `__stream_sync` makes the two agree and empties
  the buffer (`MODE_NONE`): output flushed, or input given back with
  `lseek(fd, -ahead, SEEK_CUR)` (on a pipe or terminal that fails, `errno` kept, and those
  bytes are dropped). It starts `fseek`, `fclose`, `fflush` of one stream (an input stream
  included, POSIX 2008; `fflush(NULL)` still only writing streams, as glibc), `exit`
  (`__stdio_exit` syncs every stream, as POSIX's exit = fclose: a process sharing the fd
  finds it where this one stopped reading) and `__fwritex`'s switch from reading to writing
  (C asks for an `fseek` between them; glibc copes without, so do we). `ftell`: in write mode
  flush first (in `a` mode only the kernel knows where the bytes land), then
  `lseek(fd, 0, SEEK_CUR)` minus what is unread and the `ungetc` byte. `fseek`: `whence`
  checked, then an `lseek(fd, 0, SEEK_CUR)` probe (`ESPIPE` before anything is dropped, so a
  failed seek changes nothing), the sync (so `SEEK_CUR` counts from the stream), the real
  `lseek`, `F_EOF` cleared. `rewind` = `fseek(0)` and `F_ERR` cleared. `fread`: the `ungetc`
  byte, then `[pos, len)`, then `__fillbuf` again, whole items counted. `fgetc` refills unless
  the buffer holds input (`mode != MODE_READ`): after a write `pos` counts output, and it used
  to hand that back. In the `streams` test (a `dup`'d fd shows where `fclose`, `fflush` and a
  child's `exit` put the shared offset).
- **Buffering control** (C7b step 3): `setvbuf(stream, buffer, mode, size)` with `_IOFBF` 0,
  `_IOLBF` 1, `_IONBF` 2 (glibc's values) clears `F_LINEBUF`, `F_NOBUF` and `F_TTYCHECK` (an
  explicit choice outlives the terminal check) and sets the mode's flag; the caller's buffer
  (`size` bytes, EINVAL for 0) or, for NULL or `_IONBF`, the stream's own: `own_buffer`
  remembers it (the static arrays, or the bytes after a `fopen`'d `FILE`; stderr has one too
  now). C allows it only before the first read or write; ours syncs first (pending output
  written, read-ahead given back), so it works later too. Unbuffered input (`F_NOBUF` in
  `__fillbuf`) reads one byte at a time: nothing read ahead, as dash reads a pipe. `setbuf` =
  `setvbuf` with `BUFSIZ`, NULL unbuffered. `vfprintf` formats into its 512-byte stack buffer;
  when `vsnprintf` says the text is longer, it `malloc`s exactly that and formats again from a
  `va_copy` (a `va_list` is walked once, like an enumerator), so `printf` is no longer cut
  (`ENOMEM`: -1 and `F_ERR`). In the `streams` test.
- **`stat`/`fstat`** (`<sys/stat.h>`, `libc/stat/`, translator in `internal/stat.h`): POSIX
  `struct stat` with POSIX types (`dev_t`, `mode_t`, `nlink_t`, `uid_t`, `gid_t`, `blksize_t`,
  `blkcnt_t`, `time_t` in `<sys/types.h>`, Linux x86-64 sizes) and `struct timespec` times
  (`<time.h>`), plus `#define st_mtime st_mtim.tv_sec` (and `atime`/`ctime`) for pre-2008 code;
  `S_IF*` from the uapi, `S_ISDIR`/`S_ISCHR`/`S_ISREG`, `S_IRWXU`… permission bits. Both
  functions take the kernel's `struct mihos_stat` into a local and copy it field by field
  (`__stat_from_kernel`), as mlibc's `sys_stat` will.
- **Intrusive containers** (`<sys/list.h>`, `<sys/hashtable.h>`; header-only, used by the kernel
  through libk and by malloc): mechanism only, never allocation or policy, so each user (the
  scheduler, devfs, the block cache…) builds its own structure from them, as Linux does.
  `list.h`: circular doubly linked `list_t`, `list_container`, `list_move_after` (an LRU's
  "most recent"). `hashtable.h`: Linux's hlist, `hlist_head_t` buckets (one pointer) of
  `hlist_node_t` (`next`, `pprev` = the pointer pointing at the node, so `hlist_remove` needs no
  head and no first-node special case), `hlist_insert`, `hlist_remove` (resets the node),
  `hlist_linked`, `hlist_for_each`, `hlist_container`; `HASH_BUCKETS(bits)` buckets, zeroed =
  empty; `hash_64(value, bits)` = `(value * GOLDEN_RATIO_64) >> (64 - bits)` (unsigned, in range
  by construction). The table stores no keys: callers compare their own in the bucket walk.
- **Directories** (`<dirent.h>`, `libc/dirent/`, internals in `internal/dirstream.h`): `DIR` is
  opaque like `FILE`; `struct __dirstream` = `fd`, `pos`/`len` over a `_Alignas(uint64_t)` 2 KiB
  buffer of `getdents` records, and the one `struct dirent` (`d_ino`, `d_type`, `d_name[256]`)
  that `readdir` returns (overwritten by the next call, as POSIX allows). `opendir` = `open(path,
  O_RDONLY | O_DIRECTORY)` + `malloc` (`ENOMEM`, fd closed). `readdir` refills with `getdents`
  when `pos >= len` (`<= 0` → NULL: on the end `errno` is untouched, so callers set it to 0 to
  tell the end from an error), steps `pos` by `d_reclen` and copies the record out. `rewinddir`
  = `lseek` to 0 + empty buffer; `closedir` = `close` + `free`. `getdents(fd, buf, size)` is the
  raw syscall (not POSIX; Linux's `getdents64`). `DT_DIR`/`DT_REG`/`DT_CHR` are the uapi
  `MIHOS_DT_*` (BSD/Linux values); `ino_t` is `unsigned long` in `<sys/types.h>`.
  `<sys/sysmacros.h>`: `makedev`/`major`/`minor` over the uapi `MIHOS_MKDEV`/`MAJOR`/`MINOR`.

### malloc (`libc/malloc/`)

K&R-style free list on `sys/list.h`, single-threaded (no lock yet).

```text
┌─────────────────────┬────────┐┌──────────────────────┐
│ link (prev, next)   │ size   ││ payload ...          │
└─────────────────────┴────────┘└──────────────────────┘
▲ block_t (32 B, aligned(16))   ▲ block + 1: returned by malloc
link.next == MALLOC_MAGIC while allocated; size in UNITs (sizeof(block_t)), header included
```

- **Units:** a request of `n` bytes takes `(n + UNIT - 1) / UNIT + 1` units. Every block starts on a
  `UNIT` boundary (the heap starts page-aligned and grows in whole units), so payloads are 16-aligned.
  Pointer arithmetic on `block_t *` moves in units (`block + n`, `(block_t *)p - 1`).
- **Free list** (`__malloc_free_list`, a sentinel defined in `__malloc_insert.c`): free blocks sorted
  by address. `__malloc_insert` finds the first block above the new one, inserts before it (the
  sentinel when it is last), then merges with the next and the previous block when they touch
  (`a + a->size * UNIT == b`). A fully freed heap is one block again.
- **`malloc`:** `n == 0` → NULL; `n > SIZE_MAX - UNIT` → `ENOMEM`. First fit: an exact fit is
  unlinked; a bigger block gives its **tail** (`block + block->size` after shrinking), so the free
  part keeps its place on the list. No fit → `__morecore(units)`, then search again (cannot fail:
  the new memory merges with the last free block or is big enough alone). Allocations therefore come
  from the top of the heap down.
- **`__morecore`:** at least 64 KiB (`MORECORE_MIN_UNITS`) per `sbrk`; rejects
  `units > INTPTR_MAX / UNIT` (a cast to the signed increment would shrink the heap); the new memory
  becomes one free block through `__malloc_insert`. Memory is never returned to the kernel.
- **`free`:** NULL is a no-op; a header without `MALLOC_MAGIC` (bad pointer, double free: inserting
  overwrites `link.next`) prints to stderr and `abort()`s.
- **`calloc`:** `number > SIZE_MAX / size` → `ENOMEM` before multiplying; always `memset` (reused
  blocks are dirty). A zero count or size returns NULL like `malloc(0)`.
- **`realloc`:** NULL → `malloc`; size 0 → `free` + NULL; fits in the old capacity
  (`(size - 1) * UNIT`) → same pointer (a shrink keeps the whole block); else `malloc` + `memcpy` of
  the old capacity + `free`, the old block untouched on failure.
- Mixing `malloc` with direct `brk`/`sbrk` calls is unsupported (the break could lose its alignment).

## Scheduler

- Every saved thread context is an x86 interrupt frame (`isr_context_t`, 21 qwords incl. `SS:RSP`).
  `thread_t` only stores an opaque `void *context`.
- `isr_common` pushes all GPRs, calls `isr_handler`, and resumes whatever context it returns.
- Preemption: PIT IRQ → `timer_tick()` → `scheduler_tick()` sets reschedule;
  `isr_handler` calls `scheduler_on_interrupt()` on exit (never from CPU exceptions).
- Yield: `arch_yield()` raises `int $0x81` (interrupt gate, DPL 0), so yielded and preempted
  threads share one frame format. `context_switch.S` was removed.
- New threads start from a synthetic frame: `iretq` → `thread_entry` → `call thread_start`
  (keeps SysV 16-byte alignment).
- Ready queue, sleep queue, wait queue lists and each thread's `state`/`run_link`/`wake_tick` are
  scheduler state protected by **IRQs off on purpose** (locking note at the top of `scheduler.c`): a
  spinlock there would be held across the context switch. SMP needs per-CPU run queues and a lock
  handed over the switch (Linux's `rq->lock` / `finish_task_switch`). IRQ gates 32–47 are interrupt
  gates (IF cleared).
- EOI is sent before switching threads.

### Clocks (`driver/clock.c`, `driver/timer.c`, `platform/pc/rtc.c`)

- **The tick:** the PIT divides 1 193 182 Hz by a whole number (`1193182 / 100` = 11931), so
  `platform_timer_init` returns the real tick length, 9 999 312 ns, and `timer_nanoseconds()` is
  ticks × that. Counting 10 ms would run 6 seconds a day fast.
- **The RTC** (`platform_date_read`): CMOS registers through ports `0x70` (index) and `0x71`
  (data): seconds `0x00`, minutes `0x02`, hours `0x04`, day `0x07`, month `0x08`, year `0x09`
  (two digits: 70-99 → 19xx, else 20xx, as Linux; the century register is not standard). Status A
  bit 7: an update is in progress (wait); status B bit 2: binary, else BCD (`0x59` = 59); bit 1:
  24-hour, else 12-hour with bit 7 of the hours meaning PM. Read until two readings agree. Index
  bit 7 masks NMIs until the next index write, so it stays clear, as Linux. Assumed UTC, as Linux
  (Windows keeps local time there; QEMU keeps UTC; Bochs needs `clock: time0=utc`).
- **The clocks** (`clock_init` after `timer_init`, read once): `clock_monotonic()` (ns since boot,
  never jumps), `clock_realtime()` (ns since 1970 UTC: the boot date plus monotonic, so both move
  together), `clock_seconds()` (whole seconds, for file timestamps). `clock_days_from_civil` is
  Howard Hinnant's `days_from_civil`: the year starts in March, so the leap day comes last. One
  tick of resolution.
- **To programs** (`sys/time.c`, libc `time/`): `clock_gettime` (`SYS_CLOCK_GETTIME` 41;
  `CLOCK_REALTIME` 0, `CLOCK_MONOTONIC` 1, Linux's values, in `uapi/mihos/time.h` with
  `struct mihos_timespec`) and `nanosleep` (`SYS_NANOSLEEP` 42). `SYS_SLEEP` 9 was never wired
  up: retired, its number stays free. `nanosleep` sleeps on a queue nobody wakes with
  `wait_queue_sleep_interruptible_timeout` (0 woken, `-EINTR`, `-ETIMEDOUT`), for
  `timer_ticks_for(ns)` ticks: rounded up plus one, since the tick in progress is partly over. A
  handler ends it with `EINTR` and the time left (deadline minus monotonic), even with
  `SA_RESTART`, as Linux. libc: `clock_gettime`, `time`, `nanosleep`, and `sleep` (the seconds
  left, rounded up). The `time` test.
- **CPU time** (`scheduler_tick`, `process_t.cpu_ticks`): sampled, as Linux without precise
  accounting: each tick goes whole to the process it interrupted (the idle thread and kernel
  threads count for nobody). Only the tick writes it, with IRQs off, and a 64-bit load is
  atomic, so no lock. A fork starts at 0 (`kzalloc`), exec keeps it.
  `clock_gettime` of `MIHOS_CLOCK_PROCESS_CPUTIME_ID` (2, Linux's value) gives
  `timer_ticks_to_nanoseconds(cpu_ticks)`; libc `clock()` is that in microseconds
  (`CLOCKS_PER_SEC` 1 000 000, `clock_t` a `long`). In the `time` test.
- **On files** (`fs/ext2/`, the VFS node's `atime`, `mtime`, `ctime`, seconds): mtime = the
  bytes changed, ctime = the inode changed (bytes, links or mode; not "created"), atime = last
  read. A create gives the new inode's three times and its directory's mtime and ctime one
  `clock_seconds()`; `write` (any bytes) and `truncate` (always, even to the same size, as
  Linux's `do_truncate`) set mtime and ctime (`ext2_mark_changed`); a name added or removed
  (create, `unlink`, `mkdir`, `rmdir`) sets the directory's; `unlink` sets the file's ctime
  alone (its link count, not its bytes). A read sets atime under Linux's relatime rule
  (`ext2_atime_due`): only if atime ≤ mtime or ≤ ctime (unread since the change) or a day
  old, so repeated reads cost no disk writes; best effort, never on a read-only volume.
  `utimensat` sets atime and mtime as asked through `ext2_set_attributes` (the
  `set_attributes` op, writable volumes only: the fields `which` names, ctime; the owner and the
  mode have their own stores).
  `ext2_times_store` writes all three with one 12-byte write, in the disk's order (`i_atime`
  8, `i_ctime` 12, `i_mtime` 16, a `_Static_assert` on it). `i_dtime` = the free's time, at
  least `s_inodes_count`. The superblock gets `s_mtime` and `s_wtime` at a writable mount and
  `s_wtime` again at the halt. The initrd's three times are tar's mtime.
- **The calendar** (libc `time/`, UTC only: no `TZ`, no `/etc/localtime`): `struct tm`;
  `gmtime`/`gmtime_r` split seconds with Hinnant's `civil_from_days` (days rounded down, so -1
  is 1969-12-31 23:59:59; `EOVERFLOW` for a year past an `int`); `localtime`/`localtime_r` are
  `gmtime_r`; `timegm` (`days_from_civil`) folds out-of-range months into the year, lets the
  rest carry through the seconds and rewrites `*tm` through `gmtime_r`; `mktime` is `timegm`.
  `strftime`: the C99 conversions plus `%s`, C locale (`%E`/`%O` ignored, an unknown one copied
  as written, `?` for a name out of range, `%z` `+0000`, `%Z` `UTC`); it counts every character
  and stores only while there is room, like `vsnprintf`, and returns 0 if the text and its
  `\0` do not fit; `%c`, `%D`, `%T`… expand their own formats. ISO weeks (`%V`, `%G`): the week
  belongs to the year holding its Thursday. `/bin/date [-u] [+FORMAT]`, GNU's default format.
  The `calendar` test.

### Threads

- `thread_create(entry, arg)`: `kzalloc`'d `thread_t` + 16 KiB `kmalloc`'d stack, flagged
  `THREAD_FLAG_OWNED`. `thread_init(...)` sets up threads on caller-owned memory (idle, tests).
- IDs come from a global counter under `tid_lock` (boot thread = 0).
- `thread_t` has no lock of its own: its fields are either set once before the thread is visible or
  scheduler state, protected by the lock of the list the thread is on.
- `entry(arg)` returning → `thread_start` → `thread_exit()`.
- **Invariant:** `run_link` is in exactly one list — ready queue, a wait queue, the sleep queue or
  the zombie list — or none (the running thread, exited static threads). `timeout_link` is in the
  timeout queue only during a timed wait, else self-linked.
- **Idle thread** (static stack, `cpu_idle` loop) runs only when nothing is ready; never queued.
- **Reaper:** `thread_exit` disables IRQs for good, marks the thread `TERMINATED`, and (if owned)
  puts it on `zombie_list` (under `zombie_lock`, raw acquire/release since IRQs are never restored)
  + `semaphore_up(zombie_count)`, then yields. The reaper thread sleeps on that semaphore, unlinks
  the zombie under `zombie_lock` and frees stack + struct after it, then drops the process reference.
  IF=0 guarantees the exiting thread is off its stack first.

### Locks and guards (`sched/spinlock.h`, `cleanup.h`)

- **`spinlock_t`** (`bool locked`): on one CPU, IRQs off is the exclusion; `locked` only catches
  misuse. `spinlock_irqsave` (returns the flags) / `spinlock_irqrestore`; underneath,
  `spinlock_acquire`/`release` take and drop the lock without touching IRQs and panic if called with
  IRQs enabled. Panics on taking a held lock (recursion, or an IRQ handler taking its own thread's
  lock: a deadlock on SMP) and on a double unlock. On SMP `locked` becomes the atomic lock word behind
  the same API. No plain `spin_lock` yet: without a preemption counter it would not stop the timer.
- **Guards** (`cleanup.h`, on GCC's `cleanup` attribute): `guard(name, args...)` holds until the end
  of the enclosing scope (C# `using var`), `scoped_guard(name, args...) { ... }` for one block (C#
  `lock`). Released on every exit (end, `return`, `break`, `goto` out), in reverse order. A guard is
  `name##_guard_t` + `name##_guard_init(args)` + `name##_guard_exit(state *)`, defined next to the
  resource: `guard(irq)`, `guard(spinlock, &lock)` and `guard(mutex, &m)` (`sched/sync.h`; may
  sleep: never under a spinlock or in an IRQ handler). A guard state holds a *pointer* to the
  lock: a copy would be unlocked instead of the real one. Pitfalls: inside `scoped_guard`, `break`/
  `continue` leave the hidden `for`; always use braces (a stray `;` after `scoped_guard(...)` is an
  empty body); no `goto` into a guard's scope.
- **`release_with(fn)`** (`cleanup.h`, Linux's `__free`): the same cleanup for any variable,
  `fn(&variable)` on every exit: `vfs_node_t *n release_with(vfs_node_put_ref) = NULL;`
  (`fs/vfs.h`: puts it unless NULL), `ext2_dir_cursor_t c release_with(ext2_dir_cursor_close)`.
  Declaration order is release order reversed, so it orders locks and references too.
- **`return_on_error(call)`** (`cleanup.h`, Rust's `?`): a GCC statement expression
  `({ ... })` that returns a negative result from the enclosing function, else is the call's
  value (`if (!return_on_error(ext2_dir_find(...)))`). Only in functions whose every release
  is a guard or `release_with`: a hidden return must not skip a manual unlock or put. Linux's
  style avoids control flow in macros and writes `if (err) return err;`; we take the macro
  because every release here is scoped. Used in ext2's directory code and rename so far.
- **Rules:** a lock sits next to the data it protects, with a "protected by" comment. Never free an
  object while holding its embedded lock: decrement under the lock, tear down after it. `guard(irq)`
  is not mutual exclusion on SMP; shared data gets a named lock. Explicit acquire/release stay where
  the release is deliberately skipped (`thread_exit`) or moved early (`process_release`).

### Blocking and synchronization (`sched/wait.c`, `sched/sync.c`)

- `scheduler_block(list)`: current → `BLOCKED`, onto the list, `arch_yield()`. Must be called with
  IRQs off; returns after wake-up still with IRQs off (IF is saved per thread in its frame).
- `scheduler_wake(thread)`: `BLOCKED` → `READY` onto the ready queue (also off the timeout
  queue); requests an immediate reschedule when the CPU is idling. Safe from IRQ handlers.
- **Timed waits:** `scheduler_block_timeout(list, ticks)` blocks like `scheduler_block` and also
  puts the thread on `timeout_queue` (through `timeout_link`) with its deadline in `wake_tick`;
  `scheduler_tick` wakes the expired ones with `timed_out` set. Whichever comes first, a wake or
  the deadline, takes it off both lists (`list_remove` of a self-linked node does nothing).
  Returns true if woken. The deadline is the `ticks`-th tick from now (the first may come at
  once), and a loop that waits again starts a new one. `wait_queue_sleep_locked_timeout(queue,
  lock, ticks)` is the lock-releasing form drivers use. Self-tested: one wait nobody wakes
  returns false after its ticks, off both lists; one woken in time returns true and is not
  marked timed out once its old deadline passes.
- **Never sleep holding a spinlock.** `wait_queue_sleep_locked(queue, lock)` releases the lock,
  blocks and retakes it before returning, all with IRQs off, so no wake-up slips between the check and
  the sleep. It is the only way to sleep on a wait queue (the unlocked `wait_queue_sleep` was removed).
  Usage (Mesa semantics: recheck in a loop):
  ```c
  scoped_guard(spinlock, &obj->lock)
  {
      while (!obj->condition)
          wait_queue_sleep_locked(&obj->waiters, &obj->lock);
  }
  // waker: set the condition and wake under the same lock
  ```
- `wait_queue_t`: FIFO list of sleepers; `wake_one` / `wake_all` are IRQ-safe. The list itself is
  scheduler state (IRQs off), not protected by the sleeper's lock.
- `semaphore_t` = `count` + wait queue + `lock`. `down` waits for and consumes one unit; `up` adds
  one unit and wakes one waiter under the lock (non-blocking, IRQ-safe, never loses signals).
- `mutex_t` = `owner` + wait queue + `lock`; not recursive, only the owner may unlock.
- `thread_sleep(ticks)`: sleep queue checked on every `scheduler_tick` (own tick counter).
- **Never block in IRQ context** (`semaphore_down`, `mutex_lock`, `thread_sleep`): it would block the
  interrupted thread. Only `up`/`wake`/`input_report_key` are allowed there.

## Input and console

```text
IRQ1 → platform/pc/keyboard.c (set 2 decoder) → input_report_key(keycode, pressed)
     → driver/input.c ring (128 events) → console thread (only consumer of input_get_event)
     → keymap_translate → dead keys / Ctrl → line discipline → console ring → console_read()
                                                            └→ echo → tty_write
```

- `keycode_t` (`include/driver/input.h`) names physical key positions on a US layout, not characters
  (`KEY_SEMICOLON` types 'ç' on ABNT2). Covers 104 keys, ABNT2 extras (`KEY_102ND`, `KEY_RO`,
  `KEY_KP_COMMA`), keypad, media and ACPI keys. Full input buffer drops events.
- Decoder handles `E0` extended keys, `F0` releases, Print Screen fake shifts and the 8-byte Pause
  sequence (reported as press + release). Read the data port exactly once per IRQ.
- **Keymaps** (`driver/keymap.c`): `normal`/`shift`/`altgr` tables of `codepoint_t`. `keymap_translate`
  is stateless: it returns a code point, `KEYMAP_DEAD | accent` for a dead key, or 0. Level order
  AltGr → Shift → normal, each falling back when empty. Caps Lock flips Shift on lowercase letters
  only; keypad digits and `KP_DOT` type nothing with Num Lock off. `keymap_compose(accent, base)`
  looks up dead key compositions (`´a → á`, `~a → ã`, `´c → ç`).
- **Console** (`driver/console.c`): one thread handles all key state (`down[]`, Caps/Num Lock toggled on
  the press edge so typematic repeat is ignored, pending accent). Keys send what a terminal sends:
  Enter is `\r`, Backspace `0x7F`, and the keys with no character are escape sequences
  (`key_sequences`: `ESC [ A` for Up, `ESC [ 3 ~` for Delete), in raw mode only, since a line has no
  use for them. The line discipline handles echo, backspace (removes a whole UTF-8 sequence, erases
  one cell with `"\b \b"`), Ctrl+U, Ctrl+C, Ctrl+\ and Ctrl+Z (`SIGINT`, `SIGQUIT` and `SIGTSTP` to
  the foreground group, dropping all waiting input, as Linux without `NOFLSH`) and Ctrl+D (EOF). Tab
  and Esc are ignored on a line.
- **Settings (`termios`):** `struct termios` in `uapi/mihos/termios.h`, Linux's values, one `settings`
  in the console, written with `input_lock` and `console_lock` both held, so reading needs either.
  `TCGETS`, `TCSETS`, `TCSETSW` (the same: output never waits in a queue here), `TCSETSF` (drops all
  input); libc has `tcgetattr`, `tcsetattr`, `cfmakeraw`. Honoured: `ICRNL` (`\r` becomes `\n` first
  thing in `console_input`), `ISIG`, `ICANON`, `ECHO`, `VMIN`. The rest is stored and given back.
  Without `ICANON`, `console_input_raw` commits each character at once, control bytes included, and
  echoes only printable ones and `\n`. `console_read` sleeps for `console_read_minimum`: 1 on a line,
  else the lesser of `VMIN` and what was asked for, so `VMIN` 0 never sleeps; it is asked again on
  each wake-up, since the settings can change during the sleep. Leaving `ICANON` commits the line
  being typed, or nothing would ever end it, and every change wakes the readers. Setting from the
  background stops the group with `SIGTTOU` (`console_background_check`), reading the settings never.
- **Console ring** (xv6 / Linux `n_tty` style): `read_index ≤ write_index ≤ edit_index`, free-running
  indices over a power-of-two buffer. Readers consume `[read, write)`, the console thread edits
  `[write, edit)`. Ordinary input leaves one byte free so `\n`/EOF can always commit. With `ICANON`,
  `console_read` returns at most one line per call. EOF follows POSIX: it hands over the pending bytes and is
  always discarded, so a read returns 0 only when EOF starts an empty line (`abc^D` returns `abc`,
  the next read blocks). `console_lock` protects `read_index`/`write_index`; readers sleep with
  `wait_queue_sleep_locked`, the console thread commits and wakes under it. `edit_index` and
  `[write, edit)` belong to whoever holds `input_lock`, a mutex taken for each key by the console
  thread and by the `ioctl`s, since `TIOCSTI` types from a system call.
- **Console self-test** (`selftest/console.c`): a feeder thread injects `h i Enter` and `Ctrl+D`
  through `input_report_key` while the reader is asleep; it must read `"hi\n"`, then 0 (EOF). Then
  the keys with no character, which `TIOCSTI` has no byte for: escape sequences in raw mode, nothing
  on a line.
- **Output:** `tty_write` decodes UTF-8 (U+FFFD for malformed/overlong) and runs under `irq_save`,
  so each `kprintf` is atomic and callable from IRQs, panic and early boot. Inside that section it
  first passes the raw bytes (UTF-8, before decoding) to `platform_debug_write`, so the host log
  gets every call whole and in screen order, panics and keyboard echo included. The PC `screen_glyph`
  maps code points to CP437 and falls back to the unaccented letter (`ã → a`).
- User programs reach the console through its `file_t` (see Files), never `console_read/write`
  directly.

## Interrupt vectors (`x86/vectors.h`)

| Range | Use |
|---|---|
| 0x00–0x1F | CPU exceptions (page fault = 14) |
| 0x20–0x2F | PIC IRQs (timer = IRQ 0, keyboard = IRQ 1) |
| 0x80 | Syscalls (DPL 3 interrupt gate) |
| 0x81 | Scheduler yield |

## Major bugs fixed (history)

- `memmove` copied front to back even when moving bytes right inside one buffer, overwriting
  them before reading: the line editor's insert doubled the last character (`echo abcc`). The
  kernel's two calls move left, so they never showed it.
- Boot stack started at `stack_bottom` and overwrote `page_table_l2[511]` → start at `stack_top`.
- `buddy_alloc()` did not remove the block from the free list → duplicate frames.
- Preemption draft: missing `SS:RSP` in the iret frame, reversed `isr_context_t` order,
  mixed cooperative/interrupt frame formats → fixed by unifying on interrupt frames.
- `mmap_free` looped to `length - 1`, so the last available region never reached the buddy
  allocator; sort/merge underflowed on empty maps.
- Old bump `kmalloc` returned physical addresses as pointers (worked only through a leftover
  identity mapping); memory above the 1 GiB direct map was handed to zones.
- `scheduler_wake` checked `current_thread->state` instead of the woken thread's, so wake-ups
  were silently dropped; thread entries were called without their argument.
- `ps2_interface_test` stored the second port's result in slot 0; `ps2.h` defined the device table
  `static` in every includer.
- VGA frame buffer was written through its physical address (leftover identity mapping).
- Debug code reading port `0x60` twice stole the next scancode byte, so releases decoded as presses.
- `boot64_high` used `movq page_table_l4, %rax` (loads the **contents**) instead of the address, so the
  identity map was never removed and the GDT only worked through it. `boot64` patched the TSS
  descriptor with the same mistake and never ran `ltr`; a 64-bit `lgdt` of a 4-byte-base pointer read
  garbage once data followed it.
- `toggle_bit` returned the masked `unsigned long` as `int`, truncating bits 32–63 to 0, so
  `buddy_free` merged with buddies still in use. Only zones with more than 32 pairs per order were hit
  (every zone but the four smallest), including during the boot release; it surfaced when 255 page
  tables pushed allocations past the small top zones. Found by replaying the allocation log through a
  Python port of `buddy.c`.
- `scheduler_selftest` was `noreturn` and ended in an idle loop, so later self-tests never ran.
- `console_store` wrapped with `% (CONSOLE_BUFFER_SIZE - 1)`, so the ring diverged after 1023 bytes;
  `console_read` looked for Ctrl+C as EOF.
- `kmalloc`'d `thread_t`/`process_t` left new fields (`process`, `files[]`) as garbage: the reaper
  "released" a random pointer (#GP on a non-canonical address). Both now come from `kzalloc`.
- `process_wait` slept holding `p->lock` (a reaper race panicking "already held", a deadlock on SMP)
  → `wait_queue_sleep_locked`. `file_put` and `process_release` must tear down after the lock, never
  free a held lock. `scoped_guard(...);` with a stray `;` silently guarded an empty body.
- Boot metadata was placed right after the kernel, on top of where GRUB loads modules.
- `elf_load` accepted segments above `USER_TOP`: `USER_TOP - p_vaddr` wrapped, so a segment could map
  into the kernel half. Caught by the ELF self-test's kernel-half case.
- `multiboot_parse_cmdline` left `cmdline` unterminated at 256+ characters; libc `strcpy` never wrote
  the terminator.
- `isr_common` called C with RSP 8 bytes off the SysV alignment (the CPU aligns to 16, then 21 qwords
  are pushed). Harmless until GCC compiled the rewritten `vsnprintf` with aligned SSE stores: the
  first `kprintf` inside a syscall (`process_exit`) took a #GP, and `panic` faulted again while
  printing, so the boot stopped silently. Fixed with `andq $-16, %rsp` before the call, and the
  kernel built with `-mgeneral-regs-only` (its SSE use also clobbered user vector registers, which a
  context switch does not save). Confirmed with `objdump -d ... | grep -c xmm`.
- `out_asm`/`in_asm` used `%b0`, forcing `%al`: `outw`/`outl` wrote one byte and `inw`/`inl` read
  one. Unnoticed while only `outb`/`inb` had callers; found when QEMU ignored the ACPI power off
  (`outw(0xB004, 0x2000)` wrote `0x00`). A plain `%0` takes the width from the operand.
- libk's `strlen` was recursive (2026-11-24): GCC 16.2 at `-O2` turns a loop that measures a
  string into a call to `strlen` (`-ftree-loop-distribute-patterns`, on because the kernel and
  libk are not built `-ffreestanding`), so `strlen` called itself with 16 bytes of kernel
  stack per character. The `ext2` test's 1023-character symlink target (`534a4ba`) took the
  whole 16 KiB stack, and the page below it was overwritten. Whatever was there decided what
  broke: the SIGILL in `abstract_file::flush` (2026-11-23), or a process's root page table, a
  panic faulting inside itself and a reset. 7 of 24 live boots failed. Found from a RAM dump
  of a triple fault (QEMU `-no-shutdown`, gdb stub); no dump of a SIGILL was taken, its frame
  (one `strlen` level) matches. `048e4b8` builds libk with
  `-fno-tree-loop-distribute-patterns`, `906d5c5` is the libk self-test: 30 of 30 live boots
  passed after. Look for self-calls in `objdump -d` after a compiler upgrade.
- `mm_selftest` activated an address space by hand in the boot thread, which has none: a switch
  away and back put the kernel root under its `memcmp` (one panic on a loaded host; the cause
  fits the code, it was not reproduced). IRQs are off around it now (`059b44f`).

## Recommended next steps

### Step 2 — Memory management debt (done)

Frame API on `physaddr_t`, `mmap_release_regions` fix, boot allocator replacing `KERNEL_HEAP_SIZE`,
per-frame ownership, on-slab headers, `kmalloc`/`kfree`.

### Step 3 — Threads and synchronization (done)

Allocator locking + `kzalloc`, `thread_create` with arguments and IDs, idle thread, wait queues,
sleep, semaphores, mutexes, reaper, input events + set 2 keyboard decoder.

### Step 4 — User mode (in progress)

- **4a (done):** ring-3 GDT segments, TSS loaded from C, identity map really removed.
- **4b (done):** `address_space_t`, shared kernel half, root create/destroy/activate.
- **4c (done):** user threads, RSP0/CR3 switch hook, timer preempts ring 3.
- **4d (done):** `int 0x80` syscalls `write`/`read`/`exit`, user pointer validation.
- **4e (done):** faults with CS RPL 3 kill the thread instead of panicking (NMI, `#DF`, `#MC`
  excluded); `null` and `hlt` self-tests.
- **4f-1 (done):** `process_t` owning the address space, refcount (thread + handle), `process_wait`,
  exit status (128 + signal for faults); tests wait and release instead of sleeping and leaking.
- **4f-2 (done):** `file_t` + `file_ops_t`, console backend on fds 0–2, per-process fd table,
  create/install/start split, fds closed at exit, `SYS_CLOSE`, `files` self-test.
- **Locking refactor (done):** `spinlock_t`, scope guards, `wait_queue_sleep_locked`; files,
  processes, semaphores, mutexes, thread ids, the zombie list and the console on named locks; the
  scheduler documented as IRQs-off on purpose.
- **4f-3 (done):** modules in `boot_info` and kept reserved, separate user build, `elf_load` +
  `exec_load`, `init_start` running `hello` (status 42), ELF self-test with ten rejection cases.
- **4f-4 (done):** userland libc.
  - (a, done) uapi split: only `<mihos/...>` reaches the sysroot.
  - (b, done) `libk.a` / `libc.a` from one tree with separate flags.
  - (c, done) `crt0.o`, inline-asm syscall layer, `errno`, `unistd` wrappers, `exit`; `hello` on libc.
  - (d, done) stdio output over fds (`hello` prints with `printf`), `ferror` (test: `tests/stdio`).
  - (e, done) `address_space_unmap` + rollback in `address_space_map`, 64 KiB user stack, `SYS_BRK`
    with the heap after the ELF image, libc `brk`/`sbrk`, `malloc`/`free`/`calloc`/`realloc`
    (tests: `tests/brk`, `tests/malloc`; `malloc_abort` until D10c).
- **Phase A restructure (done):** `user/` by category (`bin/`, `sbin/`, `tests/`) with discovery and
  install paths, the ISO mirroring the sysroot, `grub.cfg` modules named by install path with an
  expected status, `init_start` as a temporary test runner, the temporary `hello` tests as programs
  in `user/tests/`. The `user_program.S` kernel self-tests were moved later (the test-suite
  review after W6): all but the ring-3 loop, which only the kernel can stop.
- **stdio input (done):** `__fillbuf`, `fgetc`/`getc`/`getchar`, `ungetc`, `fgets`, `feof`,
  `clearerr` (tests: `tests/stdin`, `tests/stdin_interactive`).
- **Initial stack + spawn/wait (done):** `argc`/`argv`/`envp` on the System V stack, `crt0` and
  `environ`; `SYS_SPAWN`/`SYS_WAIT` with parent/children, orphans, fd inheritance and the POSIX
  wait status; `posix_spawn`, `waitpid`, `W*` (tests: `tests/args`, `tests/spawn`, the ELF
  self-test's stack checks). Decided: `spawn` now, `fork` + `exec` in phase C.
- **`/sbin/init` (done):** pid 1 reserved, `init_start` starts only init with its module string as
  `argv`, init runs one command, the test runner and its tables moved to `/usr/tests/run`,
  `BOOT_MODULE_MAX` 32. Decided: init's command comes from its `argv` (GRUB), init exiting powers
  off for now (debt), pid 1 reserved.
- **First shell (done):** `/bin/sh` and `/bin/echo`, libc string functions, `strdup`, `getenv`,
  `vsnprintf` rewritten with C99 semantics plus `snprintf`; the ISR alignment / kernel SSE fix.
- **printf test (done):** `user/tests/printf`; it found `hh`/`h` being parsed and ignored (fixed).
- **`wait` for any child (done):** `pid -1`, `child_exits` + `process_tree_lock`, libc `wait`.
- **Quiet tests (done):** a passing run prints only `self-tests: ok`, one `ok` line per test, the
  stdio ordering lines and the messages of the faults the tests cause on purpose.
- **Init modes (done):** `SYS_REBOOT` (init only), libc `reboot`, `/sbin/init once|respawn`,
  `init_start` panics if init exits.
- **Orphans to init (done):** re-parented in `process_exit`, reaped by init's `wait(-1)` loops.
- **Power off, debug console, getpid/getppid (done):** a test run ends with the emulator exiting;
  the whole output is on the host (`-debugcon`, `port_e9_hack`); the spawn test checks adoption.
  Found on the way: `outw`/`outl`/`inw`/`inl` only moved one byte.
- **Headless test script (done):** `./run-tests.sh`.
- **Shell extras (done):** quote-aware tokenizer, `$` expansion, history expansion.
- **C++ runtime (done):** constructor arrays, `__libc_start_main`, `atexit`/`__cxa_atexit`,
  `operator new`/`delete`, `__cxa_pure_virtual`. **Phase A is complete.**
- **Initramfs (done):** one ustar `initrd.tar` instead of a module per program, `initrd_find` in
  spawn, `init_start` and the ELF self-test, init's arguments on the kernel command line, programs
  without `.elf`, an initrd self-test.
- **VFS step (a) (done):** `vfs_node_t` and its ops, path lookup, the initrd as a tree mounted as
  `/`, `vfs_read_file` for spawn, init and the ELF self-test; a VFS self-test.
- **VFS step (b) (done):** `open`/`lseek` (`file_t` with `node` and `offset` under a position
  mutex), the mutex guard, libc `open`/`lseek`, the `files` test and the shared-offset case.
- **VFS step (c), first half (done):** inode numbers, the `readdir` node op, `SYS_GETDENTS`
  (entry-index offsets, records committed after the copy), `O_DIRECTORY`, libc `<dirent.h>`;
  the VFS self-test and the `dirs` test. Decided: file systems emit `.`/`..`; entries are a
  DTO (`vfs_dirent_t` → `mihos_dirent` → `struct dirent`), never nodes.
- **`ls` (done):** `/bin/ls` and libc `strerror`, `EXIT_SUCCESS`/`EXIT_FAILURE`.
- **Self-listing runner (done):** `/usr/tests/run` finds the tests with `readdir`. **VFS step
  (c) is complete.**
- **VFS step (d), `stat`/`fstat` (done):** node `mode`/`mtime` from the tar headers,
  `struct mihos_stat` (Linux x86-64 layout), `SYS_STAT`/`SYS_FSTAT`, the console as a character
  device, libc `<sys/stat.h>` translating field by field; the `user_path_copy` refactor; the
  VFS self-test section and the `stat` test. Decided: the full POSIX field set now (zeros where
  MiHOS has nothing yet), so mlibc's sysdep is a plain copy.
- **`isatty` and stdout buffering (done):** libc `isatty` (`ENOTTY`), stdout line-buffered only
  on a terminal (decided at its first write), `ls` listing file arguments; the `tty` test.
- **`/dev` step (a), mounts (done):** `mounted_root`/`mount_point` on nodes, `vfs_mount`, lookup
  crossing both ways, per-file-system `st_dev` (`vfs_dev_alloc`), an empty `dev/` in the
  initrd, devfs as an empty root mounted there; self-test and user test checks.
- **`/dev` step (b), devices (done):** `VFS_CHARDEV` nodes with `rdev` and the driver's
  `device_ops`, device opens with access modes, `st_rdev`/`DT_CHR`, `devfs_register`,
  `/dev/null` and `/dev/zero`, libc `<sys/sysmacros.h>`; the node put moved into `file_put`.
- **`/dev` step (c), the console (done):** `/dev/console` (5:1, `0600`), registered and opened
  by `console_init`, so init's fds 0–2 have a node; `vfs_file_stat` and its special case gone.
- **`/dev` step (d), `ioctl` (done):** `SYS_IOCTL` with size-encoded requests, the `ioctl` op,
  the console's `TIOCGWINSZ`, libc `<sys/ioctl.h>`, `isatty` as musl's (`/dev/null` is no tty
  any more); the `ioctl` test. **`/dev` is complete.**
- **Disk step 1, block layer + ATA PIO (done):** `block_register`/`find`/`read`, an ATA PIO
  driver (IDENTIFY over the four IDE slots, polled 28-bit reads), the ext2 test disk
  (`disk.img`, attached by `run-tests.sh`), the block self-test. Decided: ATA PIO first (Bochs
  and QEMU, no PCI or DMA); AHCI or virtio later only replace the driver. Not a prerequisite
  after all: "syscalls run with IRQs off" (a sleeping driver lets IRQs through; it costs
  latency, not correctness).
- **Disk step 2, block devices in `/dev` (done):** `VFS_BLOCKDEV` (`S_IFBLK` 0060000, `DT_BLK`
  6), `block_read_bytes`, `devfs_register_block` + `block_devfs_init`, `rdev` per block device
  (Linux's IDE numbers), `vfs_read` open to any node with a `read` op, libc `S_IFBLK`/`S_ISBLK`/
  `DT_BLK`; the block self-test's node checks and the `disks` test. Decided: a disk is read
  like a file (`vfs_file_ops`, seekable), not through `file_ops` like a character device (Linux's
  bdev inode); byte-to-sector logic lives in the block layer, devfs only forwards; disks are
  published after devfs exists, not at discovery; devices report `st_size` 0 (Linux), the size
  comes from `lseek(SEEK_END)`; read-only (`-EROFS`) until the driver writes.
- **Disk step 3, the block cache (done):** the hash table rewritten as Linux's hlist with a
  multiplicative `hash_64` (the old one was unused and broken), `list_move_after`, the
  `mutex_lock` declaration fix in `sync.h`, `block_cache_get`/`block_cache_put` over 64 leased 4 KiB
  buffers, `ENOBUFS`, `block_read_bytes` through the cache; the hash table and cache
  self-tests. Decided: no generic cache, but generic pieces (list, hlist) and each cache written
  for its keys and fill, as Linux does; cache blocks are 4 KiB whatever the file system's block
  size; xv6's two locks (a spinlock for the list and keys, a per-buffer mutex across the disk
  read); every buffer leased → `-ENOBUFS`, not sleeping; everything reads through the cache.
- **List and hlist names (done):** `list_remove`, `hlist_insert`/`hlist_remove`/`hlist_linked`.
- **Disk step 4, ext2 read-only (done):** `/mnt` in the initrd and a test disk with indirect
  blocks, holes, a long name and a symlink; the superblock and group checks, `ext2_node_get` and the
  node cache (`vfs_node_tryget`, `nlink` in the VFS), directory walks with checked records,
  `ext2_file_block` through three levels, reads with holes, `block_at` and the boot mount; the ext2
  self-test (with an overlay device for broken disks) and the `ext2` test. Decided: Linux's
  feature rule (incompat refuses, ro_compat/compat ignored read-only); `FILETYPE` and revision 1
  required; on-disk structs read in place; one node per inode, freed at the last put, never
  revived from 0 (`tryget`, so `release` runs once per node); a node holds its parent; only
  regular files and directories exposed; the first ext2 disk mounted on `/mnt` at boot.
- **Disk step 5, writing (in progress).** Decided: six sub-steps, each committed and tested
  alone; write-back (not write-through: W5 rewrites the same bitmap and superblock blocks on
  every allocation), dirty buffers written on eviction, on `sync()` and at `system_halt`, no
  flusher thread; whole cache blocks written (a small write fills the buffer first); locks
  node `lock` → `volume->lock` → the cache's; a writable mount only when every `ro_compat`
  feature is known (`SPARSE_SUPER`, `LARGE_FILE`), `s_state` not clean at mount, clean at the
  halt's sync; times kept from C7a step 3; `e2fsck -fn` (in Docker) on a disk written without
  `-snapshot` as the referee for W5/W6; Bochs's disk `mode=volatile` (like QEMU's `-snapshot`).
  - **W1 (done):** `block_write`/`block_flush`, `ata_command`, ATA `WRITE SECTORS` and `CACHE
    FLUSH`; the block self-test's write section.
  - **W2 (done):** `fill_lock` → `data_lock`, `dirty`, `block_cache_begin_write`/`end_write`,
    write-back on eviction (pin under the old key, write without the spinlock, unpin, claim
    again), `block_cache_sync` at `system_halt`; the block self-test's write-back section.
  - **W3 (done):** `ENOSPC`, `block_write_bytes`, the `write` node op, `vfs_write`,
    `vfs_file_write`, the access mode for every node in `vfs_open` (`-EISDIR`, `-EROFS` only
    without a `write` op), devfs block nodes writable, `sys_write` counting what was written;
    the block self-test's node writes and the `disks` test's writes. Decided: a disk's end is
    Linux's (cut short across it, `ENOSPC` at it, 0 bytes always 0).
  - **W4 (done):** a node `lock` (reads and writes), `ext2_block_write`, `ext2_write` (stops
    at the end and at holes: a short count or `-ENOSPC`), a volume `read_only` with an unknown
    `ro_compat` feature or a disk that cannot write (`ext2_read_only_ops`); the ext2 self-test's
    writes and overlay cases, the `ext2` test's writes.
  - **W5 (in progress):** W5a (done): `first_data_block`/`blocks_per_group`, `n->blocks`,
    `ext2_inode_byte`, `ext2_disk_write`, `ext2_inode_store`/`ext2_inode_write`, the inode
    self-test. W5b (done): the groups-fit-their-bitmaps mount check, `ext2_block_alloc`/`free`
    under `allocation_lock`. W5c (done): `ext2_slot`, `ext2_file_block` creating blocks and
    tables, `ext2_write` filling holes and growing files, `max_file_size`/`EFBIG`; `ext2.c`
    reordered bottom-up in sections; `grow/` on the test disk; the growth tests;
    `./fsck-test.sh` (clean on the first run; folded into `run-tests.sh` after W6). W5d (done): halt hooks, `s_state` not clean while
    mounted writable and clean again at halt; the self-test reads it, `fsck-test.sh` asks
    `dumpe2fs` for `clean`. **W5 is complete.**
  - **W6 (done).** Decided: sub-steps W6a truncate, W6b the inode allocator, W6c
    directory entries + `O_CREAT`/`O_EXCL`, W6d `unlink` (freed at the last node put when
    the link count is 0) + `O_APPEND`, W6e `mkdir`/`rmdir`, W6f a full-disk test, then the
    split of `ext2.c`; no clock until C7a step 3 (new inodes got the parent's `mtime`, a deleted
    one the superblock's `s_wtime` as `i_dtime`); permissions stored, never checked; a directory with `EXT2_INDEX_FL` is `-EROFS` for
    changes; names 1–255 bytes, `.`/`..` never created or removed; new 256-byte inodes get
    `s_want_extra_isize`; syscalls numbered from 21. W6a (done): `ext2_truncate`,
    `vfs_truncate`, `O_TRUNC`, `ftruncate`/`truncate`; the truncate tests. W6b (done):
    `s_first_ino`/`s_want_extra_isize`, `ext2_inode_alloc`/`init`/`free`, `ext2_disk_zero`.
    W6c (done): the `create` node op, `vfs_create`, `O_CREAT`/`O_EXCL` and `open`'s mode,
    `creat`; `ext2_dir_add`, `ext2_create`, directories walked under their lock; the create
    tests. W6d (done): the `unlink` node op, `vfs_lookup_parent`/`vfs_unlink`, `SYS_UNLINK`
    23 and libc `unlink`; `ext2_dir_remove`, `ext2_unlink`, `ext2_release` freeing an unlinked
    node at its last put; `O_APPEND` through `VFS_APPEND`; the unlink and append tests. W6e
    (done): the `mkdir`/`rmdir` node ops, `vfs_mkdir`/`vfs_rmdir` (trailing slashes, the dots
    refused by name), `SYS_MKDIR` 24 / `SYS_RMDIR` 25, libc `mkdir`/`rmdir`, `EMLINK`/
    `ENOTEMPTY`; `ext2_mkdir`, `ext2_rmdir`, `ext2_dir_empty`, `ext2_links_store`; the
    directory tests. W6f (done): the full-disk test; it found `ext2_inode_free` leaving the
    link count of a create's or mkdir's failed inode (fixed: freed inodes get 0 links).
    **W6 is complete: ext2 writing (W1–W6) is done.**
  - **Test-suite review (done, after W6).** Each test against what else covers it now: most
    overlaps are a kernel and a user test of one feature at different layers (the kernel one
    sees references, nodes, raw disk bytes; the user one the syscalls), kept. Removed: the raw
    user-mode programs the libc tests cover (their kernel-address `EFAULT` and `hlt` checks
    moved to `files` and `spawn`, plus closing twice and a write past the fd table), and
    `ext2_test_inode_write` with `ext2_inode_write` (every grow/truncate step reads the inode
    back; e2fsck checks them all). `fsck-test.sh` folded into `run-tests.sh`: e2fsck after
    every run. Left: `user/tests/stdio`'s output order is checked by eye (debt, until pipes);
    `selftest/ext2.c` (1,400 lines) could split like `fs/ext2/` if it gets in the way.
    Overall: inode allocation (the inode bitmap, `free_inodes`, `bg_used_dirs_count`),
    `O_CREAT`/`O_TRUNC`/`O_EXCL`, `unlink`, `mkdir`, `rmdir`, directory entries inserted in a
    record's slack and removed by growing the previous `rec_len`, truncate (frees blocks: the
    tests can clean up), `O_APPEND`, a full-disk `ENOSPC` test. The split of `ext2.c` came
    early, before W6e (done): `fs/ext2/`, one file per section plus `internal.h`, in nine
    buildable commits, each built and tested; every function moved unchanged (checked by a
    script: 44 bodies found once each).
  - **IRQ-driven ATA (done, after the review).** IRQ-1: a timed wait in the scheduler
    (`scheduler_block_timeout`, `wait_queue_sleep_locked_timeout`) and its self-test. IRQ-2:
    the driver sleeps until the drive's IRQ (per-channel mutex, handler, 5 s timeout), the PIC
    cascade line unmasked for IRQs 8–15, `ext2_init` after `irq_enable`; a block test reading
    from two threads at once. The suite went from 16–17 s to 12–15 s, and the flaky `-EIO`
    (loop-count timeouts on a busy host) is gone with the polling.
  - **MBR partitions (done).** A partition test disk (`part.img`, built by a `printf`/`dd`
    script), `partition_init` registering primary partitions as block devices (`hdb1`, the
    reserved minors) before `block_devfs_init`, and the partition self-test. Extended
    (logical) partitions and GPT are logged and skipped (debt). Mounting ext2 from a partition
    needs nothing new (`ext2_init` tries every block device in order), but no test disk has
    one yet.
- **Build layout (done):** every output under `build/<target>/` (`BUILD_RUN.md`).
- **The root on the disk (done).** Agreed design (Linux-like):
  - **Two boots from the CD's GRUB menu.** "Live": the initrd is `/`, as today (the initrd is
    the live system, like a live USB). "From disk": `root=hdb1` on the kernel command line,
    ext2 on that device is `/`, and GRUB does not load the initrd at all. Leading `name=value`
    words on the command line are the kernel's, the rest is init's. No `root=` → the initrd.
    **`root=` given but the mount fails → panic**, as Linux does ("VFS: Unable to mount root
    fs"): the device, the error, and the list of block devices that exist (names and sizes),
    so the right `root=` can be picked. No fallback (the "from disk" entry has no initrd
    anyway); neither `root=` nor an initrd → panic too. The rescue is the "Live" menu entry.
    Not needed: Linux's `rootwait` (our disks are all found before the root mount) and
    `rootfstype=` (ext2 only).
  - **The disk is pre-installed by the build**, as an installer would leave it: `part.img`'s
    partition 1 holds an ext2 with the initrd's tree (see "Partitioned disk"). The installer
    itself (partitioning, `mkfs`, copying, a bootloader on the disk) is phase G.
  - **R1 (done):** the root partition in `part.img` and the partition self-test rewritten for it.
  - **R2 (done):** `kernel_args` (the command line split), `devfs_mount` and `console_open`
    apart from their `_init`s, `initrd_init` returning its root, `ENODEV`, `root_init` and the
    kmain reorder, `ext2_init` skipping the root's device (see "The root file system").
  - **R3 (done):** the `tests-disk` and `shell-disk` GRUB entries picked by SMBIOS,
    `run-tests.sh` booting twice on fresh copies with e2fsck and the state on the partition
    too, the tests told which boot they run in (`TEST_ROOT`, `root_device`). It found that a
    mount point could be removed on a writable root: `vfs_rmdir` answers `-EBUSY` now.
- **The current directory and `cd` (done, an intermission before phase C).** Four steps, each
  built and tested: relative lookups from `process_t.cwd` (inherited at spawn); `chdir`
  (`SYS_CHDIR` 26, libc, the `cwd` test); `getcwd` (`vfs_getcwd`, `SYS_GETCWD` 27, `ERANGE`,
  libc, tests); the shell's `cd`/`pwd` builtins, the directory in the prompt, `ls` listing `.`.
  Kept simple on purpose, each piece with its upgrade named in the debt list (a name cache
  for `getcwd`, a shared `fs_struct` with threads, the `*at` calls).
- **Phase C (in progress).** Agreed order, each piece simple first with its upgrade later:
  - **C1, `dup`/`dup2` and pipes.** C1a (done): `dup`/`dup2` (`SYS_DUP` 28, `SYS_DUP2` 29),
    libc, the `dup` test. Then `syscall.c` was split into topic files (done, see "User mode and
    syscalls"). C1b (done): pipes (`VFS_FIFO` nodes, `fs/pipe.c`, `SYS_PIPE` 30, libc,
    `EPIPE`, the `pipe` test; see "Files"). C1c (done): the shell runs non-interactively when
    stdin is not a terminal (see "Shell"), the `shell` test feeds it scripts through pipes (its
    first automatic tests), and `stdio` checks its output order through a pipe. C1d (done): the
    shell's `|` and `/bin/cat` (see "Shell").
  - **C2 (done), `fork`** as a plain copy of the address space (every user page copied), the fd table
    (shared `file_t`s), `cwd` and `brk`; the child gets a copy of the parent's syscall frame with
    `rax` 0 (see "User mode and syscalls"), the `fork` test. Next: C3.
  - **C3 (done), `execve`**. C3a: `exec` (`SYS_EXEC` 4), `FD_CLOEXEC`/`fcntl` (`SYS_FCNTL` 31),
    `execve`/`execv`/`execvp`, the `exec` test (see "User mode and syscalls"). C3b: the shell
    runs everything with `fork` + `execvp`, builtins in pipelines included (see "Shell"). Next: C4.
  - **C4 (done).** C4a: copy-on-write (the `cow` test). C4b: stack growth (the `stack` test).
    See "Virtual memory". Next: C5.
  - **C5, signals.** C5a (done): `kill`, default actions, delivery on the way back to ring 3,
    interruptible sleep, a real `abort`, the `signal` test. C5b (done): `sigaction` with handlers,
    the signal frame, `sigreturn`, a libc restorer, `sigprocmask`, faults through signals, `EINTR`
    visible to programs, the `sigaction` test. C5c (done): `SIGCHLD`, `SIGPIPE`, `SA_RESTART`,
    `SA_NODEFER`/`SA_RESETHAND`, `pause`, `signal`, `sigpending`, a full `abort`, the shell silent
    on `SIGPIPE` (see "Signals"). Next: C6.
  - **C6, terminal control.** C6a (done): process groups and sessions, `kill` and `wait` on groups,
    the `groups` test (see "Process groups and sessions"). C6b (done): the foreground group, init
    starting commands in their own session, each pipeline in a group, Ctrl+C and Ctrl+\, the
    `terminal` test. Verified by hand too, in the interactive shell: `cat`, a pipeline, the prompt,
    `exit` and a new shell, a nested `sh`. C6c (done): stop signals, `WUNTRACED`, `WNOHANG`, Ctrl+Z,
    `SIGTTIN` and `SIGTTOU`, jobs with `fg` and `jobs`, the `stop` test; the shell verified by hand
    again. C6d (done): `termios` with `tcgetattr`, `tcsetattr` and `cfmakeraw`, raw mode, `VMIN`,
    the keys with no character as escape sequences, the `termios` test. C6e (done): user
    libraries (`user/lib/`), the `ring` and `line` libraries, the shell's prompt through
    `line_read`, `memmove` fixed, the `editing`, `history` and `string` tests; verified by hand
    (`ã` and `õ` show as `a` and `o`: the screen font). C6 is done. After it, `process_t`'s fields
    grouped into `tree`, `stop`, `signals` and `files` (no behaviour change), and the vector
    registers saved on a switch, at fork, exec and in the signal frame (the `vectors` test).
    Next: C7a.
  - **C7, time and files** (reshaped: Lua would have needed a full `<math.h>`, exact float
    printing and parsing and locales, not worth writing before mlibc; it is now mlibc's first
    port at phase D, through `ports/lua/` with a pinned, hashed tarball):
    - **C7a, time (done):** step 1 (done): the CMOS real-time clock read at boot, a wall clock and a
      monotonic clock advanced by the timer, the real tick length, `clock_selftest`. Step 2 (done):
      the `clock_gettime` and `nanosleep` syscalls (mlibc's sysdeps need them), libc `time`,
      `clock_gettime`, `nanosleep`, `sleep`, the `time` test. Step 3 (done): ext2 timestamps
      (atime with relatime, mtime, ctime, a real `i_dtime`, the superblock's mount and write
      times, three times in the VFS node). Step 4 (done): libc
      `struct tm`, `gmtime`, `localtime`, `timegm`, `mktime`, `strftime` (UTC only), `/bin/date`,
      the `calendar` test. `clock` (done): a per-process tick count and
      `CLOCK_PROCESS_CPUTIME_ID`. The first prerequisite of
      packages too (see the roadmap's "Packages": TLS checks dates).
    - **C7b, files in stdio (done):** step 1 (done): `fopen`, `fdopen`, `fileno`,
      `fclose`, the stream list (`__stdio_head` no longer `const`), the `streams` test.
      Step 2 (done): `fread`, `fseek`, `ftell`, `rewind`, `__stream_sync` (the read-ahead
      given back at `fseek`, `fclose`, `fflush`, `exit` and a switch to writing). Step 3 (done): `setvbuf`/`setbuf`, and
      `printf` past 512 bytes (`own_buffer`, unbuffered input one byte at a time, `va_copy`).
      `setjmp`/`longjmp` left to mlibc (it brings its own). Ours until mlibc replaces it.
  - **Phase C is complete.**
- **Phase D's kernel prerequisites (next, chosen before phase B's hardware path).** The
  porting platform first: mlibc's sysdeps, pthreads and every port after them need these.
  Order:
  - **D1, `mmap`/`munmap` (done):** anonymous private memory. A list of regions per address
    space (start, end, protection), pages mapped as touched (the fault path, as the stack
    does), copied at fork, placed top-down below the stack's reservation; `brk` stops at
    the first region. libc `<sys/mman.h>`, a `memory` test.
  - **D2, `mprotect` (done):** a region's protection changed, regions split, `PROT_NONE`
    (the user bit dropped, the frame kept), copy-on-write kept for shared frames.
  - **D3, NX on (done):** `EFER.NXE`, the no-execute bit on every page without `MMU_EXEC` (data,
    heap, stack), a test running code from a page made executable.
  - **D4, system calls with IRQs on (done):** the locks were already there; the call enables
    IRQs itself, and a spinlock left held panics.
  - Then what mlibc needs first (decided 2026-11-14; threads and SMP are not needed by it):
    - **D5, TLS (done):** a thread pointer per thread (x86-64: the FS base), set by a system
      call, switched with the thread, kept at fork, cleared at exec. mlibc's startup sets one
      even in a program with one thread (`errno` lives there).
    - **D6, futex (done):** wait while a word holds a value, and wake. mlibc's internal locks call
      it; with one thread per process it is never contended, but the calls must exist.
    - **D7, the ABI on Linux's values (done):** mlibc reuses `abis/linux`, and ours already
      matches it (errno, `O_*`, signals, `MAP_*`, `struct stat`, clocks, the kernel termios)
      except where programs or mlibc see other numbers: `getdents` records without `d_off`,
      ioctl numbers in the `_IOC` encoding (Linux's tty ones are plain 0x54xx), `SA_*` values,
      a 32-bit signal set with bit n for signal n (Linux: 64 bits, bit n-1), the `dev_t`
      encoding.
    - **D8, the toolchain on GCC 13 or newer (done):** mlibc builds as C++23 and its
      `meson.build` refuses GCC below 13.1; GCC 16.2.0 and binutils 2.47 now, the target
      patch moved over (branches `mihos-16`, `mihos-2.47`).
    - **D9, mlibc's sysdeps (done):** `sysdeps/mihos/` of the fork, the 16 required ones plus
      `Isatty` and `Dup2`, a static `libc.a`, and `mlibc_hello` running on MiHOS.
    - **D10, the switch (in progress).** Our programs use ~120 libc functions, which reach
      36 sysdeps the port lacks; every one has a MiHOS call. Steps:
      - **D10a, `make LIBC=mlibc` (done):** every program built against mlibc, the tests
        made to build on either libc, `part.img` grown to hold the programs. Baseline:
        `init` starts on mlibc, then `fork` and `reboot` are `ENOSYS`.
      - **D10b, the sysdeps (done), in three batches and a fix-up,** each unblocking the next:
        1. ~~booting to the test runner~~ (done): Fork, Execve, Waitpid, Ioctl, SetSid,
           Reboot (takes Linux's `RB_HALT_SYSTEM`, asks the kernel for `REBOOT_HALT`; other
           commands `EINVAL`), OpenDir (`O_RDONLY | O_DIRECTORY | O_CLOEXEC`: the kernel's
           `open` took no `O_CLOEXEC` until then), ReadEntries. On mlibc `init` forks, execs
           the runner, waits and halts; the runner lists the tests, and every `posix_spawn`
           stops at `ENOSYS`: it needs Pipe (`pipe2(O_CLOEXEC)`, how the parent learns the
           exec failed) and Sigprocmask, then Fcntl, Dup, Sigaction and SetPgid (batch 2).
        2. ~~the shell and the process model~~ (done): Sigaction (the kernel's struct is
           Linux's kernel layout, mlibc's the userland one: translated, `sa_restorer` set to
           `__mihos_signal_restore`, a stub calling `SYS_SIGRETURN`; `SA_SIGINFO` answers
           `ENOSYS`, which makes mlibc's start-up skip pthread cancellation's `SIGCANCEL`
           handler: any other error fails its `__ensure` in every program), Sigprocmask and
           Sigpending (the kernel's set is the first 64 bits of mlibc's 1024, the rest
           zeroed), Pause, Kill, GetPid, GetPpid, SetPgid, GetPgid, GetSid, Pipe and Dup
           (`O_CLOEXEC` set afterwards with `fcntl`, other flags `EINVAL`), Fcntl (`F_GETFD`,
           `F_SETFD`; others `EINVAL`), Tcgetattr, Tcsetattr (`TCGETS`/`TCSETS*`: the
           kernel's termios is a prefix of mlibc's), Tcgetpgrp, Tcsetpgrp (the group through
           a pointer), Chdir, GetCwd. On mlibc every test now starts: 12 pass (editing, exec,
           files, fork, groups, hello, history, ioctl, mlibc_hello, signal, ...), most others
           stop at batch 3's sysdeps (Stat by far the most). The live run then stalls in
           `stdin` (below), so the disk run never starts.
        3. ~~files, memory, time~~ (done): Stat (mlibc's `fsfd_target`: a path → `SYS_STAT`,
           an fd or `AT_EMPTY_PATH` + `""` → `SYS_FSTAT`, `AT_FDCWD` or an absolute path →
           `SYS_STAT`, relative to another directory → `ENOSYS`; mlibc's struct passed
           through, zeroed first, with a `static_assert` on `st_ctim`'s offset since the
           kernel's struct is its first 120 bytes; `AT_SYMLINK_NOFOLLOW` ignored: no
           symlinks), Mkdir, Rmdir, Unlinkat (`AT_REMOVEDIR` → rmdir, other directories
           `ENOSYS`), Truncate, Ftruncate, VmProtect, Brk (`SYS_BRK` with 0 reports the
           break), Sleep (the time left written back on success and on `EINTR`; mlibc's
           Linux port skips it on `EINTR`). mlibc's log names no missing sysdep any more;
           23 tests pass up to `stat`, then `stdin` stalls the run. The mlibc programs link
           with `-z separate-code` since: the default script put `.rodata` in the code's
           segment, so `memory` saw it run.
        4. ~~two fixes from the run~~ (done): Reboot passes another command to the kernel
           as an invalid one, so the caller is checked first (`EPERM`, as Linux), then the
           command (`EINVAL`); Sigaction keeps `SA_RESTORER` in the old action, as glibc
           and mlibc's Linux port. D10b is done: on mlibc 25 tests pass up to `stat`
           (`memory` and `reboot` among them), the 10 failing ones are D10c's, and `stdin`
           stalls the run.
      - **D10c, done: the tests that check our libc rather than the standard.** Each
        failure on the mlibc build is a test to rewrite (it checks our libc's choice) or an
        mlibc bug (it checks the standard), decided case by case.
        - Done: `stdin` (`fgetc(stdout)` is refused by the stream's mode on ours and glibc;
          mlibc read fd 1, the console, and stalled the run: the check reads a file opened
          `"w"` instead), `time` (`EFAULT` checked with raw calls, mlibc uses the pointer
          itself; `sleep()`'s rounding of the time left is open in POSIX: ours rounds up,
          mlibc truncates), `tls` (mlibc keeps its thread block on FS: the checks that change
          FS run in children making only raw calls; that exec clears FS is no longer seen
          from a program, its libc sets its own before `main`). The mlibc run now goes to the
          end: 31 passed, 15 failed (with `cxx`, excluded until libstdc++), so the disk run
          is still never reached.
        - Rewritten (they checked our libc's choices): `args` (the strings on the stack, not
          the vectors: mlibc hands `main` copies), `brk` (the break after `_end`, which
          `user.ld` now provides: mlibc's `.bss` follows the program's), `printf` (`%p` checked
          by its value, ours prints 16 digits, glibc and mlibc `0x`; the unknown conversion
          `%q` is undefined, mlibc panics on it), `stdio` (`fputs` returns any nonnegative
          value), `spawn` (the file-actions `ENOSYS` check: mlibc implements them), `malloc`
          (only what C and POSIX promise), `malloc_abort` → `abort` (a double free is
          undefined; `abort()` is what the runner and the shell expect to die of `SIGABRT`),
          `ext2` and `shell` (`strerror`'s words are the libc's: mlibc adds "(ENOENT)").
          On mlibc: 40 passed, 6 failed (`cxx`, excluded, and the five below); on ours 46/46.
        - Fixed on mlibc's side (fork `91a5107f`): `malloc(SIZE_MAX)` returned a small
          block (frigg's `large_allocate` adds its header to the size, which wrapped) and a
          refused `mmap` panicked in `ShardedSlabBasePolicy::map`. Sizes above
          `PTRDIFF_MAX` are now refused in `MemoryAllocator` (as glibc), `map` returns
          nullptr, and `malloc`/`realloc` set `ENOMEM`. The test's `malloc(1 << 47)` had
          never run: a hosted GCC knows `malloc` and dropped the call whose block was only
          compared with NULL; the blocks now go through a volatile. On mlibc: 41 passed.
        - Fixed on mlibc's side (fork `56d0ec6f`): `abstract_file::unget` returned the
          byte sign-extended (`ungetc((char)0xE9)` negative, and `ungetwc` took a 0xFF byte
          for EOF): now as `unsigned char`, and `ungetc` clears the end-of-file indicator.
          `fread` set `errno` but not the error indicator when a read failed before the fd
          (a closed stdin fails in the stream's type check): now both, as `fwrite`. On
          mlibc: 42 passed.
        - Fixed on mlibc's side (fork `a47a66b8`), for `streams`: a mode not starting with
          r, w or a fails with `EINVAL` (`parse_modestring` returns -1; `""` read past the
          string); a stream keeps the directions it was opened for (`_can_read`/
          `_can_write`: the wrong one fails at once with `EBADF` and the error indicator,
          not at the flush); `fdopen` of a closed fd fails with `EBADF`; an unknown
          `whence` is `EINVAL`, not a panic; `fclose` of a standard stream leaves it closed
          (fd -1, later I/O fails, so printf cannot reach a file that reuses fd 1); `ftell`
          in append mode writes pending output first; `fflush` of an input stream counts
          `ungetc`'s bytes; `setvbuf` uses the size given and flushes rather than panicking
          after I/O. The test's 8-byte `setvbuf` check now accepts either libc's flush
          (C: a filled buffer goes out; ours also sends the extra byte). Several failures
          were cascades: a forked child inherits the failure count, so `in_child` reports
          non-zero once anything earlier failed. On mlibc: 43 passed.
        - Fixed on mlibc's side (fork `351a9ff3`), for `calendar`: `gmtime_r` sets
          `tm_isdst` 0 (was -1); `gmtime_r`/`localtime_r` fail with `EOVERFLOW` when the
          year does not fit `tm_year`; `timegm` (and `mktime`, UTC here) normalizes
          out-of-range fields in `time_t` and writes the struct back; `strftime` gains `%s`,
          `%G`, `%g`, two-digit `%W`/`%V`, keeps an unknown conversion as written and prints
          "?" for an out-of-range name instead of panicking; the C locale's
          `_NL_TIME_ERA_ENTRIES` was a string where `era_view` reads a byte span, so every
          `%E` panicked. The test no longer `memcmp`s two `struct tm` (padding, the zone
          pointer) nor checks the bytes of a `strftime` that did not fit (indeterminate in
          C). On mlibc: 44 passed (`cxx` excluded, `sigaction`).
        - Fixed in the kernel (`3aac3d9`): `exec` marked the process exec'd only after
          closing its close-on-exec fds, so a parent woken by that close (mlibc's
          `posix_spawn` waits on such a pipe) could still `setpgid` it (`groups`, once).
        - Fixed on mlibc's side (fork `c29d6d14`), for `sigaction`: `signal()` installs with
          `SA_RESTART` (BSD semantics, as glibc); `sigaddset`/`sigdelset`/`sigismember`
          refuse `NSIG` and up (they checked the 1024 bits `sigset_t` holds). The test asks
          the kernel itself for `EFAULT` on bad addresses (mlibc, like glibc's `sigaction`,
          copies through its own struct and faults first), its stdio check uses
          `SA_RESTART` (stdio retrying an interrupted write was our libc's choice), and a
          failing isolated test prints its name. **On mlibc every test passes but `cxx`
          (excluded until libstdc++): 45 of 46.** D10c is done; next is D10d.
      - **D10d, the cut (2026-11-17), done:**
        - `23d4cf9`: the kernel and `libk.a` build with `-nostdinc` and see only libk's
          headers, the uapi and GCC's freestanding ones (`FREESTANDING_CPPFLAGS` in
          `common.mk`, as Linux); the kernel links `libk.a` from its build folder.
        - `bdbe484`: mlibc installs into the sysroot itself (headers, `libc.a`, `crt1.o`)
          beside the uapi; every program links against it. The `LIBC` switch, the separate
          `mlibc-sysroot` and `user.ld` are gone; our `libc.a`, `crt0.o` and `cxx/` are no
          longer built. `tests/cxx` waits for libstdc++ (D10e) and the runner no longer
          expects it. The gate's default `TIMEOUT` is 600 s: the boot from disk takes about
          two and a half minutes. `make toolchain-headers` makes stage 1's input with no
          target compiler (uapi + mlibc's `headers_only` build).
        - `baa6a18`: `libc/` renamed `libk/` (the user's choice: the least change; its unused
          user-side sources stay).
        - GCC fork `8fd45c40b` (`mihos-16`): `STARTFILE_SPEC` is `crt1.o crti.o crtbegin.o`.
          `a90b4bf`: `BOOTSTRAP.md` builds stage 1 from `make toolchain-headers`; stage 0's
          image gains meson and ninja.
        - Gate: 45 of 45 on both boots (`cxx` parked).
        - `3843613`: the toolchain images moved to `compilers/elf/` (stage 0) and
          `compilers/cross/` (stage 1); `docker-build.bat` mirrors only the sysroot's headers
          (`/MIR`), so a rebuilt program no longer forces a GCC rebuild and stale headers go.
        - The toolchain image was rebuilt from mlibc's headers and the pushed fork (a first
          rebuild still had `crt0.o`: the image clones the fork from GitHub, and the commit
          was only local). `b369090`: `user/Makefile` drops `-nostdlib` and its startup file
          list; GCC's specs link (`crt1.o crti.o crtbegin.o … -lgcc -lc -lgcc crtend.o
          crtn.o`). Gate from a clean build: 45 of 45 on both boots. **D10d is done.**
      - **D10e, libstdc++ (2026-11-17), done:**
        - GCC fork `13f8717b7`: `crossconfig.m4` has a `*-mihos*` entry (the checks glibc
          gets, minus `/dev/urandom`: `random_device` uses rdrand); `configure` regenerated
          with autoconf 2.69 (Debian's respells `LARGE_OFF_T`, put back).
        - `26a93b7`: the toolchain image builds mlibc from this repository into its sysroot,
          then libstdc++ against it (`compilers/cross/src/build-libstdc++.sh`); the image is
          built from the repository's root, `Dockerfile.dockerignore` lets in only what it
          needs, and an mlibc change rebuilds only mlibc and libstdc++.
        - GCC fork `dbb988fe1`: `gcc_cv_initfini_array=yes`, as Linux. Without it
          `crtbegin.o` called `frame_dummy` (which registers `.eh_frame` with the unwinder)
          from `_init`, which mlibc never calls in a static program: every `throw` ended in
          `std::terminate`. Constructors hid it (the linker moves `.ctors` into
          `.init_array`).
        - `8029dd7`: programs with `.cpp` sources link with `g++` and get `CXXFLAGS`;
          `tests/cxx` is back (exceptions, RTTI, the library, `thread_local`).
        - `84f52b2`: the kernel no longer links `crtbegin.o`/`crtend.o` (as Linux): GCC's
          now work through `.init_array`, which the kernel never runs, and their 32-bit
          relocations cannot reach the higher half (a clean build failed to link; the old
          copies in the build folder had hidden it).
        - The image was rebuilt from the pushed fork. Gate from a clean build: 46 of 46 on
          both boots. **D10e is done.**
      - **D10f, Lua (2026-11-17), done:**
        - `2a1527f`: `ports/lua/Makefile` downloads Lua 5.5.1's tarball into
          `build/downloads/`, checks its pinned sha256 (from lua.org/ftp) before every
          unpack, and builds with Lua's own `make posix` on mlibc, linked as `user/Makefile`
          links; no patch. `lua` and `luac` go stripped into the sysroot's `bin/`, so into the
          initrd and `part.img`. The tree is cleaned whenever `libc.a` changes (Lua's Makefile
          does not know mlibc). The top Makefile's `ports` target runs every `ports/*/` after
          `mlibc`; `grub` depends on it.
        - `9d41076`: the `lua` test runs chunks with `lua -e` (math, float printing and
          parsing, patterns, metatables, `pcall` and coroutines, the collector giving memory
          back, time, a file on `/mnt`, an uncaught error's status, `luac -v`).
        - Left out (see the debt list): `io.popen` and `os.execute` (our shell has no `-c`),
          `os.rename` (no `rename` in the kernel).
        - Gate: 47 of 47 on both boots, e2fsck clean. The first run's disk boot panicked once
          in the block self-test (`-EIO`, see "Open bugs"); the rerun passed.
      - **Boot messages (intermission, 2026-11-18 to 2026-11-19), done:** toward what a booting
        OS shows (Linux: printk levels and `quiet`, then init, getty's `/etc/issue`, no shell
        banner).
        - `d665a45`: the kernel self-tests run only with `selftests` on the command line
          (GRUB's test entries); a table-driven command line parser (switches, `--`, bad
          values skipped) with a self-test. Gate: 47 of 47 on both boots, e2fsck clean.
        - `a428edc`: the shell prints no banner; init's `respawn` prints `/etc/issue`
          before each start (getty's job; `once`, the test entries, prints nothing; no
          file, no greeting). `user/etc/` is installed into the sysroot's `etc/` (0644),
          `grub/Makefile` packs `etc` into the initrd and part.img (`PROGRAM_DIRS` is now
          `ROOT_DIRS`). `5194238`: `user/etc/**` stays LF on checkout. Gate: 47 of 47 on
          both boots, e2fsck clean; the shell entry shows the issue, then the prompt.
        - `aa038d5`: log levels (`logger.c`), `quiet` and `loglevel=` (one cutoff, the
          later word wins), every kernel message at Linux's level for it, the shell entries
          quiet. Gate: 47 of 47 on both boots, e2fsck clean; both shell entries show only
          the issue and the prompt.
        - `17171e9`: every kernel message line starts with its uptime stamp
          (`[    5.123456] `), one buffer and one `tty_write` per message, continuations
          unstamped. Gate: 47 of 47 on both boots, e2fsck clean.
        - The intermission is done: a quiet boot shows `/etc/issue` and the prompt; a test
          boot shows every message, stamped. Back to D10g.
      - **D10g, BusyBox (2026-11-19), in progress:** the commands (`mkdir`, `rm`, `cp`, …
        are not ours: borrowed, as the roadmap says).
        - `f47a362`: `ports/busybox/` builds BusyBox 1.38.0 (pinned sha256, never vendored)
          into `/bin/busybox` (1.35 MB static), run as `busybox <applet>`. `applets.config`
          lists the applets (files, text tools, `md5sum`/`sha256sum`, `vi`, `less`, `ash`);
          the Makefile merges it over `allnoconfig` and runs `oldconfig` (busybox's kconfig
          drops the booleans of `KCONFIG_ALLCONFIG`), failing on any wanted line kconfig
          dropped. `mihos.patch`: three changes for mlibc's `linux` option being off
          (`<mntent.h>`, `<sys/statfs.h>`, `<malloc.h>`, `sched_getaffinity`). Proven first
          in throwaway containers (`--rm`, repo mounted read-only).
        - `5053440`: the `busybox` test, 46 cases (exact stdout and status, input on a
          pipe); 32 run, 14 are parked with the calls they wait for (`waits_for`). The first
          run showed what is missing:
          - **getuid/geteuid/getgid/getegid (done):** ash calls `geteuid` at startup and
            mlibc *panics* without the sysdep ("Cannot continue without sys_geteuid()").
          - **fcntl `F_GETFL`/`F_SETFL`/`F_DUPFD`/`F_DUPFD_CLOEXEC` (done):** the kernel and
            the sysdep knew only `F_GETFD`/`F_SETFD`. busybox `printf` (the applet and ash's
            builtin) checks `fcntl(1, F_GETFL)` first and prints nothing when it fails; ash
            saves fds with `F_DUPFD_CLOEXEC` before a redirection. The status flags belong
            to the open file (shared by `dup`s).
          - **rename (done):** `mv` (and Lua's `os.rename`); VFS and ext2, `..` fixed when
            a directory moves, `EINVAL` for a move into its own subtree.
          - **utimensat (done):** `touch` (`utimensat` with `UTIME_NOW`, then `open` with
            `O_CREAT` on `ENOENT`), and `find` after it.
        - The uid calls, batch 1 (the user wrote the kernel side): `fd7bf94` adds
          `process_identity_t` and calls 49 to 52 (see Processes). mlibc fork `3bcc11c7`
          adds the four sysdeps; `9d5d2017` fixes `clearenv`, which cleared a copy of
          mlibc's vector (`auto`, not `auto &`) and never touched `environ`, so `env -i`
          kept everything (managarm's master has the same bug: an upstream PR candidate).
          Pointer `0fabb2a`. `10f7d4c`: `fork` checks the ids in parent and child, `exec`
          checks `clearenv` (on the starting environment and on mlibc's copy after a
          `setenv`), the 4 `sh` cases run (the pipeline and loop use `echo`: `printf` waits
          for `F_GETFL`); 10 cases stay parked. Gate: 48 of 48 on both boots.
        - The fcntl commands, batch 2 (the user wrote the kernel side): `4e667f7` (see
          `fcntl` under User mode). mlibc fork `cb38eb98`: the Fcntl sysdep passes the four,
          and `Dup` with `O_CLOEXEC` is one `F_DUPFD_CLOEXEC` call. Pointer `17e2600`.
          `71cffe9`: the `dup` test checks every command (both flag kinds, appends through
          `F_SETFL`, the `F_DUPFD` errors); busybox runs `printf` and the chain after
          `echo made > file` (ash's saved fds at 10 and up fit the 16 slots), and `rm -f`
          clears whatever the parked cases left. 4 cases stay parked (`mv` and its `ls` for
          `rename`, `touch` and `find` for `utimensat`). Gate: 48 of 48 on both boots.
        - Rename, batch 3 (the user wrote the kernel side): `debd65a` (see `vfs_rename` under
          the VFS and Rename under ext2). The first build page-faulted in the `cwd` test:
          `vfs_getcwd` put the parent on the found path too, one reference too many per step
          (`kfree: invalid pointer`). mlibc fork `cedaf0b0` adds the `Rename` sysdep. Pointer
          `b1a6c76`. `5694deb`: `ext2` tests every case (in place, moved, onto an open file,
          onto itself, a directory moved with its `..` and links, `getcwd` from inside it while
          it moves, onto an empty directory, every refusal); Lua's `os.rename` moves a file;
          busybox `mv` and its `ls` run. 2 cases stay parked (`touch` and `find`, for
          `utimensat`). Gate: 48 of 48 on both boots, e2fsck clean.
        - The ext2 directory refactor (the user wrote it from a design talked over after
          rename): `b7f0fe5`. The records' loop was copied in four functions and the walk's
          callback could only read; the cursor replaces both (see Directories under ext2),
          `cleanup.h` gains `release_with` and `return_on_error` (see Locks and guards), and
          `ext2_rename` is split into its steps with every release scoped. Behaviour
          unchanged: gate 48 of 48 on both boots, e2fsck clean.
        - utimensat, batch 4 (the user wrote the kernel side): `d146bde` (see
          `vfs_set_attributes` and `utimensat` under the VFS). The review caught `flags &&
          AT_EMPTY_PATH` (any flag counted as `AT_EMPTY_PATH`); the test has the case that
          shows it. mlibc fork `9a75e3e5` adds the `Utimensat` sysdep. Pointer `cd1f4c8`.
          `fc031ab`: `ext2`'s `test_utimes` sets times every way and checks every refusal
          (`_GNU_SOURCE` for `AT_EMPTY_PATH`); busybox `touch` and `find` run, nothing is
          parked: all 46 cases run. Gate: 48 of 48 on both boots, e2fsck clean.
        - Symlinks, batch 5, the read side (the user wrote the kernel side): `f04b8e7` (see
          Symlinks under the VFS, `lstat`/`readlink` under stat, the initrd's type `'2'`,
          ext2's fast and slow links). The review caught the initrd's last-name test
          inverted (`!is_directory`: every file a directory) and a `&` for `&&`. mlibc fork
          `3f0993a5` adds the `Readlink` sysdep and `lstat` in `Stat`. Pointer `641c3a1`.
          `632360b`: grub/Makefile links every busybox applet in the initrd's `/bin` to
          `busybox` (from busybox's own `busybox.links`, installed by ports/busybox as
          `usr/share/busybox/applets`), except names our programs have (`sh`, `cat`,
          `date`, `echo`, `ls` stay ours: retiring them is a decision of its own), and
          makes the ext2 test's fixtures in `/usr/tests/links` (relative, absolute to a
          directory, a chain, dangling, a loop, a 68-character target: a slow link on the
          disk root); `ext2`'s `test_symlinks` checks them on both boots, busybox runs
          applets as `/bin/<name>` and through ash, `dirs` allows `links/`; the kernel's
          ext2 self-test (in `f04b8e7`) follows the test disk's `link`. Gate: 48 of 48 on
          both boots, e2fsck clean.
        - Symlinks, batch 6, making them (the user wrote the kernel side): `d5ecc56` (see
          `vfs_symlink` under Symlinks in the VFS section). mlibc fork `dbcce844` adds the
          `Symlink` sysdep. Pointer `8da7d84`. `534a4ba`: `ext2`'s `test_make_symlinks`
          makes a 59-character fast link, 60- and 1023-character slow ones and a dangling
          one in `grow/`, checks each with lstat, readlink and stat, and checks every
          refusal (`EEXIST`, `ENOENT`, `ENOTDIR`, `ENAMETOOLONG`, `EROFS`); the 59 and 1023
          stay for e2fsck. busybox runs `ln -s`, then `cat` and `ls` through the link.
          Gate: 48 of 48 on both boots, e2fsck clean.
        - `sh -c`, batch 7 (the user wrote the shell side; `/bin/sh` stays ours, ash is
          `busybox sh`): `37cd51e` (see `sh -c` beside the shell's terminal notes). The
          review caught `*sh->script == "\n"` (a pointer, never equal: the newline never
          skipped, so a multi-line string looped forever). `324b833`: the shell test's
          `dash_c_cases` (several lines, `--`, an empty string, stdin left for the
          commands, the usage errors), `popen` both ways and `system`; Lua's case reads
          through `io.popen` and checks `close` and `os.execute` statuses. Gate: 48 of 48
          on both boots, e2fsck clean (one earlier run: the intermittent SIGILL, fixed below).
        - Stability (2026-11-24): the SIGILL was libk's recursive `strlen` (the fixed bugs,
          above): `048e4b8`, `906d5c5`, and `059b44f` for `mm_selftest`. Gate: 48 of 48 on
          both boots, e2fsck clean; 30 of 30 live boots, five at a time.
        - chmod, chown and umask, batch 8 (the user wrote the kernel and fork sides): `08c27a3`
          (see `fchmodat` under the VFS), the fork's `ef6c002c` (`9f6aaeb`). `cp -p` calls
          `utimes`, `chown` and `chmod` (`lchown` for a link), not `fchmod`; without a umask
          mlibc's `umask` returned -1, which busybox used: `chmod +x` changed nothing and
          `cp -R` would make 0700 directories. The review caught `sys_mkdir` without the `~`
          (`mode & umask`: a 0700 directory came out 0). `1305e42`: `ext2` tests the three
          families (ids past 16 bits, set-id bits, links, refusals), leaving `grow/owned`
          (100000:200000, 0751: read back with debugfs), and busybox runs `chmod`, `cp -p`,
          `cp -R`, `cp -R -p` and ash's `umask`. Gate: 48 of 48 on both boots, e2fsck clean.
        - VFS cleanup (2026-11-25, the user's): `1165461` moves `vfs_read_file`,
          `vfs_lookup_parent`, `vfs_create`, `vfs_unlink`, `vfs_mkdir`, `vfs_rmdir` and
          `vfs_rename` to `release_with` + `return_on_error` (`vfs_open` stays manual: its
          node passes to the file). The review found `""` reaching `path[-1]` in
          `vfs_lookup_parent`, after which `open` with `O_CREAT` or `mkdir` could add an
          entry with no name to an ext2 working directory: `f3d2bb0` (`-ENOENT`), tested in
          `e000e26`. Then `ebeca1e` names the "." and ".." checks (`vfs_name_is_dot`,
          `vfs_name_is_doubledot`, `vfs_name_is_dots`) and `ca2d4d2` moves `sys_open` and
          `sys_truncate` to guards. Gate: 48 of 48 on both boots, e2fsck clean.
        - Kernel stack guard pages (2026-11-25, the user's, guided): `77d3572` a stack area at
          `KERNEL_STACK_AREA_BASE` (`0xFFFFA00000000000`, L4 slot 320, shared by every address
          space): 1024 slots of an unmapped guard page and 16 KiB of single frames
          (`kernel_stack_alloc`/`kernel_stack_free`, `mm/kernel_stack.c`), tested in `0c20c30`;
          `e484001` threads use it instead of `kmalloc`; `d11fefb` the double fault runs on its
          own IST stack (the TSS had one, the IDT never selected it, so an overflow reset the
          machine; now 16 KiB); `7caf313` the double fault panics with "Kernel stack overflow"
          and the thread when CR2 is in a guard page (`kernel_stack_is_guard`, CR2 read by
          `fault_address_read` in `<x86/cpu.h>`), tested in `375ce6a`; `a082827` builds the
          kernel with `-fstack-clash-protection` (a frame of a page or more probes each page, so
          it cannot jump over a guard; no frame is that large today, the largest is 1600
          bytes). Not tried with a real overflow (a panic by design). Gate: 48 of 48 on both
          boots, e2fsck clean.
        - Compiler warnings (2026-11-26, the user's C fixes, guided): kernel and libk build with
          no warning under `-Wall -Wextra` (there were 12, none in libk). `7f668ed` the screen
          scroll used `memcpy` on overlapping rows (a real bug: `memmove`); `eac38b0` format
          strings, `kern_to_phys` takes `const void *`, the unused `mmap_log` is gone, partition
          names check `snprintf`'s result; `c557157` the linker script splits the image into R,
          R E and RW segments (`PHDRS`; was one RWX segment). Gate: 48 of 48 on both boots,
          e2fsck clean.
        - Stricter warnings (2026-11-26, the user's fixes, guided): `8552e0c` `()` becomes
          `(void)`, file-only functions are `static`, `kmain` is declared in `<kmain.h>`,
          `vfs_open` no longer shadows `ret`, `kern_to_phys` subtracts on `uintptr_t`; `5a0e177`
          `common.mk` builds the kernel and libk with `-Werror` and `-Wstrict-prototypes
          -Wmissing-prototypes -Wmissing-declarations -Wredundant-decls -Wshadow -Wpointer-arith
          -Wuninitialized -Wformat=2 -Wvla -Wundef` (user/ sets its own CFLAGS; the comment
          names the flags left off and why). A new warning now fails the build. Gate: 48 of 48
          on both boots, e2fsck clean.
        - Next: threads, below.
    - Threads (pthreads), in six steps (plan of 2026-11-26): 1 a list of threads per process
      and `gettid`; 2 locks for the fd table and the address space (preemption makes two
      threads of a process race even on one CPU); 3 `SYS_THREAD_CREATE`/`SYS_THREAD_EXIT`
      (our own call, as mlibc's zinnia port, not Linux's `clone` flags), the last thread out
      runs `process_exit`; 4 `exit` and fatal signals end every thread, `exec` stops the others,
      `fork` copies only the caller; 5 a signal mask per thread, delivery to one thread,
      `pthread_kill`; 6 mlibc's sysdeps (`Clone`, `ThreadExit`, `PrepareStack`, the tid, a
      `thread.S`; zinnia's `thread.cpp` is the template) and pthreads in the `threads` test.
      Then libstdc++ with `--enable-threads=posix` (a toolchain rebuild); SMP last.
        - Step 1 (2026-11-26, the user's, guided): `70e6b4f` `process_t.threads` (a list of
          `thread_t.process_link`) and `thread_count` replace `process_t.thread`, under the
          process lock. A user thread joins the list and takes its own reference to the
          process in `thread_user_add`, before `scheduler_add` (the reaper already dropped one
          per thread; `process_start`/`process_start_fork` no longer take one); it leaves in
          `thread_exit`. `signal_send` wakes the first thread in an interruptible sleep (one,
          not all: a process signal is handled once). `SYS_GETTID` (61) returns `thread->id`
          (not equal to the pid, unlike Linux's first thread; mlibc only needs it unique and
          nonzero). `d84301a` the `threads` test (gettid). Gate: 49 of 49 on both boots,
          e2fsck clean.
        - Step 2a (2026-11-26, the user's, guided): `b7807a7` the fd table and the cwd get
          `process_files_t.lock` (a spinlock: `open`, `close_on_exec`, `cwd`; `umask` is one
          word). Only `sched/process.c` touches them: `process_fd_get` (a reference of the
          caller's own, so another thread's `close` cannot free a file in use),
          `process_fd_remove` (close), `process_fd_replace` (dup2),
          `process_fd_close_on_exec(_set)` (fcntl), `process_cwd_get`; `process_fd_install_from`
          takes the close-on-exec flag, so `open(O_CLOEXEC)` and `F_DUPFD_CLOEXEC` set it in
          the same step. Files and nodes are put after the lock (a last put may sleep).
          `sys_file` keeps its name (the user's choice) but returns a reference: every caller
          holds it in `release_with(file_put_ref)`. `vfs_lookup_start` takes the cwd through
          `process_cwd_get`. Gate: 49 of 49 on both boots (134 s live, 308 s from disk), e2fsck clean.
        - Step 2b (2026-11-26, the user's, guided): `ff788a5` `address_space_t.lock`, a
          mutex (copies, munmap and fork's clone are long; a spinlock would keep IRQs off
          throughout). Public functions take it: `fault`, `write`/`fill`/`read` (across the
          whole copy, so another thread's munmap cannot free a frame mid-copy), `reserve`,
          `release`, `protect`, `clone` (the source). The mutex is not recursive, so the work
          called from inside the lock is in static `fault_locked` (the copies) and
          `release_locked` (reserve's MAP_FIXED). `map`, `unmap` and `range_free` take no lock
          (`@note`: the caller holds it, or the space is not shared yet, as in the ELF loader);
          `sys_brk` holds it around its check, map and new break. `futex_wait` takes the
          space's mutex before `futex_lock` (a mutex may sleep, never under a spinlock), reads
          with `address_space_read_locked`, and lets the mutex go before sleeping.
          `address_space.h`'s comments all have `@param`/`@return` and the lock rule. Gate:
          49 of 49 on both boots (134 s live, 308 s from disk), e2fsck clean.
        - Step 3 (2026-11-26, the user's, guided): `7b62da9` `SYS_THREAD_CREATE` (62,
          `entry, stack`: the thread enters user mode there with every other register and its
          thread pointer 0; mlibc will put its function, argument and block on that stack;
          `EINVAL` for an entry or stack outside user memory, which would fault `iretq` inside
          the kernel) and `SYS_THREAD_EXIT` (63). `thread_create_user`/`_fork` return the id,
          read before `scheduler_add` (the thread may run, exit and be freed before the creator
          looks), or `-ENOMEM`. `process_thread_exit` takes the thread off the list and
          decrements `thread_count` in one locked step, so exactly one thread sees 0; only that
          one runs the old `process_exit` work (memory, `EXITED`, parent, orphans, files).
          `thread_exit` no longer touches the list. `process_exit` calls `process_thread_exit`
          for now. `6cc1a2b` the `threads` test starts raw threads (thread pointer 0, so
          raw system calls on globals only): shared memory through a futex, the `EINVAL`
          refusals, and the last thread out (a worker that outlives the first thread and ends
          the process with `exit(7)` or `thread_exit`). Gate: 49 of 49 on both boots (154 s
          live, 414 s from disk), e2fsck clean.
        - Step 4 (2026-11-26, the user's, guided): `5f284c9` `process_t.ending`
          (`requested`, `keeper`, `alone`; under the process lock), Linux's group exit and
          de_thread. `process_ending_start_locked` raises it once: the first exit, fatal
          signal or exec wins, a later one ends only its own thread. It clears a stop and
          wakes the interruptible sleepers; the rest notice in `signal_deliver` (checked
          before any signal: every switch to a thread, even a new one, passes it) or in
          `sleep_interrupted` (wait.c, before and after sleeping). No thread kills another:
          each ends itself through `process_thread_exit`. `process_exit` and
          `process_exit_signal` go through `process_end`, which stores the status and
          `killed_by` only for the winner; the last thread out keeps them. `process_exec`
          raises it with itself as keeper and sleeps on `alone` until `thread_count` is 1
          (the thread that takes it to 1 wakes it), then lowers it; if it lost, it destroys
          the new space and ends. `fork` already copied only the caller. `2c30512` the
          `threads` test: exit from main and a fault in a worker and SIGKILL from outside end a
          spinning and a sleeping worker; exec ends a worker blocked on a pipe that only the
          new image writes to (not a timer, which the exec's own loading could outlast; the
          pipes sit at fds 10-13: a process has 16, so dup2 to 20 failed). Gate:
          49 of 49 on both boots (137 s live, 379 s from disk), e2fsck clean.
        - Step 5 (2026-11-27, the user's, guided): `51d1c49` `thread_t.signals`
          (`pending`, `blocked`): the mask is per thread, the actions stay per process. A new
          thread copies its creator's mask in `thread_user_add` (pthread_create, fork, spawn).
          Two pending sets: the process's (`signal_send`: `signal_taker_locked` picks a thread
          that does not block it, an interruptible one first, and wakes it) and the thread's
          (`thread_kill`, `SYS_THREAD_KILL` 64 = pthread_kill/tgkill; faults through
          `signal_force`; SIGPIPE to the writing thread). `signal_take` reads and clears a bit
          in one step under the process lock, the thread's own first; masks change through
          `signal_mask_set` under it. A stop stops every thread: `signal_deliver` sees
          `p->stop.stopped`, restarts the system call and waits in `process_stop_wait`.
          `sigprocmask`, `sigreturn` and `sigpending` act on the calling thread. No retarget is
          needed when a thread blocks a signal: every interruptible sleep checks
          `signal_pending` first. `c2922c0` the `threads` test: a worker starts with main's
          mask; `kill` reaches the worker while main blocks it; `thread_kill` to main waits in
          `sigpending` and runs in main once unblocked; one to the worker runs there; bad ids
          and signals fail; a stopped child's spinning worker sees a gap of at least 100 ms
          while the parent holds it stopped for 200 ms. Gate: 49 of 49 on both boots (109 s
          live, 401 s from disk), e2fsck clean.
        - Step 6 (2026-11-27, the user's, guided): the fork's `bc6455ea` (bumped here in
          `8090d14`), on zinnia's model. `PrepareStack` maps the stack (2 MiB unless the
          attributes say otherwise) with a `PROT_NONE` guard page below it, and pushes the
          function, its argument and the TCB on the 16-aligned top; `Clone` is
          `SYS_THREAD_CREATE` at `__mlibc_start_thread` (`sysdeps/mihos/thread.S`), which pops
          them into rdi, rsi, rdx and calls `__mlibc_enter_thread` (`sysdeps.cpp`): `TcbSet`,
          then a futex wait until the creator has stored the tid in the TCB (the new thread may
          run first), then the function and `mlibc::thread_exit`. `ThreadExit` is
          `SYS_THREAD_EXIT`; `FutexTid` is `SYS_GETTID` (mlibc reads it for the main thread's
          and a fork child's tid; without it, 1, a kernel thread's); `Tgkill` is
          `SYS_THREAD_KILL` (another pid is `ESRCH`); `Yield` is `SYS_YIELD`. No
          `ThreadSigmask`: `pthread_sigmask` falls back to `Sigprocmask`, per thread since step
          5. The tags are listed in `MihosSysdepTags` (`include/mlibc/sysdeps.hpp`). Static
          programs need no `-pthread` (mlibc's `libpthread` is empty). `797f877` the
          `threads` test: own `errno` and `__thread` per thread, a mutex under contention (4 ×
          100000 with yields inside), a condition variable handing over 1..100,
          `pthread_kill` to main and to a worker, `pthread_sigmask` per thread, a 64 KiB stack
          overflowing into the guard page (`SIGSEGV`), main ending with `pthread_exit` while a
          worker writes on. Gate: 49 of 49 on both boots (86 s live, 274 s from disk),
          e2fsck clean.
        - C++ threads (2026-11-28, mine, asked for so the Task Manager and the other apps
          can be C++): `d8372c1` GCC configured with `--enable-threads=posix`
          (`compilers/cross/src/build-gcc.sh`): libgcc and libstdc++ lock through mlibc's
          pthreads (`gthr-posix.h`; the thread model was `single`). No change in the GCC
          fork: the flag picks `gthr-posix.h`, and `pthread.h` is already among the sysroot's
          headers when libgcc builds. libstdc++'s generic `os_defines.h` turns weak pthread
          references off, so C++ programs link mlibc's pthreads and always take the locks.
          The Dockerfile's GRUB tools step runs `apt-get update` itself (the first layer's
          cached lists named Debian files since replaced: 404). Proven in a trial image first
          (gate 50 of 50), then the real one. `d9c31d4` `tests/cxx_threads`: `std::thread`
          start and join, `std::mutex` keeping 4 × 100000 counts with yields inside,
          `std::condition_variable` handing over 1..100, a slow local static reached by four
          threads built once (with `single` its guard took no lock: a recursive-init abort),
          `shared_ptr` counts across threads, `std::async` with a value and an exception, a
          `thread_local` destroyed at thread end. Gate: 50 of 50 on both boots (82 s live,
          307 s from disk), e2fsck clean. **The threads milestone is done.**
        - Next: SMP. (Phase F's GUI order is in the roadmap's "Graphics" section; the
          throwaway framebuffer pixel test can come at any point.)
- Phase B's hardware path (PCI enumeration, then AHCI/NVMe; GPT) waits until after phase D's
  prerequisites.

### User libraries (`user/lib/`)

Code user programs share that is not C or POSIX, so not libc (which mlibc replaces in phase D):
Linux keeps readline out of libc too. One directory per library; `user/Makefile` archives every
`.c` in it into `lib<name>.a` and links all of them into every program, before libc, inside
`--start-group`/`--end-group` (one library may use another). The linker takes only the members a
program calls, so an unused library costs nothing. `-Ilib`: a library's header is
`lib/<name>/<name>.h`, included as `<name/name.h>`. Header-only libraries make an empty archive.

- **`ring`** (`ring.h`, header only): a typed ring buffer from macros. `ring(type, capacity)` is
  an anonymous struct (`data[capacity]`, `start`, `count`), so each use is a new type: name it
  with `typedef`. `ring_capacity` (from `sizeof`, stored nowhere), `ring_is_full`,
  `ring_is_empty`, `ring_at(self, i)` (0 the oldest; the slot itself, assignable; not checked),
  `ring_push` (false when full), `ring_shift` (removes the oldest; must not be empty). Every
  macro evaluates `self` once: `ring_push`, `ring_shift` and `ring_at` copy it into a local in a
  GCC statement expression `({ ... })`, `ring_at` returning `*({ ...; &slot; })` to stay
  assignable; `sizeof` evaluates nothing.
- **`line`** (`line.h`, `editor.c`, `history.c`): line editing at a terminal, readline's job,
  knowing nothing about shells. `line_editor_init(editor, input, output)` saves the terminal's
  settings (`-1`/`ENOTTY` for no terminal); `line_read(editor, prompt, buffer, size)` prints the
  prompt, goes raw (`cfmakeraw`, output flags kept), edits, puts the saved settings back and
  returns `LINE_READ`, `LINE_INTERRUPTED` (Ctrl+C, after printing `^C`) or `LINE_END_OF_INPUT`
  (Ctrl+D on an empty line, or input closed). Keys: printable characters inserted whole (UTF-8
  read by its first byte), Left, Right, Home, End, Backspace (`0x7F` or `\b`), Delete and
  Ctrl+D on text, Ctrl+U (left of the cursor), Up and Down, Enter (`\r` or `\n`). `key_read`
  turns `ESC [ x` into `KEY_` values above 255; Esc alone waits for the next key, which counts.
  Drawing is relative, no ANSI: `\b` moves left (the console's `\b` goes up a row from column
  0, so wrapped lines work), drawing the character under the cursor moves right,
  `line_show_rest` redraws from the cursor and walks back; one cell per character. History:
  `line_history_t` is a `ring(char *, LINE_HISTORY_MAX)` (32) of `strdup`'d lines plus `total`;
  numbers count from 1 as lines are added (bash's), blank lines are not added;
  `line_history_get(history, number)`. Up and Down move `back` lines from the newest; leaving
  the line being typed keeps it in `draft` (malloc'd to the buffer's size), and edits to a
  recalled line last until the next move.

### Shell (`user/bin/sh/`)

```text
main.c   loop: command_read ─▶ history_expand ─▶ line_history_add ─▶ command_parse
         ─▶ command_run ─▶ fflush(stdout)   (history only when interactive)
read.c   command_read: interactive → prompt_make + line_read, else fgets with '\n' stripped;
         command_parse: the tokenizer (quotes, escapes, $ expansion) → READ_COMMAND / READ_NOTHING
run.c    command_run: more than one stage → pipeline_run; else builtin_run, else program_run
builtins.c  table {name, function, help}; cd [dir], exit [n], fg, help, history, jobs, pwd
history.c   the shell's history syntax: !! !n !-n, and the history builtin's listing
sh.h / history.h   shared types and declarations ("..." includes)
```

- **State:** `shell_t` (owned by `main`, passed down) holds `status` (last command's: `exit`'s
  default and the shell's own status at EOF), `running` (cleared by `exit`), `interactive`, and
  `editor`, the line library's `line_editor_t` with the command history.
- **Interactive or not** (POSIX, as bash and dash): `interactive = isatty(0) && isatty(2)`.
  Interactive: the prompt through the line editor (on **stderr**, as POSIX says),
  history expansion and `line_history_add`, a `'\n'` on stderr at EOF. Otherwise (a script piped in) none of these, so only
  the commands' output comes out, and `!!` stays literal; stdin is unbuffered
  (`setvbuf(stdin, NULL, _IONBF, 0)`): `fgets` reads one byte at a time and never past the
  current line, so a command reading stdin (a `cat`, a nested `sh`) gets the lines after it,
  as dash on a pipe (the `shell` test's "a command reads the rest of the script"). Either way every shell message goes to
  stderr (parse and history errors too), and stdout is `fflush`ed after every command: into a
  pipe or a file it is fully buffered, and a builtin's output must be out before the next
  program writes its own. Modules take only the part they own
  (`history_expand(line_history_t *, ...)`); `main` wires them. The tokenizer never modifies the line.
- **Tokenizer** (`command_parse(sh, cmd)`): a state machine (`STATE_UNQUOTED`, `STATE_SINGLE`,
  `STATE_DOUBLE`) over `cmd->command` writes the words, each `'\0'`-terminated, into
  `cmd->words`; each `stage_t`'s `argv` points there. `parser_t` holds `pos`, `start` and `in_word` (a word is open
  even when empty, so `''` and `""` make empty arguments) and `error`. Helpers: `word_open`,
  `word_append` (bounds check, keeps a byte for the `'\0'`), `word_append_string`, `word_close`
  (`MAX_ARGS`, stores the word). Unquoted: space/tab closes a word, quotes switch state without
  closing it (`"a b"x` is one word), `\` makes the next character literal. Single quotes: all
  literal. Double quotes: `\` escapes only `"` `\` `$`. An unquoted `|` ends a stage
  (`stage_close`: `cmd->stages[cmd->count]`, `PIPELINE_MAX` 8, `count` 1 for a plain command);
  an empty stage is `sh: syntax error near '|'`, so `a || b` is refused until `||` exists, and
  a ninth is `sh: too many commands in a pipeline`. An open quote at the end is
  `sh: unmatched quote` (no continuation lines).
- **`$` expansion** (`expand`, unquoted and in double quotes): `$?` (`status`), `$$` (`getpid`),
  `$NAME` (`NAME_START` then `strspn` over `NAME_CHARS`, `getenv`, nothing if unset, so a bare
  `$NOPE` makes no word); anything else is a literal `$` (`$5`, a trailing `$`). No field
  splitting: a value with spaces stays one word.
- **History expansion** (`history_expand(history, line, out, size)`, before `history_add`): copies
  the line, replacing `!!`, `!n` (bash number, as `history` prints it) and `!-n` anywhere outside
  `'...'` (`reference_length` decides what is a reference; a `!` before anything else is literal).
  Returns 1 (expanded: `main` prints the line and stores the expanded form), 0, or -1 with the
  error printed (`event not found`, `line too long`: the line is neither run nor stored).
- **Builtins:** function pointers `int (*)(shell_t *, int argc, char *argv[])`; `builtin_run`
  returns 1 if it ran one (its return value becomes `status`), 0 if not. `exit` with too many
  arguments returns 1 and keeps running; `exit n` uses `atoi` (no number check yet). `cd` must
  be a builtin (a child's `chdir` dies with the child): no argument → `$HOME`, unset or empty
  → `/`; more than one → `cd: too many arguments`; a failure prints `cd: dir: strerror` (bash's
  format) and returns 1. `pwd` prints `getcwd` into a `CWD_MAX` (1024) buffer.
- **Prompt:** `prompt_make` calls `getcwd` every time (`mihos:/usr/tests> `); a removed
  directory, or one deeper than `CWD_MAX`, shows `mihos:?> ` until the next `cd`. `line_read`
  prints it and edits the line; `LINE_INTERRUPTED` is `READ_NOTHING` with `$?` 130. The
  settings `line_editor_init` saved in `terminal_setup` are what every program gets.
- **History:** the line library's (see "User libraries"): Up and Down browse it, and the shell
  adds each line after expansion. `history` prints numbers `total - lines.count + 1` to `total`
  through `line_history_get` (bash's numbering).
- **Programs:** `command_run` gives a lone builtin to the shell itself (`cd` and `exit` must
  change this process); everything else is a pipeline, of one stage for a plain program. A stage
  runs in a forked child: `stage_run` does `execvp` (the `PATH` search is in libc now), and if
  that comes back, `program_failed` prints the message and the child `_exit`s with it. Not found
  → `sh: name: command not found`, 127; other exec errors → 126; killed → message and 128 +
  signal, from `program_wait`. Children inherit fds and `environ`. `_exit`, not `exit`: the
  shell's atexit handlers and buffers belong to the parent.
- **Pipelines** (`pipeline_run`, `a | b | c`): every command is started, then all are waited for
  (waiting first would deadlock once a pipe fills). For each stage: a pipe unless it is the
  last, then `fork`. The child `dup2`s the previous read end onto 0 and the new write end onto
  1, closes the originals and the new read end, and runs the stage; the shell's own 0 and 1 never
  move. The shell closes the ends it handed over, since a reader sees EOF only once every write
  end is closed, and a writer gets `EPIPE` only once every read end is. So nothing keeps a pipe
  open but the stages using it. The status is the last command's (POSIX). A command that cannot
  start exits like any other, so the next one sees EOF (bash too). A builtin in a pipeline runs
  in its child: `builtin_run`, a flush, `_exit`. What it changes stays in that copy (bash too).
- **`/bin/cat`** (`user/bin/cat/`): each argument in order to stdout; none, or `-`, is stdin. Raw
  `read`/`write` in 4096-byte chunks, so nothing waits in a stdio buffer; a failing file prints
  `cat: name: strerror`, sets status 1, and the rest are still copied.
- **Decisions** (details in `ROADMAP.md`): own syscall ABI and numbering (porting is at the
  POSIX/libc API, not Linux binaries); own libc through phase C, mlibc via sysdeps at phase D
  together with a GCC rebuild for libstdc++; `libk.a` stays ours.

### Console / keyboard layer (done)

PS/2 moved into `platform/pc`, UTF-8 tty with CP437 glyphs and hardware cursor, atomic `kprintf`,
US/ABNT2 keymaps with dead keys, line discipline, blocking `console_read()`.

### Optional — second arch skeleton

A stub `riscv64`/`qemu-virt` (or custom CPU) target implementing the contracts with stubs and a UART
`screen` backend. Link errors reveal remaining x86 assumptions.

## Known technical debt

**Open bugs:**

- Once (2026-11-17, the first D10f gate, from-disk boot): the block self-test's
  `block_cache_sync` returned `-EIO` and the kernel panicked before init; the rerun passed on
  both boots, with nothing in the kernel changed. Every `-EIO` in `ata.c` is an error status
  or the 5 s timeout (`ATA_TIMEOUT`), so a starved QEMU on the host is the likely cause, not
  proven: the panic does not say which. Next time, log the ATA status and which of the two
  it was before failing.

**Debt:**

- `libk/` still holds the old libc's user side (`hosted_local_sources`, `crt0.S`, `cxx/`,
  `internal/`, the hosted headers), unbuilt since D10d: kept by choice for the least change.
  Deleting it leaves libk with what the kernel uses (`string`, `vsnprintf`, `stdint.h`,
  `stdbool.h`, `sys/list.h`, `sys/hashtable.h`).
- libstdc++ (D10e): no `/dev/urandom`, so `std::random_device` only has rdrand; it is also built for
  the `no-red-zone` multilib, which only the kernel uses (wasted build time); the image
  keeps GCC's build tree in a layer (libstdc++ is built from it), making the image larger.
- The kernel's `crti.S`/`crtn.S` and `boot64.S`'s `call _init` are left from the osdev
  constructor pattern: with no `crtbegin.o` (D10e) `_init` is empty, and the kernel has no
  constructors. Either drop the three, or, if the kernel ever needs constructors, walk
  `.init_array` from the linker script, as Linux runs its initcalls.
- `-z separate-code` is passed by `user/Makefile`; binutils' `elf_x86_64_mihos` emulation
  could turn it on by default, as Linux targets do, so any program linked with the
  toolchain gets a non-executable `.rodata`.
- Stage 0's image (`randomdude/gcc-cross-x86_64-elf`) now needs meson 1.3 or newer for
  `make toolchain-headers`; not tried, its Debian may carry an older one.
- Our shell's arguments: only `-c [--] string`; no `$0`/`$1`... (the words after the string
  are ignored), no script files (`sh file` is refused), no `set` options (`-e`, `-x`, `-i`).
- Kernel stacks: thread stacks have a guard page (`mm/kernel_stack.c`), but the boot stack
  (`boot.S`) and the self-tests' static stacks (`worker_a_stack`, `worker_b_stack`,
  `libk_stack`) are in `.bss` inside 2 MiB pages, with none. At most 1024 stacks at once
  (`KERNEL_STACK_SLOTS`); the area's page tables are never freed. Freeing a stack flushes the
  TLB on this CPU only (`invlpg`): SMP must flush every CPU. NMI has no IST stack
  (`ist_stacks[0]` is unused: an NMI on an IST stack needs care with nesting).
- No W^X for the kernel image: the linker script gives `.text` its own R E segment and
  `.rodata`/`.data` their own (`c557157`), but boot.S maps the whole image with 2 MiB RWX
  pages, so code is writable and data executable. Enforcing it means mapping the image with
  4 KiB pages and the segments' permissions (and NX on data), as Linux does.
- `panic` can fault inside itself: with the kernel's mappings damaged it faulted again and
  again until the machine reset, with nothing printed. It should notice it is already running
  and halt.
- Objects do not depend on the Makefiles or `common.mk`: a changed flag rebuilds nothing
  (libk kept its old `strlen.o`), so its objects must be deleted by hand.
- `ports/` downloads at build time (`wget` in the build container): a build with no network
  needs the tarball already in `build/downloads/`.
- BusyBox (D10g) is patched around mlibc's `linux` option, which our port leaves off
  (`<mntent.h>`, `<sys/statfs.h>`, `<malloc.h>`, `sched_getaffinity`); most mlibc systems
  turn it on. Turn it on (a fork change and an image rebuild) when a second port needs
  those headers, and drop `mihos.patch`'s workarounds. Built without `CONFIG_DESKTOP`, so
  the small `od` (no `-A`/`-t`) and other trimmed applets.
- mlibc's `execvp` has no default `PATH` when the environment has none (glibc falls back to
  `/bin:/usr/bin`): `env -i cmd` finds nothing unless `cmd` is a path.
- The fork's `clearenv` fix (`9d5d2017`) is managarm's bug too: send it upstream as a PR.
- Every process is root: no `setuid`/`setgid`, no saved ids or supplementary groups, and no
  permission checks on files (chmod and chown store owners and modes, the kernel ignores them).
  A new file is always 0:0 (create, mkdir and symlink pass no owner; a set-group-id directory
  doesn't give its group), and a write or truncate doesn't clear set-id bits (Linux does).
- chmod and chown are `-EROFS` on devfs nodes and pipes (no `set_attributes` op; Linux allows
  both), and `fchownat(AT_FDCWD, "", ..., AT_EMPTY_PATH)` is `-EBADF` (Linux: the working
  directory).
- busybox's `chown` applet is off (`applets.config`: `CONFIG_CHOWN=y` turns it on), and so are
  `stat -c` and `touch -d`.
- `O_NONBLOCK` is accepted by `F_SETFL` and ignored (Linux ignores only what it does not
  support): pipes and the tty always block. A program expecting `EAGAIN` would hang; make
  them honour it when a port needs it.
- rename (D10g) has no `renameat`/`renameat2` (no `*at` family: mlibc answers `ENOSYS`), and
  the initrd and devfs have no `rename` op, so a rename there is `EROFS` even where Linux
  would say `EBUSY` (renaming `/mnt`, a mount point, on the live boot's read-only root).
- mlibc has no `Access` sysdep: `access()` fails with `ENOSYS` (the `ext2` test uses `stat`
  instead). Without permission checks it would only check that the path exists.
- `ext2_create`, `ext2_unlink`, `ext2_mkdir` and `ext2_rmdir` still carry the `ret` chain
  (`if (ret == 0) ...` to one exit that puts the child); move them to `release_with` +
  `return_on_error` as rename was. mkdir is the careful one: a failure after its node exists
  must still mark it (`nlink` 0, `free_on_release`) so the put frees it.
- 16 fds per process (`PROCESS_MAX_FILES`; Linux's default is 1024, and `close_on_exec` is a
  32-bit mask): ash keeps saved fds at 10 and up, so nested redirections can hit `EMFILE`.

- The monotonic clock counts timer ticks (100 Hz, `timer_nanoseconds` = ticks × 10 ms): it
  moves in 10 ms steps and falls behind whenever ticks are lost. A starved QEMU drops them
  (one 40 ms write took 5.7 s and its clock fell 59 ms behind the cycle counter), and so would
  long IRQs-off stretches on hardware. Linux keeps time from a free-running counter (the TSC
  clocksource), ticks only driving the scheduler: reading the TSC, calibrated at boot, would
  give nanosecond resolution and no lost time. `interrupts` allows 5% for this.

- `frame_free` costs ~18 µs per frame under QEMU: it checks every zone (9) instead of
  stopping at the one that holds the frame, and saves and restores IRQs once per frame.
  Tearing down a big address space pays it per page (the `cow` test's children: ~530,000
  frees, ~10 s, now on each child's own CPU time since `process_exit` frees the space).
  Stop at the matching zone; later, free a page table's frames as one batch.

- mlibc port (D9): `Dup2` with `O_CLOEXEC` is `dup2` then `fcntl`, not atomic (matters with
  threads); `Read` and `Seek` pass their out-pointer as an extra, ignored system call
  argument; mlibc programs link the kernel-model libgcc and `crtbegin.o` (see the toolchain
  entry); GCC still names our `crt0.o` (D10), so mlibc programs list their startup files
  by hand; the first `make mlibc` needs the network for the subprojects; the installed
  programs carry no debug info (the `.elf` in the build tree does).
- Program size on mlibc (D10): static mlibc costs ~1 MB of code per program (its dynamic
  linker's machinery, used statically for TLS and `dlopen`; the locale parser; wide
  printf/scanf), `--gc-sections` saves nothing. 50 programs fill ~75 MB, so `part.img`
  grew to 132 MiB and the initrd holds as much in RAM. The fix is dynamic linking (one
  `libc.so` and mlibc's `ld.so`); until then each new program costs ~1.4 MB. Loading
  them also makes the mlibc test run slower than `run-tests.sh`'s default 120 s per run:
  use `TIMEOUT=600` until the switch (or until dynamic linking).
- frigg's size overflow (D10c): `sharded_slab::large_allocate` (`first_offset + size`) and
  `map_aligned` (`size + alignment - 1 + page_size - 1`) can wrap. The fork only keeps
  sizes above `PTRDIFF_MAX` away from them (`MemoryAllocator`); frigg itself comes from a
  pinned wrap, so the real checks belong upstream in managarm/frigg (and mlibc's
  `PTRDIFF_MAX` guard, the `map` nullptr and the `ENOMEM` upstream in mlibc). The stdio
  fixes (`unget`'s `unsigned char`, `ungetc` clearing EOF, `fread`'s error indicator)
  also belong upstream in mlibc, as do the stream fixes of fork `a47a66b8` and the
  calendar fixes of fork `351a9ff3` and the signal fixes of fork `c29d6d14`. mlibc's `mktime` is still `timegm`: right while
  everything is UTC, wrong once a `TZ` with an offset is set.
- mlibc's `setvbuf` takes the caller's size but not the array itself (its buffer keeps
  an `ungetc` area in front); a caller's array of static data is never used. C allows it.
- The kernel's `vsnprintf` (libk) after the cut (D10c/D10d): `tests/printf` checks it today
  because our libc shares it; on mlibc it checks mlibc's printf, and libk's has no test. A
  kernel self-test should take the conversions, flags, lengths and the cut, plus what libk does
  with an unknown conversion (prints it as written), which the user test no longer checks.
- `exec` clearing the thread pointer is no longer tested (D10c: a program's libc sets its own
  before `main`, so `tests/tls` cannot see it); a kernel self-test could.
- Toolchain (D8): libgcc is built once with `-mcmodel=kernel -mno-red-zone` for every
  multilib, so user programs link a kernel-model libgcc (works while they sit below 2 GiB;
  split the flags per multilib before PIE or high load addresses); gcov is disabled; `mihos-16`/`mihos-2.47` are not yet the default branches on GitHub.
- ABI (D7): no real-time signals (`NSIG` 32 in a 64-bit set); the kernel ignores
  `SA_RESTORER` and always uses `sa_restorer`; the tty ioctls' copy sizes live in one table in
  `sys_ioctl`, not in the driver; `SA_SIGINFO`, `SA_ONSTACK`, `SA_NOCLDSTOP` are not there; no
  `AT_RANDOM` in the auxiliary vector (mlibc's stack protector gets no random canary).
- Futex: one global lock for the table (per-bucket locks at SMP); wakes go newest waiter first
  (`hlist_insert` at the head; Linux wakes in order); private futexes only (no shared ones:
  there is no shared memory yet); no requeue, priority inheritance, bitsets or absolute time
  limits; `EINTR` is never restarted.
- TLS: no `wrfsbase`/`rdfsbase` for user mode (CR4.FSGSBASE off: changing the pointer is a
  system call), no user GS, no call to read the pointer back (Linux's `ARCH_GET_FS`); the
  MSR is written at every switch into a user thread, even when the value is unchanged.
- NX: the kernel half stays executable (its boot tables have no bit 63: the kernel's data,
  stacks and direct map could run; Linux maps them NX); no SMEP/SMAP (the kernel may run or,
  outside the copy helpers, touch user pages by accident); `EFER.NXE` is set on the boot CPU
  only, so each CPU must set it at SMP.
- `read()` reads from the file before it copies to the program: when the copy fails
  (`EFAULT`), the bytes are already gone from a pipe or the terminal, and a file's offset has
  moved. Linux copies straight from the pipe's buffer and only consumes what reached the
  program. Found by the `memory` test.
- `mmap`: anonymous private memory only (no files, no `MAP_SHARED`: a fork's pages are always
  copy-on-write); the heap, the stack and the program image are not regions, so `munmap` and
  (D2) `mprotect` cannot reach them (Linux has one VMA each; `brk` would become a region that
  grows); regions are a linked list searched from the start (Linux: a maple tree); no address
  randomization; a read of an untouched page maps a fresh zeroed frame (Linux maps one shared
  zero page until a write); no `MAP_NORESERVE`/`MAP_POPULATE`/`MAP_GROWSDOWN`, `mremap`,
  `madvise`, `msync`, `mlock`; `mprotect` never merges regions back (Linux merges neighbours
  with the same protection, so the list only grows here) and walks every page of the range,
  touched or not (a 4 GiB region is a million lookups); no limit on reservations (a 4 GiB `mmap` succeeds and fails
  only page by page, as `SIGSEGV`, when memory runs out: Linux's overcommit, without its OOM
  killer); `PROT_EXEC` is not enforced until NX (D3).
- Clocks: one tick of resolution (about 10 ms; the TSC or HPET would give finer); the RTC is read
  once and never written back or corrected (no `clock_settime`, no NTP); it is assumed UTC; years
  2070 and later read as 1970-1999 (the century register is not used). `.bochsrc` still has
  `time0=local`, so under Bochs the clock is off by the local time zone.
- CPU time: sampled per tick (a process that always sleeps just before the tick is never
  charged; Linux's `VIRT_CPU_ACCOUNTING` measures at every switch); no user/system split (the
  tick would read the saved `cs & 3`) and no children's times at `wait`, so no `times()` or
  `getrusage()`; no `CLOCK_THREAD_CPUTIME_ID` (3) and no `clock_getres`.
- File times: pipes and devfs nodes keep 0 (Linux starts a pipe's at its creation and a tty
  write moves its mtime: the VFS's job, not ext2's); seconds only (ext4's `i_*time_extra`
  fields add nanoseconds); Linux reads 128-byte inode times as signed 32-bit (January 2038:
  a disk carried over shows 1901), ours unsigned (2106), and nothing clamps a time
  `utimensat` sets: one before 1970 or past 2106 wraps when stored (Linux clamps to the
  range the inode holds).
- `utimensat`, `fchmodat` and `fchownat` with a relative path from a directory fd are `-ENOSYS` (no lookups from a node:
  the `*at` family); `futimens` on an fd with no node (`file->node` NULL) is `-EINVAL`, where
  Linux sets a pipe's times.
- Symlinks: no `symlinkat` (no `*at` family); `open` with `O_CREAT` through a
  dangling link is `-ENOENT` (Linux creates the file it names); `vfs_is_mount_point` still
  follows a link (`vfs_lookup`, should be `vfs_lookup_link`: rmdir or rename of a link to a
  mount point says `-EBUSY`); a fast symlink's `st_blocks` is 1 (Linux 0); ext2's fast-link
  test is `i_blocks == 0` and ignores an extended-attribute block (Linux subtracts it; our
  disks have none).
- Calendar: UTC only (no `TZ`, no zone files, `localtime` = `gmtime`); no GNU `strftime`
  flags or widths (`%-d`, `%_d`, `%10Y`); `date` cannot set the clock (no `clock_settime`)
  and has no `-d`; no `<limits.h>` (`gmtime` uses GCC's `__INT_MAX__`); no `strtol`/`strtod`
  (Lua needs both; the `calendar` test parses digits itself).
- `nanosleep` stopped and continued (Ctrl+Z, `fg`) returns `EINTR` early; Linux sleeps the rest
  through a per-thread restart block. `nanosleep` of 0 still waits about one tick (Linux
  returns at once).
- Clock math: the tick length is rounded twice. The PIT's base is 14 318 180 / 12 =
  1 193 181.67 Hz, not 1 193 182, and `divisor × 10⁹ / 1193182` truncates 9 999 312.4 to
  9 999 312; the exact tick is 9 999 315.56 ns, so the clock runs about 31 ms a day slow (a
  ±20 ppm crystal drifts ±1.7 s a day, so NTP matters more). Exact: keep the divisor and compute
  `ticks × divisor × 12 × 10⁹ / 14318180` at read time with `__int128` (the product overflows 64
  bits after about 11 minutes), so the remainder never accumulates.
- RTC read: the "update in progress" wait in `rtc_read_raw` has no limit. With no CMOS chip the
  port reads `0xFF`, bit 7 stays set and boot hangs. Linux gives up after about 10 ms: count the
  tries, return an error, and let `clock_init` start from 1970 with a warning. The boot date is
  also up to 1 s behind (the RTC has whole seconds, taken as `.000`): waiting for the seconds
  register to change would start the clock at the edge of a second, at the cost of up to 1 s of
  boot.
- `page_unmap` does not reclaim empty intermediate tables.
- Direct map covers only the first 1 GiB; RAM above it is ignored (clamped in `mmap_init`).
- `MMU_EXEC` ignored: NX not enabled (`EFER.NXE`), every mapping is executable.
- Slab pages are never returned to the buddy allocator (no empty-slab reclamation, no cache destroy).
- `kmalloc` above 1024 B rounds up to a power-of-two number of pages (internal waste).
- `frame_free`/`frame_lookup` walk the zone list linearly.
- No SMP. The spinlock API is ready (only the atomic lock word is missing), but the scheduler, wait
  queue lists, `kmalloc`/`frame_alloc`, `tty_write` and the input ring still rely on IRQs off; SMP
  needs per-CPU run queues and a lock handed over the context switch.
- `input.c`'s event ring still uses `irq_save` (could get an `input_lock` like the console).
- No `in_interrupt()` guard: blocking from an IRQ handler is not detected.
- No `thread_join`; a `thread_t *` from `thread_create` is only valid until that thread exits.
- mlibc never frees a thread's TCB or stack (its own TODOs in `thread_join` and for detached
  threads): each thread created leaks its stack (2 MiB by default) and TCB.
- When the last thread ends with `pthread_exit`, the kernel ends the process with status 0 but
  mlibc does not call `exit(0)` (its TODO): no `atexit` handlers, stdio buffers not flushed
  (glibc calls `exit(0)` there).
- mlibc ignores `pthread_attr_setsigmask_np` and the cpuset attribute (it logs a line): a new
  thread always takes its creator's mask.
- A stop is reported to the parent (`waitpid` with WUNTRACED) as soon as the thread that took
  it stops, before the other threads have stopped (Linux reports it once all have).
- A thread stopped while a handled signal also woke it restarts its system call instead of
  returning EINTR to run the handler.
- The first ending of a process wins: an `exit` in another thread during an `exec`'s wait for
  the others ends only that thread, and the exec goes on (Linux aborts the exec instead).
- Ending the other threads relies on one CPU: "check the flag, then sleep" is atomic only
  because the sleeper holds a spinlock with IRQs off; SMP needs the wake and the check paired
  under one lock (see the SMP item).
- Sleep queue is scanned linearly on every tick.
- Every block/yield goes through `int`/`iretq`; consider the two-level (Linux/xv6) context switch
  if blocking becomes frequent (hidden behind `arch_yield`).
- `<asm/...>` lives at family level (`arch/x86/include`) but uses x86_64-only instructions.
- Stale headers in the sysroot can hide include errors: do a clean build (`make clean`) after
  moving or removing headers.
- libc has no `signal.h` yet (POSIX's needs `sigaction`); it will wrap `<mihos/signal.h>`.
- `-ffreestanding` is commented out in `common.mk` and there is no `-fno-strict-aliasing`; the kernel
  casts between struct types (`list_container`, slab headers). Check what the MiHOS GCC target
  defaults to and enable both for the kernel.
- No `-Werror`: an incompatible-pointer warning (`spinlock_t *` vs embedded lock) went unnoticed.
- The initrd module stays reserved forever (files are used in place; never returned to the
  allocator).
- Modules far above the kernel waste the free RAM between them (one boundary, not per-module holes).
- Initrd directories are linear lists (`initrd_find_child` compares every name). No hard
  links (skipped), no file modes used (everything is executable), read-only.
- `vfs_read_file` copies every program once more (archive → `kmalloc` buffer → address space);
  fine at ~100 KiB, replaced by mapping later. `kmalloc` above 1024 B rounds to a power-of-two
  number of pages.
- The root on the disk is mounted writable from the start. Linux mounts it
  read-only, runs fsck, then remounts it writable; we have neither a remount nor an fsck of
  our own. Also no `rootwait`, `rootfstype=` or `ro`/`rw` options.
- The command line: no quoted values (`name="a b"`, which Linux takes), and `-` and `_`
  in names are not the same (Linux treats them as one); unknown kernel names are printed and dropped (Linux passes them to
  init's environment); `root=` names a device by its name only (no `UUID=`/`LABEL=`/`PARTUUID=`),
  so the same disk is `hdb1` in QEMU and `hdc1` in Bochs and the `*-disk` entries name QEMU's.
- An initrd GRUB loads although `root=` is given is never read, and its memory stays reserved.
- Kernel messages: no ring buffer, so a message under the cutoff is gone (Linux keeps every
  one for `dmesg`, read through `syslog`/`klogctl`: busybox's `dmesg` would use it); no
  `ignore_loglevel`; no `printk.time=0` to turn the stamps off; `panic` and the self-tests
  print through `kprintf`, unstamped (Linux stamps panic lines too).
- The scripted entry choice (SMBIOS product name) works where the product name can be set
  (QEMU); the tests learn the boot from the runner's argument, which repeats what `root=`
  says (only grub.cfg knows both).
- `vfs_is_mount_point` looks the path up a second time after the parent's lookup (fine while
  mounts happen at boot only).
- Partitions: MBR primary ones only; extended partitions (a chain of tables inside slot 3)
  and GPT (`0xEE`: a header at sector 1, 128-byte entries) are logged and skipped; overlapping
  partitions are not refused. A disk and its partitions are separate cache keys: the same
  sector written through `hdb` and through `hdb1` leaves one cached copy stale (Linux has the
  same split between a disk and its partitions); nothing but `/dev/hdb` writes a whole disk
  today. `block_cache_sync` flushes a disk once per partition too (harmless). Table changes
  after boot are not seen (no re-scan). `BLOCK_DEVICES_MAX` is 8: four disks with partitions
  would fill it (`block_register` → `-ENOMEM`, logged).
- ATA: PIO, no DMA (the CPU still copies every word, after each sector's IRQ); 28-bit LBA
  (128 GiB); after a 5 s timeout the drive is not reset (a software reset, SRST through the
  control port), so a hung drive fails every later command too; the BSY wait before a command
  and IDENTIFY at boot still poll, limited by a loop count (both short: the drive is idle); no check that the drive supports `CACHE FLUSH` (IDENTIFY word 83 bit
  12; Bochs and QEMU do; an old drive would abort it and the flush returns `-EIO`); a write
  error leaves the sectors of that command in an unknown state (no retry, no report of how far
  it got); IDENTIFY's model string unused; names by IDE
  position (`hda`…`hdd`), so the same disk is `hdb` on Bochs. The block table has no lock and
  no unregister. No PCI enumeration yet (AHCI and virtio need it).
- Block cache: a fixed 64 buffers (no growing or shrinking under memory pressure); `-ENOBUFS`
  when all are leased (a caller holding many blocks at once, e.g. a deep indirect walk, must put
  as it goes); the LRU walk is linear and skips leased buffers; no read-ahead; `refs` and the
  counters under one global spinlock (fine on one CPU). A failed read is retried by the next
  get but counted as a hit. Write-back: no flusher thread (dirty data reaches the disk only on
  eviction, a sync or the halt: a crash loses it all, and no `sync`/`fsync` syscall yet); a
  dirty buffer whose write-back keeps failing stays at the back of the LRU and fails every miss
  that reaches it (no skipping to the next free buffer, no error reporting beyond the get);
  a write-back writes all 8 sectors even if one byte changed; sync walks all 64 buffers and
  flushes every disk, written or not.
- The minors reserved for partitions (`hda1` = 3:1) are unused: no partition table is parsed.
  `block_read_bytes` and `block_write_bytes` return an error even after moving part of the
  range (POSIX wants the partial count; a written part stays written). A write covering a
  whole cache block still reads it from the disk first (no "get without fill").
- devfs: devices register at boot only (no lock, no unregister, nodes never freed); one flat
  directory; `devfs_readdir` walks the list from the start per index (O(n²) listing).
  Character devices refuse `lseek` (`ESPIPE`) where Linux lets `/dev/null` succeed.
- `ioctl`: the console's requests only; integer arguments (requests whose third argument is no
  pointer, e.g. `FIONBIO`) would need the syscall layer to skip the copy (`MIHOS_IOC_NONE`
  passes the buffer, unused). Our request numbers differ from Linux's (`0x5413`), fine since
  only libc sees them. The console's size is the VGA text size, fixed.
- Mounts are two node pointers, set at boot: no `umount`, no lock (a mount after user space
  starts would race lookups), no mount over `/`.
- The current directory: `getcwd` walks up and reads each parent's directory looking for an
  inode number (O(depth × directory size) per call; Linux keeps names in its dentry cache),
  and the shell calls it at every prompt (bash keeps `$PWD` instead). `cwd` has no lock and
  lives in `process_t` (threads will share it through something like Linux's `fs_struct`).
  No `fchdir`, no `*at` calls (`openat`, `fstatat`), no `$PWD`/`$OLDPWD`, `cd -` or `cd -P`/`-L`
  (no symlinks to tell them apart), nothing sets `HOME`. `getcwd(NULL, 0)` is `EINVAL`
  (glibc allocates). No `chroot`.
- `read` moves at most 256 bytes per syscall (`SYSCALL_CHUNK_SIZE`): correct (a short read) but
  slow for files; no `fread`/`fopen` in libc yet. `sys_write` copies 256-byte chunks too (one
  backend call each) and stops at the first short one.
- `stdio.h` gets `O_*` from `<mihos/fcntl.h>` along with `SEEK_*` (POSIX keeps `O_*` out of
  `stdio.h`); split `SEEK_*` into their own uapi header if it matters.
- A program removed from `user/` stays in the sysroot, and so in the initrd, until `make clean`;
  the initrd is only rebuilt when an existing program changes.
- The stack's limit is a constant, 8 MiB (no `ulimit -s`, `setrlimit` or `RLIMIT_STACK`). Any address
  in the reservation grows it, not only ones near `rsp` (Linux dropped that check too), and a
  page is never unmapped once touched. There is no guard gap beyond the limit itself: the heap stops
  a page below it, but that is terabytes away in practice.
- `NX` still off, so `PF_X`/`MMU_EXEC` from the loader are informational.
- Stale programs stay in the sysroot after their directory is removed (`make clean` to drop them).
- `tty_write` holds IRQs off for the whole write plus a full 4000-byte VGA copy; long user writes
  will need a mutex and a separate panic path.
- Screen redraws the whole buffer on every write; scrolling uses `memcpy` on an overlapping range.
- Single tty UTF-8 decoder state; relies on every write going through the IRQ-off section.
- Keyboard LEDs never follow Caps/Num Lock (`0xED` not sent; needs a PS/2 command path).
- No raw mode / termios; Tab, Esc, arrows and Home/End are ignored in line editing.
- Second-port interface test runs even when no second port was detected (may hang on
  single-channel controllers).
- `printf`/`vfprintf` format into one `BUFSIZ` stack buffer: longer output is cut (the return
  value now shows it, nothing handles it yet). `vsnprintf` has no `#`, `'`, `j`/`t`, floats or `%n`.
- Tabs on the console move the cursor 8 cells without writing them and ignore tab stops
  (`screen_put`), so tab-indented lines can look broken; the shell's `help` uses one.
- Faults the tests cause on purpose (the `null`/`hlt` self-tests, the spawn test's `segv` child)
  still print their fault messages; the user self-test's `files` program prints `Files test: stdout
  still works`. The stdio test's last line has no `'\n'` (it checks the flush at `exit`), so the
  runner's `test /usr/tests/stdio: ok` follows on the same line.
- Copy-on-write: page tables are still copied at each fork (Linux shares none either, but builds
  them lazily for some mappings). Out of memory at a write fault is `SIGSEGV` (Linux has an OOM
  killer and `SIGBUS`); in a system call it is `EFAULT` (should be `ENOMEM`), as `-1` carries no
  reason. A `read` refused by a read-only buffer has already moved the file offset (Linux
  checks first). `frame_share` and the fault path take no lock beyond IRQs off: fine on one CPU.
  Nothing reads a free-frame count, so only `mm_selftest` sees a leaked frame.
- No `vfork`, `pthread_atfork` or `clone`.
- Vector registers: `fxsave` only (no `xsave`), so no AVX (ymm) state is kept; `boot.S` does not
  enable AVX, so nothing can use it yet. `sigreturn` accepts only the MXCSR bits every SSE CPU has
  (`FPU_MXCSR_VALID` 0xFFBF): DAZ (bit 6) is refused even where the CPU has it (Linux reads the
  real mask with `fxsave` at boot). Saved on every switch between user threads, even when the
  same user thread comes back after a kernel thread.
- `exec`: `SYS_SPAWN` stays a system call (`posix_spawn` could become `fork` + `exec` in libc, with
  file actions). `open` takes `O_CLOEXEC` and `dup` gets it atomically through
  `F_DUPFD_CLOEXEC`, but there is no `pipe2` or `dup3`, so mlibc's sysdeps set the flag after
  `pipe` or `dup2`, which leaves a gap once threads exist. No `execl` family, no
  `#!` scripts, no `ENOEXEC` test. `exec` must stop other threads when threads exist. Stdio buffers die with the old program, as on POSIX.
- Pipelines: at most `PIPELINE_MAX` (8) commands (bash: no limit), no `pipefail` or `PIPESTATUS`.
  A syntax error does not set `$?` (bash: 2). A failed `dup2` in a stage's child is not checked.
- Signals: init takes only signals it has a handler for. Several pending signals: the
  lowest number wins, so a fault can lose its turn to one below it. No `pthread_kill`; the mask
  and pending set are per process until threads exist. No `sigaltstack`, so a stack overflow
  cannot reach a handler and ends the process. `SIG_IGN` on `SIGCHLD` does not reap children on
  its own. No `SA_SIGINFO`/`siginfo_t`, `SA_NOCLDSTOP`, `SA_NOCLDWAIT` or realtime signals. No
  `sigsuspend`, so a program cannot wait for a signal without a race (needed by dash, if C7
  ports it).
- `cat` has no options.
- The shell has no arrow-key history (needs raw mode / termios), no `;`, `&&`, `||` or
  redirections, no field splitting, no continuation lines for an open quote; a `'` inside `"..."`
  flips history expansion's quote tracking. The `shell` test covers scripts; the interactive
  parts (prompt, history) are still checked by hand (no pseudo-terminal). A script's
  stdin costs one `read` per byte (dash's way); on a file bash keeps its buffer and seeks back
  after each line (`fflush(stdin)` before each command would do that here). No `sh file`, `sh -c`, `-i`/`-s` or `$0`/`$1`.
- stdio: `setvbuf(NULL)` ignores the size asked for and uses the own 512 bytes (glibc
  allocates that size); no `fseeko`/`ftello` (`long` is 64-bit
  already) or `fgetpos`/`fsetpos`; `fread` copies everything through the 512-byte buffer (glibc
  reads a big request straight into the caller's memory); no `"e"` mode (the kernel's `open` has no `O_CLOEXEC`); `fdopen` cannot check the mode
  against the fd's or set `O_APPEND` for `"a"` (no `F_GETFL`/`F_SETFL`); `BUFSIZ` is 512 (glibc 8192, or the file's `st_blksize`); no stream locking (needed
  with user threads).
  `fgets` copies byte by byte through `fgetc` (could copy `[pos, len)` up to the `'\n'` at once).
- Bochs (win32 GUI) sends Left Ctrl for the ABNT2 `/ ?` key, so `KEY_RO` can only be tested on QEMU.
- No IDT gate uses the IST stacks yet; a double fault on a broken kernel stack still triple-faults.
- `mmap_split_region` drops region remainders smaller than 16 frames.
- `address_space_unmap` (and so a `brk` shrink) frees pages but not emptied page tables (same as
  `page_unmap`); they go with the space.
- No self-test exercises the rollback in `address_space_map` (frame exhaustion midway): it would need
  all RAM; a free-frame count before/after a forced failure would do.
- malloc never returns memory to the kernel (a free block ending at the break could be trimmed with a
  negative `sbrk`); `realloc` never shrinks or grows in place (the freed tail or a free next block
  is not used); first fit walks the whole list (no size classes); no lock (needed with threads).
- The malloc test hard-codes the 32-byte header (`sizeof(block_t)`).
- IRQs on in system calls (D4), but user page faults still run with IRQs off (exception
  gates; short: one page mapped or copied); a user thread's 16 KiB kernel stack now also holds
  a nested IRQ frame in the middle of a call; the `concurrent` test only shakes the locking
  (a rare race can pass it), it proves nothing.
- The fd table has no lock (safe only with one thread per process).
- Pipes: no `O_NONBLOCK`/`pipe2`, no `poll`/`select`, no named FIFOs (`mkfifo`, ext2's FIFO
  inodes). The buffer is a fixed 4096 bytes (Linux: 16 pages, resizable with `F_SETPIPE_SZ`).
  `sys_write` hands the backend 256-byte chunks, so POSIX's `PIPE_BUF` promise holds per chunk
  only: a 1000-byte write can interleave with another writer's at a chunk boundary; and libc
  has no `<limits.h>` with `PIPE_BUF`. Wake-ups are `wake_all` per chunk (every waiter
  retries). A spawned child inherits every unmarked fd, including pipe ends it does not use (it
  must close them, or a reader never sees EOF), unless the parent marks them `FD_CLOEXEC`.
  `fstat`'s times on a pipe are 0.
- `syscall_dispatch` is a switch, two lines per call. A table indexed by number would be
  neater, but the `sys_*` functions take different argument types, and calling them through
  one pointer type is undefined behaviour in C; Linux generates a wrapper per call
  (`SYSCALL_DEFINE`). Worth it if the switch grows unwieldy. `internal.h` carries the shared
  includes for every file of `sys/`, not each file's minimal set.
- No self-test proves memory comes back: compare free frames (and the console file's refs) before
  and after `user_selftest` to catch a missing `process_release` / `file_put`.
- Fault messages print the thread id, not the pid.
- `process_wait(NULL)` returns -1, which is also a valid exit status (should assert).
- `wait` has no `WCONTINUED`; waking every waiter on any child's exit or stop is fine with one
  thread per process.
- Stops: no `SA_NOCLDSTOP`. `pause` returns `EINTR` after a stop and a resume, where Linux keeps
  sleeping: it is not restartable, so that `SA_RESTART` cannot restart it. A stopped process whose
  parent is gone stays stopped, except the shell's own jobs when it leaves. A process already
  asleep in `read` is not checked again if its group moves to the background.
- Shell jobs: no `&`, `bg` or `fg %n`; `fg` takes the last job. No "There are stopped jobs"
  warning at `exit` (bash has one). "killed by signal" names the whole command as typed.
- Process groups: orphaned groups are not handled (Linux sends a stopped one `SIGHUP` and
  `SIGCONT`; matters from C6c). `kill(-1)` is tested only with signal 0: a real signal would end
  the test run. `exec_done` is written without `process_tree_lock`, fine on one CPU.
- Terminal: no `SIGHUP` when a session leader exits, and the rest of its session keeps the
  terminal until a new leader takes it. No `TIOCNOTTY`. Background groups may write. `TIOCSTI` takes each byte as a
  whole character, so UTF-8 through it comes out wrong. Keys typed while a command runs are
  echoed by the console in cooked mode, then drawn again by the line editor at the next prompt
  (bash on Linux does the same).
- `termios`: `VINTR` and the other special characters are stored but the keys are fixed; `VTIME`
  is ignored; `OPOST`, `ONLCR`, `ECHOE`, `ECHOK`, `ECHONL` and `IEXTEN` do nothing, `TOSTOP` does not exist
  (`tty_write` always does its own newline). No line speeds (`cfgetospeed`). On a line,
  other control bytes are dropped (Tab too), where Linux stores them, and `ECHOCTL` does not exist.
  Settings stay when a program dies; the shell puts its startup settings back after each line,
  but a shell killed at its prompt leaves the terminal raw, and the next one saves that as what it
  found. `fg` resumes a job with the shell's settings, not the job's own (shells save them per job). A `^D` byte read in raw mode stays a byte if it was typed on
  a line first: the mode at read time decides. An escape sequence is pushed byte by byte, so a read
  can get half of one, and a full ring drops its tail.
- The screen has no ANSI escape parsing: a program can only move left with `\b`, and the line editor
  relies on our `\b` going up a row from column 0 (Linux terminals stop there). The VGA font is
  CP437, which has no `ã`, `õ`, `Ã`, `Õ`: they show unaccented (a loaded font could fix it).
- Line editor: no Tab completion, Ctrl+A/E/K/W, Ctrl+L or reverse search; edits to a recalled
  history line are lost on the next Up or Down; one cell per character (no wide characters).
- `sys/list.h` and `sys/hashtable.h` live in libc's headers because the kernel uses them: they need
  a home of their own when mlibc replaces our libc (phase D).
- `spawn` and `exec` copy user strings byte by byte; path limit is 64 bytes (`-E2BIG`, POSIX would say
  `ENAMETOOLONG`); programs come from the initrd only; no `posix_spawnp` (`PATH` search).
- Power off works only on Bochs and QEMU (fixed ports); real hardware halts (needs the ACPI FADT).
  A `panic` still halts with `cli; hlt` (Bochs shows a popup), on purpose: the screen stays.
- Bochs reports the shutdown port as `>>PANIC<<` and exits with code 1 (its convention).
- The crash loop guard counts kills in a row, not kills per time (no clock in user space).
- The adoption test's grandchild cannot be waited for: a failure is only its printed `FAIL` line,
  not counted by the runner.
- `stat` times are whole seconds (`tv_nsec` 0); no users (`uid`/`gid` 0, ext2's `i_uid`/`i_gid` ignored);
  `nlink` 1 outside ext2. No `fstatat` (no `*at` calls yet).
- `ls` prints file arguments in argument order, mixed with the directories (real `ls` prints
  files first, then each directory). Its options, several paths and errors are checked by
  hand, like the shell.
- `initrd_readdir` walks the children list from the start for every index, so a whole listing
  is O(n²); a file system could use `offset` as an opaque cursor (ext2: a byte position).
- `getdents` fills at most a page per call; `d_type` is `DT_DIR`/`DT_REG`/`DT_CHR`/`DT_BLK`
  and `DT_LNK` (no FIFOs or sockets yet). The `dirs` test hard-codes the root's layout (`bin`, `dev`, `mnt`, `sbin`, `usr`).
- The self-tests run on `kmain`'s 16 KiB boot stack (`boot.S`), which has no guard page: an
  overflow corrupts the memory below it silently (it happened: `ext2_test_unlink` once had a
  15 KB frame). Thread stacks have one now; running the self-tests in a kernel thread would
  give them one too.
- `user/tests/stdio` checks the fully buffered order through a pipe, but the line-buffered one
  (a terminal's) only by eye: no pseudo-terminal to capture it.
- ext2 (each item becomes work when something needs it):
  - no `link`, so a file has one name (but the
    link count is kept right for when it has more); fifos, sockets and device files on a disk
    cannot be seen or unlinked; an `O_APPEND` file's
    offset is the size read after its write, so another appender's bytes may come before it
    (Linux returns the exact end from inside the write); a failure to free an unlinked file at
    its last put only logs (a leak);
    permissions stored, never checked; `s_mnt_count` is not counted; a not-clean or erroneous volume only warns; the
    halt hook marks the volume clean before the cache sync, and the sync may sleep (a mutex),
    so another process could still write between the two (nothing stops other processes at
    halt yet); a read-only volume is decided at mount only;
  - allocation: a linear first-fit bitmap scan per call (no preallocation or reservation
    windows, so two files growing at once interleave their blocks); `s_r_blocks_count`
    (reserved for root) ignored; only the primary superblock and descriptors are updated; a
    write error after the bitmap bit is set (descriptor or counts) loses that block until
    `e2fsck`; no ordering of metadata writes (consistent only after a sync, ext2's model); a
    new data block is zeroed even when the write fills all of it; `s_r_blocks_count` aside,
    a full disk is filled to its last block (the full-disk test does); truncate frees block by block (one bitmap write and two counter writes each, no
    batching) and walks every entry of a table it enters; inodes are first-fit from the
    parent's group (no Orlov spreading of directories across groups, which matters only on
    multi-group disks);
  - directories: a create walks the directory twice (the name check, then the room search),
    linearly; a new block is only ever added at the end (a hole in a directory is skipped,
    never filled); if writing the new block's record fails, the block stays linked with the
    size unchanged (`e2fsck` mends it); a create whose `ext2_node_get` fails returns the
    error though the file exists; the directory's lock serializes every lookup, listing,
    create and unlink in it; an unlink walks the directory twice too (the name, then the
    removal); a directory never shrinks (emptied blocks stay, holding one unused record);
    `mkdir`'s last step (the parent's `i_links_count`) failing leaves the directory made with
    the parent's count one low (`e2fsck` mends it); rmdir needs the directory's name
    (removing one through a path ending in `/.` is refused by the VFS, as Linux does);
  - one node `lock` for reads and writes: two reads of a file wait for each other (an rwlock
    would let them share);
  - device files, FIFOs and sockets on the disk are not shown or found (no VFS node
    types for them);
  - revision 0 and disks without `FILETYPE` are refused (readdir would have to read each
    inode for its type); blocks over 4 KiB are refused (they would straddle cache buffers);
  - `readdir` counts from the first entry on every call (O(n²) per listing; a byte-offset
    cursor fixes it); `lookup` is a linear scan (the `dir_index` hash trees are ignored);
  - no unmount: a mounted file system stays allocated forever, also after a failed
    `vfs_mount`, and the self-test's overlay mounts leak the same way; one disk is mounted,
    at boot only (no `mount` syscall), always on `/mnt`;
  - `i_flags` (immutable, append-only, compressed, `EXT2_INDEX_FL`) and extended attributes
    are ignored; `s_state` (not cleanly unmounted, errors) is not checked;
  - `volume->lock` covers the whole `ext2_node_get`, including its disk read: lookups of different new
    files wait for each other.
- `process_start` returns -1 instead of an errno on failure.
- In the counter test the counter shares a cache line with the loop's code, so every increment is
  handled as self-modifying code (about 25× slower than with the counter in a separate line).
- The buddy allocator has no self-test; a randomized alloc/free check per zone size would have caught
  the `toggle_bit` truncation immediately.

## Commands

Build (inside the Docker image). Everything lands in `build/x86_64-pc/` (`images/`,
`sysroot/`, `objects/`, `staging/`, `test/`: see `BUILD_RUN.md`); `make clean` deletes that
folder, `make purge` all of `build/`:

```sh
make clean
make all
make print-config
```

Inspect a user program's segments (each `LOAD` page-aligned, no overlaps):

```sh
x86_64-mihos-readelf -l build/x86_64-pc/sysroot/usr/tests/hello
```

The commands below run from the repository root; the images are in
`build/x86_64-pc/images/` (written `images/` here).

`make all` also builds `disk.img` and `part.img` (needs `mke2fs`: rebuild the Docker image once after a
Dockerfile change with `docker build . -t mihos-compiler` from `compilers/cross/`, **not**
`docker-build.bat`: its `robocopy` refreshes the image's sysroot copy, which invalidates the
cache before the GCC build and rebuilds the whole cross-compiler).

Run Bochs (`port_e9_hack: enabled=1` in `.bochsrc` sends the output to its console; the window
closes by itself at `system halted`; `ata0-master: type=cdrom,
path=build/x86_64-pc/images/mihos.iso, status=inserted`; the disk needs `ata0-slave:
type=disk, path=build/x86_64-pc/images/disk.img, mode=volatile`, or the block self-test panics; `volatile` drops the writes at exit, like QEMU's
`-snapshot`, where `flat` would keep them in `disk.img`):

```sh
bochs -q -f .bochsrc
```

Run QEMU (verifies keys Bochs drops; `cpu_breakpoint` is a no-op there). `-debugcon stdio` copies
the output to the terminal; `-no-shutdown` keeps the window after the power off:

```sh
qemu-system-x86_64 -cdrom images/mihos.iso -drive file=images/disk.img,format=raw,if=ide,index=0 -snapshot -m 1024 -no-reboot -no-shutdown -debugcon stdio
qemu-system-x86_64 -cdrom images/mihos.iso -drive file=images/disk.img,format=raw,if=ide,index=0 -snapshot -m 1024 -no-reboot -no-shutdown -d int,cpu_reset -D qemu.log
```

Automatic test run, no window, twice: live (GRUB entry `tests`) and from the disk
(`tests-disk`), about 15 s each. It stops at the first failing run and prints its log; it
exits 0 only if both powered off cleanly with `tests: N passed, 0 failed` and no `FAIL`
line. The logs stay in `build/x86_64-pc/test/run-tests-live.log` and `run-tests-disk.log`;
`TARGET=` picks another target's folder:

```sh
./run-tests.sh
```

Each run writes to fresh copies in `build/x86_64-pc/test/`, `test-disk.img` and
`test-part.img` (the images themselves never change), and after the tests checks
`test-disk.img` and partition 1 of `test-part.img` with `e2fsck -fn` and `dumpe2fs`'s state
in the `mihos-compiler` image: it passes only if both are consistent and the halt left them
clean. `FSCK=auto` (default) skips that, saying so, without Docker or the image; `FSCK=1`
requires it, `FSCK=0` turns it off. The copies of the last run stay for `debugfs` after a
failure.

The same by hand, from the disk (on Windows the paths must be Windows paths; without
`-smbios` the GRUB menu shows, `-snapshot` keeps the images unchanged):

```sh
qemu-system-x86_64 -cdrom images/mihos.iso -drive file=images/disk.img,format=raw,if=ide,index=0 -drive file=images/part.img,format=raw,if=ide,index=1 -snapshot -smbios type=1,product=mihos-entry:tests-disk -m 1024 -no-reboot -display none -debugcon file:run.log
```

Local, intentionally uncommitted: `.bochsrc`, `bx_enh_dbg.ini`.
