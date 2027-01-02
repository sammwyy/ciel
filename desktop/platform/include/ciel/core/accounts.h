#ifndef CIEL_R3_ACCOUNTS_H
#define CIEL_R3_ACCOUNTS_H

#include <ciel/types.h>
#include <uapi/ciel/session.h>

const ciel_user_t *account_current(void);
bool               account_verify_current(const char *password);
bool               account_is_demo(void);
bool               account_installed(void);
unsigned           account_count(void);

#endif
