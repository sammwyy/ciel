#include <wctype.h>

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
    return 0;
}
