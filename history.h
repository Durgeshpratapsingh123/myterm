#ifndef HISTORY_H
#define HISTORY_H

#define MAX_HISTORY_PERSISTENT 10000
#define MAX_HISTORY_DISPLAY 1000
#define HISTORY_FILE ".myterm_history"
#define MAX_CMD_LEN 1024
#define MAX_INPUT_LEN (MAX_CMD_LEN * 4)

typedef struct {
    char **commands;  
    int count;
    int capacity;
    int current_index;
} PersistentHistory;

void init_history(PersistentHistory *hist);

void free_history(PersistentHistory *hist);

void save_history(PersistentHistory *hist);

void add_command_to_history(PersistentHistory *hist, const char *cmd);

void display_history(PersistentHistory *hist, int n, char *output, int max_output);

int search_exact_match(PersistentHistory *hist, const char *search_term, char *result, int max_result);

int longest_common_substring(const char *str1, const char *str2);

int search_fuzzy_match(PersistentHistory *hist, const char *search_term, char (*results)[MAX_INPUT_LEN], int max_results);

#endif 