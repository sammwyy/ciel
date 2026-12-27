#include "internal.h"
#include <ciel/fs/catalog.h>
#include <ciel/user_window.h>

static int app_info(const regs_t *frame)
{
    char key[FS_PATH_MAX];
    if (!copy_user_name(frame->ebx, frame->ecx, key))
        return -1;
    const app_entry_t *app;
    if (key[0] == '/') {
        fs_node_t *dir, *bundle;
        if (fs_walk(fs_root(), key, true, &dir) != FS_OK ||
            !(app = catalog_owner(dir)) ||
            fs_resolve(fs_root(), app->bundle, &bundle) != FS_OK || dir != bundle)
            return -1;
    } else if (!(app = catalog_find(key))) {
        return -1;
    }
    ciel_app_info_t info;
    catalog_info(app, &info);
    return copy_to_user(frame->edx, &info, sizeof(info)) ? 0 : -1;
}

static int handler_request(const regs_t *frame)
{
    ciel_handler_request_t r;
    if (!copy_from_user(&r, frame->ecx, sizeof(r)))
        return CIEL_APP_INVALID;
    char key[FS_PATH_MAX], id[FS_NAME_MAX], argument[FS_PATH_MAX];
    if ((r.key && !copy_string((uintptr_t)r.key, key, sizeof(key))) ||
        (r.id && !copy_user_symbol((uintptr_t)r.id, id)) ||
        (r.argument && !copy_string((uintptr_t)r.argument, argument, sizeof(argument))))
        return CIEL_APP_INVALID;
    if (frame->ebx != CIEL_HANDLER_LIST && (!r.key || !*key))
        return CIEL_APP_INVALID;
    if (frame->ebx == CIEL_HANDLER_OPEN)
        return process_open(process_cwd(), r.kind, key, r.id ? id : NULL,
                            r.argument ? argument : NULL);
    if (frame->ebx == CIEL_HANDLER_SET) {
        int result = handler_set(r.kind, key, r.id ? id : NULL);
        if (!result)
            desktop_handlers_changed();
        return result;
    }
    ciel_handler_t out;
    if (!process_user_buffer(frame->edx, sizeof(out), true))
        return CIEL_APP_INVALID;
    int result;
    if (frame->ebx == CIEL_HANDLER_LIST)
        result = handler_list(r.index, &out);
    else if (frame->ebx == CIEL_HANDLER_QUERY) {
        if (r.kind == CIEL_DOCUMENT && !process_location(CIEL_PATH_CWD, key, argument))
            return CIEL_APP_INVALID;
        result = handler_query(r.kind, r.kind == CIEL_DOCUMENT ? argument : key,
                               r.index, NULL, &out);
    } else
        return CIEL_APP_INVALID;
    if (result == 1 && !copy_to_user(frame->edx, &out, sizeof(out)))
        return CIEL_APP_INVALID;
    return result;
}

void sys_handler(regs_t *frame)
{
    frame->eax = handler_request(frame);
}

void sys_activation(regs_t *frame)
{
    frame->eax = frame->ecx <= FS_PATH_MAX && process_user_buffer(frame->ebx, frame->ecx, true) ?
                 process_activation((char *)frame->ebx, frame->ecx) : -1;
}

void sys_app_info(regs_t *frame)
{
    frame->eax = app_info(frame);
}

void sys_app_refresh(regs_t *frame)
{
    frame->eax = catalog_refresh() ? 0 : (uint32_t)-1;
    if (!frame->eax)
        desktop_handlers_changed();
}
