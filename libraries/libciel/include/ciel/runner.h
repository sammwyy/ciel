#pragma once

#include <stdbool.h>
#include <ciel/apps.h>

typedef struct {
    char command[CIEL_NAME_MAX], app[CIEL_NAME_MAX];
    char extensions[CIEL_NAME_MAX], magic[CIEL_NAME_MAX];
    bool enabled;
} ciel_runner_t;

/* Recognition is separate from permission: a disabled runner still handles
 * requests so it can explain the policy. Only the runner may execute them. */
bool ciel_runner_load(const char *command, ciel_runner_t *rule);
bool ciel_runner_find(const char *path, ciel_runner_t *rule);
int ciel_runner_save(const ciel_runner_t *rule);
