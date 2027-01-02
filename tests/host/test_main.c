/* Host-side unit tests for the portable parts of Ciel: path handling, the
 * in-memory filesystem, the shell parser and regex matcher.
 *
 * Built and run with `make test`; compiled with AddressSanitizer so that
 * memory errors in the filesystem show up here rather than in the kernel.
 */

#define _GNU_SOURCE
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ciel/fs/vfs.h>
#include <ciel/core/accounts.h>
#include <ciel/device/entropy.h>
#include <ciel/fs/catalog.h>
#include <ciel/fs/disk.h>
#include <ciel/fs/recent.h>
#include <ciel/codec.h>
#include <ciel/image.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/proc/elf.h>
#include <ciel/fs/path.h>
#include <ciel/sh.h>
#include <ciel/regex.h>
#include <ciel/fs/storage.h>
#include <ciel/fs/tar.h>
#include <uapi/ciel/syscall.h>
#include <uapi/ciel/errors.h>
#include <uapi/ciel/session.h>
#include <uapi/ciel/watch.h>
#include "../../kernel/drivers/net/rtl_ring.h"
#include "../../kernel/drivers/block/ata.h"
#include "../../desktop/window_manager/tiles.h"
#include "../../kernel/drivers/video/svga_fifo.h"
#include "../../libraries/libc/include/ciel/vt.h"

#define CIEL_DEFAULT_HOME "/users/sammy" /* Live fixture */

static int checks;
static int failures;
bool dns_cache_test(void);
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

