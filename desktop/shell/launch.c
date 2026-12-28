#include "internal.h"
#include <ciel/proc/process.h>
#include <ciel/lib/printf.h>
#include <uapi/ciel/file_menu.h>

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

void shell_file_action(unsigned action, const char *name)
{
    char arg[sizeof(CIEL_DESKTOP_ACTION) + 2 + FS_NAME_MAX];
    ksnprintf(arg, sizeof(arg), CIEL_DESKTOP_ACTION "%c:%s", action, name ? name : "");
    launch_result(process_launch(APP_FILES, known_path(CIEL_PATH_DESKTOP), arg));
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
