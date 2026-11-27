#include <driver/console.h>
#include <driver/input.h>
#include <driver/tty.h>
#include <driver/screen.h>
#include <fs/vfs.h>
#include <fs/devfs.h>
#include <sched/thread.h>
#include <sched/wait.h>
#include <sched/spinlock.h>
#include <sched/process.h>
#include <sched/scheduler.h>
#include <sched/sync.h>
#include <sched/signal.h>
#include <mihos/stat.h>
#include <mihos/fcntl.h>
#include <mihos/ioctl.h>
#include <mihos/termios.h>
#include <mihos/errno.h>
#include <mihos/signal.h>
#include <stdbool.h>
#include <panic.h>

#define CONSOLE_MAJOR 5
#define CONSOLE_MINOR 1

#define CONSOLE_BUFFER_SIZE 1024
_Static_assert((CONSOLE_BUFFER_SIZE & (CONSOLE_BUFFER_SIZE - 1)) == 0, "CONSOLE_BUFFER_SIZE must be a power of two");

#define CTRL(c) ((c) & 0x1F)

static char buffer[CONSOLE_BUFFER_SIZE];

// read_index and write_index are shared with readers: console_lock.
// edit_index and [write, edit) belong to whoever holds input_lock.
static unsigned int read_index;
static unsigned int write_index;
static unsigned int edit_index;

static wait_queue_t readers;

// Taken by the console thread for each key and by the ioctls: TIOCSTI types from a system call
static mutex_t input_lock;

// Protected by input_lock
static uint32_t console_session;    // the session that owns the terminal, 0 for nobody
static uint32_t console_foreground; // the group keyboard signals reach, 0 for nobody

// Written with input_lock and console_lock both held, so reading needs either one
static struct termios settings = {
    .c_iflag = ICRNL,
    .c_oflag = OPOST | ONLCR,
    .c_cflag = CS8 | CREAD,
    .c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN,
    .c_cc = {
        [VINTR] = CTRL('C'),
        [VQUIT] = CTRL('\\'),
        [VERASE] = 0x7F,
        [VKILL] = CTRL('U'),
        [VEOF] = CTRL('D'),
        [VMIN] = 1,
        [VSUSP] = CTRL('Z'),
    },
};

static const keymap_t *keymap;
static bool down[KEY_COUNT];
static bool caps_lock;
static bool num_lock = true;
static uint32_t pending_accent;

// What a terminal sends for the keys with no character. Only in raw mode: a line
// being typed has no use for them, and Linux's ^[[A on screen helps nobody
static const char *const key_sequences[KEY_COUNT] = {
    [KEY_UP] = "\x1b[A",
    [KEY_DOWN] = "\x1b[B",
    [KEY_RIGHT] = "\x1b[C",
    [KEY_LEFT] = "\x1b[D",
    [KEY_HOME] = "\x1b[H",
    [KEY_END] = "\x1b[F",
    [KEY_DELETE] = "\x1b[3~",
};

static spinlock_t console_lock = SPINLOCK_INIT;
static file_t *console;

/**
 * Encode a code point as UTF-8.
 *
 * @return Number of bytes written to out.
 */
static size_t utf8_encode(uint32_t c, char out[4])
{
    if (c < 0x80)
    {
        out[0] = c;
        return 1;
    }

    if (c < 0x800)
    {
        out[0] = 0xC0 | (c >> 6);
        out[1] = 0x80 | (c & 0x3F);
        return 2;
    }

    if (c < 0x10000)
    {
        out[0] = 0xE0 | (c >> 12);
        out[1] = 0x80 | ((c >> 6) & 0x3F);
        out[2] = 0x80 | (c & 0x3F);
        return 3;
    }

    out[0] = 0xF0 | (c >> 18);
    out[1] = 0x80 | ((c >> 12) & 0x3F);
    out[2] = 0x80 | ((c >> 6) & 0x3F);
    out[3] = 0x80 | (c & 0x3F);
    return 4;
}

/**
 * Append bytes to the line being edited, all or nothing so a character is never split.
 *
 * Ordinary input leaves one byte free, so a '\n' or EOF can always end the
 * line; otherwise a full buffer would never commit and readers would wait forever.
 */
static bool console_store(const char *bytes, size_t n, bool ends_line)
{
    guard(spinlock, &console_lock);
    size_t used = edit_index - read_index;
    size_t limit = ends_line ? CONSOLE_BUFFER_SIZE : CONSOLE_BUFFER_SIZE - 1;
    bool fits = used + n <= limit;

    if (fits)
        for (size_t i = 0; i < n; i++)
            buffer[edit_index++ % CONSOLE_BUFFER_SIZE] = bytes[i];

    return fits;
}

/**
 * Hand the edited line to readers.
 */
