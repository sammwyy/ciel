#ifndef CIEL_ACCOUNTS_H
#define CIEL_ACCOUNTS_H

#include <ciel/fs/vfs.h>
#include <uapi/ciel/session.h>

/* A single authenticated session owns the entire namespace until reboot. */
const ciel_user_t *account_at(unsigned index);
const ciel_user_t *account_current(void);
bool account_installed(void);
fs_result_t account_load(fs_node_t *volume, int (*login)(fs_node_t *));
void account_reset(void);
bool account_verify(const char *password, const uint8_t salt[16], const uint8_t expected[32]);
void secret_clear(void *data, size_t bytes);

#endif
