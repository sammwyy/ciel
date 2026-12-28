#ifndef CIEL_ARCHIVER_H
#define CIEL_ARCHIVER_H

#include <ciel/file_dialog.h>
#include <ciel/widgets.h>
#include <stdbool.h>
#include <stdint.h>

enum {
    ARCH_HEADER = 24,
    ARCH_LIST_Y = CIEL_MENU_HEIGHT + ARCH_HEADER,
    ARCH_ROW_H = 22,
    ARCH_STATUS_H = 25,
    ARCH_TRACK = 15,
    ARCH_MAX_ENTRIES = 256,
    ARCH_MAX_PAYLOAD = 16u * 1024u * 1024u,
};

enum {
    ARCH_FMT_NONE = 0,
    ARCH_FMT_ZIP,
    ARCH_FMT_STORE,
    ARCH_FMT_ZIP_BZ,
    ARCH_FMT_ZIP_LZMA,
    ARCH_FMT_ZIP_ZSTD,
    ARCH_FMT_TAR,
    ARCH_FMT_TGZ,
    ARCH_FMT_TBZ,
    ARCH_FMT_TXZ,
    ARCH_FMT_TZST,
    ARCH_FMT_GZ,
    ARCH_FMT_BZ,
    ARCH_FMT_XZ,
    ARCH_FMT_ZST,
    ARCH_FMT_LZMA,
    ARCH_FMT_COUNT
};

enum {
    COL_NAME = 0,
    COL_SIZE,
    COL_TYPE,
    COL_PATH,
    COL_END,
};

enum {
    ACT_OPEN = 1,
    ACT_NEW,
    ACT_LOCK,
    ACT_ADD_FILES,
    ACT_ADD_FOLDER,
    ACT_REMOVE,
    ACT_SAVE,
    ACT_EXTRACT_ALL,
    ACT_EXTRACT_SEL,
    ACT_RELOAD,
    ACT_UP,
    ACT_ENTER,
    ACT_FLAT,
    ACT_SORT_NAME,
    ACT_SORT_SIZE,
    ACT_SORT_TYPE,
    ACT_SORT_PATH,
    ACT_CLOSE,
    ACT_FORMAT,
};

enum {
    PICK_NONE = 0,
    PICK_OPEN,
    PICK_ADD_FILES,
    PICK_ADD_FOLDER,
    PICK_EXTRACT_ALL,
    PICK_EXTRACT_SEL,
    PICK_DROP,
    PICK_SAVE,
};

typedef struct {
    char path[CIEL_PATH_MAX];
    char source[CIEL_PATH_MAX]; /* filesystem source path in staging mode */
    uint32_t size;
    bool dir;
} arch_entry_t;

typedef struct {
    char name[CIEL_NAME_MAX];
    char full_path[CIEL_PATH_MAX];
    const char *icon;
    const char *type;
    uint32_t size;
    int entry_index; /* -1 for '..' or synthetic folder */
    bool dir;
    bool parent_link;
} arch_row_t;

typedef struct {
    arch_entry_t *entries;
    unsigned entry_count, entry_cap;
    arch_row_t *rows;
    unsigned row_count, row_cap;
    uint64_t total_bytes;

    int format;
    char password[128];
    bool creating;
    bool flat;
    int sort;
    bool descending;

    char archive_path[CIEL_PATH_MAX];
    char subdir[CIEL_PATH_MAX];
    char status[96];
    bool status_error;

    unsigned selected, scroll;
    bool drag_scroll;
} archiver_t;

/* Archive operations (archive_ops.c) */
void arch_clear(archiver_t *a);
void arch_start_new(archiver_t *a, int format);
int arch_open(archiver_t *a, const char *path, bool reuse_password);
void arch_choose(archiver_t *a, int format);
const char *arch_suggest(const archiver_t *a, char name[CIEL_NAME_MAX]);
int arch_add_file(archiver_t *a, const char *disk_path);
int arch_add_folder(archiver_t *a, const char *disk_dir);
bool arch_remove_selected(archiver_t *a);
int arch_save(archiver_t *a, const char *dest_path);
int arch_extract(archiver_t *a, const char *dest_dir, const char *only_prefix, bool only_dir, bool replace);
void arch_rebuild_rows(archiver_t *a);
void arch_format_size(char out[24], uint64_t bytes);
const char *arch_format_name(int format, bool creating);
const char *arch_basename(const char *path);

/* View and layout (view.c) */
int arch_column_x(const archiver_t *a, int width, int column);
ciel_scrollbar_t arch_scrollbar(const archiver_t *a, int width, int height);
void arch_paint(ciel_canvas_t *c, const archiver_t *a);

#endif
