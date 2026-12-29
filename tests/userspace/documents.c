#include <ciel/api.h>
#include <ciel/document.h>
#include <ciel/string.h>
#include <ciel/text.h>

static bool shared_arena(void)
{
    ciel_document_pool_t pool = {0};
    ciel_document_slot_t a, b;
    ciel_document_t left = {0}, right = {0};
    ciel_doc_attach(&pool, &a, &left);
    ciel_doc_attach(&pool, &b, &right);
    if (!ciel_doc_edit(&left, 0, 0, "lr", 2) || !ciel_doc_edit(&left, 1, 0, "eft", 3) ||
        !ciel_doc_edit(&right, 0, 0, "rg", 2) || !ciel_doc_edit(&right, 1, 0, "i", 1) ||
        !ciel_doc_reserve(&right, 8193) || ciel_doc_reserve(&right, CIEL_ARENA_MAX) ||
        memcmp(ciel_doc_flatten(&right), "rig", 3) || !ciel_doc_matches(&left, 0, "leftr", 5))
        return false;
    ciel_doc_detach(&b);
    if (!ciel_doc_reserve(&left, CIEL_ARENA_MAX) || memcmp(ciel_doc_flatten(&left), "leftr", 5))
        return false;
    ciel_doc_detach(&a);
    return !pool.first && !pool.used;
}

static bool document_index(void)
{
    static char data[12288];
    static ciel_history_t history;
    ciel_line_index_t lines;
    ciel_document_t d = {.data = data, .capacity = sizeof(data), .history = &history, .lines = &lines};
    memset(data, 'a', sizeof(data));
    data[4095] = data[8192] = '\n';
    if (!ciel_doc_reset(&d, sizeof(data)) || ciel_doc_line(&d, d.length) != 2 ||
        ciel_doc_line_offset(&d, 1) != 4096 || ciel_doc_line_offset(&d, 2) != 8193 ||
        ciel_doc_row_at(&d, 64, 8193).number != 128 || ciel_doc_row(&d, 64, 64).start != 4096 ||
        ciel_doc_edit(&d, 1, 0, "x", 1))
        return false;
    if (!ciel_doc_edit(&d, 4094, 5, "\r\n", 2) || ciel_doc_line_offset(&d, 2) != 8190 ||
        ciel_doc_row(&d, 64, 128).start != 8190 ||
        ciel_doc_prev(&d, 4096) != 4094 || ciel_doc_next(&d, 4094) != 4096)
        return false;
    if (!ciel_doc_replay(&d, false) || ciel_doc_row(&d, 64, 128).start != 8193 ||
        !ciel_doc_replay(&d, true) || ciel_doc_line_offset(&d, 2) != 8190 ||
        ciel_doc_line(&d, d.length) != 2 || ciel_doc_flatten(&d)[8189] != '\n')
        return false;
    memset(data, ' ', sizeof(data));
    memcpy(data + 4095, "/*\nint x;\n*/ \"//\" return", 24);
    ciel_doc_reset(&d, sizeof(data));
    if (ciel_doc_c_at(&d, 4098).kind != CIEL_TEXT_COMMENT ||
        ciel_doc_c_at(&d, 4110).kind != CIEL_TEXT_LITERAL ||
        ciel_doc_c_at(&d, 4114).kind != CIEL_TEXT_KEYWORD ||
        !ciel_doc_edit(&d, 4096, 1, " ", 1) ||
        ciel_doc_c_at(&d, 4098).kind != CIEL_TEXT_KEYWORD)
        return false;
    const char clusters[] = "e\xcc\x81\xf0\x9f\x91\xa9\xf0\x9f\x8f\xbd\xe2\x80\x8d\xf0\x9f\x92\xbb!";
    memcpy(data, clusters, sizeof(clusters));
    ciel_doc_reset(&d, sizeof(clusters)-1);
    if (!ciel_doc_edit(&d, 5, 1, clusters + 5, 1) ||
        ciel_doc_next(&d, 0) != 3 || ciel_doc_next(&d, 3) != 18 || ciel_doc_prev(&d, 18) != 3 ||
        ciel_doc_columns(&d, 0, d.length) != 3 || ciel_utf8_cells(clusters, d.length) != 3 ||
        ciel_utf8_offset(clusters, d.length, 2) != 18 || ciel_utf8_prev(clusters, 18) != 3)
        return false;
    const char sample[] = "a\xc3\xb1z\r\nxy\r\n";
    memcpy(data, sample, sizeof(sample));
    ciel_doc_reset(&d, sizeof(sample)-1);
    ciel_text_row_t row = ciel_doc_row_at(&d, 2, 3);
    return row.start == 3 && row.end == 4 && row.next == 6 && row.number == 1 &&
           ciel_doc_row_next(&d, 2, &row) && row.end == 8 && row.next == 10 &&
           ciel_doc_row_next(&d, 2, &row) && row.start == d.length &&
           !ciel_doc_row_next(&d, 2, &row) && ciel_doc_row(&d, 3, 1).start == 6;
}

static int matches(unsigned kind, const char *name, const char *expected)
{
    char path[CIEL_PATH_MAX], data[32];
    if (ciel_path(kind, name, path, sizeof(path)))
        return 0;
    int fd = ciel_open(path);
    int n = ciel_read(fd, data, sizeof(data));
    return !ciel_close(fd) && n == (int)strlen(expected) && !memcmp(data, expected, n);
}

static int dated_listing(void)
{
    int fd = ciel_opendir("/apps/image_viewer.app/assets");
    ciel_dirent_t entry;
    uint32_t date;
    /* An invalid output must not advance the directory cursor. */
    if (fd < 0 || ciel_readdir_dated(fd, &entry, NULL) >= 0)
        return 0;
    int found = 0;
    while (ciel_readdir_dated(fd, &entry, &date) == 1)
        if (!strcmp(entry.name, "demo.bmp") && date >= 19000101 && entry.size)
            found = 1;
    return !ciel_close(fd) && found;
}

