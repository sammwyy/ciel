#include <ciel/core/accounts.h>
#include <ciel/fs/catalog.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

#define DEMO_PASSWORD "1234"
static const ciel_user_t live = {1000, CIEL_GROUP_ADMINS, "sammy", "sammy", CIEL_ACCOUNT_DEMO};
typedef struct { unsigned uid; uint8_t salt[16], hash[32]; } credential_t;
_Static_assert(sizeof(credential_t) == 52, "Ciel data v2 credential layout");
static ciel_user_t *accounts;
static unsigned count, active;

_Static_assert(sizeof(ciel_user_t) == 92, "Ciel data v2 account layout");

const ciel_user_t *account_current(void)
{
    return accounts ? &accounts[active] : &live;
}

const ciel_user_t *account_at(unsigned index)
{
    if (index == CIEL_CURRENT_USER)
        return account_current();
    if (!accounts)
        return index ? NULL : &live;
    return index < count ? &accounts[index] : NULL;
}

bool account_installed(void)
{
    return accounts != NULL;
}

int account_authenticate(fs_node_t *auth, unsigned index, const char *password)
{
    if (!accounts)
        return !auth && !index && !strcmp(password, DEMO_PASSWORD);
    if (!auth)
        return -1;
    /* Check a real verifier even for an unknown name in the text console. */
    unsigned slot = index < count ? index : 0;
    credential_t record;
    int result = -1;
    if (fs_read_at(auth, slot * sizeof(record), &record, sizeof(record)) &&
        record.uid == accounts[slot].uid)
        result = account_verify(password, record.salt, record.hash) &&
                 index < count && !(accounts[slot].flags & CIEL_ACCOUNT_DISABLED);
    secret_clear(&record, sizeof(record));
    return result;
}

void account_tip(fs_node_t *auth, unsigned index, char tip[CIEL_LOGIN_TIP_MAX + 1])
{
    tip[0] = 0;
    if (!accounts) {
        if (!auth && !index)
            strcpy(tip, "Demo password is '" DEMO_PASSWORD "'");
        return;
    }
    if (!auth || index >= count || accounts[index].flags)
        return;
    /* Before projection, only the private volume contains the user's home.
     * Treat the hint as untrusted text, never as a path or terminal control. */
    fs_node_t *users = fs_child(auth->parent, "users");
    fs_node_t *home = fs_child(users, accounts[index].username);
    fs_node_t *file = fs_child(fs_child(home, ".config"), CIEL_LOGIN_TIP_FILE);
    if (!file || file->type != FS_FILE || file->vnode.multiple_links ||
        !file->size || file->size > CIEL_LOGIN_TIP_MAX)
        return;
    char buf[CIEL_LOGIN_TIP_MAX];
    if (!fs_read_at(file, 0, buf, file->size))
        return;
    for (unsigned i = 0; i < file->size; i++)
        if (buf[i] < 32 || buf[i] > 126)
            return;
    memcpy(tip, buf, file->size);
    tip[file->size] = 0;
}

static const char *const suffixes[] = {
    [CIEL_PATH_HOME] = "", [CIEL_PATH_DESKTOP] = "/desktop",
    [CIEL_PATH_DOCUMENTS] = "/documents", [CIEL_PATH_DOWNLOADS] = "/downloads",
    [CIEL_PATH_PICTURES] = "/pictures", [CIEL_PATH_MUSIC] = "/music",
    [CIEL_PATH_VIDEOS] = "/videos", [CIEL_PATH_USER_APPS] = "/.apps",
    [CIEL_PATH_USER_BIN] = "/.bin", [CIEL_PATH_USER_CONFIG] = "/.config",
    [CIEL_PATH_USER_DATA] = "/.data", [CIEL_PATH_USER_CACHE] = "/.cache",
};
static const char *paths[ARRAY_SIZE(suffixes)] = {
    [CIEL_PATH_TEMP] = "/tmp", [CIEL_PATH_RUN] = "/run",
    [CIEL_PATH_SHARED] = "/shared", [CIEL_PATH_VOLUMES] = "/volumes",
    [CIEL_PATH_CONFIG] = "/config",
};
static char personal[12][64];

const char *known_path(unsigned kind)
{
    if (!paths[CIEL_PATH_HOME]) {
        unsigned n = 0;
        for (unsigned i = 0; i < ARRAY_SIZE(paths); i++) {
            if (!suffixes[i])
                continue;
            KASSERT(n < ARRAY_SIZE(personal));
            ksnprintf(personal[n], sizeof(personal[n]), "/users/%s%s",
                      account_current()->username, suffixes[i]);
            paths[i] = personal[n++];
        }
    }
    return kind < ARRAY_SIZE(paths) ? paths[kind] : NULL;
}

void account_reset(void)
{
    kfree(accounts);
    accounts = NULL;
    count = active = 0;
    paths[CIEL_PATH_HOME] = NULL;
}

static bool valid(const ciel_user_t *user)
{
    if ((user->flags & ~CIEL_ACCOUNT_DISABLED) || user->uid < 1000 ||
        (user->gid != CIEL_GROUP_USERS && user->gid != CIEL_GROUP_ADMINS) ||
        !user->username[0] || user->username[31] || !user->display_name[0] || user->display_name[47])
        return false;
    for (const char *p = user->username; *p; p++)
        if (!(*p >= 'a' && *p <= 'z') &&
            (p == user->username || !((*p >= '0' && *p <= '9') || *p == '-' || *p == '_')))
            return false;
    for (const char *p = user->display_name; *p; p++)
        if (*p < 32 || *p > 126)
            return false;
    return true;
}

fs_result_t account_load(fs_node_t *volume, int (*login)(fs_node_t *))
{
    fs_node_t *list = fs_child(volume, ".ciel-accounts");
    fs_node_t *auth = fs_child(volume, ".ciel-auth");
    fs_node_t *users = fs_child(volume, "users");
    if (accounts || !login || !list || !auth || !users || !list->size ||
        list->vnode.multiple_links || auth->vnode.multiple_links ||
        list->size > 32 * sizeof(*accounts) || list->size % sizeof(*accounts) ||
        auth->size != list->size / sizeof(*accounts) * sizeof(credential_t))
        return FS_ERR_CORRUPT;
    accounts = kmalloc(list->size);
    if (!accounts)
        return FS_ERR_NOMEM;
    count = list->size / sizeof(*accounts);
    if (!fs_read_at(list, 0, accounts, list->size))
        goto fail;
    bool enabled = false;
    for (unsigned i = 0; i < count; i++) {
        const ciel_user_t *user = &accounts[i];
        unsigned uid;
        if (!valid(user) || !fs_read_at(auth, i * sizeof(credential_t), &uid, sizeof(uid)) || uid != user->uid)
            goto fail;
        for (unsigned j = 0; j < i; j++)
            if (user->uid == accounts[j].uid || !strcmp(user->username, accounts[j].username))
                goto fail;
        fs_node_t *home = fs_child(users, user->username);
        if (!home || home->type != FS_DIR)
            goto fail;
        enabled |= !user->flags;
    }
    if (!enabled)
        goto fail;
    fs_hold(auth);
    int index = login(auth);
    fs_drop(auth);
    if ((unsigned)index >= count || accounts[index].flags)
        goto fail;
    active = index;
    paths[CIEL_PATH_HOME] = NULL;
    return FS_OK;
fail:
    account_reset();
    return FS_ERR_CORRUPT;
}
