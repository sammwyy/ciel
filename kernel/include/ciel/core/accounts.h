#ifndef CIEL_ACCOUNTS_H
#define CIEL_ACCOUNTS_H

#include <ciel/fs/vfs.h>
#include <uapi/ciel/session.h>

/* A single authenticated session owns the namespace at a time. */
const ciel_user_t *account_at(unsigned index);
const ciel_user_t *account_current(void);
bool account_installed(void);
/* Returns 1 on success, 0 for denied access, -1 on credential I/O failure. */
int account_authenticate(fs_node_t *auth, unsigned index, const char *password);
void account_tip(fs_node_t *auth, unsigned index, char tip[CIEL_LOGIN_TIP_MAX + 1]);
fs_result_t account_load(fs_node_t *volume, int (*login)(fs_node_t *));
void account_reset(void);
bool account_verify(const char *password, const uint8_t salt[16], const uint8_t expected[32]);
void secret_clear(void *data, size_t bytes);

#endif
