#include <ciel/api.h>
#include <ciel/runner.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define REGISTRY "/system/registry/runners"
enum { PREFIX = 16, CONFIG = 320 };

static bool paths(const char *command, char *factory, char *profile)
{
    if (!*command || strnlen(command, CIEL_NAME_MAX) > CIEL_NAME_MAX - sizeof("runner-.conf"))
        return false;
    for (const char *p = command; *p; p++)
        if (!isalnum(*p) && *p != '-' && *p != '_')
            return false;
    char name[CIEL_NAME_MAX] = "runner-";
    strcat(name, command);
    strcat(name, ".conf");
    strcpy(factory, REGISTRY "/");
    strcat(factory, command);
    return !ciel_path(CIEL_PATH_USER_CONFIG, name, profile, CIEL_PATH_MAX);
}

static bool valid(const char *list, bool hex)
{
    if (strnlen(list, CIEL_NAME_MAX) == CIEL_NAME_MAX)
        return false;
    while (*list) {
        if (!hex && *list == '.')
            list++;
        unsigned n = 0;
        while (list[n] && list[n] != ',') {
            char c = list[n++];
            if (hex ? !isxdigit(c) : !isalnum(c) && c != '-' && c != '_')
                return false;
        }
        if (!n || (hex && (n % 2 || n > 2 * PREFIX)))
            return false;
        list += n;
        if (*list) {
            list++;
            if (!*list)
                return false;
        }
    }
    return true;
}

static bool field(char **line, const char *key, char *value)
{
    size_t len = strlen(key);
    if (strncmp(*line, key, len))
        return false;
    char *start = *line + len, *end = strchr(start, '\n');
    if (!end || end - start >= CIEL_NAME_MAX)
        return false;
    *end = 0;
    strcpy(value, start);
    *line = end + 1;
    return true;
}

static bool read_rule(int fd, ciel_runner_t *rule, bool factory)
{
    if (fd < 0)
        return false;
    char buf[CONFIG], *p = buf;
    int n = ciel_read(fd, buf, sizeof(buf));
    ciel_close(fd);
    if (n <= 0 || n >= CONFIG || memchr(buf, 0, n))
        return false;
    buf[n] = 0;
    if (factory && (!field(&p, "app=", rule->app) || !*rule->app))
        return false;
    char enabled[CIEL_NAME_MAX];
    if (!field(&p, "enabled=", enabled) || (strcmp(enabled, "0") && strcmp(enabled, "1")) ||
        !field(&p, "extensions=", rule->extensions) || !valid(rule->extensions, false) ||
        !field(&p, "magic=", rule->magic) || !valid(rule->magic, true) || *p)
        return false;
    rule->enabled = *enabled == '1';
    return true;
}

bool ciel_runner_load(const char *command, ciel_runner_t *rule)
{
    char factory[CIEL_PATH_MAX], profile[CIEL_PATH_MAX];
    *rule = (ciel_runner_t){0};
    if (!paths(command, factory, profile) || !read_rule(ciel_open(factory), rule, true))
        return false;
    strcpy(rule->command, command);
    int fd = ciel_open(profile);
    if (fd != CIEL_ERR_NOT_FOUND) {
        ciel_runner_t custom = *rule;
        if (read_rule(fd, &custom, false))
            *rule = custom;
        else
            rule->enabled = false;
    }
    return true;
}

int ciel_runner_save(const ciel_runner_t *rule)
{
    char factory[CIEL_PATH_MAX], profile[CIEL_PATH_MAX], buf[CONFIG];
    if (!paths(rule->command, factory, profile) ||
        !valid(rule->extensions, false) || !valid(rule->magic, true))
        return CIEL_ERR_INVALID;
    int n = snprintf(buf, sizeof(buf), "enabled=%u\nextensions=%s\nmagic=%s\n",
                     rule->enabled, rule->extensions, rule->magic);
    int fd = ciel_open(profile);
    if (fd < 0 && fd != CIEL_ERR_NOT_FOUND)
        return fd;
    int rc = ciel_replace_file(profile, fd < 0 ? -1 : fd, buf, n);
    if (fd >= 0)
        ciel_close(fd);
    return rc;
}

static bool matches(const char *list, const char *value, bool prefix)
{
    while (*list) {
        if (*list == '.')
            list++;
        size_t n = strcspn(list, ",");
        size_t i = 0;
        while (i < n && tolower(list[i]) == tolower(value[i]))
            i++;
        if (i == n && (prefix || !value[i]))
            return true;
        list += n;
        if (*list)
            list++;
    }
    return false;
}

bool ciel_runner_find(const char *path, ciel_runner_t *rule)
{
    ciel_dirent_t file;
    if (ciel_stat(path, &file) != 1 || file.type != CIEL_DIRENT_FILE)
        return false;
    int fd = ciel_open(path);
    if (fd < 0)
        return false;
    unsigned char bytes[PREFIX];
    int n = pread(fd, bytes, sizeof(bytes), 0);
    ciel_close(fd);
    if (n < 0 || (n >= 4 && !memcmp(bytes, "\177ELF", 4)))
        return false;
    const char *leaf = strrchr(path, '/');
    const char *dot = strrchr(leaf ? leaf + 1 : path, '.');
    char hex[2 * PREFIX + 1];
    const char digits[] = "0123456789ABCDEF";
    for (int i = 0; i < n; i++) {
        hex[2*i] = digits[bytes[i] >> 4];
        hex[2*i + 1] = digits[bytes[i] & 15];
    }
    hex[2*n] = 0;
    int dir = ciel_opendir(REGISTRY);
    if (dir < 0)
        return false;
    bool found = false;
    while (ciel_readdir(dir, &file) == 1) {
        ciel_app_info_t app;
        if (file.type == CIEL_DIRENT_FILE && ciel_runner_load(file.name, rule) &&
            ((dot && matches(rule->extensions, dot + 1, false)) || matches(rule->magic, hex, true)) &&
            !ciel_app_info(rule->app, &app)) {
            found = true;
            break;
        }
    }
    ciel_close(dir);
    return found;
}
