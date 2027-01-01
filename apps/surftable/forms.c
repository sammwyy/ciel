#include "browser.h"
#include <ciel/string.h>
#include <ciel/text.h>
#include <ctype.h>
#include <stdlib.h>

enum { TEXT, PASSWORD, HIDDEN, CHECK, RADIO, SUBMIT, RESET, SELECT, BUTTON, AREA };
enum { FIELD_SIZE = 1024, MAX_FIELDS = 128 };

typedef struct option {
    struct option *next;
    char *label, *value;
} option_t;

struct control {
    control_t *next;
    html_span_t tag, form;
    char *value, *initial, *placeholder, *label;
    unsigned kind, width;
    bool checked, original, disabled, required;
    ciel_input_edit_t edit;
    option_t *options, *selected, *first;
};

static bool attr(html_span_t a, const char *name, char *buf, unsigned size)
{
    return html_attribute(&(html_token_t){.attributes = a}, name, buf, size);
}

static bool has(html_span_t a, const char *name)
{
    char buf[128];
    return attr(a, name, buf, sizeof(buf));
}

bool form_enabled(control_t *field)
{
    return field && !field->disabled;
}

bool form_editable(control_t *f)
{
    return form_enabled(f) && (f->kind == TEXT || f->kind == AREA);
}

static unsigned kind(const html_token_t *t)
{
    if (!strcmp(t->tag, "select"))
        return SELECT;
    if (!strcmp(t->tag, "textarea"))
        return AREA;
    char type[32];
    html_attribute(t, "type", type, sizeof(type));
    for (char *s = type; *s; s++)
        *s = tolower(*s);
    if (!strcmp(type, "checkbox")) return CHECK;
    if (!strcmp(type, "radio")) return RADIO;
    if (!strcmp(type, "hidden")) return HIDDEN;
    if (!strcmp(type, "password")) return PASSWORD;
    if (!strcmp(type, "reset")) return RESET;
    if (!strcmp(type, "button") || !strcmp(type, "file")) return BUTTON;
    if (!strcmp(type, "submit") || !strcmp(t->tag, "button")) return SUBMIT;
    return TEXT;
}

static void choices(control_t *field, const char *cursor)
{
    html_token_t t;
    option_t **tail = &field->options;
    unsigned count = 0;
    while (count < 128 && html_next(&cursor, &t)) {
        if (t.kind == HTML_END && !strcmp(t.tag, "select"))
            break;
        if (t.kind != HTML_START || strcmp(t.tag, "option") || has(t.attributes, "disabled"))
            continue;
        char value[256], label[256];
        bool selected = has(t.attributes, "selected");
        bool given = html_attribute(&t, "value", value, sizeof(value));
        if (!html_next(&cursor, &t) || t.kind != HTML_TEXT || !html_decode(t.text, label, sizeof(label)))
            continue;
        option_t *o = calloc(1, sizeof(*o));
        if (!o)
            break;
        o->label = strdup(label);
        o->value = strdup(given ? value : label);
        if (!o->label || !o->value) {
            free(o->label);
            free(o->value);
            free(o);
            break;
        }
        if (selected || !field->first)
            field->first = field->selected = o;
        *tail = o;
        tail = &o->next;
        count++;
    }
}

