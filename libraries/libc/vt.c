#include "include/ciel/vt.h"

enum { TEXT, ESC, CSI, DISCARD, STRING, STRING_ESC, CHARSET };

static unsigned limit(unsigned value, unsigned max)
{
    return value < max ? value : max;
}

uint8_t ciel_vt_color(const ciel_vt_t *vt)
{
    unsigned fg = vt->fg | (vt->bold ? 8 : 0);
    return vt->inverse ? (fg << 4) | vt->bg : (vt->bg << 4) | fg;
}

static void style(ciel_vt_t *vt)
{
    for (unsigned i = 0; i <= vt->index; i++) {
        unsigned p = vt->params[i];
        if (!p) {
            vt->fg = 7;
            vt->bold = vt->inverse = vt->bg = 0;
        } else if (p == 1 || p == 22)
            vt->bold = p == 1;
        else if (p == 7 || p == 27)
            vt->inverse = p == 7;
        else if (p == 39)
            vt->fg = 7;
        else if (p == 49)
            vt->bg = 0;
        else if (p >= 30 && p <= 37)
            vt->fg = p - 30;
        else if (p >= 40 && p <= 47)
            vt->bg = p - 40;
        else if (p >= 90 && p <= 97)
            vt->fg = p - 90 + 8;
        else if (p >= 100 && p <= 107)
            vt->bg = p - 100 + 8;
        else if ((p == 38 || p == 48) && i < vt->index) {
            /* Don't interpret RGB components as independent attributes. */
            unsigned mode = vt->params[++i];
            if (mode == 2)
                i += 3;
            else if (mode == 5 && i < vt->index) {
                unsigned color = vt->params[++i];
                if (color < 16) {
                    if (p == 38)
                        vt->fg = color;
                    else
                        vt->bg = color;
                }
            }
        }
    }
}

static int command(ciel_vt_t *vt, unsigned c, unsigned cols, unsigned rows,
                   unsigned x, unsigned y)
{
    unsigned p = vt->params[0], n = p ? p : 1;
    if (vt->private_mode) {
        if (p == 1049 && (c == 'h' || c == 'l')) {
            if (vt->alternate == (c == 'h'))
                return CIEL_VT_SKIP;
            return c == 'h' ? CIEL_VT_ENTER : CIEL_VT_LEAVE;
        }
        if (p != 25 || (c != 'h' && c != 'l'))
            return CIEL_VT_SKIP;
        vt->hidden = c == 'l';
        return CIEL_VT_CURSOR;
    }
    vt->x = limit(x, cols - 1);
    vt->y = limit(y, rows - 1);
    unsigned line = vt->y * cols;
    unsigned at = line + vt->x;
    unsigned bottom = vt->lower ? vt->lower : rows;
    switch (c) {
    case 'r': {
        unsigned last = vt->index && vt->params[1] ? vt->params[1] : rows;
        if (n >= last || last > rows)
            return CIEL_VT_SKIP;
        vt->upper = n - 1;
        vt->lower = last == rows ? 0 : last;
        vt->x = vt->y = 0;
        break;
    }
    case 'L': case 'M': case 'S': case 'T':
        vt->first = (c == 'L' || c == 'M') ? vt->y : vt->upper;
        if (vt->first < vt->upper || vt->first >= bottom)
            return CIEL_VT_SKIP;
        vt->end = bottom;
        vt->scroll = limit(n, bottom - vt->first);
        if (c == 'L' || c == 'T')
            vt->scroll = -vt->scroll;
        if (c == 'L' || c == 'M')
            vt->x = 0;
        return CIEL_VT_SCROLL;
    case 's':
        vt->saved_x = vt->x;
        vt->saved_y = vt->y;
        return CIEL_VT_SKIP;
    case 'u':
        vt->x = limit(vt->saved_x, cols - 1);
        vt->y = limit(vt->saved_y, rows - 1);
        break;
    case 'H': case 'f':
        vt->y = limit(n - 1, rows - 1);
        vt->x = vt->index && vt->params[1] ? limit(vt->params[1] - 1, cols - 1) : 0;
        break;
    case 'G': case '`': vt->x = limit(n - 1, cols - 1); break;
    case 'd': vt->y = limit(n - 1, rows - 1); break;
    case 'A': case 'F':
        vt->y -= limit(vt->y, n);
        if (c == 'F') vt->x = 0;
        break;
    case 'B': case 'E':
        vt->y += limit(rows - 1 - vt->y, n);
        if (c == 'E') vt->x = 0;
        break;
    case 'C': vt->x += limit(cols - 1 - vt->x, n); break;
    case 'D':
        /* Ciel's shell edits wrapped input by stepping across line breaks. */
        at = line + limit(x, cols);
        at -= limit(at, n);
        vt->y = at / cols;
        vt->x = at % cols;
        break;
    case 'K': case 'J':
        if (p > 2)
            return CIEL_VT_SKIP;
        vt->first = !p ? at : c == 'K' ? line : 0;
        vt->end = p == 1 ? at + 1 : c == 'K' ? line + cols : rows * cols;
        return CIEL_VT_ERASE;
    case 'X':
        vt->first = at;
        vt->end = at + limit(n, cols - vt->x);
        return CIEL_VT_ERASE;
    case 'm':
        style(vt);
        return CIEL_VT_STYLE;
    default: return CIEL_VT_SKIP;
    }
    return CIEL_VT_MOVE;
}

