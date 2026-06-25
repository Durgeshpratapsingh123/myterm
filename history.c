#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "history.h"

#define MAX_CMD_LEN 1024
#define MAX_INPUT_LEN (MAX_CMD_LEN * 4)

static void get_history_path(char *path, size_t max_len) {
    const char *home = getenv("HOME");
    if (home) {
        snprintf(path, max_len, "%s/%s", home, HISTORY_FILE);
    } else {
        snprintf(path, max_len, "%s", HISTORY_FILE);
    }
}

void init_history(PersistentHistory *hist) {
    if (!hist) return;
    
    hist->count = 0;
    hist->capacity = MAX_HISTORY_PERSISTENT;
    hist->current_index = 0;
  
    hist->commands = (char **)calloc(MAX_HISTORY_PERSISTENT, sizeof(char *));
    if (!hist->commands) {
        fprintf(stderr, "Failed to allocate history memory\n");
        return;
    }
    
    char path[512];
    get_history_path(path, sizeof(path));
    
    FILE *fp = fopen(path, "r");
    if (!fp) {
        return; 
    }
    
    char line[MAX_INPUT_LEN];
    while (fgets(line, sizeof(line), fp) && hist->count < MAX_HISTORY_PERSISTENT) {
        size_t len = strlen(line);
        if (len > 0 && line[len-1] == '\n') {
            line[len-1] = '\0';
            len--;
        }
    
        if (len > 0) {
            hist->commands[hist->count] = strdup(line);
            if (hist->commands[hist->count]) {
                hist->count++;
            }
        }
    }
    
    fclose(fp);
}

void free_history(PersistentHistory *hist) {
    if (!hist || !hist->commands) return;
    
    for (int i = 0; i < hist->count; i++) {
        if (hist->commands[i]) {
            free(hist->commands[i]);
        }
    }
    free(hist->commands);
    hist->commands = NULL;
    hist->count = 0;
}

void save_history(PersistentHistory *hist) {
    if (!hist || !hist->commands) return;
    
    char path[512];
    get_history_path(path, sizeof(path));
    
    FILE *fp = fopen(path, "w");
    if (!fp) {
        return;
    }
    
    for (int i = 0; i < hist->count; i++) {
        if (hist->commands[i]) {
            fprintf(fp, "%s\n", hist->commands[i]);
        }
    }
    
    fclose(fp);
}

void add_command_to_history(PersistentHistory *hist, const char *cmd) {
    if (!hist || !hist->commands || !cmd || strlen(cmd) == 0) return;
    
    if (hist->count > 0 && hist->commands[hist->count - 1] && 
        strcmp(hist->commands[hist->count - 1], cmd) == 0) {
        return;
    }
    
    if (hist->count < MAX_HISTORY_PERSISTENT) {
        hist->commands[hist->count] = strdup(cmd);
        if (hist->commands[hist->count]) {
            hist->count++;
        }
    } else {
        if (hist->commands[0]) {
            free(hist->commands[0]);
        }
        memmove(hist->commands, hist->commands + 1, 
                sizeof(char *) * (MAX_HISTORY_PERSISTENT - 1));
        hist->commands[MAX_HISTORY_PERSISTENT - 1] = strdup(cmd);
    }
    
    save_history(hist);
}

void display_history(PersistentHistory *hist, int n, char *output, int max_output) {
    if (!hist || !hist->commands) {
        snprintf(output, max_output, "History not initialized\n");
        return;
    }
    
    output[0] = '\0';
    
    if (hist->count == 0) {
        snprintf(output, max_output, "No commands in history\n");
        return;
    }
    
    int start = (hist->count > n) ? (hist->count - n) : 0;
    int written = 0;
    
    for (int i = start; i < hist->count && written < max_output - 100; i++) {
        if (!hist->commands[i]) continue;
        
        char line[MAX_INPUT_LEN + 20];
        snprintf(line, sizeof(line), "%5d  %s\n", i + 1, hist->commands[i]);
        
        int line_len = strlen(line);
        if (written + line_len < max_output - 1) {
            strcat(output, line);
            written += line_len;
        } else {
            break;
        }
    }
}

int search_exact_match(PersistentHistory *hist, const char *search_term, 
                       char *result, int max_result) {
    if (!hist || !hist->commands || !search_term) return 0;

    for (int i = hist->count - 1; i >= 0; i--) {
        if (hist->commands[i] && strcmp(hist->commands[i], search_term) == 0) {
            strncpy(result, hist->commands[i], max_result - 1);
            result[max_result - 1] = '\0';
            return 1; 
        }
    }
    return 0; 
}

int longest_common_substring(const char *str1, const char *str2) {
    int len1 = strlen(str1);
    int len2 = strlen(str2);
    
    if (len1 == 0 || len2 == 0) return 0;

    int **dp = (int **)malloc((len1 + 1) * sizeof(int *));
    for (int i = 0; i <= len1; i++) {
        dp[i] = (int *)calloc(len2 + 1, sizeof(int));
    }
    
    int max_len = 0;
    
    for (int i = 1; i <= len1; i++) {
        for (int j = 1; j <= len2; j++) {
            if (str1[i-1] == str2[j-1]) {
                dp[i][j] = dp[i-1][j-1] + 1;
                if (dp[i][j] > max_len) {
                    max_len = dp[i][j];
                }
            }
        }
    }

    for (int i = 0; i <= len1; i++) {
        free(dp[i]);
    }
    free(dp);
    
    return max_len;
}

int search_fuzzy_match(PersistentHistory *hist, const char *search_term, 
                       char (*results)[MAX_INPUT_LEN], int max_results) {
    if (!hist || !hist->commands || hist->count == 0 || !search_term) return 0;
    
    typedef struct {
        int index;
        int match_len;
    } Match;
    
    Match *matches = (Match *)malloc(hist->count * sizeof(Match));
    if (!matches) return 0;
    
    int max_match_len = 0;
    
    for (int i = 0; i < hist->count; i++) {
        if (!hist->commands[i]) {
            matches[i].index = i;
            matches[i].match_len = 0;
            continue;
        }
        
        int match_len = longest_common_substring(search_term, hist->commands[i]);
        matches[i].index = i;
        matches[i].match_len = match_len;
        
        if (match_len > max_match_len) {
            max_match_len = match_len;
        }
    }
  
    if (max_match_len <= 2) {
        free(matches);
        return 0;
    }
    
    int result_count = 0;
    for (int i = hist->count - 1; i >= 0 && result_count < max_results; i--) {
        if (matches[i].match_len == max_match_len && hist->commands[i]) {
            strncpy(results[result_count], hist->commands[i], MAX_INPUT_LEN - 1);
            results[result_count][MAX_INPUT_LEN - 1] = '\0';
            result_count++;
        }
    }
    
    free(matches);
    return result_count;
}