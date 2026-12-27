/* Command line parser.
 *
 * Grammar:
 *
 *   line     := segment (('&&' | '||' | ';' | '&') segment)*
 *   segment  := command ('|' command)*
 *   command  := word+ ('>' word | '>>' word | '<' word)*
 *
 * Words honour single and double quotes plus backslash escapes, and a
 * leading '~' expands to the session home. Each word is copied into an arena owned by
 * the parsed line (line->storage), so argv entries stay valid until
 * the next parse into the same line.
 */

#include <ciel/sh.h>
#include <ciel/string.h>
#ifdef CIEL_HOST
#include <ciel/fs/catalog.h>
#endif

#define MAX_TOKENS 256

typedef enum {
    TOK_WORD = 0,
    TOK_PIPE,
    TOK_REDIR_WRITE,
    TOK_REDIR_APPEND,
    TOK_REDIR_INPUT,
    TOK_ERROR, TOK_ERROR_APPEND, TOK_BACKGROUND,
    TOK_SEQ,
    TOK_AND,
    TOK_OR,
} tok_type_t;

typedef struct {
    tok_type_t type;
    char      *text; /* words only */
} token_t;

typedef struct {
    char  *base;
    size_t used;
    size_t capacity;
} arena_t;

static bool fail(sh_line_t *line, const char *message)
{
    memcpy(line->error, message, strlen(message) + 1);
    return false;
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_operator(char c)
{
    return c == '|' || c == '&' || c == ';' || c == '>' || c == '<';
}

static void arena_putc(arena_t *a, char c)
{
    if (a->used < a->capacity)
        a->base[a->used] = c;
    a->used++;
}

static void arena_puts(arena_t *a, const char *s)
{
    while (*s)
        arena_putc(a, *s++);
}

/* Tokenise `input`, copying words into the arena. Returns -1 on error. */
static int tokenize(const char *input, arena_t *arena, token_t *tokens,
                    const char *home, sh_line_t *line)
{
    int         count = 0;
    const char *p     = input;

    while (*p) {
        while (is_space(*p))
            p++;
        if (!*p || *p == '#')
            break;
        if (count >= MAX_TOKENS) {
            fail(line, "command line too long");
            return -1;
        }

        if (arena->used >= arena->capacity) {
            fail(line, "expanded line too long");
            return -1;
        }
        if (p[0] == '2' && p[1] == '>') {
            tokens[count++].type = p[2] == '>' ? TOK_ERROR_APPEND : TOK_ERROR;
            p += p[2] == '>' ? 3 : 2;
            continue;
        }
        if (is_operator(*p)) {
            token_t *t = &tokens[count++];
            t->text    = NULL;
            if (p[0] == '|' && p[1] == '|') {
                t->type = TOK_OR;
                p += 2;
            } else if (p[0] == '&' && p[1] == '&') {
                t->type = TOK_AND;
                p += 2;
            } else if (p[0] == '>' && p[1] == '>') {
                t->type = TOK_REDIR_APPEND;
                p += 2;
            } else if (p[0] == '|') {
                t->type = TOK_PIPE;
                p++;
            } else if (p[0] == '>') {
                t->type = TOK_REDIR_WRITE;
                p++;
            } else if (p[0] == '<') {
                t->type = TOK_REDIR_INPUT;
                p++;
            } else {
                t->type = *p == '&' ? TOK_BACKGROUND : TOK_SEQ;
                p++;
            }
            continue;
        }

        /* A word. */
        char *start = arena->base + arena->used;

        /* '~' or '~/...' at the start of a word means the home directory. */
        if (p[0] == '~' && (p[1] == '\0' || p[1] == '/' || is_space(p[1]) || is_operator(p[1]))) {
            arena_puts(arena, home);
            p++;
        }

        while (*p && !is_space(*p) && !is_operator(*p)) {
            if (*p == '\'' || *p == '"') {
                char quote = *p++;
                while (*p && *p != quote) {
                    if (quote == '"' && *p == '\\' && p[1])
                        p++;
                    else if (quote == '"' && *p == '$') {
                        arena_putc(arena, 1);
                        p++;
                        continue;
                    }
                    arena_putc(arena, *p++);
                }
                if (*p != quote) {
                    fail(line, "unterminated quote");
                    return -1;
                }
                p++;
                continue;
            }
            if (*p == '\\' && p[1]) {
                p++;
                arena_putc(arena, *p++);
                continue;
            }
            arena_putc(arena, *p == '$' ? 1 : *p);
            p++;
        }
        arena_putc(arena, '\0');

        tokens[count].type = TOK_WORD;
        tokens[count].text = start;
        count++;
    }
    return count;
}

bool sh_parse_home(const char *input, const char *home, sh_line_t *line)
{
    memset(line, 0, sizeof(*line));
    arena_t arena = { line->storage, 0, sizeof(line->storage) };
    token_t tokens[MAX_TOKENS];
    int n = tokenize(input ? input : "", &arena, tokens, home, line);
    if (n <= 0)
        return n == 0;
    if (arena.used > arena.capacity)
        return fail(line, "expanded line too long");
    sh_segment_t *segment = line->segments;
    sh_command_t *cmd = line->commands;
    cmd->argv = line->args;
    segment->stages = cmd;
    segment->nstages = line->nsegments = 1;
    for (int i = 0; i < n; i++) {
        tok_type_t type = tokens[i].type;
        if (type == TOK_WORD) {
            cmd->argv[cmd->argc++] = tokens[i].text;
            continue;
        }
        if (type >= TOK_REDIR_WRITE && type <= TOK_ERROR_APPEND) {
            if (++i == n || tokens[i].type != TOK_WORD)
                return fail(line, "missing redirection path");
            char *path = tokens[i].text;
            if (type == TOK_REDIR_INPUT)
                cmd->input_path = path;
            else if (type == TOK_ERROR || type == TOK_ERROR_APPEND) {
                cmd->error_path = path;
                cmd->append_error = type == TOK_ERROR_APPEND;
            } else {
                cmd->redirect_path = path;
                cmd->redirect = type == TOK_REDIR_WRITE ? SH_REDIR_WRITE : SH_REDIR_APPEND;
            }
            continue;
        }
        if (!cmd->argc)
            return fail(line, "operator without command");
        if (type == TOK_BACKGROUND)
            segment->background = true;
        if (i + 1 == n)
            return type == TOK_SEQ || type == TOK_BACKGROUND || fail(line, "missing command");
        if (cmd == line->commands + 127)
            return fail(line, "too many commands");
        cmd[1].argv = cmd->argv + cmd->argc + 1;
        cmd++;
        if (type != TOK_PIPE) {
            segment++;
            line->nsegments++;
            segment->join = type == TOK_AND ? SH_JOIN_AND : type == TOK_OR ? SH_JOIN_OR : SH_JOIN_SEQ;
            segment->stages = cmd;
        }
        segment->nstages++;
    }
    return cmd->argc || fail(line, "empty command");
}

#ifdef CIEL_HOST
bool sh_parse(const char *input, sh_line_t *line)
{
    return sh_parse_home(input, known_path(CIEL_PATH_HOME), line);
}
#endif
