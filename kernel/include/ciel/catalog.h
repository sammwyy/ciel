#ifndef CIEL_CATALOG_H
#define CIEL_CATALOG_H

#include <ciel/fs.h>

typedef struct app_command {
    const char *name, *exec;
    struct app_command *next;
} app_command_t;

typedef struct {
    char *storage;
    const char *id, *name, *version, *summary, *bundle;
    const char *exec, *category, *icon_name, *icon_resource;
    char *icon_key;
    app_command_t *commands;
    uint32_t revision;
    bool personal, shortcut, conflict;
} app_entry_t;

/* Indexed strings remain valid only until the next successful refresh. */
bool catalog_refresh(void);
uint32_t catalog_generation(void);
const app_entry_t *catalog_entries(size_t *count);
const app_entry_t *catalog_find(const char *id);
const app_entry_t *catalog_owner(const fs_node_t *node);
fs_node_t *catalog_desktop(const app_entry_t *app);
const fs_node_t *catalog_icon(const char *id);
fs_node_t *command_resolve(fs_node_t *cwd, const char *command);
const char *known_path(unsigned kind);

#endif
