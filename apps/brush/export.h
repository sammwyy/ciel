#pragma once
#include "paint.h"

enum format { PNG, WEBP, BMP, UNKNOWN };
typedef int (*write_fn)(void *context, const void *data, unsigned n);
int encode(image_t image, enum format fmt, write_fn write, void *context);
