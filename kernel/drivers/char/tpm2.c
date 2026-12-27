/* TPM 2.0 PC Client FIFO interface, locality zero. Only the BSP submits
 * commands; ring 3 cannot send raw requests or choose TPM handles. */
#include <arch/platform.h>
#include <ciel/core/digest.h>
#include <ciel/device/tpm.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/errors.h>

enum { ACCESS = 0, STATUS = 0x18, FIFO = 0x24, ID = 0xf00 };
enum { VALID = 0x80, READY = 0x40, START = 0x20, DATA = 0x10, EXPECT = 8 };
enum { CREATE_PRIMARY = 0x131, CREATE = 0x153, LOAD = 0x157, UNSEAL = 0x15e,
       FLUSH = 0x165, GET_RANDOM = 0x17b };
static volatile uint8_t *const regs = (volatile uint8_t *)0xfed40000u;
static bool present;

static unsigned word(const uint8_t *p) { return p[0] * 256u + p[1]; }
static unsigned value(const uint8_t *p) { return word(p) << 16 | word(p+2); }
static void put16(uint8_t *p, unsigned n) { p[0] = n >> 8; p[1] = n; }
static void put32(uint8_t *p, unsigned n) { put16(p, n >> 16); put16(p+2, n); }

static bool wait_bits(unsigned reg, unsigned mask, unsigned expected)
{
    /* Syscalls may run with IRQs masked; never rely on tick advancement. */
    for (unsigned i = 0; i < 200000; i++) {
        if ((regs[reg] & mask) == expected)
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

static unsigned burst(void)
{
    for (unsigned i = 0; i < 4096; i++) {
        unsigned n = regs[STATUS+1] | regs[STATUS+2] << 8;
        if (n)
            return n;
    }
    return 0;
}

typedef struct { uint8_t bytes[1024]; } packet_t;

static int submit(packet_t *packet, unsigned length, unsigned code)
{
    if (!present)
        return CIEL_ERR_UNSUPPORTED;
    uint8_t *b = packet->bytes;
    bool sessions = code != GET_RANDOM && code != FLUSH;
    put16(b, sessions ? 0x8002 : 0x8001);
    put32(b+2, length);
    put32(b+6, code);
    regs[ACCESS] = 2;
    if (!wait_bits(ACCESS, 0xa0, 0xa0))
        return CIEL_ERR_BUSY;
    int status = CIEL_ERR_IO;
    regs[STATUS] = READY;
    if (!wait_bits(STATUS, READY, READY))
        goto done;
    for (unsigned i = 0; i < length;) {
        unsigned n = burst();
        if (!n)
            goto done;
        while (n-- && i < length)
            regs[FIFO] = b[i++];
        if (!wait_bits(STATUS, VALID | EXPECT, VALID | (i < length ? EXPECT : 0)))
            goto done;
    }
    regs[STATUS] = START;
    if (!wait_bits(STATUS, VALID | DATA, VALID | DATA))
        goto done;
    unsigned size = 10;
    for (unsigned i = 0; i < size;) {
        unsigned n = burst();
        if (!n || !(regs[STATUS] & DATA))
            goto done;
        while (n-- && i < size)
            b[i++] = regs[FIFO];
        if (i == 10) {
            size = value(b+2);
            if (size < 10 || size > sizeof(packet->bytes))
                goto done;
        }
    }
    if (!wait_bits(STATUS, VALID | DATA, VALID))
        goto done;
    if (value(b+6))
        status = code == UNSEAL ? CIEL_ERR_ACCESS : CIEL_ERR_IO;
    else if (word(b) == (sessions ? 0x8002u : 0x8001u))
        status = (int)size;
done:
    regs[STATUS] = READY;
    regs[ACCESS] = 0x20;
    return status;
}

void tpm_init(void)
{
    if (regs[ID] == 0xff && regs[ID+1] == 0xff)
        return;
    present = true;
    klog("[tpm ] TPM 2.0 FIFO available\n");
}

int tpm_entropy(uint8_t seed[32])
{
    packet_t packet;
    unsigned done = 0;
    int result = CIEL_ERR_IO;
    for (unsigned i = 0; i < 8 && done < 32; i++) {
        put16(packet.bytes+10, 32-done);
        int size = submit(&packet, 12, GET_RANDOM);
        if (size < 0) {
            result = size;
            break;
        }
        if (size <= 12 || word(packet.bytes+10) != (unsigned)size-12 ||
            (unsigned)size-12 > 32-done)
            break;
        memcpy(seed+done, packet.bytes+12, size-12);
        done += size-12;
    }
    secret_clear(&packet, sizeof(packet));
    return done == 32 ? 0 : result;
}

static unsigned session(uint8_t *b, unsigned handle, const uint8_t *auth)
{
    put32(b+10, handle);
    put32(b+14, auth ? 41 : 9);
    put32(b+18, 0x40000009); /* TPM_RS_PW */
    put16(b+22, 0);
    b[24] = 0;
    put16(b+25, auth ? 32 : 0);
    if (auth)
        memcpy(b+27, auth, 32);
    return auth ? 59 : 27;
}

static int handle(packet_t *p, unsigned size, unsigned code, unsigned *out)
{
    int n = submit(p, size, code);
    if (n < 0)
        return n;
    if (n < 18 || p->bytes[10] != 0x80)
        return CIEL_ERR_IO;
    *out = value(p->bytes+10);
    return 0;
}

static void release(packet_t *p, unsigned object)
{
    if (object) {
        put32(p->bytes+10, object);
        submit(p, 14, FLUSH);
    }
}

/* Recreate a restricted ECC storage parent in the owner hierarchy.
 * No TPM NV writes, ownership changes or persistent handle allocations. */
static int primary(packet_t *p, unsigned *out)
{
    static const uint8_t parameters[] = {
        0,4, 0,0, 0,0,                         /* empty sensitive */
        0,26, 0,0x23, 0,11, 0,3,0,0x72, 0,0,  /* ECC, SHA-256, restricted storage */
        0,6, 0,128, 0,0x43, 0,16, 0,3, 0,16,  /* AES-128-CFB, P-256, null KDF */
        0,0, 0,0, 0,0, 0,0,0,0                /* unique, outsideInfo, PCRs */
    };
    unsigned at = session(p->bytes, 0x40000001, NULL);
    memcpy(p->bytes+at, parameters, sizeof(parameters));
    return handle(p, at+sizeof(parameters), CREATE_PRIMARY, out);
}

/* Keyed hash with NULL scheme, fixedTPM, fixedParent, userWithAuth,
 * noDA. Authorization must be an independent high-entropy 32-byte secret. */
static const uint8_t sealed_template[] = {0,8, 0,11, 0,0,4,0x52, 0,0, 0,16};

static unsigned object_size(const uint8_t *b, unsigned max)
{
    if (max < 2)
        return 0;
    unsigned priv = word(b)+2;
    if (priv <= 2 || priv+48 > max || word(b+priv) != 46 ||
        memcmp(b+priv+2, sealed_template, sizeof(sealed_template)) ||
        word(b+priv+14) != 32)
        return 0;
    return priv+48;
}

int tpm_protect(bool seal, const uint8_t auth[32], uint8_t key[32], ciel_sealed_key_t *blob)
{
    if (!present)
        return CIEL_ERR_UNSUPPORTED;
    packet_t packet;
    uint8_t *b = packet.bytes;
    unsigned parent = 0, object = 0;
    unsigned size = seal ? 0 : object_size(blob->bytes, sizeof(*blob));
    if (!seal && !size)
        return CIEL_ERR_INVALID;
    int result = primary(&packet, &parent);
    if (result)
        goto done;
    unsigned at = session(b, parent, NULL);
    if (seal) {
        put16(b+at, 68);
        put16(b+at+2, 32);
        memcpy(b+at+4, auth, 32);
        put16(b+at+36, 32);
        memcpy(b+at+38, key, 32);
        put16(b+at+70, 14);
        memcpy(b+at+72, sealed_template, sizeof(sealed_template));
        memset(b+at+84, 0, 8);
        int n = submit(&packet, at+92, CREATE);
        result = n < 0 ? n : CIEL_ERR_IO;
        if (n < 14 || value(b+10) > (unsigned)n-14)
            goto done;
        size = object_size(b+14, value(b+10));
        if (!size || size > sizeof(*blob))
            goto done;
        memset(blob, 0, sizeof(*blob));
        memcpy(blob->bytes, b+14, size);
        result = 0;
    } else {
        memcpy(b+at, blob->bytes, size);
        result = handle(&packet, at+size, LOAD, &object);
        if (result)
            goto done;
        at = session(b, object, auth);
        int n = submit(&packet, at, UNSEAL);
        result = n < 0 ? n : CIEL_ERR_IO;
        if (n >= 48 && value(b+10) == 34 && word(b+14) == 32) {
            memcpy(key, b+16, 32);
            result = 0;
        }
    }
done:
    release(&packet, object);
    release(&packet, parent);
    secret_clear(&packet, sizeof(packet));
    return result;
}
