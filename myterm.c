#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <fcntl.h>
#include <ctype.h>
#include <signal.h>
#include <locale.h>
#include <wchar.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/Xlocale.h>
#include "redirection.h"
#include "history.h"
#include <errno.h>

#define MAX_TABS 10
#define MAX_CMD_LEN 1024
#define MAX_INPUT_LEN (MAX_CMD_LEN * 4)
#define MAX_BUFFER 8192
#define MAX_HISTORY 50
#define WINDOW_WIDTH 900
#define WINDOW_HEIGHT 700
#define CHAR_WIDTH 8
#define CHAR_HEIGHT 16
#define TAB_HEIGHT 30
#define SCROLLBACK_LINES 500
#define MAX_ARGS 64
#define MAX_JOBS 20

typedef struct
{
    pid_t pid;
    int job_id;
    char command[256];
    int stopped;
    int pipe_fd;
} Job;

typedef struct
{
    char cmd[MAX_INPUT_LEN];
} HistoryEntry;

typedef struct
{
    unsigned long fg_color;
    unsigned long bg_color;
    int bold;
    int underline;
} TextStyle;

typedef struct
{
    char text[512];
    TextStyle style;
} Line;

typedef struct
{
    int multiline_mode;
    int in_quotes;
    char quote_char;
    pid_t pid;
    int pipe_in[2];
    int pipe_out[2];
    char raw_buffer[MAX_BUFFER];
    int raw_buffer_len;
    Line lines[SCROLLBACK_LINES];
    int num_lines;
    int scroll_offset;
    char input[MAX_INPUT_LEN];
    int input_len;
    int cursor_pos;
    HistoryEntry history[MAX_HISTORY];
    int history_count;
    int history_pos;
    int active;
    char name[32];
    pid_t foreground_pid;
    int has_foreground;
    Job jobs[MAX_JOBS];
    int num_jobs;
    int next_job_id;
} Tab;

typedef struct
{
    Display *display;
    Window window;
    GC gc;
    XFontStruct *font;
    XFontSet fontset;
    int screen;
    Tab tabs[MAX_TABS];
    int current_tab;
    int num_tabs;
    Colormap colormap;
    unsigned long colors[16];
    int char_width;
    int char_height;
    int window_width;
    int window_height;
    Atom clipboard;
    Atom utf8_string;
    Atom targets;
    char *clipboard_text;
    int interrupt_requested;
    int suspend_requested;
    PersistentHistory p_history;
    int search_mode;
    char search_term[MAX_INPUT_LEN];
    int search_term_len;
} TerminalState;

enum
{
    COLOR_BLACK,
    COLOR_RED,
    COLOR_GREEN,
    COLOR_YELLOW,
    COLOR_BLUE,
    COLOR_MAGENTA,
    COLOR_CYAN,
    COLOR_WHITE,
    COLOR_BRIGHT_BLACK,
    COLOR_BRIGHT_RED,
    COLOR_BRIGHT_GREEN,
    COLOR_BRIGHT_YELLOW,
    COLOR_BRIGHT_BLUE,
    COLOR_BRIGHT_MAGENTA,
    COLOR_BRIGHT_CYAN,
    COLOR_BRIGHT_WHITE
};

void draw_terminal(TerminalState *state);
void parse_ansi_codes(Tab *tab, const char *text, int len);
int add_job(Tab *tab, pid_t pid, const char *cmd, int pipe_fd);
void remove_job(Tab *tab, int job_id);

void init_colors(TerminalState *state)
{
    XColor color;
    state->colormap = DefaultColormap(state->display, state->screen);

    const char *color_specs[] = {
        "#000000", "#CD0000", "#00CD00", "#CDCD00",
        "#0000EE", "#CD00CD", "#00CDCD", "#E5E5E5",
        "#7F7F7F", "#FF0000", "#00FF00", "#FFFF00",
        "#5C5CFF", "#FF00FF", "#00FFFF", "#FFFFFF"};

    for (int i = 0; i < 16; i++)
    {
        XParseColor(state->display, state->colormap, color_specs[i], &color);
        XAllocColor(state->display, state->colormap, &color);
        state->colors[i] = color.pixel;
    }
}

void init_x11(TerminalState *state)
{
    setlocale(LC_ALL, "");
    XSetLocaleModifiers("");

    state->display = XOpenDisplay(NULL);
    if (!state->display)
    {
        fprintf(stderr, "Cannot open display\n");
        exit(1);
    }

    state->screen = DefaultScreen(state->display);
    state->window = XCreateSimpleWindow(
        state->display,
        RootWindow(state->display, state->screen),
        0, 0, WINDOW_WIDTH, WINDOW_HEIGHT, 1,
        BlackPixel(state->display, state->screen),
        WhitePixel(state->display, state->screen));

    XSelectInput(state->display, state->window,
                 ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask);

    XStoreName(state->display, state->window, "MyTerm Terminal");
    XMapWindow(state->display, state->window);

    state->window_width = WINDOW_WIDTH;
    state->window_height = WINDOW_HEIGHT;

    state->gc = XCreateGC(state->display, state->window, 0, NULL);

    char **missing_list;
    int missing_count;
    char *def_string;
    state->fontset = XCreateFontSet(state->display,
                                    "-*-fixed-medium-r-*-*-15-*-*-*-*-*-*-*,"
                                    "-misc-fixed-*-*-*-*-15-*-*-*-*-*-*-*",
                                    &missing_list, &missing_count, &def_string);

    state->font = XLoadQueryFont(state->display, "10x20");
    if (!state->font)
        state->font = XLoadQueryFont(state->display, "9x15");
    if (!state->font)
        state->font = XLoadQueryFont(state->display, "fixed");
    if (state->font)
    {
        XSetFont(state->display, state->gc, state->font->fid);
        state->char_width = state->font->max_bounds.width;
        state->char_height = state->font->ascent + state->font->descent;
    }
    else
    {
        state->char_width = CHAR_WIDTH;
        state->char_height = CHAR_HEIGHT;
    }

    state->clipboard = XInternAtom(state->display, "CLIPBOARD", False);
    state->utf8_string = XInternAtom(state->display, "UTF8_STRING", False);
    state->targets = XInternAtom(state->display, "TARGETS", False);
    state->clipboard_text = NULL;
    state->interrupt_requested = 0;
    state->suspend_requested = 0;

    init_history(&state->p_history);
    state->search_mode = 0;
    state->search_term[0] = '\0';
    state->search_term_len = 0;

    init_colors(state);
}

