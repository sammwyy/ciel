#include "internal.h"

int *__errno_location(void)
{
    /* Both static code and DSOs address the same thread control block. */
    return (int *)&__tcb()[CIEL_TLS_ERRNO_WORD];
}

char *strerror(int error)
{
    switch (error) {
    case 0: return "Success";
    case EPERM: return "Operation not permitted";
    case ENOENT: return "No such file or directory";
    case ESRCH: return "No such process";
    case EINTR: return "Interrupted system call";
    case EIO: return "Input/output error";
    case E2BIG: return "Argument list too long";
    case EBADF: return "Bad file descriptor";
    case ECHILD: return "No child processes";
    case EAGAIN: return "Try again";
    case ENOMEM: return "Out of memory";
    case EACCES: return "Permission denied";
    case EFAULT: return "Bad address";
    case EBUSY: return "Resource busy";
    case EEXIST: return "File exists";
    case EXDEV: return "Cross-device link";
    case ENODEV: return "No such device";
    case ENOTDIR: return "Not a directory";
    case EISDIR: return "Is a directory";
    case EINVAL: return "Invalid argument";
    case EMFILE: return "Too many open files";
    case ENOTTY: return "Not a terminal";
    case ENOSPC: return "No space left on device";
    case ESPIPE: return "Illegal seek";
    case EROFS: return "Read-only file system";
    case EPIPE: return "Broken pipe";
    case ERANGE: return "Result out of range";
    case ENAMETOOLONG: return "File name too long";
    case ENOSYS: return "Function not implemented";
    case ENOTEMPTY: return "Directory not empty";
    case ELOOP: return "Too many symbolic links";
    case EOVERFLOW: return "Value too large";
    case ENOTSUP: return "Operation not supported";
    case ETIMEDOUT: return "Operation timed out";
    case ENOTSOCK: return "Not a socket";
    case EDESTADDRREQ: return "Destination address required";
    case EMSGSIZE: return "Message too long";
    case EPROTONOSUPPORT: return "Protocol not supported";
    case EAFNOSUPPORT: return "Address family not supported";
    case EADDRINUSE: return "Address already in use";
    case EADDRNOTAVAIL: return "Address not available";
    case ENETUNREACH: return "Network unreachable";
    case ECONNRESET: return "Connection reset";
    case EISCONN: return "Already connected";
    case ENOTCONN: return "Not connected";
    case ECONNREFUSED: return "Connection refused";
    case EALREADY: return "Connection already in progress";
    case EINPROGRESS: return "Operation in progress";
    case ENOPROTOOPT: return "Unknown protocol option";
    default: return "Unknown error";
    }
}

int __result(int result)
{
    if (result >= 0)
        return result;
    switch (result) {
    case CIEL_AGAIN: errno = EAGAIN; break;
    case CIEL_ERR_INTERRUPTED: errno = EINTR; break;
    case CIEL_BROKEN_PIPE: errno = EPIPE; break;
    case CIEL_ERR_NOT_FOUND: errno = ENOENT; break;
    case CIEL_ERR_ACCESS: errno = EACCES; break;
    case CIEL_ERR_NO_MEMORY: errno = ENOMEM; break;
    case CIEL_ERR_NO_SPACE: errno = ENOSPC; break;
    case CIEL_ERR_READ_ONLY: errno = EROFS; break;
    case CIEL_ERR_BUSY: errno = EBUSY; break;
    case CIEL_ERR_EXISTS: errno = EEXIST; break;
    case CIEL_ERR_NOT_DIRECTORY: errno = ENOTDIR; break;
    case CIEL_ERR_IS_DIRECTORY: errno = EISDIR; break;
    case CIEL_ERR_NOT_EMPTY: errno = ENOTEMPTY; break;
    case CIEL_ERR_UNSUPPORTED: errno = ENOTSUP; break;
    case CIEL_ERR_NO_SYSCALL: errno = ENOSYS; break;
    case CIEL_ERR_DEVICE_REMOVED: errno = ENODEV; break;
    case CIEL_ERR_BAD_DESCRIPTOR: errno = EBADF; break;
    case CIEL_ERR_TIMEOUT: errno = ETIMEDOUT; break;
    case CIEL_ERR_NAME_TOO_LONG: errno = ENAMETOOLONG; break;
    case CIEL_ERR_CROSS_DEVICE: errno = EXDEV; break;
    case CIEL_ERR_LOOP: errno = ELOOP; break;
    case CIEL_ERR_NO_DESCRIPTORS: errno = EMFILE; break;
    case CIEL_ERR_NOT_SOCKET: errno = ENOTSOCK; break;
    case CIEL_ERR_DESTINATION: errno = EDESTADDRREQ; break;
    case CIEL_ERR_MESSAGE_SIZE: errno = EMSGSIZE; break;
    case CIEL_ERR_ADDRESS_BUSY: errno = EADDRINUSE; break;
    case CIEL_ERR_ADDRESS: errno = EADDRNOTAVAIL; break;
    case CIEL_ERR_UNREACHABLE: errno = ENETUNREACH; break;
    case CIEL_ERR_RESET: errno = ECONNRESET; break;
    case CIEL_ERR_CONNECTED: errno = EISCONN; break;
    case CIEL_ERR_NOT_CONNECTED: errno = ENOTCONN; break;
    case CIEL_ERR_REFUSED: errno = ECONNREFUSED; break;
    case CIEL_ERR_ALREADY: errno = EALREADY; break;
    case CIEL_ERR_IN_PROGRESS: errno = EINPROGRESS; break;
    case CIEL_ERR_INVALID: errno = EINVAL; break;
    default: errno = EIO; break;
    }
    return -1;
}
