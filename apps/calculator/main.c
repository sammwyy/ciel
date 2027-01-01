#include <ciel/string.h>
#include <ciel/widgets.h>

typedef struct {
    const char *input;
    unsigned depth;
    int invalid;
} parser_t;

static ciel_widget_view_t ui;
static char expression[64];
static char result[32] = "0";
static int evaluated;
static const char *const buttons[20] = {
    "C", "BS", "(", ")", "7", "8", "9", "/", "4", "5", "6", "*",
    "1", "2", "3", "-", "0", "%", "=", "+",
};

static int32_t parse_expression(parser_t *parser);

static int32_t parse_factor(parser_t *parser)
{
    if (++parser->depth > 16) {
        parser->invalid = 1;
        return 0;
    }
    int negative = *parser->input == '-';
    if (negative || *parser->input == '+')
        parser->input++;
    int32_t value = 0;
    if (*parser->input == '(') {
        parser->input++;
        value = parse_expression(parser);
        if (*parser->input++ != ')')
            parser->invalid = 1;
    } else if (*parser->input >= '0' && *parser->input <= '9') {
        do {
            int digit = *parser->input++ - '0';
            if (value > (INT32_MAX - digit) / 10)
                parser->invalid = 1;
            else
                value = value * 10 + digit;
        } while (*parser->input >= '0' && *parser->input <= '9');
    } else {
        parser->invalid = 1;
    }
    parser->depth--;
    return negative ? -value : value;
}

static int32_t parse_term(parser_t *parser)
{
    int32_t value = parse_factor(parser);
    while (!parser->invalid) {
        char op = *parser->input;
        if (op != '*' && op != '/' && op != '%')
            break;
        parser->input++;
        int32_t rhs = parse_factor(parser);
        if (op == '*') {
            if (__builtin_mul_overflow(value, rhs, &value))
                parser->invalid = 1;
        } else if (!rhs || (value == INT32_MIN && rhs == -1)) {
            parser->invalid = 1;
        } else {
            value = op == '/' ? value / rhs : value % rhs;
        }
    }
    return value;
}

static int32_t parse_expression(parser_t *parser)
{
    int32_t value = parse_term(parser);
    while (!parser->invalid) {
        char op = *parser->input;
        if (op != '+' && op != '-')
            break;
        parser->input++;
        int32_t rhs = parse_term(parser);
        if (op == '+') {
            if (__builtin_add_overflow(value, rhs, &value))
                parser->invalid = 1;
        } else if (__builtin_sub_overflow(value, rhs, &value)) {
            parser->invalid = 1;
        }
    }
    return value;
}

static void calculate(void)
{
    parser_t parser = { .input = expression };
    int32_t value = parse_expression(&parser);
    if (parser.invalid || !expression[0] || *parser.input) {
        ciel_strlcpy(result, "Error", sizeof(result));
    } else {
        if (value < 0) {
            result[0] = '-';
            ciel_u32(result + 1, (uint32_t)(-(int64_t)value));
        } else {
            ciel_u32(result, (uint32_t)value);
        }
    }
    evaluated = 1;
}

static void clear(void)
{
    expression[0] = '\0';
    ciel_strlcpy(result, "0", sizeof(result));
    evaluated = 0;
}

static void layout(ciel_widget_view_t *view, void *context)
{
    (void)context;
    int w = ((int)view->width - 24 - 3 * 6) / 4;
    int h = ((int)view->height - 58 - 12 - 4 * 8) / 5;
    if (h < 24)
        h = 24;
    for (unsigned i = 1; i < view->count; i++) {
        ciel_widget_t *button = &view->nodes[i];
        button->x = 12 + (button->id % 4) * (w + 6);
        button->y = 58 + (button->id / 4) * (h + 8);
        button->width = w;
        button->height = h;
    }
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    if (canvas->ty >= 48)
        return;
    ciel_canvas_fill(canvas, 12, 12, view->width - 24, 36, theme->terminal_bg);
    ciel_canvas_frame(canvas, 12, 12, view->width - 24, 36,
                       theme->border);
    int length = strlen(evaluated ? result : expression);
    const char *shown = evaluated ? result :
                        (length ? expression : result);
    int shown_w = (int)font_measure(canvas->font, shown, 128);
    ciel_canvas_text(canvas, (int)view->width - 20 - shown_w,
                      22, view->width - 32, shown,
                      result[0] == 'E' ? theme->danger : theme->terminal_text);
}

static void press(const char *label)
{
    if (label[0] == '=')
        calculate();
    else if (label[0] == 'C')
        clear();
    else if (label[0] == 'B') {
        size_t len = strlen(expression);
        if (len)
            expression[len - 1] = '\0';
        evaluated = 0;
    } else {
        if (evaluated && label[0] >= '0' && label[0] <= '9')
            expression[0] = '\0';
        size_t len = strlen(expression);
        if (len + 1 < sizeof(expression)) {
            expression[len] = label[0];
            expression[len + 1] = '\0';
        }
        evaluated = 0;
    }
    ciel_widget_invalidate(&ui, 12, 12, ui.width - 24, 36);
}

static void action(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)view;
    (void)context;
    press(buttons[id]);
}

int main(void)
{
    if (ciel_widget_open(&ui, "Calculator", 300, 300) < 0)
        return 1;
    ui.on_layout = layout;
    ui.on_paint = paint;
    ui.on_action = action;
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++)
        if (ciel_widget_add(&ui, 0, CIEL_WIDGET_BUTTON, i, buttons[i], 24, 24, 0) < 0) {
            ciel_widget_close(&ui);
            return 1;
        }
    ciel_gui_event_t event;
    while (ciel_widget_pump(&ui, &event) == 1) {
        if (event.type == CIEL_GUI_CLOSE ||
            (event.type == CIEL_GUI_KEY &&
             event.code == CIEL_KEY_ESCAPE))
            break;
        if (event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_ENTER)
            press("=");
        else if (ciel_widget_event(&ui, &event))
            continue;
        else if (event.type == CIEL_GUI_KEY) {
            char label[2] = { (char)event.ch, '\0' };
            if (event.code == CIEL_KEY_BACKSPACE)
                press("BS");
            else if ((event.ch >= '0' && event.ch <= '9') ||
                     event.ch == '+' || event.ch == '-' || event.ch == '*' ||
                     event.ch == '/' || event.ch == '%' || event.ch == '(' ||
                     event.ch == ')' || event.ch == '=' ||
                     event.ch == 'c' || event.ch == 'C')
                press(event.ch == 'c' ? "C" : label);
        }
    }
    ciel_widget_close(&ui);
    return 0;
}