int ciel_vt_feed(ciel_vt_t *vt, unsigned char c, unsigned cols, unsigned rows,
                 unsigned x, unsigned y)
{
    if (!cols || !rows || cols > 65535 || rows > 65535)
        return CIEL_VT_SKIP;
    if (vt->upper >= rows || vt->lower > rows)
        vt->upper = vt->lower = 0;
    if (c == 24 || c == 26) {
        vt->state = TEXT;
        return CIEL_VT_SKIP;
    }
    if (vt->state == STRING || vt->state == STRING_ESC) {
        if (c == 7 || (vt->state == STRING_ESC && c == '\\'))
            vt->state = TEXT;
        else
            vt->state = c == 27 ? STRING_ESC : STRING;
        return CIEL_VT_SKIP;
    }
    if (c == 27) {
        vt->state = ESC;
        vt->params[0] = vt->index = vt->private_mode = 0;
        return CIEL_VT_SKIP;
    }
    if (vt->state == TEXT && c == '\n' && (vt->upper || vt->lower || vt->alternate)) {
        if (y + 1 == (vt->lower ? vt->lower : rows)) {
            vt->params[0] = vt->private_mode = 0;
            int action = command(vt, 'S', cols, rows, x, y);
            vt->x = 0;
            return action;
        }
        if (y + 1 >= rows) {
            vt->x = 0;
            vt->y = rows - 1;
            return CIEL_VT_MOVE;
        }
    }
    if (vt->state == TEXT)
        return CIEL_VT_TEXT;
    if (vt->state == ESC || vt->state == CHARSET) {
        unsigned state = vt->state;
        vt->state = TEXT;
        if (state == CHARSET)
            return CIEL_VT_SKIP;
        if (c == '[')
            vt->state = CSI;
        else if (c == ']' || c == 'P' || c == '^' || c == '_')
            vt->state = STRING;
        else if (c == '(' || c == ')')
            vt->state = CHARSET;
        else if (c == '7' || c == '8')
            return command(vt, c == '7' ? 's' : 'u', cols, rows, x, y);
        else if (c == 'M' || c == 'D') {
            unsigned bottom = vt->lower ? vt->lower : rows;
            if (c == 'M')
                return command(vt, y == vt->upper ? 'T' : 'A', cols, rows, x, y);
            return command(vt, y + 1 == bottom ? 'S' : 'B', cols, rows, x, y);
        }
        return CIEL_VT_SKIP;
    }
    if (c >= 0x40 && c <= 0x7e) {
        unsigned state = vt->state;
        vt->state = TEXT;
        return state == CSI ? command(vt, c, cols, rows, x, y) : CIEL_VT_SKIP;
    }
    if (vt->state == DISCARD)
        return CIEL_VT_SKIP;
    if (c >= '0' && c <= '9')
        vt->params[vt->index] = limit(vt->params[vt->index] * 10u + c - '0', 65535);
    else if (c == ';' && vt->index + 1u < sizeof(vt->params) / sizeof(vt->params[0]))
        vt->params[++vt->index] = 0;
    else if (c == '?' && !vt->index && !vt->params[0])
        vt->private_mode = 1;
    else
        vt->state = DISCARD;
    return CIEL_VT_SKIP;
}
