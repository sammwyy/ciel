#pragma once
#include <ciel/types.h>

enum { CREATE_PRIMARY = 0x131, CREATE = 0x153, LOAD = 0x157, UNSEAL = 0x15e,
       FLUSH = 0x165, POLICY_AUTH_VALUE = 0x16b, START_AUTH = 0x176,
       GET_RANDOM = 0x17b, POLICY_PCR = 0x17f, POLICY_DIGEST = 0x189 };
typedef struct { uint8_t bytes[1024]; } packet_t;

static inline unsigned word(const uint8_t *p) { return p[0] * 256u + p[1]; }
static inline unsigned value(const uint8_t *p) { return word(p) << 16 | word(p+2); }
static inline void put16(uint8_t *p, unsigned n) { p[0] = n >> 8; p[1] = n; }
static inline void put32(uint8_t *p, unsigned n) { put16(p, n >> 16); put16(p+2, n); }

int tpm_submit(packet_t *packet, unsigned length, unsigned code);
void tpm_release(packet_t *p, unsigned handle);

typedef struct {
    unsigned handle;
    uint8_t caller[32], tpm[32], key[64];
} tpm_session_t;

enum { SESSION_PARAMS = 91 };
int tpm_start(packet_t *p, unsigned parent, const uint8_t point[65], bool policy, tpm_session_t *s);
int tpm_policy(packet_t *p, unsigned session, unsigned mask, uint8_t digest[32]);
int tpm_authorized(packet_t *p, tpm_session_t *s, unsigned command, unsigned object,
                   const uint8_t name[34], const uint8_t *auth, unsigned length);
