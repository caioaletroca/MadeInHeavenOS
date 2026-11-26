#include "internal.h"
#include <driver/clock.h>
#include <mihos/ioctl.h>
#include <mihos/fcntl.h>
#include <mihos/stat.h>
#include <mihos/errno.h>
#include <fs/pipe.h>
#include <cleanup.h>

// ---- Calls on open files: open, read, write, seek, close, dup, ioctl, truncate ----

// Bytes moved per copy; bounds the kernel stack buffer
#define SYSCALL_CHUNK_SIZE 256
#define IOCTL_ARG_MAX 256

/**
 * The file open at the calling process's descriptor fd, with a reference of the caller's own
 * (another thread may close fd meanwhile): hold it in a release_with(file_put_ref) variable.
 *
 * @param fd The descriptor, as the user passed it.
 * @return The file, or NULL when fd is not open.
 */
file_t *sys_file(unsigned long fd)
{
    if (fd >= PROCESS_MAX_FILES)
        return NULL;
    return process_fd_get(scheduler_current()->process, (int)fd);
}

/**
 * write(fd, buffer, size): writes data to the given file descriptor from the specified buffer.
 */
long sys_write(unsigned long fd, uintptr_t buffer, size_t size)
{
    char chunk[SYSCALL_CHUNK_SIZE];
    size_t done = 0;

    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL || !(file->flags & FILE_WRITE) || file->ops->write == NULL)
        return -EBADF;

    while (done < size)
    {
        size_t length = size - done;

        if (length > SYSCALL_CHUNK_SIZE)
            length = SYSCALL_CHUNK_SIZE;

        // A fault after some output reports what was written, like Linux
        if (address_space_read(syscall_space(), buffer + done, chunk, length) != 0)
            return done > 0 ? (long)done : -EFAULT;

        long status = file->ops->write(file, chunk, length);
        if (status < 0)
        {
            return done > 0 ? (long)done : status;
        }

        done += (size_t)status;
        if ((size_t)status < length)
            break;
    }

    return (long)done;
}

/**
 * read(fd, buffer, size): reads data from the given file descriptor into the specified buffer.
 */
long sys_read(unsigned long fd, uintptr_t buffer, size_t size)
{
    char chunk[SYSCALL_CHUNK_SIZE];

    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL || !(file->flags & FILE_READ) || file->ops->read == NULL)
        return -EBADF;

    if (size > SYSCALL_CHUNK_SIZE)
        size = SYSCALL_CHUNK_SIZE;

    long length = file->ops->read(file, chunk, size);
    if (length < 0)
        return length;

    if (address_space_write(syscall_space(), buffer, chunk, length) != 0)
        return -EFAULT;

    return length;
}

long sys_close(unsigned long fd)
{
    if (fd >= PROCESS_MAX_FILES)
        return -EBADF;

    file_t *file = process_fd_remove(scheduler_current()->process, (int)fd);
    if (file == NULL)
        return -EBADF;

    file_put(file);
    return 0;
}

/**
 * dup(fd): duplicates the given file descriptor, returning a new descriptor.
 */
long sys_dup(unsigned long fd)
{
    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL)
        return -EBADF;

    file_get(file);
    int ret = process_fd_install(scheduler_current()->process, file);
    if (ret < 0)
        file_put(file);

    return ret;
}

/**
 * dup2(oldfd, newfd): duplicates the given file descriptor to the specified new descriptor.
 */
long sys_dup2(unsigned long oldfd, unsigned long newfd)
{
    process_t *p = scheduler_current()->process;

    file_t *file release_with(file_put_ref) = sys_file(oldfd);
    if (file == NULL || newfd >= PROCESS_MAX_FILES)
        return -EBADF;

    // POSIX: the same fd is left alone (closing it first would drop the only reference)
    if (oldfd == newfd)
        return (long)newfd;

    file_put(process_fd_replace(p, (int)newfd, file_get(file)));

    return (long)newfd;
}

/**
 * Opens a file specified by the path and flags.
 *
 * @param path The user-space pointer to the file path.
 * @param flags The flags for opening the file (e.g., O_RDONLY).
 * @param mode The permissions of a file created by O_CREAT; ignored otherwise.
 * @return The file descriptor on success, or a negative error code on failure.
 */
