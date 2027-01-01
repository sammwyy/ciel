#include <ciel/string.h>
#include <ciel/widgets.h>

bool ciel_display_append(ciel_display_list_t *list, ciel_draw_command_t command)
{
    if (!list || !list->commands || list->count >= list->capacity ||
        command.w <= 0 || command.h <= 0)
        return false;
    list->commands[list->count++] = command;
    return true;
}

void ciel_canvas_replay(ciel_canvas_t *c, const ciel_display_list_t *list)
{
    for (unsigned i = 0; i < list->count; i++) {
        const ciel_draw_command_t *d = &list->commands[i];
        int x = d->x, y = d->y, w = d->w, h = d->h;
        if (x >= c->tx + c->width || x + w <= c->tx ||
            y >= c->ty + c->height || y + h <= c->ty)
            continue;
        switch (d->op) {
        case CIEL_DRAW_FILL: ciel_canvas_fill(c, x, y, w, h, d->color); break;
        case CIEL_DRAW_FRAME: ciel_canvas_frame(c, x, y, w, h, d->color); break;
        case CIEL_DRAW_GRADIENT: ciel_canvas_gradient(c, x, y, w, h, d->color, d->bottom); break;
        case CIEL_DRAW_TEXT: ciel_canvas_text(c, x, y, w, d->label, d->color); break;
        case CIEL_DRAW_ICON: ciel_canvas_icon(c, d->icon, x, y, w); break;
        case CIEL_DRAW_BUTTON: ciel_canvas_button(c, x, y, w, h, d->label, false); break;
        case CIEL_DRAW_TOOL:
            ciel_canvas_button(c, x, y, w, h, NULL, false);
            ciel_canvas_icon(c, d->icon, x + 3, y + 3, 16);
            if (d->label)
                ciel_canvas_text(c, x + 22, y + 3, w - 24, d->label, c->theme->foreground);
            break;
        }
    }
}

int ciel_toolbar_layout(ciel_display_list_t *list, const ciel_tool_t *tools,
                        unsigned count, int width, bool compact)
{
    list->count = 0;
    int x = 4;
    for (unsigned i = 0; i < count; i++) {
        const char *text = compact ? NULL : tools[i].label;
        int w = text ? 26 + (int)font_measure(font_ui(), text, 64) : 25;
        if (x + w > width - 4)
            break;
        if (!ciel_display_append(list, (ciel_draw_command_t){
            .op = CIEL_DRAW_TOOL, .x = x, .y = 3, .w = w, .h = 22,
            .label = text, .icon = tools[i].icon}))
            return -1;
        x += w + 3;
    }
    return list->count;
}

int ciel_toolbar_at(const ciel_display_list_t *list, int x, int y)
{
    for (unsigned i = 0; i < list->count; i++) {
        const ciel_draw_command_t *d = &list->commands[i];
        if (d->op == CIEL_DRAW_TOOL && x >= d->x && x < d->x + d->w &&
            y >= d->y && y < d->y + d->h)
            return i;
    }
    return -1;
}
