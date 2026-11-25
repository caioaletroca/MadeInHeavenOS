#include <fs/vfs.h>
#include <fs/file.h>
#include <stddef.h>
#include <string.h>
#include <asm/memory.h>
#include <driver/clock.h>
#include <sched/sync.h>
#include <sched/spinlock.h>
#include <sched/scheduler.h>
#include <sched/process.h>
#include <mm/kmalloc.h>
#include <mihos/errno.h>
#include <mihos/fcntl.h>
#include <mihos/dirent.h>
#include <mihos/stat.h>
#include <panic.h>
#include <util.h>

#define VFS_LINKS_MAX 40 // Linux's MAXSYMLINKS: links followed in one lookup, then -ELOOP

static vfs_node_t *vfs_root;

static uint32_t vfs_mode_type(vfs_node_type_t type)
{
    switch (type)
    {
    case VFS_DIRECTORY:
        return MIHOS_S_IFDIR;
    case VFS_CHARDEV:
        return MIHOS_S_IFCHR;
    case VFS_BLOCKDEV:
        return MIHOS_S_IFBLK;
    case VFS_FIFO:
        return MIHOS_S_IFIFO;
    case VFS_SYMLINK:
        return MIHOS_S_IFLNK;
    default:
        return MIHOS_S_IFREG;
    }
}

static uint8_t vfs_dirent_type(vfs_node_type_t type)
{
    switch (type)
    {
    case VFS_DIRECTORY:
        return MIHOS_DT_DIR;
    case VFS_CHARDEV:
        return MIHOS_DT_CHR;
    case VFS_BLOCKDEV:
        return MIHOS_DT_BLK;
    case VFS_SYMLINK:
        return MIHOS_DT_LNK;
    default:
        return MIHOS_DT_REG;
    }
}

const char *vfs_path_next(const char **path, size_t *length)
{
    const char *p = *path;
    while (*p == '/')
        p++;

    const char *start = p;
    while (*p != '/' && *p != '\0')
        p++;

    *length = (size_t)(p - start);
    *path = p;
    return start;
}

void vfs_node_init(vfs_node_t *node, vfs_node_type_t type, const vfs_node_ops_t *ops)
{
    node->type = type;
    node->size = 0;
    node->ops = ops;
    node->mode = 0;
    node->uid = 0;
    node->gid = 0;
    node->atime = 0;
    node->mtime = 0;
    node->ctime = 0;
    node->dev = 0;
    node->mounted_root = NULL;
    node->mount_point = NULL;
    node->rdev = 0;
    node->device_ops = NULL;
    node->parent = NULL;
    node->refs = 1;
    node->nlink = 1;
    spinlock_init(&node->lock);
}

void vfs_node_get(vfs_node_t *node)
{
    scoped_guard(spinlock, &node->lock)
    {
        node->refs++;
    }
}

bool vfs_node_tryget(vfs_node_t *node)
{
    guard(spinlock, &node->lock);

    if (node->refs == 0)
        return false;

    node->refs++;
    return true;
}

void vfs_node_put(vfs_node_t *node)
{
    bool last;
    scoped_guard(spinlock, &node->lock)
    {
        last = --node->refs == 0;
    }

    if (last && node->ops && node->ops->release != NULL)
        node->ops->release(node);
}

vfs_node_t *vfs_node_parent(vfs_node_t *node)
{
    // Read and held under the child's lock, so a rename can't let go of it in between
    guard(spinlock, &node->lock);
    vfs_node_t *parent = node->parent;
    if (parent != node)
        vfs_node_get(parent);
    else
        node->refs++;
    return parent;
}

void vfs_node_set_parent(vfs_node_t *node, vfs_node_t *parent)
{
    vfs_node_get(parent);
    vfs_node_t *old;
    scoped_guard(spinlock, &node->lock)
    {
        old = node->parent;
        node->parent = parent;
    }

    // After the lock: the last put of a parent may release it, which takes other locks
    vfs_node_put(old);
}