long sys_open(uintptr_t path, int flags, uint32_t mode)
{
    process_t *current = scheduler_current()->process;

    long error;
    char *buffer release_with(kfree_ref) = user_path_copy(path, &error);
    if (buffer == NULL)
        return error;

    file_t *file = NULL;
    return_on_error(vfs_open(buffer, flags & ~O_CLOEXEC, mode & ~current->files.umask, &file));

    int fd = process_fd_install_from(current, file, 0, (flags & O_CLOEXEC));
    if (fd < 0)
        file_put(file);

    return fd;
}

/**
 * Repositions the read/write file offset of the open file associated with the file descriptor.
 *
 * @param fd The file descriptor of the open file.
 * @param offset The offset to set the file position to.
 * @param whence The reference point for the offset (SEEK_SET, SEEK_CUR, SEEK_END).
 * @return The resulting offset location as measured in bytes from the beginning of the file, or a negative error code on failure.
 */
long sys_lseek(unsigned long fd, long offset, int whence)
{
    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL)
        return -EBADF;
    if (file->node == NULL || file->node->type == VFS_CHARDEV || file->node->type == VFS_FIFO)
        return -ESPIPE;

    // Lock the file's position to ensure thread-safe seeking.
    guard(mutex, &file->position_lock);

    uint64_t base;
    switch (whence)
    {
    case SEEK_SET:
        base = 0;
        break;
    case SEEK_CUR:
        base = file->offset;
        break;
    case SEEK_END:
        base = file->node->size;
        break;
    default:
        return -EINVAL;
    }

    if (offset < 0 && (uint64_t)-(offset + 1) >= base)
        return -EINVAL;

    uint64_t new = base + offset;
    file->offset = new;

    return (long)new;
}

/*
 * Requests older than the _IOC encoding (Linux's tty ones): their copy direction and size,
 * which the number does not carry. Linux copies inside each driver; one table keeps that here.
 */
static const struct
{
    unsigned long request;
    unsigned int direction;
    size_t size;
} ioctl_legacy[] = {
    {MIHOS_TCGETS, MIHOS_IOC_READ, sizeof(struct termios)},
    {MIHOS_TCSETS, MIHOS_IOC_WRITE, sizeof(struct termios)},
    {MIHOS_TCSETSW, MIHOS_IOC_WRITE, sizeof(struct termios)},
    {MIHOS_TCSETSF, MIHOS_IOC_WRITE, sizeof(struct termios)},
    {MIHOS_TIOCSCTTY, MIHOS_IOC_NONE, 0},
    {MIHOS_TIOCGPGRP, MIHOS_IOC_READ, sizeof(int32_t)},
    {MIHOS_TIOCSPGRP, MIHOS_IOC_WRITE, sizeof(int32_t)},
    {MIHOS_TIOCSTI, MIHOS_IOC_WRITE, sizeof(char)},
    {MIHOS_TIOCGWINSZ, MIHOS_IOC_READ, sizeof(struct mihos_winsize)},
};

/**
 * What sys_ioctl copies for a request: from the table, or else from the _IOC bits.
 */
static void ioctl_argument(unsigned long request, unsigned int *direction, size_t *size)
{
    for (size_t i = 0; i < sizeof(ioctl_legacy) / sizeof(ioctl_legacy[0]); i++)
    {
        if (ioctl_legacy[i].request == request)
        {
            *direction = ioctl_legacy[i].direction;
            *size = ioctl_legacy[i].size;
            return;
        }
    }

    *direction = MIHOS_IOC_DIR(request);
    *size = MIHOS_IOC_SIZE(request);
}

long sys_ioctl(unsigned long fd, unsigned long request, uintptr_t arg)
{
    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL)
        return -EBADF;

    if (file->ops->ioctl == NULL)
        return -ENOTTY;

    unsigned int direction;
    size_t size;
    ioctl_argument(request, &direction, &size);
    if (size > IOCTL_ARG_MAX)
        return -EINVAL;

    char buffer[IOCTL_ARG_MAX];
    memset(buffer, 0, IOCTL_ARG_MAX);

    // If the ioctl command expects data to be written from user space, read it into the buffer.
    if ((direction & MIHOS_IOC_WRITE) && size > 0)
    {
        if (address_space_read(syscall_space(), arg, buffer, size) != 0)
            return -EFAULT;
    }

    // Call the ioctl handler with the prepared buffer.
    long ret = file->ops->ioctl(file, request, (void *)buffer);

    // If the ioctl command expects data to be read into user space, write it from the buffer.
    if (ret >= 0 && (direction & MIHOS_IOC_READ) && size > 0)
    {
        if (address_space_write(syscall_space(), arg, buffer, size) != 0)
            return -EFAULT;
    }

    return ret;
}

