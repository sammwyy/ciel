#pragma once
#include <ciel/types.h>

void sha256(const void *data, size_t length, void *result);
void secret_clear(void *data, size_t bytes);
