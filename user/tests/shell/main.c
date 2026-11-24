#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <spawn.h>
#include <string.h>
#include <errno.h>
#include <test.h>

/*
 * The shell, run on scripts: /bin/sh with stdin from a pipe holding the
 * script and stdout and stderr each into a pipe of their own. Each case
 * compares both outputs and the exit status exactly. Not a terminal, so the
 * shell is non-interactive (POSIX, and what bash and dash do): no banner, no
 * prompt, no history expansion, error messages on stderr, and its own output
 * flushed before the next command, so it stays in order with its programs'.
 * Then pipelines: `|` between programs, with cat and the shell itself as the
 * readers, and builtins, each stage in a forked copy of the shell.
 * Then `sh -c string` (POSIX): the string is the script, stdin stays for its
 * commands; and what runs on it, mlibc's popen and system.
 */

#define PIPE_SIZE 4096 // the kernel's buffer: a script must fit, nobody reads it while it is written
#define OUTPUT_MAX 1024
#define BINARY_MAX (4 << 20) // a program piped through cat (a static mlibc one is ~1.4 MiB)
#define BINARY_PATH "/usr/tests/hello"
// Stands for strerror(ENOENT) in an expected text: its words are the libc's
// ("No such file or directory"; mlibc adds " (ENOENT)")
#define ENOENT_TEXT "\x01"

typedef struct shell_case
{
    const char *name;
    const char *script;
    const char *out; // stdout, exactly
    const char *err; // stderr, exactly
    int status;      // the shell's exit status
} shell_case_t;

static const shell_case_t cases[] = {
    {"a command, no banner or prompt", "echo hello\n", "hello\n", "", 0},
    {"quotes and escapes", "echo 'a  b' \"c\\\"d\" e\\ f ''x\n", "a  b c\"d e f x\n", "", 0},
    {"variables", "echo $GREETING \"$GREETING\" [$UNSET] $\n", "hello there hello there [] $\n", "", 0},
    {"exit statuses in $?",
     "/usr/tests/hello\necho $?\nnope\necho $?\n/no/such\necho $?\necho $?\n",
     "42\n127\n127\n0\n",
     "sh: nope: command not found\nsh: /no/such: command not found\n", 0},
    {"an aborted program",
     "/usr/tests/abort\necho $?\n",
     "134\n",
     "sh: /usr/tests/abort: killed by signal 6\n", 0},
    // pwd's output waits in the shell's buffer (a pipe is fully buffered) unless it is flushed before echo runs
    {"builtins and programs in order",
     "pwd\ncd /usr/tests\npwd\necho between\ncd ..\npwd\n",
     "/\n/usr/tests\nbetween\n/usr\n", "", 0},
    {"failing builtins, the last status at EOF",
     "cd /nope\necho $?\ncd a b\n",
     "1\n",
     "cd: /nope: " ENOENT_TEXT "\ncd: too many arguments\n", 1},
    {"exit stops the script", "echo before\nexit 7\necho after\n", "before\n", "", 7},
    {"exit keeps the last status", "nope\nexit\n", "", "sh: nope: command not found\n", 127},
    {"blank lines, a last line without a newline", "\n   \n\techo tab\necho last", "tab\nlast\n", "", 0},
    {"no history expansion", "echo one\necho !! !1\n", "one\n!! !1\n", "", 0},
    {"a parse error skips one line", "echo 'open\necho next\n", "next\n", "sh: unmatched quote\n", 0},
    {"an empty script", "", "", "", 0},
    // The shell reads its script one byte at a time: the lines after a command stay in the pipe
    // for that command (dash too). Read ahead, cat would find nothing and "hello" would run.
    {"a command reads the rest of the script", "cat\nhello\necho after\n", "hello\necho after\n", "", 0},
    {"a nested shell takes its lines, then the outer goes on",
     "sh\necho inner\nexit 3\necho $?\n",
     "inner\n3\n", "", 0},

    // Pipelines
    {"a pipe into cat", "echo hello | cat\n", "hello\n", "", 0},
    {"a pipe without spaces", "echo hello|cat\n", "hello\n", "", 0},
    {"a chain of cats", "echo a b | cat | cat | cat\n", "a b\n", "", 0},
    {"the longest pipeline", "echo eight | cat | cat | cat | cat | cat | cat | cat\n", "eight\n", "", 0},
    {"a quoted or escaped | is a word", "echo 'x|y' \"|\" \\| | cat\n", "x|y | |\n", "", 0},
    {"a script piped into a shell", "echo echo nested | sh\n", "nested\n", "", 0},
    {"cat with files and -", "echo from stdin | cat /dev/null - /dev/null\n", "from stdin\n", "", 0},
    {"in order with the commands around it",
     "echo first\necho second | cat\necho third\n",
     "first\nsecond\nthird\n", "", 0},
    // POSIX: a pipeline's status is its last command's
    {"the last command's status",
     "echo x | /usr/tests/hello\necho $?\n/usr/tests/hello | cat\necho $?\n",
     "42\n0\n", "", 0},
    {"a command not found in a pipeline",
     "nope | cat\necho $?\necho hi | nope\necho $?\n",
     "0\n127\n",
     "sh: nope: command not found\nsh: nope: command not found\n", 0},
    {"cat's errors",
     "cat /nope /dev/null\necho $?\n",
     "1\n",
     "cat: /nope: " ENOENT_TEXT "\n", 0},
    {"| with a command missing",
     "| cat\necho a |\necho a || cat\necho still running\n",
     "still running\n",
     "sh: syntax error near '|'\nsh: syntax error near '|'\nsh: syntax error near '|'\n", 0},
    {"too many commands",
     "echo 9 | cat | cat | cat | cat | cat | cat | cat | cat\n",
     "",
     "sh: too many commands in a pipeline\n", 0},
    // Found but not a program: exec's EACCES (bash: 126 too)
    {"a directory as a command",
     "/usr/tests\necho $?\n",
     "126\n",
     "sh: /usr/tests: cannot run (error 13)\n", 0},
    // The shell's own buffer is empty at each fork: nothing comes out twice
    {"a builtin in a pipeline",
     "pwd\npwd | cat\necho $?\npwd | cat | cat\n",
     "/\n/\n0\n/\n", "", 0},
    // It runs in a copy of the shell: what it does to itself stays there (bash too)
    {"a builtin's changes stay in its copy",
     "echo x | cd /usr\necho $?\npwd\necho x | exit 3\necho $?\necho still running\n",
     "0\n/\n3\nstill running\n", "", 0},
    {"a builtin failing in a pipeline",
     "echo x | cd /nope\necho $?\n",
     "1\n",
     "cd: /nope: " ENOENT_TEXT "\n", 0},
    // Bigger than a pipe, so cat fills it and waits. Nothing but nope's stage may hold the read
    // end: its exit is what wakes cat, and SIGPIPE ends it silently, as in bash
    {"a reader that never starts",
     "cat " BINARY_PATH " | nope\necho $?\n",
     "127\n",
     "sh: nope: command not found\n", 0},
};

