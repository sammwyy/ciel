#pragma once
#include <stdint.h>

typedef struct {
    int64_t offset;
    void *buffer;
    unsigned size;
} ciel_file_range_t;

enum { CIEL_LOCK_QUERY, CIEL_LOCK_TRY, CIEL_LOCK_WAIT };
enum { CIEL_LOCK_SHARED, CIEL_LOCK_EXCLUSIVE, CIEL_LOCK_RELEASE };
typedef struct {
    int64_t start, length;
    int owner;
    unsigned type, origin;
} ciel_file_lock_t;

typedef struct {
    uint64_t size, inode;
    unsigned device, links, uid, gid, writable;
} ciel_file_info_t;
