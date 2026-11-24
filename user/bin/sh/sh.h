#ifndef _SH_H_
#define _SH_H_

#include "history.h"
#include <sys/types.h>

#define CWD_MAX 1024
#define COMMAND_MAX 1024
#define MAX_ARGS 64
#define PIPELINE_MAX 8 // commands in one pipeline: a | b | ... (bash: no limit)
#define JOBS_MAX 8     // stopped pipelines kept at once

/**
 * A pipeline being waited for, or stopped.
 */
typedef struct job
{
    pid_t group;
    pid_t pids[PIPELINE_MAX];
    int count;                 // pids started
    int waited;                // pids already waited for, in order
    int stages;                // commands asked for: the last one's status is the pipeline's
    char command[COMMAND_MAX]; // as typed, for messages
} job_t;

/**
 * Structure representing the shell state.
 */
typedef struct shell
{
    int status;           // exit status of the last command
    int running;          // flag indicating if the shell is running
    int interactive;      // stdin and stderr are terminals (POSIX): banner, prompt, history
    const char *script;   // sh -c: what is left of the string to run; NULL: commands come from stdin
    pid_t group;          // the shell's own process group: the terminal comes back here
    line_editor_t editor; // the prompt's line editor, with the command history
    job_t jobs[JOBS_MAX]; // stopped pipelines kept at once
    int job_count;        // number of jobs currently in the jobs array
} shell_t;

/**
 * Enumeration representing the result of reading a command.
 */
typedef enum
{
    READ_COMMAND, // cmd holds a command to run
    READ_NOTHING, // empty line, an error already reported or Ctrl+C: prompt again
    READ_EOF,     // end of input: leave the shell
} read_result_t;

/**
 * One command of a pipeline.
 */
typedef struct stage
{
    char *argv[MAX_ARGS + 1]; // NULL-terminated, pointing into command_t.words
    int argc;
} stage_t;

/**
 * Structure representing a command.
 */
typedef struct command
{
    char command[COMMAND_MAX];
    stage_t stages[PIPELINE_MAX]; // in order: stages[0]'s stdout is stages[1]'s stdin
    int count;                    // stages used; 1 for a plain command
    char words[COMMAND_MAX];      // every stage's words, each '\0'-terminated; stage_t.argv points here
} command_t;

/**
 * Reads a command: through the line editor when interactive, else a line of stdin.
 *
 * @param sh The shell instance.
 * @param cmd The command structure to populate.
 * @return READ_COMMAND if a command was read, READ_NOTHING if Ctrl+C dropped the line,
 *         READ_EOF on end of input.
 */
read_result_t command_read(shell_t *sh, command_t *cmd);

/**
 * Parses a command.
 *
 * @param sh The shell instance.
 * @param cmd The command structure containing the command to parse.
 * @return READ_COMMAND if a command was successfully parsed, READ_NOTHING if no command was read.
 */
read_result_t command_parse(shell_t *sh, command_t *cmd);

/**
 * Runs a builtin command.
 *
 * @param sh The shell instance.
 * @param stage The stage of the pipeline to execute.
 * @return 1 if a builtin command was executed, 0 if not a builtin.
 */
int builtin_run(shell_t *sh, stage_t *stage);

/**
 * Runs a command.
 *
 * @param sh The shell instance.
 * @param cmd The command structure containing the command to execute.
 * @return 0 on success, -1 on error.
 */
int command_run(shell_t *sh, command_t *cmd);

/**
 * Waits for a job, from where the last wait left off.
 *
 * @param sh The shell instance.
 * @param job The job.
 * @return 1 if it stopped, 0 if it ended. Either way sh->status is set.
 */
int job_wait(shell_t *sh, job_t *job);

/**
 * Resumes a stopped job in the foreground and waits for it.
 *
 * @param sh The shell instance.
 * @param job The job, already off the list.
 * @return The shell's new status.
 */
int job_resume(shell_t *sh, job_t *job);

/**
 * Ends the stopped jobs: nothing would ever resume them once the shell is gone.
 *
 * @param sh The shell instance.
 */
void jobs_hang_up(shell_t *sh);

#endif // _SH_H_