/* Host-side unit tests for the portable parts of Ciel: path handling, the
 * in-memory filesystem, the shell parser and the built-in commands.
 *
 * Built and run with `make test`; compiled with AddressSanitizer so that
 * memory errors in the filesystem show up here rather than in the kernel.
 */

#define _GNU_SOURCE
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ciel/fs.h>
#include <ciel/catalog.h>
#include <ciel/codec.h>
#include <ciel/image.h>
#include <ciel/memory_policy.h>
#include <ciel/elf.h>
#include <ciel/path.h>
#include <ciel/sh.h>
#include <ciel/storage.h>
#include <ciel/tar.h>
#include <uapi/ciel/syscall.h>

static int checks;
static int failures;
static const char *current_suite = "";

#define CHECK(cond)                                                           \
    do {                                                                      \
        checks++;                                                             \
        if (!(cond)) {                                                        \
            failures++;                                                       \
            printf("  FAIL %s:%d in %s: %s\n", __FILE__, __LINE__,            \
                   current_suite, #cond);                                     \
        }                                                                     \
    } while (0)

#define CHECK_STR(actual, expected)                                           \
    do {                                                                      \
        checks++;                                                             \
        const char *a_ = (actual);                                            \
        const char *e_ = (expected);                                          \
        if (strcmp(a_, e_) != 0) {                                            \
            failures++;                                                       \
            printf("  FAIL %s:%d in %s:\n    expected: %s\n    actual  : %s\n",\
                   __FILE__, __LINE__, current_suite, e_, a_);                \
        }                                                                     \
    } while (0)

#define SUITE(name)                                                           \
    current_suite = name;                                                     \
    printf("- %s\n", name)

/* Helpers */

/* Run a command line in a fresh-ish shell and return its output. The caller
 * must free the returned string. */
static char *run(shell_t *sh, const char *line, int *status_out)
{
    stream_t out;
    stream_init(&out);
    int status = shell_execute(sh, line, &out);
    if (status_out)
        *status_out = status;
    char *text = strdup(stream_text(&out));
    stream_free(&out);
    return text;
}

static void check_output(shell_t *sh, const char *line, const char *expected)
{
    char *text = run(sh, line, NULL);
    checks++;
    if (strcmp(text, expected) != 0) {
        failures++;
        printf("  FAIL command '%s' in %s:\n    expected: %s\n    actual  : %s\n",
               line, current_suite, expected, text);
    }
    free(text);
}

static bool output_contains(shell_t *sh, const char *line, const char *needle)
{
    char *text = run(sh, line, NULL);
    bool  hit  = strstr(text, needle) != NULL;
    free(text);
    return hit;
}

static void check_failure(shell_t *sh, const char *line)
{
    int status;
    char *text = run(sh, line, &status);
    if (!status || !*text)
        printf("  Expected a diagnostic and failure for '%s'\n", line);
    CHECK(status != 0 && *text);
    free(text);
}

/* Path normalisation */

static void test_paths(void)
{
    SUITE("path normalisation");
    char buf[256];

    path_normalize("/", buf, sizeof(buf));
    CHECK_STR(buf, "/");
    path_normalize("/home", buf, sizeof(buf));
    CHECK_STR(buf, "/home");
    path_normalize("/home/", buf, sizeof(buf));
    CHECK_STR(buf, "/home");
    path_normalize("//home///user//", buf, sizeof(buf));
    CHECK_STR(buf, "/home/user");
    path_normalize("/home/./user/../other", buf, sizeof(buf));
    CHECK_STR(buf, "/home/other");
    path_normalize("/..", buf, sizeof(buf));
    CHECK_STR(buf, "/");
    path_normalize("/a/b/c/../../..", buf, sizeof(buf));
    CHECK_STR(buf, "/");
    path_normalize("/a/../../b", buf, sizeof(buf));
    CHECK_STR(buf, "/b");

    path_join("/home", "documents", buf, sizeof(buf));
    CHECK_STR(buf, "/home/documents");
    path_join("/home/documents", "..", buf, sizeof(buf));
    CHECK_STR(buf, "/home");
    path_join("/home", "/tmp/x", buf, sizeof(buf));
    CHECK_STR(buf, "/tmp/x");
    path_join("/", "a/b/../c", buf, sizeof(buf));
    CHECK_STR(buf, "/a/c");

    CHECK_STR(path_basename("/home/user/notes.txt"), "notes.txt");
    CHECK_STR(path_basename("notes.txt"), "notes.txt");
    CHECK_STR(path_basename("/"), "/");

    path_dirname("/home/user/notes.txt", buf, sizeof(buf));
    CHECK_STR(buf, "/home/user");
    path_dirname("/notes.txt", buf, sizeof(buf));
    CHECK_STR(buf, "/");

    CHECK(path_has_suffix("readme.TXT", ".txt"));
    CHECK(!path_has_suffix("readme", ".txt"));
}

/* Filesystem */

static void test_fs_basics(void)
{
    SUITE("filesystem basics");
    fs_init();

    fs_node_t *root = fs_root();
    CHECK(root != NULL);
    CHECK(root->type == FS_DIR);
    CHECK(fs_child(root, "users") != NULL);
    CHECK(fs_child(root, "system") != NULL);
    CHECK(fs_child(root, "tmp") != NULL);
    CHECK(fs_child(root, "nope") == NULL);

    char buf[FS_PATH_MAX];
    fs_path(root, buf, sizeof(buf));
    CHECK_STR(buf, "/");

    fs_node_t *node = NULL;
    CHECK(fs_resolve(root, CIEL_DEFAULT_HOME, &node) == FS_OK);
    fs_path(node, buf, sizeof(buf));
    CHECK_STR(buf, CIEL_DEFAULT_HOME);

    CHECK(fs_resolve(root, CIEL_DEFAULT_HOME "/documents", &node) == FS_OK);
    fs_path(node, buf, sizeof(buf));
    CHECK_STR(buf, CIEL_DEFAULT_HOME "/documents");
    CHECK(node->type == FS_DIR);

    /* Relative resolution and parent traversal. */
    fs_node_t *home = NULL;
    CHECK(fs_resolve(root, "users/sammy", &home) == FS_OK);
    CHECK(fs_resolve(home, "documents/../documents", &node) == FS_OK);
    CHECK(fs_resolve(home, "../../users/./sammy/documents", &node) == FS_OK);
    CHECK(fs_resolve(home, "..", &node) == FS_OK &&
          node == fs_child(root, "users"));
    CHECK(fs_resolve(root, "..", &node) == FS_OK && node == root);
    CHECK(fs_resolve(root, "/missing", &node) == FS_ERR_NOENT);
    CHECK(fs_resolve(root, "/system/docs/README.txt/x", &node) == FS_ERR_NOTDIR);

    fs_shutdown();
}

static void test_fs_mutation(void)
{
    SUITE("filesystem mutation");
    fs_init();
    fs_node_t *root = fs_root();
    fs_node_t *node = NULL;

    CHECK(fs_mkdir(root, "/work", &node) == FS_OK);
    CHECK(fs_mkdir(root, "/work", NULL) == FS_ERR_EXIST);
    CHECK(fs_mkdir(root, "/a/b/c", NULL) == FS_ERR_NOENT);
    CHECK(fs_mkdir_p(root, "/a/b/c", &node) == FS_OK);
    CHECK(fs_resolve(root, "/a/b/c", &node) == FS_OK);
    CHECK(fs_mkdir_p(root, "/a/b/c", NULL) == FS_OK); /* idempotent */

    CHECK(fs_create(root, "/work/notes.txt", &node) == FS_OK);
    CHECK(fs_write(node, "hello", 5) == FS_OK);
    CHECK(fs_size(node) == 5);
    CHECK(memcmp(fs_data(node), "hello", 5) == 0);
    char slice[4] = { 0 };
    CHECK(fs_read_at(node, 1, slice, 3));
    CHECK(memcmp(slice, "ell", 3) == 0);
    CHECK(fs_append(node, " world", 6) == FS_OK);
    CHECK(fs_size(node) == 11);
    CHECK(memcmp(fs_data(node), "hello world", 11) == 0);

    /* Large content forces the buffer to grow repeatedly. */
    char big[5000];
    memset(big, 'x', sizeof(big));
    CHECK(fs_write(node, big, sizeof(big)) == FS_OK);
    CHECK(fs_size(node) == sizeof(big));
    CHECK(fs_write(node, "small", 5) == FS_OK);
    CHECK(fs_size(node) == 5);
    CHECK(fs_write_at(node, 2, "XY", 2) == FS_OK);
    CHECK(memcmp(fs_data(node), "smXYl", 5) == 0);
    CHECK(fs_write_at(node, 7, "Z", 1) == FS_OK);
    CHECK(fs_size(node) == 8);
    CHECK(memcmp(fs_data(node), "smXYl\0\0Z", 8) == 0);
    CHECK(fs_bind_external(node, "immutable", 9) == FS_OK);
    CHECK(fs_write_at(node, 1, "A", 1) == FS_OK);
    CHECK(memcmp(fs_data(node), "iAmutable", 9) == 0);
    CHECK(node->data_borrowed == false);
    CHECK(fs_write(node, "small", 5) == FS_OK);

    /* Rename keeps contents and ordering. */
    CHECK(fs_rename(node, "renamed.txt") == FS_OK);
    CHECK(fs_resolve(root, "/work/renamed.txt", &node) == FS_OK);
    CHECK(fs_size(node) == 5);
    CHECK(fs_resolve(root, "/work/notes.txt", NULL) == FS_ERR_NOENT);
    CHECK(fs_rename(fs_root(), "x") == FS_ERR_ROOT);
    CHECK(fs_rename(node, "bad/name") == FS_ERR_INVAL);

    /* Copy duplicates content, not the node. */
    CHECK(fs_copy(root, "/work/renamed.txt", "/work/copy.txt", false) == FS_OK);
    fs_node_t *copy = NULL;
    CHECK(fs_resolve(root, "/work/copy.txt", &copy) == FS_OK);
    CHECK(copy != node);
    CHECK(fs_size(copy) == 5);
    CHECK(fs_write(copy, "changed!", 8) == FS_OK);
    CHECK(fs_size(node) == 5); /* the original is untouched */

    /* Copying a directory needs -r semantics. */
    CHECK(fs_copy(root, "/work", "/work2", false) == FS_ERR_ISDIR);
    CHECK(fs_copy(root, "/work", "/work2", true) == FS_OK);
    CHECK(fs_resolve(root, "/work2/renamed.txt", &node) == FS_OK);
    CHECK(fs_copy(root, "/work", "/work/inner", true) == FS_ERR_LOOP);

    /* Move into a directory and onto a new name. */
    CHECK(fs_move(root, "/work2/copy.txt", "/tmp") == FS_OK);
    CHECK(fs_resolve(root, "/tmp/copy.txt", &node) == FS_OK);
    CHECK(fs_move(root, "/tmp/copy.txt", "/tmp/moved.txt") == FS_OK);
    CHECK(fs_resolve(root, "/tmp/moved.txt", &node) == FS_OK);
    CHECK(fs_move(root, "/work", "/work/sub") == FS_ERR_LOOP);
    CHECK(fs_move(root, "/nope", "/tmp") == FS_ERR_NOENT);

    /* Removal rules. */
    CHECK(fs_remove(root, "/work2", false) == FS_ERR_NOTEMPTY);
    CHECK(fs_remove(root, "/work2", true) == FS_OK);
    CHECK(fs_resolve(root, "/work2", NULL) == FS_ERR_NOENT);
    CHECK(fs_remove(root, "/tmp/moved.txt", false) == FS_OK);
    CHECK(fs_remove(root, "/", true) == FS_ERR_ROOT);
    CHECK(fs_remove(root, "/nope", false) == FS_ERR_NOENT);

    /* Children stay sorted by name. */
    fs_mkdir(root, "/sorted", NULL);
    fs_create(root, "/sorted/zebra", NULL);
    fs_create(root, "/sorted/apple", NULL);
    fs_create(root, "/sorted/mango", NULL);
    fs_node_t *dir = NULL;
    fs_resolve(root, "/sorted", &dir);
    CHECK_STR(dir->children->name, "apple");
    CHECK_STR(dir->children->next->name, "mango");
    CHECK_STR(dir->children->next->next->name, "zebra");
    CHECK(fs_child_count(dir) == 3);

    fs_shutdown();
}

/* Each mock disk has one FAT16 partition. Read both *after* probing the
 * second disk to catch dangling or reused partition contexts. */
static bool read_disk(block_device_t *disk, uint64_t sector, void *out, uint32_t n)
{
    uint8_t *b = out;
    if (n != 1)
        return false;
    memset(b, 0, BLOCK_SECTOR_SIZE);
    if (sector == 0) {
        b[446 + 4] = 6;
        b[446 + 8] = 1;
        b[446 + 13] = 32;
    } else if (sector == 1) {
        b[12] = 2; /* 512 bytes/sector, one sector/cluster */
        b[13] = b[14] = b[16] = 1;
        b[17] = 16;
        b[20] = b[22] = 32;
        b[38] = 0x29;
        b[39] = disk->name[0];
    } else if (sector == 34) {
        memcpy(b, "Backup     ", 11);
        b[11] = 8;
        memcpy(b + 32, "VALUE   TXT", 11);
        b[32 + 26] = 2;
        b[32 + 28] = 1;
        return true;
    } else if (sector == 35) {
        b[0] = disk->name[0];
        return true;
    } else {
        return false;
    }
    b[510] = 0x55;
    b[511] = 0xaa;
    return true;
}

static void test_volumes(void)
{
    SUITE("distinct read-only volumes with identical FAT labels");
    fs_init();
    fs_seal();
    block_device_t a = { .name = "a", .sector_size = BLOCK_SECTOR_SIZE,
                         .sector_count = 8193, .read = read_disk };
    block_device_t b = a;
    b.name[0] = 'b';
    CHECK(storage_mount_device(&a) == 1);
    fs_node_t *dir = fs_child(fs_root(), "volumes");
    fs_node_t *first = fs_child(fs_child(dir, "Backup"), "VALUE.TXT");
    char value;
    CHECK(fs_read_at(first, 0, &value, 1) && value == 'a');
    CHECK(storage_mount_device(&b) == 1);
    CHECK(fs_child_count(dir) == 2);
    fs_node_t *second = fs_child(fs_child(dir, "Backup-00000062"), "VALUE.TXT");
    CHECK(fs_read_at(second, 0, &value, 1) && value == 'b');
    block_reclaim();
    file_t *open;
    CHECK(file_open(first, 0, &open) == FS_OK);
    fs_hold(second);
    mount_t *mount = first->vnode.mount;
    fs_reclaim();
    CHECK(storage_unmount(mount) == FS_ERR_BUSY);
    CHECK(file_read(open, &value, 1) == 1 && value == 'a');
    block_remove(&a);
    CHECK(file_seek(open, 0) == 0 && file_read(open, &value, 1) < 0);
    file_close(open);
    CHECK(storage_unmount(mount) == FS_OK && !a.refs);
    CHECK(fs_read_at(second, 0, &value, 1) && value == 'b');
    CHECK(fs_remove_node(dir, true) == FS_ERR_ROFS);
    fs_shutdown();
    CHECK(b.refs && fs_read_at(second, 0, &value, 1) && value == 'b');
    fs_drop(second);
    CHECK(!b.refs && !fs_node_count());
}

/* A generated FAT32 disk with no resident file payload or directory tree. */
static bool generated_read(block_device_t *d, uint64_t lba, void *out, uint32_t count)
{
    if (count != 1)
        return false;
    uint8_t *b = out;
    memset(b, 0, 512);
    if (lba == 0) {
        b[12] = 2;
        b[13] = b[14] = b[16] = 1;
        b[34] = 2;
        b[37] = 4;
        b[44] = 2;
        b[510] = 0x55;
        b[511] = 0xaa;
    } else if (lba <= 1024) {
        for (unsigned i = 0; i < 128; i++) {
            uint32_t cluster = (lba - 1) * 128 + i;
            uint32_t next = cluster == 257 ? 0xfffffff : cluster + 1;
            memcpy(b + i * 4, &next, 4);
        }
    } else if (lba < 1281) {
        for (unsigned i = 0; i < 16; i++) {
            unsigned index = (lba - 1025) * 16 + i;
            uint8_t *e = b + i * 32;
            snprintf((char *)e, 12, "%08uBIN", index);
            if (!index) {
                e[26] = 2;
                e[27] = 1;
                e[31] = 1;
            }
        }
    } else {
        memset(b, (uint8_t)(lba - 1281), 512);
    }
    return true;
}

static void complete_cancel(fs_io_request_t *r, void *arg)
{
    *(bool *)arg = !fs_io_ok(r) && fs_io_size(r) == 1024;
    fs_io_release(r);
}

static void test_lazy_io(void)
{
    SUITE("stream a 16 MiB FAT32 file with two independent cursors");
    fs_init();
    block_device_t dev = { .sector_size = 512, .sector_count = 131072,
                           .read = generated_read };
    size_t nodes = fs_node_count();
    mount_t *mount;
    CHECK(storage_probe(&dev, false, &mount) == FS_OK);
    CHECK(fs_child_count(mount->root) == 4096 && fs_node_count() == nodes + 1);
    fs_node_t *n = fs_child(mount->root, "00000000.bin");
    file_t *a, *b;
    CHECK(file_open(n, 0, &a) == FS_OK && file_open(n, 0, &b) == FS_OK);
    file_t *shared = file_share(a);
    uint8_t bytes[512];
    bool ok = true;
    for (unsigned i = 0; i < 32768; i++)
        if (file_read(i & 1 ? a : shared, bytes, 512) != 512 || bytes[0] != (uint8_t)i)
            ok = false;
    CHECK(ok && file_read(a, bytes, 1) == 0 && file_read(b, bytes, 1) == 1 && !bytes[0]);
    CHECK(fs_node_count() == nodes + 2 && !fs_data(n));
    bool cancelled = false;
    fs_io_request_t *r = fs_read_async(n, 64, 3000, complete_cancel, &cancelled);
    fs_io_poll();
    fs_io_cancel(r);
    fs_io_poll();
    CHECK(cancelled && mount->refs == 2);
    file_close(shared);
    file_close(a);
    file_close(b);
    CHECK(storage_unmount(mount) == FS_OK);
    fs_shutdown();
}

static void archive_path(uint8_t *archive, const char *path)
{
    memset(archive, 0, 100);
    strcpy((char *)archive, path);
    memcpy(archive + 257, "ustar", 5);
    memset(archive + 148, ' ', 8);
    unsigned sum = 0;
    for (unsigned i = 0; i < 512; i++)
        sum += archive[i];
    snprintf((char *)archive + 148, 8, "%06o", sum);
}

static void test_tar_memory(void)
{
    SUITE("archive-backed files");
    fs_init();
    uint8_t archive[1536] = { 0 };
    memcpy(archive + 124, "00000000005", 11);
    archive[156] = '0';
    memcpy(archive + 512, "hello", 5);

    size_t heap_bytes = fs_total_bytes();
    archive_path(archive, "apps/../users/escaped");
    CHECK(tar_extract(archive, sizeof(archive)) == 0);
    archive_path(archive, "system/docs/README.txt");
    CHECK(tar_extract(archive, sizeof(archive)) == 0);
    archive_path(archive, "apps/file.txt");
    CHECK(tar_extract(archive, sizeof(archive)) == 1);
    CHECK(tar_extract(archive, sizeof(archive)) == 0);
    fs_seal();
    fs_node_t *file = NULL;
    CHECK(fs_resolve(fs_root(), "/apps/file.txt", &file) == FS_OK);
    CHECK(file != NULL);
    if (file) {
        CHECK(fs_size(file) == 5);
        CHECK(fs_data(file) == archive + 512);
        CHECK(fs_total_bytes() == heap_bytes);
        CHECK(fs_append(file, "!", 1) == FS_ERR_ROFS);
        CHECK(fs_write(file, "new", 3) == FS_ERR_ROFS);
        CHECK(fs_remove(fs_root(), "/apps", true) == FS_ERR_ROFS);
        CHECK(fs_move(fs_root(), "/tmp", "/apps/dir") == FS_ERR_ROFS);
        CHECK(fs_copy(fs_root(), "/apps/file.txt", "/tmp/../system/x", false) == FS_ERR_ROFS);
        CHECK(fs_mkdir_p(fs_root(), "/volumes/fake/dir", NULL) == FS_ERR_ROFS);
        CHECK(memcmp(archive + 512, "hello", 5) == 0);
    }

    CHECK(tar_extract(archive, 512) == 0);
    fs_shutdown();
}

/* Just enough ELF32 metadata for discovery, without loading a process. */
static const uint8_t executable[84] = {
    0x7f, 'E', 'L', 'F', 1, 1, [16] = 2, [18] = 3,
    [28] = 52, [42] = 32, [44] = 1,
};

static fs_node_t *bundle(const char *path, const char *id, const char *exports)
{
    char text[512];
    int n = snprintf(text, sizeof(text), "[app]\nid=%s\nname=Test\nversion=1.0\n%s",
                     id, exports);
    fs_node_t *dir = NULL, *file = NULL;
    CHECK(fs_mkdir_p(fs_root(), path, &dir) == FS_OK);
    CHECK(fs_write_path(dir, "manifest", text, n, false) == FS_OK);
    CHECK(fs_create(dir, "main.elf", &file) == FS_OK);
    CHECK(fs_write(file, executable, sizeof(executable)) == FS_OK);
    return file;
}

static void test_handlers(void)
{
    SUITE("document handlers, requirements and preference fallback");
    fs_init();
    const char *text = "[desktop]\nexec=main.elf\nroles=terminal,text_editor\n"
                       "[files]\nextensions=.TXT,md\nmime=text/plain\n";
    bundle("/apps/one.app", "test.one", text);
    bundle(CIEL_DEFAULT_HOME "/.apps/two.app", "test.two", text);
    bundle("/apps/new.app", "test.future", "[desktop]\nexec=main.elf\n"
           "[files]\nextensions=txt\n[commands]\nfuture=main.elf\n[requires]\nsystem=1.10\n");
    bundle("/apps/arch.app", "test.arch", "[commands]\nother=main.elf\n[requires]\narchitecture=arm");
    bundle("/apps/bad.app", "test.bad", "[commands]\nbad=main.elf\n[files]\nextensions=txt");
    CHECK(catalog_refresh());
    CHECK(!catalog_find("test.bad"));
    CHECK(catalog_find("test.future")->compatibility == CIEL_APP_VERSION &&
          !catalog_desktop(catalog_find("test.future")) && !command_resolve(fs_root(), "future"));
    CHECK(!command_resolve(fs_root(), "other") &&
          !command_resolve(fs_root(), "/apps/arch.app/main.elf"));
    const char *doc = "/tmp/one two.v2.TxT";
    CHECK(fs_touch(fs_root(), doc, NULL) == FS_OK);
    ciel_handler_t h;
    CHECK(handler_query(CIEL_DOCUMENT, doc, 0, NULL, &h) == 1 && !strcmp(h.app.id, "test.two"));
    CHECK(handler_query(CIEL_DOCUMENT, doc, 1, NULL, &h) == 1 && !strcmp(h.app.id, "test.one"));
    CHECK(handler_query(CIEL_DOCUMENT, doc, 2, NULL, &h) == 0);
    CHECK(handler_query(CIEL_DOCUMENT, doc, CIEL_DEFAULT_HANDLER, NULL, &h) == CIEL_APP_AMBIGUOUS);
    CHECK(handler_query(CIEL_DOCUMENT, doc, 0, "test.two", &h) == 1 &&
          !strcmp(h.key, "txt") && h.kind == CIEL_EXTENSION);
    CHECK(handler_query(CIEL_DOCUMENT, doc, CIEL_DEFAULT_HANDLER, NULL, &h) == CIEL_APP_AMBIGUOUS);
    const char *defaults = "[extensions]\ntxt=test.one\n";
    CHECK(fs_write_path(fs_root(), "/config/defaults.conf", defaults, strlen(defaults), false) == FS_OK);
    const char *user = CIEL_DEFAULT_HOME "/.config/defaults.conf";
    const char *other = "[custom]\nkeep=1\n";
    CHECK(fs_write_path(fs_root(), user, other, strlen(other), false) == FS_OK);
    CHECK(handler_set(CIEL_ROLE, "text_editor", "test.two") == 0);
    CHECK(handler_query(CIEL_DOCUMENT, doc, CIEL_DEFAULT_HANDLER, NULL, &h) == 1 &&
          !strcmp(h.app.id, "test.two"));
    CHECK(handler_set(CIEL_MIME, "text/plain", "test.one") == 0);
    CHECK(handler_query(CIEL_DOCUMENT, doc, CIEL_DEFAULT_HANDLER, NULL, &h) == 1 &&
          !strcmp(h.app.id, "test.one"));
    CHECK(handler_set(CIEL_EXTENSION, ".Txt", "test.two") == 0);
    CHECK(handler_query(CIEL_DOCUMENT, doc, CIEL_DEFAULT_HANDLER, NULL, &h) == 1 &&
          !strcmp(h.app.id, "test.two"));
    CHECK(handler_set(CIEL_MIME, "text/plain", NULL) == 0);
    CHECK(fs_remove(fs_root(), CIEL_DEFAULT_HOME "/.apps/two.app", true) == FS_OK);
    CHECK(catalog_refresh());
    CHECK(handler_query(CIEL_DOCUMENT, doc, CIEL_DEFAULT_HANDLER, NULL, &h) == 1 &&
          !strcmp(h.app.id, "test.one"));
    fs_node_t *file;
    char readback[64];
    CHECK(!fs_resolve(fs_root(), user, &file) && fs_read_at(file, 0, readback, strlen(other)) &&
          !memcmp(readback, other, strlen(other)));
    CHECK(!fs_resolve(fs_root(), "/config/defaults.conf", &file) &&
          file->size == strlen(defaults) && fs_read_at(file, 0, readback, file->size) &&
          !memcmp(readback, defaults, file->size));
    fs_shutdown();
    CHECK(catalog_refresh());
}

static void test_catalog(void)
{
    SUITE("bundle validation, identity and command resolution");
    fs_init();
    fs_node_t *root = fs_root();
    const char *exports = "[commands]\ntool=main.elf\nalias=main.elf\ncat=main.elf";
    fs_node_t *global = bundle("/apps/first.app", "org.ciel.tool", exports);
    CHECK(fs_mkdir_p(root, "/system/bin", NULL) == FS_OK);
    fs_node_t *cat, *local;
    CHECK(fs_create(root, "/system/bin/cat.elf", &cat) == FS_OK);
    CHECK(fs_write(cat, executable, sizeof(executable)) == FS_OK);
    fs_seal();
    fs_node_t *home;
    CHECK(fs_resolve(root, CIEL_DEFAULT_HOME, &home) == FS_OK);
    CHECK(catalog_refresh());
    CHECK(command_resolve(home, "tool") == global);
    bundle(CIEL_DEFAULT_HOME "/.apps/a.app", "org.test.zz", exports);
    fs_node_t *winner = bundle(CIEL_DEFAULT_HOME "/.apps/z.app", "org.test.aa", exports);
    bundle(CIEL_DEFAULT_HOME "/.apps/spoof.app", "org.ciel.tool", exports);
    bundle(CIEL_DEFAULT_HOME "/.apps/bad.app", "org.bad.path",
           "[desktop]\nexec=../a.app/main.elf");
    bundle(CIEL_DEFAULT_HOME "/.apps/abs.app", "org.bad.abs",
           "[commands]\nx=/apps/first.app/main.elf");
    bundle(CIEL_DEFAULT_HOME "/.apps/dup.app", "org.bad.dup",
           "[commands]\nx=main.elf\nx=main.elf");
    fs_node_t *invalid = bundle(CIEL_DEFAULT_HOME "/.apps/data.app", "org.bad.data", exports);
    CHECK(fs_write(invalid, "text", 4) == FS_OK);
    CHECK(catalog_refresh());
    size_t n;
    catalog_entries(&n);
    CHECK(n == 3 && catalog_owner(global) == catalog_find("org.ciel.tool"));
    CHECK(command_resolve(home, "tool") == winner);
    CHECK(command_resolve(home, "alias") == winner);
    CHECK(command_resolve(home, "./.apps/a.app/../z.app/main") == winner);
    CHECK(fs_create(home, ".bin/tool.elf", &local) == FS_OK);
    CHECK(command_resolve(home, "tool") == winner);
    CHECK(fs_write(local, executable, sizeof(executable)) == FS_OK);
    CHECK(fs_write_path(home, ".bin/cat.elf", executable, sizeof(executable), false) == FS_OK);
    CHECK(command_resolve(home, "tool") == local);
    CHECK(command_resolve(home, "cat") == cat);
    bundle(CIEL_DEFAULT_HOME "/.apps/clash.app", "org.test.aa", exports);
    CHECK(catalog_refresh() && !catalog_find("org.test.aa"));
    CHECK(fs_remove(home, ".apps/a.app", true) == FS_OK);
    CHECK(catalog_refresh() && command_resolve(home, "alias") == global);
    fs_shutdown();
    CHECK(catalog_refresh());
}

/* Parser */

static void test_parser(void)
{
    SUITE("shell parser");
    sh_line_t line;

    CHECK(sh_parse("echo hello world", &line));
    CHECK(line.nsegments == 1);
    CHECK(line.segments[0].nstages == 1);
    CHECK(line.segments[0].stages[0].argc == 3);
    CHECK_STR(line.segments[0].stages[0].argv[0], "echo");
    CHECK_STR(line.segments[0].stages[0].argv[2], "world");
    sh_line_free(&line);

    CHECK(sh_parse("   ", &line));
    CHECK(line.nsegments == 0);
    sh_line_free(&line);

    CHECK(sh_parse("echo 'quoted string' \"double quoted\"", &line));
    CHECK(line.segments[0].stages[0].argc == 3);
    CHECK_STR(line.segments[0].stages[0].argv[1], "quoted string");
    CHECK_STR(line.segments[0].stages[0].argv[2], "double quoted");
    sh_line_free(&line);

    CHECK(sh_parse("echo a\\ b", &line));
    CHECK(line.segments[0].stages[0].argc == 2);
    CHECK_STR(line.segments[0].stages[0].argv[1], "a b");
    sh_line_free(&line);

    CHECK(sh_parse("cat file.txt | grep needle | wc -l", &line));
    CHECK(line.nsegments == 1);
    CHECK(line.segments[0].nstages == 3);
    CHECK_STR(line.segments[0].stages[2].argv[0], "wc");
    sh_line_free(&line);

    CHECK(sh_parse("echo hi > out.txt", &line));
    CHECK(line.segments[0].stages[0].redirect == SH_REDIR_WRITE);
    CHECK_STR(line.segments[0].stages[0].redirect_path, "out.txt");
    CHECK(line.segments[0].stages[0].argc == 2);
    sh_line_free(&line);

    CHECK(sh_parse("echo hi>>out.txt", &line));
    CHECK(line.segments[0].stages[0].redirect == SH_REDIR_APPEND);
    CHECK_STR(line.segments[0].stages[0].redirect_path, "out.txt");
    sh_line_free(&line);

    CHECK(sh_parse("grep x < in.txt", &line));
    CHECK_STR(line.segments[0].stages[0].input_path, "in.txt");
    sh_line_free(&line);

    CHECK(sh_parse("ls & pwd ; echo done", &line));
    CHECK(line.nsegments == 3);
    CHECK(line.segments[1].join == SH_JOIN_SEQ);
    sh_line_free(&line);

    CHECK(sh_parse("false && echo yes || echo no", &line));
    CHECK(line.nsegments == 3);
    CHECK(line.segments[1].join == SH_JOIN_AND);
    CHECK(line.segments[2].join == SH_JOIN_OR);
    sh_line_free(&line);

    CHECK(sh_parse("cd ~/documents", &line));
    CHECK_STR(line.segments[0].stages[0].argv[1], CIEL_DEFAULT_HOME "/documents");
    sh_line_free(&line);

    CHECK(sh_parse("echo ~", &line));
    CHECK_STR(line.segments[0].stages[0].argv[1], CIEL_DEFAULT_HOME);
    sh_line_free(&line);

    /* Syntax errors are reported, not crashed on. */
    CHECK(!sh_parse("echo 'unterminated", &line));
    CHECK(strlen(line.error) > 0);
    sh_line_free(&line);

    CHECK(!sh_parse("echo hello >", &line));
    sh_line_free(&line);

    CHECK(!sh_parse("| grep x", &line));
    sh_line_free(&line);

    CHECK(!sh_parse("ls |", &line));
    sh_line_free(&line);

    CHECK(sh_parse("ls &", &line)); /* trailing separator is fine */
    sh_line_free(&line);
}

/* Commands */

static void test_commands(void)
{
    SUITE("shell commands");
    fs_init();
    shell_t *sh = shell_create(CIEL_DEFAULT_HOME);
    CHECK(sh != NULL);

    check_output(sh, "pwd", CIEL_DEFAULT_HOME "\n");
    check_output(sh, "echo hello", "hello\n");
    check_output(sh, "echo -n hello", "hello");
    check_output(sh, "echo   spaced   out", "spaced out\n");

    /* Navigation. */
    check_output(sh, "cd /", "");
    check_output(sh, "pwd", "/\n");
    check_output(sh, "cd users/" CIEL_DEFAULT_USER, "");
    check_output(sh, "pwd", CIEL_DEFAULT_HOME "\n");
    check_output(sh, "cd ../..", "");
    check_output(sh, "pwd", "/\n");
    check_failure(sh, "cd /nowhere");
    check_failure(sh, "cd /system/docs/README.txt");
    check_output(sh, "cd " CIEL_DEFAULT_HOME, "");
    check_output(sh, "cd -", "");
    check_output(sh, "pwd", "/\n");

    /* Redirection and file contents. */
    check_output(sh, "cd /tmp", "");
    check_output(sh, "echo hello > greeting.txt", "");
    check_output(sh, "cat greeting.txt", "hello\n");
    check_output(sh, "echo again >> greeting.txt", "");
    check_output(sh, "cat greeting.txt", "hello\nagain\n");
    check_output(sh, "echo replaced > greeting.txt", "");
    check_output(sh, "cat greeting.txt", "replaced\n");

    /* Pipelines. */
    char *count = run(sh, "echo one two three | wc -w", NULL);
    CHECK(atoi(count) == 3);
    free(count);
    check_output(sh, "cat greeting.txt | grep replaced", "replaced\n");
    check_output(sh, "cat greeting.txt | grep nothing", "");
    check_output(sh, "echo alpha | grep -c alpha", "1\n");

    /* Unknown commands report an error and a non-zero status. */
    int   status = 0;
    char *text   = run(sh, "definitely-not-a-command", &status);
    CHECK(status == 127);
    CHECK(*text);
    free(text);

    /* The full example sequence from the project brief. */
    check_output(sh, "cd " CIEL_DEFAULT_HOME, "");
    check_output(sh, "mkdir projects", "");
    check_output(sh, "cd projects", "");
    check_output(sh, "touch notes.txt", "");
    check_output(sh, "echo kernel test > notes.txt", "");
    check_output(sh, "cat notes.txt", "kernel test\n");
    check_output(sh, "cp notes.txt backup.txt", "");
    check_output(sh, "cat backup.txt", "kernel test\n");
    check_output(sh, "mv backup.txt archive.txt", "");
    check_output(sh, "cat archive.txt", "kernel test\n");
    CHECK(output_contains(sh, "ls", "archive.txt"));
    check_output(sh, "rm archive.txt", "");
    CHECK(!output_contains(sh, "ls", "archive.txt"));

    /* grep options. */
    check_output(sh, "echo Hello > case.txt", "");
    check_output(sh, "grep -i hello case.txt", "Hello\n");
    check_output(sh, "grep hello case.txt", "");
    check_output(sh, "grep -n Hello case.txt", "1:Hello\n");
    check_output(sh, "grep -v Hello case.txt", "");

    /* grep regex support: '.', '*', '+', '?', '^', '$' and [classes]. */
    check_output(sh, "echo cat1 > animals.txt", "");
    check_output(sh, "echo dog2 >> animals.txt", "");
    check_output(sh, "echo bird3 >> animals.txt", "");
    check_output(sh, "grep '^cat' animals.txt", "cat1\n");
    check_output(sh, "grep '3$' animals.txt", "bird3\n");
    check_output(sh, "grep 'c.t' animals.txt", "cat1\n");
    check_output(sh, "grep 'ca+t' animals.txt", "cat1\n");
    check_output(sh, "grep 'cats?1' animals.txt", "cat1\n");
    check_output(sh, "grep '^[bcd]' animals.txt",
                 "cat1\ndog2\nbird3\n");
    check_output(sh, "grep '^[^cd]' animals.txt", "bird3\n");
    check_output(sh, "grep '[a-c]at' animals.txt", "cat1\n");

    /* Parser limits grow instead of truncating: past the old hardcoded caps
     * (32 args, 8 pipeline stages, 8 ';'-separated commands), all still
     * work. */
    {
        char big[4096];
        char *p = big;
        p += sprintf(p, "echo");
        for (int i = 0; i < 60; i++)
            p += sprintf(p, " w%d", i);
        sh_line_t line;
        CHECK(sh_parse(big, &line));
        CHECK(line.segments[0].stages[0].argc == 61);
        sh_line_free(&line);

        p = big;
        p += sprintf(p, "cat");
        for (int i = 0; i < 20; i++)
            p += sprintf(p, " | cat");
        CHECK(sh_parse(big, &line));
        CHECK(line.segments[0].nstages == 21);
        sh_line_free(&line);

        p = big;
        p += sprintf(p, "pwd");
        for (int i = 0; i < 20; i++)
            p += sprintf(p, " ; pwd");
        CHECK(sh_parse(big, &line));
        CHECK(line.nsegments == 21);
        sh_line_free(&line);
    }

    /* Error reporting. */
    check_failure(sh, "cat missing.txt");
    check_failure(sh, "cat " CIEL_DEFAULT_HOME);
    check_failure(sh, "mkdir");
    check_failure(sh, "cp onlyone");
    check_failure(sh, "rm " CIEL_DEFAULT_HOME);
    check_failure(sh, "ls -Z");
    check_failure(sh, "mkdir " CIEL_DEFAULT_HOME "/projects");
    check_failure(sh, "mv /nope /tmp");

    /* Sequencing operators. */
    check_output(sh, "echo a & echo b", "a\nb\n");
    check_output(sh, "echo a && echo b", "a\nb\n");
    CHECK(output_contains(sh, "cd /nope || echo recovered", "recovered"));

    /* Directory copy and recursive remove. */
    check_output(sh, "cd /tmp", "");
    check_output(sh, "mkdir -p deep/a/b", "");
    check_output(sh, "echo x > deep/a/b/file.txt", "");
    check_output(sh, "cp -r deep deep2", "");
    check_output(sh, "cat deep2/a/b/file.txt", "x\n");
    check_failure(sh, "rm deep2");
    check_output(sh, "rm -r deep2", "");
    CHECK(output_contains(sh, "ls", "deep/"));

    /* Working directory survives having its directory deleted. */
    check_output(sh, "mkdir /tmp/doomed", "");
    check_output(sh, "cd /tmp/doomed", "");
    CHECK(fs_remove(fs_root(), "/tmp/doomed", true) == FS_OK);
    check_output(sh, "pwd", "/tmp\n");

    /* Requests raised for the desktop. */
    check_output(sh, "clear", "");
    char arg[FS_PATH_MAX];
    CHECK(shell_take_request(sh, arg, sizeof(arg)) == SH_REQ_CLEAR);
    CHECK(shell_take_request(sh, arg, sizeof(arg)) == SH_REQ_NONE);
    check_output(sh, "desktop", "");
    CHECK(shell_take_request(sh, arg, sizeof(arg)) == SH_REQ_DESKTOP);
    CHECK(shell_take_request(sh, arg, sizeof(arg)) == SH_REQ_NONE);

    /* History. */
    CHECK(output_contains(sh, "history", "pwd"));

    /* Completion. */
    char completed[FS_PATH_MAX];
    check_output(sh, "cd " CIEL_DEFAULT_HOME, "");
    CHECK(shell_complete(sh, "proj", completed, sizeof(completed)));
    CHECK_STR(completed, "projects");
    CHECK(shell_complete(sh, "hist", completed, sizeof(completed)));
    CHECK_STR(completed, "history");

    shell_destroy(sh);
    fs_shutdown();
}

static void test_shared_state(void)
{
    SUITE("shared filesystem state");
    fs_init();

    /* Two shells (as two terminal windows would be) see each other's work. */
    shell_t *a = shell_create(CIEL_DEFAULT_HOME);
    shell_t *b = shell_create("/");

    check_output(a, "mkdir " CIEL_DEFAULT_HOME "/shared", "");
    check_output(a, "echo from-a > " CIEL_DEFAULT_HOME "/shared/file.txt", "");
    check_output(b, "cat " CIEL_DEFAULT_HOME "/shared/file.txt", "from-a\n");
    check_output(b, "echo from-b >> " CIEL_DEFAULT_HOME "/shared/file.txt", "");
    check_output(a, "cat " CIEL_DEFAULT_HOME "/shared/file.txt", "from-a\nfrom-b\n");

    /* And the same nodes are what a file explorer would walk. */
    fs_node_t *node = NULL;
    CHECK(fs_resolve(fs_root(), CIEL_DEFAULT_HOME "/shared/file.txt", &node) == FS_OK);
    CHECK(fs_size(node) == strlen("from-a\nfrom-b\n"));

    shell_destroy(a);
    shell_destroy(b);
    fs_shutdown();
}

/* Feed the parser and the commands a pile of hostile input; the point is
 * simply that nothing crashes or corrupts the tree. */
static void test_robustness(void)
{
    SUITE("robustness");
    fs_init();
    shell_t *sh = shell_create("/");

    static const char *nasty[] = {
        "", " ", "\t", "|", "||", "&&", ">", ">>", "<", "&", ";",
        "echo >", "echo <", "> file", "cat |", "| cat", "cd ../../../..",
        "ls ////", "cd .", "cd ..", "cat .", "rm -r /", "rm /",
        "mkdir ''", "touch ''", "cp", "mv", "grep", "echo 'unclosed",
        "echo \"unclosed", "ls -", "ls --", "cd /home/../../home",
        "mkdir a && cd a && mkdir b && cd b && cd ../.. && rm -r a",
        "echo x > /", "cat /", "mv / /tmp", "cp / /tmp",
        "echo a | echo b | echo c | echo d | echo e | echo f | echo g",
        "touch \"name with spaces.txt\"", "ls", "rm \"name with spaces.txt\"",
        "echo $HOME", "echo ~", "echo ~root", "ls ~",
        "echo aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    };

    for (size_t i = 0; i < sizeof(nasty) / sizeof(nasty[0]); i++) {
        char *text = run(sh, nasty[i], NULL);
        free(text);
    }

    /* The tree must still be intact and usable. */
    CHECK(fs_root() != NULL);
    CHECK(fs_child(fs_root(), "users") != NULL);
    check_output(sh, "cd " CIEL_DEFAULT_HOME, "");
    check_output(sh, "echo still-works > /tmp/ok.txt", "");
    check_output(sh, "cat /tmp/ok.txt", "still-works\n");

    /* A rejected redirection must not truncate the destination. The same
     * pipeline should work when the machine has room for larger buffers. */
    size_t length = 200 * 1024;
    char *large = malloc(length);
    memset(large, 'x', length);
    large[length - 1] = '\n';
    CHECK(fs_write_path(fs_root(), "/tmp/source", large, length, false) == FS_OK);
    free(large);
    memory_policy_init(5 * 1024 * 1024);
    check_failure(sh, "cat /tmp/source > /tmp/ok.txt");
    check_output(sh, "cat /tmp/ok.txt", "still-works\n");
    memory_policy_init(12 * 1024 * 1024);
    check_output(sh, "cat /tmp/source > /tmp/ok.txt", "");
    fs_node_t *result;
    CHECK(fs_resolve(fs_root(), "/tmp/ok.txt", &result) == FS_OK &&
          fs_size(result) == length);

    /* Deep nesting and long names. */
    check_output(sh, "mkdir -p /tmp/deep/a/a/a/a/a/a/a/a/a/a", "");
    char longname[300];
    memset(longname, 'n', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "touch /tmp/%s", longname);
    check_failure(sh, cmd);

    shell_destroy(sh);
    fs_shutdown();
}

static uint8_t streamed_wav[70044];
static size_t streamed_wav_reads;

static bool read_streamed_wav(const fs_node_t *node, uint64_t offset,
                              void *buffer, size_t length)
{
    (void)node;
    streamed_wav_reads++;
    memcpy(buffer, streamed_wav + offset, length);
    return true;
}

static void test_image_codecs(void)
{
    SUITE("image codecs");
    image_codecs_init();
    image_t image;
    const uint8_t invalid[] = { 0, 1, 2, 3 };
    CHECK(image_decode(invalid, sizeof(invalid), NULL, &image) == IMAGE_ERR_UNSUPPORTED);
    const uint8_t png[] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    CHECK(image_decode(png, sizeof(png), NULL, &image) == IMAGE_ERR_INVALID);
    CHECK(image_decode(invalid, sizeof(invalid), "jpg", &image) == IMAGE_ERR_INVALID);
    CHECK(image_decode(invalid, sizeof(invalid), "webp", &image) == IMAGE_ERR_INVALID);
}

static void test_audio_codecs(void)
{
    SUITE("audio codecs");
    static const uint8_t wav[] = {
        'R','I','F','F', 36,0,0,0, 'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x44,0xac,0,0,
        0x88,0x58,1,0, 2,0, 16,0,
        'd','a','t','a', 2,0,0,0, 0,0,
    };
    static const uint8_t bad[] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E' };
    audio_codecs_init();
    CHECK(audio_codec_for("tone.wav", wav, sizeof(wav)) != NULL);
    CHECK(audio_codec_for("tone.wav", bad, sizeof(bad)) != NULL);
    audio_format_t format;
    uint64_t frames;
    const audio_codec_t *codec = NULL;
    audio_decoder_t *decoder = audio_decoder_open("tone.wav", wav, sizeof(wav),
                                                   &format, &frames, &codec);
    CHECK(decoder != NULL);
    CHECK(codec != NULL && strcmp(codec->name, "wav") == 0);
    CHECK(format.sample_rate == 44100 && format.channels == 2 && frames == 1);
    int16_t samples[2] = { 1, 1 };
    CHECK(audio_decoder_read(decoder, samples, 1) == 1);
    CHECK(samples[0] == 0 && samples[1] == 0);
    audio_decoder_close(decoder);
    CHECK(audio_decoder_open("bad.wav", bad, sizeof(bad), &format, &frames,
                             &codec) == NULL);

    memset(streamed_wav, 0, sizeof(streamed_wav));
    memcpy(streamed_wav, "RIFF", 4);
    uint32_t riff_size = sizeof(streamed_wav) - 8;
    memcpy(streamed_wav + 4, &riff_size, sizeof(riff_size));
    memcpy(streamed_wav + 8, "WAVEfmt ", 8);
    streamed_wav[16] = 16;
    streamed_wav[20] = 1;
    streamed_wav[22] = 2;
    streamed_wav[24] = 0x44; streamed_wav[25] = 0xac;
    streamed_wav[28] = 0x10; streamed_wav[29] = 0xb1;
    streamed_wav[30] = 2;
    streamed_wav[32] = 4;
    streamed_wav[34] = 16;
    memcpy(streamed_wav + 36, "data", 4);
    uint32_t pcm_size = sizeof(streamed_wav) - 44;
    memcpy(streamed_wav + 40, &pcm_size, sizeof(pcm_size));
    fs_node_t file = { .type = FS_FILE, .size = sizeof(streamed_wav),
                       .read_at = read_streamed_wav };
    streamed_wav_reads = 0;
    decoder = audio_decoder_open_file("stream.wav", &file, &format, &frames,
                                      &codec);
    CHECK(decoder != NULL && streamed_wav_reads == 1 && file.refs == 1);
    int16_t *stream_samples = malloc(1014 * 2 * sizeof(*stream_samples));
    CHECK(stream_samples != NULL);
    CHECK(audio_decoder_read(decoder, stream_samples, 1013) == 1013);
    CHECK(streamed_wav_reads == 1);
    CHECK(audio_decoder_read(decoder, stream_samples, 1) == 1);
    CHECK(streamed_wav_reads == 2);
    free(stream_samples);
    audio_decoder_close(decoder);
    CHECK(!file.refs);
}

static void test_elf_loader(void)
{
    SUITE("ELF loader");

    /* MAP_32BIT keeps the destination representable in an ELF32 p_vaddr. */
    uint8_t *dest = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(dest != MAP_FAILED);
    if (dest == MAP_FAILED)
        return;

    typedef struct __attribute__((packed)) {
        uint8_t ident[16];
        uint16_t type, machine;
        uint32_t version, entry, phoff, shoff, flags;
        uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
    } ehdr_t;
    typedef struct __attribute__((packed)) {
        uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
    } phdr_t;
    uint8_t image[256] = { 0 };
    ehdr_t *eh = (ehdr_t *)image;
    phdr_t *ph = (phdr_t *)(image + sizeof(*eh));
    memcpy(eh->ident, "\177ELF", 4);
    eh->ident[4] = 1;
    eh->ident[5] = 1;
    eh->type = 2;
    eh->machine = 3;
    eh->entry = (uint32_t)(uintptr_t)dest;
    eh->phoff = sizeof(*eh);
    eh->phentsize = sizeof(*ph);
    eh->phnum = 1;
    ph->type = 1;
    ph->offset = 192;
    ph->vaddr = (uint32_t)(uintptr_t)dest;
    ph->filesz = 4;
    ph->memsz = 8;
    memcpy(image + 192, "ELF!", 4);

    void *entry = NULL;
    uintptr_t address = 0;
    CHECK(elf_entry_address(image, sizeof(image), &address));
    CHECK(address == (uintptr_t)dest);
    CHECK(elf_load(image, sizeof(image), (uintptr_t)dest, 4096, &entry));
    CHECK(entry == dest && memcmp(dest, "ELF!", 4) == 0 && dest[4] == 0);

    memset(dest, 0x7a, 4096);
    CHECK(!elf_load(image, sizeof(image), (uintptr_t)dest + 4, 4092, &entry));
    CHECK(dest[0] == 0x7a);
    ph->memsz = 4097;
    CHECK(!elf_load(image, sizeof(image), (uintptr_t)dest, 4096, &entry));
    CHECK(dest[0] == 0x7a);
    ph->memsz = 8;
    ph->offset = UINT32_MAX;
    CHECK(!elf_load(image, sizeof(image), (uintptr_t)dest, 4096, &entry));
    CHECK(dest[0] == 0x7a);
    ph->offset = 192;
    eh->phoff = UINT32_MAX;
    CHECK(!elf_load(image, sizeof(image), (uintptr_t)dest, 4096, &entry));
    CHECK(dest[0] == 0x7a);
    eh->phoff = sizeof(*eh);

    eh->phnum = 2;
    phdr_t *second = ph + 1;
    *second = *ph;
    second->offset = UINT32_MAX;
    CHECK(!elf_load(image, sizeof(image), (uintptr_t)dest, 4096, &entry));
    CHECK(dest[0] == 0x7a);

    munmap(dest, 4096);
}

int main(void)
{
    printf("Ciel host unit tests\n\n");

    test_paths();
    test_fs_basics();
    test_fs_mutation();
    test_volumes();
    test_lazy_io();
    test_tar_memory();
    test_catalog();
    test_handlers();
    test_parser();
    test_commands();
    test_shared_state();
    test_robustness();
    test_image_codecs();
    test_audio_codecs();
    test_elf_loader();

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
