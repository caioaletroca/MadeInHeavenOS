#ifndef _FS_VFS_H_
#define _FS_VFS_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <sched/spinlock.h>

#define VFS_NAME_MAX 255
#define VFS_PATH_MAX 4096
#define VFS_APPEND UINT64_MAX // a write offset: the file's end, read by the file system under its lock

struct file;
struct mihos_stat;

/**
 * @brief Defines the types of nodes in the virtual file system.
 */
typedef enum
{
    VFS_FILE,
    VFS_DIRECTORY,
    VFS_CHARDEV,
    VFS_BLOCKDEV, // a disk: read at byte offsets through the node's ops, seekable
    VFS_FIFO,     // a pipe: no name, read and written through its file's ops, not seekable
    VFS_SYMLINK,  // a name for a path: its target is read with readlink, and lookups follow it
} vfs_node_type_t;

struct file_ops;
struct vfs_node_ops;

/**
 * @brief Represents a node in the virtual file system.
 */
typedef struct vfs_node
{
    vfs_node_type_t type;
    uint64_t size;
    uint64_t ino;                      // inode number, unique within the file system
    uint32_t mode;                     // permission bits only (07777); the type is `type`
    uint32_t uid;                      // owner
    uint32_t gid;                      // group
    int64_t atime;                     // last read, seconds since 1970 (0: unknown)
    int64_t mtime;                     // last change of the contents
    int64_t ctime;                     // last change of the inode: contents, links or mode
    uint64_t dev;                      // file system id (vfs_dev_alloc), st_dev
    struct vfs_node *mounted_root;     // mount point: the root of the file system mounted here, or NULL
    struct vfs_node *mount_point;      // mounted root: the directory it is mounted on, or NULL
    uint64_t rdev;                     // device nodes (char and block): MIHOS_MKDEV(major, minor), st_rdev
    const struct file_ops *device_ops; // character devices: the driver's ops, given to every open file
    const struct vfs_node_ops *ops;
    struct vfs_node *parent;
    unsigned int refs;
    uint32_t nlink; // names pointing at the file (1 where the file system has no links)
    spinlock_t lock;
} vfs_node_t;

/**
 * @brief Represents a directory entry in the virtual file system.
 */
typedef struct vfs_dirent
{
    uint64_t ino;
    vfs_node_type_t type;
    size_t length;
    char name[VFS_NAME_MAX + 1];
} vfs_dirent_t;

// vfs_attributes_t.which: the fields a set_attributes call changes
#define VFS_SET_ATIME 0x1
#define VFS_SET_MTIME 0x2
#define VFS_SET_MODE 0x4
#define VFS_SET_UID 0x8
#define VFS_SET_GID 0x10

/**
 * @brief A change to a node's metadata (Linux's struct iattr): only the fields `which`
 * names apply. ctime is set by vfs_set_attributes, never by the caller.
 */
typedef struct vfs_attributes
{
    uint32_t which; // VFS_SET_*
    uint32_t mode;  // permissions (07777)
    uint32_t uid;
    uint32_t gid;
    int64_t atime;
    int64_t mtime;
    int64_t ctime; // the change's time: every change sets it
} vfs_attributes_t;

/**
 * What a file system implements. Every function receives its own nodes.
 */
typedef struct vfs_node_ops
{
    // Directory: the child called name[0..length) (not '\0'-terminated), as a new reference
    int (*lookup)(vfs_node_t *dir, const char *name, size_t length, vfs_node_t **child);

    // Directory: a new, empty regular file called name[0..length) with permissions mode (07777),
    // as a new reference; -EEXIST if the name is taken (whatever its type)
    int (*create)(vfs_node_t *dir, const char *name, size_t length, uint32_t mode, vfs_node_t **child);

    // Directory: removes the name name[0..length) of a regular file; the file itself is freed once
    // it has no names and no references left. -EISDIR for a directory, -ENOENT if not there
    int (*unlink)(vfs_node_t *dir, const char *name, size_t length);

    // Directory: a new, empty directory called name[0..length) with permissions mode (07777);
    // -EEXIST if the name is taken (whatever its type)
    int (*mkdir)(vfs_node_t *dir, const char *name, size_t length, uint32_t mode);

    // Directory: a new symlink called name[0..length) holding target[0..target_length) (not
    // '\0'-terminated, not empty); -EEXIST if the name is taken (whatever its type)
    int (*symlink)(vfs_node_t *dir, const char *name, size_t length, const char *target, size_t target_length);

    // Directory: removes the empty directory called name[0..length); -ENOTDIR, -ENOTEMPTY,
    // -ENOENT. It is freed once it has no references left
    int (*rmdir)(vfs_node_t *dir, const char *name, size_t length);

    // Directory: gives the entry old_name in this directory (old_dir) the name new_name in
    // new_dir, on the same file system, replacing what new_name names. The VFS has checked the
    // paths (same file system, no ".", "..", mount points); the file system checks the rest:
    // -ENOENT, -EISDIR, -ENOTDIR, -ENOTEMPTY, -EINVAL (into its own subtree), -EMLINK
    int (*rename)(vfs_node_t *old_dir, const char *old_name, size_t old_length,
                  vfs_node_t *new_dir, const char *new_name, size_t new_length);

    // File: copies up to count bytes from offset; returns the count (0 at the end) or -errno
    long (*read)(vfs_node_t *file, void *buffer, size_t count, uint64_t offset);

    // Symlink: copies up to size bytes of the target (no '\0'); returns the count or -errno
    long (*readlink)(vfs_node_t *link, char *buffer, size_t size);

    // File or disk: copies count bytes in at offset (VFS_APPEND for a regular file: at its end, under the
    // file system's lock); returns the count written (fewer at the end of a disk) or -errno
    long (*write)(vfs_node_t *file, const void *buffer, size_t count, uint64_t offset);

    // File: sets the size; shrinking frees what is past it, growing leaves a hole. 0 or -errno
    int (*truncate)(vfs_node_t *file, uint64_t size);

    // File or directory: applies the fields attributes->which names, and ctime; 0 or -errno.
    // NULL: the metadata can't change (a read-only file system)
    int (*set_attributes)(vfs_node_t *node, const vfs_attributes_t *attributes);

    // Directory: entry number index into *entry; 1 if there is one, 0 past the last, or -errno
    int (*readdir)(vfs_node_t *dir, uint64_t index, vfs_dirent_t *entry);

    // Called after the last reference is dropped; NULL: the node is never freed
    void (*release)(vfs_node_t *node);
} vfs_node_ops_t;

