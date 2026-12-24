#include <ciel/abi.h>
#include <ciel/fs.h>
#include <ciel/ui.h>

#include "../lib/shim.h"

window_t *app_explorer_open(const char *arg);

static window_t *launch_explorer(const char *arg)
{
    return app_explorer_open(arg ? arg : CIEL_DEFAULT_HOME);
}

void app_main(const ciel_abi_t *abi, const char *name, const char *summary,
             const char *category, icon_t icon, image_t custom_icon)
{
    ciel_abi_install(abi);
    apps_register(&(app_entry_t){
        .name        = name,
        .summary     = summary,
        .category    = category,
        .icon        = icon,
        .custom_icon = custom_icon,
        .launch      = launch_explorer,
    });
}