static void test_ide(void)
{
    SUITE("PCI IDE mixed mode and I/O bounds");
    uint16_t io, control;
    CHECK(ata_ports(0x8e, 0, 0, 0, &io, &control) && io == 0x1f0 && control == 0x3f6);
    CHECK(ata_ports(0x8e, 1, 0xc001, 0xd005, &io, &control) && io == 0xc000 && control == 0xd006);
    CHECK(ata_ports(1, 1, 0, 0, &io, &control) && io == 0x170 && control == 0x376);
    CHECK(!ata_ports(1, 0, 0xc000, 0xd001, &io, &control));
    CHECK(!ata_ports(1, 0, 0xc001, 0xc005, &io, &control));
    CHECK(!ata_ports(1, 0, 0xc001, 0x10001, &io, &control));
    CHECK(!ata_ports(1, 0, 1, 0xd001, &io, &control));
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
    CHECK(fs_calendar_date(2000, 2, 29) == 20000229);
    CHECK(fs_calendar_date(2100, 2, 29) == 0);
    CHECK(fs_calendar_date(2025, 0, 1) == 0);
    CHECK(fs_calendar_date(2025, 4, 31) == 0);
    CHECK(fs_date_from_days(0) == 19700101);
    CHECK(fs_date_from_days(11016) == 20000229);
    CHECK(fs_date_from_days(11017) == 20000301);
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
    CHECK(fs_append(node, big, sizeof(big)) == FS_OK);
    CHECK(fs_write_at(node, 8190, "hello", 5) == FS_OK);
    char across[7];
    CHECK(fs_read_at(node, 8189, across, 7) && !memcmp(across, "xhellox", 7));
    CHECK(fs_write_at(node, 32u << 20, "x", 1) == FS_ERR_NOMEM);
    CHECK(fs_size(node) == 10000 && fs_read_at(node, 8189, across, 7) &&
          !memcmp(across, "xhellox", 7));
    CHECK(fs_truncate(node, 8191) == FS_OK && fs_truncate(node, 9000) == FS_OK);
    CHECK(fs_read_at(node, 8189, across, 7) && !memcmp(across, "xh\0\0\0\0\0", 7));
    CHECK(fs_truncate(node, 0) == FS_OK);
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

static void test_symlinks(void)
{
    SUITE("relative and absolute symlinks, loops and no-follow mutations");
    fs_init();
    fs_seal();
    fs_node_t *root = fs_root(), *node, *original;
    char target[FS_PATH_MAX];
    CHECK(!fs_create(root, "tmp/original", &original));
    CHECK(!fs_symlink(root, "/shared/dir", "../tmp"));
    CHECK(!fs_symlink(root, "/shared/alias", "dir/original"));
    CHECK(!fs_symlink(root, "/tmp/absolute", "/shared/alias"));
    CHECK(!fs_walk(root, "/tmp/absolute", true, &node) && node == original);
    CHECK(!fs_walk(root, "/shared/dir/absolute", false, &node) &&
          !fs_readlink(node, target) && !strcmp(target, "/shared/alias"));
    CHECK(!fs_copy(root, "shared/alias", "shared/copy", false));
    CHECK(!fs_move(root, "shared/copy", "shared/renamed"));
    CHECK(!fs_walk(root, "shared/renamed", true, &node) && node == original);
    CHECK(!fs_remove(root, "shared/alias", true));
    CHECK(fs_walk(root, "tmp/absolute", true, &node) == FS_ERR_NOENT);
    CHECK(!fs_remove(root, "tmp/absolute", false));
    CHECK(!fs_symlink(root, "tmp/a", "b"));
    CHECK(!fs_symlink(root, "tmp/b", "a"));
    CHECK(fs_walk(root, "tmp/a", true, &node) == FS_ERR_LOOP);
    CHECK(!fs_symlink(root, "tmp/apps", "/apps"));
    CHECK(fs_create(root, "tmp/apps/injected", NULL) == FS_ERR_ROFS);
    CHECK(!fs_remove(root, "shared/dir", true));
    CHECK(fs_child(fs_child(root, "tmp"), "original") == original);
    fs_shutdown();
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
    fs_node_t *dir = fs_child(fs_root(), "volumes");
    block_device_t removed = a, partition = a;
    partition.parent = &a;
    CHECK(block_device_register(&a));
    CHECK(block_device_register(&removed));
    CHECK(block_device_register(&b));
    CHECK(!block_device_register(&a) && !block_device_register(&partition));
    block_remove(&removed);
    CHECK(!block_device_register(&removed));
    CHECK(fs_child_count(dir) == 0);
    storage_discover();
    fs_node_t *first = fs_child(fs_child(dir, "Backup"), "VALUE.TXT");
    char value;
    CHECK(fs_read_at(first, 0, &value, 1) && value == 'a');
    CHECK(fs_child_count(dir) == 2);
    fs_node_t *second = fs_child(fs_child(dir, "Backup-00000062"), "VALUE.TXT");
    CHECK(fs_read_at(second, 0, &value, 1) && value == 'b');
    block_reclaim();
    file_t *open;
    CHECK(file_open(first, 0, &open) == FS_OK);
    fs_hold(second);
    mount_t *mount = first->vnode.mount;
    ciel_disk_request_t op = {.target.index = 1, .action = CIEL_DISK_UNMOUNT};
    CHECK(disk_list(&op.target, NULL) == 1 && op.target.device == a.registration &&
          !strcmp(op.target.identity, "fat-00000061"));
    CHECK(disk_apply(&op, NULL) == FS_ERR_BUSY);
    op.action = CIEL_DISK_REMEMBER;
    strcpy(op.name, "../shared");
    CHECK(disk_apply(&op, NULL) == FS_ERR_INVAL);
    strcpy(op.name, "Backup");
    disk_operation_t owner = {0}, other = {0};
    unsigned generation = block_generation();
    CHECK(!disk_lock(&owner, &a) && block_generation() != generation);
    CHECK(disk_lock(&other, &a) == FS_ERR_BUSY);
    CHECK(!disk_lock(&other, &b));
    ciel_disk_info_t row = {0};
    CHECK(disk_list(&row, &other) && row.device == a.registration && (row.flags & CIEL_DISK_LOCKED));
    row.index = 1;
    CHECK(disk_list(&row, &other) && row.device == b.registration && !(row.flags & CIEL_DISK_LOCKED));
    CHECK(disk_apply(&op, &other) == FS_ERR_BUSY);
    disk_finish(&other);
    CHECK(!b.operation && a.operation == &owner);
    generation = block_generation();
    disk_finish(&owner);
    CHECK(block_generation() != generation && !a.operation);
    CHECK(!disk_apply(&op, &other));
    CHECK(disk_list(&op.target, NULL) == 1 && (op.target.flags & CIEL_DISK_SAVED));
    second->vnode.mount->serial = mount->serial;
    CHECK(disk_list(&op.target, NULL) == 1 && !(op.target.flags & CIEL_DISK_SAVED));
    CHECK(disk_apply(&op, NULL) == FS_ERR_UNSUPPORTED);
    second->vnode.mount->serial = 'b';
    CHECK(disk_list(&op.target, NULL) == 1);
    op.target.sectors++;
    CHECK(disk_apply(&op, NULL) == FS_ERR_REMOVED);
    a.protected_disk = true;
    op.target.index = 0;
    CHECK(disk_list(&op.target, NULL) == 1 && op.target.flags == CIEL_DISK_PROTECTED);
    CHECK(disk_apply(&op, NULL) == FS_ERR_ACCESS);
    a.protected_disk = false;
    fs_reclaim();
    CHECK(storage_unmount(mount) == FS_ERR_BUSY);
    CHECK(file_read(open, &value, 1) == 1 && value == 'a');
    file_t *watch;
    CHECK(!file_watch_open(mount->root, NULL, &watch));
    block_remove(&a);
    fs_reclaim();
    CHECK(file_watch_ready(watch) & CIEL_HANGUP);
    file_close(watch);
    CHECK(block_device_first() == &b);
    CHECK(file_seek(open, 0) == 0 && file_read(open, &value, 1) < 0);
    file_close(open);
    CHECK(storage_unmount(mount) == FS_OK && !a.refs);
    CHECK(fs_read_at(second, 0, &value, 1) && value == 'b');
    CHECK(fs_remove_node(dir, true) == FS_ERR_ROFS);
    fs_shutdown();
    CHECK(b.refs && fs_read_at(second, 0, &value, 1) && value == 'b');
    fs_drop(second);
    CHECK(!b.refs && !fs_node_count());
    block_remove(&b);
    CHECK(!block_device_first());
}

static bool stream_read(block_device_t *d, uint64_t lba, void *out, uint32_t count)
{
    unsigned *reads = d->private_data;
    (*reads)++;
    for (unsigned i = 0; i < count; i++)
        memset((uint8_t *)out + i * d->sector_size, (uint8_t)(lba + i), d->sector_size);
    return true;
}

typedef struct {
    unsigned writes;
    bool fail;
    uint8_t bytes[8192];
} test_disk_t;

static bool cache_read(block_device_t *disk, uint64_t lba, void *data, uint32_t count)
{
    test_disk_t *d = disk->private_data;
    memcpy(data, d->bytes + lba * 512, count * 512);
    return true;
}

static bool cache_write(block_device_t *disk, uint64_t lba, const void *data, uint32_t count)
{
    test_disk_t *d = disk->private_data;
    if (d->fail)
        return false;
    memcpy(d->bytes + lba * 512, data, count * 512);
    d->writes++;
    return true;
}

static bool cache_flush(block_device_t *disk) { return !disk->removed; }

static void test_writeback(void)
{
    SUITE("deferred writes, partition aliases, pressure and failed barriers");
    test_disk_t d = {0};
    block_device_t disk = {.sector_size = 512, .sector_count = 16, .read = cache_read,
                           .write = cache_write, .flush = cache_flush, .private_data = &d};
    block_device_t part = {.sector_size = 512, .sector_count = 12, .parent = &disk, .start_lba = 1};
    uint8_t buf[1024];
    disk.refs = 1;
    CHECK(disk_transfer(&disk, 1, 1, buf, true) == FS_ERR_BUSY);
    disk.refs = 0;
    disk.protected_disk = true;
    CHECK(disk_transfer(&disk, 1, 1, buf, false) == FS_ERR_ACCESS);
    CHECK(disk_transfer(&disk, 1, 1, buf, true) == FS_ERR_ACCESS);
    disk.protected_disk = false;
    CHECK(disk_transfer(&disk, UINT64_MAX, 1, buf, true) == FS_ERR_INVAL);
    CHECK(disk_transfer(&disk, 0, 9, buf, true) == FS_ERR_INVAL);
    CHECK(block_store(&part, 510, "abcd", 4));
    CHECK(block_store(&disk, 1023, "XY", 2));
    block_reclaim();
    CHECK(block_read(&disk, 1, buf, 2) && !memcmp(buf + 510, "aXYd", 4) && !d.writes);
    block_writeback(fs_clock_ms() + 2000, false);
    CHECK(d.writes == 1 && !memcmp(d.bytes + 1022, "aXYd", 4));
    CHECK(block_store(&disk, 4095, "hi", 2));
    CHECK(block_flush(&part) && !memcmp(d.bytes + 4095, "hi", 2));
    CHECK(block_store(&part, 0, "z", 1));
    block_writeback(fs_clock_ms(), true);
    CHECK(block_reclaim() && d.bytes[512] == 'z');
    CHECK(block_store(&disk, 0, "!", 1));
    d.fail = true;
    block_writeback(fs_clock_ms() + 2000, false);
    CHECK(!block_flush(&part) && !block_store(&disk, 0, "?", 1));
    block_remove(&disk);
}

static void test_stream_cache(void)
{
    SUITE("sequential reads preserve hot sectors and tolerate stale hints");
    unsigned reads = 0;
    block_device_t cd = {.sector_size = 2048, .sector_count = 512, .read = stream_read,
                         .read_only = true, .private_data = &reads};
    uint8_t data[2048];
    uint32_t hint = 0, other = 0;
    CHECK(block_bytes(&cd, 2048, data, 1) && data[0] == 1);
    bool intact = true;
    for (unsigned i = 2; i < 130; i++) {
        intact &= block_stream_bytes(&cd, i * 2048 + 17, data, 1024, &hint) &&
                  data[0] == i && data[1023] == i;
        intact &= block_stream_bytes(&cd, i * 2048 + 1041, data, 1007, &hint) &&
                  data[1006] == i;
    }
    CHECK(intact && reads == 129);
    CHECK(block_bytes(&cd, 2048, data, 1) && reads == 129 && data[0] == 1);
    CHECK(block_stream_bytes(&cd, 201 * 2048 - 1, data, 2, &other) &&
          data[0] == 200 && data[1] == 201);
    CHECK(block_stream_bytes(&cd, 129 * 2048, data, 1, &hint) && reads == 131);
    block_invalidate(&cd);
    CHECK(block_stream_bytes(&cd, 129 * 2048, data, 1, &hint) && reads == 132 && data[0] == 129);
    mount_t mount = {.device = &cd, .fs = &iso9660_fs};
    fs_node_t file = {.type = FS_FILE, .vnode = {.mount = &mount, .id = 10}, .size = 65536};
    uint8_t page[4096 + 23];
    CHECK(fs_read_at(&file, 4096, page, sizeof(page)) && reads == 134);
    CHECK(page[0] == 12 && page[2047] == 12 && page[2048] == 13 &&
          page[4095] == 13 && page[4096] == 14 && page[4118] == 14);
    CHECK(fs_read_at(&file, 8192, page, 1) && page[0] == 14 && reads == 134);
    block_remove(&cd);
    CHECK(!fs_read_at(&file, 0, page, 4096));
    CHECK(!block_stream_bytes(&cd, 129 * 2048, data, 1, &hint));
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
    CHECK(fs_create(root, "/system/bin/corebox.elf", &cat) == FS_OK);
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

    CHECK(sh_parse("echo '#quoted' path#fragment # skip ; echo ignored", &line));
    CHECK(line.nsegments == 1 && line.commands[0].argc == 3);
    CHECK_STR(line.commands[0].argv[1], "#quoted");
    CHECK_STR(line.commands[0].argv[2], "path#fragment");

    CHECK(sh_parse("   ", &line));
    CHECK(line.nsegments == 0);

    CHECK(sh_parse("echo 'quoted string' \"double quoted\"", &line));
    CHECK(line.segments[0].stages[0].argc == 3);
    CHECK_STR(line.segments[0].stages[0].argv[1], "quoted string");
    CHECK_STR(line.segments[0].stages[0].argv[2], "double quoted");

    CHECK(sh_parse("echo a\\ b", &line));
    CHECK(line.segments[0].stages[0].argc == 2);
    CHECK_STR(line.segments[0].stages[0].argv[1], "a b");

    CHECK(sh_parse("cat file.txt | grep needle | wc -l", &line));
    CHECK(line.nsegments == 1);
    CHECK(line.segments[0].nstages == 3);
    CHECK_STR(line.segments[0].stages[2].argv[0], "wc");

    CHECK(sh_parse("echo hi > out.txt", &line));
    CHECK(line.segments[0].stages[0].redirect == SH_REDIR_WRITE);
    CHECK_STR(line.segments[0].stages[0].redirect_path, "out.txt");
    CHECK(line.segments[0].stages[0].argc == 2);

    CHECK(sh_parse("echo hi>>out.txt", &line));
    CHECK(line.segments[0].stages[0].redirect == SH_REDIR_APPEND);
    CHECK_STR(line.segments[0].stages[0].redirect_path, "out.txt");

    CHECK(sh_parse("grep x < in.txt", &line));
    CHECK_STR(line.segments[0].stages[0].input_path, "in.txt");

    CHECK(sh_parse("ls & pwd ; echo done", &line));
    CHECK(line.nsegments == 3);
    CHECK(line.segments[1].join == SH_JOIN_SEQ);

    CHECK(sh_parse("false && echo yes || echo no", &line));
    CHECK(line.nsegments == 3);
    CHECK(line.segments[1].join == SH_JOIN_AND);
    CHECK(line.segments[2].join == SH_JOIN_OR);

    CHECK(sh_parse("cd ~/documents", &line));
    CHECK_STR(line.segments[0].stages[0].argv[1], CIEL_DEFAULT_HOME "/documents");

    CHECK(sh_parse("echo ~", &line));
    CHECK_STR(line.segments[0].stages[0].argv[1], CIEL_DEFAULT_HOME);

    /* Syntax errors are reported, not crashed on. */
    CHECK(!sh_parse("echo 'unterminated", &line));
    CHECK(strlen(line.error) > 0);

    CHECK(!sh_parse("echo hello >", &line));

    CHECK(!sh_parse("| grep x", &line));

    CHECK(!sh_parse("ls |", &line));

    CHECK(sh_parse("ls &", &line)); /* trailing separator is fine */
    CHECK(line.segments[0].background);
    CHECK(sh_parse("cat a 2>>err | head >out && ls", &line));
    CHECK(line.segments[0].stages[0].append_error);
    CHECK_STR(line.segments[0].stages[0].error_path, "err");
    CHECK(regex_match("^[a-c]a+t[0-9]$", "Caat2", true));
    CHECK(!regex_match("^[^cd]", "cat", false));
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

        p = big;
        p += sprintf(p, "cat");
        for (int i = 0; i < 20; i++)
            p += sprintf(p, " | cat");
        CHECK(sh_parse(big, &line));
        CHECK(line.segments[0].nstages == 21);

        p = big;
        p += sprintf(p, "pwd");
        for (int i = 0; i < 20; i++)
            p += sprintf(p, " ; pwd");
        CHECK(sh_parse(big, &line));
        CHECK(line.nsegments == 21);
    }

}

