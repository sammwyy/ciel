#pragma once
#include "export.h"

enum format output_format(const char *path);
int read_image(const char *path, image_t *image, int *source);
int write_image(const char *path, int expected, image_t image);
int copy_image(image_t image, rect_t selection);
int clipboard_image(image_t *image);