void vfs_mount_root(vfs_node_t *root)
{
    if (vfs_root != NULL)
        panic("vfs_mount_root: Root filesystem already mounted");

    vfs_root = root;
    vfs_node_get(root);
}

uint64_t vfs_dev_alloc(void)
{
    static uint64_t next_dev = 1;
    return next_dev++;
}

int vfs_mount(const char *path, vfs_node_t *root)
{
    vfs_node_t *point;
    int ret = vfs_lookup(path, &point);
    if (ret < 0)
        return ret;

    if (point->type != VFS_DIRECTORY)
        ret = -ENOTDIR;

    else if (point == vfs_root || point->mount_point != NULL)
        ret = -EBUSY;

    if (ret < 0)
    {
        vfs_node_put(point);
        return ret;
    }

    point->mounted_root = root;
    root->mount_point = point;
    vfs_node_get(root);
    return 0;
}

/**
 * Determines the starting node for a path lookup.
 *
 * @param path The path to look up.
 * @return The starting node for the lookup, with its reference count incremented.
 */
static vfs_node_t *vfs_lookup_start(const char *path)
{
    vfs_node_t *start = vfs_root;

    thread_t *thread = scheduler_current();
    if (path[0] != '/' && thread != NULL && thread->process != NULL && thread->process->files.cwd != NULL)
        start = thread->process->files.cwd;

    vfs_node_get(start);
    return start;
}

/**
 * The path a walk goes on with after meeting a symlink: the link's target, then what
 * came after the link's name (rest: "" or "/more/names"), in a new buffer.
 *
 * @param link The symlink.
 * @param rest The rest of the path being walked.
 * @param out Receives the new path (kmalloc'd).
 * @return 0, -ENOENT for an empty target (it names nothing, as in Linux), -ENAMETOOLONG,
 *         -ENOMEM, or the file system's error.
 */
static int vfs_link_path(vfs_node_t *link, const char *rest, char **out)
{
    size_t rest_length = strlen(rest);
    if (link->size == 0)
        return -ENOENT;
    if (link->size + rest_length >= VFS_PATH_MAX)
        return -ENAMETOOLONG;

    char *path release_with(kfree_ref) = kmalloc(link->size + rest_length + 1);
    if (path == NULL)
        return -ENOMEM;

    long length = vfs_readlink(link, path, link->size);
    if (length < 0)
        return (int)length;
    memcpy(path + length, rest, rest_length + 1);

    *out = path;
    path = NULL;
    return 0;
}

static inline bool vfs_name_is_dot(const char *name, size_t length)
{
    return length == 1 && name[0] == '.';
}

/**
 * Walks a path one name at a time, through ".." (out of mounts), into mounted roots, and
 * through symlinks: a link's target replaces its name in the path, and the walk goes on
 * from the link's directory (a relative target) or the root (an absolute one).
 *
 * @param path The path (not empty).
 * @param follow_last Whether a symlink as the last name is followed; "link/" always is.
 * @param out Receives the node, as a new reference.
 * @return 0, -ENOENT, -ENOTDIR, -ENAMETOOLONG, -ELOOP (past VFS_LINKS_MAX links), or -errno.
 */
