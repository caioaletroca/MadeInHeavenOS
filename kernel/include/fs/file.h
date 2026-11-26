#ifndef _FS_FILE_H_
#define _FS_FILE_H_

#include <stdint.h>
#include <stddef.h>
#include <sched/spinlock.h>
#include <sched/sync.h>

struct file;
struct vfs_node;

typedef struct file_ops
{
    long (*read)(struct file *file, char *buf, size_t count);
    long (*write)(struct file *file, const char *buf, size_t count);
    long (*ioctl)(struct file *file, unsigned long request, void *arg);

    // Release is called without locks held, once, after the last reference is dropped.
    void (*release)(struct file *file);
} file_ops_t;

#define FILE_READ (1u << 0)   // O_RDONLY or O_RDWR
#define FILE_WRITE (1u << 1)  // O_WRONLY or O_RDWR
#define FILE_APPEND (1u << 2) // O_APPEND: writes go to the end, wherever the offset is

typedef struct file
{
    const file_ops_t *ops;
    unsigned int flags;
    unsigned int refs; // Protected by the file's lock.
    spinlock_t lock;
    void *private;

    struct vfs_node *node; // the file it reads (one reference), NULL for devices like the console
    uint64_t offset;       // next byte read; protected by position_lock
    mutex_t position_lock; // held across a read and its offset update
} file_t;

/**
 * Create a new file object.
 *
 * @param ops The file operations for the new file.
 * @param flags The flags for the new file.
 * @param private The private data associated with the new file.
 * @return A pointer to the newly created file object.
 */
file_t *file_create(const file_ops_t *ops, unsigned int flags, void *private);

/**
 * Increment the reference count of a file object.
 *
 * @param file The file object to increment the reference count for.
 * @return The same file object with an incremented reference count.
 */
file_t *file_get(file_t *file);

/**
 * Decrement the reference count of a file object.
 *
 * @param file The file object to decrement the reference count for.
 */
void file_put(file_t *file);

/**
 * @brief file_put for release_with: puts the file the variable holds, if any.
 *
 * @param file The variable (a file_t *, NULL when it holds nothing).
 */
static inline void file_put_ref(file_t **file)
{
    file_put(*file);
}

#endif /* _FS_FILE_H_ */