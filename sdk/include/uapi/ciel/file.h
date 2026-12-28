#pragma once
#include <stdint.h>

enum { CIEL_VIEW_WRITE = 1, CIEL_VIEW_SHARED = 2, CIEL_VIEW_POPULATE = 4 };
enum { CIEL_MS_SYNC = 1, CIEL_MS_ASYNC = 2, CIEL_MS_INVALIDATE = 4 };
typedef struct {
    int64_t offset;
    unsigned bytes, flags;
} ciel_view_t;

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