static int vfs_walk(const char *path, bool follow_last, vfs_node_t **out)
{
    char *spliced release_with(kfree_ref) = NULL;
    unsigned int links = 0;
    const char *begin = path;
    vfs_node_t *node = vfs_lookup_start(path);

    for (;;)
    {
        size_t length;
        const char *name = vfs_path_next(&path, &length);
        if (length == 0)
            break;

        int ret = 0;
        vfs_node_t *next = NULL;

        if (length > VFS_NAME_MAX)
            ret = -ENAMETOOLONG;
        else if (node->type != VFS_DIRECTORY)
            ret = -ENOTDIR;
        else if (vfs_name_is_dot(name, length))
            continue;
        else if (length == 2 && name[0] == '.' && name[1] == '.')
        {
            vfs_node_t *up = node;
            while (up->mount_point != NULL)
                up = up->mount_point;

            next = vfs_node_parent(up);
        }
        else
            ret = node->ops->lookup(node, name, length, &next);

        // A symlink: not the last name, or the last one and followed. path points just past
        // the name: '\0' if it was the last, '/' if more follows
        if (ret == 0 && next->type == VFS_SYMLINK && (follow_last || *path != '\0'))
        {
            char *target = NULL;
            ret = ++links > VFS_LINKS_MAX ? -ELOOP : vfs_link_path(next, path, &target);
            vfs_node_put(next);
            if (ret < 0)
            {
                vfs_node_put(node);
                return ret;
            }

            // The rest was copied out of the old buffer: it can go now
            kfree(spliced);
            spliced = target;
            path = begin = target;

            // Absolute: start over at the root; relative: stay in the link's directory
            if (target[0] == '/')
            {
                vfs_node_put(node);
                node = vfs_root;
                vfs_node_get(node);
            }
            continue;
        }

        vfs_node_put(node);

        if (ret < 0)
            return ret;

        node = next;

        // A mount point: continue in the root mounted there (several mounts may stack)
        while (node->mounted_root != NULL)
        {
            vfs_node_t *root = node->mounted_root;
            vfs_node_get(root);
            vfs_node_put(node);
            node = root;
        }
    }

    // "/usr/tests/hello/": a trailing '/' promises a directory (POSIX); for a link's
    // target too ("hello/" through a link is ENOTDIR as well)
    if (path > begin && path[-1] == '/' && node->type != VFS_DIRECTORY)
    {
        vfs_node_put(node);
        return -ENOTDIR;
    }

    *out = node;
    return 0;
}

int vfs_lookup(const char *path, vfs_node_t **out)
{
    if (path[0] == '\0')
        return -ENOENT;
    return vfs_walk(path, true, out);
}

int vfs_lookup_link(const char *path, vfs_node_t **out)
{
    if (path[0] == '\0')
        return -ENOENT;
    return vfs_walk(path, false, out);
}

int vfs_getcwd(char *buffer, size_t size)
{
    if (size < 2)
        return -ENAMETOOLONG;

    size_t pos = size - 1;
    buffer[pos] = '\0';

    vfs_node_t *node = vfs_lookup_start(".");
    int ret = 0;

    while (node != vfs_root)
    {
        vfs_node_t *dir = node;
        while (dir->mount_point != NULL)
            dir = dir->mount_point;

        vfs_node_t *parent = vfs_node_parent(dir);
        if (parent == dir)
        {
            vfs_node_put(parent);
            ret = -ENOENT;
            break;
        }

        // dir's name: the parent's entry with dir's inode number (same file system now)
        vfs_dirent_t entry;
        bool found = false;
        for (uint64_t i = 0; (ret = vfs_readdir(parent, i, &entry)) == 1; i++)
        {
            bool dots = entry.name[0] == '.' && (entry.length == 1 || (entry.length == 2 && entry.name[1] == '.'));
            if (!dots && entry.ino == dir->ino && entry.type == VFS_DIRECTORY)
            {
                found = true;
                break;
            }
        }
        if (ret < 0)
        {
            vfs_node_put(parent);
            break;
        }
        if (!found)
        {
            vfs_node_put(parent);
            ret = -ENOENT;
            break;
        }

        // "/name" in front of what is already there
        if (entry.length + 1 > pos)
        {
            vfs_node_put(parent);
            ret = -ENAMETOOLONG;
            break;
        }
        pos -= entry.length;
        memcpy(buffer + pos, entry.name, entry.length);
        buffer[--pos] = '/';

        // One step up: hold the parent before letting go of the child
        vfs_node_put(node);
        node = parent;
    }

    vfs_node_put(node);
    if (ret < 0)
        return ret;

    // At the root itself nothing was written: the path is "/"
    if (pos == size - 1)
        buffer[--pos] = '/';

    size_t length = size - pos;
    memmove(buffer, buffer + pos, length);
    return (int)length;
}

