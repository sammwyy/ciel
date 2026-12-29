/* File-backed sector adapter for offline interoperability checks. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/fs/storage.h>
#include <uapi/ciel/syscall.h>
#include <uapi/ciel/watch.h>
#include <uapi/ciel/session.h>

static bool read_image(block_device_t *d, uint64_t lba, void *buf, uint32_t count)
{
    FILE *f = d->private_data;
    return !fseeko(f, lba * d->sector_size, SEEK_SET) &&
           fread(buf, d->sector_size, count, f) == count;
}

static bool write_image(block_device_t *d, uint64_t lba, const void *buf, uint32_t count)
{
    FILE *f = d->private_data;
    return !fseeko(f, lba * d->sector_size, SEEK_SET) &&
           fwrite(buf, d->sector_size, count, f) == count;
}

static int power_cut;

static bool flush(block_device_t *d)
{
    if (fflush(d->private_data))
        return false;
    if (power_cut && !--power_cut)
        _Exit(42);
    return true;
}

static bool fail_flush(block_device_t *d)
{
    return false;
}

static void exercise(block_device_t *d)
{
    mount_t *m;
    assert(!storage_probe(d, true, &m));
    fs_node_t *dir, *node;
    assert(!fs_mkdir(m->root, "Demo Folder", &dir));
    file_t *watch;
    ciel_file_event_t event;
    assert(!file_watch_open(dir, NULL, &watch));
    fs_reclaim();
    assert(!fs_resolve(m->root, "Demo Folder", &dir));
    assert(!fs_create(dir, "Original long file.txt", &node));
    assert(file_watch_read(watch, &event, sizeof(event)) == sizeof(event));
    assert(event.type == CIEL_WATCH_CREATE && !strcmp(event.name, node->name));
    file_t *f;
    assert(!file_open(node, CIEL_O_RDWR, &f));
    uint8_t data[1024];
    for (unsigned i = 0; i < 300; i++) {
        memset(data, i, sizeof(data));
        assert(file_write(f, data, sizeof(data)) == sizeof(data));
    }
    assert(!fs_rename(node, "Long shared name.txt"));
    assert(file_seek(f, 1021) == 1021 && file_write(f, "changed", 7) == 7);
    assert(!fs_truncate(node, 270 * 1024 + 123));
    assert(file_seek(f, 270 * 1024) == 270 * 1024);
    assert(file_read(f, data, sizeof(data)) == 123 && data[0] == (uint8_t)270);
    file_close(f);
    assert(!fs_create(dir, "Long shared name two.txt", &node));
    assert(!fs_write(node, "other", 5));
    if (m->fs == &ntfs_fs) {
        char path[FS_PATH_MAX];
        assert(fs_path(node, path, sizeof(path)));
        assert(!file_open(node, CIEL_O_RDONLY, &f));
        assert(!fs_replace(path, f, "replacement", 11));
        assert(file_read(f, data, 11) == 11 && !memcmp(data, "replacement", 11));
        file_close(f);
    }
    assert(!fs_remove_node(node, false));
    if (m->fs == &ntfs_fs) {
        /* Cross the v1 volume limit, split the directory, rename while
         * split, and collapse again without losing the original file. */
        char name[32];
        for (int i = 209; i >= 0; i--) {
            snprintf(name, sizeof(name), "item-%03d", i);
            assert(!fs_create(dir, name, &node));
        }
        assert(!fs_move(dir, "item-100", "renamed"));
        assert(!fs_resolve(dir, "renamed", &node));
        assert(!fs_write(node, "keep", 4));
        for (int i = 0; i < 210; i++) {
            if (i == 100)
                continue;
            snprintf(name, sizeof(name), "item-%03d", i);
            assert(!fs_remove(dir, name, false));
        }
    }
    if (m->fs == &ext2_fs || m->fs == &ext4_fs) {
        const char *target = "./././././././././././././././././././././././Long shared name.txt";
        assert(!fs_symlink(dir, "short", "Long shared name.txt"));
        assert(!fs_symlink(dir, "long", target));
        assert(!fs_symlink(dir, "discard", target));
        assert(!fs_remove(dir, "discard", false));
        assert(!fs_move(dir, "short", "shortcut"));
        assert(!fs_symlink(dir, "discard", "shortcut"));
        assert(!fs_remove(dir, "discard", false));
        assert(!fs_resolve(dir, "Long shared name.txt", &node));
        assert(!fs_link(dir, "second", node));
        fs_node_t *alias = fs_child(dir, "second");
        assert(!file_open(alias, CIEL_O_RDWR | CIEL_O_APPEND, &f));
        assert(file_write(f, "!", 1) == 1 && node->size == 270 * 1024 + 124);
        assert(!fs_truncate(node, 270 * 1024 + 123) && alias->size == node->size);
        file_close(f);
        assert(!fs_remove(dir, "second", false));
        assert(!fs_create(dir, "sparse", &node));
        assert(!file_open(node, CIEL_O_RDWR, &f));
        uint64_t large = (1ULL << 32) + 9;
        assert(file_seek(f, large) == (int64_t)large && file_write(f, "z", 1) == 1);
        assert(fs_read_at(node, large - 1, data, 2) && !data[0] && data[1] == 'z');
        file_close(f);
    }
    assert(!fs_mkdir(dir, "Empty", &node));
    assert(!fs_remove_node(node, false));
    assert(!fs_create(dir, "M\xc3\xbasica \xf0\x9f\x8e\xb5.txt", &node));
    assert(fs_move(dir, "Long shared name.txt", "/tmp/cross") == FS_ERR_CROSSDEV);
    assert(!storage_sync(m));
    d->flush = fail_flush;
    assert(storage_unmount(m) == FS_ERR_IO && d->refs);
    d->flush = flush;
    assert(!storage_unmount(m));
    assert(file_watch_ready(watch) & CIEL_HANGUP);
    file_close(watch);
    assert(!storage_probe(d, false, &m));
    assert(!fs_resolve(m->root, "Demo Folder/Long shared name.txt", &node));
    if (m->fs == &ext2_fs || m->fs == &ext4_fs) {
        fs_node_t *resolved;
        assert(!fs_walk(m->root, "Demo Folder/shortcut", true, &resolved) && resolved == node);
        assert(!fs_walk(m->root, "Demo Folder/long", true, &resolved) && resolved == node);
    }
    assert(fs_read_at(node, 1021, data, 7) && !memcmp(data, "changed", 7));
    assert(fs_write(node, "!", 1) == FS_ERR_ROFS);
    assert(!fs_resolve(m->root, "Demo Folder/M\xc3\xbasica \xf0\x9f\x8e\xb5.txt", &node));
    if (m->fs == &ntfs_fs) {
        assert(!fs_resolve(m->root, "Demo Folder/renamed", &node));
        assert(fs_read_at(node, 0, data, 4) && !memcmp(data, "keep", 4));
    }
    assert(!storage_unmount(m));
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    FILE *f = fopen(argv[1], "r+b");
    assert(f && !fseeko(f, 0, SEEK_END));
    unsigned width = atoi(argv[2]);
    block_device_t d = { .sector_size = width, .sector_count = ftello(f) / width,
        .private_data = f, .read = read_image, .write = write_image, .flush = flush };
    fs_init();
    fs_seal();
    if (!strcmp(argv[3], "full")) {
        mount_t *m;
        fs_node_t *node;
        file_t *out;
        assert(!storage_probe(&d, true, &m));
        assert(!fs_create(m->root, "payload", &node));
        assert(!file_open(node, CIEL_O_WRONLY, &out));
        uint8_t chunk[4096] = {1};
        int n;
        uint64_t size = 0;
        while ((n = file_write(out, chunk, sizeof(chunk))) > 0) {
            size += n;
            assert(size <= d.sector_count * width);
        }
        assert(n == -FS_ERR_NOSPACE && size && node->size == size);
        assert(fs_remove_node(node, false) == FS_ERR_BUSY);
        file_close(out);
        char path[FS_PATH_MAX];
        assert(fs_path(node, path, sizeof(path)));
        assert(!file_open(node, CIEL_O_RDONLY, &out));
        fs_result_t result = fs_replace(path, out, chunk, sizeof(chunk));
        assert(result == (m->fs == &ext2_fs ? FS_ERR_NOSPACE : FS_ERR_UNSUPPORTED));
        uint8_t original[4096];
        assert(node->size == size && fs_read_at(node, 0, original, sizeof(original)));
        assert(!memcmp(original, chunk, sizeof(chunk)));
        file_close(out);
        assert(!fs_remove_node(node, false));
        assert(!storage_unmount(m));
    } else if (!strcmp(argv[3], "fragment")) {
        mount_t *m;
        fs_node_t *n;
        assert(!storage_probe(&d, true, &m));
        assert(!fs_create(m->root, "fragment", &n));
        for (unsigned i = 0; i < 24; i++)
            assert(!fs_write_at(n, i * 8192, &i, sizeof(i)));
        assert(!storage_unmount(m));
        assert(!storage_probe(&d, true, &m));
        assert(!fs_resolve(m->root, "fragment", &n));
        unsigned value;
        for (unsigned i = 0; i < 24; i++)
            assert(fs_read_at(n, i * 8192, &value, 4) && value == i);
        assert(!fs_truncate(n, 10 * 8192));
        assert(!storage_unmount(m));
    } else if (!strncmp(argv[3], "cut-", 4)) {
        mount_t *m;
        assert(!storage_probe(&d, true, &m));
        power_cut = atoi(argv[3] + 4);
        assert(!fs_mkdir(m->root, "committed", NULL));
        abort();
    } else if (!strncmp(argv[3], "replay-", 7)) {
        bool expected = atoi(argv[3] + 7);
        for (unsigned write = 0; write < 2; write++) {
            mount_t *m;
            assert(!storage_probe(&d, write, &m));
            assert(!!fs_child(m->root, "committed") == expected);
            assert(!storage_unmount(m));
        }
    } else if (!strcmp(argv[3], "udf")) {
        mount_t *m;
        assert(storage_probe(&d, true, NULL) == FS_ERR_ROFS);
        assert(!storage_probe(&d, false, &m) && m->fs == &udf_fs);
        fs_node_t *node;
        char data[5];
        assert(!fs_resolve(m->root, "Folder/Value.txt", &node));
        assert(fs_read_at(node, 2046, data, sizeof(data)) && !memcmp(data, "hello", 5));
        assert(fs_write(node, "!", 1) == FS_ERR_ROFS);
        assert(!storage_unmount(m));
    } else if (!strcmp(argv[3], "linux-ext4")) {
        mount_t *m;
        assert(storage_probe(&d, true, NULL) == FS_ERR_ROFS);
        assert(!storage_probe(&d, false, &m) && m->fs == &ext4_fs && m->root->readonly);
        fs_node_t *node;
        char data[5];
        assert(!fs_resolve(m->root, "sample.txt", &node));
        assert(fs_read_at(node, 0, data, sizeof(data)) && !memcmp(data, "hello", 5));
        assert(!storage_unmount(m));
    } else if (!strcmp(argv[3], "valid-length")) {
        mount_t *m;
        fs_node_t *node;
        const char *path = "Demo Folder/Long shared name.txt";
        assert(!storage_probe(&d, true, &m) && m->fs == &exfat_fs);
        assert(!fs_resolve(m->root, path, &node));
        char buf[1024];
        assert(fs_read_at(node, 1021, buf, 7) && !memcmp(buf, "cha\0\0\0\0", 7));
        assert(!fs_write_at(node, 2040, "new", 3));
        assert(!storage_unmount(m) && !storage_probe(&d, false, &m));
        assert(!fs_resolve(m->root, path, &node));
        assert(fs_read_at(node, 1024, buf, sizeof(buf)));
        assert(!memcmp(buf, (char[1016]){0}, 1016) && !memcmp(buf + 1016, "new\0\0\0\0\0", 8));
        assert(!storage_unmount(m));
    } else if (!strcmp(argv[3], "refuse-write")) {
        assert(storage_probe(&d, true, NULL) != FS_OK);
        assert(!fs_child_count(fs_child(fs_root(), "volumes")));
    } else if (!strcmp(argv[3], "dirty")) {
        assert(storage_probe(&d, true, NULL) == FS_ERR_CORRUPT);
        assert(!fs_child_count(fs_child(fs_root(), "volumes")));
    } else if (!strcmp(argv[3], "write")) {
        exercise(&d);
    } else if (!strcmp(argv[3], "reject")) {
        assert(!storage_mount_device(&d));
        assert(!fs_child_count(fs_child(fs_root(), "volumes")));
    } else {
        assert(storage_mount_device(&d) == 1);
        fs_node_t *node;
        assert(!fs_resolve(fs_root(), "/volumes/SAMPLE/value.txt", &node));
        char text[5];
        assert(fs_read_at(node, 0, text, 5) && !memcmp(text, "hello", 5));
        mount_t *m = node->vnode.mount;
        block_device_t *view = m->device;
        uint8_t sector[4096];
        assert(!block_read(view, view->sector_count, sector, 1));
        assert(block_read(view, 0, sector, 1));
        uint8_t original = sector[3];
        sector[3] ^= 1;
        assert(block_write(&d, view->start_lba, sector, 1));
        assert(block_read(view, 0, sector, 1) && sector[3] != original);
        sector[3] = original;
        assert(block_write(view, 0, sector, 1));
        assert(block_read(&d, view->start_lba, sector, 1) && sector[3] == original);
        assert(storage_unmount(m) == FS_OK);
    }
    fs_shutdown();
    assert(!d.refs);
    fclose(f);
}