/**
 * Truncate an open file to a specified length.
 *
 * @param fd The file descriptor of the open file.
 * @param length The new length of the file.
 * @return 0 on success, or a negative error code on failure.
 */
long sys_ftruncate(unsigned long fd, long length)
{
    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL)
        return -EBADF;

    if (!(file->flags & FILE_WRITE))
        return -EINVAL;

    if (file->node == NULL)
        return -EINVAL;

    if (length < 0)
        return -EINVAL;

    return vfs_truncate(file->node, (uint64_t)length);
}

/**
 * Truncate a file specified by its path to a given length.
 *
 * @param path The path to the file.
 * @param length The new length of the file.
 * @return 0 on success, or a negative error code on failure.
 */
long sys_truncate(uintptr_t path, long length)
{
    if (length < 0)
        return -EINVAL;

    long error;
    char *kernel_path release_with(kfree_ref) = user_path_copy(path, &error);
    if (kernel_path == NULL)
        return error;

    vfs_node_t *node release_with(vfs_node_put_ref) = NULL;
    return_on_error(vfs_lookup(kernel_path, &node));

    return vfs_truncate(node, (uint64_t)length);
}

/**
 * One of utimensat's two times: UTIME_NOW is now, UTIME_OMIT leaves it (its bit cleared
 * from *which), anything else is the seconds given (nodes keep whole seconds).
 *
 * @param given The user's timespec.
 * @param now The call's time.
 * @param bit This time's VFS_SET_* bit.
 * @param which The bits of the change.
 * @param time Receives the time.
 * @return 0, or -EINVAL for nanoseconds outside 0-999 999 999.
 */
static int utime_make(const struct mihos_timespec *given, int64_t now, uint32_t bit, uint32_t *which, int64_t *time)
{
    if (given->tv_nsec == MIHOS_UTIME_OMIT)
    {
        *which &= ~bit;
        return 0;
    }
    if (given->tv_nsec == MIHOS_UTIME_NOW)
    {
        *time = now;
        return 0;
    }
    if (given->tv_nsec < 0 || given->tv_nsec > 999999999)
        return -EINVAL;

    *time = given->tv_sec;
    return 0;
}

/**
 * An open fd's own node.
 *
 * @param fd The fd.
 * @param node Receives the node, as a new reference.
 * @return 0, -EBADF, or -EINVAL for a file with no node.
 */
static int fd_node(int fd, vfs_node_t **node)
{
    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL)
        return -EBADF;
    if (file->node == NULL)
        return -EINVAL;

    vfs_node_get(file->node);
    *node = file->node;
    return 0;
}

/**
 * The node a call with a dirfd and a path changes: the path's, absolute or from the working
 * directory; dirfd's own for "" with AT_EMPTY_PATH. AT_SYMLINK_NOFOLLOW: a symlink as the
 * last name is the node itself.
 *
 * @param dirfd AT_FDCWD, or an open fd.
 * @param path User path.
 * @param flags AT_* flags (already checked).
 * @param node Receives the node, as a new reference.
 * @return 0, -EFAULT, -EBADF, -ENOENT, -ENOSYS for a relative path from a directory fd
 *         (no *at lookups yet), or -errno.
 */
static int path_node(int dirfd, uintptr_t path, int flags, vfs_node_t **node)
{
    long error;
    char *kernel_path = user_path_copy(path, &error);
    if (kernel_path == NULL)
        return error;

    int ret;
    if (kernel_path[0] == '\0' && (flags & AT_EMPTY_PATH))
        ret = fd_node(dirfd, node);
    else if (kernel_path[0] != '/' && dirfd != AT_FDCWD)
        ret = -ENOSYS;
    else if (flags & AT_SYMLINK_NOFOLLOW)
        ret = vfs_lookup_link(kernel_path, node);
    else
        ret = vfs_lookup(kernel_path, node);

    kfree(kernel_path);
    return ret;
}

