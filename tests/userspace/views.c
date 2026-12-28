#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { PAGE = 4096, SIZE = 16 * 1024 * 1024, RW = PROT_READ | PROT_WRITE };

int main(int argc, char **argv)
{
    const char *name = "/channel";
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
    return 0;
}
