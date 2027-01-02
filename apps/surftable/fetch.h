#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <ciel/apps.h>

enum { URL_SIZE = 2048, FORM_BYTES = 8192 };
enum { LOAD_ASSET, LOAD_PAGE, LOAD_FILE, LOAD_MEDIA };
enum { DL_DECISION_NONE = 0, DL_DECISION_SAVE = 1, DL_DECISION_CANCEL = 2 };
enum { DL_PRE_CAP = 128 * 1024 };

/* Shared only with the loader child. The parent consumes the result after
 * wait; page bodies go to a staged descriptor while file downloads stream
 * straight to a .partialdownload file in Downloads. */
typedef struct {
    char url[URL_SIZE], effective[URL_SIZE], form[FORM_BYTES], error[112];
    unsigned limit, size;
    char filename[128];
    char partial_path[CIEL_PATH_MAX];
    uint32_t pre_cap;
    uint32_t content_length;
    volatile uint32_t dl_ready;
    volatile uint32_t dl_paused;
    volatile uint32_t dl_decision;
    unsigned mode;
    bool local, plain, post, latin, attachment, binary;
} fetch_t;

static inline int fetch_hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline void fetch_suggest_name(const char *url, const char *provided, char name[CIEL_NAME_MAX])
{
    const char *start = provided && *provided ? provided : url;
    const char *end = start;
    if (start == url) {
        while (*end && *end != '?' && *end != '#')
            end++;
    } else {
        while (*end)
            end++;
    }
    const char *base = end;
    while (base > start && base[-1] != '/' && base[-1] != '\\')
        base--;
    unsigned n = 0;
    while (base < end && n < CIEL_NAME_MAX - 1) {
        unsigned char ch = (unsigned char)*base++;
        if (ch == '%' && base + 1 < end) {
            int hi = fetch_hex_val(base[0]), lo = fetch_hex_val(base[1]);
            if (hi >= 0 && lo >= 0) {
                ch = (unsigned char)((hi << 4) | lo);
                base += 2;
            }
        }
        if (ch == '/' || ch == '\\')
            ch = '_';
        if (!n && (ch == '.' || ch == ' '))
            continue;
        bool bad = ch < 32 || ch >= 127 || ch == ':' || ch == '*' || ch == '?' ||
                   ch == '"' || ch == '<' || ch == '>' || ch == '|';
        name[n++] = bad ? '_' : (char)ch;
    }
    while (n > 0 && name[n - 1] == ' ')
        n--;
    name[n] = 0;
    if (!n) {
        const char *fallback = "download";
        for (unsigned i = 0; fallback[i]; i++)
            name[i] = fallback[i];
        name[8] = 0;
    }
}