long vfs_read(vfs_node_t *node, void *buffer, size_t count, uint64_t offset)
{
    if (node->type == VFS_DIRECTORY)
        return -EISDIR;
    if (node->ops->read == NULL)
        return -EINVAL; // character devices are read through their file_ops, never here

    return node->ops->read(node, buffer, count, offset);
}

long vfs_readlink(vfs_node_t *link, char *buffer, size_t size)
{
    if (link->type != VFS_SYMLINK)
        return -EINVAL; // readlink of a file or directory (Linux's answer)
    if (link->ops->readlink == NULL)
        return -EIO;

    return link->ops->readlink(link, buffer, size);
}

long vfs_write(vfs_node_t *node, const void *buffer, size_t count, uint64_t offset)
{
    if (node->type == VFS_DIRECTORY)
        return -EISDIR;
    if (node->ops->write == NULL)
        return -EROFS; // a file on a read-only file system; character devices are written through their file_ops, never here

    return node->ops->write(node, buffer, count, offset);
}

int vfs_truncate(vfs_node_t *file, uint64_t size)
{
    if (file->type == VFS_DIRECTORY)
        return -EISDIR;
    if (file->type == VFS_CHARDEV || file->type == VFS_BLOCKDEV || file->type == VFS_FIFO)
        return -EINVAL; // a device's size is the device's
    if (file->ops->truncate == NULL)
        return -EROFS; // read-only file system

    return file->ops->truncate(file, size);
}

int vfs_set_attributes(vfs_node_t *node, const vfs_attributes_t *attributes)
{
    if (attributes->which == 0)
        return 0;

    if (node->ops->set_attributes == NULL)
        return -EROFS;

    vfs_attributes_t change = *attributes;
    change.ctime = clock_seconds();
    return node->ops->set_attributes(node, &change);
}

int vfs_readdir(vfs_node_t *dir, uint64_t index, vfs_dirent_t *entry)
{
    if (dir->type != VFS_DIRECTORY)
        return -ENOTDIR;

    return dir->ops->readdir(dir, index, entry);
}

void vfs_stat(vfs_node_t *node, struct mihos_stat *stat)
{
    memset(stat, 0, sizeof(*stat));

    uint64_t size = (node->type == VFS_CHARDEV || node->type == VFS_BLOCKDEV) ? 0 : node->size;

    stat->st_ino = node->ino;
    stat->st_nlink = 1;
    stat->st_mode = vfs_mode_type(node->type) | node->mode;
    stat->st_uid = node->uid;
    stat->st_gid = node->gid;
    stat->st_size = size;
    stat->st_blksize = PAGE_SIZE;
    stat->st_blocks = ALIGN_UP(size, 512) / 512;
    stat->st_dev = node->dev;
    stat->st_rdev = node->rdev;
    stat->st_nlink = node->nlink;
    stat->st_atim.tv_sec = node->atime;
    stat->st_mtim.tv_sec = node->mtime;
    stat->st_ctim.tv_sec = node->ctime;
}

int vfs_read_file(const char *path, void **data, size_t *size)
{
    vfs_node_t *node;
    int ret = vfs_lookup(path, &node);
    if (ret < 0)
        return ret;

    // Ensure the node is a file before attempting to read it
    if (node->type != VFS_FILE)
    {
        vfs_node_put(node);
        return -EISDIR;
    }

    size_t s = node->size;
    void *buffer = kmalloc(s ? s : 1);
    if (buffer == NULL)
    {
        vfs_node_put(node);
        return -ENOMEM;
    }

    size_t done = 0;
    while (done < s)
    {
        long n = vfs_read(node, (char *)buffer + done, s - done, done);
        if (n <= 0)
        {
            kfree(buffer);
            vfs_node_put(node);
            return n < 0 ? (int)n : -EIO;
        }
        done += n;
    }

    vfs_node_put(node);
    *data = buffer;
    *size = done;

    return 0;
}

