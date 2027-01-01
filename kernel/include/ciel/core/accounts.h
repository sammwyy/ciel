#ifndef CIEL_ACCOUNTS_H
#define CIEL_ACCOUNTS_H

#include <ciel/core/digest.h>
#include <ciel/fs/vfs.h>
#include <uapi/ciel/session.h>

/* A single authenticated session owns the namespace at a time. */
const ciel_user_t *account_at(unsigned index);
const ciel_user_t *account_current(void);
bool account_installed(void);
/* Returns 1 on success, 0 for denied access, -1 on credential I/O failure. */
int account_authenticate(fs_node_t *auth, unsigned index, const char *password);
bool account_verify_current(const char *password);
void account_tip(fs_node_t *auth, unsigned index, char tip[CIEL_LOGIN_TIP_MAX + 1]);
fs_result_t account_load(fs_node_t *volume, int (*login)(fs_node_t *));
void account_reset(void);
bool account_verify(const char *password, const uint8_t salt[16], const uint8_t expected[32]);
void account_derive(const char *password, const uint8_t salt[16], uint8_t hash[32]);

typedef struct account_setup {
    char name[32], password[128], confirm[128];
    bool spanish_keyboard;
} account_setup_t;
const char *account_setup_error(const account_setup_t *form);
fs_result_t account_create(mount_t *volume, const account_setup_t *form,
                           const uint8_t salt[16]);

#endif