/**
 * Set a file's access and modification times (utimensat; mlibc's utime, utimes, futimes
 * and futimens all come here). ctime becomes now, unless both times are UTIME_OMIT.
 *
 * @param dirfd AT_FDCWD, or the fd the path is relative to (or whose file is changed).
 * @param path User path, or 0 for dirfd's own file.
 * @param times User pointer to two timespecs (access, modification), or 0 for both now.
 * @param flags AT_SYMLINK_NOFOLLOW, AT_EMPTY_PATH.
 * @return 0, -EINVAL (unknown flag, bad nanoseconds), -EFAULT, -EROFS, or what finding
 *         the node returns.
 */
long sys_utimensat(int dirfd, uintptr_t path, uintptr_t times, int flags)
{
    if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH))
        return -EINVAL;

    int64_t now = clock_seconds();
    vfs_attributes_t attributes = {
        .which = VFS_SET_ATIME | VFS_SET_MTIME,
        .atime = now,
        .mtime = now,
    };
    if (times != 0)
    {
        struct mihos_timespec given[2];
        if (address_space_read(syscall_space(), times, given, sizeof(given)) != 0)
            return -EFAULT;
        return_on_error(utime_make(&given[0], now, VFS_SET_ATIME, &attributes.which, &attributes.atime));
        return_on_error(utime_make(&given[1], now, VFS_SET_MTIME, &attributes.which, &attributes.mtime));
    }

    vfs_node_t *node release_with(vfs_node_put_ref) = NULL;
    return_on_error(path == 0 ? fd_node(dirfd, &node) : path_node(dirfd, path, flags, &node));
    return vfs_set_attributes(node, &attributes);
}

/**
 * Change a file's permissions (mlibc's chmod, fchmod and fchmodat).
 *
 * @param dirfd AT_FDCWD, or the fd whose file is changed ("" with AT_EMPTY_PATH).
 * @param path User path.
 * @param mode The permissions (07777; other bits are ignored).
 * @param flags AT_SYMLINK_NOFOLLOW, AT_EMPTY_PATH.
 * @return 0, -EINVAL (unknown flag), -EOPNOTSUPP (a symlink itself), -EROFS, or what
 *         finding the node returns.
 */
long sys_fchmodat(int dirfd, uintptr_t path, uint32_t mode, int flags)
{
    if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH))
        return -EINVAL;

    vfs_node_t *node release_with(vfs_node_put_ref) = NULL;
    return_on_error(path_node(dirfd, path, flags, &node));
    if (node->type == VFS_SYMLINK)
        return -EOPNOTSUPP;

    vfs_attributes_t attributes = {
        .which = VFS_SET_MODE,
        .mode = mode & 07777,
    };
    return vfs_set_attributes(node, &attributes);
}

/**
 * Change a file's owner and group (mlibc's chown, lchown, fchown and fchownat).
 *
 * @param dirfd AT_FDCWD, or the fd whose file is changed ("" with AT_EMPTY_PATH).
 * @param path User path.
 * @param uid The owner; (uint32_t)-1 leaves it.
 * @param gid The group; (uint32_t)-1 leaves it.
 * @param flags AT_SYMLINK_NOFOLLOW, AT_EMPTY_PATH.
 * @return 0, -EINVAL (unknown flag), -EROFS, or what finding the node returns.
 */
long sys_fchownat(int dirfd, uintptr_t path, uint32_t uid, uint32_t gid, int flags)
{
    if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH))
        return -EINVAL;

    vfs_attributes_t attributes = {.uid = uid, .gid = gid};
    if (uid != UINT32_MAX)
        attributes.which |= VFS_SET_UID;
    if (gid != UINT32_MAX)
        attributes.which |= VFS_SET_GID;

    vfs_node_t *node release_with(vfs_node_put_ref) = NULL;
    return_on_error(path_node(dirfd, path, flags, &node));
    return vfs_set_attributes(node, &attributes);
}

/**
 * Set the permissions new files and directories don't get. Never fails.
 *
 * @param mask The permissions to leave out (0777; other bits are ignored).
 * @return The mask before.
 */
long sys_umask(uint32_t mask)
{
    process_t *current = scheduler_current()->process;
    uint32_t old = current->files.umask;
    current->files.umask = mask & 0777;
    return old;
}

