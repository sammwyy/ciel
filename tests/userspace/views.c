#include <ciel/api.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { PAGE = 4096, SIZE = 16 * 1024 * 1024, RW = PROT_READ | PROT_WRITE };

static int mapped_file(void)
{
    int fd = open("/tmp/cache", O_CREAT | O_RDWR | O_EXCL, 0600);
    if (fd < 0 || ftruncate(fd, 2 * PAGE + 7))
        return 31;
    int ro = open("/tmp/cache", O_RDONLY);
    char *a = mmap(NULL, 3 * PAGE, RW, MAP_SHARED, fd, 0);
    char *b = mmap(NULL, PAGE, PROT_READ, MAP_SHARED, ro, PAGE);
    if (a == MAP_FAILED || b == MAP_FAILED || *b || mprotect(b, PAGE, RW) != -1 ||
        mmap(NULL, PAGE, RW, MAP_SHARED, ro, 0) != MAP_FAILED || errno != EACCES)
        return 32;
    memcpy(a + PAGE - 2, "abcde", 5);
    char buf[5];
    if (memcmp(b, "cde", 3) || pread(ro, buf, 5, PAGE - 2) != 5 || memcmp(buf, "abcde", 5) ||
        pwrite(fd, "XYZ", 3, PAGE - 1) != 3 || memcmp(b, "YZe", 3) ||
        msync(a + 1, PAGE, MS_SYNC) != -1 || errno != EINVAL ||
        msync(a, PAGE, MS_SYNC | MS_ASYNC) != -1 || errno != EINVAL ||
        msync(a, 2 * PAGE, MS_SYNC | MS_INVALIDATE) || memcmp(b, "YZe", 3))
        return 33;
    a[2 * PAGE + 6] = '!';
    a[2 * PAGE + 7] = 'x';
    struct stat st;
    if (fsync(fd) || fstat(fd, &st) || st.st_size != 2 * PAGE + 7 ||
        ftruncate(fd, 3 * PAGE) || a[2 * PAGE + 7] || ftruncate(fd, PAGE) ||
        ftruncate(fd, 3 * PAGE) || b[0] || a[2 * PAGE + 6])
        return 34;
    a[PAGE] = 'Z';
    if (munmap(a + PAGE, PAGE) || b[0] != 'Z' || munmap(b, PAGE) ||
        munmap(a, 3 * PAGE) || pread(ro, buf, 1, PAGE) != 1 || buf[0] != 'Z' ||
        close(fd) || close(ro) || unlink("/tmp/cache"))
        return 35;
    return 0;
}

