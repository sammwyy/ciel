#include <stdio.h>

int main(void)
{
    FILE *before = fopen("/tests/damaged.png", "rb");
    FILE *after = fopen("/tmp/fixed.png", "rb");
    if (!before || !after) return 1;
    int pos = 0;
    for (;;) {
        unsigned char a, b;
        if (!fread(&a, 1, 1, before)) break;
        /* iTXt follows the signature and 25-byte IHDR. Only its length
         * should change, from eleven bytes to thirteen. */
        if (pos == 36 && a != 11) return 2;
        if (!fread(&b, 1, 1, after) || b != (pos == 36 ? 13 : a)) return 3;
        pos++;
    }
    unsigned char extra;
    if (pos < 80 || fread(&extra, 1, 1, after)) return 4;
    fclose(before);
    fclose(after);
    puts("png-fix-itxt: byte-exact repair");
    return 31;
}