/**
 * Create a pipe and return file descriptors for the read and write ends.
 *
 * @param fds Pointer to an array of two integers where the file descriptors will be stored.
 * @return 0 on success, or a negative error code on failure.
 */
long sys_pipe(uintptr_t fds)
{
    process_t *p = scheduler_current()->process;

    file_t *read_end, *write_end;
    int ret = pipe_create(&read_end, &write_end);
    if (ret < 0)
        return ret;

    int pair[2];
    pair[0] = process_fd_install(p, read_end);
    if (pair[0] < 0)
    {
        file_put(read_end);
        file_put(write_end);
        return pair[0]; // return the error code from process_fd_install for the read end
    }
    pair[1] = process_fd_install(p, write_end);
    if (pair[1] < 0)
    {
        sys_close(pair[0]);
        file_put(write_end);
        return pair[1]; // return the error code from process_fd_install for the write end
    }

    if (address_space_write(syscall_space(), fds, pair, sizeof(pair)) != 0)
    {
        sys_close(pair[0]);
        sys_close(pair[1]);
        return -EFAULT;
    }

    return 0;
}

/**
 * The O_ flags an open file was opened with, as F_GETFL reports them: the
 * access mode and O_APPEND.
 *
 * @param file The open file.
 * @return Its access mode and status flags.
 */
static long file_status_flags(file_t *file)
{
    long flags;
    if ((file->flags & FILE_READ) && (file->flags & FILE_WRITE))
        flags = O_RDWR;
    else if (file->flags & FILE_WRITE)
        flags = O_WRONLY;
    else
        flags = O_RDONLY;

    if (file->flags & FILE_APPEND)
        flags |= O_APPEND;
    return flags;
}

/**
 * fcntl(fd, command, arg): reads or changes an fd or its open file.
 * - F_GETFD / F_SETFD: the fd's own flags (FD_CLOEXEC), not shared with its copies.
 * - F_GETFL / F_SETFL: the open file's access mode and status flags, shared by every
 *   copy (dup, fork); F_SETFL changes only O_APPEND and ignores the other bits, as Linux.
 * - F_DUPFD / F_DUPFD_CLOEXEC: dup to the lowest free fd >= arg; the _CLOEXEC one
 *   sets FD_CLOEXEC on it, the other leaves it clear.
 *
 * @param fd The file descriptor.
 * @param command One of the six commands above.
 * @param arg FD_CLOEXEC for F_SETFD, the O_ flags for F_SETFL, the lowest fd for the
 *            F_DUPFDs; unused otherwise.
 * @return The flags for F_GETFD and F_GETFL, the new fd for the F_DUPFDs, 0 for the
 *         setters, or -EBADF (fd not open), -EINVAL (unknown command, or an F_DUPFD
 *         arg outside the table), -EMFILE (no free fd from arg up).
 */
long sys_fcntl(unsigned long fd, int command, long arg)
{
    process_t *p = scheduler_current()->process;

    file_t *file release_with(file_put_ref) = sys_file(fd);
    if (file == NULL)
        return -EBADF;

    switch (command)
    {
    case F_GETFD:
        return process_fd_close_on_exec(p, (int)fd) ? FD_CLOEXEC : 0;
    case F_SETFD:
        process_fd_close_on_exec_set(p, (int)fd, (arg & FD_CLOEXEC) != 0);
        return 0;
    case F_GETFL:
        return file_status_flags(file);
    case F_SETFL:
    {
        // Only O_APPEND can change; the access mode and creation flags are ignored, as on Linux.
        // Under the lock vfs_file_write holds, so a write in progress finishes in its old mode
        guard(mutex, &file->position_lock);
        if (arg & O_APPEND)
            file->flags |= FILE_APPEND;
        else
            file->flags &= ~FILE_APPEND;
        return 0;
    }
    case F_DUPFD:
    case F_DUPFD_CLOEXEC:
    {
        if (arg < 0 || arg >= PROCESS_MAX_FILES)
            return -EINVAL;

        int new_fd = process_fd_install_from(p, file_get(file), (int)arg, command == F_DUPFD_CLOEXEC);
        if (new_fd < 0)
            file_put(file);
        return new_fd;
    }
    default:
        return -EINVAL;
    }
}