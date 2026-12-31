#pragma once

#include <stdint.h>

#define CIEL_WINAPI __attribute__((stdcall))

/* Bridge entry points and runtime callbacks use the Ciel C ABI. Only the
 * actual DLL functions use their original stdcall or cdecl convention. */
typedef struct {
    int argc;
    char **argv;
    char *command_line;
    void *(*module)(const char *name, int load);
    void *(*symbol)(void *module, const char *name, uint16_t ordinal);
} ciel_win_env_t;

/* init is optional; return zero on success. The environment lives until exit.
 * For ordinal imports symbol is NULL. Return NULL for unknown exports. */
int ciel_win_init(const ciel_win_env_t *env);
void *ciel_win_resolve(const char *symbol, uint16_t ordinal);