void forms_collect(page_t *p)
{
    const char *cursor = p->source.data;
    html_span_t form = {0};
    control_t **tail = &p->controls;
    unsigned count = 0;
    html_token_t t;
    while (html_next(&cursor, &t)) {
        if (!strcmp(t.tag, "form")) {
            form = t.kind == HTML_START ? t.attributes : (html_span_t){0};
            continue;
        }
        if ((t.kind != HTML_START && t.kind != HTML_RAW) ||
            (strcmp(t.tag, "input") && strcmp(t.tag, "button") &&
             strcmp(t.tag, "textarea") && strcmp(t.tag, "select")))
            continue;
        if (count++ == MAX_FIELDS) {
            p->partial = true;
            break;
        }
        control_t *f = calloc(1, sizeof(*f));
        if (!f)
            break;
        *tail = f;
        tail = &f->next;
        f->form = form;
        f->tag = t.attributes;
        f->kind = kind(&t);
        f->disabled = has(f->tag, "disabled") || f->kind == BUTTON;
        f->required = has(f->tag, "required");
        f->original = f->checked = has(f->tag, "checked");
        char value[FIELD_SIZE], buf[256];
        if (f->kind == AREA) {
            html_decode(t.text, value, sizeof(value));
            char *dst = value;
            for (const char *s = value; *s; s++)
                if (*s != '\r')
                    *dst++ = *s;
            *dst = 0;
        } else if (!html_attribute(&t, "value", value, sizeof(value)) &&
                 (f->kind == CHECK || f->kind == RADIO))
            strcpy(value, "on");
        f->initial = strdup(value);
        bool editable = f->kind == TEXT || f->kind == PASSWORD || f->kind == AREA;
        f->value = editable ? malloc(FIELD_SIZE) : strdup(value);
        if (!f->value || !f->initial) {
            f->disabled = true;
            f->kind = HIDDEN;
            continue;
        }
        if (editable) {
            strcpy(f->value, value);
            ciel_input_begin(&f->edit, value, false);
            if (html_attribute(&t, "placeholder", buf, sizeof(buf)))
                f->placeholder = strdup(buf);
            int cols = 24;
            if (html_attribute(&t, f->kind == AREA ? "cols" : "size", buf, 5))
                cols = atoi(buf);
            f->width = cols > 0 && cols <= 128 ? cols * 8 + 16 : 208;
        } else if (f->kind == SELECT) {
            choices(f, cursor);
            f->width = 168;
        } else if (f->kind == CHECK || f->kind == RADIO)
            f->width = 18;
        else {
            const char *s = cursor;
            html_token_t label;
            if (!strcmp(t.tag, "button") && html_next(&s, &label) && label.kind == HTML_TEXT &&
                html_decode(label.text, buf, sizeof(buf)) && *buf)
                f->label = strdup(buf);
            if (!f->label)
                f->label = strdup(*value ? value : f->kind == RESET ? "Reset" : "Submit");
            f->width = f->label ? 22 + 8 * ciel_utf8_cells(f->label, strlen(f->label)) : 80;
        }
    }
}

void forms_close(page_t *p)
{
    while (p->controls) {
        control_t *f = p->controls;
        p->controls = f->next;
        while (f->options) {
            option_t *o = f->options;
            f->options = o->next;
            free(o->value);
            free(o->label);
            free(o);
        }
        if (f->kind == PASSWORD)
            memset(f->value, 0, FIELD_SIZE);
        free(f->initial);
        free(f->value);
        free(f->placeholder);
        free(f->label);
        free(f);
    }
}

control_t *form_find(page_t *p, const html_token_t *t, int *width, int *height)
{
    for (control_t *f = p->controls; f; f = f->next)
        if (f->tag.data == t->attributes.data && f->kind != HIDDEN) {
            *width = f->width;
            *height = f->kind == AREA ? 84 : f->width == 18 ? 18 : 28;
            return f;
        }
    return NULL;
}

/* Wrap at cluster boundaries. Keyboard selections and the underlying
 * value still use byte offsets, just like the native single-line editor. */
static unsigned line_end(const char *s, unsigned left, unsigned columns)
{
    const char *lf = strchr(s, '\n');
    return ciel_utf8_offset(s, lf ? (unsigned)(lf - s) : left, columns);
}

static void area(ciel_canvas_t *c, control_t *f, ciel_box_t b, bool active,
                 const ciel_gui_event_t *click)
{
    unsigned cols = b.width > 20 ? (b.width - 12) / 8 : 1;
    unsigned bytes = strlen(f->value), start = 0;
    unsigned caret = f->edit.caret, anchor = f->edit.anchor;
    unsigned lo = caret < anchor ? caret : anchor, hi = caret < anchor ? anchor : caret;
    unsigned rows[4] = {0};
    unsigned row = 0;
    while (start < bytes) {
        unsigned end = start + line_end(f->value + start, bytes - start, cols);
        if (caret < end || (caret == end && (!f->value[end] || f->value[end] == '\n')))
            break;
        start = end + (f->value[end] == '\n');
        rows[++row % 4] = start;
    }
    start = rows[row < 4 ? 0 : (row + 1) % 4];
    if (c) {
        ciel_canvas_fill(c, b.x, b.y, b.width, b.height, c->theme->surface);
        ciel_canvas_frame(c, b.x, b.y, b.width, b.height, active ? c->theme->accent : c->theme->border);
    }
    for (int i = 0; i < 4; i++) {
        unsigned end = start + line_end(f->value + start, bytes - start, cols);
        int x = b.x + 6, y = b.y + 5 + i * 18;
        if (click && (click->y < y + 18 || end == bytes || i == 3)) {
            unsigned col = click->x <= x ? 0 : (click->x - x + 4) / 8;
            f->edit.caret = start + ciel_utf8_offset(f->value + start, end - start, col);
            f->edit.anchor = f->edit.caret;
            break;
        }
        if (c) {
            const font_t *saved_font = c->font;
            c->font = font_monospace();
            if (active && lo < end && hi > start) {
                unsigned first = lo > start ? lo : start, last = hi < end ? hi : end;
                int dx = ciel_utf8_cells(f->value + start, first - start) * 8;
                int width = ciel_utf8_cells(f->value + first, last - first) * 8;
                ciel_canvas_fill(c, x + dx, y, width, 16, c->theme->selection);
            }
            int width = ciel_utf8_cells(f->value + start, end - start) * 8;
            ciel_canvas_text(c, x, y, width, f->value + start, c->theme->foreground);
            if (active && lo == hi && start <= caret && caret <= end &&
                (caret < end || end == bytes || f->value[end] == '\n')) {
                int dx = ciel_utf8_cells(f->value + start, caret - start) * 8;
                ciel_canvas_fill(c, x + dx, y, 1, 16, c->theme->foreground);
            }
            c->font = saved_font;
        }
        if (end == bytes)
            break;
        start = end + (f->value[end] == '\n');
    }
}