long vfs_file_getdents(file_t *file, void *buffer, size_t size, uint64_t *next)
{
    uint64_t index = file->offset;
    size_t used = 0;
    vfs_dirent_t entry;

    for (;;)
    {
        int ret = vfs_readdir(file->node, index, &entry);
        if (ret < 0)
            return ret;
        if (ret == 0)
            break;

        size_t length = ALIGN_UP(offsetof(struct mihos_dirent, d_name) + entry.length + 1, 8);
        if (length > size - used)
        {
            if (used == 0)
                return -EINVAL; // not even one record fits (Linux does the same)

            // Return what has been read so far
            break;
        }

        struct mihos_dirent *record = (struct mihos_dirent *)((char *)buffer + used);
        record->d_ino = entry.ino;
        record->d_off = (int64_t)(index + 1);
        record->d_reclen = (uint16_t)length;
        record->d_type = vfs_dirent_type(entry.type);
        memcpy(record->d_name, entry.name, entry.length + 1);

        used += length;
        index++;
    }

    *next = index;
    return (long)used;
}

/**
 * Read data from a file.
 *
 * @param file The file object to read from.
 * @param buffer The buffer to store the read data.
 * @param count The number of bytes to read.
 * @return The number of bytes read on success, or a negative error code on failure.
 */
static long vfs_file_read(file_t *file, char *buffer, size_t count)
{
    // Acquire the position lock to ensure exclusive access to the file's offset.
    guard(mutex, &file->position_lock);

    long n = vfs_read(file->node, buffer, count, file->offset);
    if (n > 0)
        file->offset += (uint64_t)n;

    return n;
}

/**
 * Write data to a file.
 *
 * @param file The file object to write to.
 * @param buffer The buffer containing the data to write.
 * @param count The number of bytes to write.
 * @return The number of bytes written on success, or a negative error code on failure.
 */
static long vfs_file_write(file_t *file, const char *buffer, size_t count)
{
    guard(mutex, &file->position_lock);

    // O_APPEND: the file system finds the end under its own lock, so two appenders never overlap.
    // The offset is the end afterwards (read after the write: another appender's bytes may be past ours)
    bool append = file->flags & FILE_APPEND;
    long n = vfs_write(file->node, buffer, count, append ? VFS_APPEND : file->offset);
    if (n > 0)
        file->offset = append ? file->node->size : file->offset + (uint64_t)n;

    return n;
}

static const file_ops_t vfs_file_ops = {
    .read = vfs_file_read,
    .write = vfs_file_write,
    .release = NULL,
};

/**
 * Look up the parent directory of a given path and extract the last component's name.
 *
 * @param path The path to analyze.
 * @param dir Pointer to store the parent directory node.
 * @param name Pointer to store the last component's name (points into path).
 * @param length Pointer to store the length of the last component's name.
 * @return 0 on success, or a negative error code on failure.
 */
static int vfs_lookup_parent(const char *path, vfs_node_t **dir, const char **name, size_t *length)
{
    size_t end = strlen(path);
    if (path[end - 1] == '/')
        return -EISDIR; // "create a directory?" (Linux's answer too); vfs_open's lookup failed, so the path is "/x" or longer

    // The last component is the name (pointing into path); the rest, its trailing '/' kept, is the parent
    size_t start = end;
    while (start > 0 && path[start - 1] != '/')
        start--;

    if (end - start > VFS_NAME_MAX)
        return -ENAMETOOLONG;

    char *parent_path = kmalloc(start + 2);
    if (parent_path == NULL)
        return -ENOMEM;
    // Ensure the parent path is null-terminated even if start is 0
    if (start == 0)
        memcpy(parent_path, ".", 2);
    else
    {
        memcpy(parent_path, path, start);
        parent_path[start] = '\0';
    }

    vfs_node_t *d;
    int ret = vfs_lookup(parent_path, &d);
    kfree(parent_path);
    if (ret < 0)
        return ret;

    if (d->type != VFS_DIRECTORY)
    {
        vfs_node_put(d);
        return -ENOTDIR;
    }

    *dir = d;
    *name = path + start;
    *length = end - start;
    return 0;
}

