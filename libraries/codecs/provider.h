#pragma once
#include <ciel/decoder.h>

/* The registry resolves the generic entry on a specific handle. Linked
 * clients use unique names, so two providers can coexist unambiguously. */
#define AUDIO_PROVIDER(name, identify, open, read, seek, close, prepare)               \
    static const ciel_audio_file_codec_t provider = {                                \
        {{1, sizeof(provider), CIEL_DECODE, identify}, open, read, seek, close},      \
        prepare                                                                      \
    };                                                                               \
    const ciel_audio_codec_t *ciel_##name##_decoder(void) { return &provider.codec; } \
    const ciel_provider_t *ciel_audio_codec_v1(void) { return &provider.codec.base; }
