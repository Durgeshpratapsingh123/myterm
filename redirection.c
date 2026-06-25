#include "redirection.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <ctype.h>

int has_redirection(const char *cmd)
{
    return (strchr(cmd, '<') != NULL || strchr(cmd, '>') != NULL);
}

static char *trim_whitespace(char *str)
{
    char *end;

    while (isspace((unsigned char)*str))
        str++;

    if (*str == 0)
        return str;

    end = str + strlen(str) - 1;
    while (end > str && isspace((unsigned char)*end))
        end--;

    end[1] = '\0';
    return str;
}

int parse_redirection(const char *cmd, RedirectionInfo *info)
{
    if (!cmd || !info)
        return -1;

    info->command = NULL;
    info->input_file = NULL;
    info->output_file = NULL;
    info->append_mode = 0;

    char *cmd_copy = strdup(cmd);
    if (!cmd_copy)
        return -1;

    char *pos = cmd_copy;
    char command_part[4096] = {0};
    int cmd_pos = 0;
    int in_quotes = 0;
    char quote_char = '\0';

    while (*pos)
    {
        if ((*pos == '"' || *pos == '\'') && (pos == cmd_copy || *(pos - 1) != '\\'))
        {
            if (!in_quotes)
            {
                in_quotes = 1;
                quote_char = *pos;
            }
            else if (*pos == quote_char)
            {
                in_quotes = 0;
                quote_char = '\0';
            }
            if (cmd_pos < 4095)
            {
                command_part[cmd_pos++] = *pos;
            }
            pos++;
        }
        else if (*pos == '<' && !in_quotes)
        {
            pos++;

            while (*pos && isspace(*pos))
                pos++;

            char *filename_start = pos;
            while (*pos && !isspace(*pos) && *pos != '>' && *pos != '<')
                pos++;

            int len = pos - filename_start;
            if (len > 0)
            {
                info->input_file = strndup(filename_start, len);
            }
        }
        else if (*pos == '>' && !in_quotes)
        {
            pos++;

            if (*pos == '>')
            {
                info->append_mode = 1;
                pos++;
            }

            while (*pos && isspace(*pos))
                pos++;

            char *filename_start = pos;
            while (*pos && !isspace(*pos) && *pos != '>' && *pos != '<')
                pos++;

            int len = pos - filename_start;
            if (len > 0)
            {
                info->output_file = strndup(filename_start, len);
            }
        }
        else
        {
            if (cmd_pos < 4095)
            {
                command_part[cmd_pos++] = *pos;
            }
            pos++;
        }
    }

    command_part[cmd_pos] = '\0';
    char *trimmed_cmd = trim_whitespace(command_part);
    info->command = strdup(trimmed_cmd);

    free(cmd_copy);
    return 0;
}

int execute_with_redirection(RedirectionInfo *info, char *output_buffer, size_t buffer_size)
{
    if (!info || !info->command)
        return -1;

    char *trimmed = info->command;
    while (*trimmed && isspace(*trimmed))
        trimmed++;

    if (*trimmed == '\0' && info->output_file)
    {
        int fd = open(info->output_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
        {
            close(fd);
            if (output_buffer && buffer_size > 0)
            {
                snprintf(output_buffer, buffer_size, "[Created empty file: %s]\n", info->output_file);
            }
            return 0;
        }
        else
        {
            if (output_buffer && buffer_size > 0)
            {
                snprintf(output_buffer, buffer_size, "[Error: Cannot create file: %s]\n", info->output_file);
            }
            return -1;
        }
    }

    int pipefd[2];
    pipe(pipefd);

    pid_t pid = fork();

    if (pid == 0)
    {
        if (info->input_file)
        {
            int fd_in = open(info->input_file, O_RDONLY);
            if (fd_in < 0)
            {
                char err[256];
                snprintf(err, sizeof(err), "Error: Cannot open input file '%s'\n", info->input_file);
                write(STDERR_FILENO, err, strlen(err));
                exit(1);
            }
            dup2(fd_in, STDIN_FILENO);
            close(fd_in);
        }

        if (info->output_file)
        {
            int flags = O_WRONLY | O_CREAT;
            if (info->append_mode)
            {
                flags |= O_APPEND;
            }
            else
            {
                flags |= O_TRUNC;
            }

            int fd_out = open(info->output_file, flags, 0644);
            if (fd_out < 0)
            {
                char err[256];
                snprintf(err, sizeof(err), "Error: Cannot open output file '%s'\n", info->output_file);
                write(STDERR_FILENO, err, strlen(err));
                exit(1);
            }
            dup2(fd_out, STDOUT_FILENO);
            close(fd_out);

            close(pipefd[0]);
            dup2(pipefd[1], STDERR_FILENO);
            close(pipefd[1]);
        }
        else
        {
            close(pipefd[0]);
            dup2(pipefd[1], STDOUT_FILENO);
            dup2(pipefd[1], STDERR_FILENO);
            close(pipefd[1]);
        }
        char *argv[64];
        int argc = 0;
        char *cmd_copy = strdup(info->command);
        char *token = strtok(cmd_copy, " \t\n");

        while (token && argc < 63)
        {
            argv[argc++] = token;
            token = strtok(NULL, " \t\n");
        }
        argv[argc] = NULL;

        if (argc == 0)
        {
            exit(0);
        }

        execvp(argv[0], argv);
        fprintf(stderr, "%s: command not found\n", argv[0]);
        exit(127);
    }
    else if (pid > 0)
    {
        close(pipefd[1]);
        if (output_buffer && buffer_size > 0)
        {
            size_t total = 0;
            ssize_t n;
            while ((n = read(pipefd[0], output_buffer + total, buffer_size - total - 1)) > 0)
            {
                total += n;
                if (total >= buffer_size - 1)
                    break;
            }
            output_buffer[total] = '\0';
        }

        close(pipefd[0]);
        int status;
        waitpid(pid, &status, 0);

        if (WIFEXITED(status))
        {
            return WEXITSTATUS(status);
        }
        return -1;
    }

    return -1;
}

void free_redirection_info(RedirectionInfo *info)
{
    if (!info)
        return;

    if (info->command)
    {
        free(info->command);
        info->command = NULL;
    }
    if (info->input_file)
    {
        free(info->input_file);
        info->input_file = NULL;
    }
    if (info->output_file)
    {
        free(info->output_file);
        info->output_file = NULL;
    }
}