void parse_ansi_codes(Tab *tab, const char *text, int len)
{
    static TextStyle current_style = {0};
    static int first_time = 1;

    if (first_time)
    {
        current_style.fg_color = COLOR_WHITE;
        current_style.bg_color = COLOR_BLACK;
        current_style.bold = 0;
        current_style.underline = 0;
        first_time = 0;
    }

    int i = 0;
    char line_buf[512] = {0};
    int line_pos = 0;

    while (i < len)
    {
        if (text[i] == '\033' && i + 1 < len && text[i + 1] == '[')
        {
            if (line_pos > 0)
            {
                if (tab->num_lines < SCROLLBACK_LINES)
                {
                    line_buf[line_pos] = '\0';
                    strncpy(tab->lines[tab->num_lines].text, line_buf, 511);
                    tab->lines[tab->num_lines].style = current_style;
                    tab->num_lines++;
                    line_pos = 0;
                }
            }

            i += 2;
            char code[16] = {0};
            int code_pos = 0;

            while (i < len && text[i] != 'm' && code_pos < 15)
            {
                code[code_pos++] = text[i++];
            }
            i++;

            int num = atoi(code);
            if (num == 0)
            {
                current_style.fg_color = COLOR_WHITE;
                current_style.bg_color = COLOR_BLACK;
                current_style.bold = 0;
            }
            else if (num == 1)
            {
                current_style.bold = 1;
            }
            else if (num >= 30 && num <= 37)
            {
                current_style.fg_color = num - 30;
            }
            else if (num >= 90 && num <= 97)
            {
                current_style.fg_color = num - 90 + 8;
            }
        }
        else if (text[i] == '\n')
        {
            line_buf[line_pos] = '\0';
            if (tab->num_lines < SCROLLBACK_LINES)
            {
                strncpy(tab->lines[tab->num_lines].text, line_buf, 511);
                tab->lines[tab->num_lines].style = current_style;
                tab->num_lines++;
            }
            else
            {
                memmove(tab->lines, tab->lines + 1, sizeof(Line) * (SCROLLBACK_LINES - 1));
                strncpy(tab->lines[SCROLLBACK_LINES - 1].text, line_buf, 511);
                tab->lines[SCROLLBACK_LINES - 1].style = current_style;
            }
            line_pos = 0;
            i++;
        }
        else if (text[i] == '\r')
        {
            i++;
        }
        else
        {
            if (line_pos < 510)
            {
                line_buf[line_pos++] = text[i];
            }
            i++;
        }
    }

    if (line_pos > 0)
    {
        line_buf[line_pos] = '\0';
        if (tab->num_lines < SCROLLBACK_LINES)
        {
            strncpy(tab->lines[tab->num_lines].text, line_buf, 511);
            tab->lines[tab->num_lines].style = current_style;
            tab->num_lines++;
        }
    }
}

int is_external_command(const char *cmd)
{
    if (strlen(cmd) == 0)
        return 0;

    if (strchr(cmd, '<') != NULL || strchr(cmd, '>') != NULL)
    {
        return 1;
    }

    char *builtin_cmds[] = {"exit", "export", "unset", "source", ".", "alias", "clear", NULL};

    char cmd_copy[MAX_CMD_LEN];
    strncpy(cmd_copy, cmd, MAX_CMD_LEN - 1);
    cmd_copy[MAX_CMD_LEN - 1] = '\0';

    char *first_word = strtok(cmd_copy, " \t\n");
    if (!first_word)
        return 0;

    if (strcmp(first_word, "cd") == 0)
    {
        return 0;
    }

    for (int i = 0; builtin_cmds[i] != NULL; i++)
    {
        if (strcmp(first_word, builtin_cmds[i]) == 0)
        {
            return 0;
        }
    }

    return 1;
}

void execute_cd_command(Tab *tab, const char *cmd)
{
    char cmd_copy[MAX_CMD_LEN];
    strncpy(cmd_copy, cmd, MAX_CMD_LEN - 1);
    cmd_copy[MAX_CMD_LEN - 1] = '\0';

    char *args[MAX_ARGS];
    int argc = 0;
    char *token = strtok(cmd_copy, " \t\n");

    while (token != NULL && argc < MAX_ARGS - 1)
    {
        args[argc++] = token;
        token = strtok(NULL, " \t\n");
    }
    args[argc] = NULL;

    const char *new_dir = NULL;

    if (argc == 1)
    {
        new_dir = getenv("HOME");
        if (!new_dir)
        {
            char msg[] = "cd: HOME not set\n";
            parse_ansi_codes(tab, msg, strlen(msg));
            return;
        }
    }
    else if (argc == 2)
    {
        if (strcmp(args[1], "-") == 0)
        {
            new_dir = getenv("OLDPWD");
            if (!new_dir)
            {
                char msg[] = "cd: OLDPWD not set\n";
                parse_ansi_codes(tab, msg, strlen(msg));
                return;
            }

            char msg[512];
            snprintf(msg, sizeof(msg), "%s\n", new_dir);
            parse_ansi_codes(tab, msg, strlen(msg));
        }
        else
        {
            new_dir = args[1];
        }
    }
    else
    {
        char msg[] = "cd: too many arguments\n";
        parse_ansi_codes(tab, msg, strlen(msg));
        return;
    }

    char old_cwd[1024];
    if (!getcwd(old_cwd, sizeof(old_cwd)))
    {
        perror("getcwd");
        return;
    }

    if (chdir(new_dir) != 0)
    {
        char msg[512];
        snprintf(msg, sizeof(msg), "cd: %s: %s\n", new_dir, strerror(errno));
        parse_ansi_codes(tab, msg, strlen(msg));
        return;
    }

    char new_cwd[1024];
    if (!getcwd(new_cwd, sizeof(new_cwd)))
    {
        perror("getcwd");
        return;
    }

    setenv("OLDPWD", old_cwd, 1);
    setenv("PWD", new_cwd, 1);

    Tab *current_tab = tab;
    write(current_tab->pipe_in[1], cmd, strlen(cmd));
    write(current_tab->pipe_in[1], "\n", 1);
}

