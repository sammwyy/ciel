#include <stdint.h>
#include <stdio.h>

#define NANOPRINTF_IMPLEMENTATION
#define NANOPRINTF_VISIBILITY_STATIC
#define NANOPRINTF_USE_FIELD_WIDTH_FORMAT_SPECIFIERS 1
#define NANOPRINTF_USE_PRECISION_FORMAT_SPECIFIERS 1
#define NANOPRINTF_USE_FLOAT_FORMAT_SPECIFIERS 1
#define NANOPRINTF_USE_LARGE_FORMAT_SPECIFIERS 1
#define NANOPRINTF_USE_SMALL_FORMAT_SPECIFIERS 1
#define NANOPRINTF_USE_BINARY_FORMAT_SPECIFIERS 0
#define NANOPRINTF_USE_WRITEBACK_FORMAT_SPECIFIERS 0
#define NANOPRINTF_USE_ALT_FORM_FLAG 1
#include <nanoprintf.h>

typedef struct {
    FILE *stream;
    char data[256];
    size_t count;
    int failed;
} output_t;

static void flush(output_t *out)
{
    if (!out->failed && out->count &&
        fwrite(out->data, 1, out->count, out->stream) != out->count)
        out->failed = 1;
    out->count = 0;
}

static void emit(int ch, void *context)
{
    output_t *out = context;
    out->data[out->count++] = ch;
    if (out->count == sizeof(out->data))
        flush(out);
}

int vfprintf(FILE *stream, const char *format, va_list ap)
{
    output_t out = {.stream = stream};
    flockfile(stream);
    int n = npf_vpprintf(emit, &out, format, ap);
    flush(&out);
    funlockfile(stream);
    return out.failed ? -1 : n;
}

int vprintf(const char *format, va_list ap)
{
    return vfprintf(stdout, format, ap);
}

int vsnprintf(char *buf, size_t size, const char *format, va_list ap)
{
    return npf_vsnprintf(buf, size, format, ap);
}

int vsprintf(char *buf, const char *format, va_list ap)
{
    return vsnprintf(buf, SIZE_MAX, format, ap);
}

int fprintf(FILE *stream, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int n = vfprintf(stream, format, ap);
    va_end(ap);
    return n;
}

int printf(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int n = vprintf(format, ap);
    va_end(ap);
    return n;
}

int snprintf(char *buf, size_t size, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(buf, size, format, ap);
    va_end(ap);
    return n;
}

int sprintf(char *buf, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int n = vsprintf(buf, format, ap);
    va_end(ap);
    return n;
}
