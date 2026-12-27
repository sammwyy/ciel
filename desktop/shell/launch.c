#include "internal.h"
#include <ciel/proc/process.h>

/* Launching */

static void launch_result(int result)
{
    if (result == CIEL_APP_DEPENDENCY)
        desktop_notify("Missing: %s", process_missing());
    else if (result == CIEL_APP_AMBIGUOUS)
        desktop_notify("Choose a default in Settings");
    else if (result < 0)
        desktop_notify("%s", ciel_launch_error(result));
    shell_damage.taskbar = true;
}

void shell_launch_id(const char *id)
{
    int result = process_launch(id, "/", NULL);
    if (result > 0)
        desktop_notify("Starting %s", catalog_find(id)->name);
    launch_result(result);
}

void shell_launch_settings(const char *section)
{
    launch_result(process_launch(APP_SETTINGS, "/", section));
}

void shell_open_path(const char *path)
{
    launch_result(process_open("/", CIEL_DOCUMENT, path, NULL, NULL));
}

void shell_launch_tool(const char *mode)
{
    launch_result(process_launch("org.ciel.launcher", known_path(CIEL_PATH_HOME),
                                 !strcmp(mode, "run") ? mode : NULL));
}

void shell_launch_role(const char *role)
{
    launch_result(process_open("/", CIEL_ROLE, role, NULL, NULL));
}

void shell_launch_program(const app_entry_t *app)
{
    if (!app || !app->exec) {
        desktop_notify("Executable unavailable");
        return;
    }
    shell_launch_id(app->id);
}
