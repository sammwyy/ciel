#include <ciel/api.h>

const char *ciel_strerror(int error)
{
    switch (error) {
    case 0: return "Success";
    case CIEL_ERR_INVALID: return "Invalid request";
    case CIEL_ERR_NOT_FOUND: return "File or directory not found";
    case CIEL_ERR_ACCESS: return "Access denied";
    case CIEL_ERR_NO_MEMORY: return "Out of memory";
    case CIEL_ERR_NO_SPACE: return "Disk full";
    case CIEL_ERR_READ_ONLY: return "Read-only file or volume";
    case CIEL_ERR_BUSY: return "Resource busy or changed";
    case CIEL_ERR_IO: return "Read or write failed";
    case CIEL_ERR_EXISTS: return "Name already exists";
    case CIEL_ERR_NOT_DIRECTORY: return "Not a directory";
    case CIEL_ERR_IS_DIRECTORY: return "Is a directory";
    case CIEL_ERR_NOT_EMPTY: return "Directory not empty";
    case CIEL_ERR_UNSUPPORTED: return "Operation not supported";
    case CIEL_ERR_NO_SYSCALL: return "Unknown system call";
    case CIEL_ERR_DEVICE_REMOVED: return "Device disconnected";
    case CIEL_ERR_BAD_DESCRIPTOR: return "Invalid descriptor";
    case CIEL_ERR_TIMEOUT: return "Operation timed out";
    case CIEL_ERR_CORRUPT: return "Damaged filesystem";
    case CIEL_ERR_NAME_TOO_LONG: return "Name too long";
    case CIEL_ERR_CROSS_DEVICE: return "Different volumes";
    case CIEL_ERR_LOOP: return "Directory or symbolic link cycle";
    case CIEL_ERR_NO_DESCRIPTORS: return "Too many open files";
    case CIEL_ERR_FORMAT: return "Invalid format";
    default: return "Unknown error";
    }
}
