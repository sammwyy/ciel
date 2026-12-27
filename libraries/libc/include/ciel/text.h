#pragma once
#include <stddef.h>
#include <stdint.h>

/* Byte offsets, one cell per scalar. Malformed bytes advance individually. */
size_t ciel_utf8_decode(const void *data, size_t available, uint32_t *scalar);
size_t ciel_utf8_encode(uint32_t scalar, char out[4]);
size_t ciel_utf8_prev(const char *text, size_t at);
size_t ciel_utf8_offset(const char *text, size_t bytes, size_t cells);
size_t ciel_utf8_cells(const char *text, size_t bytes);