#define ARGS_MAX 6

/*
 * sh -c: the shell runs with args after "/bin/sh" and script on its stdin.
 * Any stdin a case gives belongs to the commands, never to the shell.
 */
typedef struct dash_c_case
{
    const char *name;
    const char *args[ARGS_MAX]; // after "/bin/sh", NULL-terminated
    const char *script;         // stdin
    const char *out;
    const char *err;
    int status;
} dash_c_case_t;

static const dash_c_case_t dash_c_cases[] = {
    {"a command", {"-c", "echo hello"}, "", "hello\n", "", 0},
    {"the last command's status", {"-c", "exit 3"}, "", "", "", 3},
    {"a program's status", {"-c", "/usr/tests/hello"}, "", "", "", 42},
    {"$? between its lines", {"-c", "/usr/tests/hello\necho $?"}, "", "42\n", "", 0},
    {"several lines", {"-c", "echo one\necho two\nexit 4\necho never"}, "", "one\ntwo\n", "", 4},
    {"a pipeline", {"-c", "echo piped | cat | cat"}, "", "piped\n", "", 0},
    {"not found", {"-c", "nope"}, "", "", "sh: nope: command not found\n", 127},
    // system() runs "sh -c -- command": "--" ends the options (POSIX)
    {"-- before the string", {"-c", "--", "echo after dashes"}, "", "after dashes\n", "", 0},
    {"an empty string", {"-c", ""}, "", "", "", 0},
    // The shell never reads stdin: the script there stays unread, and a command gets it
    {"stdin is not the script", {"-c", "echo string"}, "echo stdin\n", "string\n", "", 0},
    {"stdin goes to the commands", {"-c", "cat"}, "for cat\n", "for cat\n", "", 0},
    // POSIX: the words after the string are $0, $1, ...; no positional parameters yet, so unused
    {"words after the string", {"-c", "echo x", "name", "one"}, "", "x\n", "", 0},
    // bash's words; 2 is a usage error (bash, dash)
    {"no string", {"-c"}, "", "", "sh: -c: option requires an argument\n", 2},
    {"an unknown option", {"-z"}, "", "", "sh: -z: invalid option\n", 2},
};