void form_draw(ciel_canvas_t *c, control_t *f, ciel_box_t b, bool active)
{
    const ciel_gui_theme_t *t = c->theme;
    if (f->kind == TEXT || f->kind == PASSWORD || f->kind == AREA) {
        if (f->kind == AREA)
            area(c, f, b, active, NULL);
        else if (f->kind == PASSWORD) {
            char stars[FIELD_SIZE];
            unsigned n = strlen(f->value);
            memset(stars, '*', n);
            stars[n] = 0;
            ciel_input_edit_t masked = f->edit;
            ciel_canvas_input(c, b, stars, &masked, active);
        } else
            ciel_canvas_input(c, b, f->value, &f->edit, active);
        if (!*f->value && f->placeholder && !active)
            ciel_canvas_text(c, b.x + 6, b.y + (b.height - 16) / 2, b.width - 12, f->placeholder, t->muted);
    } else if (f->kind == SELECT) {
        ciel_canvas_button(c, b.x, b.y, b.width, b.height, NULL, false);
        if (f->selected)
            ciel_canvas_text(c, b.x + 6, b.y + 6, b.width - 25, f->selected->label, t->foreground);
        ciel_canvas_text(c, b.x + b.width - 14, b.y + 6, 8, "v", t->foreground);
    } else if (f->kind == CHECK || f->kind == RADIO) {
        ciel_canvas_fill(c, b.x, b.y, b.width, b.height, t->surface);
        ciel_canvas_frame(c, b.x, b.y, b.width, b.height, t->border);
        if (f->checked)
            ciel_canvas_text(c, b.x + 5, b.y + 1, 8, f->kind == RADIO ? "*" : "x", t->accent);
    } else
        ciel_canvas_button(c, b.x, b.y, b.width, b.height, f->label, false);
    if (active || f->disabled)
        ciel_canvas_frame(c, b.x, b.y, b.width, b.height, active ? t->accent : t->muted);
}

static bool encode(char *data, unsigned *n, const char *value)
{
    const char *hex = "0123456789ABCDEF";
    while (*value) {
        unsigned char c = *value++;
        if (*n + 4 >= FORM_BYTES)
            return false;
        if (c == '\n') {
            if (*n + 7 >= FORM_BYTES)
                return false;
            memcpy(data + *n, "%0D%0A", 6);
            *n += 6;
        } else if (isalnum(c) || strchr("*-._", c))
            data[(*n)++] = c;
        else if (c == ' ')
            data[(*n)++] = '+';
        else {
            data[(*n)++] = '%';
            data[(*n)++] = hex[c >> 4];
            data[(*n)++] = hex[c & 15];
        }
    }
    return true;
}

static bool selected_radio(page_t *p, control_t *field)
{
    char name[128], other[128];
    if (!attr(field->tag, "name", name, sizeof(name)))
        return field->checked;
    for (control_t *s = p->controls; s; s = s->next)
        if (s->form.data == field->form.data && s->kind == RADIO && s->checked &&
            attr(s->tag, "name", other, sizeof(other)) && !strcmp(name, other))
            return true;
    return false;
}