static int pressure(void)
{
    ciel_system_info_t sys;
    if (ciel_sysinfo(&sys) || sys.memory_total_kib > 4096)
        return 0;
    int fd = open("/tmp/cold", O_CREAT | O_RDWR | O_EXCL, 0600);
    if (fd < 0 || ftruncate(fd, 16 * PAGE))
        return 41;
    char *data = mmap(NULL, 16 * PAGE, RW, MAP_SHARED, fd, 0);
    char *private = mmap(NULL, 16 * PAGE, RW, MAP_PRIVATE, fd, 0);
    volatile char *load = mmap(NULL, SIZE, RW, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (data == MAP_FAILED || private == MAP_FAILED || load == MAP_FAILED)
        return 42;
    ciel_memory_info_t before, after;
    if (ciel_process_memory(ciel_getpid(), &before))
        return 43;
    for (unsigned i = 0; i < 16; i++) {
        data[i * PAGE] = i + 1;
        if (private[i * PAGE] != i + 1)
            return 48;
    }
    if (ciel_process_memory(ciel_getpid(), &after) || after.shared_kib < before.shared_kib + 128)
        return 49;
    private[0] = 99;
    if (ciel_process_memory(ciel_getpid(), &before) || before.shared_kib + 4 != after.shared_kib ||
        data[0] != 1 || pread(fd, private + PAGE, 1, 0) != 1 || data[PAGE] != 2)
        return 50;
    private[PAGE] = 2;
    for (unsigned n = 0; n < SIZE; n += PAGE) {
        if (ciel_sysinfo(&sys))
            return 44;
        if (sys.memory_free_kib < 320)
            break;
        load[n] = 1;
    }
    if (ciel_process_memory(ciel_getpid(), &before))
        return 43;
    for (unsigned i = 0; i < 160; i++) {
        usleep(1000);
        if (ciel_process_memory(ciel_getpid(), &after))
            return 45;
        if (after.shared_kib + 16 <= before.shared_kib)
            break;
    }
    if (munmap((void *)load, SIZE) || after.shared_kib + 16 > before.shared_kib)
        return 46;
    for (unsigned i = 0; i < 16; i++)
        if (data[i * PAGE] != i + 1 || private[i * PAGE] != (i ? i + 1 : 99))
            return 47;
    return munmap(private, 16 * PAGE) || munmap(data, 16 * PAGE) || close(fd) || unlink("/tmp/cold");
}

int main(int argc, char **argv)
{
    const char *name = "/channel";
    char *anon = mmap(NULL, 2 * PAGE, RW, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (anon == MAP_FAILED)
        return 71;
    *anon = 'a';
    if (mprotect(anon, PAGE, PROT_NONE) || ciel_write(1, anon, 1) >= 0 ||
        mprotect(anon, PAGE, PROT_READ) || *anon != 'a' ||
        mprotect(anon + 1, PAGE, RW) != -1 || mprotect(anon, PAGE, RW) ||
        munmap(anon, 2 * PAGE))
        return 72;
    ciel_budget_t budget;
    if (argc > 1 && !strcmp(argv[1], "exhaust")) {
        if (ciel_memory_budget(0, 0, &budget) || budget.graphics_limit_kib != 64 ||
            ciel_memory_budget(0, 68, NULL) >= 0 ||
            ciel_memory_budget(budget.used_kib + 32, 0, NULL))
            return 59;
        volatile char *p = mmap(NULL, 16 * PAGE, RW, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED)
            return 60;
        for (unsigned i = 0; i < 16; i++)
            p[i * PAGE] = 1;
        return 61;
    }
    if (argc > 1 && !strcmp(argv[1], "invalidate")) {
        int fd = open("/tmp/status", O_RDWR);
        int *status = mmap(NULL, PAGE, RW, MAP_SHARED, fd, 0);
        if (status == MAP_FAILED || *status != 7)
            return 51;
        usleep(20000);
        if (msync(status, PAGE, MS_SYNC | MS_INVALIDATE))
            return 52;
        return 23;
    }
    if (argc > 1) {
        int fd = shm_open(name, O_RDWR, 0);
        char *data = mmap(NULL, PAGE, RW, MAP_SHARED, fd, SIZE - PAGE);
        if (data == MAP_FAILED || close(fd) || strcmp(data, "hello") || shm_unlink(name))
            return 11;
        strcpy(data, "world");
        return 22;
    }
    int fd = open("/tmp/view", O_CREAT | O_RDWR | O_EXCL, 0600);
    if (fd < 0 || pwrite(fd, "tail", 4, 3 * PAGE) != 4)
        return 1;
    char *guard = mmap(NULL, PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    char *copy = mmap(NULL, PAGE, RW, MAP_PRIVATE | MAP_POPULATE, fd, 3 * PAGE);
    if (guard == MAP_FAILED || write(fd, guard, 1) != -1 || munmap(guard, PAGE) ||
        copy == MAP_FAILED || strcmp(copy, "tail") ||
        mmap(NULL, PAGE, PROT_READ, MAP_PRIVATE, fd, 1) != MAP_FAILED || errno != EINVAL)
        return 7;
    copy[0] = 'f';
    if (munmap(copy, PAGE))
        return 8;
    char *v = mmap(NULL, 3 * PAGE, RW, MAP_PRIVATE, fd, PAGE);
    if (v == MAP_FAILED || munmap(v + PAGE, PAGE) || close(fd) || unlink("/tmp/view"))
        return 2;
    v[0] = 'x';
    if (strcmp(v + 2 * PAGE, "tail") || v[0] != 'x' || munmap(v, PAGE) ||
        munmap(v + 2 * PAGE, PAGE))
        return 3;
    fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    struct stat st;
    if (fd < 0 || ftruncate(fd, SIZE) || fstat(fd, &st) || st.st_size != SIZE ||
        shm_open(name, O_CREAT | O_EXCL, 0600) >= 0 || errno != EEXIST)
        return 4;
    v = mmap(NULL, SIZE, RW, MAP_SHARED, fd, 0);
    int ro = shm_open(name, O_RDONLY, 0);
    int duplicate = dup(ro);
    if (duplicate < 0 || close(ro))
        return 9;
    char *alias = mmap(NULL, PAGE, PROT_READ, MAP_SHARED, duplicate, SIZE - PAGE);
    if (v == MAP_FAILED || alias == MAP_FAILED || v[0] || *alias ||
        mmap(NULL, PAGE, RW, MAP_SHARED, duplicate, 0) != MAP_FAILED || errno != EACCES ||
        ftruncate(fd, 0) != -1 || errno != EBUSY || close(fd) || close(duplicate))
        return 5;
    strcpy(v + SIZE - PAGE, "hello");
    char *args[] = {argv[0], "child", NULL};
    pid_t pid;
    int status;
    if (posix_spawn(&pid, "/tests/views.elf", NULL, NULL, args, NULL) ||
        waitpid(pid, &status, 0) != pid || WEXITSTATUS(status) != 22 ||
        strcmp(alias, "world") || shm_open(name, O_RDONLY, 0) >= 0 || errno != ENOENT ||
        munmap(v, SIZE) || munmap(alias, PAGE))
        return 6;
    int result = mapped_file();
    if (result)
        return result;
    fd = open("/tmp/status", O_CREAT | O_RDWR | O_EXCL, 0600);
    if (fd < 0 || ftruncate(fd, PAGE))
        return 53;
    int *out = mmap(NULL, PAGE, RW, MAP_SHARED, fd, 0);
    if (out == MAP_FAILED)
        return 54;
    *out = 7;
    args[1] = "invalidate";
    if (posix_spawn(&pid, "/tests/views.elf", NULL, NULL, args, NULL) ||
        ciel_wait(pid, out) != pid || *out != 23 || munmap(out, PAGE) ||
        close(fd) || unlink("/tmp/status"))
        return 55;
    result = pressure();
    if (result)
        return result;
    int flags = MAP_PRIVATE | MAP_ANON | MAP_POPULATE;
    if (ciel_mapping_limit(0) < 64 || ciel_mapping_limit(64) != 64 ||
        ciel_mapping_limit(68) >= 0 || ciel_mapping_limit(33) >= 0)
        return 56;
    if (mmap(NULL, 17 * PAGE, RW, flags, -1, 0) != MAP_FAILED || errno != ENOMEM)
        return 57;
    if (ciel_memory_budget(0, 64, &budget) || ciel_memory_budget(4, 32, NULL) >= 0)
        return 62;
    args[1] = "exhaust";
    if (posix_spawn(&pid, "/tests/views.elf", NULL, NULL, args, NULL) ||
        ciel_wait(pid, &status) != pid || status != 142)
        return 63;
    /* Failed eager growth must roll back both frames and new page tables. */
    char *arena = ciel_resize_arena(PAGE);
    if (!arena || ciel_memory_budget(0, 0, &budget))
        return 64;
    *arena = 73;
    unsigned cap = budget.used_kib + 48;
    if (ciel_memory_budget(cap, 0, NULL) || ciel_resize_arena(16 * PAGE) || *arena != 73 ||
        ciel_memory_budget(cap + 4, 0, NULL) >= 0)
        return 65;
    ciel_resize_arena(0);
    if (mmap(NULL, 16 * PAGE, RW, flags, -1, 0) != MAP_FAILED ||
        ciel_memory_budget(0, 0, &budget) || budget.used_kib + 52 != cap)
        return 66;
    v = mmap(NULL, 8 * PAGE, RW, flags, -1, 0);
    if (v == MAP_FAILED || ciel_mapping_limit(4) >= 0 || munmap(v, 8 * PAGE))
        return 58;
    return 0;
}
