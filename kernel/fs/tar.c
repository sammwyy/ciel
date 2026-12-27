#include <ciel/fs/vfs.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/fs/tar.h>

#define TAR_BLOCK_SIZE 512

typedef struct PACKED {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char chksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
} tar_header_t;

#define TAR_REGTYPE  '0'
#define TAR_AREGTYPE '\0'
static bool octal(const char *field, size_t width, size_t *result)
{
    size_t value = 0;
    size_t i = 0;
    for (; i < width && field[i] >= '0' && field[i] <= '7'; i++) {
        if (value > SIZE_MAX / 8)
            return false;
        value = value * 8 + (size_t)(field[i] - '0');
    }
    if (!i)
        return false;
    for (; i < width; i++)
        if (field[i] && field[i] != ' ')
            return false;
    *result = value;
    return true;
}

static bool install(const tar_header_t *hdr, const void *data, size_t size)
{
    char path[FS_PATH_MAX];
    ksnprintf(path, sizeof(path), "%.155s%s%.100s", hdr->prefix,
              hdr->prefix[0] ? "/" : "", hdr->name);
    if (!fs_relative_path(path) ||
        (strncmp(path, "apps/", 5) && strncmp(path, "system/", 7) &&
         strncmp(path, "tests/", 6)))
        return false;
    char *leaf = strrchr(path, '/');
    *leaf++ = '\0';
    fs_node_t *dir, *file;
    return fs_mkdir_p(fs_root(), path, &dir) == FS_OK &&
           fs_create(dir, leaf, &file) == FS_OK &&
           fs_bind_external(file, data, size) == FS_OK;
}

size_t tar_extract(const void *image, size_t size)
{
    size_t files    = 0;
    size_t offset   = 0;
    while (offset <= size && size - offset >= TAR_BLOCK_SIZE) {
        const tar_header_t *hdr = (const tar_header_t *)((const uint8_t *)image + offset);
        offset += TAR_BLOCK_SIZE;
        if (hdr->name[0] == '\0')
            break; /* end-of-archive marker */

        size_t entry_size, checksum, sum = 0;
        for (unsigned i = 0; i < TAR_BLOCK_SIZE; i++)
            sum += i >= 148 && i < 156 ? ' ' : ((const uint8_t *)hdr)[i];
        if (memcmp(hdr->magic, "ustar", 5) ||
            !octal(hdr->chksum, sizeof(hdr->chksum), &checksum) || checksum != sum ||
            !octal(hdr->size, sizeof(hdr->size), &entry_size))
            break;
        size_t blocks = entry_size / TAR_BLOCK_SIZE +
                        (entry_size % TAR_BLOCK_SIZE != 0);
        if (blocks > (size - offset) / TAR_BLOCK_SIZE)
            break;
        if ((hdr->typeflag == TAR_REGTYPE || hdr->typeflag == TAR_AREGTYPE) &&
            install(hdr, (const uint8_t *)image + offset, entry_size))
            files++;
        offset += blocks * TAR_BLOCK_SIZE;
    }
    return files;
}
