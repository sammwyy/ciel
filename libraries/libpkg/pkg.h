#pragma once
#include <stdbool.h>

typedef struct pkg_repo {
    struct pkg_repo *next;
    char id[41], name[64], url[256], key[65];
    const char *source;
    bool disabled;
} pkg_repo_t;

typedef struct package {
    struct package *next;
    char *id, *version, *revision, *type, *category, *system, *target, *deps, *size, *sha, *summary;
    const char *origin, *signer;
    const pkg_repo_t *repo; /* Only available packages borrow a live repository. */
    bool automatic, visiting, planned;
    char row[];
} package_t;

package_t **pkg_available_ptr(void);
package_t **pkg_installed_ptr(void);
pkg_repo_t **pkg_repositories_ptr(void);
char *pkg_error_buf(void);

#ifndef LIBPKG_IMPL
#define available (*pkg_available_ptr())
#define installed (*pkg_installed_ptr())
#define repositories (*pkg_repositories_ptr())
#define pkg_error (pkg_error_buf())
#else
extern package_t *available, *installed;
extern pkg_repo_t *repositories;
extern char pkg_error[192];
#endif

int pkg_load(bool offline);
void pkg_close(void);
void pkg_unlock(void);
int pkg_repos(bool global);
int pkg_set_repo(bool global, const char *id, const char *url, const char *key, const char *name,
                 bool create);
int pkg_remove_repo(bool global, const char *id, bool reset);
int pkg_update(const char *id);
package_t *pkg_find(package_t *list, const char *id);
package_t *pkg_candidate(const char *id);
bool pkg_same_origin(const package_t *old, const package_t *candidate);
bool pkg_matches(package_t *p, const char *term);
int pkg_compare(package_t *a, package_t *b);
int pkg_install(const char *id);
int pkg_remove(const char *id);
int pkg_verify(const char *id);
int pkg_upgrade(void);
int pkg_autoremove(void);
