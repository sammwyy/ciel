#include "internal.h"
#include <ciel/fs/storage.h>
#include <ciel/preferences.h>

static int location(const regs_t *frame)
{
    char input[FS_PATH_MAX], path[FS_PATH_MAX];
    if ((frame->ecx && !copy_string(frame->ecx, input, sizeof(input))) ||
        !process_location(frame->ebx, frame->ecx ? input : NULL, path))
        return -1;
    size_t length = strlen(path) + 1;
    return length <= frame->esi && copy_to_user(frame->edx, path, length) ? 0 : -1;
}

static int fs_action(unsigned op, uintptr_t arg, uintptr_t other, unsigned capacity)
{
    char name[FS_PATH_MAX], path[FS_PATH_MAX], dest[FS_PATH_MAX];
    fs_node_t *node;
    if (op == CIEL_FS_GENERATION)
        return fs_generation() & INT32_MAX;
    if (!copy_string(arg, name, sizeof(name)) || !*name ||
        !process_location(CIEL_PATH_CWD, name, path))
        return -1;
    switch (op) {
    case CIEL_FS_SYMLINK:
        if (!copy_string(other, dest, sizeof(dest)))
            return CIEL_ERR_INVALID;
        return fs_public_error(fs_symlink(fs_root(), path, dest));
    case CIEL_FS_READLINK: {
        fs_result_t r = fs_walk(fs_root(), path, false, &node);
        if (r || (r = fs_readlink(node, dest)))
            return fs_public_error(r);
        unsigned n = strlen(dest);
        if (n >= capacity)
            return CIEL_ERR_NAME_TOO_LONG;
        return copy_to_user(other, dest, n + 1) ? (int)n : CIEL_ERR_INVALID;
    }
    case CIEL_FS_TOUCH: return fs_public_error(fs_touch(fs_root(), path, NULL));
    case CIEL_FS_MKDIRS: return fs_public_error(fs_mkdir_p(fs_root(), path, NULL));
    case CIEL_FS_REMOVE_TREE: return fs_public_error(fs_remove(fs_root(), path, true));
    case CIEL_FS_COPY:
    case CIEL_FS_MOVE:
        if (!copy_string(other, name, sizeof(name)) || !*name ||
            !process_location(CIEL_PATH_CWD, name, dest))
            return -1;
        return fs_public_error(op == CIEL_FS_COPY ? fs_copy(fs_root(), path, dest, true) :
                                                   fs_move(fs_root(), path, dest));
    case CIEL_FS_MODIFIED:
        return fs_walk(fs_root(), path, false, &node) ? -1 : (int)node->modified;
    case CIEL_FS_UNMOUNT:
        return CIEL_ERR_ACCESS; /* Legacy path-only API cannot establish disk authority. */
    default: return -1;
    }
}

static int stat_user_path(const regs_t *frame)
{
    char path[FS_PATH_MAX];
    uintptr_t output = frame->edx;
    if (!copy_user_path(frame->ebx, frame->ecx, path))
        return -1;
    fs_node_t *node;
    fs_result_t r = fs_walk(fs_root(), path, frame->eax != CIEL_SYS_LINK_INFO, &node);
    if (r)
        return fs_public_error(r);
    if (frame->eax != CIEL_SYS_STAT) {
        ciel_file_info_t info;
        process_node_info(node, &info);
        if (!copy_to_user(output, &info, sizeof(info)))
            return CIEL_ERR_INVALID;
        return node->type == FS_DIR ? CIEL_DIRENT_DIR :
               node->type == FS_SYMLINK ? CIEL_DIRENT_SYMLINK : CIEL_DIRENT_FILE;
    }
    ciel_dirent_t entry = {
        .type = node->type == FS_DIR ? CIEL_DIRENT_DIR : CIEL_DIRENT_FILE,
        .size = fs_size(node),
    };
    strlcpy(entry.name, node->name, sizeof(entry.name));
    return copy_to_user(output, &entry, sizeof(entry)) ? 1 : -1;
}

void sys_chdir(regs_t *frame)
{
    char path[FS_PATH_MAX];
    frame->eax = copy_user_name(frame->ebx, frame->ecx, path) ?
                 process_chdir(path) : -1;
}

void sys_location(regs_t *frame)
{
    frame->eax = location(frame);
}

void sys_fs_action(regs_t *frame)
{
    frame->eax = fs_action(frame->ebx, frame->ecx, frame->edx, frame->esi);
}

void sys_opendir(regs_t *frame)
{
    char path[FS_PATH_MAX];
    frame->eax = copy_user_path(frame->ebx, frame->ecx, path) ?
                 process_opendir(path, frame->eax == CIEL_SYS_WATCH) : CIEL_ERR_INVALID;
}