void send_to_shell(Tab *tab, const char *cmd, TerminalState *state)
{
    if (strcmp(cmd, "clear") == 0)
    {
        tab->num_lines = 0;
        tab->scroll_offset = 0;
        add_to_history(tab, cmd);
        add_command_to_history(&state->p_history, cmd);
        return;
    }

    if (strcmp(cmd, "history") == 0)
    {
        char output[MAX_BUFFER];
        display_history(&state->p_history, MAX_HISTORY_DISPLAY, output, sizeof(output));
        parse_ansi_codes(tab, output, strlen(output));
        add_to_history(tab, cmd);
        add_command_to_history(&state->p_history, cmd);
        return;
    }

    if (strcmp(cmd, "jobs") == 0)
    {
        if (tab->num_jobs == 0)
        {
            char msg[] = "No background jobs\n";
            parse_ansi_codes(tab, msg, strlen(msg));
        }
        else
        {
            for (int i = 0; i < tab->num_jobs; i++)
            {
                Job *job = &tab->jobs[i];
                char msg[512];
                const char *status = job->stopped ? "Stopped" : "Running";
                snprintf(msg, sizeof(msg), "[%d]%c %s                 %s\n",
                         job->job_id,
                         (i == tab->num_jobs - 1) ? '+' : ' ',
                         status,
                         job->command);
                parse_ansi_codes(tab, msg, strlen(msg));
            }
        }
        add_to_history(tab, cmd);
        add_command_to_history(&state->p_history, cmd);
        return;
    }

    if (strncmp(cmd, "fg", 2) == 0)
    {
        if (tab->num_jobs == 0)
        {
            char msg[] = "fg: no current job\n";
            parse_ansi_codes(tab, msg, strlen(msg));
        }
        else
        {
            Job *job = &tab->jobs[tab->num_jobs - 1];

            char msg[512];
            snprintf(msg, sizeof(msg), "%.255s\n", job->command);
            parse_ansi_codes(tab, msg, strlen(msg));

            kill(-job->pid, SIGCONT);

            tab->foreground_pid = job->pid;
            tab->has_foreground = 1;

            int pipe_fd = job->pipe_fd;
            pid_t pid = job->pid;
            char job_cmd[256];
            strncpy(job_cmd, job->command, sizeof(job_cmd) - 1);
            job_cmd[sizeof(job_cmd) - 1] = '\0';

            remove_job(tab, job->job_id);

            char buffer[1024];
            ssize_t n;
            int status;
            int process_running = 1;

            fcntl(pipe_fd, F_SETFL, O_NONBLOCK);

            while (process_running)
            {
                while (XPending(state->display))
                {
                    XEvent event;
                    XNextEvent(state->display, &event);
                    if (event.type == KeyPress)
                    {
                        KeySym keysym;
                        char keybuf[32];
                        XLookupString(&event.xkey, keybuf, sizeof(keybuf), &keysym, NULL);

                        if (event.xkey.state & ControlMask)
                        {
                            if (keysym == XK_c)
                            {
                                state->interrupt_requested = 1;
                            }
                            else if (keysym == XK_z)
                            {
                                state->suspend_requested = 1;
                            }
                        }
                    }
                }

                if (state->interrupt_requested)
                {
                    state->interrupt_requested = 0;
                    kill(-pid, SIGINT);
                    char msg[] = "^C\n";
                    parse_ansi_codes(tab, msg, strlen(msg));
                    waitpid(pid, &status, 0);
                    close(pipe_fd);
                    tab->foreground_pid = 0;
                    tab->has_foreground = 0;
                    process_running = 0;
                    break;
                }

                if (state->suspend_requested)
                {
                    state->suspend_requested = 0;
                    kill(-pid, SIGTSTP);
                    int job_id = add_job(tab, pid, job_cmd, pipe_fd);
                    char msg[512];
                    snprintf(msg, sizeof(msg), "\n[%d]+ Stopped                 %.255s\n",
                             job_id, job_cmd);
                    parse_ansi_codes(tab, msg, strlen(msg));
                    tab->foreground_pid = 0;
                    tab->has_foreground = 0;
                    process_running = 0;
                    break;
                }

                pid_t result = waitpid(pid, &status, WNOHANG);
                if (result == pid)
                {
                    while ((n = read(pipe_fd, buffer, sizeof(buffer) - 1)) > 0)
                    {
                        buffer[n] = '\0';
                        parse_ansi_codes(tab, buffer, n);
                    }
                    close(pipe_fd);
                    process_running = 0;
                    break;
                }
                else if (result == -1)
                {
                    close(pipe_fd);
                    process_running = 0;
                    break;
                }

                while ((n = read(pipe_fd, buffer, sizeof(buffer) - 1)) > 0)
                {
                    buffer[n] = '\0';
                    parse_ansi_codes(tab, buffer, n);
                }

                draw_terminal(state);
                XFlush(state->display);
                usleep(10000);
            }

            tab->foreground_pid = 0;
            tab->has_foreground = 0;
        }
        add_to_history(tab, cmd);
        add_command_to_history(&state->p_history, cmd);
        return;
    }

    if (strncmp(cmd, "bg", 2) == 0)
    {
        if (tab->num_jobs == 0)
        {
            char msg[] = "bg: no current job\n";
            parse_ansi_codes(tab, msg, strlen(msg));
        }
        else
        {
            Job *job = &tab->jobs[tab->num_jobs - 1];

            if (!job->stopped)
            {
                char msg[] = "bg: job already running\n";
                parse_ansi_codes(tab, msg, strlen(msg));
            }
            else
            {
                char msg[512];
                snprintf(msg, sizeof(msg), "[%d]+ %.255s &\n", job->job_id, job->command);
                parse_ansi_codes(tab, msg, strlen(msg));

                kill(-job->pid, SIGCONT);
                job->stopped = 0;
            }
        }
        add_to_history(tab, cmd);
        add_command_to_history(&state->p_history, cmd);
        return;
    }

    char cmd_copy[MAX_CMD_LEN];
    strncpy(cmd_copy, cmd, MAX_CMD_LEN - 1);
    cmd_copy[MAX_CMD_LEN - 1] = '\0';

    char *first_word = strtok(cmd_copy, " \t\n");
    if (first_word && strcmp(first_word, "cd") == 0)
    {
        execute_cd_command(tab, cmd);
        add_to_history(tab, cmd);
        add_command_to_history(&state->p_history, cmd);
        return;
    }

    if (is_external_command(cmd))
    {
        execute_external_command(tab, cmd, state);
    }
    else
    {
        write(tab->pipe_in[1], cmd, strlen(cmd));
        write(tab->pipe_in[1], "\n", 1);
    }
    add_to_history(tab, cmd);
    add_command_to_history(&state->p_history, cmd);
    usleep(10000);
}

void parse_command(const char *cmd, char **argv)
{
    char cmd_copy[MAX_CMD_LEN];
    strncpy(cmd_copy, cmd, MAX_CMD_LEN - 1);
    cmd_copy[MAX_CMD_LEN - 1] = '\0';

    int argc = 0;
    char *token = strtok(cmd_copy, " \t\n");

    while (token != NULL && argc < MAX_ARGS - 1)
    {
        argv[argc++] = strdup(token);
        token = strtok(NULL, " \t\n");
    }
    argv[argc] = NULL;
}

