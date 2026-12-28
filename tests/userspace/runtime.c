#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pty.h>
#include <pthread.h>
#include <semaphore.h>
#include <setjmp.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#ifdef __linux__
#error The target cannot advertise the host ABI
#endif

static sem_t checked;

static void *record(void *arg)
{
    FILE *f = arg;
    int busy = ftrylockfile(f);
    sem_post(&checked);
    if (!busy) {
        funlockfile(f);
        return NULL;
    }
    return fputs("worker", f) ? NULL : f;
}

static int buffering(void)
{
    FILE *f = tmpfile();
    char storage[16], buf[16];
    if (!f || setvbuf(f, storage, _IOLBF, sizeof(storage)) || fputs("abc\ndef", f) ||
        pread(fileno(f), buf, sizeof(buf), 0) != 4 || memcmp(buf, "abc\n", 4) ||
        ftello(f) != 7 || fflush(NULL) || fseek(f, 0, SEEK_SET) || fgetc(f) != 'a' ||
        ftell(f) != 1 || ungetc('A', f) != 'A' || ftell(f) || fgetc(f) != 'A' ||
        fseek(f, 1, SEEK_CUR) || fgetc(f) != 'c' || fseek(f, 0, SEEK_END))
        return 55;
    pthread_t worker;
    void *result;
    flockfile(f);
    if (ftrylockfile(f) || sem_init(&checked, 0, 0) || pthread_create(&worker, NULL, record, f))
        return 56;
    funlockfile(f);
    if (sem_wait(&checked) || fputs("!", f))
        return 57;
    funlockfile(f);
    if (pthread_join(worker, &result) || result != f || fseek(f, 7, SEEK_SET) ||
        fread(buf, 1, 7, f) != 7 || memcmp(buf, "!worker", 7) || fclose(f))
        return 58;
    return 0;
}

static int files(void)
{
    char name[64], buf[64];
    struct stat st;
    if (snprintf(name, sizeof(name), "stdio-%d.tmp", getpid()) <= 0)
        return 1;
    FILE *f = fopen(name, "w+bx");
    if (!f || fprintf(f, "%08x %zu %.2f\n", 0xab, sizeof(buf), 1.25) != 17 ||
        fflush(f) || fstat(fileno(f), &st) || !S_ISREG(st.st_mode) ||
        st.st_size != 17 || ftell(f) != 17)
        return 2;
    if (open(name, O_WRONLY | O_CREAT | O_EXCL | O_TRUNC, 0600) != -1 || errno != EEXIST)
        return 3;
    rewind(f);
    if (!fgets(buf, sizeof(buf), f) || strcmp(buf, "000000ab 64 1.25\n") ||
        fgetc(f) != EOF || !feof(f) || ferror(f) || ungetc('!', f) != '!' ||
        feof(f) || fgetc(f) != '!' || fseek(f, -2, SEEK_END) || fgetc(f) != '5')
        return 4;
    char *data = malloc(3500);
    if (!data)
        return 5;
    memset(data, 123, 3500);
    if (fseek(f, 0, SEEK_CUR) || fwrite(data, 7, 500, f) != 500 || fclose(f))
        return 6;
    f = fopen(name, "a+");
    if (!f || fseek(f, 0, SEEK_SET) || fputs("!", f) || ftello(f) != 3517 ||
        fseeko(f, -3501, SEEK_CUR))
        return 7;
    memset(data, 0, 3500);
    if (fread(data, 7, 500, f) != 500 || data[0] != 123 || data[3499] != 123 ||
        fgetc(f) != '!' || fclose(f))
        return 8;
    free(data);
    if (stat(name, &st) || st.st_size != 3517 || !S_ISREG(st.st_mode))
        return 9;
    DIR *dir = opendir(".");
    int found = 0;
    if (!dir || fstat(dirfd(dir), &st) || !S_ISDIR(st.st_mode))
        return 10;
    for (struct dirent *e; (e = readdir(dir));)
        found |= !strcmp(name, e->d_name);
    if (closedir(dir) || !found || remove(name) || stat(name, &st) != -1 || errno != ENOENT)
        return 11;
    return 0;
}

