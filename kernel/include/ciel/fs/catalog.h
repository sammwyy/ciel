#ifndef CIEL_CATALOG_H
#define CIEL_CATALOG_H

#include <ciel/fs/vfs.h>

typedef struct app_command {
    const char *name, *exec;
    struct app_command *next;
} app_command_t;

typedef struct {
    char *storage;
    const char *id, *name, *version, *summary, *bundle;
    const char *exec, *category, *icon_name, *icon_resource;
    const char *roles, *extensions, *mime;
    int compatibility;
    char *icon_key;
    app_command_t *commands;
    uint32_t revision;
    bool personal, shortcut, conflict, single_instance, instance_by_argument, disk_prompt;
} app_entry_t;

/* Indexed strings remain valid only until the next successful refresh. */
bool catalog_refresh(void);
void catalog_seed_desktop(void);
uint32_t catalog_generation(void);
const app_entry_t *catalog_entries(size_t *count);
const app_entry_t *catalog_find(const char *id);
const app_entry_t *catalog_owner(const fs_node_t *node);
fs_node_t *catalog_desktop(const app_entry_t *app);
bool catalog_available(const app_entry_t *app);
bool association_key(unsigned kind, char *key);
bool association_contains(const char *list, const char *key);
int handler_query(unsigned kind, const char *key, unsigned index,
                  const char *explicit_id, ciel_handler_t *out);
int handler_set(unsigned kind, const char *key, const char *id);
int handler_list(unsigned index, ciel_handler_t *out);
void catalog_info(const app_entry_t *app, ciel_app_info_t *info);
const fs_node_t *catalog_icon(const char *id);
fs_node_t *command_resolve(fs_node_t *cwd, const char *command);
fs_node_t *command_lookup(fs_node_t *cwd, const char *command, int *error);
const char *known_path(unsigned kind);

#endif
