#include <bmp.h>
#include <ciel/api.h>
#include <ciel/wav.h>
#include <webp.h>

typedef int (*bmp_decode_fn)(ciel_bmp_reader_t, void *, uint32_t *,
                              unsigned, unsigned *, unsigned *);

int main(void)
{
    int bmp = ciel_dlopen("libbmp.so.1");
    int wav = ciel_dlopen("libwav.so.1");
    bmp_decode_fn decode = (bmp_decode_fn)ciel_dlsym(bmp, "ciel_bmp_decode");
    if (bmp <= 0 || wav <= 0 || bmp == wav || !decode ||
        decode(0, 0, 0, 0, 0, 0) != -1 ||
        ciel_dlopen("libbmp.so.1") != bmp ||
        !ciel_dlsym(wav, "ciel_wav_open") ||
        ciel_dlsym(bmp, "ciel_wav_open") ||
        ciel_dlsym(wav, "ciel_bmp_decode") ||
        ciel_dlsym(0, "ciel_bmp_decode") ||
        ciel_dlopen("../libbmp.so.1") != -1 ||
        ciel_dlopen("libmissing.so") != -1 ||
        ciel_open_flags("/system/lib/libbmp.so.1", CIEL_O_WRONLY) != CIEL_ERR_READ_ONLY)
        return 1;
    int webp = ciel_dlopen("libwebp.so.1");
    if (webp > 0 && !ciel_dlsym(webp, "ciel_webp_decode"))
        return 2;
    const char message[] = "ring3: dlopen, dlsym and library isolation OK\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