static char *shell_environ[] = {"PATH=/bin", "GREETING=hello there", NULL};

// Reads until EOF or size bytes; returns the count, or -1
static long read_all(int fd, char *data, size_t size)
{
    size_t done = 0;
    while (done < size)
    {
        ssize_t n = read(fd, data + done, size - done);
        if (n < 0)
            return -1;
        if (n == 0)
            break;
        done += (size_t)n;
    }
    return (long)done;
}

/*
 * Runs /bin/sh with argv (NULL: no arguments) and script on its stdin. Fills out (out_size bytes, *out_length set) and err
 * (OUTPUT_MAX, '\0'-terminated) and *pid, and returns the exit status, or -1.
 * The script is written and its write end closed before the spawn: the shell
 * inherits every fd, and a write end it held would keep its stdin from ever
 * reaching EOF. stdout is read to EOF, then stderr, then the wait; stderr
 * stays below a pipe's size, so the shell never waits for room in it.
 */
static int shell_run(char *const argv[], const char *script, char *out, size_t out_size, long *out_length, char *err, pid_t *pid)
{
    int input[2], output[2], errors[2];
    size_t length = strlen(script);
    if (length >= PIPE_SIZE || pipe(input) < 0)
        return -1;
    int written = length == 0 || write(input[1], script, length) == (ssize_t)length;
    close(input[1]);
    if (!written || pipe(output) < 0)
    {
        close(input[0]);
        return -1;
    }
    if (pipe(errors) < 0)
    {
        close(input[0]);
        close(output[0]);
        close(output[1]);
        return -1;
    }

    // Our own stdio goes back right after the spawn: until then nothing may print
    fflush(stdout);
    int saved[3];
    for (int fd = 0; fd < 3; fd++)
        saved[fd] = dup(fd);
    dup2(input[0], 0);
    dup2(output[1], 1);
    dup2(errors[1], 2);

    char *no_args[] = {"/bin/sh", NULL};
    int error = posix_spawn(pid, "/bin/sh", NULL, NULL, argv != NULL ? argv : no_args, shell_environ);

    for (int fd = 0; fd < 3; fd++)
    {
        dup2(saved[fd], fd);
        close(saved[fd]);
    }
    close(input[0]);
    close(output[1]);
    close(errors[1]);

    int status = -1;
    if (error == 0)
    {
        *out_length = read_all(output[0], out, out_size);
        long err_length = read_all(errors[0], err, OUTPUT_MAX - 1);
        err[err_length > 0 ? err_length : 0] = '\0';
        int raw;
        if (waitpid(*pid, &raw, 0) == *pid && WIFEXITED(raw) && *out_length >= 0 && err_length >= 0)
            status = WEXITSTATUS(raw);
    }
    close(output[0]);
    close(errors[0]);
    return status;
}

static void expect_text(const char *name, const char *what, const char *got, const char *want)
{
    if (strcmp(got, want) != 0)
        printf("  %s: %s was \"%s\", expected \"%s\"\n", name, what, got, want);
    CHECK(strcmp(got, want) == 0);
}

// want with each ENOENT_TEXT replaced by this libc's strerror(ENOENT)
static const char *expand(const char *want)
{
    static char text[OUTPUT_MAX];
    const char *words = strerror(ENOENT);
    size_t at = 0;
    for (; *want != '\0' && at < sizeof(text) - 1; want++)
    {
        if (*want != ENOENT_TEXT[0])
        {
            text[at++] = *want;
            continue;
        }
        for (const char *w = words; *w != '\0' && at < sizeof(text) - 1; w++)
            text[at++] = *w;
    }
    text[at] = '\0';
    return text;
}

// Runs the shell with argv on script and checks its outputs and status
static void expect_run(const char *name, char *const argv[], const char *script, const char *want_out,
                       const char *want_err, int want_status)
{
    static char out[OUTPUT_MAX], err[OUTPUT_MAX];
    long length = 0;
    pid_t pid;
    int status = shell_run(argv, script, out, sizeof(out) - 1, &length, err, &pid);
    out[length > 0 ? length : 0] = '\0';

    if (status != want_status)
        printf("  %s: status %d, expected %d\n", name, status, want_status);
    CHECK(status == want_status);
    expect_text(name, "stdout", out, want_out);
    expect_text(name, "stderr", err, expand(want_err));
}

static void test_case(const shell_case_t *c)
{
    expect_run(c->name, NULL, c->script, c->out, c->err, c->status);
}