/**
 * @brief Trim trailing slashes from a path.
 *
 * @param path The path to trim.
 * @return A newly allocated string with trailing slashes removed, or NULL on allocation failure.
 */
static char *vfs_path_trimmed(const char *path)
{
    size_t end = strlen(path);
    while (end > 1 && path[end - 1] == '/')
        end--;

    char *trimmed = kmalloc(end + 1);
    if (trimmed == NULL)
        return NULL;

    memcpy(trimmed, path, end);
    trimmed[end] = '\0';
    return trimmed;
}

/**
 * Create a regular file at a path whose last component does not exist yet: the parent
 * is looked up (through mounts) and asked to create the name in it.
 *
 * @param path The absolute path of the file to create.
 * @param mode The permissions for the new file (07777).
 * @param out Receives the new file's node, as a new reference.
 * @return 0, -EISDIR for a path ending in '/', -ENAMETOOLONG, the parent's lookup error,
 * -ENOTDIR, -EROFS (the parent's file system cannot create), -EEXIST if the name was
 * made meanwhile, or the file system's error.
 */
static int vfs_create(const char *path, uint32_t mode, vfs_node_t **out)
{
    const char *name;
    size_t length;
    vfs_node_t *dir;
    int ret = vfs_lookup_parent(path, &dir, &name, &length);
    if (ret < 0)
        return ret;

    if (dir->ops->create == NULL)
    {
        vfs_node_put(dir);
        return -EROFS;
    }

    // The new node holds its own reference to the parent (its "..")
    ret = dir->ops->create(dir, name, length, mode & 07777, out);
    vfs_node_put(dir);
    return ret;
}

int vfs_unlink(const char *path)
{
    // "name/": the lookup refuses a file (ENOTDIR) or a missing name (ENOENT); a directory is EISDIR
    size_t end = strlen(path);
    if (end > 1 && path[end - 1] == '/')
    {
        vfs_node_t *node;
        int ret = vfs_lookup(path, &node);
        if (ret < 0)
            return ret;
        vfs_node_put(node);
        return -EISDIR;
    }

    const char *name;
    size_t length;
    vfs_node_t *dir;
    int ret = vfs_lookup_parent(path, &dir, &name, &length);
    if (ret < 0)
        return ret;

    ret = dir->ops->unlink != NULL ? dir->ops->unlink(dir, name, length) : -EROFS;
    vfs_node_put(dir);
    return ret;
}

int vfs_mkdir(const char *path, uint32_t mode)
{
    vfs_node_t *node;
    if (vfs_lookup(path, &node) == 0)
    {
        vfs_node_put(node);
        return -EEXIST;
    }

    char *trimmed = vfs_path_trimmed(path);
    if (trimmed == NULL)
        return -ENOMEM;

    vfs_node_t *dir;
    const char *name;
    size_t length;
    int ret = vfs_lookup_parent(trimmed, &dir, &name, &length);
    if (ret == 0)
    {
        ret = dir->ops->mkdir != NULL ? dir->ops->mkdir(dir, name, length, mode & 07777) : -EROFS;
        vfs_node_put(dir);
    }

    kfree(trimmed);
    return ret;
}

