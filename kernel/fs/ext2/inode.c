#include "internal.h"
#include <mihos/errno.h>
#include <mihos/stat.h>
#include <mm/kmalloc.h>
#include <string.h>
#include <cleanup.h>

// ---- Inodes and nodes: where an inode lives, reading it into a node, writing it back; the ops tables ----

static const vfs_node_ops_t ext2_ops = {
    .lookup = ext2_lookup,
    .read = ext2_read,
    .readlink = ext2_readlink,
    .write = ext2_write,
    .readdir = ext2_readdir,
    .truncate = ext2_truncate,
    .set_attributes = ext2_set_attributes,
    .create = ext2_create,
    .rename = ext2_rename,
    .unlink = ext2_unlink,
    .mkdir = ext2_mkdir,
    .symlink = ext2_symlink,
    .rmdir = ext2_rmdir,
    .release = ext2_release,
};

static const vfs_node_ops_t ext2_read_only_ops = {
    .lookup = ext2_lookup,
    .read = ext2_read,
    .readlink = ext2_readlink,
    .readdir = ext2_readdir,
    .release = ext2_release,
};

/**
 * @brief Where an inode is on the disk: its group's part of the inode table, then its slot
 *
 * @param volume: The ext2 filesystem
 * @param ino: The inode number (1-based, already checked)
 * @return The byte offset of the inode on the disk
 */
uint64_t ext2_inode_byte(const ext2_volume_t *volume, uint32_t ino)
{
    uint32_t group = (ino - 1) / volume->inodes_per_group;
    uint64_t slot = (ino - 1) % volume->inodes_per_group;
    return (uint64_t)volume->group_table[group].bg_inode_table * volume->block_size + slot * volume->inode_size;
}

/**
 * @brief Store an ext2 node's size and block map (i_size, i_size_high, i_block, i_blocks)
 * back into its inode on disk.
 *
 * @param n: The ext2 node to store
 * @return int: 0 on success, negative error code on failure
 */
int ext2_inode_store(ext2_node_t *n)
{
    ext2_volume_t *volume = n->volume;
    uint64_t byte = ext2_inode_byte(n->volume, n->ino);
    uint32_t size = (uint32_t)n->base.size;
    uint32_t size_high = (uint32_t)(n->base.size >> 32);

    int ret = ext2_disk_write(volume, byte + offsetof(ext2_inode_t, i_size), &size, sizeof(size));
    if (ret == 0)
        ret = ext2_disk_write(volume, byte + offsetof(ext2_inode_t, i_blocks), &n->blocks, sizeof(n->blocks));
    if (ret == 0)
        ret = ext2_disk_write(volume, byte + offsetof(ext2_inode_t, i_block), &n->block, sizeof(n->block));
    if (ret == 0 && n->base.type == VFS_FILE)
        ret = ext2_disk_write(volume, byte + offsetof(ext2_inode_t, i_size_high), &size_high, sizeof(size_high));

    return ret;
}

/**
 * @brief Get an inode from the ext2 filesystem
 *
 * @param volume: The ext2 filesystem structure
 * @param ino: The inode number to get
 * @param parent: The parent VFS node
 * @param out: Pointer to store the resulting VFS node
 * @return 0 on success, negative error code on failure
 */
int ext2_node_get(ext2_volume_t *volume, uint32_t ino, vfs_node_t *parent, vfs_node_t **out)
{
    if (ino == 0 || ino > volume->inodes_count)
        return -EIO;

    guard(mutex, &volume->lock);

    hlist_head_t *bucket = &volume->nodes[hash_64(ino, EXT2_NODE_HASH_BITS)];
    hlist_node_t *pos;
    hlist_for_each(pos, bucket)
    {
        ext2_node_t *cached = hlist_container(pos, ext2_node_t, cache_link);
        if (cached->ino != ino)
            continue;

        if (vfs_node_tryget(&cached->base))
        {
            *out = &cached->base;
            return 0;
        }

        // At 0 references: its release is on the way; take it out, read a fresh one
        hlist_remove(&cached->cache_link);
        break;
    }

    // Where the inode is (ext2_inode_byte): the ext2 block holding it, then its place in that block
    uint64_t byte = ext2_inode_byte(volume, ino);
    uint32_t block = (uint32_t)(byte / volume->block_size);

    block_cache_buf_t *lease;
    const uint8_t *data;
    int ret = ext2_block_get(volume, block, &lease, &data);
    if (ret < 0)
        return ret;

    ext2_inode_t inode;
    memcpy(&inode, data + byte % volume->block_size, sizeof(inode));
    block_cache_put(lease);

    vfs_node_type_t type;
    switch (inode.i_mode & EXT2_S_IFMT)
    {
    case EXT2_S_IFREG:
        type = VFS_FILE;
        break;
    case EXT2_S_IFDIR:
        type = VFS_DIRECTORY;
        break;
    case EXT2_S_IFLNK:
        type = VFS_SYMLINK;
        break;
    default:
        return -ENOENT;
    }

    ext2_node_t *n = kzalloc(sizeof(*n));
    if (n == NULL)
        return -ENOMEM;

    vfs_node_init(&n->base, type, volume->read_only ? &ext2_read_only_ops : &ext2_ops);
    n->base.ino = ino;
    n->base.dev = volume->dev;
    n->base.mode = inode.i_mode & 07777;
    n->base.uid = inode.i_uid | (uint32_t)inode.i_uid_high << 16;
    n->base.gid = inode.i_gid | (uint32_t)inode.i_gid_high << 16;
    n->base.atime = inode.i_atime;
    n->base.mtime = inode.i_mtime;
    n->base.ctime = inode.i_ctime;
    n->base.nlink = inode.i_links_count;
    n->base.size = inode.i_size;
    if (type == VFS_FILE)
        n->base.size |= (uint64_t)inode.i_size_high << 32; // large_file: sizes past 4 GiB

    // ".." of the root is the root itself (the VFS steps out of mounts through mount_point)
    n->base.parent = parent != NULL ? parent : &n->base;
    if (parent != NULL)
        vfs_node_get(parent); // a child keeps its directory alive, so ".." stays valid

    n->volume = volume;
    n->ino = ino;
    n->blocks = inode.i_blocks;
    n->flags = inode.i_flags;
    memcpy(n->block, inode.i_block, sizeof(n->block));
    mutex_init(&n->lock);
    hlist_insert(bucket, &n->cache_link);

    *out = &n->base;
    return 0;
}

