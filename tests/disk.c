/* File-backed sector adapter for offline interoperability checks. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/storage.h>
#include <uapi/ciel/syscall.h>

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

static bool flush(block_device_t *d)
{
    return !fflush(d->private_data);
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
    if (!strcmp(argv[3], "reject")) {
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
        assert(block_write(&d, view->start_lba, sector, 1));
        assert(storage_unmount(m) == FS_OK);
    }
    fs_shutdown();
    assert(!d.refs);
    fclose(f);
}