int vfs_symlink(const char *target, const char *path)
{
    if (target[0] == '\0' || path[0] == '\0')
        return -ENOENT; // an empty target names nothing (Linux)

    // A taken name is -EEXIST before anything else, even on a read-only file system, as in
    // Linux; not following, so a dangling link's name is taken too
    vfs_node_t *existing;
    if (vfs_lookup_link(path, &existing) == 0)
    {
        vfs_node_put(existing);
        return -EEXIST;
    }

    // "name/": a symlink is never a directory (Linux's answer)
    if (path[strlen(path) - 1] == '/')
        return -ENOENT;

    vfs_node_t *dir release_with(vfs_node_put_ref) = NULL;
    const char *name;
    size_t length;
    return_on_error(vfs_lookup_parent(path, &dir, &name, &length));

    if (dir->ops->symlink == NULL)
        return -EROFS;
    return dir->ops->symlink(dir, name, length, target, strlen(target));
}

/**
 * @brief Whether a file system is mounted on the directory at path.
 *
 * Lookup crosses mounts: for a mount point it returns the root mounted there,
 * whose mount_point is set. A missing path is no mount point (rmdir then
 * gives the file system's own ENOENT).
 *
 * @param path The directory's path.
 * @return true if something is mounted on it.
 */
static bool vfs_is_mount_point(const char *path)
{
    vfs_node_t *node;
    if (vfs_lookup(path, &node) < 0)
        return false;

    bool mounted = node->mount_point != NULL;
    vfs_node_put(node);
    return mounted;
}

int vfs_rmdir(const char *path)
{
    char *trimmed = vfs_path_trimmed(path);
    if (trimmed == NULL)
        return -ENOMEM;

    vfs_node_t *dir;
    const char *name;
    size_t length;

    int ret = strcmp(trimmed, "/") == 0 ? -EBUSY : 0;
    if (ret == 0)
        ret = vfs_lookup_parent(trimmed, &dir, &name, &length);
    if (ret == 0)
    {
        if (length == 1 && name[0] == '.')
            ret = -EINVAL;
        else if (length == 2 && name[0] == '.' && name[1] == '.')
            ret = -ENOTEMPTY;
        else if (dir->ops->rmdir == NULL)
            ret = -EROFS;
        else if (vfs_is_mount_point(trimmed))
            ret = -EBUSY;
        else
            ret = dir->ops->rmdir(dir, name, length);

        vfs_node_put(dir);
    }

    kfree(trimmed);
    return ret;
}

static bool vfs_name_is_dots(const char *name, size_t length)
{
    return name[0] == '.' && (length == 1 || (length == 2 && name[1] == '.'));
}

int vfs_rename(const char *old_path, const char *new_path)
{
    size_t old_end = strlen(old_path), new_end = strlen(new_path);
    if (old_end == 0 || new_end == 0)
        return -ENOENT;

    bool slash = old_path[old_end - 1] == '/' || new_path[new_end - 1] == '/';

    char *old_trimmed = vfs_path_trimmed(old_path);
    char *new_trimmed = vfs_path_trimmed(new_path);
    vfs_node_t *old_dir = NULL, *new_dir = NULL;
    const char *old_name, *new_name;
    size_t old_length, new_length;
    int ret = 0;

    if (old_trimmed == NULL || new_trimmed == NULL)
        ret = -ENOMEM;
    else if (strcmp(old_trimmed, "/") == 0 || strcmp(new_trimmed, "/") == 0)
        ret = -EBUSY;

    // A trailing '/' promises a directory: old must be one
    if (ret == 0 && slash)
    {
        vfs_node_t *node;
        ret = vfs_lookup(old_trimmed, &node);
        if (ret == 0)
        {
            if (node->type != VFS_DIRECTORY)
                ret = -ENOTDIR;
            vfs_node_put(node);
        }
    }

    if (ret == 0)
        ret = vfs_lookup_parent(old_trimmed, &old_dir, &old_name, &old_length);
    if (ret == 0)
        ret = vfs_lookup_parent(new_trimmed, &new_dir, &new_name, &new_length);

    if (ret == 0)
    {
        if (vfs_name_is_dots(old_name, old_length) || vfs_name_is_dots(new_name, new_length))
            ret = -EBUSY;
        else if (old_dir->dev != new_dir->dev)
            ret = -EXDEV;
        else if (old_dir->ops->rename == NULL)
            ret = -EROFS;
        else if (vfs_is_mount_point(old_trimmed) || vfs_is_mount_point(new_trimmed))
            ret = -EBUSY;
        else
            ret = old_dir->ops->rename(old_dir, old_name, old_length, new_dir, new_name, new_length);
    }

    if (new_dir != NULL)
        vfs_node_put(new_dir);
    if (old_dir != NULL)
        vfs_node_put(old_dir);
    kfree(new_trimmed);
    kfree(old_trimmed);
    return ret;
}

