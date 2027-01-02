#include <ciel/string.h>

size_t strlen(const char *s)
{
    size_t length = 0;
    while (s[length])
        length++;
    return length;
}

char *strchr(const char *s, int c)
{
    while (*s && *s != (char)c)
        s++;
    return *s == (char)c ? (char *)s : NULL;
}

char *strstr(const char *s, const char *needle)
{
    size_t n = strlen(needle);
    if (!n)
        return (char *)s;
    for (; *s; s++)
        if (!strncmp(s, needle, n))
            return (char *)s;
    return NULL;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) {
        a++;
        b++;
        n--;
    }
    return n ? (unsigned char)*a - (unsigned char)*b : 0;
}

#ifdef __i386__
static signed char sse2_state;

static inline int has_sse2(void)
{
    signed char state = sse2_state;
    if (state)
        return state > 0;
    uint32_t e1, e2;
    __asm__ volatile(
        "pushfl\n\t"
        "popl %0\n\t"
        "movl %0, %1\n\t"
        "xorl $0x00200000, %0\n\t"
        "pushl %0\n\t"
        "popfl\n\t"
        "pushfl\n\t"
        "popl %0\n\t"
        "pushl %1\n\t"
        "popfl\n\t"
        : "=&r"(e1), "=&r"(e2)
        :
        : "cc");
    if (((e1 ^ e2) & 0x00200000u) == 0) {
        sse2_state = -1;
        return 0;
    }
    uint32_t eax = 1, edx = 0;
    __asm__ volatile(
        "pushl %%ebx\n\t"
        "cpuid\n\t"
        "popl %%ebx\n\t"
        : "+a"(eax), "=d"(edx)
        :
        : "ecx");
    const uint32_t need = (1u << 24) | (1u << 25) | (1u << 26);
    int ok = (edx & need) == need;
    sse2_state = ok ? 1 : -1;
    return ok;
}
#endif

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *left = a, *right = b;
    while (n >= 4 && *(const uint32_t *)left == *(const uint32_t *)right) {
        left += 4;
        right += 4;
        n -= 4;
    }
    for (size_t i = 0; i < n; i++)
        if (left[i] != right[i])
            return (int)left[i] - (int)right[i];
    return 0;
}

void *memcpy(void *dst, const void *src, size_t n)
{
#ifdef __i386__
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (n >= 256 && has_sse2()) {
        size_t head = (16u - ((uintptr_t)d & 15u)) & 15u;
        if (head) {
            size_t rem = head;
            __asm__ volatile("cld; rep movsb"
                             : "+D"(d), "+S"(s), "+c"(rem)
                             :
                             : "memory");
            n -= head;
        }
        size_t blocks = n >> 6;
        if (blocks) {
            __asm__ volatile(
                "1:\n\t"
                "movdqu   (%1), %%xmm0\n\t"
                "movdqu 16(%1), %%xmm1\n\t"
                "movdqu 32(%1), %%xmm2\n\t"
                "movdqu 48(%1), %%xmm3\n\t"
                "movdqa %%xmm0,   (%0)\n\t"
                "movdqa %%xmm1, 16(%0)\n\t"
                "movdqa %%xmm2, 32(%0)\n\t"
                "movdqa %%xmm3, 48(%0)\n\t"
                "addl $64, %1\n\t"
                "addl $64, %0\n\t"
                "decl %2\n\t"
                "jnz 1b\n\t"
                : "+r"(d), "+r"(s), "+r"(blocks)
                :
                : "memory", "cc");
            n &= 63u;
        }
    }
    size_t dwords = n >> 2;
    size_t tail = n & 3u;
    if (dwords)
        __asm__ volatile("cld; rep movsl"
                         : "+D"(d), "+S"(s), "+c"(dwords)
                         :
                         : "memory");
    if (tail)
        __asm__ volatile("cld; rep movsb"
                         : "+D"(d), "+S"(s), "+c"(tail)
                         :
                         : "memory");
    return dst;
#else
    unsigned char *d = dst;
    const unsigned char *s = src;
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
    return dst;
#endif
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d == s || !n)
        return dst;
    if (d < s || (uintptr_t)(d - s) >= n)
        return memcpy(dst, src, n);
    d += n;
    s += n;
    while (n >= 4) {
        d -= 4;
        s -= 4;
        *(uint32_t *)d = *(const uint32_t *)s;
        n -= 4;
    }
    while (n--)
        *--d = *--s;
    return dst;
}

void *memset(void *dst, int value, size_t n)
{
#ifdef __i386__
    unsigned char *d = dst;
    uint32_t fill = (uint32_t)(unsigned char)value * 0x01010101u;
    if (n >= 256 && has_sse2()) {
        size_t head = (16u - ((uintptr_t)d & 15u)) & 15u;
        if (head) {
            size_t rem = head;
            __asm__ volatile("cld; rep stosb"
                             : "+D"(d), "+c"(rem)
                             : "a"(fill)
                             : "memory");
            n -= head;
        }
        size_t blocks = n >> 6;
        if (blocks) {
            __asm__ volatile(
                "movd %2, %%xmm0\n\t"
                "pshufd $0, %%xmm0, %%xmm0\n\t"
                "1:\n\t"
                "movdqa %%xmm0,   (%0)\n\t"
                "movdqa %%xmm0, 16(%0)\n\t"
                "movdqa %%xmm0, 32(%0)\n\t"
                "movdqa %%xmm0, 48(%0)\n\t"
                "addl $64, %0\n\t"
                "decl %1\n\t"
                "jnz 1b\n\t"
                : "+r"(d), "+r"(blocks)
                : "r"(fill)
                : "memory", "cc");
            n &= 63u;
        }
    }
    size_t dwords = n >> 2;
    size_t tail = n & 3u;
    if (dwords)
        __asm__ volatile("cld; rep stosl"
                         : "+D"(d), "+c"(dwords)
                         : "a"(fill)
                         : "memory");
    if (tail)
        __asm__ volatile("cld; rep stosb"
                         : "+D"(d), "+c"(tail)
                         : "a"(fill)
                         : "memory");
    return dst;
#else
    unsigned char *d = dst;
    for (size_t i = 0; i < n; i++)
        d[i] = (unsigned char)value;
    return dst;
#endif
}

size_t strlcpy(char *dst, const char *src, size_t size)
{
    size_t length = strlen(src);
    if (size) {
        size_t copy = length < size ? length : size - 1;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return length;
}

extern __typeof__(strlcpy) ciel_strlcpy __attribute__((alias("strlcpy")));

void ciel_u32(char out[11], uint32_t value)
{
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = '0' + value % 10;
        value /= 10;
    } while (value);
    for (unsigned i = 0; i < count; i++)
        out[i] = digits[count - i - 1];
    out[count] = '\0';
}