void sys_readdir(regs_t *frame)
{
    uint32_t *date = NULL;
    if (frame->eax == CIEL_SYS_READDIR_DATED) {
        if (!process_user_buffer(frame->edx, sizeof(*date), true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        date = (uint32_t *)frame->edx;
    }
    frame->eax = process_user_buffer(frame->ecx, sizeof(ciel_dirent_t), true) ?
        process_readdir(frame->ebx, (ciel_dirent_t *)frame->ecx, date) : -1;
}

void sys_stat(regs_t *frame)
{
    frame->eax = (uint32_t)stat_user_path(frame);
}

void sys_fstat(regs_t *frame)
{
    if (frame->eax == CIEL_SYS_FD_INFO) {
        ciel_file_info_t info = {0};
        int kind = process_fd_info(frame->ebx, &info);
        if (kind >= 0 && !copy_to_user(frame->ecx, &info, sizeof(info)))
            kind = CIEL_ERR_INVALID;
        frame->eax = kind;
        return;
    }
    uint64_t size;
    int kind = process_file_stat(frame->ebx, &size);
    if (kind >= 0 && !copy_to_user(frame->ecx, &size, sizeof(size)))
        kind = CIEL_ERR_INVALID;
    frame->eax = kind;
}

void sys_file_current(regs_t *frame)
{
    char path[FS_PATH_MAX];
    frame->eax = copy_user_path(frame->ebx, frame->ecx, path) ?
                 process_file_current(path, frame->edx) : CIEL_ERR_INVALID;
}

void sys_replace(regs_t *frame)
{
    char name[FS_PATH_MAX], path[FS_PATH_MAX];
    if (!copy_string(frame->ebx, name, sizeof(name)) || !*name ||
        !process_location(CIEL_PATH_CWD, name, path)) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    if (frame->eax == CIEL_SYS_PUBLISH) {
        frame->eax = process_publish(path, frame->ecx, frame->edx);
        return;
    }
    if (frame->esi > CIEL_ARENA_MAX || (frame->esi && !process_user_buffer(frame->edx, frame->esi, false))) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    frame->eax = process_replace(path, frame->ecx, (const void *)frame->edx, frame->esi);
}

void sys_file_transfer(regs_t *frame)
{
    char source[FS_PATH_MAX], destination[FS_PATH_MAX];
    if (!copy_user_path(frame->ebx, frame->ecx, source) ||
        !copy_user_path(frame->edx, frame->esi, destination)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)process_file_transfer(
        source, destination, frame->eax == CIEL_SYS_COPY);
}

void sys_seek(regs_t *frame)
{
    bool absolute = frame->eax == CIEL_SYS_SEEK;
    int64_t result = process_file_seek((int)frame->ebx,
        ((uint64_t)frame->edx << 32) | frame->ecx, absolute ? 0 : frame->esi);
    uint64_t pos = absolute && result < 0 ? -1 : result;
    frame->eax = (uint32_t)pos;
    frame->edx = pos >> 32;
}

void sys_file_mutation(regs_t *frame)
{
    char path[FS_PATH_MAX];
    if (!copy_user_path(frame->ebx, frame->ecx, path)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    if (frame->eax == CIEL_SYS_TOUCH_EXISTING) {
        fs_node_t *node;
        fs_result_t rc = fs_walk(fs_root(), path, true, &node);
        frame->eax = fs_public_error(rc ? rc : node->vnode.mount ? FS_ERR_UNSUPPORTED :
                                     fs_touch(fs_root(), path, NULL));
        return;
    }
    if (frame->eax == CIEL_SYS_RMDIR) {
        fs_node_t *node;
        fs_result_t rc = fs_walk(fs_root(), path, false, &node);
        frame->eax = fs_public_error(rc ? rc : node->type != FS_DIR ? FS_ERR_NOTDIR :
                                     fs_remove_node(node, false));
        return;
    }
    frame->eax = (uint32_t)(frame->eax == CIEL_SYS_MKDIR ?
                             process_file_mkdir(path) :
                             process_file_unlink(path));
}

void sys_open(regs_t *frame)
{
    char path[FS_PATH_MAX];
    if (!copy_user_path(frame->ebx, frame->ecx, path)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)process_file_open(path, frame->edx);
}

void sys_sync(regs_t *frame)
{
    frame->eax = fs_public_error(session_sync());
}

void sys_close(regs_t *frame)
{
    frame->eax = (uint32_t)process_file_close((int)frame->ebx);
}

void sys_transfer(regs_t *frame)
{
    frame->eax = process_transfer(frame);
}

void sys_file_range(regs_t *frame)
{
    frame->eax = process_file_range(frame);
}

void sys_file_lock(regs_t *frame)
{
    frame->eax = process_file_lock(frame);
}