int vfs_open(const char *path, int flags, uint32_t mode, file_t **out)
{
    if (flags & ~(O_ACCMODE | O_DIRECTORY | O_TRUNC | O_CREAT | O_EXCL | O_APPEND))
        return -EINVAL;

    vfs_node_t *node;
    int ret = vfs_lookup(path, &node);
    if (ret == -ENOENT && (flags & O_CREAT))
    {
        ret = vfs_create(path, mode, &node);

        // Someone made it between our lookup and the create: without O_EXCL, open theirs. Only
        // once: a dangling symlink is -ENOENT to lookup and -EEXIST to create (its name is
        // taken); Linux would create the file the link names (debt)
        if (ret == -EEXIST && !(flags & O_EXCL))
            ret = vfs_lookup(path, &node);
    }
    else if (ret == 0 && (flags & O_CREAT) && (flags & O_EXCL))
    {
        vfs_node_put(node);
        return -EEXIST;
    }
    if (ret < 0)
        return ret;

    // O_DIRECTORY: opendir must not succeed on a file
    if ((flags & O_DIRECTORY) && node->type != VFS_DIRECTORY)
    {
        vfs_node_put(node);
        return -ENOTDIR;
    }

    // The access the open file gets: O_ACCMODE is a value, not bits (O_RDONLY is 0)
    unsigned int access;
    switch (flags & O_ACCMODE)
    {
    case O_RDONLY:
        access = FILE_READ;
        break;
    case O_WRONLY:
        access = FILE_WRITE;
        break;
    case O_RDWR:
        access = FILE_READ | FILE_WRITE;
        break;
    default:
        vfs_node_put(node);
        return -EINVAL;
    }

    // O_APPEND only means something for regular files (a disk's end is fixed; devices have none)
    if ((flags & O_APPEND) && node->type == VFS_FILE)
        access |= FILE_APPEND;

    file_t *file;
    if (node->type == VFS_CHARDEV)
    {
        // A device: its driver's ops, read and/or write as asked
        file = file_create(node->device_ops, access, NULL);
    }
    else
    {
        // Files, directories and disks: read through the node; written only if its file system can
        if (access & FILE_WRITE)
        {
            int refused = node->type == VFS_DIRECTORY ? -EISDIR : node->ops->write == NULL ? -EROFS
                                                                                           : 0;
            if (refused < 0)
            {
                vfs_node_put(node);
                return refused;
            }
        }

        file = file_create(&vfs_file_ops, access, NULL);
    }

    if (file == NULL)
    {
        vfs_node_put(node);
        return -ENOMEM;
    }

    // O_TRUNC: a regular file opened for writing starts empty (ignored without write access, and on devices)
    if ((flags & O_TRUNC) && (access & FILE_WRITE) && node->type == VFS_FILE)
    {
        int ret = vfs_truncate(node, 0);
        if (ret < 0)
        {
            file_put(file);
            return ret;
        }
    }

    file->node = node;
    *out = file;
    return 0;
}