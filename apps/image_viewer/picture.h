#pragma once
#include <ciel/widgets.h>

typedef struct {
    uint32_t *pixels;
    unsigned width, height;
    bool preview;
    char path[CIEL_PATH_MAX];
} picture_t;

const char *picture_name(const picture_t *picture);
const char *picture_open(picture_t *picture, const char *path);
const char *picture_step(picture_t *picture, bool forward);
