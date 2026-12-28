#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <ciel/api.h>

static const char path[] = "/tmp/records";

static int contender(int fd)
{
    struct flock lock = {.l_type = F_WRLCK, .l_start = 12, .l_len = 1};
    if (fcntl(fd, F_GETLK, &lock) || lock.l_type != F_RDLCK || lock.l_start != 12 ||
        lock.l_len != 4 || lock.l_pid <= 0 || lock.l_pid == getpid())
        return 11;
    if (fcntl(fd, F_SETLK, &lock))
        return 12;
    lock.l_type = F_WRLCK;
    if (!fcntl(fd, F_SETLK, &lock) || errno != EAGAIN)
        return 13;
    lock.l_start = 8;
    if (fcntl(fd, F_SETLK, &lock) || write(1, "!", 1) != 1)
        return 14;
    lock.l_start = 12;
    return fcntl(fd, F_SETLKW, &lock) ? 15 : 25;
}

int main(int argc, char **argv)
{
    int fd = open(path, argc == 1 ? O_RDWR | O_CREAT | O_TRUNC | O_APPEND : O_RDWR, 0600);
    if (fd < 0)
        return 1;
    if (argc > 1)
        return contender(fd);
    int alias = dup(fd), pipefd[2], status;
    char bytes[10];
    struct stat opened, target, link, parent;
    if (fstat(fd, &opened) || !opened.st_ino || symlink(path, "/tmp/alias") ||
        stat("/tmp/alias", &target) || lstat("/tmp/alias", &link) || !S_ISLNK(link.st_mode) ||
        target.st_dev != opened.st_dev || target.st_ino != opened.st_ino ||
        link.st_ino == opened.st_ino || stat("/tmp", &parent) || !S_ISDIR(parent.st_mode) ||
        parent.st_ino == opened.st_ino || unlink("/tmp/alias"))
        return 7;
    if (alias < 0 || write(fd, "abcdef", 6) != 6 || pwrite(alias, "xy", 2, 1) != 2 ||
        ftruncate(fd, 4) || ftruncate(fd, 9) || fdatasync(fd) ||
        pread(fd, bytes, sizeof(bytes), 0) != 9 || memcmp(bytes, "axyd\0\0\0\0\0", 9) ||
        lseek(alias, 0, SEEK_CUR) != 6 || pread(fd, bytes, 1, -1) != -1 || errno != EINVAL)
        return 2;
    struct flock lock = {.l_type = F_RDLCK, .l_len = 16};
    if (fcntl(fd, F_SETLK, &lock))
        return 3;
    lock = (struct flock){.l_type = F_UNLCK, .l_start = 12, .l_len = -4};
    if (fcntl(alias, F_SETLK, &lock) || pipe(pipefd))
        return 4;
    ciel_spawn_io_t io = {{-1, pipefd[1], 2}, -1};
    const char *args[] = {argv[0], "contender"};
    int pid = ciel_spawn_io("/tests/ranges.elf", 2, args, &io);
    if (pid < 1 || close(pipefd[1]) || read(pipefd[0], bytes, 1) != 1 || bytes[0] != '!' ||
        close(alias) || waitpid(pid, &status, 0) != pid || WEXITSTATUS(status) != 25)
        return 5;
    lock = (struct flock){.l_type = F_WRLCK};
    if (fcntl(fd, F_SETLK, &lock) || unlink(path) || fstat(fd, &target) ||
        target.st_nlink || target.st_ino != opened.st_ino || target.st_size != 9 || close(fd))
        return 6;
    return 0;
}
