#include <ciel/media.h>

int main(void)
{
    ciel_format_t formats[8];
    return ciel_formats(CIEL_IMAGE, CIEL_DECODE, formats, 8) < 1 ||
           ciel_formats(CIEL_AUDIO, CIEL_DECODE, formats, 8) < 1 ||
           ciel_formats(CIEL_IMAGE, CIEL_ENCODE, formats, 8) != 0;
}