void execute_external_command(Tab *tab, const char *cmd, TerminalState *state)
{
    if (has_redirection(cmd))
    {
        RedirectionInfo info;
        if (parse_redirection(cmd, &info) == 0)
        {
            char output[4096];
            int status = execute_with_redirection(&info, output, sizeof(output));

            if (strlen(output) > 0)
            {
                parse_ansi_codes(tab, output, strlen(output));
            }

            if (info.output_file && status == 0)
            {
                char msg[512];
                snprintf(msg, sizeof(msg), "[Output written to: %s]\n", info.output_file);
                parse_ansi_codes(tab, msg, strlen(msg));
            }
            else if (status == 127)
            {
                char msg[256];
                snprintf(msg, sizeof(msg), "%s: command not found\n", info.command);
                parse_ansi_codes(tab, msg, strlen(msg));
            }
            else if (status != 0 && strlen(output) == 0)
            {
                char msg[256];
                snprintf(msg, sizeof(msg), "[Command failed with exit code: %d]\n", status);
                parse_ansi_codes(tab, msg, strlen(msg));
            }

            free_redirection_info(&info);
        }
        else
        {
            char msg[] = "[Error parsing redirection]\n";
            parse_ansi_codes(tab, msg, strlen(msg));
        }
        return;
    }

    char *argv[MAX_ARGS];
    parse_command(cmd, argv);

    if (argv[0] == NULL)
        return;

    int pipefd[2];
    if (pipe(pipefd) == -1)
    {
        perror("pipe");
        return;
    }

    pid_t pid = fork();

    if (pid == 0)
    {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);

        setpgid(0, 0);

        execvp(argv[0], argv);

        char error_msg[256];
        snprintf(error_msg, sizeof(error_msg), "%s: command not found\n", argv[0]);
        write(STDERR_FILENO, error_msg, strlen(error_msg));
        exit(127);
    }
    else if (pid > 0)
    {
        close(pipefd[1]);

        tab->foreground_pid = pid;
        tab->has_foreground = 1;

        int flags = fcntl(pipefd[0], F_GETFL, 0);
        fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

        char buffer[1024];
        ssize_t n;
        int status;
        int process_running = 1;

        while (process_running)
        {
            while (XPending(state->display))
            {
                XEvent event;
                XNextEvent(state->display, &event);
                if (event.type == KeyPress)
                {
                    KeySym keysym;
                    char keybuf[32];
                    XLookupString(&event.xkey, keybuf, sizeof(keybuf), &keysym, NULL);

                    if (event.xkey.state & ControlMask)
                    {
                        if (keysym == XK_c)
                        {
                            state->interrupt_requested = 1;
                        }
                        else if (keysym == XK_z)
                        {
                            state->suspend_requested = 1;
                        }
                    }
                }
            }

            if (state->interrupt_requested)
            {
                state->interrupt_requested = 0;
                kill(-pid, SIGINT);
                char msg[] = "^C\n";
                parse_ansi_codes(tab, msg, strlen(msg));
                waitpid(pid, &status, 0);
                tab->foreground_pid = 0;
                tab->has_foreground = 0;
                process_running = 0;
                break;
            }

            if (state->suspend_requested)
            {
                state->suspend_requested = 0;

                kill(-pid, SIGTSTP);

                int job_id = add_job(tab, pid, cmd, pipefd[0]);

                char msg[512];
                snprintf(msg, sizeof(msg), "\n[%d]+ Stopped                 %.255s\n",
                         job_id, cmd);
                parse_ansi_codes(tab, msg, strlen(msg));

                tab->foreground_pid = 0;
                tab->has_foreground = 0;

                process_running = 0;

                for (int i = 0; argv[i] != NULL; i++)
                {
                    free(argv[i]);
                }
                return;
            }

            pid_t result = waitpid(pid, &status, WNOHANG);

            if (result == pid)
            {
                while ((n = read(pipefd[0], buffer, sizeof(buffer) - 1)) > 0)
                {
                    buffer[n] = '\0';
                    parse_ansi_codes(tab, buffer, n);
                }
                process_running = 0;
                break;
            }
            else if (result == -1)
            {
                process_running = 0;
                break;
            }

            while ((n = read(pipefd[0], buffer, sizeof(buffer) - 1)) > 0)
            {
                buffer[n] = '\0';
                parse_ansi_codes(tab, buffer, n);
            }

            draw_terminal(state);
            XFlush(state->display);

            usleep(10000);
        }

        close(pipefd[0]);

        tab->foreground_pid = 0;
        tab->has_foreground = 0;
    }

    for (int i = 0; argv[i] != NULL; i++)
    {
        free(argv[i]);
    }
}

void create_shell_process(Tab *tab, int tab_num)
{
    if (pipe(tab->pipe_in) == -1 || pipe(tab->pipe_out) == -1)
    {
        perror("pipe");
        return;
    }

    tab->pid = fork();

    if (tab->pid == 0)
    {
        close(tab->pipe_in[1]);
        close(tab->pipe_out[0]);

        dup2(tab->pipe_in[0], STDIN_FILENO);
        dup2(tab->pipe_out[1], STDOUT_FILENO);
        dup2(tab->pipe_out[1], STDERR_FILENO);

        close(tab->pipe_in[0]);
        close(tab->pipe_out[1]);

        setenv("TERM", "ansi", 1);
        execlp("/bin/bash", "/bin/bash", NULL);
        perror("execlp");
        exit(1);
    }

    close(tab->pipe_in[0]);
    close(tab->pipe_out[1]);

    fcntl(tab->pipe_out[0], F_SETFL, O_NONBLOCK);

    tab->raw_buffer_len = 0;
    tab->input_len = 0;
    tab->cursor_pos = 0;
    tab->multiline_mode = 0;
    tab->in_quotes = 0;
    tab->quote_char = '\0';
    tab->num_lines = 0;
    tab->scroll_offset = 0;
    tab->history_count = 0;
    tab->history_pos = -1;
    tab->active = 1;
    tab->foreground_pid = 0;
    tab->has_foreground = 0;
    tab->num_jobs = 0;
    tab->next_job_id = 1;
    snprintf(tab->name, sizeof(tab->name), "Tab %d", tab_num + 1);
}

void add_tab(TerminalState *state)
{
    if (state->num_tabs >= MAX_TABS)
        return;

    Tab *tab = &state->tabs[state->num_tabs];
    create_shell_process(tab, state->num_tabs);
    state->num_tabs++;
}

void close_tab(TerminalState *state, int tab_idx)
{
    if (state->num_tabs <= 1)
        return;

    Tab *tab = &state->tabs[tab_idx];
    close(tab->pipe_in[1]);
    close(tab->pipe_out[0]);
    kill(tab->pid, SIGTERM);
    waitpid(tab->pid, NULL, WNOHANG);

    for (int i = tab_idx; i < state->num_tabs - 1; i++)
    {
        state->tabs[i] = state->tabs[i + 1];
    }
    state->num_tabs--;

    for (int i = 0; i < state->num_tabs; i++)
    {
        snprintf(state->tabs[i].name, sizeof(state->tabs[i].name), "Tab %d", i + 1);
    }

    if (state->current_tab >= state->num_tabs)
    {
        state->current_tab = state->num_tabs - 1;
    }
}

void read_from_shell(Tab *tab)
{
    char buffer[1024];
    ssize_t n;

    while ((n = read(tab->pipe_out[0], buffer, sizeof(buffer) - 1)) > 0)
    {
        buffer[n] = '\0';
        parse_ansi_codes(tab, buffer, n);
    }

    if (tab->has_foreground && tab->foreground_pid > 0 && tab->foreground_pid != tab->pid)
    {
        int status;
        pid_t result = waitpid(tab->foreground_pid, &status, WNOHANG);
        if (result == tab->foreground_pid || result == -1)
        {
            tab->foreground_pid = 0;
            tab->has_foreground = 0;
        }
    }
}

void add_to_history(Tab *tab, const char *cmd)
{
    if (strlen(cmd) == 0)
        return;

    if (tab->history_count < MAX_HISTORY)
    {
        strncpy(tab->history[tab->history_count].cmd, cmd, MAX_INPUT_LEN - 1);
        tab->history[tab->history_count].cmd[MAX_INPUT_LEN - 1] = '\0';
        tab->history_count++;
    }
    else
    {
        memmove(tab->history, tab->history + 1, sizeof(HistoryEntry) * (MAX_HISTORY - 1));
        strncpy(tab->history[MAX_HISTORY - 1].cmd, cmd, MAX_INPUT_LEN - 1);
        tab->history[MAX_HISTORY - 1].cmd[MAX_INPUT_LEN - 1] = '\0';
    }
    tab->history_pos = -1;
}

int add_job(Tab *tab, pid_t pid, const char *cmd, int pipe_fd)
{
    if (tab->num_jobs >= MAX_JOBS)
        return -1;

    Job *job = &tab->jobs[tab->num_jobs];
    job->pid = pid;
    job->job_id = tab->next_job_id++;
    strncpy(job->command, cmd, sizeof(job->command) - 1);
    job->command[sizeof(job->command) - 1] = '\0';
    job->stopped = 1;
    job->pipe_fd = pipe_fd;

    tab->num_jobs++;
    return job->job_id;
}

void remove_job(Tab *tab, int job_id)
{
    for (int i = 0; i < tab->num_jobs; i++)
    {
        if (tab->jobs[i].job_id == job_id)
        {
            if (tab->jobs[i].pipe_fd >= 0)
            {
                close(tab->jobs[i].pipe_fd);
            }

            for (int j = i; j < tab->num_jobs - 1; j++)
            {
                tab->jobs[j] = tab->jobs[j + 1];
            }
            tab->num_jobs--;
            return;
        }
    }
}

