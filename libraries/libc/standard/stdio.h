#pragma once
#include <stdarg.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __cplusplus
extern "C" {
#endif

#define EOF (-1)
#define BUFSIZ 1024
#define FILENAME_MAX 512
#define FOPEN_MAX 16
#define L_tmpnam 32
#define _IONBF 0
#define _IOLBF 1
#define _IOFBF 2
typedef struct __stream FILE;
typedef off_t fpos_t;

FILE *__ciel_stdin(void);
FILE *__ciel_stdout(void);
FILE *__ciel_stderr(void);
#define stdin  (__ciel_stdin())
#define stdout (__ciel_stdout())
#define stderr (__ciel_stderr())
FILE *fopen(const char *path, const char *mode);
FILE *freopen(const char *path, const char *mode, FILE *stream);
FILE *tmpfile(void);
char *tmpnam(char *name);
int setvbuf(FILE *stream, char *buf, int mode, size_t size);
void setbuf(FILE *stream, char *buffer);
void flockfile(FILE *stream);
int ftrylockfile(FILE *stream);
void funlockfile(FILE *stream);
int getc_unlocked(FILE *stream);
int putc_unlocked(int c, FILE *stream);
FILE *fdopen(int fd, const char *mode);
int fclose(FILE *stream);
int fileno(FILE *stream);
int fflush(FILE *stream);
int feof(FILE *stream);
int ferror(FILE *stream);
void clearerr(FILE *stream);
size_t fread(void *data, size_t size, size_t count, FILE *stream);
size_t fwrite(const void *data, size_t size, size_t count, FILE *stream);
int fgetc(FILE *stream);
int getc(FILE *stream);
int getchar(void);
int ungetc(int c, FILE *stream);
char *fgets(char *buf, int size, FILE *stream);
ssize_t getdelim(char **line, size_t *capacity, int delimiter, FILE *stream);
ssize_t getline(char **line, size_t *capacity, FILE *stream);
int fputc(int c, FILE *stream);
int putc(int c, FILE *stream);
int putchar(int c);
int fputs(const char *s, FILE *stream);
int puts(const char *s);
void perror(const char *prefix);
int fseeko(FILE *stream, off_t offset, int origin);
off_t ftello(FILE *stream);
int fseek(FILE *stream, long offset, int origin);
long ftell(FILE *stream);
int fgetpos(FILE *stream, fpos_t *pos);
int fsetpos(FILE *stream, const fpos_t *pos);
void rewind(FILE *stream);
int remove(const char *path);
int rename(const char *source, const char *dest);
int printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
int fprintf(FILE *stream, const char *format, ...) __attribute__((format(printf, 2, 3)));
int snprintf(char *buf, size_t size, const char *format, ...) __attribute__((format(printf, 3, 4)));
int sprintf(char *buf, const char *format, ...) __attribute__((format(printf, 2, 3)));
int vprintf(const char *format, va_list ap);
int sscanf(const char *s, const char *format, ...) __attribute__((format(scanf, 2, 3)));
int vsscanf(const char *s, const char *format, va_list ap);
int vfprintf(FILE *stream, const char *format, va_list ap);
int vsnprintf(char *buf, size_t size, const char *format, va_list ap);
int vsprintf(char *buf, const char *format, va_list ap);
#ifdef __cplusplus
}
#endif