static int conversions(void)
{
    int x, pos;
    unsigned hex;
    char word[5];
    if (sscanf("-20/0x2a test!", "%d/%i %4s%n", &x, &pos, word, &x) != 3 ||
        pos != 42 || x != 13 || strcmp(word, "test") ||
        sscanf("42:f00", "%*d:%x", &hex) != 1 || hex != 0xf00 ||
        setenv("VALUE", "one", 1) || setenv("VALUE", "two", 0) ||
        strcmp(getenv("VALUE"), "one") || unsetenv("VALUE") || getenv("VALUE"))
        return 60;
    char *end, buf[64];
    if (strtod("-125e-2x", &end) != -1.25 || *end != 'x' ||
        strtod("0x1.8p+4", &end) != 24 || *end ||
        strtod(".5e+", &end) != 0.5 || strcmp(end, "e+") ||
        strtod("xyz", &end) != 0 || *end != 'x')
        return 50;
    struct tm leap = {.tm_year = 100, .tm_mon = 2, .tm_mday = 0, .tm_hour = 23};
    time_t t = mktime(&leap);
    if (t != 951865200 || !gmtime_r(&t, &leap) ||
        !strftime(buf, sizeof(buf), "%a %F %T %Z", &leap) ||
        strcmp(buf, "Tue 2000-02-29 23:00:00 UTC"))
        return 51;
    FILE *f = tmpfile();
    if (!f || fputs("temp", f) || fseek(f, 0, SEEK_SET) ||
        fread(buf, 1, 4, f) != 4 || memcmp(buf, "temp", 4) || fclose(f))
        return 52;
    jmp_buf env;
    switch (setjmp(env)) {
    case 0: longjmp(env, 0);
    case 1: return 0;
    default: return 53;
    }
}

static void *drain(void *arg)
{
    int master = *(int *)arg;
    char c;
    return read(master, &c, 1) == 1 && c == '!' ? arg : NULL;
}

