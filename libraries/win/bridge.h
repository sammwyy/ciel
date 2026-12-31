#pragma once

#include <ciel/winbridge.h>
#include <string.h>

#define WINAPI CIEL_WINAPI
#define EXPORT_AS(name, address) if (!strcmp(symbol, name)) return (void *)(address)
#define EXPORT(fn) EXPORT_AS(#fn, fn)