Job *find_job_by_pid(Tab *tab, pid_t pid)
{
    for (int i = 0; i < tab->num_jobs; i++)
    {
        if (tab->jobs[i].pid == pid)
        {
            return &tab->jobs[i];
        }
    }
    return NULL;
}

void check_background_jobs(Tab *tab)
{
    for (int i = 0; i < tab->num_jobs; i++)
    {
        Job *job = &tab->jobs[i];
        int status;
        pid_t result = waitpid(job->pid, &status, WNOHANG);

        if (result == job->pid)
        {
            char msg[512];
            if (WIFEXITED(status))
            {
                snprintf(msg, sizeof(msg), "[%d]+ Done                    %.255s\n",
                         job->job_id, job->command);
            }
            else if (WIFSIGNALED(status))
            {
                snprintf(msg, sizeof(msg), "[%d]+ Terminated             %.255s\n",
                         job->job_id, job->command);
            }
            parse_ansi_codes(tab, msg, strlen(msg));
            remove_job(tab, job->job_id);
            i--;
        }
        else if (!job->stopped)
        {
            char buffer[1024];
            ssize_t n;
            if (job->pipe_fd >= 0)
            {
                while ((n = read(job->pipe_fd, buffer, sizeof(buffer) - 1)) > 0)
                {
                    buffer[n] = '\0';
                    parse_ansi_codes(tab, buffer, n);
                }
            }
        }
    }
}

void draw_tab_bar(TerminalState *state)
{
    XSetForeground(state->display, state->gc, state->colors[COLOR_BLACK]);
    XFillRectangle(state->display, state->window, state->gc, 0, 0, state->window_width, TAB_HEIGHT);

    int x = 10;
    int y = 20;

    for (int i = 0; i < state->num_tabs; i++)
    {
        char label[64];
        if (i == state->current_tab)
        {
            snprintf(label, sizeof(label), " %s [x]", state->tabs[i].name);
        }
        else
        {
            snprintf(label, sizeof(label), " %s", state->tabs[i].name);
        }

        int label_width = strlen(label) * state->char_width;

        if (i == state->current_tab)
        {
            XSetForeground(state->display, state->gc, state->colors[COLOR_WHITE]);
            XFillRectangle(state->display, state->window, state->gc,
                           x - 4, y - (state->char_height - 4) - 2, label_width + 8, state->char_height + 4);
            XSetForeground(state->display, state->gc, state->colors[COLOR_BLACK]);
        }
        else
        {
            XSetForeground(state->display, state->gc, state->colors[COLOR_WHITE]);
        }

        XDrawString(state->display, state->window, state->gc, x, y, label, strlen(label));

        x += label_width + state->char_width;
    }

    XSetForeground(state->display, state->gc, state->colors[COLOR_WHITE]);
    XDrawLine(state->display, state->window, state->gc, 0, TAB_HEIGHT, state->window_width, TAB_HEIGHT);
}

void draw_terminal(TerminalState *state)
{
    XSetForeground(state->display, state->gc, state->colors[COLOR_BLACK]);
    XFillRectangle(state->display, state->window, state->gc, 0, 0, state->window_width, state->window_height);

    if (state->num_tabs == 0)
        return;

    draw_tab_bar(state);

    Tab *tab = &state->tabs[state->current_tab];

    if (tab->scroll_offset > 0)
    {
        char scroll_info[32];
        snprintf(scroll_info, sizeof(scroll_info), "↑ Scrollback: %d lines", tab->scroll_offset);
        XSetForeground(state->display, state->gc, state->colors[COLOR_YELLOW]);
        XDrawString(state->display, state->window, state->gc,
                    state->window_width - 200, 20, scroll_info, strlen(scroll_info));
    }

    if (tab->has_foreground)
    {
        char fg_info[64];
        snprintf(fg_info, sizeof(fg_info), "[Running: PID %d] (Ctrl+C=interrupt, Ctrl+Z=suspend)",
                 tab->foreground_pid);
        XSetForeground(state->display, state->gc, state->colors[COLOR_BRIGHT_YELLOW]);
        XDrawString(state->display, state->window, state->gc,
                    10, state->window_height - state->char_height - 5,
                    fg_info, strlen(fg_info));
    }
    else if (tab->num_jobs > 0)
    {
        char bg_info[64];
        snprintf(bg_info, sizeof(bg_info), "[%d background job%s] (type 'jobs' to list)",
                 tab->num_jobs, tab->num_jobs > 1 ? "s" : "");
        XSetForeground(state->display, state->gc, state->colors[COLOR_BRIGHT_CYAN]);
        XDrawString(state->display, state->window, state->gc,
                    10, state->window_height - state->char_height - 5,
                    bg_info, strlen(bg_info));
    }

    int y = TAB_HEIGHT + 20;
    int lines_visible = (state->window_height - TAB_HEIGHT - 40) / state->char_height;
    int start_line = tab->num_lines - lines_visible - tab->scroll_offset;
    if (start_line < 0)
        start_line = 0;

    for (int i = start_line; i < tab->num_lines && y < state->window_height - 30; i++)
    {
        Line *line = &tab->lines[i];

        XSetForeground(state->display, state->gc, state->colors[line->style.fg_color]);

        if (state->fontset)
        {
            XmbDrawString(state->display, state->window, state->fontset, state->gc,
                          10, y, line->text, strlen(line->text));
        }
        else
        {
            XDrawString(state->display, state->window, state->gc,
                        10, y, line->text, strlen(line->text));
        }
        y += state->char_height;
    }

    int prompt_y = y;
    if (prompt_y > state->window_height - 10)
        prompt_y = state->window_height - 10;

    if (state->search_mode)
    {
        XSetForeground(state->display, state->gc, state->colors[COLOR_BRIGHT_CYAN]);
        const char *search_prompt = "(reverse-i-search): ";
        int prompt_len = strlen(search_prompt);

        if (state->fontset)
        {
            XmbDrawString(state->display, state->window, state->fontset, state->gc,
                          10, prompt_y, search_prompt, prompt_len);
        }
        else
        {
            XDrawString(state->display, state->window, state->gc,
                        10, prompt_y, search_prompt, prompt_len);
        }

        if (state->search_term_len > 0)
        {
            XSetForeground(state->display, state->gc, state->colors[COLOR_WHITE]);
            int search_x = 10 + (prompt_len * state->char_width);

            if (state->fontset)
            {
                XmbDrawString(state->display, state->window, state->fontset, state->gc,
                              search_x, prompt_y, state->search_term, state->search_term_len);
            }
            else
            {
                XDrawString(state->display, state->window, state->gc,
                            search_x, prompt_y, state->search_term, state->search_term_len);
            }
        }

        int cursor_x = 10 + ((prompt_len + state->search_term_len) * state->char_width);
        XSetForeground(state->display, state->gc, state->colors[COLOR_BRIGHT_GREEN]);
        XFillRectangle(state->display, state->window, state->gc,
                       cursor_x, prompt_y - state->char_height + 4,
                       state->char_width, state->char_height);
    }
    else
    {
        XSetForeground(state->display, state->gc, state->colors[COLOR_BRIGHT_MAGENTA]);
        const char *prompt_prefix = "durgesh@myterm: ";
        int prompt_prefix_len = strlen(prompt_prefix);

        if (state->fontset)
        {
            XmbDrawString(state->display, state->window, state->fontset, state->gc,
                          10, prompt_y, prompt_prefix, prompt_prefix_len);
        }
        else
        {
            XDrawString(state->display, state->window, state->gc,
                        10, prompt_y, prompt_prefix, prompt_prefix_len);
        }

        if (tab->input_len > 0)
        {
            XSetForeground(state->display, state->gc, state->colors[COLOR_WHITE]);
            int input_x = 10 + (prompt_prefix_len * state->char_width);

            if (state->fontset)
            {
                XmbDrawString(state->display, state->window, state->fontset, state->gc,
                              input_x, prompt_y, tab->input, tab->input_len);
            }
            else
            {
                XDrawString(state->display, state->window, state->gc,
                            input_x, prompt_y, tab->input, tab->input_len);
            }
        }

        int cursor_x = 10 + ((prompt_prefix_len + tab->cursor_pos) * state->char_width);
        XSetForeground(state->display, state->gc, state->colors[COLOR_BRIGHT_GREEN]);
        XFillRectangle(state->display, state->window, state->gc,
                       cursor_x, prompt_y - state->char_height + 4,
                       state->char_width, state->char_height);
    }

    if (tab->in_quotes)
    {
        char quote_indicator[5];
        snprintf(quote_indicator, sizeof(quote_indicator), "[%c]", tab->quote_char);
        XSetForeground(state->display, state->gc, state->colors[COLOR_YELLOW]);
        XDrawString(state->display, state->window, state->gc,
                    state->window_width - 40, state->window_height - 10,
                    quote_indicator, strlen(quote_indicator));
    }
}

