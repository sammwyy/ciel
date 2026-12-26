#pragma once
#include <stdbool.h>
#include <stddef.h>

/* Parsing */

typedef enum {
    SH_REDIR_NONE = 0,
    SH_REDIR_WRITE,  /* >  */
    SH_REDIR_APPEND, /* >> */
} sh_redirect_t;

typedef struct {
    char         **argv;
    int            argc;
    sh_redirect_t  redirect;
    char          *redirect_path;
    char          *input_path; /* < file */
    char          *error_path;
    bool           append_error;
} sh_command_t;

typedef enum {
    SH_JOIN_FIRST = 0, /* first segment of the line   */
    SH_JOIN_SEQ,       /* ";" or "&": always run      */
    SH_JOIN_AND,       /* "&&": run if previous ok    */
    SH_JOIN_OR,        /* "||": run if previous failed */
} sh_join_t;

typedef struct {
    sh_command_t *stages;
    int           nstages;
    bool          background;
    sh_join_t     join;
} sh_segment_t;

typedef struct {
    /* With 256 tokens, at most 128 nonempty commands and 256 argv
     * slots including separators and the last NULL are needed. */
    sh_segment_t segments[128];
    sh_command_t commands[128];
    char *args[257];
    int           nsegments;
    char          storage[4096];
    char          error[96];
} sh_line_t;

/* Returns false and fills line->error on a syntax error. */
bool sh_parse(const char *input, sh_line_t *line);
bool sh_parse_home(const char *input, const char *home, sh_line_t *line);
