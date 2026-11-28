# Roadmap — MadeInHeavenOS

Where the project is going, and the decisions that keep the small steps pointed there. The session
handoff (`SESSION_HANDOFF.md`) says where we are; this file says where we are going and why.

## End goal

A self-hosting, POSIX-shaped desktop OS: own kernel, own system and GUI, third-party software
rebuilt for it. Concretely, in rough order:

- a shell and the usual command-line tools
- a real filesystem on disk (ext2, then ext4)
- compiling C/C++ (and eventually the OS itself) inside MiHOS
- networking
- a framebuffer GUI with windows, written in C++
- modern runtimes: QuickJS first, Node.js as the final boss
- big desktop software ported, not rewritten: Firefox and VSCode (Electron) as the bosses after
  Node, through the Wayland line (see "Graphics")
- installation onto a hard drive, real hardware
- installing software with a package manager, from packages published on GitHub (see "Packages")

## Where the line is

```text
 applications (vim, gcc, quickjs, MiHOS GUI apps)
 ───────────────────────────────────────────── ③ native API: MiHOS toolkit, services, IPC (C++)
 libraries (freetype, SDL, libgui)
 ───────────────────────────────────────────── ② POSIX / ISO C API   ← third-party software connects here
 libc
 ───────────────────────────────────────────── ① syscall ABI         (our own, not Linux's)
 kernel
```

**Line ② with a bit of line ③.** Software is ported by recompiling it against MiHOS's POSIX API, not
by running Linux binaries. The syscall ABI is ours, since only libc ever sees it. The native API (line
③) is where MiHOS has its own identity: services, window server, GUI toolkit.

**The rule:** anything that defines how MiHOS works is ours; anything that just needs to run on it
is borrowed.

| Ours | Borrowed (ported through line ②) |
|---|---|
| kernel: scheduler, memory, VFS, drivers, syscall design | libc (from phase D: mlibc) |
| filesystem drivers (ext2/ext4 is a format, the driver is ours) | GCC, binutils, make |
| `init`, system services | busybox/coreutils, editors |
| shell (ours, and/or a port of dash) | Lua, Python, QuickJS → Node |
| window server (a compositor speaking Wayland), GUI toolkit, native apps (C++): terminal, Task Manager, File Explorer | FreeType, zlib, libpng, SDL, xkbcommon, libwayland-client, later GTK, Mesa, Firefox, Electron |
| installer, boot | GRUB (until an own bootloader) |
| PCI enumeration, disk/USB/network drivers | ACPI tables and AML (uACPI or ACPICA) |
| | a USB host stack, if writing our own isn't worth it (CherryUSB to evaluate first) |

**The kernel stays POSIX-shaped**: small integer fds, `fork`/`exec`, signals, one file namespace,
`mmap`. That keeps the libc layer thin. It does not mean copying Linux's quirks.

## Kernel shape

**A modular monolith, with user-mode services where they pay off** (decided after phase A,
revisiting the microkernel question once user space existed).

- **In the kernel:** what many processes share, what needs IRQs or DMA, what is needed to boot:
  the scheduler, memory, VFS, file systems, disk/USB/network drivers. Drivers stay behind narrow
  interfaces (`block_device_ops`, the VFS node ops), the same shape a driver protocol would have.
- **In user mode:** line ③'s services (window server, input, audio), and policy rather than
  mechanism (device naming, configuration), the way Linux leaves printers, scanners, Mesa and
  FUSE to user space.
- **A user-mode driver experiment** once phase C has IPC: a small device (serial port or
  keyboard) driven from ring 3. The kernel hands over the device's I/O ports (the TSS I/O
  permission bitmap: `in`/`out` work in ring 3, no syscall), maps its MMIO registers into the
  driver, and delivers its IRQ as a message; only that hand-over and the IRQ wake-up cost a
  syscall. Microkernel mechanics, learned without betting POSIX on them.
- **Why not a microkernel:** POSIX (`fork`, signals, file `mmap`, shared fds) spans several
  servers there, which managarm and Redox spend years on and Fuchsia gave up on; and phase B
  (ATA, partitions, cache, ext2, VFS, devfs) would be rewritten as servers. The cost of a
  microkernel is the IPC hops between components (app → VFS → ext2 → driver), not the drivers
  touching hardware.

## Graphics: our compositor, Wayland's language