static void test_robustness(void)
{
    SUITE("shell syntax and bounds");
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
        sh_line_t line;
        sh_parse(nasty[i], &line);
    }
    char longword[5000];
    memset(longword, 'a', sizeof(longword));
    longword[sizeof(longword)-1] = 0;
    sh_line_t line;
    CHECK(!sh_parse(longword, &line));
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

static int seed_status, rand_status, virtio_status;
static uint8_t seed_input[32], rand_input[32], virtio_input[32];

int arch_entropy(uint32_t words[8], bool seed)
{
    memcpy(words, seed ? seed_input : rand_input, 32);
    return seed ? seed_status : rand_status;
}

int virtio_entropy(uint8_t seed[32])
{
    memcpy(seed, virtio_input, 32);
    return virtio_status;
}

static void test_entropy(void)
{
    SUITE("hardware entropy selection, failed samples and mixed sources");
    uint8_t out[32] = {42}, previous[32];
    seed_status = rand_status = virtio_status = CIEL_ERR_UNSUPPORTED;
    CHECK(device_entropy(out) == CIEL_ERR_UNSUPPORTED && out[0] == 42);
    memset(seed_input, 0xff, sizeof(seed_input));
    seed_status = 0;
    CHECK(device_entropy(out) == CIEL_ERR_IO && out[0] == 42);
    rand_input[9] = 1;
    rand_status = 0;
    CHECK(!device_entropy(previous));
    seed_input[1] = 2;
    CHECK(!device_entropy(out) && memcmp(out, previous, 32));
    seed_status = CIEL_AGAIN;
    CHECK(!device_entropy(out) && !memcmp(out, previous, 32));
    virtio_input[3] = 3;
    virtio_status = 0;
    CHECK(!device_entropy(out) && memcmp(out, previous, 32));
    rand_status = CIEL_AGAIN;
    CHECK(!device_entropy(previous) && memcmp(out, previous, 32));
    seed_input[5]++;
    rand_input[8]++;
    CHECK(!device_entropy(out) && !memcmp(out, previous, 32));
    virtio_status = CIEL_AGAIN;
    CHECK(device_entropy(out) == CIEL_AGAIN && !memcmp(out, previous, 32));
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

static void test_realtek(void)
{
    SUITE("RTL816x descriptor ownership, wrap and malformed frames");
    rtl_desc_t rx[RTL_RX] = {0}, tx[RTL_TX] = {0};
    uint8_t data[RTL_RX * RTL_BUFFER] = {0}, output[64] = {0};
    unsigned pos = RTL_RX - 1;
    rx[pos].flags = END | FIRST | LAST | RX_ERROR | 72;
    rx[0].flags = FIRST | 60;
    rx[1].flags = LAST | 60;
    rx[2].flags = FIRST | LAST | 3;
    rx[3].flags = FIRST | LAST | 72;
    rx[4].flags = FIRST | LAST | 64;
    memset(data + 4 * RTL_BUFFER, 0x45, 64);
    CHECK(rtl_receive(rx, &pos, data, output, sizeof(output)) == 60);
    CHECK(pos == 5 && output[0] == 0x45 && output[59] == 0x45 && !output[60]);
    CHECK(rx[RTL_RX - 1].flags == (OWN | END | RTL_BUFFER));
    rx[5].flags = OWN | FIRST | LAST | 64;
    CHECK(!rtl_receive(rx, &pos, data, output, sizeof(output)) && pos == 5);

    pos = RTL_TX - 1;
    tx[0].flags = OWN;
    memset(data, 0xaf, sizeof(data));
    CHECK(rtl_transmit(tx, &pos, data, output, 42) && !pos);
    CHECK(tx[RTL_TX - 1].flags == (OWN | END | FIRST | LAST | 60));
    CHECK(!data[(RTL_TX - 1) * RTL_BUFFER + 59]);
    CHECK(!rtl_transmit(tx, &pos, data, output, 60) && data[0] == 0xaf);
}

static void test_recent(void)
{
    SUITE("recent documents, ordering, expiry and clearing");
    fs_init();
    char path[32];
    for (unsigned i = 0; i < 12; i++) {
        snprintf(path, sizeof(path), "/shared/%u.txt", i);
        CHECK(!fs_write_path(fs_root(), path, "x", 1, false));
        recent_record(path);
    }
    recent_record("/shared/3.txt");
    recent_record("/shared");
    recent_record("/shared/absent.txt");
    recent_files_t *list = recent_load();
    CHECK(list && list->count == 10);
    CHECK_STR(list->paths[0], "/shared/3.txt");
    CHECK_STR(list->paths[1], "/shared/11.txt");
    CHECK_STR(list->paths[9], "/shared/2.txt");
    free(list);
    CHECK(!fs_remove(fs_root(), "/shared/3.txt", false));
    list = recent_load();
    CHECK(list && list->count == 9);
    CHECK_STR(list->paths[0], "/shared/11.txt");
    free(list);
    CHECK(recent_clear());
    list = recent_load();
    CHECK(list && !list->count);
    free(list);
    fs_shutdown();
}

static int choose_second(fs_node_t *auth)
{
    return 1;
}

static void test_accounts(void)
{
    SUITE("account validation and password verification");
    fs_init();
    char tip[CIEL_LOGIN_TIP_MAX + 1];
    CHECK(!account_authenticate(NULL, 0, ""));
    CHECK(account_authenticate(NULL, 0, "1234") == 1);
    account_tip(NULL, 0, tip);
    CHECK_STR(tip, "Demo password is '1234'");
    CHECK_STR(known_path(CIEL_PATH_HOME), CIEL_DEFAULT_HOME);
    fs_node_t *root = fs_root();
    CHECK(fs_mkdir(root, "/users/alice", NULL) == FS_OK);
    CHECK(fs_mkdir(root, "/users/bob", NULL) == FS_OK);
    ciel_user_t users[] = {{1000, 100, "alice", "Alice Admin", 0}, {1001, 101, "bob", "Bob", 0}};
    unsigned auth[26] = {[0] = 1000, [13] = 1001};
    CHECK(!fs_write_path(root, ".ciel-auth", auth, sizeof(auth), false));
    CHECK(!fs_write_path(root, ".ciel-accounts", users, sizeof(users) - 1, false));
    CHECK(account_load(root, choose_second) == FS_ERR_CORRUPT);
    strcpy(users[1].username, "../bob");
    CHECK(!fs_write_path(root, ".ciel-accounts", users, sizeof(users), false));
    CHECK(account_load(root, choose_second) == FS_ERR_CORRUPT);
    strcpy(users[1].username, "alice");
    CHECK(!fs_write_path(root, ".ciel-accounts", users, sizeof(users), false));
    CHECK(account_load(root, choose_second) == FS_ERR_CORRUPT);
    strcpy(users[1].username, "bob");
    users[1].flags = CIEL_ACCOUNT_DISABLED;
    CHECK(!fs_write_path(root, ".ciel-accounts", users, sizeof(users), false));
    CHECK(account_load(root, choose_second) == FS_ERR_CORRUPT);
    users[1].flags = 0;
    CHECK(!fs_write_path(root, ".ciel-accounts", users, sizeof(users), false));
    CHECK(!account_load(root, choose_second));
    CHECK(account_authenticate(NULL, 0, "1234") < 0);
    fs_node_t *credentials = fs_child(root, ".ciel-auth");
    CHECK(!fs_mkdir(root, "/users/alice/.config", NULL));
    CHECK(!fs_write_path(root, "/users/alice/.config/login.tip", "Campsite", 8, false));
    account_tip(credentials, 0, tip);
    CHECK_STR(tip, "Campsite");
    account_tip(credentials, 1, tip);
    CHECK_STR(tip, "");
    CHECK(!fs_write_path(root, "/users/alice/.config/login.tip", "bad\nhint", 8, false));
    account_tip(credentials, 0, tip);
    CHECK_STR(tip, "");
    CHECK(account_current()->uid == 1001 && !account_at(2));
    CHECK_STR(known_path(CIEL_PATH_USER_APPS), "/users/bob/.apps");
    CHECK_STR(known_path(CIEL_PATH_USER_CACHE), "/users/bob/.cache");
    fs_shutdown();
    CHECK(!account_installed());
    /* Independent hashlib.pbkdf2_hmac vector, key longer than a SHA-256 block. */
    static const uint8_t expected[] = {
        0xf5,0x4f,0xcd,0xa9,0x4b,0x34,0x1f,0x3a,0x28,0xba,0x2d,0xc6,0x9d,0x33,0x13,0x6e,
        0x82,0xc1,0x03,0x77,0x55,0x57,0xe8,0x8d,0x4f,0x9b,0xc2,0x16,0x12,0x5f,0x26,0xb9,
    };
    uint8_t salt[16];
    for (unsigned i = 0; i < sizeof(salt); i++)
        salt[i] = i;
    char password[101];
    memset(password, 'a', 100);
    password[100] = 0;
    CHECK(account_verify(password, salt, expected));
    password[99] = 'b';
    CHECK(!account_verify(password, salt, expected));
}

static void test_pages(void)
{
    SUITE("multi-page iteration, invalidation and public errors");
    fs_init();
    fs_node_t *root = fs_root(), *dir = fs_child(root, "tmp");
    fs_iter_t it = {0};
    bool ordered = true;
    char name[24];
    for (int i = 0; i < 193; i++) {
        snprintf(name, sizeof(name), "entry%03d", i);
        ordered &= fs_create(dir, name, NULL) == FS_OK;
    }
    for (int i = 0; i < 193; i++) {
        snprintf(name, sizeof(name), "entry%03d", i);
        fs_node_t *node = fs_next(dir, &it);
        ordered &= node && !strcmp(node->name, name);
    }
    CHECK(ordered && !fs_next(dir, &it) && it.error == FS_ERR_NOENT);
    it = (fs_iter_t){0};
    CHECK(fs_next(dir, &it) != NULL);
    CHECK(!fs_create(root, "/shared/unrelated", NULL));
    CHECK(fs_next(dir, &it) != NULL);
    CHECK(!fs_remove(dir, "entry000", false));
    CHECK(!fs_next(dir, &it) && fs_public_error(it.error) == CIEL_ERR_BUSY);
    CHECK(fs_public_error(FS_ERR_NOENT) == CIEL_ERR_NOT_FOUND);
    CHECK(fs_public_error(FS_ERR_NOSPACE) == CIEL_ERR_NO_SPACE);
    CHECK(fs_public_error(FS_ERR_NOMEM) == CIEL_ERR_NO_MEMORY);
    CHECK(fs_public_error(FS_ERR_REMOVED) == CIEL_ERR_DEVICE_REMOVED);
    fs_shutdown();
}

static void test_watches(void)
{
    SUITE("directory notifications, rescan and detached paths");
    fs_init();
    fs_node_t *root = fs_root(), *dir, *item;
    CHECK(!fs_mkdir_p(root, "/tmp/sub/list", &dir));
    file_t *a, *b;
    CHECK(!file_watch_open(dir, NULL, &a));
    CHECK(!file_watch_open(dir, NULL, &b));
    CHECK(!fs_create(root, "/tmp/sub/not-in-list", NULL));
    CHECK(!file_watch_ready(a));
    CHECK(!fs_create(dir, "note", &item));
    CHECK(!fs_write(item, "a", 1) && !fs_append(item, "b", 1));
    CHECK(!fs_rename(item, "done"));
    ciel_file_event_t event;
    CHECK(file_watch_read(a, &event, 1) == CIEL_ERR_INVALID);
    CHECK(file_watch_read(a, &event, sizeof(event)) == sizeof(event) &&
          event.type == CIEL_WATCH_CREATE && !strcmp(event.name, "note"));
    CHECK(file_watch_read(a, &event, sizeof(event)) == sizeof(event) &&
          event.type == CIEL_WATCH_MODIFY);
    CHECK(file_watch_read(a, &event, sizeof(event)) == sizeof(event) &&
          event.type == CIEL_WATCH_REMOVE && !strcmp(event.name, "note"));
    CHECK(file_watch_read(a, &event, sizeof(event)) == sizeof(event) &&
          event.type == CIEL_WATCH_CREATE && !strcmp(event.name, "done"));
    CHECK(file_watch_read(a, &event, sizeof(event)) == CIEL_AGAIN);
    CHECK(!fs_remove_node(item, false));
    CHECK(file_watch_read(b, &event, sizeof(event)) == sizeof(event) &&
          event.type == CIEL_WATCH_RESCAN && !event.name[0]);
    CHECK(!file_watch_ready(b));
    file_close(a);
    CHECK(!fs_rename(dir->parent, "moved"));
    CHECK(file_watch_ready(b) == (CIEL_HANGUP | CIEL_READABLE));
    CHECK(!file_watch_read(b, &event, sizeof(event)));
    file_close(b);
    CHECK(!file_watch_open(dir, NULL, &a));
    CHECK(!fs_remove(root, "/tmp/moved", true));
    CHECK(!fs_mkdir_p(root, "/tmp/moved/list", NULL));
    CHECK(!file_watch_read(a, &event, sizeof(event)));
    file_close(a);
    fs_shutdown();
}

static void test_replace(void)
{
    SUITE("conditional document replacement");
    fs_init();
    fs_seal();
    const char *path = "/tmp/document";
    CHECK(fs_replace(path, NULL, "original", 8) == FS_OK);
    fs_node_t *node;
    file_t *a, *b;
    CHECK(!fs_resolve(fs_root(), path, &node));
    CHECK(!file_open(node, 0, &a) && !file_open(node, 0, &b));
    CHECK(fs_replace(path, a, "short", 5) == FS_OK);
    char byte;
    CHECK(file_read(b, &byte, 1) == 1 && byte == 's');
    CHECK(fs_replace(path, b, "stale", 5) == FS_ERR_BUSY);
    CHECK(fs_replace(path, NULL, "", 0) == FS_ERR_EXIST);
    CHECK(fs_size(node) == 5 && !memcmp(fs_data(node), "short", 5));
    CHECK(!fs_remove(fs_root(), path, false));
    CHECK(!fs_replace(path, NULL, "new", 3));
    CHECK(fs_replace(path, a, "wrong", 5) == FS_ERR_BUSY);
    CHECK(fs_replace("/system/new", NULL, "", 0) == FS_ERR_ROFS);
    file_close(a);
    file_close(b);
    fs_shutdown();
}

static void test_svga_fifo(void)
{
    SUITE("SVGA frame batching, wrap and back pressure");
    uint32_t ring[16] = {16, sizeof(ring), 56, 56};
    rect_t changes[] = {{5, 7, 20, 30}, {50, 70, 2, 3}};
    CHECK(svga_fifo_updates(ring, sizeof(ring), changes, 2));
    CHECK(ring[FIFO_NEXT] == 48 && ring[FIFO_STOP] == 56);
    CHECK(ring[14] == 1 && ring[15] == 5 && ring[4] == 7 && ring[5] == 20 && ring[6] == 30);
    CHECK(ring[7] == 1 && ring[8] == 50 && ring[9] == 70 && ring[10] == 2 && ring[11] == 3);
    ring[FIFO_STOP] = 20; /* 16 bytes before wrap, 4 after: reserve the final word. */
    CHECK(!svga_fifo_updates(ring, sizeof(ring), changes, 1));
    CHECK(ring[FIFO_NEXT] == 48 && ring[12] == 0 && ring[14] == 1);
    ring[FIFO_STOP] = 24;
    CHECK(svga_fifo_updates(ring, sizeof(ring), changes, 1));
    CHECK(ring[FIFO_NEXT] == 20 && ring[4] == 30);
    ring[FIFO_STOP] = 13;
    CHECK(!svga_fifo_updates(ring, sizeof(ring), changes, 1));
    ring[FIFO_NEXT] = ring[FIFO_STOP] = 60;
    CHECK(svga_fifo_rect(ring, sizeof(ring), changes[0], changes + 1, 0));
    CHECK(ring[15] == 3 && ring[4] == 50 && ring[5] == 70 && ring[6] == 5 &&
          ring[7] == 7 && ring[8] == 20 && ring[9] == 30 && ring[FIFO_NEXT] == 40);
    CHECK(!svga_fifo_rect(ring, sizeof(ring), changes[0], NULL, 0xff7733));
    ring[FIFO_STOP] = 40;
    CHECK(svga_fifo_rect(ring, sizeof(ring), changes[0], NULL, 0xff7733));
    CHECK(ring[10] == 2 && ring[11] == 0xff7733 && ring[12] == 5 && ring[13] == 7 &&
          ring[14] == 20 && ring[15] == 30 && ring[FIFO_NEXT] == 16);

    /* Extended FIFO (min_off > 16) + SVGA3D packet wire layout. */
    uint32_t ext[64];
    memset(ext, 0, sizeof(ext));
    ext[FIFO_MIN] = 128;
    ext[FIFO_MAX] = sizeof(ext);
    ext[FIFO_NEXT] = 240;
    ext[FIFO_STOP] = 240;
    uint32_t surf[14];
    CHECK(svga3d_pack_surface_define(surf, 1, SVGA3D_SURF_HINT_RENDERTARGET,
                                     SVGA3D_FMT_A8R8G8B8, 320, 240) == 14);
    CHECK(surf[0] == SVGA_3D_CMD_SURFACE_DEFINE && surf[1] == 48 &&
          surf[2] == 1 && surf[4] == SVGA3D_FMT_A8R8G8B8 &&
          surf[5] == 1 && surf[11] == 320 && surf[12] == 240 && surf[13] == 1);
    CHECK(svga_fifo_cmd(ext, 128, sizeof(ext), surf, 14));
    CHECK(ext[FIFO_NEXT] == 168 && ext[60] == SVGA_3D_CMD_SURFACE_DEFINE &&
          ext[32] == SVGA3D_FMT_A8R8G8B8 && ext[41] == 1);

    uint32_t dma[21];
    CHECK(svga3d_pack_surface_dma(dma, 1, 0x400000u, 1280, 307200,
                                  SVGA3D_READ_HOST_VRAM, 320, 240) == 21);
    CHECK(dma[0] == SVGA_3D_CMD_SURFACE_DMA && dma[1] == 76 &&
          dma[2] == SVGA_GMR_FRAMEBUFFER && dma[3] == 0x400000u &&
          dma[8] == SVGA3D_READ_HOST_VRAM && dma[18] == 12 && dma[19] == 307200);

    uint32_t draw[30];
    CHECK(svga3d_pack_draw_clip(draw, 1, 3, 36) == 30);
    CHECK(draw[0] == SVGA_3D_CMD_DRAW_PRIMITIVES && draw[1] == 112 &&
          draw[3] == 2 && draw[4] == 1 &&
          draw[7] == SVGA3D_DECLUSAGE_POSITION && draw[11] == 32 &&
          draw[14] == SVGA3D_DECLTYPE_FLOAT4 &&
          draw[16] == SVGA3D_DECLUSAGE_COLOR && draw[19] == 16 &&
          draw[20] == 32 &&
          draw[23] == SVGA3D_PRIM_TRIANGLELIST && draw[24] == 12 &&
          draw[25] == 0xffffffffu);
}

static unsigned damaged;

static void count_damage(rect_t area)
{
    damaged += area.w * area.h;
}

static void test_frames(void)
{
    SUITE("retained tiles, frame isolation and clipped composition");
    rect_t pieces[4], frame = rect_make(-4, 2, 30, 42), hole = rect_make(0, 7, 20, 29);
    unsigned n = rect_subtract(frame, hole, pieces);
    CHECK(n == 4);
    int covered = 0;
    for (unsigned i = 0; i < n; i++) {
        CHECK(rect_empty(rect_intersect(pieces[i], hole)));
        for (unsigned j = 0; j < i; j++)
            CHECK(rect_empty(rect_intersect(pieces[i], pieces[j])));
        covered += pieces[i].w * pieces[i].h;
    }
    CHECK(covered == frame.w * frame.h - hole.w * hole.h);
    CHECK(rect_subtract(hole, frame, pieces) == 0);
    CHECK(rect_subtract(frame, rect_make(26, 2, 3, 3), pieces) == 1);
    uint32_t pixels[64 * 64] = {0}, screen[68 * 66] = {0};
    fb_info_t fb = {.back = screen, .width = 68, .height = 66};
    rect_t client = rect_make(0, 0, fb.width, fb.height);
    tile_surface_t *s = tiles_create(68, 66);
    ciel_gui_tile_t tile = {.width = 64, .height = 64};
    for (unsigned i = 0; i < ARRAY_SIZE(pixels); i++)
        pixels[i] = i < 3072 ? 0xffee33 : 0xabcdef;
    CHECK(tiles_put(s, &tile, pixels));
    CHECK(tiles_bytes(s) < 1024);
    tiles_draw(s, client, client, &fb);
    CHECK(!screen[0]);
    tiles_commit(s, client, count_damage);
    CHECK(damaged == 4096);
    tiles_draw(s, client, client, &fb);
    CHECK(screen[0] == 0xffee33 && screen[63 * 68 + 63] == 0xabcdef);
    CHECK(tiles_put(s, &tile, pixels));
    tiles_commit(s, client, count_damage);
    CHECK(damaged == 4096);
    for (unsigned i = 0; i < ARRAY_SIZE(pixels); i++)
        pixels[i] = i * 123 + 1;
    CHECK(tiles_put(s, &tile, pixels));
    tiles_draw(s, client, client, &fb);
    CHECK(screen[0] == 0xffee33);
    tiles_preview(s, rect_make(-12, -36, 136, 132), rect_make(3, 0, 50, 66), &fb);
    CHECK(screen[59 * 68 + 3] == 0xffee33 && screen[60 * 68 + 3] == 0xabcdef);
    CHECK(screen[60 * 68 + 2] == 0xabcdef && screen[0] == 0xffee33);
    tiles_cancel(s);
    CHECK(tiles_bytes(s) < 1024);
    CHECK(tiles_put(s, &tile, pixels));
    tiles_commit(s, client, count_damage);
    tiles_draw(s, client, rect_make(6, 2, 3, 51), &fb);
    CHECK(screen[2 * 68 + 6] == pixels[2 * 64 + 6] && screen[2 * 68 + 5] == 0xffee33);
    tile = (ciel_gui_tile_t){.x = 62, .y = 62, .width = 6, .height = 4};
    CHECK(tiles_put(s, &tile, pixels));
    tiles_commit(s, client, count_damage);
    tiles_draw(s, client, client, &fb);
    CHECK(screen[61 * 68 + 62] == pixels[61 * 64 + 62]);
    CHECK(screen[62 * 68 + 62] == pixels[0] && screen[65 * 68 + 67] == pixels[23]);
    tiles_preview(s, rect_make(2, 2, 34, 33), client, &fb);
    CHECK(screen[33 * 68 + 33] == pixels[0] && screen[34 * 68 + 35] == pixels[16]);
    CHECK(screen[3 * 68 + 4] == pixels[2 * 64 + 4]);
    tile.x++;
    CHECK(!tiles_put(s, &tile, pixels));
    size_t raw_size = tiles_bytes(s);
    tile = (ciel_gui_tile_t){.width = 64, .height = 64};
    for (unsigned i = 0; i < ARRAY_SIZE(pixels); i++)
        pixels[i] = 0x123456;
    CHECK(tiles_put(s, &tile, pixels));
    CHECK(tiles_bytes(s) <= raw_size + 8);
    CHECK(tiles_solid_area(s).w < 64);
    CHECK(tiles_commit(s, client, NULL) == 1);
    rect_t solid = tiles_solid_area(s);
    CHECK(solid.x == 0 && solid.y == 0 && solid.w == 64 && solid.h == 64);
    tiles_draw(s, client, rect_make(9, 10, 51, 54), &fb);
    CHECK(screen[63 * 68 + 59] == 0x123456 && screen[63 * 68 + 60] != 0x123456);
    tile = (ciel_gui_tile_t){.x = 22, .y = 33, .width = 1, .height = 1};
    pixels[0] = 0x654321;
    CHECK(tiles_put(s, &tile, pixels));
    tiles_commit(s, client, NULL);
    tiles_draw(s, client, client, &fb);
    CHECK(screen[33 * 68 + 22] == 0x654321 && screen[63 * 68 + 63] == 0x123456);
    CHECK(tiles_solid_area(s).w < 64);
    tiles_free(s);

    tile_surface_t *palette = tiles_create(40 * 64, 1);
    s = tiles_create(40 * 64, 1);
    for (unsigned i = 0; i < 40; i++) {
        tile = (ciel_gui_tile_t){.x = i * 64, .width = 64, .height = 1};
        for (unsigned j = 0; j < 64; j++)
            pixels[j] = i;
        CHECK(tiles_put(palette, &tile, pixels) && tiles_put(s, &tile, pixels));
    }
    tiles_commit(s, client, NULL);
    tiles_free(palette);
    tiles_preview(s, rect_make(0, 0, 40, 1), client, &fb);
    CHECK(screen[0] == 0 && screen[31] == 31 && screen[39] == 39);
    tiles_free(s);

    SUITE("large surfaces, staged pixel budget and cancellation");
    s = tiles_create(1920, 1080);
    CHECK(s && tiles_bytes(s) < 16384);
    for (unsigned i = 0; i < ARRAY_SIZE(pixels); i++)
        pixels[i] = i;
    for (unsigned i = 0; i <= 192; i++) {
        tile = (ciel_gui_tile_t){.x = i % 30 * 64, .y = i / 30 * 64,
                                 .width = 64, .height = 64};
        CHECK(tiles_put(s, &tile, pixels) == (i < 192));
    }
    tiles_cancel(s);
    CHECK(tiles_bytes(s) < 16384);
    tile = (ciel_gui_tile_t){.x = 1919, .y = 1079, .width = 1, .height = 1};
    pixels[0] = 0x123456;
    CHECK(tiles_put(s, &tile, pixels));
    client = rect_make(-1852, -1014, 1920, 1080);
    CHECK(tiles_commit(s, client, NULL) == 1);
    tiles_draw(s, client, rect_make(0, 0, 68, 66), &fb);
    CHECK(screen[65 * 68 + 67] == 0x123456 && !screen[65 * 68 + 66]);
    tiles_free(s);
}

static int vt_sequence(ciel_vt_t *vt, const char *s, unsigned x, unsigned y)
{
    int result = CIEL_VT_SKIP;
    while (*s) {
        result = ciel_vt_feed(vt, *s++, 80, 25, x, y);
        if (*s && result != CIEL_VT_SKIP)
            return -1;
    }
    return result;
}

static void test_vt(void)
{
    current_suite = "streaming VT cursor, colors and erase bounds";
    ciel_vt_t vt = CIEL_VT_INIT;
    CHECK(vt_sequence(&vt, "\033[12;", 0, 0) == CIEL_VT_SKIP);
    CHECK(vt_sequence(&vt, "33H", 0, 0) == CIEL_VT_MOVE && vt.x == 32 && vt.y == 11);
    CHECK(vt_sequence(&vt, "\033[1K", 32, 11) == CIEL_VT_ERASE &&
          vt.first == 880 && vt.end == 913);
    CHECK(vt_sequence(&vt, "\033[2J", 32, 11) == CIEL_VT_ERASE && !vt.first && vt.end == 2000);
    CHECK(vt_sequence(&vt, "\033[999999999999X", 78, 24) == CIEL_VT_ERASE &&
          vt.first == 1998 && vt.end == 2000);
    CHECK(vt_sequence(&vt, "\033[0;1;31;44m", 0, 0) == CIEL_VT_STYLE && ciel_vt_color(&vt) == 0x49);
    CHECK(vt_sequence(&vt, "\033[22;7m", 0, 0) == CIEL_VT_STYLE && ciel_vt_color(&vt) == 0x14);
    CHECK(vt_sequence(&vt, "\033[?25l", 0, 0) == CIEL_VT_CURSOR && vt.hidden);
    CHECK(vt_sequence(&vt, "\033[?25h", 0, 0) == CIEL_VT_CURSOR && !vt.hidden);
    CHECK(vt_sequence(&vt, "\0337", 79, 24) == CIEL_VT_SKIP);
    CHECK(ciel_vt_feed(&vt, 27, 20, 5, 0, 0) == CIEL_VT_SKIP);
    CHECK(ciel_vt_feed(&vt, '8', 20, 5, 0, 0) == CIEL_VT_MOVE && vt.x == 19 && vt.y == 4);
    CHECK(vt_sequence(&vt, "\033]0;title\033\\", 0, 0) == CIEL_VT_SKIP);
    CHECK(vt_sequence(&vt, "\033[1;;;;;;;;;;;;;2HZ", 0, 0) == CIEL_VT_TEXT);
    CHECK(vt_sequence(&vt, "\033[3;17r", 8, 9) == CIEL_VT_MOVE && !vt.x && !vt.y);
    CHECK(vt_sequence(&vt, "\n", 4, 16) == CIEL_VT_SCROLL &&
          vt.first == 2 && vt.end == 17 && vt.scroll == 1 && !vt.x);
    CHECK(vt_sequence(&vt, "\033M", 4, 2) == CIEL_VT_SCROLL && vt.scroll == -1 && vt.x == 4);
    CHECK(vt_sequence(&vt, "\033[99L", 0, 13) == CIEL_VT_SCROLL && vt.scroll == -4);
    CHECK(vt_sequence(&vt, "\033[?1049h", 0, 0) == CIEL_VT_ENTER);
    vt.alternate = 1;
    CHECK(vt_sequence(&vt, "\033[?1049l", 0, 0) == CIEL_VT_LEAVE);
}

int main(void)
{
    printf("Ciel host unit tests\n\n");

    test_svga_fifo();
    test_vt();
    test_frames();
    test_ide();
    test_paths();
    test_fs_basics();
    test_fs_mutation();
    test_replace();
    test_pages();
    test_watches();
    test_recent();
    test_accounts();
    test_symlinks();
    test_volumes();
    test_stream_cache();
    test_writeback();
    test_lazy_io();
    test_tar_memory();
    test_catalog();
    test_handlers();
    test_parser();
    test_robustness();
    test_image_codecs();
    test_entropy();
    test_audio_codecs();
    test_elf_loader();
    test_realtek();
    current_suite = "DNS aliases, TTL and resolver changes";
    CHECK(dns_cache_test());

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
