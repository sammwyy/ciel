#ifndef CIEL_R3_CATALOG_H
#define CIEL_R3_CATALOG_H

#include <ciel/fs/vfs.h>
#include <uapi/ciel/apps.h>

typedef struct {
    const char *id;
    const char *name;
    const char *version;
    const char *summary;
    const char *bundle;
    const char *exec;
    const char *category;
    const char *icon_name;
    const char *icon_key;
    uint32_t revision;
    bool personal, shortcut, conflict, single_instance, instance_by_argument, available;
    char _id[64], _name[48], _version[24], _summary[96], _bundle[128], _exec[64];
    char _category[32], _icon_name[32], _icon_key[CIEL_ICON_KEY_MAX];
} app_entry_t;

bool               catalog_refresh(void);
uint32_t           catalog_generation(void);
const app_entry_t *catalog_entries(size_t *count);
const app_entry_t *catalog_find(const char *id);
bool               catalog_available(const app_entry_t *app);
const app_entry_t *catalog_owner(const fs_node_t *node);
const fs_node_t   *catalog_icon(const char *id);
const char        *known_path(unsigned kind);

#endif
