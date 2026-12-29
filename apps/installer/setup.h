#pragma once
#include "../diskman/diskman.h"

typedef bool (*format_data_t)(const ciel_disk_info_t *, const ciel_image_t *, disk_progress_t);
int setup_main(int argc, char **argv, format_data_t format);
