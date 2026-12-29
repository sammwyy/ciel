#pragma once
#include <stdbool.h>

typedef struct package {
    struct package *next;
    char *id, *version, *revision, *type, *category, *system, *target, *deps, *size, *sha, *summary;
    bool automatic, visiting, planned;
    char row[];
} package_t;

extern package_t *available, *installed;
extern char pkg_error[192];
int pkg_load(bool offline);
void pkg_close(void);
void pkg_unlock(void);
typedef struct {
    char url[256], key[65];
    const char *source;
} pkg_repo_t;

int pkg_repo(bool global, pkg_repo_t *repo);
/* NULL URL removes this override. Without a key, keep the effective signing key. */
int pkg_set_repo(bool global, const char *url, const char *key);
int pkg_update(void);
package_t *pkg_find(package_t *list, const char *id);
bool pkg_matches(package_t *p, const char *term);
int pkg_compare(package_t *a, package_t *b);
int pkg_install(const char *id);
int pkg_remove(const char *id);
int pkg_verify(const char *id);
int pkg_upgrade(void);
int pkg_autoremove(void);