/* Exercise both sides of the editor's editable size boundary. */
int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "copied")) {
        unsigned kind;
        char text[CIEL_CLIPBOARD_MAX + 1];
        int n = ciel_clipboard_get(text, sizeof(text) - 1, &kind);
        if (n <= 0 || kind != CIEL_CLIPBOARD_TEXT || text[n - 1] == 0)
            return 1;
        text[n] = 0;
        return strstr(text, argv[2]) ? 0 : 2;
    }
    if (argc > 1 && (!strcmp(argv[1], "draft") || !strcmp(argv[1], "recovered"))) {
        char original[164], copy[165], path[CIEL_PATH_MAX];
        memset(original, 'a', 160);
        memcpy(original+160, "\r\nok", 4);
        if (!strcmp(argv[1], "draft"))
            return ciel_replace_file("/tmp/draft.txt", -1, original, sizeof(original)) ? 1 : 0;
        int fd = ciel_open("/tmp/draft.txt");
        if (fd < 0 || ciel_read(fd, copy, sizeof(copy)) != sizeof(original) || ciel_close(fd) ||
            memcmp(copy, original, sizeof(original)) ||
            ciel_path(CIEL_PATH_DOCUMENTS, "recovered.txt", path, sizeof(path)))
            return 2;
        fd = ciel_open(path);
        if (fd < 0 || ciel_read(fd, copy, sizeof(copy)) != sizeof(copy) || ciel_close(fd))
            return 3;
        unsigned at = 0;
        while (at < 160 && copy[at] == 'a')
            at++;
        return matches(CIEL_PATH_DOCUMENTS, "other.txt", "second") &&
               at > 0 && at < 160 && copy[at] == 'x' &&
               !memcmp(copy+at+1, original+at, sizeof(original)-at) ? 75 : 4;
    }
    if (argc > 1 && !strcmp(argv[1], "unicode")) {
        if (!shared_arena() || !document_index())
            return 2;
        const char sample[] = "uno uno\r\nn\xcc\x83\xc3\xbc\r\n";
        return ciel_replace_file("/tmp/unicode.txt", -1, sample, sizeof(sample)-1) ? 1 : 0;
    }
    if (argc > 1 && !strcmp(argv[1], "verify-unicode"))
        return matches(CIEL_PATH_TEMP, "unicode.txt", "double double\r\n\xc3\xbc\r\nx\r\n") ? 74 : 1;
    if (argc > 1 && !strcmp(argv[1], "picker"))
        return matches(CIEL_PATH_DOCUMENTS, "first.txt", "one two three") &&
               matches(CIEL_PATH_TEMP, "original.txt", "external\n") &&
               matches(CIEL_PATH_TEMP, "result.md", "xyzwalpha\n") &&
               matches(CIEL_PATH_TEMP, "replaced.txt", "xyzalpha\n") ? 72 : 10;
    if (argc > 1 && !strcmp(argv[1], "short-bmp")) {
        /* Valid header and one scanline: a failed decode has already
         * written pixels by the time the next row hits EOF. */
        char row[54 + 128 * 3];
        int fd = ciel_open("/apps/image_viewer.app/assets/demo.bmp");
        if (fd < 0 || ciel_read(fd, row, sizeof(row)) != sizeof(row) || ciel_close(fd))
            return 11;
        return ciel_replace_file("/tmp/short.bmp", -1, row, sizeof(row)) ? 12 : 73;
    }
    if (argc > 1 && !strcmp(argv[1], "files")) {
        ciel_dirent_t info;
        return matches(CIEL_PATH_HOME, "entry.ini", "alpha\n") &&
               matches(CIEL_PATH_HOME, "second.txt", "beta\n") &&
               matches(CIEL_PATH_DOCUMENTS, "renamed.ini", "alpha\n") &&
               matches(CIEL_PATH_DOCUMENTS, "second.txt", "beta\n") &&
               ciel_stat("/tmp/renamed.ini", &info) == CIEL_ERR_NOT_FOUND ? 71 : 9;
    }
    if (argc > 1 && !strcmp(argv[1], "conflict"))
        return matches(CIEL_PATH_HOME, "0-change.txt", "external\n") &&
               matches(CIEL_PATH_DOCUMENTS, "copy.txt", "xoriginal\n") ? 69 : 7;
    int create = argc > 1 && !strcmp(argv[1], "create");
    if (create && !dated_listing())
        return 8;
    char block[1024];
    for (int large = 0; large < 2; large++) {
        const char *path = large ? "/tmp/view.txt" : "/tmp/edit.txt";
        int fd = ciel_open_flags(path, create ? CIEL_O_CREAT | CIEL_O_WRONLY : CIEL_O_RDONLY);
        if (fd < 0)
            return 1;
        if (!create && !large && (ciel_read(fd, block, 1) != 1 || block[0] != 'x'))
            return 2;
        for (unsigned i = 0; i < (large ? 257u : 8u); i++) {
            if (create) {
                memset(block, 'a' + i % 26, sizeof(block));
                if (ciel_write(fd, block, sizeof(block)) != sizeof(block))
                    return 3;
            } else {
                if (ciel_read(fd, block, sizeof(block)) != sizeof(block))
                    return 4;
                for (unsigned j = 0; j < sizeof(block); j++)
                    if (block[j] != (char)('a' + i % 26))
                        return 5;
            }
        }
        if (!create && ciel_read(fd, block, 1) != 0)
            return 6;
        ciel_close(fd);
        if (!create)
            ciel_unlink(path);
    }
    return 0;
}
