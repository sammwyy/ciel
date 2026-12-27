#include <ciel/api.h>
#include <ciel/string.h>
#include <stdbool.h>

static int expect(const char *path, const char *home, const char *suffix)
{
    return path && !strncmp(path, home, strlen(home)) && !strcmp(path + strlen(home), suffix);
}

int main(int argc, char **argv)
{
    ciel_user_t me, entry;
    ciel_dirent_t dir;
    char env[CIEL_ENV_MAX], cwd[CIEL_PATH_MAX];
    bool returning = argc == 4 && !strcmp(argv[3], "return");
    if ((!returning && argc != 3) || ciel_account(CIEL_CURRENT_USER, &me) != 1 ||
        strcmp(me.username, argv[1]) || strcmp(ciel_get_user(), argv[1]) ||
        strcmp(ciel_get_home(), argv[2]) || !expect(ciel_get_data_dir(), argv[2], "/.data") ||
        !expect(ciel_get_config_dir(), argv[2], "/.config") ||
        !expect(ciel_get_cache_dir(), argv[2], "/.cache") ||
        ciel_path(CIEL_PATH_CWD, NULL, cwd, sizeof(cwd)) || strcmp(cwd, argv[2]))
        return 1;
    int n = ciel_environment(env, sizeof(env), 0), flags = 0;
    for (int i = 0; i < n; i += strlen(env + i) + 1) {
        if (!strncmp(env + i, "USER=", 5) && !strcmp(env + i + 5, argv[1]))
            flags |= 1;
        if (!strncmp(env + i, "HOME=", 5) && !strcmp(env + i + 5, argv[2]))
            flags |= 2;
        if (!strncmp(env + i, "DISPLAY_NAME=", 13) && !strcmp(env + i + 13, me.display_name))
            flags |= 4;
    }
    if (flags != 7)
        return 2;
    char forged[] = "USER=other\0HOME=/users/other\0GID=100";
    if (ciel_environment(forged, sizeof(forged), 1) ||
        ciel_account(CIEL_CURRENT_USER, &entry) != 1 || memcmp(&me, &entry, sizeof(me)) ||
        ciel_path(CIEL_PATH_HOME, NULL, cwd, sizeof(cwd)) || strcmp(cwd, argv[2]))
        return 3;
    if (ciel_stat("/volumes/CielData", &dir) >= 0 || ciel_stat("/.ciel-auth", &dir) >= 0 ||
        ciel_open("/config/.ciel-auth") >= 0)
        return 4;
    if (!strcmp(me.username, "sammy"))
        return ciel_account(1, &entry) != 0;
    if (ciel_account(0, &entry) != 1 || strcmp(entry.display_name, "Alice Admin") ||
        ciel_account(1, &entry) != 1 || strcmp(entry.username, "bob") ||
        ciel_account(2, &entry) != 0)
        return 5;
    bool admin = !strcmp(me.username, "alice");
    if (me.uid != (admin ? 1000u : 1001u) || me.gid != (admin ? CIEL_GROUP_ADMINS : CIEL_GROUP_USERS) ||
        ciel_stat(admin ? "/users/bob" : "/users/alice", &dir) != CIEL_ERR_ACCESS)
        return 6;
    int fd = ciel_opendir("/users");
    if (fd < 0 || ciel_readdir(fd, &dir) != 1 || strcmp(dir.name, argv[1]) ||
        ciel_readdir(fd, &dir) != 0 || ciel_close(fd))
        return 7;
    if (returning) {
        char name[32];
        int saved = ciel_open("mine");
        int n = saved < 0 ? -1 : ciel_read(saved, name, sizeof(name));
        if (!admin || n != (int)strlen(me.username) || memcmp(name, me.username, n) ||
            ciel_close(saved) || ciel_stat(".config/recent-files", &dir) != CIEL_ERR_NOT_FOUND ||
            ciel_stat("/tmp/old-session", &dir) != CIEL_ERR_NOT_FOUND)
            return 11;
        return ciel_replace_file("/config/after-login", -1, "ok", 2);
    }
    if (ciel_replace_file("mine", -1, me.username, strlen(me.username)))
        return 8;
    if (admin) {
        if (ciel_replace_file("/config/global", -1, "a", 1) ||
            ciel_replace_file("/shared/public", -1, "hello", 5))
            return 9;
    } else if (ciel_unlink("/config/global") != CIEL_ERR_READ_ONLY ||
               ciel_mkdir("/data/denied") != CIEL_ERR_READ_ONLY ||
               ciel_stat("/shared/public", &dir) != 1 || dir.size != 5)
        return 10;
    return ciel_sync();
}