/**
 * @brief Initialize a VFS node.
 *
 * @param node The node to initialize.
 * @param type The type of the node.
 * @param ops The operations associated with the node.
 */
void vfs_node_init(vfs_node_t *node, vfs_node_type_t type, const vfs_node_ops_t *ops);

/**
 * @brief Increment the reference count of a VFS node.
 *
 * @param node The node to increment the reference count for.
 */
void vfs_node_get(vfs_node_t *node);

/**
 * @brief Takes a reference only if the node still has one (a cache's lookup).
 *
 * At 0 references the node's release is already on its way: it must not come
 * back. Linux's igrab / atomic_inc_not_zero.
 *
 * @param node The node to attempt to take a reference on.
 * @return true if a reference was taken.
 */
bool vfs_node_tryget(vfs_node_t *node);

/**
 * @brief Decrement the reference count of a VFS node.
 *
 * @param node The node to decrement the reference count for.
 */
void vfs_node_put(vfs_node_t *node);

/**
 * @brief vfs_node_put for release_with: puts the node the variable holds, if any.
 *
 * @param node The variable (a vfs_node_t *, NULL when it holds nothing).
 */
static inline void vfs_node_put_ref(vfs_node_t **node)
{
    if (*node != NULL)
        vfs_node_put(*node);
}

/**
 * @brief The node's parent directory (its ".."), as a new reference.
 *
 * @param node The node.
 * @return Its parent, held; the node itself for a file system's root.
 */
vfs_node_t *vfs_node_parent(vfs_node_t *node);

/**
 * @brief Moves a node under another parent directory (rename): holds the new one and lets
 * go of the old one.
 *
 * @param node The node that moved.
 * @param parent Its new parent directory.
 */
void vfs_node_set_parent(vfs_node_t *node, vfs_node_t *parent);

/**
 * Get the next component of a path.
 *
 * @param path Pointer to the path string.
 * @param length Pointer to store the length of the next component.
 * @return Pointer to the start of the next component.
 */
const char *vfs_path_next(const char **path, size_t *length);

/**
 * @brief Mount the root of the virtual file system.
 *
 * @param root The root node to mount.
 */
void vfs_mount_root(vfs_node_t *root);

/**
 * @brief Allocate a new device ID for a file system.
 *
 * @return A unique device ID, never 0, boot time only (no lock)
 */
uint64_t vfs_dev_alloc(void);

/**
 * @brief Mount a file system at the specified path.
 *
 * @param path The path where the file system should be mounted.
 * @param root The root node of the file system to mount.
 * @return 0 on success, -errno on failure.
 */
int vfs_mount(const char *path, vfs_node_t *root);

/**
 * @brief Look up a node by its path.
 *
 * @param path The path to look up.
 * @param node Pointer to store the resulting node.
 * @return 0 on success, -errno on failure.
 */
int vfs_lookup(const char *path, vfs_node_t **node);

/**
 * @brief Look up a node by its path without following a symlink in the last name
 * (lstat's lookup); links before it are followed, and so is "link/".
 *
 * @param path The path to look up.
 * @param node Pointer to store the resulting node (a VFS_SYMLINK node for a link).
 * @return 0 on success, -errno on failure.
 */
int vfs_lookup_link(const char *path, vfs_node_t **node);

/**
 * @brief Read a symlink's target.
 *
 * @param link The symlink.
 * @param buffer Receives up to size bytes, not '\0'-terminated.
 * @param size The buffer's size.
 * @return The bytes copied, or -EINVAL if the node is not a symlink.
 */
long vfs_readlink(vfs_node_t *link, char *buffer, size_t size);

