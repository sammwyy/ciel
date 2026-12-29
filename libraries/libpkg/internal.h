#pragma once
#include "pkg.h"
#include <ciel/api.h>
#include <ciel/crypto.h>
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH CIEL_PATH_MAX
#define ROW 768
#define LIMIT (32u << 20)
extern char receipts[PATH];
int fail(const char *format, ...) __attribute__((format(printf, 1, 2)));
int version_cmp(const char *a, const char *b);
int directory(const char *path);
package_t *parse(char *line);
int serialize(char out[ROW], const package_t *p);
int download(const char *file, unsigned limit);
int checksum(int fd, char hex[65], unsigned size);
int recover(void);
void encode(char *hex, const uint8_t *bytes, unsigned n);
