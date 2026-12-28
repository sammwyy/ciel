#pragma once
#include <stddef.h>
#include <stdint.h>

/* Byte offsets, one cell per cluster. Malformed bytes advance individually. */
typedef struct { uint8_t prev, indic, emoji, regional, started; } ciel_cluster_t;
int ciel_cluster_feed(ciel_cluster_t *state, uint32_t scalar);
size_t ciel_utf8_decode(const void *data, size_t available, uint32_t *scalar);
size_t ciel_utf8_encode(uint32_t scalar, char out[4]);
size_t ciel_utf8_prev(const char *text, size_t at);
size_t ciel_utf8_offset(const char *text, size_t bytes, size_t cells);
size_t ciel_utf8_cells(const char *text, size_t bytes);

/* Zero-initialize per output stream. Returns 0..2 cells, including a
 * replacement when a new character interrupts an unfinished sequence. */
typedef struct { uint8_t bytes[4], used; } ciel_utf8_stream_t;
unsigned ciel_utf8_feed(ciel_utf8_stream_t *stream, uint8_t byte, uint32_t out[2]);
