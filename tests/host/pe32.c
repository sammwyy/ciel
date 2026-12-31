#include <assert.h>
#include <fcntl.h>
#include <pe32.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static uintptr_t visit(void *ctx, const char *dll, const char *sym, uint16_t ordinal)
{
    static const char *const names[] = {"GetStdHandle", "WriteFile", "ExitProcess", "Sleep"};
    unsigned *n = ctx;
    assert(!strcmp(dll, "KERNEL32.dll") && *n < 4 && !ordinal && !strcmp(names[*n], sym));
    return 0x40500000 + (*n)++;
}

static uint32_t value(uint8_t *p)
{
    uint32_t n;
    memcpy(&n, p, 4);
    return n;
}

static void corrupt(uint8_t *file, unsigned offset, uint32_t n, pe32_error_t expected)
{
    FILE *f = tmpfile();
    assert(f);
    uint32_t old = value(file + offset);
    memcpy(file + offset, &n, 4);
    assert(fwrite(file, 1, 2048, f) == 2048 && !fflush(f));
    memcpy(file + offset, &old, 4);
    pe32_image_t im;
    assert(pe32_map(&im, fileno(f)) == expected && !im.base);
    fclose(f);
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    int fd = open(argv[1], O_RDONLY);
    uint8_t file[2048];
    assert(read(fd, file, sizeof(file)) == sizeof(file));
    corrupt(file, 0, 0, PE32_ERR_FORMAT);
    corrupt(file, 60, 0xfffffff0, PE32_ERR_FORMAT);
    corrupt(file, 128, 0, PE32_ERR_FORMAT);
    corrupt(file, 132, 0x38664, PE32_ERR_MACHINE);
    corrupt(file, 152, 0x20b, PE32_ERR_MACHINE);
    corrupt(file, 152 + 36, 768, PE32_ERR_FORMAT);
    corrupt(file, 152 + 56, 0xfffff000, PE32_ERR_FORMAT);
    corrupt(file, 376 + 20, 0xfffffe00, PE32_ERR_FORMAT);
    corrupt(file, 416 + 12, 4096, PE32_ERR_FORMAT);
    pe32_image_t im;
    assert(!pe32_map(&im, fd) && im.entry == 4096 && !im.dll && !im.base[0x2300]);
    assert(!memcmp(file, im.base, 512));
    assert(!pe32_relocate(&im, 0x41000000) && value(im.base + 0x1004) == 0x4100206c);
    unsigned n = 0;
    assert(!pe32_imports(&im, visit, &n, false) && n == 4 && value(im.base + 0x2060) == 0x2080);
    n = 0;
    assert(!pe32_imports(&im, visit, &n, true) && value(im.base + 0x206c) == 0x40500003);
    assert(!pe32_protect(&im) && im.base[0] == 'M');
    im.base[0x2300] = 42;
    pe32_unmap(&im);
    assert(!pe32_map(&im, fd));
    /* Three numeric levels, with the actual data outside the directory. */
    unsigned bytes;
    im.resources = (pe32_range_t){0x2100, 88};
    uint32_t tree[] = {0,0,0,65536, 6,0x80000018, 0,0,0,65536, 3,0x80000030,
                       0,0,0,65536, 1033,72, 0x1000,4,0,0};
    memcpy(im.base + im.resources.rva, tree, sizeof(tree));
    assert(pe32_resource(&im, 6, 3, &bytes) == im.base + 0x1000 && bytes == 4);
    assert(!pe32_resource(&im, 6, 4, &bytes));
    im.resources.size--;
    assert(!pe32_resource(&im, 6, 3, &bytes));
    im.resources.size++;
    tree[18] = 0xfffffffe;
    memcpy(im.base + im.resources.rva, tree, sizeof(tree));
    assert(!pe32_resource(&im, 6, 3, &bytes));
    im.base[0x3007] = 0xff;
    assert(pe32_relocate(&im, 0x41000000) == PE32_ERR_RELOC);
    memset(im.base + 0x2040, 0x7f, 4);
    assert(pe32_imports(&im, visit, &n, true) == PE32_ERR_IMPORT);
    pe32_unmap(&im);
    close(fd);
    fd = open(argv[2], O_RDONLY);
    assert(!pe32_map(&im, fd));
    assert(!pe32_relocate(&im, im.preferred));
    assert(pe32_relocate(&im, 0x41000000) == PE32_ERR_NO_RELOC);
    pe32_unmap(&im);
    close(fd);
    fd = open(argv[3], O_RDONLY);
    assert(!pe32_map(&im, fd) && im.dll);
    assert(pe32_export(&im, "answer", 0) == im.base + 0x1008);
    assert(pe32_export(&im, NULL, 7) == im.base + 0x1008);
    assert(!pe32_export(&im, NULL, 8) && !pe32_export(&im, "missing", 0));
    memset(im.base + 0x201c, 0xff, 4);
    assert(!pe32_export(&im, "answer", 0));
    pe32_unmap(&im);
    close(fd);
    puts("PE32 image validation, relocations, IAT and exports: OK");
}
