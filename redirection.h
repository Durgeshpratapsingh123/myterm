#ifndef REDIRECTION_H
#define REDIRECTION_H

#include <sys/types.h>

typedef struct {
    char *command;          
    char *input_file;       
    char *output_file;      
    int append_mode;         
} RedirectionInfo;

/**
 * Parse a command string to extract redirection information
 * @param cmd: The original command string
 * @param info: Pointer to RedirectionInfo structure to fill
 * @return: 0 on success, -1 on error
 */

int parse_redirection(const char *cmd, RedirectionInfo *info);

/**
 * Execute a command with input/output redirection
 * @param info: RedirectionInfo structure with parsed command and redirections
 * @param output_buffer: Buffer to store command output
 * @param buffer_size: Size of output buffer
 * @return: Exit status of command, -1 on error
 */
int execute_with_redirection(RedirectionInfo *info, char *output_buffer, size_t buffer_size);

/**
 * Free memory allocated in RedirectionInfo structure
 * @param info: Pointer to RedirectionInfo structure
 */
void free_redirection_info(RedirectionInfo *info);

/**
 * Check if a command contains redirection symbols
 * @param cmd: Command string to check
 * @return: 1 if redirection found, 0 otherwise
 */
int has_redirection(const char *cmd);

/**
 * Debug function to print parsed redirection info
 * @param info: RedirectionInfo to print
 */
void debug_print_redirection(const RedirectionInfo *info);

#endif // REDIRECTION_H