static void test_dash_c(const dash_c_case_t *c)
{
    char *argv[ARGS_MAX + 2] = {"/bin/sh"};
    for (int i = 0; i < ARGS_MAX && c->args[i] != NULL; i++)
        argv[i + 1] = (char *)c->args[i];
    expect_run(c->name, argv, c->script, c->out, c->err, c->status);
}

// The status pclose or system returned: the exit status, or -1 if it did not exit
static int exit_status(int raw)
{
    return raw != -1 && WIFEXITED(raw) ? WEXITSTATUS(raw) : -1;
}

/*
 * mlibc's popen: a pipe, a fork, then "/bin/sh -c command" with the pipe as
 * the command's stdout ("r") or stdin ("w"); pclose waits for it.
 */
static void test_popen(void)
{
    char line[64] = "";
    FILE *file = popen("echo through popen | cat", "r");
    CHECK(file != NULL);
    if (file != NULL)
    {
        CHECK(fgets(line, sizeof(line), file) != NULL && strcmp(line, "through popen\n") == 0);
        CHECK(fgets(line, sizeof(line), file) == NULL);
        CHECK(exit_status(pclose(file)) == 0);
    }

    // pclose gives the command's status
    file = popen("exit 5", "r");
    CHECK(file != NULL);
    if (file != NULL)
    {
        CHECK(fgets(line, sizeof(line), file) == NULL);
        CHECK(exit_status(pclose(file)) == 5);
    }

    // "w": the command's stdout is ours, so ours is a pipe while popen forks, to read cat's back
    int output[2];
    CHECK(pipe(output) == 0);
    fflush(stdout);
    int saved = dup(1);
    dup2(output[1], 1);
    file = popen("cat", "w");
    dup2(saved, 1);
    close(saved);
    close(output[1]);

    CHECK(file != NULL);
    if (file != NULL)
    {
        CHECK(fputs("into cat\n", file) >= 0);
        CHECK(exit_status(pclose(file)) == 0); // its fclose flushes, then cat sees EOF
    }

    // cat has exited: every write end is closed, so this ends
    char got[64];
    long length = read_all(output[0], got, sizeof(got) - 1);
    got[length > 0 ? length : 0] = '\0';
    expect_text("popen w", "output", got, "into cat\n");
    close(output[0]);
}

// mlibc's system: "/bin/sh -c -- command", waited for
static void test_system(void)
{
    CHECK(system(NULL) != 0); // a shell is there
    CHECK(exit_status(system("exit 3")) == 3);
    CHECK(exit_status(system("/usr/tests/hello")) == 42);
    CHECK(exit_status(system("/usr/tests/hello | cat")) == 0);
}

// $$ is the shell's own pid: only known once it is spawned
static void test_pid(void)
{
    static char out[OUTPUT_MAX], err[OUTPUT_MAX];
    long length = 0;
    pid_t pid = -1;
    CHECK(shell_run(NULL, "echo $$\n", out, sizeof(out) - 1, &length, err, &pid) == 0);
    out[length > 0 ? length : 0] = '\0';

    char want[16];
    snprintf(want, sizeof(want), "%d\n", pid);
    expect_text("$$", "stdout", out, want);
    expect_text("$$", "stderr", err, "");
}

// A program file, bigger than a pipe's buffer and full of '\0's, through three cats unchanged
static void test_binary(void)
{
    static char want[BINARY_MAX], got[BINARY_MAX], err[OUTPUT_MAX];
    int fd = open(BINARY_PATH, O_RDONLY);
    CHECK(fd >= 0);
    long size = read_all(fd, want, sizeof(want));
    close(fd);
    CHECK(size > PIPE_SIZE && size < BINARY_MAX);
    // A program too big for got would never finish: the cats wait for a reader that stopped
    if (size >= BINARY_MAX)
        return;

    long length = 0;
    pid_t pid;
    CHECK(shell_run(NULL, "cat " BINARY_PATH " | cat | cat\n", got, sizeof(got), &length, err, &pid) == 0);
    CHECK(length == size && memcmp(got, want, (size_t)size) == 0);
    expect_text("binary", "stderr", err, "");
}

int main(void)
{
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        test_case(&cases[i]);
    test_pid();
    test_binary();
    for (size_t i = 0; i < sizeof(dash_c_cases) / sizeof(dash_c_cases[0]); i++)
        test_dash_c(&dash_c_cases[i]);
    test_popen();
    test_system();

    // Every pipe is closed again: the next free fd is 3
    int fd = dup(0);
    CHECK(fd == 3);
    close(fd);
    return test_status();
}
