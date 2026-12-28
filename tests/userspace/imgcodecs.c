#include <fcntl.h>
#include <jpeg.h>
#include <png.h>
#include <unistd.h>

static uint32_t pixels[128 * 96];

static int read_fd(void *ctx, void *dst, unsigned count)
{
    if (count > 97)
        count = 97;
    return read(*(int *)ctx, dst, count);
}

int main(void)
{
    unsigned w = 0, h = 0;
    int fd = open("/tests/rows.png", O_RDONLY);
    if (fd < 0 || ciel_png_fit(read_fd, &fd, pixels, 128 * 96, 128, 96, &w, &h, 2 * 1024 * 1024) ||
        w != 128 || h != 64 || close(fd))
        return 1;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++) {
            uint32_t expected = (255 - y * 4) << 24 | (x * 8 % 64) << 16 |
                                (y * 8 % 256) << 8 | (x % 8);
            if (pixels[y * w + x] != expected)
                return 2;
        }
    fd = open("/tests/dot.png", O_RDONLY);
    if (fd < 0 || ciel_png_decode(read_fd, &fd, pixels, 64, &w, &h) ||
        w != 8 || h != 8 || (pixels[0] >> 24) != 255 || close(fd))
        return 3;
    fd = open("/apps/media_player.app/assets/cover.jpg", O_RDONLY);
    if (fd < 0 || ciel_jpeg_probe(read_fd, &fd, &w, &h, 2 * 1024 * 1024) ||
        w != 160 || h != 160 || lseek(fd, 0, SEEK_SET) != 0 ||
        ciel_jpeg_fit(read_fd, &fd, pixels, 128 * 96, 32, 32, &w, &h, 2 * 1024 * 1024) ||
        w != 32 || h != 32 || close(fd))
        return 4;
    fd = open("/tests/dot.jpg", O_RDONLY);
    if (fd < 0 || ciel_jpeg_decode(read_fd, &fd, pixels, 64, &w, &h) ||
        w != 8 || h != 8 || (pixels[0] >> 24) != 255 || close(fd))
        return 5;
    return 0;
}
