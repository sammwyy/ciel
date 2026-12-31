#include <ciel/api.h>
#include <ciel/runner.h>
#include "invoke.h"

static int handler(unsigned op, ciel_handler_request_t request, ciel_handler_t *out)
{
    return invoke(CIEL_SYS_HANDLER, op, (unsigned)&request, (unsigned)out);
}

int ciel_handler(unsigned kind, const char *key, unsigned index, ciel_handler_t *out)
{
    return handler(CIEL_HANDLER_QUERY, (ciel_handler_request_t){kind, index, key, 0, 0}, out);
}

int ciel_preference(unsigned index, ciel_handler_t *out)
{
    return handler(CIEL_HANDLER_LIST, (ciel_handler_request_t){ .index = index }, out);
}

int ciel_set_default(unsigned kind, const char *key, const char *id)
{
    return handler(CIEL_HANDLER_SET, (ciel_handler_request_t){kind, 0, key, id, 0}, 0);
}

int ciel_open_with(const char *path, const char *id)
{
    return handler(CIEL_HANDLER_OPEN, (ciel_handler_request_t){CIEL_DOCUMENT, 0, path, id, 0}, 0);
}

int ciel_open_file(const char *path)
{
    int result = ciel_open_with(path, 0);
    if (result != CIEL_APP_UNSUPPORTED)
        return result;
    /* Keep explicit document associations and chooser decisions first. */
    char absolute[CIEL_PATH_MAX];
    ciel_runner_t runner;
    if (!ciel_path(CIEL_PATH_CWD, path, absolute, sizeof(absolute)) &&
        ciel_runner_find(absolute, &runner))
        return ciel_app_launch(runner.app, absolute);
    return result;
}

int ciel_launch_default(const char *role, const char *argument)
{
    return handler(CIEL_HANDLER_OPEN, (ciel_handler_request_t){CIEL_ROLE, 0, role, 0, argument}, 0);
}

int ciel_activation(char *path, unsigned capacity)
{
    return invoke(CIEL_SYS_ACTIVATION, (unsigned)path, capacity, 0);
}

const char *ciel_launch_message(int result)
{
    static char message[sizeof("Missing: ") + CIEL_NAME_MAX] = "Missing: ";
    if (result == CIEL_APP_DEPENDENCY &&
        !invoke(CIEL_SYS_MISSING_LIBRARY, (unsigned)(message + sizeof("Missing: ") - 1), 0, 0))
        return message;
    return ciel_launch_error(result);
}
