#include <wctype.h>
#include <ciel/unicode.h>

int main(void)
{
    if (!iswalpha(0x4e2d) || !iswupper(0x391) || !iswlower(0x3b1) ||
        towupper(0x3c2) != 0x3a3 || towlower(0x130) != 'i' ||
        towupper(0x10428) != 0x10400 || towlower(0x10400) != 0x10428)
        return 1;
    if (!iswdigit(0x665) || !iswspace(0x3000) || !iswblank(0xa0) ||
        iswblank('\n') || iswprint(WEOF) || towupper(WEOF) != WEOF)
        return 2;
    if (ciel_unicode_width(0x5b0) || ciel_unicode_width(0x200d) ||
        ciel_unicode_width(0x1f600) != 2 || ciel_unicode_width(0x4e2d) != 2 ||
        ciel_unicode_width('A') != 1 || ciel_unicode_width(0xd800) != -1)
        return 3;
    uint32_t input[] = {'e', 0x301, 0xac01}, out[5];
    if (ciel_normalize(input, 3, NULL, 0, CIEL_NFC) != 5 ||
        ciel_normalize(input, 3, out, 4, CIEL_NFD) != SIZE_MAX ||
        ciel_normalize(input, 3, out, 5, CIEL_NFC) != 2 || out[0] != 0xe9 || out[1] != 0xac01)
        return 4;
    uint32_t emoji[] = {0x1f469, 0x1f3fd, 0x200d, 0x1f4bb, '!'};
    if (ciel_grapheme(emoji, 5) != 4 || ciel_grapheme(input, 3) != 2)
        return 5;
    return 0;
}