static void console_commit(void)
{
    guard(spinlock, &console_lock);
    write_index = edit_index;
    wait_queue_wake_all(&readers);
}

/**
 * @brief Echo the given bytes to the console if ECHO is enabled.
 *
 * @param bytes The bytes to echo.
 * @param n The number of bytes to echo.
 */
static void console_echo(const char *bytes, size_t n)
{
    if (settings.c_lflag & ECHO)
        tty_write(bytes, n);
}

/**
 * Erase the last character of the line being edited.
 *
 * @return false if the line was already empty.
 */
static bool console_erase(void)
{
    if (edit_index == write_index)
        return false;

    do
        edit_index--;
    while (edit_index != write_index && ((unsigned char)buffer[edit_index % CONSOLE_BUFFER_SIZE] & 0xC0) == 0x80);

    console_echo("\b \b", 3);
    return true;
}

/**
 * Send a signal to the foreground group and drop all input waiting (Linux too,
 * unless NOFLSH is set): what was typed for a program that is ending must not
 * reach the next one.
 *
 * @param signal The signal.
 */
static void console_signal(int signal)
{
    scoped_guard(spinlock, &console_lock)
    {
        edit_index = write_index;
        read_index = write_index;
    }

    if (console_foreground != 0)
        process_signal_group(console_foreground, signal);
}

/**
 * Hand a byte to readers right away: no line, and nothing is a key with a meaning.
 *
 * @param codepoint The Unicode code point received from the keyboard.
 */
static void console_input_raw(uint32_t codepoint)
{
    char bytes[4];
    size_t n = utf8_encode(codepoint, bytes);

    if (!console_store(bytes, n, true))
        return;

    if (codepoint == '\n' || (codepoint >= 0x20 && codepoint != 0x7F))
        console_echo(bytes, n);

    console_commit();
}

/**
 * Handle a code point input from the keyboard.
 *
 * @param codepoint The Unicode code point received from the keyboard.
 */
static void console_input(uint32_t codepoint)
{
    char bytes[4];

    if (codepoint == '\r' && (settings.c_iflag & ICRNL))
        codepoint = '\n';

    if (settings.c_lflag & ISIG)
    {
        switch (codepoint)
        {
        case CTRL('C'):
            console_echo("^C\n", 3);
            console_signal(SIGINT);
            return;
        case CTRL('\\'):
            console_echo("^\\\n", 3);
            console_signal(SIGQUIT);
            return;
        case CTRL('Z'):
            console_echo("^Z\n", 3);
            console_signal(SIGTSTP);
            return;
        }
    }

    if (!(settings.c_lflag & ICANON))
    {
        console_input_raw(codepoint);
        return;
    }

    switch (codepoint)
    {
    case '\b':
    case 0x7F:
        console_erase();
        return;
    case CTRL('U'):
        while (console_erase())
            ;
        return;
    case '\n':
        if (console_store("\n", 1, true))
        {
            console_echo("\n", 1);
            console_commit();
        }
        return;
    case CTRL('D'):
        bytes[0] = CTRL('D');
        if (console_store(bytes, 1, true))
            console_commit();
        return;
    }

    if (codepoint < 0x20)
        return;

    size_t n = utf8_encode(codepoint, bytes);

    if (console_store(bytes, n, false))
        console_echo(bytes, n);
}

/**
 * Get the current state of modifier keys.
 *
 * @return A bitmask representing the active modifier keys.
 */
static unsigned int console_modifiers(void)
{
    unsigned int modifiers = 0;

    if (down[KEY_LEFT_SHIFT] || down[KEY_RIGHT_SHIFT])
        modifiers |= KEYMAP_SHIFT;
    if (down[KEY_RIGHT_ALT])
        modifiers |= KEYMAP_ALTGR;
    if (caps_lock)
        modifiers |= KEYMAP_CAPS_LOCK;
    if (num_lock)
        modifiers |= KEYMAP_NUM_LOCK;

    return modifiers;
}

/**
 * Handle a key event from the input system.
 *
 * @param event The input event representing the key action.
 */
