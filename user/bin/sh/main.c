#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include "sh.h"

static void terminal_setup(shell_t *sh)
{
    sh->group = getpgrp();
    tcsetpgrp(0, sh->group);
    line_editor_init(&sh->editor, 0, 2);

    // The keys reach only the foreground group, and at a prompt they send no signal at all
    signal(SIGINT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);

    // Taking the terminal back from a pipeline would stop the shell
    signal(SIGTTOU, SIG_IGN);
}

/**
 * Reads the shell's arguments: sh [-c [--] string [name [argument...]]] (POSIX).
 * The words after the string would be $0, $1, ...: not supported yet, so unused.
 *
 * @param sh The shell instance: script set for -c.
 * @return 0, or 2 (a usage error, as bash and dash) after the message.
 */
static int options_read(shell_t *sh, int argc, char *argv[])
{
    if (argc < 2)
        return 0;

    if (argv[1][0] != '-')
    {
        fprintf(stderr, "sh: %s: script files are not supported yet\n", argv[1]);
        return 2;
    }
    if (strcmp(argv[1], "-c") != 0)
    {
        fprintf(stderr, "sh: %s: invalid option\n", argv[1]);
        return 2;
    }

    int next = 2;
    if (next < argc && strcmp(argv[next], "--") == 0)
        next++; // "--" ends the options: system() passes it

    if (next >= argc)
    {
        fprintf(stderr, "sh: -c: option requires an argument\n");
        return 2;
    }

    sh->script = argv[next];
    return 0;
}

int main(int argc, char *argv[])
{
    shell_t sh = {.running = 1};
    command_t cmd;

    int usage = options_read(&sh, argc, argv);
    if (usage != 0)
        return usage;

    // -c runs a string, never someone typing: not interactive even on a terminal (POSIX)
    sh.interactive = sh.script == NULL && isatty(0) && isatty(2);

    if (sh.interactive)
        terminal_setup(&sh);
    else
    {
        // A script may hand stdin to its commands (a "cat" reads the lines after it): reading
        // one byte at a time leaves every byte past this line for them, as dash does on a pipe
        setvbuf(stdin, NULL, _IONBF, 0);
    }

    while (sh.running)
    {
        read_result_t input = command_read(&sh, &cmd);
        if (input == READ_EOF)
        {
            if (sh.interactive)
                fputc('\n', stderr);
            break;
        }

        if (input == READ_NOTHING)
            continue;

        // History only for someone typing (bash: off in scripts)
        if (sh.interactive)
        {
            char expanded[COMMAND_MAX];
            int ret = history_expand(&sh.editor.history, cmd.command, expanded, sizeof(expanded));
            if (ret < 0)
                continue;

            if (ret == 1)
            {
                strlcpy(cmd.command, expanded, sizeof(cmd.command));
                printf("%s\n", cmd.command);
            }

            line_history_add(&sh.editor.history, expanded);
        }

        if (command_parse(&sh, &cmd) == READ_NOTHING)
            continue;

        command_run(&sh, &cmd);

        // Into a pipe or a file stdout is fully buffered: what this command printed must be
        // out before the next program writes its own
        fflush(stdout);
    }

    jobs_hang_up(&sh);
    return sh.status;
}