static void send_form(page_t *p, control_t *from)
{
    char action[URL_SIZE], url[URL_SIZE], method[32], data[FORM_BYTES];
    if (!from->form.data)
        return;
    attr(from->form, "action", action, sizeof(action));
    attr(from->form, "method", method, sizeof(method));
    for (char *s = method; *s; s++)
        *s = tolower(*s);
    bool post = !strcmp(method, "post");
    if ((!post && *method && strcmp(method, "get")) ||
        !resolve(p->source.url, *action ? action : p->source.url, url) ||
        (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) ||
        (!strncmp(p->source.url, "https://", 8) && strncmp(url, "https://", 8)))
        return form_submit(NULL, NULL, "Invalid or insecure form destination");
    unsigned used = 0;
    for (control_t *f = p->controls; f; f = f->next) {
        if (f->form.data != from->form.data || f->disabled || f->kind == RESET ||
            (f->kind == SUBMIT && f != from))
            continue;
        const char *value = f->selected ? f->selected->value : f->value;
        bool skip = (f->kind == CHECK || f->kind == RADIO) && !f->checked;
        if (f->required && (f->kind == RADIO ? !selected_radio(p, f) : (skip || !*value)))
            return form_submit(NULL, NULL, "Complete all required fields");
        char name[256];
        if (skip || !attr(f->tag, "name", name, sizeof(name)) || !*name)
            continue;
        if (f->kind == PASSWORD && (!post || strncmp(url, "https://", 8)))
            return form_submit(NULL, NULL, "Password fields require HTTPS POST");
        if (used)
            data[used++] = '&';
        if (!encode(data, &used, name))
            goto overflow;
        data[used++] = '=';
        if (!encode(data, &used, value) || used + 3 >= sizeof(data))
            goto overflow;
    }
    data[used] = 0;
    url[strcspn(url, post ? "#" : "?#")] = 0;
    if (!post) {
        if (strlen(url) + used + 2 > sizeof(url))
            goto overflow;
        strcat(url, "?");
        strcat(url, data);
    }
    form_submit(url, post ? data : NULL, NULL);
    memset(data, 0, sizeof(data));
    return;
overflow:
    form_submit(NULL, NULL, "Form data too long");
}

bool form_event(page_t *p, control_t *f, ciel_box_t b, const ciel_gui_event_t *e)
{
    if (f->disabled)
        return true;
    bool key = e->type == CIEL_GUI_KEY;
    bool enter = key && e->code == CIEL_KEY_ENTER;
    bool activate = key ? enter || e->ch == ' ' : (e->code & CIEL_GUI_MOUSE_LEFT) != 0;
    if (f->kind == TEXT || f->kind == PASSWORD || f->kind == AREA) {
        if (f->kind == AREA && !key)
            area(NULL, f, b, true, e);
        else if (f->kind == AREA && enter && !(e->mods & CIEL_MOD_CTRL)) {
            unsigned a = f->edit.anchor, c = f->edit.caret, n = strlen(f->value);
            unsigned start = a < c ? a : c, end = a < c ? c : a;
            if (n - (end - start) + 1 < FIELD_SIZE) {
                memmove(f->value + start + 1, f->value + end, n - end + 1);
                f->value[start] = '\n';
                f->edit.anchor = f->edit.caret = start + 1;
                f->edit.first = 0;
            }
        } else if (enter)
            send_form(p, f);
        else if (f->kind != PASSWORD || !(e->mods & CIEL_MOD_CTRL) ||
                 ((e->ch | 32) != 'c' && (e->ch | 32) != 'x'))
            ciel_input_event(&f->edit, b, f->value, FIELD_SIZE, e);
    } else if (f->kind == SELECT && f->selected) {
        if (activate || (key && e->code == CIEL_KEY_DOWN))
            f->selected = f->selected->next ? f->selected->next : f->options;
        else if (key && e->code == CIEL_KEY_UP) {
            option_t *o = f->options;
            while (o->next && o->next != f->selected)
                o = o->next;
            f->selected = o;
        }
    } else if (activate && f->kind == RESET) {
        for (control_t *s = p->controls; s; s = s->next)
            if (s->form.data == f->form.data && s->initial && s->value) {
                strcpy(s->value, s->initial);
                s->checked = s->original;
                s->selected = s->first;
                ciel_input_begin(&s->edit, s->value, false);
            }
    } else if (activate && f->kind == SUBMIT)
        send_form(p, f);
    else if (activate && f->kind == CHECK)
        f->checked = !f->checked;
    else if (activate && f->kind == RADIO) {
        char name[128], other[128];
        attr(f->tag, "name", name, sizeof(name));
        for (control_t *s = p->controls; s; s = s->next)
            if (s->form.data == f->form.data && s->kind == RADIO &&
                attr(s->tag, "name", other, sizeof(other)) && !strcmp(name, other))
                s->checked = false;
        f->checked = true;
    }
    return true;
}
