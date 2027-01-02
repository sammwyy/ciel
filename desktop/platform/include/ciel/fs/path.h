#ifndef CIEL_R3_PATH_H
#define CIEL_R3_PATH_H

#include <ciel/types.h>
#include <ciel/fs/vfs.h>

bool        path_join(const char *dir, const char *name, char *out, size_t cap);
const char *path_basename(const char *path);
bool        path_has_suffix(const char *name, const char *suffix);
bool        path_normalize(const char *path, char *out, size_t cap);

#endif