Decided 2026-11-27, before phase F. **The window server is ours, and the protocol it speaks
is Wayland**, a freedesktop.org standard: XML files describing messages between apps (clients)
and the compositor (server) over a Unix socket. Wayland is to the GUI what POSIX is to line ②
and ext2 to the disk: a standard we implement with our own design underneath. GTK, Qt, SDL,
Firefox and Chromium (Electron) already speak it, so they need no new display backend.

**How it works:** each app draws its window into its own buffer in shared memory and tells the
compositor which rectangle changed; the compositor stacks every window on the screen with the
cursor and decorations. Input goes the other way: the kernel hands mouse and keyboard events to
the compositor, which sends them to the window under the cursor or with focus. Everything above
the kernel is user space (as `startx` starts the X server, an ordinary process, on Linux).

**What the kernel provides, all POSIX:** the framebuffer as a device a program can `mmap` (from
the Multiboot2 framebuffer tag), mouse and keyboard events (PS/2 first, USB HID on real
hardware), Unix domain sockets with fd passing (`SCM_RIGHTS`), shared memory a process can hand
to another as an fd (`shm_open`; `memfd` as mlibc's name for the same), and `poll`. None of it
needs a NIC, so phase F does not wait for phase E.

**What is not needed:** Linux's GPU buffer sharing (DRM/KMS, GBM, dmabuf) is optional; Wayland's
baseline is `wl_shm` (CPU-drawn shared memory), which every compositor supports. libinput and
evdev are how Linux compositors read input; ours reads it the way we design. The compositor's
side of the protocol may be our own code (the wire format is small: object id, opcode, length,
arguments) rather than `libwayland-server`; apps keep the standard `libwayland-client`.

**Linux-only APIs at line ②** (`epoll`, `eventfd`, `memfd`), which big software uses everywhere:
offered by name in mlibc, built on syscalls of our own design (FreeBSD does the same with
`epoll-shim` over `kqueue`). Line ① stays ours. `/proc` is a file-layout API: ours may differ,
at the cost of patching the few ported tools that read it (`ps`, `top`); the Task Manager is ours.

**Order inside phase F:** a throwaway pixel test in the kernel (the Multiboot2 framebuffer, a
second GRUB entry, the text console kept) → the kernel pieces above → our compositor and one
test client → our toolkit with FreeType → native apps (terminal, Task Manager, File Explorer;
later a GUI installer) → ports (SDL, then the GTK stack and Mesa's software renderer). Firefox and
VSCode come last: they also need networking (E), Node (VSCode), and dynamic linking (shared
libraries, `dlopen`), which no phase lists yet.

## The libc plan

1. **Phases A–C: our own libc.** The point is to learn how stdio, `malloc` and process startup work.
   It grows with each phase (stdio and `malloc` now, files in B, the process model in C).
   It ends with phase C's own needs: a clock and the time functions, files in stdio. A full
   `<math.h>`, exact float printing and parsing and locales are not worth writing ourselves:
   they wait for mlibc. So Lua is not our libc's graduation test but mlibc's first port
   (decided at C7).
2. **Start of phase D: switch to mlibc**, a portable libc made for hobby OSes. We write its *sysdeps*
   (`sys_open`, `sys_read`, `sys_vm_map`, … on top of our syscalls; our numbering stays). This is
   also a **toolchain milestone**: GCC's `x86_64-mihos` target is rebuilt against mlibc and gains
   **libstdc++**.
3. **Triggers for the switch**, whichever comes first: needing libstdc++; self-hosting GCC; ports
   failing on whole categories (locales, `wchar_t`, `regex`, `iconv`, full `printf`); user-space
   pthreads.
4. **What stays ours:** `libk.a` (the kernel never uses mlibc), the sysdeps layer, and everything
   learned. Never run two libcs in user space at once: the switch is a clean cut.

**Keep the switch cheap, starting now:** thin syscall wrappers (logic in the kernel); POSIX-correct
public headers, types and signatures (`off_t` 64-bit, `mode_t`, `pid_t`, `ssize_t`); `FILE` opaque;
user programs never use `__` internals; the uapi headers stay the documented kernel ABI.

**C++ before the switch:** freestanding C++ (`-fno-exceptions -fno-rtti`, own containers, `operator
new` on our `malloc`, `.init_array` in `crt0`), the way SerenityOS's `AK` started. Wanting `std::`
badly is a reason to move the switch earlier.

## Phases

| Phase | Capability | Main pieces | Unlocks |
|---|---|---|---|
| **A** | Programs that do things | libc stdio + `malloc`/`brk`, more stack pages, spawn/exec + wait, `argv`/`envp` | `init` and a first shell with builtins |
| **B** | Files | VFS (inodes, path lookup, mounts), **initramfs** (tar from GRUB), `/dev`, block driver (AHCI or virtio-blk), GPT, **ext2 → ext4** | programs by path, persistent storage |
| **C** | POSIX process model | `fork` (copy-on-write), `execve`, `waitpid`, signals, pipes, `dup2`, ~~`chdir`~~ (done early, with `getcwd` and the shell's `cd`), TTY/termios (raw mode), process groups | real shells (dash), busybox, editors; a clock and time; files in stdio |
| **D** | Porting platform | **mlibc + toolchain rebuild (libstdc++)**, `mmap`/`mprotect`, pthreads + futex, TLS, clocks, SMP | **Lua** (the first port, `ports/lua/`), **self-hosting** GCC/binutils/make, Python, QuickJS |
| **E** | Network | NIC driver (virtio-net/e1000), TCP/IP (own or lwIP), sockets, `poll` | networked software; with D, Node.js |
| **F** | Graphics | framebuffer (Multiboot2 tag) as an `mmap`-able device, mouse, Unix sockets with fd passing, shared memory, `poll`; our compositor speaking Wayland (C++), FreeType, our GUI toolkit; terminal, Task Manager, File Explorer | windows, native GUI apps, ported Wayland apps (SDL, GTK); with D, E and dynamic linking, Firefox and VSCode |
| **G** | Real installation | installer (command line first, the whole installer loaded by GRUB into memory from a USB stick; a GUI one after F), bootloader on disk, UEFI | MiHOS on real hardware |

Sizing: A–C is the classic hobby-OS arc. D (self-hosting) is the big milestone. Node.js needs D and E
together (C++17 libstdc++, pthreads, executable `mmap` for V8's JIT, signals, sockets, libuv).

## Packages (end goal)

Installing software the way `apt install` does, with no server of our own: a package repository
is only static files, and GitHub hosts those for free (Homebrew keeps its built packages there too).
Designed now so each stage reuses the previous one's format and nothing is thrown away.

**How apt does it:** `sources.list` names repositories (plain web folders). `apt update` fetches
the index (`Packages.gz`: name, version, dependencies, size, sha256 per package) and `InRelease`,
which holds the index's hash signed with Debian's key (shipped with apt). `apt install` resolves
dependencies, downloads each `.deb`, checks its sha256 against the index, unpacks `data.tar` into
`/` and keeps `control.tar` (metadata, scripts), and records every file it installed
(`/var/lib/dpkg/info/<name>.list`) so `apt remove` knows what to delete. The trust is a chain:
key → signed index → hash of each package, so any mirror is safe.

**MiHOS's version:**

| apt | MiHOS |
|---|---|
| Debian's build servers | GitHub Actions (free for public repositories), building inside the `mihos-compiler` image |
| source packages, build recipes | a `mihos/ports` repository (a GitHub organization, free): one recipe per port, `ports/<name>/` grown up |
| `.deb` | a release asset: `<name>-<version>-<revision>-x86_64.tar.gz`, the files plus a small manifest |
| `Packages.gz` + `InRelease` | `index.json` (name, version, dependencies, size, sha256, URL), signed with an ed25519 key (minisign style, simpler than GPG); on GitHub Pages or as a release asset |
| `apt` / `dpkg` | `pkg` (FreeBSD's name): `pkg update`, `pkg install`, `pkg remove`; installed file lists in `/var/lib/pkg/` |

GPL software: the published recipe plus a link to the pinned source tarball provide the source.

**Needed first:** a clock (C7a: TLS refuses a certificate unless "now" is inside its dates); the
network (phase E: a NIC driver, TCP/IP, DNS); TLS, since GitHub is HTTPS only (ported: BearSSL or
mbedTLS, plus root certificates); a stable ABI, so a package built today runs after the next
kernel (phase D's switch to mlibc and frozen syscall numbers).

**Stages:**

1. **Offline, with the first port (Lua, at D):** `ports/lua/` fetches a pinned tarball, checks
   its sha256, builds a package tarball in the format above, and the image build installs it.
2. **Published:** the recipes move to `mihos/ports`; GitHub Actions builds and signs the packages
   and the index.
3. **Online (after E and TLS):** `pkg` downloads the same tarballs over HTTPS.

### Debt that blocks later phases

| Debt | Needed by |
|---|---|
| ~~fixed 64 KiB user stack, no growth~~ (done: grows on demand, up to 8 MiB) | C |
| ~~syscalls run with IRQs off~~ (done: D4) | D (latency; disk waits already sleep, since IRQ-driven ATA) |
| 1 GiB direct-map limit | B / D (caches, large programs) |
| ~~NX off~~ (done: D3) | D (`mprotect`, JITs) |
| single CPU scheduler design | D (SMP) |
| VGA text console | F |

## Hardware targets

**Rule of thumb: the hardware in the development PC** (an Intel 600/700-series chipset). Older
hardware only where QEMU makes it free (the IDE/ATA driver).

| Device | How the OS reaches it | Order |
|---|---|---|
| PCI(e) enumeration | config space: ports `0xCF8`/`0xCFC`, then ECAM (address from the ACPI `MCFG` table); vendor/device/class IDs, BARs, bus mastering, MSI/MSI-X | **first**: every modern device below is found through it |
| NVMe SSD (the PC's disk: PCIe ×4 in an M.2 slot) | MMIO registers, submission/completion queues in RAM, a doorbell write per batch | 2 (or AHCI first) |
| SATA disks | AHCI (MMIO) | 2 |
| USB | **one xHCI controller** covers every port and speed (UHCI/OHCI/EHCI are absent on modern PCs; USB-C is a connector). Then enumeration, hubs, HID and mass storage classes | 3; until then the firmware's PS/2 emulation covers USB keyboards |
| Wired network | per chip (Intel/Realtek) | phase E |
| GPU | **the UEFI/Multiboot2 framebuffer** (a pixel buffer, no GPU driver); acceleration much later, Intel first (documented), NVIDIA not realistic | phase F; to be discussed then |
| Wi-Fi | per chip, binary firmware, 802.11 | not planned |

A custom CPU (bare metal) has none of these: its own simple devices (UART, timer, interrupt
controller), plus **virtio** devices if a QEMU model exists (virtio does not depend on the
architecture). That target relies on the arch contract staying narrow.

## Repository layout target

```text
kernel/                   # the kernel (uapi headers in kernel/include/uapi/mihos/)
libk/                     # libk.a, the kernel's C library (user space is on mlibc since D10d)
mlibc/                    # the mlibc fork (submodule): user space's libc, our sysdeps in sysdeps/mihos
user/
├── lib/                  # own user-space libraries (C++ later): libcore, libipc, libgui
├── sbin/init/            # PID 1
├── bin/                  # own utilities: sh, echo, cat, ls …
├── services/             # daemons: window server, …
├── apps/                 # GUI applications (phase F)
└── tests/                # user-mode test programs, run and checked by exit status
ports/                    # third-party software: build scripts + patches, never vendored sources
grub/                     # bootloader config and ISO
docs/                     # handoff, roadmap
```

- The directory decides the install path: `user/bin/echo` → `/bin/echo`, `user/sbin/init` →
  `/sbin/init`. From phase B the initramfs is built from the sysroot, so build tree, sysroot and the
  running system match, and programs lose the `.elf` suffix.
- `ports/<name>/` downloads a pinned upstream version, applies MiHOS patches, builds with the cross
  toolchain into the sysroot (like SerenityOS `Ports/` or managarm's `xbstrap`).
- `user/Makefile` discovers program directories under `bin/`, `sbin/`, `tests/`, … instead of a fixed
  list, and installs by category.

## Near-term order

1. ~~Finish and commit stdio (fix `fwrite`/`fputs` return values, run the ordering test).~~ Done.
2. ~~`brk` syscall + `malloc`/`free` in libc; more user stack pages.~~ Done.
3. ~~Restructure `user/` as above; `hello` → `user/tests/hello`, the temporary stdio/brk/malloc
   tests → libc programs in `user/tests/`.~~ Done; the `user_program.S` kernel self-tests too
   (all but the ring-3 loop), after W6.
4. ~~stdio input (`fgets`, `getchar`; flush line-buffered output before reading).~~ Done.
5. ~~Spawn + wait syscalls, `argv`/`envp` on the initial stack~~ (done; `exec` comes with `fork` in
   phase C); ~~`/sbin/init` in user space~~ (done: pid 1, runs the test runner) ~~starts a first
   `sh` with builtins~~ (done: `/bin/sh` with `exit`/`help`/`history` and `PATH` search; init
   restarts it with `respawn` and halts through `reboot` with `once`). Shell extras done: quotes, `$?`/`$NAME`, `!!`/`!n`.
6. ~~Freestanding C++ runtime~~ (done: constructors and destructors, `atexit`, `operator new`).
   **Phase A complete.**
7. Phase B: ~~initramfs~~ (done: one ustar `initrd.tar`, programs without `.elf`) + VFS (step (a)
   done: nodes, path lookup, the initrd mounted as `/`; step (b) done: `open`/`read`/`lseek`;
   step (c) done: `getdents`, libc `opendir`/`readdir`, `ls`, a test runner that lists its tests;
   step (d) done: `stat`/`fstat`; `/dev` done: mounts, devfs, `/dev/null`, `/dev/zero`,
   `/dev/console`, `ioctl`; disks in progress: the block layer, an ATA PIO driver, block
   devices in `/dev`, the block cache and read-only ext2 on `/mnt` done; writing in progress
   (W1, sector writes and flushes, W2, write-back in the cache, W3, a writable `/dev/hda`,
   and W4, ext2 overwriting file data, done; ext2 allocation: inode write-back, the block
   allocator, growing files and `s_state` done, checked by e2fsck; namespace: truncate, the
   inode allocator, creating and deleting files, `O_APPEND`, `mkdir`/`rmdir` and a full-disk
   test done: **ext2 writing is complete**; the test suite reviewed after it; IRQ-driven ATA
   and MBR partitions done; the root on the disk done: `root=` on the kernel command line,
   a pre-installed ext2 on a partition, the initrd as the live system, the tests run in both
   boots; the installer is phase G). An intermission after it: a current directory per
   process, `chdir`/`getcwd` and the shell's `cd`/`pwd` (done).
8. ~~Phase C (the process model)~~ (done). Order: C1 `dup`/`dup2`, pipes and the shell's `|` (done), C2 `fork` as a plain copy (done), C3
   `execve` (done, the shell runs on `fork` + `execvp`), C4 copy-on-write and stack growth (done), C5 signals (done), C6 terminal control (process
   groups, the foreground group, stop signals, termios and the shell's line editing done; vector registers saved), C7 time (C7a, done: the RTC, a
   wall and a monotonic clock, `clock_gettime`/`nanosleep`, ext2 timestamps, libc's time
   functions, `clock`) and files in stdio (C7b, done: `fopen` and its family, `fread`/`fseek`,
   `setvbuf`; `setjmp` left to mlibc). Lua moved to phase D as mlibc's first port.
   **Phase C complete.**
9. Phase D's kernel prerequisites, before phase B's hardware path (chosen 2026-11-11: the
   porting platform first, real disks after; QEMU's ATA disks serve until then). Order: ~~D1
   `mmap`/`munmap`~~ (done: anonymous memory, a list of regions per address space, pages mapped as
   touched), ~~D2 `mprotect`~~ (done), ~~D3 NX on~~ (done: pages not executable unless asked), ~~D4
   system calls with IRQs on~~ (done); then what mlibc needs first (decided 2026-11-14): ~~D5
   TLS~~ (done: a thread pointer per thread: mlibc's startup sets one even with one thread), ~~D6 a
   futex~~ (done: mlibc's internal locks call it); then (decided 2026-11-14, after reading mlibc):
   ~~D7 the kernel ABI on Linux's values~~ (done) where programs see the numbers (mlibc reuses
   `abis/linux`: `getdents` records with `d_off`, Linux's tty ioctl numbers, `SA_*` flags and
   a 64-bit signal set with bit n-1 for signal n, Linux's `dev_t` encoding); ~~D8 the toolchain
   on GCC 13 or newer~~ (done: GCC 16.2.0 and binutils 2.47; mlibc is C++23 and refuses
   older GCC); ~~D9 mlibc's sysdeps in the
   `MiH-Operating-System/mlibc` fork~~ (done: the 16 required (exit, futex,
   open/read/write/seek/close, a clock, log/panic, anonymous memory, `mmap`/`munmap`, the
   thread pointer) plus isatty and dup2, a static `libc.a`, a hello world on MiHOS);
   D10 the switch: user programs on mlibc, libstdc++, then Lua through `ports/lua/`, busybox
   for the commands (`mkdir`, `rm`, `cp` …).
   Threads (`clone`, pthreads) when a port needs them (Python, Node.js; not Lua, GCC or
   make); SMP last, maybe after the hardware path: programs gain only speed from it.
10. Phase B's hardware path: PCI enumeration, then AHCI/NVMe; GPT.

Steps in `SESSION_HANDOFF.md`.

## Reference projects

SerenityOS (C++, own everything, `Ports/`), Sortix (own POSIX libc, self-hosting), managarm + mlibc
(POSIX on a microkernel, `xbstrap`), ToaruOS (own compositor and GUI), Lyre / Astral / Ironclad
(mlibc users), Redox (Rust, relibc), Haiku (native API + POSIX).