static int terminal(void)
{
    int master, slave;
    struct termios mode;
    struct winsize size = {.ws_row = 32, .ws_col = 90}, actual;
    if (openpty(&master, &slave, NULL, NULL, &size) || !isatty(slave) ||
        ioctl(slave, TIOCGWINSZ, &actual) || actual.ws_row != 32 || actual.ws_col != 90 ||
        tcgetattr(slave, &mode) || !(mode.c_lflag & ICANON))
        return 40;
    mode.c_lflag &= ~ECHO;
    struct pollfd watch[2] = {{master, POLLIN, 0}, {slave, POLLIN, 0}};
    char buf[16];
    if (tcsetattr(slave, TCSANOW, &mode) || write(master, "ab\b", 3) != 3 ||
        poll(watch, 2, 0) || write(master, "\n", 1) != 1 || poll(watch, 2, 0) != 1 ||
        !watch[1].revents || read(slave, buf, sizeof(buf)) != 2 || memcmp(buf, "a\n", 2))
        return 41;
    mode.c_lflag |= ECHONL;
    mode.c_iflag = ICRNL | ISTRIP;
    if (tcsetattr(slave, TCSANOW, &mode) || write(master, "old\025\341\r", 6) != 6 ||
        poll(watch, 2, 0) != 2 || read(slave, buf, sizeof(buf)) != 2 || memcmp(buf, "a\n", 2) ||
        read(master, buf, sizeof(buf)) != 1 || buf[0] != '\n')
        return 61;
    cfmakeraw(&mode);
    if (tcsetattr(slave, TCSANOW, &mode) || write(master, "\3\4\32", 3) != 3 ||
        read(slave, buf, sizeof(buf)) != 3 || memcmp(buf, "\3\4\32", 3) ||
        write(master, "x", 1) != 1 || tcflush(slave, TCIFLUSH) || poll(watch, 2, 0))
        return 42;
    mode.c_cc[VMIN] = 0;
    if (tcsetattr(slave, TCSANOW, &mode) || read(slave, buf, 1) != 0)
        return 43;
    mode.c_cc[VTIME] = 1;
    struct timespec before, after;
    if (tcsetattr(slave, TCSANOW, &mode) || clock_gettime(CLOCK_MONOTONIC, &before) ||
        read(slave, buf, 1) != 0 || clock_gettime(CLOCK_MONOTONIC, &after) ||
        (after.tv_sec - before.tv_sec) * 1000000000LL + after.tv_nsec - before.tv_nsec < 90000000)
        return 44;
    mode.c_cc[VMIN] = 3;
    mode.c_cc[VTIME] = 0;
    if (tcsetattr(slave, TCSANOW, &mode) || write(master, "ab", 2) != 2 ||
        poll(watch, 2, 0) || write(master, "c", 1) != 1 || poll(watch, 2, 0) != 1 ||
        read(slave, buf, sizeof(buf)) != 3 || memcmp(buf, "abc", 3))
        return 45;
    pthread_t worker;
    void *result;
    mode.c_cc[VTIME] = 1;
    if (write(master, "x", 1) != 1 || write(slave, "!", 1) != 1 ||
        pthread_create(&worker, NULL, drain, &master) || tcsetattr(slave, TCSAFLUSH, &mode) ||
        pthread_join(worker, &result) || result != &master || poll(watch, 2, 0) ||
        tcgetattr(slave, &mode) || mode.c_cc[VMIN] != 3 || mode.c_cc[VTIME] != 1 ||
        write(master, "hi", 2) != 2 || read(slave, buf, 3) != 2 || memcmp(buf, "hi", 2))
        return 46;
    if (write(slave, "out", 3) != 3 || tcflush(slave, TCOFLUSH) ||
        tcdrain(slave) || poll(watch, 2, 0))
        return 47;
    return close(slave) || close(master);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "child")) {
        FILE *f = fopen("/tmp/exit-buffer", "w");
        return f && !fputs("exit", f) ? 23 : 24;
    }
    const char *home = getenv("HOME");
    char cwd[PATH_MAX];
    if (!home || chdir(home) || !getcwd(cwd, sizeof(cwd)) || strcmp(cwd, home))
        return 12;
    int status = files();
    if (!status)
        status = terminal();
    if (!status)
        status = buffering();
    if (!status)
        status = conversions();
    if (status)
        return status;
    int pipefd[2];
    struct stat st;
    if (pipe(pipefd) || fstat(pipefd[0], &st) || !S_ISFIFO(st.st_mode))
        return 13;
    char empty;
    if (fcntl(pipefd[1], F_GETFL) != O_WRONLY || fcntl(pipefd[0], F_SETFL, O_NONBLOCK) ||
        read(pipefd[0], &empty, 1) != -1 || errno != EAGAIN || fcntl(pipefd[0], F_SETFL, 0))
        return 54;
    int fd = dup(pipefd[1]);
    char ch;
    if (fd < 0 || close(pipefd[1]) || write(fd, "Y", 1) != 1 || close(fd) ||
        read(pipefd[0], &ch, 1) != 1 || ch != 'Y' || read(pipefd[0], &ch, 1) != 0 ||
        lseek(pipefd[0], 0, SEEK_CUR) != -1 || errno != ESPIPE ||
        close(pipefd[0]) || read(pipefd[0], &ch, 1) != -1 || errno != EBADF ||
        fstat(pipefd[0], &st) != -1 || errno != EBADF || dup(pipefd[0]) != -1 || errno != EBADF)
        return 14;
    char *end, buf[5];
    if (strtol(" -0x2az", &end, 0) != -42 || *end != 'z' ||
        strtoul("4294967296", NULL, 10) != ULONG_MAX || errno != ERANGE ||
        snprintf(buf, sizeof(buf), "%lld", 12345678901LL) != 11 || strcmp(buf, "1234"))
        return 15;
    struct timespec a, b;
    if (clock_gettime(CLOCK_MONOTONIC, &a) || nanosleep(&(struct timespec){0, 2000000}, NULL) ||
        clock_gettime(CLOCK_MONOTONIC, &b) ||
        (b.tv_sec - a.tv_sec) * 1000000000LL + b.tv_nsec - a.tv_nsec < 2000000)
        return 16;
    pid_t child;
    char *args[] = {"/tests/runtime.elf", "child", NULL};
    if (posix_spawn(&child, args[0], NULL, NULL, args, NULL) ||
        waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 23 ||
        waitpid(child, NULL, WNOHANG) != -1 || errno != ECHILD)
        return 17;
    fd = open("/tmp/exit-buffer", O_RDONLY);
    if (fd < 0 || read(fd, buf, 4) != 4 || memcmp(buf, "exit", 4) ||
        close(fd) || unlink("/tmp/exit-buffer"))
        return 59;
    mbstate_t state = {0};
    wchar_t wc, wide[6];
    const char utf8[] = "A\xc3\xb1\xe7\x95\x8c\xf0\x9f\x8c\x8d";
    const wchar_t *p = wide;
    char encoded[sizeof(utf8)];
    if (mbrtowc(&wc, utf8 + 6, 2, &state) != (size_t)-2 || mbsinit(&state) ||
        mbrtowc(&wc, utf8 + 8, 2, &state) != 2 || wc != 0x1f30d || !mbsinit(&state) ||
        mbrtowc(&wc, "\xed\xa0", 2, NULL) != (size_t)-1 || errno != EILSEQ ||
        mbstowcs(wide, utf8, 6) != 4 || wcswidth(wide, 5) != 6 ||
        wcsrtombs(encoded, &p, 8, NULL) != 6 || p != wide + 3 ||
        wcsrtombs(encoded + 6, &p, 5, NULL) != 4 || p || strcmp(encoded, utf8))
        return 62;
    return puts("standard runtime OK") == EOF;
}