void handle_keypress(TerminalState *state, XKeyEvent *event)
{
    char buffer[32];
    KeySym keysym;
    Status status;

    static XIC xic = NULL;
    if (!xic)
    {
        XIM xim = XOpenIM(state->display, NULL, NULL, NULL);
        if (xim)
        {
            xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                            XNClientWindow, state->window, NULL);
        }
    }

    int len;
    if (xic)
    {
        len = XmbLookupString(xic, event, buffer, sizeof(buffer) - 1, &keysym, &status);
    }
    else
    {
        len = XLookupString(event, buffer, sizeof(buffer) - 1, &keysym, NULL);
    }

    if (len > 0)
        buffer[len] = '\0';

    if (state->num_tabs == 0)
        return;

    Tab *tab = &state->tabs[state->current_tab];

    if (state->search_mode)
    {
        if (keysym == XK_Escape || (event->state & ControlMask && keysym == XK_c))
        {
            state->search_mode = 0;
            state->search_term[0] = '\0';
            state->search_term_len = 0;
            draw_terminal(state);
            return;
        }

        if (keysym == XK_Return)
        {
            char result[MAX_INPUT_LEN];

            if (search_exact_match(&state->p_history, state->search_term, result, sizeof(result)))
            {
                char output[MAX_INPUT_LEN + 100];
                snprintf(output, sizeof(output), "Exact match found:\n%s\n", result);
                parse_ansi_codes(tab, output, strlen(output));

                strncpy(tab->input, result, MAX_INPUT_LEN - 1);
                tab->input[MAX_INPUT_LEN - 1] = '\0';
                tab->input_len = strlen(tab->input);
                tab->cursor_pos = tab->input_len;
            }
            else
            {
                char (*fuzzy_results)[MAX_INPUT_LEN] = malloc(10 * sizeof(*fuzzy_results));
                int fuzzy_count = search_fuzzy_match(&state->p_history, state->search_term,
                                                     fuzzy_results, 10);

                if (fuzzy_count > 0)
                {
                    char output[MAX_BUFFER];
                    int written = snprintf(output, sizeof(output),
                                           "No exact match. Found %d partial match(es):\n",
                                           fuzzy_count);

                    for (int i = 0; i < fuzzy_count && written < MAX_BUFFER - 100; i++)
                    {
                        written += snprintf(output + written, sizeof(output) - written,
                                            "  %d: %s\n", i + 1, fuzzy_results[i]);
                    }

                    parse_ansi_codes(tab, output, strlen(output));

                    strncpy(tab->input, fuzzy_results[0], MAX_INPUT_LEN - 1);
                    tab->input[MAX_INPUT_LEN - 1] = '\0';
                    tab->input_len = strlen(tab->input);
                    tab->cursor_pos = tab->input_len;
                }
                else
                {
                    char output[] = "No match for search term in history\n";
                    parse_ansi_codes(tab, output, strlen(output));
                }

                free(fuzzy_results);
            }

            state->search_mode = 0;
            state->search_term[0] = '\0';
            state->search_term_len = 0;
            draw_terminal(state);
            return;
        }

        if (keysym == XK_BackSpace)
        {
            if (state->search_term_len > 0)
            {
                state->search_term_len--;
                state->search_term[state->search_term_len] = '\0';
            }
            draw_terminal(state);
            return;
        }

        if (len > 0 && state->search_term_len < MAX_INPUT_LEN - 1)
        {
            memcpy(state->search_term + state->search_term_len, buffer, len);
            state->search_term_len += len;
            state->search_term[state->search_term_len] = '\0';
            draw_terminal(state);
        }
        return;
    }

    if (event->state & ControlMask)
    {
        if (keysym == XK_r)
        {
            state->search_mode = 1;
            state->search_term[0] = '\0';
            state->search_term_len = 0;
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_t)
        {
            add_tab(state);
            state->current_tab = state->num_tabs - 1;
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_w)
        {
            close_tab(state, state->current_tab);
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_c)
        {
            if (tab->has_foreground)
            {
                state->interrupt_requested = 1;
            }
            else
            {
                if (strlen(tab->input) > 0)
                {
                    tab->input_len = 0;
                    tab->cursor_pos = 0;
                    tab->input[0] = '\0';
                }
            }
            tab->multiline_mode = 0;
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_a)
        {
            tab->cursor_pos = 0;
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_e)
        {
            tab->cursor_pos = tab->input_len;
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_v)
        {
            XConvertSelection(state->display, state->clipboard, state->utf8_string,
                              state->clipboard, state->window, CurrentTime);
            return;
        }
        else if (keysym == XK_c && (event->state & ShiftMask))
        {
            if (strlen(tab->input) > 0)
            {
                XSetSelectionOwner(state->display, state->clipboard, state->window, CurrentTime);
                if (state->clipboard_text)
                {
                    free(state->clipboard_text);
                }
                state->clipboard_text = strdup(tab->input);
            }
            return;
        }
        else if (keysym == XK_l)
        {
            tab->num_lines = 0;
            tab->scroll_offset = 0;
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_d)
        {
            if (tab->multiline_mode && strlen(tab->input) > 0)
            {
                tab->multiline_mode = 0;

                char *line_start = tab->input;
                char *line_end = strchr(line_start, '\n');

                while (line_start && *line_start)
                {
                    if (line_end)
                    {
                        int line_len = line_end - line_start;
                        char line_buf[512];
                        if (line_len > 480)
                            line_len = 480;
                        if (line_len > 0)
                        {
                            snprintf(line_buf, sizeof(line_buf), "durgesh@myterm: %.*s", line_len, line_start);
                        }
                        else
                        {
                            snprintf(line_buf, sizeof(line_buf), "durgesh@myterm: ");
                        }

                        if (tab->num_lines < SCROLLBACK_LINES)
                        {
                            strncpy(tab->lines[tab->num_lines].text, line_buf, 511);
                            tab->lines[tab->num_lines].style.fg_color = COLOR_GREEN;
                            tab->lines[tab->num_lines].style.bg_color = COLOR_BLACK;
                            tab->num_lines++;
                        }
                        line_start = line_end + 1;
                        line_end = strchr(line_start, '\n');
                    }
                    else
                    {
                        char line_buf[512];
                        int line_len = strlen(line_start);
                        if (line_len > 480)
                            line_len = 480;
                        snprintf(line_buf, sizeof(line_buf), "durgesh@myterm: %.*s", line_len, line_start);
                        if (tab->num_lines < SCROLLBACK_LINES)
                        {
                            strncpy(tab->lines[tab->num_lines].text, line_buf, 511);
                            tab->lines[tab->num_lines].style.fg_color = COLOR_GREEN;
                            tab->lines[tab->num_lines].style.bg_color = COLOR_BLACK;
                            tab->num_lines++;
                        }
                        break;
                    }
                }

                send_to_shell(tab, tab->input, state);
                tab->input_len = 0;
                tab->cursor_pos = 0;
                tab->input[0] = '\0';
                tab->scroll_offset = 0;
                draw_terminal(state);
            }
            return;
        }
        else if (keysym == XK_m)
        {
            tab->multiline_mode = !tab->multiline_mode;
            draw_terminal(state);
            return;
        }
        else if (keysym == XK_z)
        {
            if (tab->has_foreground)
            {
                state->suspend_requested = 1;
            }
            return;
        }
    }

    if (keysym == XK_Return)
    {
        int quote_count_single = 0, quote_count_double = 0;
        int in_escape = 0;

        for (int i = 0; i < tab->input_len; i++)
        {
            if (tab->input[i] == '\\' && !in_escape)
            {
                in_escape = 1;
                continue;
            }
            if (tab->input[i] == '"' && !in_escape)
            {
                quote_count_double++;
            }
            else if (tab->input[i] == '\'' && !in_escape)
            {
                quote_count_single++;
            }
            in_escape = 0;
        }

        int has_unclosed_quotes = (quote_count_double % 2 != 0) || (quote_count_single % 2 != 0);

        if (has_unclosed_quotes)
        {
            if (!tab->in_quotes)
            {
                tab->in_quotes = 1;
                tab->quote_char = (quote_count_double % 2 != 0) ? '"' : '\'';
            }
            if (tab->input_len < MAX_INPUT_LEN - 1)
            {
                if (tab->cursor_pos < tab->input_len)
                {
                    memmove(tab->input + tab->cursor_pos + 1,
                            tab->input + tab->cursor_pos,
                            tab->input_len - tab->cursor_pos + 1);
                }
                tab->input[tab->cursor_pos] = '\n';
                tab->input_len++;
                tab->cursor_pos++;
                tab->input[tab->input_len] = '\0';
            }
            draw_terminal(state);
            return;
        }

        if (tab->multiline_mode && !has_unclosed_quotes)
        {
            if (tab->input_len < MAX_INPUT_LEN - 1)
            {
                if (tab->cursor_pos < tab->input_len)
                {
                    memmove(tab->input + tab->cursor_pos + 1,
                            tab->input + tab->cursor_pos,
                            tab->input_len - tab->cursor_pos + 1);
                }
                tab->input[tab->cursor_pos] = '\n';
                tab->input_len++;
                tab->cursor_pos++;
                tab->input[tab->input_len] = '\0';
            }
            draw_terminal(state);
        }
        else
        {
            tab->in_quotes = 0;
            tab->quote_char = '\0';

            if (strlen(tab->input) > 0)
            {
                char echoed[600];
                size_t max_echo = 570;
                if (strlen(tab->input) > max_echo)
                {
                    snprintf(echoed, sizeof(echoed), "durgesh@myterm: %.570s", tab->input);
                }
                else
                {
                    snprintf(echoed, sizeof(echoed), "durgesh@myterm: %.580s", tab->input);
                }
                if (tab->num_lines < SCROLLBACK_LINES)
                {
                    strncpy(tab->lines[tab->num_lines].text, echoed, 511);
                    tab->lines[tab->num_lines].style.fg_color = COLOR_GREEN;
                    tab->lines[tab->num_lines].style.bg_color = COLOR_BLACK;
                    tab->lines[tab->num_lines].style.bold = 0;
                    tab->lines[tab->num_lines].style.underline = 0;
                    tab->num_lines++;
                }
                else
                {
                    memmove(tab->lines, tab->lines + 1, sizeof(Line) * (SCROLLBACK_LINES - 1));
                    strncpy(tab->lines[SCROLLBACK_LINES - 1].text, echoed, 511);
                    tab->lines[SCROLLBACK_LINES - 1].style.fg_color = COLOR_GREEN;
                }
            }
            send_to_shell(tab, tab->input, state);
            tab->input_len = 0;
            tab->cursor_pos = 0;
            tab->input[0] = '\0';
            tab->scroll_offset = 0;
            draw_terminal(state);
        }
    }
    else if (keysym == XK_BackSpace)
    {
        if (tab->cursor_pos > 0)
        {
            int delete_pos = tab->cursor_pos - 1;
            while (delete_pos > 0 && (tab->input[delete_pos] & 0xC0) == 0x80)
            {
                delete_pos--;
            }
            int bytes_to_delete = tab->cursor_pos - delete_pos;

            memmove(tab->input + delete_pos, tab->input + tab->cursor_pos,
                    tab->input_len - tab->cursor_pos + 1);
            tab->input_len -= bytes_to_delete;
            tab->cursor_pos = delete_pos;
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Up)
    {
        if (!tab->multiline_mode && tab->history_count > 0)
        {
            if (tab->history_pos == -1)
            {
                tab->history_pos = tab->history_count - 1;
            }
            else if (tab->history_pos > 0)
            {
                tab->history_pos--;
            }
            strncpy(tab->input, tab->history[tab->history_pos].cmd, MAX_INPUT_LEN - 1);
            tab->input[MAX_INPUT_LEN - 1] = '\0';
            tab->input_len = strlen(tab->input);
            tab->cursor_pos = tab->input_len;
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Down)
    {
        if (!tab->multiline_mode && tab->history_pos != -1)
        {
            tab->history_pos++;
            if (tab->history_pos >= tab->history_count)
            {
                tab->history_pos = -1;
                tab->input[0] = '\0';
                tab->input_len = 0;
                tab->cursor_pos = 0;
            }
            else
            {
                strncpy(tab->input, tab->history[tab->history_pos].cmd, MAX_INPUT_LEN - 1);
                tab->input[MAX_INPUT_LEN - 1] = '\0';
                tab->input_len = strlen(tab->input);
                tab->cursor_pos = tab->input_len;
            }
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Left)
    {
        if (tab->cursor_pos > 0)
        {
            tab->cursor_pos--;
            while (tab->cursor_pos > 0 && (tab->input[tab->cursor_pos] & 0xC0) == 0x80)
            {
                tab->cursor_pos--;
            }
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Right)
    {
        if (tab->cursor_pos < tab->input_len)
        {
            tab->cursor_pos++;
            while (tab->cursor_pos < tab->input_len &&
                   (tab->input[tab->cursor_pos] & 0xC0) == 0x80)
            {
                tab->cursor_pos++;
            }
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Delete)
    {
        if (tab->cursor_pos < tab->input_len)
        {
            int delete_end = tab->cursor_pos + 1;
            while (delete_end < tab->input_len &&
                   (tab->input[delete_end] & 0xC0) == 0x80)
            {
                delete_end++;
            }
            int bytes_to_delete = delete_end - tab->cursor_pos;

            memmove(tab->input + tab->cursor_pos, tab->input + delete_end,
                    tab->input_len - delete_end + 1);
            tab->input_len -= bytes_to_delete;
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Page_Up)
    {
        tab->scroll_offset += 5;
        if (tab->scroll_offset > tab->num_lines)
        {
            tab->scroll_offset = tab->num_lines;
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Page_Down)
    {
        tab->scroll_offset -= 5;
        if (tab->scroll_offset < 0)
        {
            tab->scroll_offset = 0;
        }
        draw_terminal(state);
    }
    else if (keysym == XK_Tab && !(event->state & ControlMask))
    {
        state->current_tab = (state->current_tab + 1) % state->num_tabs;
        draw_terminal(state);
    }
    else if (keysym >= XK_F1 && keysym <= XK_F10)
    {
        int tab_num = keysym - XK_F1;
        if (tab_num < state->num_tabs)
        {
            state->current_tab = tab_num;
            draw_terminal(state);
        }
    }
    else if (len > 0)
    {
        if (tab->input_len + len < MAX_INPUT_LEN - 1)
        {
            if (tab->cursor_pos < tab->input_len)
            {
                memmove(tab->input + tab->cursor_pos + len,
                        tab->input + tab->cursor_pos,
                        tab->input_len - tab->cursor_pos + 1);
            }
            memcpy(tab->input + tab->cursor_pos, buffer, len);
            tab->input_len += len;
            tab->cursor_pos += len;
            tab->input[tab->input_len] = '\0';
        }
        draw_terminal(state);
    }
}

void handle_selection_request(TerminalState *state, XSelectionRequestEvent *request)
{
    XSelectionEvent response;
    response.type = SelectionNotify;
    response.display = request->display;
    response.requestor = request->requestor;
    response.selection = request->selection;
    response.target = request->target;
    response.time = request->time;
    response.property = None;

    Atom xa_string = XInternAtom(state->display, "STRING", False);

    if (request->target == state->utf8_string && state->clipboard_text)
    {
        XChangeProperty(request->display, request->requestor, request->property,
                        state->utf8_string, 8, PropModeReplace,
                        (unsigned char *)state->clipboard_text, strlen(state->clipboard_text));
        response.property = request->property;
    }
    else if (request->target == xa_string && state->clipboard_text)
    {
        XChangeProperty(request->display, request->requestor, request->property,
                        xa_string, 8, PropModeReplace,
                        (unsigned char *)state->clipboard_text, strlen(state->clipboard_text));
        response.property = request->property;
    }

    XSendEvent(request->display, request->requestor, False, 0, (XEvent *)&response);
}

void handle_selection_notify(TerminalState *state, XSelectionEvent *event)
{
    if (event->property == None)
        return;

    Tab *tab = &state->tabs[state->current_tab];

    Atom actual_type;
    int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char *data = NULL;

    if (XGetWindowProperty(state->display, state->window, state->clipboard,
                           0, 8192, False, AnyPropertyType,
                           &actual_type, &actual_format, &nitems, &bytes_after,
                           &data) == Success &&
        data)
    {

        int paste_len = nitems;
        if (tab->input_len + paste_len < MAX_INPUT_LEN - 1)
        {
            if (tab->cursor_pos < tab->input_len)
            {
                memmove(tab->input + tab->cursor_pos + paste_len,
                        tab->input + tab->cursor_pos,
                        tab->input_len - tab->cursor_pos + 1);
            }
            memcpy(tab->input + tab->cursor_pos, data, paste_len);
            tab->input_len += paste_len;
            tab->cursor_pos += paste_len;
            tab->input[tab->input_len] = '\0';
            draw_terminal(state);
        }

        XFree(data);
        XDeleteProperty(state->display, state->window, state->clipboard);
    }
}

void handle_mouse(TerminalState *state, XButtonEvent *event)
{
    if (event->y < TAB_HEIGHT)
    {
        int x = 10;
        for (int i = 0; i < state->num_tabs; i++)
        {
            char label[64];
            if (i == state->current_tab)
            {
                snprintf(label, sizeof(label), " %s [x]", state->tabs[i].name);
            }
            else
            {
                snprintf(label, sizeof(label), " %s", state->tabs[i].name);
            }

            int label_width = strlen(label) * state->char_width;

            if (event->x >= x && event->x < x + label_width)
            {
                if (i == state->current_tab)
                {
                    int name_len = strlen(state->tabs[i].name);
                    int close_start = x + (name_len + 2) * state->char_width;
                    int close_end = close_start + 3 * state->char_width;

                    if (event->x >= close_start && event->x <= close_end)
                    {
                        close_tab(state, i);
                        draw_terminal(state);
                        return;
                    }
                }
                state->current_tab = i;
                draw_terminal(state);
                return;
            }
            x += label_width + state->char_width;
        }
    }
}

void cleanup(TerminalState *state)
{
    for (int i = 0; i < state->num_tabs; i++)
    {
        if (state->tabs[i].active)
        {
            close(state->tabs[i].pipe_in[1]);
            close(state->tabs[i].pipe_out[0]);
            kill(state->tabs[i].pid, SIGTERM);
            waitpid(state->tabs[i].pid, NULL, 0);
        }
    }

    free_history(&state->p_history);

    if (state->clipboard_text)
    {
        free(state->clipboard_text);
    }
    if (state->font)
        XFreeFont(state->display, state->font);
    if (state->fontset)
        XFreeFontSet(state->display, state->fontset);
    XFreeGC(state->display, state->gc);
    XDestroyWindow(state->display, state->window);
    XCloseDisplay(state->display);
}

int main()
{
    TerminalState state = {0};

    init_x11(&state);
    add_tab(&state);

    XEvent event;
    draw_terminal(&state);

    while (1)
    {
        for (int i = 0; i < state.num_tabs; i++)
        {
            read_from_shell(&state.tabs[i]);
            check_background_jobs(&state.tabs[i]);
        }

        while (XPending(state.display))
        {
            XNextEvent(state.display, &event);

            switch (event.type)
            {
            case Expose:
                draw_terminal(&state);
                break;

            case KeyPress:
                handle_keypress(&state, &event.xkey);
                break;

            case ButtonPress:
                handle_mouse(&state, &event.xbutton);
                break;

            case SelectionRequest:
                handle_selection_request(&state, &event.xselectionrequest);
                break;

            case SelectionNotify:
                handle_selection_notify(&state, &event.xselection);
                break;

            case ConfigureNotify:
                if (event.xconfigure.width != state.window_width ||
                    event.xconfigure.height != state.window_height)
                {
                    state.window_width = event.xconfigure.width;
                    state.window_height = event.xconfigure.height;
                    draw_terminal(&state);
                }
                break;

            case DestroyNotify:
                cleanup(&state);
                return 0;
            }
        }

        draw_terminal(&state);
        usleep(50000);
    }

    cleanup(&state);
    return 0;
}