/**
 * @brief The current directory's absolute path, rebuilt by walking up: each
 * directory's name is the entry in its parent's listing with its inode number.
 *
 * @param buffer Receives the path, '\0'-terminated.
 * @param size The buffer's size.
 * @return The path's length with its '\0', -ENOENT if the directory (or one
 *         above it) was removed, -ENAMETOOLONG if size is too small, or the
 *         listing's error.
 */
int vfs_getcwd(char *buffer, size_t size);

/**
 * @brief Read data from a node.
 *
 * @param node The node to read from.
 * @param buffer The buffer to store the read data.
 * @param count The number of bytes to read.
 * @param offset The offset within the node to start reading from.
 * @return The number of bytes read on success, -errno on failure.
 */
long vfs_read(vfs_node_t *node, void *buffer, size_t count, uint64_t offset);

/**
 * @brief Write data to a node.
 *
 * @param node The node to write to.
 * @param buffer The buffer containing the data to write.
 * @param count The number of bytes to write.
 * @param offset The offset within the node to start writing to.
 * @return The number of bytes written on success, -errno on failure.
 */
long vfs_write(vfs_node_t *node, const void *buffer, size_t count, uint64_t offset);

/**
 * @brief Truncate a file to the specified size.
 *
 * @param file The file to truncate.
 * @param size The new size of the file.
 * @return 0 on success, -errno on failure.
 */
int vfs_truncate(vfs_node_t *file, uint64_t size);

/**
 * @brief Change a node's metadata: the fields attributes->which names, and its ctime to now.
 *
 * @param node The node.
 * @param attributes What changes (which 0: nothing does, not even ctime).
 * @return 0, -EROFS where the file system can't change it, or -errno.
 */
int vfs_set_attributes(vfs_node_t *node, const vfs_attributes_t *attributes);

/**
 * @brief Read a directory entry at a given index.
 *
 * @param dir The directory node to read from.
 * @param index The index of the directory entry to read.
 * @param entry Pointer to store the resulting directory entry.
 * @return 1 if an entry is read, 0 if past the last entry, -errno on failure.
 */
int vfs_readdir(vfs_node_t *dir, uint64_t index, vfs_dirent_t *entry);

/**
 * @brief Get the status of a VFS node.
 *
 * @param node The node to get the status of.
 * @param stat Pointer to store the resulting status.
 */
void vfs_stat(vfs_node_t *node, struct mihos_stat *stat);

/**
 * @brief Fill a buffer with directory records (struct mihos_dirent), starting at the file's offset.
 *
 * The caller holds file->position_lock and stores *next in file->offset once the
 * records reached their destination, so a failed copy loses no entries.
 *
 * @param file An open directory.
 * @param buffer Where the records go (zeroed by the caller: padding is copied out too).
 * @param size The buffer's size.
 * @param next Receives the index of the first entry not returned.
 * @return Bytes written, 0 at the end, -EINVAL if the first record does not fit, or -errno.
 */
long vfs_file_getdents(struct file *file, void *buffer, size_t size, uint64_t *next);

/**
 * @brief Read the entire contents of a file into memory.
 *
 * @param path The path to the file.
 * @param data Pointer to store the allocated buffer containing the file data.
 * @param size Pointer to store the size of the file data.
 * @return 0 on success, -errno on failure.
 */
int vfs_read_file(const char *path, void **data, size_t *size);

/**
 * @brief Open a file by its path.
 *
 * @param path The path to the file.
 * @param flags The flags for opening the file.
 * @param mode The permissions of a file created by O_CREAT (07777); ignored otherwise.
 * @param file Pointer to store the resulting file object.
 * @return 0 on success, -errno on failure.
 */
int vfs_open(const char *path, int flags, uint32_t mode, struct file **file);

/**
 * @brief Remove a file specified by its path.
 *
 * @param path The path to the file to remove.
 * @return 0 on success, -errno on failure.
 */
int vfs_unlink(const char *path);

/**
 * @brief Create a directory at the specified path.
 *
 * @param path The path to the directory to create.
 * @param mode The permissions for the new directory (07777).
 * @return 0 on success, -errno on failure.
 */
int vfs_mkdir(const char *path, uint32_t mode);

/**
 * @brief Make a symlink at path holding target (POSIX symlink). The target is not looked up:
 * it may name nothing yet.
 *
 * @param target What the link holds.
 * @param path Where the link goes.
 * @return 0, -EEXIST (the name is taken, a dangling link too), -ENOENT (an empty target, a
 *         missing directory, a path ending in '/'), -ENOTDIR, -EROFS, or -errno.
 */
int vfs_symlink(const char *target, const char *path);

/**
 * @brief Remove a directory at the specified path.
 *
 * @param path The path to the directory to remove.
 * @return 0 on success, -errno on failure.
 */
int vfs_rmdir(const char *path);

/**
 * @brief Rename a file or directory: old_path's entry gets the name new_path,
 * replacing what new_path names (POSIX rename).
 *
 * @param old_path The current path.
 * @param new_path The new path.
 * @return 0 on success, -errno on failure.
 */
int vfs_rename(const char *old_path, const char *new_path);

#endif /* _FS_VFS_H_ */