/**
 * @brief Store a node's link count (base.nlink) into its inode's i_links_count
 *
 * @param node: The ext2 node; the caller holds node->lock
 * @return 0 on success, negative error code on failure
 */
int ext2_links_store(ext2_node_t *node)
{
    uint16_t links = (uint16_t)node->base.nlink;
    return ext2_disk_write(node->volume,
                           ext2_inode_byte(node->volume, node->ino) + offsetof(ext2_inode_t, i_links_count),
                           &links,
                           sizeof(links));
}

// i_atime, i_ctime and i_mtime are neighbours (bytes 8, 12, 16): stored with one write
_Static_assert(offsetof(ext2_inode_t, i_ctime) == offsetof(ext2_inode_t, i_atime) + 4 &&
                   offsetof(ext2_inode_t, i_mtime) == offsetof(ext2_inode_t, i_atime) + 8,
               "ext2 inode times layout");

/**
 * @brief Store a node's three times into its inode, in the disk's order: atime, ctime, mtime
 *
 * @param node: The ext2 node; the caller holds node->lock
 * @return 0 on success, negative error code on failure
 */
int ext2_times_store(ext2_node_t *node)
{
    uint32_t times[3] = {
        (uint32_t)node->base.atime,
        (uint32_t)node->base.ctime,
        (uint32_t)node->base.mtime};
    return ext2_disk_write(node->volume,
                           ext2_inode_byte(node->volume, node->ino) + offsetof(ext2_inode_t, i_atime),
                           times,
                           sizeof(times));
}

/**
 * @brief Store a node's mode (its type and permissions) into its inode
 *
 * @param node: The ext2 node; the caller holds node->lock
 * @return 0 on success, negative error code on failure
 */
static int ext2_mode_store(ext2_node_t *node)
{
    uint16_t type = EXT2_S_IFREG;
    if (node->base.type == VFS_DIRECTORY)
        type = EXT2_S_IFDIR;
    else if (node->base.type == VFS_SYMLINK)
        type = EXT2_S_IFLNK;

    uint16_t mode = (uint16_t)(type | node->base.mode);
    return ext2_disk_write(
        node->volume,
        ext2_inode_byte(node->volume, node->ino) + offsetof(ext2_inode_t, i_mode),
        &mode,
        sizeof(mode));
}

/**
 * @brief Store a node's owner and group into its inode: the low halves are apart, the high
 * halves are neighbours
 *
 * @param node: The ext2 node; the caller holds node->lock
 * @return 0 on success, negative error code on failure
 */
static int ext2_owner_store(ext2_node_t *node)
{
    uint64_t byte = ext2_inode_byte(node->volume, node->ino);
    uint16_t uid = (uint16_t)node->base.uid;
    uint16_t gid = (uint16_t)node->base.gid;
    uint16_t high[2] = {(uint16_t)(node->base.uid >> 16), (uint16_t)(node->base.gid >> 16)};

    return_on_error(ext2_disk_write(node->volume, byte + offsetof(ext2_inode_t, i_uid), &uid, sizeof(uid)));
    return_on_error(ext2_disk_write(node->volume, byte + offsetof(ext2_inode_t, i_gid), &gid, sizeof(gid)));
    return ext2_disk_write(node->volume, byte + offsetof(ext2_inode_t, i_uid_high), high, sizeof(high));
}

/**
 * @brief Change a node's metadata (the set_attributes op): the fields attributes->which
 * names, and ctime. A file's new owner or group clears its set-id bits
 *
 * @param node: The node
 * @param attributes: What changes (ctime always)
 * @return 0 or -errno
 */
int ext2_set_attributes(vfs_node_t *node, const vfs_attributes_t *attributes)
{
    ext2_node_t *n = EXT2_NODE(node);
    guard(mutex, &n->lock);

    uint32_t which = attributes->which;
    if (which & VFS_SET_ATIME)
        node->atime = attributes->atime;
    if (which & VFS_SET_MTIME)
        node->mtime = attributes->mtime;
    if (which & VFS_SET_UID)
        node->uid = attributes->uid;
    if (which & VFS_SET_GID)
        node->gid = attributes->gid;

    if (which & VFS_SET_MODE)
        node->mode = attributes->mode;
    else if ((which & (VFS_SET_UID | VFS_SET_GID)) && node->type == VFS_FILE)
    {
        // A program must not keep its set-id bits under a new owner (as Linux, root included).
        // Set-group-id without group execute means something else: it stays
        node->mode &= ~MIHOS_S_ISUID;
        if (node->mode & MIHOS_S_IXGRP)
            node->mode &= ~MIHOS_S_ISGID;
    }
    node->ctime = attributes->ctime;

    if (which & (VFS_SET_UID | VFS_SET_GID))
        return_on_error(ext2_owner_store(n));
    if (which & (VFS_SET_MODE | VFS_SET_UID | VFS_SET_GID))
        return_on_error(ext2_mode_store(n));
    return ext2_times_store(n);
}