static void console_key(input_event_t event)
{
    if (event.key <= KEY_NONE || event.key >= KEY_COUNT)
        return;

    bool repeat = event.pressed && down[event.key];
    down[event.key] = event.pressed;

    if (!event.pressed)
        return;

    if (!repeat && event.key == KEY_CAPS_LOCK)
        caps_lock = !caps_lock;
    if (!repeat && event.key == KEY_NUM_LOCK)
        num_lock = !num_lock;

    const char *sequence = key_sequences[event.key];

    if (sequence != NULL)
    {
        if (!(settings.c_lflag & ICANON))
            for (; *sequence != '\0'; sequence++)
                console_input(*sequence);
        return;
    }

    uint32_t c = keymap_translate(keymap, event.key, console_modifiers());
    if (c == 0)
        return;

    // The bytes a terminal sends for these keys. ICRNL makes Enter a newline again
    if (c == '\n')
        c = '\r';
    else if (c == '\b')
        c = 0x7F;

    if (c & KEYMAP_DEAD)
    {
        uint32_t accent = c & ~KEYMAP_DEAD;

        if (pending_accent != 0)
        {
            uint32_t previous = pending_accent;
            pending_accent = 0;
            console_input(previous);

            if (previous == accent)
                return;
        }

        pending_accent = accent;
        return;
    }

    // Before composing, so Ctrl+C with a pending accent still cancels
    if ((down[KEY_LEFT_CTRL] || down[KEY_RIGHT_CTRL]) && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\\'))
        c = CTRL(c);

    if (pending_accent != 0)
    {
        uint32_t accent = pending_accent;
        pending_accent = 0;

        if (c == ' ')
            c = accent;
        else if (c >= 0x20 && c != 0x7F)
        {
            uint32_t composed = keymap_compose(accent, c);

            if (composed != 0)
                c = composed;
            else
                console_input(accent);
        }
    }

    console_input(c);
}

/**
 * The main console thread that continuously processes input events.
 *
 * @param arg Unused argument.
 */
static void console_thread(void *arg)
{
    (void)arg;

    for (;;)
    {
        input_event_t event = input_get_event();

        guard(mutex, &input_lock);
        console_key(event);
    }
}

/**
 * Check if a process is in the background and should receive a signal.
 *
 * @param p The process to check.
 * @param signal The signal to potentially send.
 * @return 0 if the process is not in the background, or a negative error code if it is.
 */
static long console_background_check(process_t *p, int signal)
{
    if (p == NULL)
        return 0;

    uint32_t session = (uint32_t)process_session_get(p, 0);
    uint32_t group = (uint32_t)process_group_get(p, 0);

    if (session != console_session || group == console_foreground)
        return 0;

    // Nobody would resume a read that refuses the signal. A shell taking the terminal back may
    if (signal_refused(scheduler_current(), signal))
        return signal == SIGTTIN ? -EIO : 0;

    process_signal_group(group, signal);
    return -EINTR;
}

/**
 * Read function for the console device file.
 *
 * @param file The file representing the console device.
 * @param buf The buffer to store the read data.
 * @param n The number of bytes to read.
 * @return The number of bytes read, or a negative error code on failure.
 */
static long console_file_read(file_t *file, char *buf, size_t n)
{
    (void)file;

    scoped_guard(mutex, &input_lock)
    {
        long allowed = console_background_check(scheduler_current()->process, SIGTTIN);
        if (allowed < 0)
            return allowed;
    }

    return console_read(buf, n);
}

/**
 * Write function for the console device file.
 *
 * @param file The file representing the console device.
 * @param buf The buffer containing the data to write.
 * @param n The number of bytes to write.
 * @return The number of bytes written, or a negative error code on failure.
 */
static long console_file_write(file_t *file, const char *buf, size_t n)
{
    (void)file;
    return (long)console_write(buf, n);
}

/**
 * Attempt to take control of the console session for the given process.
 *
 * @param p The process attempting to take the console session.
 * @return 0 on success, or a negative error code on failure.
 */
static long console_session_take(process_t *p)
{
    uint32_t session = (uint32_t)process_session_get(p, 0);

    if (session != p->pid)
        return -EPERM;

    if (console_session == session)
        return 0;

    if (console_session != 0 && process_session_leader_alive(console_session))
        return -EPERM;

    console_session = session;
    console_foreground = (uint32_t)process_group_get(p, 0);
    return 0;
}

/**
 * Set the foreground process group for the console session.
 *
 * @param p The process attempting to set the foreground group.
 * @param group The process group ID to set as the foreground.
 * @return 0 on success, or a negative error code on failure.
 */
static long console_foreground_set(process_t *p, int32_t group)
{
    uint32_t session = (uint32_t)process_session_get(p, 0);

    if (session != console_session)
        return -ENOTTY;

    long allowed = console_background_check(p, SIGTTOU);
    if (allowed < 0)
        return allowed;

    if (group <= 0)
        return -EINVAL;

    if (!process_group_in_session((uint32_t)group, session))
        return -EPERM;

    console_foreground = (uint32_t)group;
    return 0;
}

/**
 * Set the terminal settings for the console.
 *
 * @param p The process attempting to set the terminal settings.
 * @param wanted The desired terminal settings.
 * @param flush Whether to flush the input buffer.
 * @return 0 on success, or a negative error code on failure.
 */
static long console_settings_set(process_t *p, const struct termios *wanted, bool flush)
{
    long allowed = console_background_check(p, SIGTTOU);
    if (allowed < 0)
        return allowed;

    guard(spinlock, &console_lock);

    bool leaves_canonical = (settings.c_lflag & ICANON) && !(wanted->c_lflag & ICANON);
    settings = *wanted;

    if (flush)
    {
        edit_index = write_index;
        read_index = write_index;
    }
    else if (leaves_canonical)
    {
        // Nothing would ever end the line being typed: it is input like any other now
        write_index = edit_index;
    }

    // A sleeping read may have enough now, whatever changed
    wait_queue_wake_all(&readers);
    return 0;
}

/**
 * Handles ioctl requests for the console device.
 *
 * @param file The file representing the console device.
 * @param request The ioctl request code.
 * @param arg The argument for the ioctl request.
 * @return 0 on success, or a negative error code on failure.
 */
static long console_file_ioctl(file_t *file, unsigned long request, void *arg)
{
    (void)file;

    process_t *p = scheduler_current()->process;
    uint32_t session = (uint32_t)process_session_get(p, 0);

    guard(mutex, &input_lock);

    switch (request)
    {
    case MIHOS_TIOCGWINSZ:
    {
        struct mihos_winsize *ws = (struct mihos_winsize *)arg;
        if (ws != NULL)
        {
            ws->ws_row = SCREEN_HEIGHT;
            ws->ws_col = SCREEN_WIDTH;
        }
        return 0;
    }
    case MIHOS_TIOCSCTTY:
        return console_session_take(p);
    case MIHOS_TIOCGPGRP:
        if (session != console_session)
            return -ENOTTY;
        *(int32_t *)arg = (int32_t)console_foreground;
        return 0;
    case MIHOS_TIOCSPGRP:
        return console_foreground_set(p, *(int32_t *)arg);
    case MIHOS_TIOCSTI:
        if (session != console_session)
            return -EPERM;
        console_input(*(unsigned char *)arg);
        return 0;
    case MIHOS_TCGETS:
        *(struct termios *)arg = settings;
        return 0;
    case MIHOS_TCSETS:
    case MIHOS_TCSETSW: // written output never waits in a queue here
        return console_settings_set(p, arg, false);
    case MIHOS_TCSETSF:
        return console_settings_set(p, arg, true);
    default:
        return -ENOTTY;
    }
}

static const file_ops_t console_file_ops = {
    .read = console_file_read,
    .write = console_file_write,
    .ioctl = console_file_ioctl,
    .release = NULL,
};

void console_init(const keymap_t *map)
{
    if (devfs_register("console", 0600, MIHOS_MKDEV(CONSOLE_MAJOR, CONSOLE_MINOR), &console_file_ops) != 0)
        panic("console: failed to register the console device\n");

    keymap = map;
    wait_queue_init(&readers);
    mutex_init(&input_lock);

    if (thread_create(console_thread, NULL) == NULL)
        panic("console: failed to create the console thread\n");
}

void console_open(void)
{
    file_t *c;
    if (vfs_open("/dev/console", O_RDWR, 0, &c) != 0)
        panic("console: failed to open the console file\n");

    console = c;
}

void console_set_keymap(const keymap_t *map)
{
    keymap = map;
}

/**
 * Returns the minimum number of bytes that can be read from the console.
 * In canonical mode, this is always 1.
 * In non-canonical mode, this is the lesser of the requested number of bytes and VMIN.
 */
static size_t console_read_minimum(size_t n)
{
    if (settings.c_lflag & ICANON)
        return 1;

    return n < settings.c_cc[VMIN] ? n : settings.c_cc[VMIN];
}

long console_read(char *buf, size_t n)
{
    size_t count = 0;

    if (n == 0)
        return 0;

    guard(spinlock, &console_lock);

    // Asked again on each wake-up: the settings can change during the sleep
    while (write_index - read_index < console_read_minimum(n))
    {
        int interrupted = wait_queue_sleep_interruptible(&readers, &console_lock);
        if (interrupted < 0)
            return interrupted;
    }

    bool canonical = settings.c_lflag & ICANON;

    while (count < n && read_index != write_index)
    {
        char c = buffer[read_index % CONSOLE_BUFFER_SIZE];

        if (canonical && c == CTRL('D'))
        {
            // EOF flushes the pending bytes and is discarded; on an empty line read returns 0
            read_index++;
            break;
        }

        read_index++;
        buf[count++] = c;

        if (canonical && c == '\n')
            break;
    }

    return (long)count;
}

size_t console_write(const char *buf, size_t n)
{
    return tty_write(buf, n);
}

file_t *console_file(void)
{
    if (console == NULL)
        panic("console_file: called before console_open\n");

    return file_get(console);
}