#define _GNU_SOURCE // AT_EMPTY_PATH is a Linux extension: <fcntl.h> shows it only with this
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <test.h>

/*
 * The ext2 test disk (disk.img) mounted on /mnt, from user space: listings,
 * stat, reads through open/lseek/read (big.txt across direct, single and
 * double indirect blocks, the sparse file's hole), overwrites in place,
 * creating and removing names, renames, setting times, symlinks (followed,
 * read and made), permissions, owners and the umask, the empty path, and what
 * is refused.
 */

#define MNT "/mnt"
#define BIG_LINES 38400
#define BIG_SIZE (BIG_LINES * 8) // lines "%07d\n": byte offset = 8 * line
#define SPARSE_SIZE 16387
#define LONG_NAME_LENGTH 255

static char long_name[LONG_NAME_LENGTH + 1];
static char long_path[sizeof(MNT "/") + LONG_NAME_LENGTH];
static char big[BIG_SIZE + 1];

// read() moves at most one 256-byte chunk per call: loop until count bytes or the end
static ssize_t read_full(int fd, void *buffer, size_t count)
{
    size_t done = 0;
    while (done < count)
    {
        ssize_t n = read(fd, (char *)buffer + done, count - done);
        if (n < 0)
            return -1;
        if (n == 0)
            break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

static int line_ok(const char *p, unsigned int line)
{
    unsigned int value = 0;
    for (int i = 0; i < 7; i++)
    {
        if (p[i] < '0' || p[i] > '9')
            return 0;
        value = value * 10 + (unsigned int)(p[i] - '0');
    }
    return p[7] == '\n' && value == line;
}

// A whole small file equals `text`
static void expect_text(const char *path, const char *text)
{
    char buffer[64];
    int fd = open(path, O_RDONLY);
    CHECK(fd >= 0);
    if (fd < 0)
        return;
    ssize_t n = read_full(fd, buffer, sizeof(buffer));
    CHECK(n == (ssize_t)strlen(text) && memcmp(buffer, text, (size_t)n) == 0);
    close(fd);
}

static void test_listing(void)
{
    static const char *const names[] = {".", "..", "lost+found", long_name, "big.txt",
                                         "docs", "empty", "grow", "hello.txt", "link", "sparse"};
    static const unsigned char types[] = {DT_DIR, DT_DIR, DT_DIR, DT_REG, DT_REG, DT_DIR,
                                          DT_REG, DT_DIR, DT_REG, DT_LNK, DT_REG};
    const int count = sizeof(names) / sizeof(names[0]);

    DIR *dir = opendir(MNT);
    CHECK(dir != NULL);
    if (dir == NULL)
        return;

    int i = 0, in_order = 1;
    ino_t hello_ino = 0;
    errno = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL)
    {
        if (i < count)
            in_order = in_order && strcmp(entry->d_name, names[i]) == 0 && entry->d_type == types[i];
        if (i < 2)
            in_order = in_order && entry->d_ino == 2; // "." and ".." of the root: inode 2
        if (i >= count || !in_order)
            printf("listing: entry %d is \"%s\" (type %d)\n", i, entry->d_name, entry->d_type);
        if (strcmp(entry->d_name, "hello.txt") == 0)
            hello_ino = entry->d_ino;
        i++;
    }
    CHECK(errno == 0); // the end, not an error
    CHECK(i == count && in_order);
    closedir(dir);

    struct stat st;
    CHECK(stat(MNT "/hello.txt", &st) == 0 && st.st_ino == hello_ino);

    // A nested directory, and ".." inside the file system
    dir = opendir(MNT "/docs/deep/nested");
    CHECK(dir != NULL);
    if (dir != NULL)
    {
        int files = 0;
        while ((entry = readdir(dir)) != NULL)
            files += strcmp(entry->d_name, "file.txt") == 0 && entry->d_type == DT_REG;
        CHECK(files == 1);
        closedir(dir);
    }

    // Out of the mount through ".."
    dir = opendir(MNT "/..");
    CHECK(dir != NULL);
    if (dir != NULL)
    {
        int usr = 0;
        while ((entry = readdir(dir)) != NULL)
            usr += strcmp(entry->d_name, "usr") == 0;
        CHECK(usr == 1);
        closedir(dir);
    }
}

static void test_stat(void)
{
    struct stat mnt, root, dev, hello, again, big_st, empty;
    CHECK(stat(MNT, &mnt) == 0 && stat("/", &root) == 0 && stat("/dev", &dev) == 0);
    CHECK(S_ISDIR(mnt.st_mode) && (mnt.st_mode & 07777) == 0755);
    CHECK(mnt.st_ino == 2);
    CHECK(mnt.st_nlink == 5); // ".", the entry in its parent, and ".." of lost+found, docs and grow
    CHECK(mnt.st_dev != root.st_dev && mnt.st_dev != dev.st_dev && mnt.st_dev != 0);
    CHECK(mnt.st_mtime >= 1700000000);

    CHECK(stat(MNT "/hello.txt", &hello) == 0 && S_ISREG(hello.st_mode) && hello.st_nlink == 1);
    CHECK(hello.st_size == 21 && hello.st_dev == mnt.st_dev);
    CHECK(stat(MNT "/docs/deep/../../hello.txt", &again) == 0 && again.st_ino == hello.st_ino);

    CHECK(stat(MNT "/big.txt", &big_st) == 0 && big_st.st_size == BIG_SIZE && (big_st.st_mode & 07777) == 0644);
    CHECK(stat(MNT "/empty", &empty) == 0 && empty.st_size == 0);

    // fstat of the open file says the same
    int fd = open(MNT "/big.txt", O_RDONLY);
    CHECK(fd >= 0);
    struct stat opened;
    memset(&opened, 0, sizeof(opened));
    memset(&big_st, 0, sizeof(big_st));
    CHECK(stat(MNT "/big.txt", &big_st) == 0 && fstat(fd, &opened) == 0);
    CHECK(memcmp(&big_st, &opened, sizeof(opened)) == 0);
    close(fd);
}

static void test_reads(void)
{
    expect_text(MNT "/hello.txt", "Hello from the disk!\n");
    expect_text(MNT "/docs/deep/nested/file.txt", "Three directories down.\n");
    expect_text(long_path, "The longest name.\n");

    int fd = open(MNT "/empty", O_RDONLY);
    char byte = 'x';
    CHECK(fd >= 0 && read(fd, &byte, 1) == 0 && byte == 'x');
    close(fd);

    // big.txt whole, through 256-byte reads: every line in its place
    fd = open(MNT "/big.txt", O_RDONLY);
    CHECK(fd >= 0);
    if (fd < 0)
        return;
    big[BIG_SIZE] = 'x';
    CHECK(read_full(fd, big, BIG_SIZE + 1) == BIG_SIZE && big[BIG_SIZE] == 'x');
    int lines_ok = 1;
    for (unsigned int line = 0; line < BIG_LINES; line++)
        lines_ok = lines_ok && line_ok(big + 8 * line, line);
    CHECK(lines_ok);
    CHECK(read(fd, &byte, 1) == 0);

    // Seeking: a line in each kind of block, the end
    static const unsigned int lines[] = {0, 127, 128, 1535, 1536, 34303, 34304, 38399};
    for (unsigned int i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
    {
        char text[8];
        CHECK(lseek(fd, (off_t)lines[i] * 8, SEEK_SET) == (off_t)lines[i] * 8);
        CHECK(read(fd, text, 8) == 8 && line_ok(text, lines[i]));
    }
    CHECK(lseek(fd, 0, SEEK_END) == BIG_SIZE);
    char tail[16];
    CHECK(lseek(fd, BIG_SIZE - 5, SEEK_SET) == BIG_SIZE - 5 && read(fd, tail, sizeof(tail)) == 5);
    CHECK(memcmp(tail, "8399\n", 5) == 0);
    close(fd);

    // The sparse file: its hole reads as zeros
    fd = open(MNT "/sparse", O_RDONLY);
    CHECK(fd >= 0);
    memset(big, 'x', SPARSE_SIZE + 1);
    CHECK(read_full(fd, big, SPARSE_SIZE + 1) == SPARSE_SIZE);
    CHECK(memcmp(big, "start", 5) == 0 && memcmp(big + 16384, "end", 3) == 0 && big[SPARSE_SIZE] == 'x');
    int zeros = 1;
    for (int i = 5; i < 16384; i++)
        zeros = zeros && big[i] == 0;
    CHECK(zeros);
    close(fd);
}

static ssize_t write_at(int fd, const void *buffer, size_t count, off_t offset)
{
    if (lseek(fd, offset, SEEK_SET) != offset)
        return -1;
    return write(fd, buffer, count);
}

/*
 * Overwriting a file in place: hello.txt changed through one fd and read back
 * through another, up to its end exactly, big.txt across the first
 * single-indirect block. All restored, sizes unchanged (growing is
 * test_grow's, on grow/user).
 */
static void test_writes(void)
{
    char buffer[64];
    static const char text[] = "Hello from the disk!\n";

    int fd = open(MNT "/hello.txt", O_RDWR);
    CHECK(fd >= 0);
    if (fd < 0)
        return;

    CHECK(write_at(fd, "HELLO", 5, 0) == 5);
    CHECK(lseek(fd, 0, SEEK_CUR) == 5);
    int other = open(MNT "/hello.txt", O_RDONLY);
    CHECK(other >= 0);
    memset(buffer, 0, sizeof(buffer));
    CHECK(read_full(other, buffer, sizeof(buffer)) == (ssize_t)strlen(text));
    CHECK(memcmp(buffer, "HELLO from the disk!\n", strlen(text)) == 0);
    close(other);

    // Up to the end exactly (nothing past it: hello.txt must keep its size); 0 bytes 0
    CHECK(write_at(fd, "DISK!\n", 6, 15) == 6);
    CHECK(lseek(fd, 0, SEEK_CUR) == (off_t)strlen(text));
    CHECK(write(fd, "x", 0) == 0);

    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == (off_t)strlen(text));
    CHECK(write_at(fd, text, strlen(text), 0) == (ssize_t)strlen(text));
    close(fd);
    expect_text(MNT "/hello.txt", text);

    // Write-only, in the middle of big.txt: across the end of the direct blocks
    fd = open(MNT "/big.txt", O_WRONLY);
    CHECK(fd >= 0);
    CHECK(write_at(fd, "9999999\n8888888\n", 16, 1535 * 8) == 16);
    errno = 0;
    CHECK(read(fd, buffer, 1) == -1 && errno == EBADF);
    close(fd);
    fd = open(MNT "/big.txt", O_RDONLY);
    CHECK(fd >= 0);
    CHECK(lseek(fd, 1534 * 8, SEEK_SET) == 1534 * 8 && read_full(fd, buffer, 32) == 32);
    CHECK(line_ok(buffer, 1534) && memcmp(buffer + 8, "9999999\n8888888\n", 16) == 0 && line_ok(buffer + 24, 1537));
    close(fd);
    fd = open(MNT "/big.txt", O_WRONLY);
    CHECK(fd >= 0);
    CHECK(write_at(fd, "0001535\n0001536\n", 16, 1535 * 8) == 16);
    close(fd);
}

/*
 * Growing a file (grow/user: empty on the test disk, no other test reads it)
 * through write(): one write() of 3000 bytes (several chunks and blocks), an
 * append at SEEK_END, and a write far past the end leaving a hole of zeros.
 */
static void test_grow(void)
{
    static char data[3000], back[10100];
    for (size_t i = 0; i < sizeof(data); i++)
        data[i] = (char)('a' + i % 26);

    int fd = open(MNT "/grow/user", O_RDWR);
    CHECK(fd >= 0);
    if (fd < 0)
        return;

    CHECK(write(fd, data, sizeof(data)) == (ssize_t)sizeof(data));
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == (off_t)sizeof(data));

    CHECK(lseek(fd, 0, SEEK_END) == (off_t)sizeof(data));
    CHECK(write(fd, "end", 3) == 3);
    CHECK(fstat(fd, &st) == 0 && st.st_size == (off_t)sizeof(data) + 3);

    int other = open(MNT "/grow/user", O_RDONLY);
    CHECK(other >= 0);
    CHECK(read_full(other, back, sizeof(back)) == (ssize_t)sizeof(data) + 3);
    CHECK(memcmp(back, data, sizeof(data)) == 0 && memcmp(back + sizeof(data), "end", 3) == 0);

    // Far past the end: the file grows to it, the gap reads as zeros
    CHECK(write_at(fd, "far", 3, 10000) == 3);
    CHECK(fstat(fd, &st) == 0 && st.st_size == 10003);
    CHECK(lseek(other, sizeof(data) + 3, SEEK_SET) == (off_t)sizeof(data) + 3);
    CHECK(read_full(other, back, sizeof(back)) == 10003 - (ssize_t)sizeof(data) - 3);
    int zeros = 1;
    for (int i = 0; i < 10000 - (int)sizeof(data) - 3; i++)
        zeros = zeros && back[i] == 0;
    CHECK(zeros && memcmp(back + 10000 - sizeof(data) - 3, "far", 3) == 0);
    close(other);
    close(fd);
}

/*
 * Truncating (grow/user, 10003 bytes after test_grow): ftruncate down and up
 * (a hole), truncate by path, O_TRUNC (ignored without write access), and
 * what is refused: a read-only fd and a negative length (EINVAL), a directory
 * (EISDIR), a device (EINVAL), the initrd (EROFS), a missing path (ENOENT).
 */
static void test_truncate(void)
{
    static char back[5100];
    struct stat st;

    int fd = open(MNT "/grow/user", O_RDWR);
    CHECK(fd >= 0);
    if (fd < 0)
        return;

    CHECK(ftruncate(fd, 3003) == 0);
    CHECK(fstat(fd, &st) == 0 && st.st_size == 3003);
    CHECK(lseek(fd, 2990, SEEK_SET) == 2990 && read_full(fd, back, 100) == 13);
    CHECK(memcmp(back + 10, "end", 3) == 0);

    // Up: the new part reads as zeros; the offset never moves
    CHECK(lseek(fd, 7, SEEK_SET) == 7);
    CHECK(ftruncate(fd, 5000) == 0 && lseek(fd, 0, SEEK_CUR) == 7);
    CHECK(lseek(fd, 3003, SEEK_SET) == 3003 && read_full(fd, back, sizeof(back)) == 5000 - 3003);
    int zeros = 1;
    for (int i = 0; i < 5000 - 3003; i++)
        zeros = zeros && back[i] == 0;
    CHECK(zeros);

    CHECK(truncate(MNT "/grow/user", 100) == 0);
    CHECK(stat(MNT "/grow/user", &st) == 0 && st.st_size == 100);
    close(fd);

    // O_TRUNC: empties a file opened for writing, is ignored for one opened read-only
    fd = open(MNT "/grow/user", O_RDONLY | O_TRUNC);
    CHECK(fd >= 0 && fstat(fd, &st) == 0 && st.st_size == 100);
    errno = 0;
    CHECK(ftruncate(fd, 0) == -1 && errno == EINVAL); // not open for writing
    close(fd);
    fd = open(MNT "/grow/user", O_WRONLY | O_TRUNC);
    CHECK(fd >= 0 && fstat(fd, &st) == 0 && st.st_size == 0);
    errno = 0;
    CHECK(ftruncate(fd, -1) == -1 && errno == EINVAL);
    close(fd);

    errno = 0;
    CHECK(truncate(MNT "/docs", 0) == -1 && errno == EISDIR);
    errno = 0;
    CHECK(truncate("/dev/null", 0) == -1 && errno == EINVAL);
    if (!test_root_on_disk()) // on the disk's root it would truncate this very test
    {
        errno = 0;
        CHECK(truncate("/usr/tests/ext2", 0) == -1 && errno == EROFS);
    }
    errno = 0;
    CHECK(truncate(MNT "/nope", 0) == -1 && errno == ENOENT);
}

/*
 * Creating from user space (in grow/, after the kernel's creates): open with
 * O_CREAT | O_EXCL and a mode, stat of the new file, EEXIST for a second O_EXCL,
 * creat emptying an existing file without changing its mode, and the refusals:
 * EISDIR (a trailing '/'), ENOENT (a missing parent), EEXIST (O_EXCL through the
 * symlink to hello.txt), EROFS.
 */
static void test_create(void)
{
    struct stat st;
    int fd = open(MNT "/grow/made", O_WRONLY | O_CREAT | O_EXCL, 0600);
    CHECK(fd >= 0);
    CHECK(write(fd, "made in user space\n", 19) == 19);
    close(fd);
    CHECK(stat(MNT "/grow/made", &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 07777) == 0600);
    CHECK(st.st_size == 19 && st.st_nlink == 1);
    expect_text(MNT "/grow/made", "made in user space\n");

    errno = 0;
    CHECK(open(MNT "/grow/made", O_RDWR | O_CREAT | O_EXCL, 0600) == -1 && errno == EEXIST);

    fd = creat(MNT "/grow/made", 0644);
    CHECK(fd >= 0 && fstat(fd, &st) == 0 && st.st_size == 0 && (st.st_mode & 07777) == 0600);
    close(fd);

    errno = 0;
    CHECK(open(MNT "/grow/made/", O_WRONLY | O_CREAT, 0644) == -1 && errno == ENOTDIR);
    errno = 0;
    CHECK(open(MNT "/grow/newdir/", O_WRONLY | O_CREAT, 0644) == -1 && errno == EISDIR);
    errno = 0;
    CHECK(open(MNT "/nope/made", O_WRONLY | O_CREAT, 0644) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(open(MNT "/link", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST); // it leads to hello.txt
    if (!test_root_on_disk()) // the initrd is read-only
    {
        errno = 0;
        CHECK(creat("/usr/tests/made", 0644) == -1 && errno == EROFS);
    }
}

/*
 * Unlinking from user space: grow/made (test_create's) goes; a temp file is
 * unlinked right after its open and still reads and writes (st_nlink 0) until
 * its close. O_APPEND through two fds, one seeked back to 0: every write lands
 * at the end, the offset after it. The refusals: EISDIR, ENOTDIR (also the
 * symlink with a '/': followed to a file), ENOENT, EROFS.
 */
static void test_unlink(void)
{
    struct stat st;
    char buffer[32];

    CHECK(unlink(MNT "/grow/made") == 0);
    errno = 0;
    CHECK(stat(MNT "/grow/made", &st) == -1 && errno == ENOENT);

    int fd = open(MNT "/grow/temp", O_RDWR | O_CREAT | O_EXCL, 0600);
    CHECK(fd >= 0);
    CHECK(unlink(MNT "/grow/temp") == 0);
    CHECK(write(fd, "no name", 7) == 7 && lseek(fd, 0, SEEK_SET) == 0);
    CHECK(read_full(fd, buffer, sizeof(buffer)) == 7 && memcmp(buffer, "no name", 7) == 0);
    CHECK(fstat(fd, &st) == 0 && st.st_nlink == 0 && st.st_size == 7);
    close(fd);
    errno = 0;
    CHECK(open(MNT "/grow/temp", O_RDONLY) == -1 && errno == ENOENT);

    int first = open(MNT "/grow/log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    int second = open(MNT "/grow/log", O_WRONLY | O_APPEND);
    CHECK(first >= 0 && second >= 0);
    CHECK(write(first, "aaaa", 4) == 4 && write(second, "bbbb", 4) == 4);
    CHECK(lseek(first, 0, SEEK_SET) == 0 && write(first, "cccc", 4) == 4);
    CHECK(lseek(first, 0, SEEK_CUR) == 12);
    close(second);
    close(first);
    fd = open(MNT "/grow/log", O_RDONLY | O_APPEND);
    CHECK(fd >= 0 && read_full(fd, buffer, sizeof(buffer)) == 12 && memcmp(buffer, "aaaabbbbcccc", 12) == 0);
    close(fd);
    CHECK(unlink(MNT "/grow/log") == 0);

    errno = 0;
    CHECK(unlink(MNT "/docs") == -1 && errno == EISDIR);
    errno = 0;
    CHECK(unlink(MNT "/hello.txt/") == -1 && errno == ENOTDIR);
    errno = 0;
    CHECK(unlink(MNT "/nope") == -1 && errno == ENOENT);
    errno = 0;
    CHECK(unlink(MNT "/link/") == -1 && errno == ENOTDIR); // the '/' follows it, to a file
    if (!test_root_on_disk()) // on the disk's root it would delete this very test
    {
        errno = 0;
        CHECK(unlink("/usr/tests/ext2") == -1 && errno == EROFS);
    }
}

/*
 * The three times, in grow/ (seconds only, so a sleep(1) makes the next change
 * a later second). A create gives the file and its directory one time. A write
 * moves mtime and ctime, not atime. A read after a change moves atime, the next
 * one doesn't (relatime). ftruncate moves mtime and ctime. An unlink moves the
 * directory's two and the open file's ctime alone (its links changed, not its
 * bytes). mkdir and rmdir move the directory's.
 */
static void test_times(void)
{
    struct stat st, dir;
    char buffer[8];

    time_t start = time(NULL);
    int fd = open(MNT "/grow/clock", O_RDWR | O_CREAT | O_EXCL, 0600);
    CHECK(fd >= 0);
    CHECK(fstat(fd, &st) == 0);
    time_t made = st.st_mtime;
    CHECK(made >= start && made <= time(NULL));
    CHECK(st.st_atime == made && st.st_ctime == made);
    CHECK(st.st_mtim.tv_nsec == 0); // ext2 keeps seconds
    CHECK(stat(MNT "/grow", &dir) == 0 && dir.st_mtime == made && dir.st_ctime == made);

    // A write: the contents and the inode changed, nothing was read
    sleep(1);
    CHECK(write(fd, "tick", 4) == 4);
    CHECK(fstat(fd, &st) == 0);
    time_t written = st.st_mtime;
    CHECK(written > made && st.st_ctime == written && st.st_atime == made);

    // A read after the write moves atime; the next read, a second later, doesn't. The
    // first one waits a second too: an atime equal to mtime still counts as "not read since"
    sleep(1);
    CHECK(lseek(fd, 0, SEEK_SET) == 0 && read(fd, buffer, sizeof(buffer)) == 4);
    CHECK(fstat(fd, &st) == 0);
    time_t read_at = st.st_atime;
    CHECK(read_at > written && st.st_mtime == written);
    sleep(1);
    CHECK(lseek(fd, 0, SEEK_SET) == 0 && read(fd, buffer, sizeof(buffer)) == 4);
    CHECK(fstat(fd, &st) == 0 && st.st_atime == read_at);

    // ftruncate: mtime and ctime, atime stays
    CHECK(ftruncate(fd, 2) == 0);
    CHECK(fstat(fd, &st) == 0);
    time_t cut = st.st_mtime;
    CHECK(cut > written && st.st_ctime == cut && st.st_atime == read_at);

    // An unlink: the directory's names changed; the file's link count, not its bytes
    CHECK(unlink(MNT "/grow/clock") == 0);
    CHECK(stat(MNT "/grow", &dir) == 0 && dir.st_mtime >= cut && dir.st_ctime == dir.st_mtime);
    CHECK(fstat(fd, &st) == 0 && st.st_nlink == 0);
    CHECK(st.st_ctime == dir.st_mtime && st.st_mtime == cut);
    close(fd);

    // mkdir: the new directory and its parent share the time; rmdir moves the parent's again
    CHECK(mkdir(MNT "/grow/clockdir", 0755) == 0);
    struct stat child;
    CHECK(stat(MNT "/grow/clockdir", &child) == 0 && stat(MNT "/grow", &dir) == 0);
    CHECK(child.st_mtime >= cut && child.st_atime == child.st_mtime && child.st_ctime == child.st_mtime);
    CHECK(dir.st_mtime == child.st_mtime && dir.st_ctime == child.st_mtime);
    CHECK(rmdir(MNT "/grow/clockdir") == 0);
    CHECK(stat(MNT "/grow", &dir) == 0 && dir.st_mtime >= child.st_mtime && dir.st_ctime == dir.st_mtime);
}

/*
 * Directories from user space, in grow/: mkdir with a mode (stat: a directory, 2
 * links, the parent +1), a listing of just . and .., a file inside, rmdir refused
 * while it holds the file and accepted after, the parent's links back; the
 * errnos and their messages.
 */
static void test_dirs(void)
{
    struct stat st;
    CHECK(stat(MNT "/grow", &st) == 0 && st.st_nlink == 2);
    CHECK(mkdir(MNT "/grow/udir", 0700) == 0);
    CHECK(stat(MNT "/grow/udir", &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 07777) == 0700);
    CHECK(st.st_nlink == 2);
    CHECK(stat(MNT "/grow", &st) == 0 && st.st_nlink == 3);

    DIR *dir = opendir(MNT "/grow/udir");
    CHECK(dir != NULL);
    if (dir != NULL)
    {
        int entries = 0, dots = 0;
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL)
        {
            entries++;
            dots += strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0;
        }
        CHECK(entries == 2 && dots == 2);
        closedir(dir);
    }

    int fd = open(MNT "/grow/udir/inside", O_WRONLY | O_CREAT | O_EXCL, 0644);
    CHECK(fd >= 0 && write(fd, "x", 1) == 1);
    close(fd);
    errno = 0;
    CHECK(rmdir(MNT "/grow/udir") == -1 && errno == ENOTEMPTY);
    // (strerror's words are the libc's: C fixes none; mlibc adds the name, "(ENOTEMPTY)")
    CHECK(unlink(MNT "/grow/udir/inside") == 0 && rmdir(MNT "/grow/udir/") == 0);
    errno = 0;
    CHECK(stat(MNT "/grow/udir", &st) == -1 && errno == ENOENT);
    CHECK(stat(MNT "/grow", &st) == 0 && st.st_nlink == 2);

    errno = 0;
    CHECK(mkdir(MNT "/docs", 0755) == -1 && errno == EEXIST);
    if (!test_root_on_disk()) // the initrd is read-only
    {
        errno = 0;
        CHECK(mkdir("/usr/tests/udir", 0755) == -1 && errno == EROFS);
    }
    errno = 0;
    CHECK(rmdir(MNT "/hello.txt") == -1 && errno == ENOTDIR);
    errno = 0;
    CHECK(rmdir(MNT "/docs/.") == -1 && errno == EINVAL);
    errno = 0;
    CHECK(rmdir("/") == -1 && errno == EBUSY);
}

// A small file at path holding text
static void make_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    close(fd);
}

static nlink_t links(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? st.st_nlink : 0;
}

static ino_t inode(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? st.st_ino : 0;
}

// Nothing has the name path (stat, not access: mlibc has no Access sysdep yet)
static int missing(const char *path)
{
    struct stat st;
    errno = 0;
    return stat(path, &st) == -1 && errno == ENOENT;
}

// rename(old, new) fails with error
static int refused(const char *old_path, const char *new_path, int error)
{
    errno = 0;
    return rename(old_path, new_path) == -1 && errno == error;
}

/*
 * rename in grow/ra and grow/rb: a file in place, into the other directory,
 * onto another file (still open, so its bytes outlive its name), onto itself; a
 * directory moved with a file inside, its ".." and the links following it, the
 * process inside it while it moves (getcwd follows), onto an empty directory;
 * then every refusal. grow is left as it was.
 */
static void test_rename(void)
{
#define RA MNT "/grow/ra"
#define RB MNT "/grow/rb"
    char buffer[64];

    CHECK(mkdir(RA, 0755) == 0 && mkdir(RB, 0755) == 0);
    make_file(RA "/f", "one");
    ino_t file = inode(RA "/f");

    // A file: a new name in place, then in the other directory; the inode stays
    CHECK(rename(RA "/f", RA "/g") == 0);
    CHECK(missing(RA "/f"));
    CHECK(inode(RA "/g") == file);
    CHECK(rename(RA "/g", RB "/g") == 0);
    expect_text(RB "/g", "one");
    CHECK(links(RA) == 2 && links(RB) == 2); // a file's move changes no directory's links

    // Onto another file: replaced in one step; an open copy keeps the old bytes, with no name
    make_file(RB "/h", "two");
    int old = open(RB "/h", O_RDONLY);
    CHECK(old >= 0);
    CHECK(rename(RB "/g", RB "/h") == 0);
    CHECK(missing(RB "/g"));
    expect_text(RB "/h", "one");
    struct stat st;
    CHECK(fstat(old, &st) == 0 && st.st_nlink == 0);
    CHECK(read_full(old, buffer, sizeof(buffer)) == 3 && memcmp(buffer, "two", 3) == 0);
    close(old);

    // Onto itself: nothing happens
    CHECK(rename(RB "/h", RB "/h") == 0);
    expect_text(RB "/h", "one");

    // A directory: its contents come along, ".." names the new parent, the link moves
    CHECK(mkdir(RA "/d", 0755) == 0);
    make_file(RA "/d/inside", "in");
    CHECK(links(RA) == 3);
    CHECK(rename(RA "/d", RB "/d") == 0);
    CHECK(links(RA) == 2 && links(RB) == 3);
    expect_text(RB "/d/inside", "in");
    CHECK(inode(RB "/d/..") == inode(RB));

    // Moved while this process is inside it: getcwd and ".." follow
    char start[128], here[128];
    CHECK(getcwd(start, sizeof(start)) != NULL);
    CHECK(chdir(RB "/d") == 0);
    CHECK(rename(RB "/d", RA "/d2") == 0);
    CHECK(getcwd(here, sizeof(here)) != NULL && strcmp(here, RA "/d2") == 0);
    CHECK(inode("..") == inode(RA));
    expect_text("inside", "in");
    CHECK(chdir(start) == 0);
    CHECK(links(RA) == 3 && links(RB) == 2);

    // Onto an empty directory: it goes, its link with it
    CHECK(mkdir(RB "/empty", 0755) == 0);
    CHECK(links(RB) == 3);
    CHECK(rename(RA "/d2", RB "/empty") == 0);
    expect_text(RB "/empty/inside", "in");
    CHECK(links(RA) == 2 && links(RB) == 3);

    // The refusals
    CHECK(mkdir(RA "/e", 0755) == 0);
    CHECK(refused(RB "/nope", RB "/x", ENOENT));
    CHECK(refused(RB "/h", RB "/nope/x", ENOENT));
    CHECK(refused(RB "/h", RB "/empty", EISDIR));      // a file onto a directory
    CHECK(refused(RB "/empty", RB "/h", ENOTDIR));     // a directory onto a file
    CHECK(refused(RA "/e", RB "/empty", ENOTEMPTY));   // onto a directory with something in it
    CHECK(refused(RB "/empty", RB "/empty/sub", EINVAL)); // into itself
    CHECK(refused(RB, RB "/empty/rb", EINVAL));        // into its own subtree
    CHECK(refused(RB "/empty/inside", RB "/empty", ENOTEMPTY)); // the target holds the source
    CHECK(refused(RB "/h/", RB "/h2", ENOTDIR));       // a trailing '/' promises a directory
    CHECK(refused(RB "/.", RB "/dot", EBUSY));
    CHECK(refused(RB "/h", RB "/..", EBUSY));
    CHECK(refused("/", RB "/root", EBUSY));
    CHECK(refused(RB "/h", "/h", EXDEV)); // the test disk is never the root's file system
    if (!test_root_on_disk())
        CHECK(refused("/usr/tests/ext2", "/usr/tests/moved", EROFS)); // the initrd is read-only
    expect_text(RB "/h", "one"); // nothing a refusal touched changed
    expect_text(RB "/empty/inside", "in");

    CHECK(rmdir(RA "/e") == 0);
    CHECK(unlink(RB "/empty/inside") == 0 && rmdir(RB "/empty") == 0);
    CHECK(unlink(RB "/h") == 0);
    CHECK(rmdir(RA) == 0 && rmdir(RB) == 0);
    CHECK(links(MNT "/grow") == 2);
#undef RA
#undef RB
}

/*
 * utimensat and the calls mlibc builds on it (utimes, futimens), in grow/: given times
 * (seconds kept, nanoseconds dropped), UTIME_OMIT for one, both UTIME_OMIT changing
 * nothing (not even ctime), NULL and UTIME_NOW for now, an open fd (futimens, and ""
 * with AT_EMPTY_PATH), and the refusals.
 */
static void test_utimes(void)
{
#define UF MNT "/grow/stamp"
    struct stat st;
    make_file(UF, "x");

    // Given times; ctime is the call's time
    time_t before = time(NULL);
    struct timespec given[2] = {{1000000000, 0}, {1234567890, 500}};
    CHECK(utimensat(AT_FDCWD, UF, given, 0) == 0);
    CHECK(stat(UF, &st) == 0);
    CHECK(st.st_atime == 1000000000 && st.st_mtime == 1234567890 && st.st_mtim.tv_nsec == 0);
    CHECK(st.st_ctime >= before && st.st_ctime <= time(NULL));

    // UTIME_OMIT on the access time: only the modification time changes
    struct timespec only_mtime[2] = {{0, UTIME_OMIT}, {1500000000, 0}};
    CHECK(utimensat(AT_FDCWD, UF, only_mtime, 0) == 0);
    CHECK(stat(UF, &st) == 0 && st.st_atime == 1000000000 && st.st_mtime == 1500000000);

    // Both UTIME_OMIT: nothing changes, not even ctime (a second later it would show)
    time_t changed = st.st_ctime;
    sleep(1);
    struct timespec neither[2] = {{0, UTIME_OMIT}, {0, UTIME_OMIT}};
    CHECK(utimensat(AT_FDCWD, UF, neither, 0) == 0);
    CHECK(stat(UF, &st) == 0 && st.st_ctime == changed && st.st_mtime == 1500000000);

    // NULL: both now, and ctime with them
    CHECK(utimensat(AT_FDCWD, UF, NULL, 0) == 0);
    CHECK(stat(UF, &st) == 0 && st.st_mtime > changed);
    CHECK(st.st_atime == st.st_mtime && st.st_ctime == st.st_mtime);

    // UTIME_NOW for one, through utimes' own conversion for the other call
    struct timeval old[2] = {{1300000000, 0}, {1400000000, 0}};
    CHECK(utimes(UF, old) == 0);
    struct timespec access_now[2] = {{0, UTIME_NOW}, {0, UTIME_OMIT}};
    CHECK(utimensat(AT_FDCWD, UF, access_now, 0) == 0);
    CHECK(stat(UF, &st) == 0 && st.st_atime >= changed && st.st_mtime == 1400000000);

    // An open file: futimens, and "" with AT_EMPTY_PATH (futimes' way)
    int fd = open(UF, O_RDONLY);
    CHECK(fd >= 0);
    struct timespec by_fd[2] = {{1600000000, 0}, {1700000000, 0}};
    CHECK(futimens(fd, by_fd) == 0);
    CHECK(fstat(fd, &st) == 0 && st.st_atime == 1600000000 && st.st_mtime == 1700000000);
    struct timespec empty_path[2] = {{1100000000, 0}, {0, UTIME_OMIT}};
    CHECK(utimensat(fd, "", empty_path, AT_EMPTY_PATH) == 0);
    CHECK(fstat(fd, &st) == 0 && st.st_atime == 1100000000 && st.st_mtime == 1700000000);
    close(fd);

    // Refusals; none changed anything
    struct timespec bad[2] = {{0, 1000000000}, {0, 0}};
    errno = 0;
    CHECK(utimensat(AT_FDCWD, UF, bad, 0) == -1 && errno == EINVAL); // nanoseconds out of range
    errno = 0;
    CHECK(utimensat(AT_FDCWD, UF, NULL, 0x8000) == -1 && errno == EINVAL); // an unknown flag
    errno = 0;
    CHECK(utimensat(AT_FDCWD, MNT "/grow/nope", NULL, 0) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(utimensat(AT_FDCWD, "", NULL, AT_SYMLINK_NOFOLLOW) == -1 && errno == ENOENT); // "" needs AT_EMPTY_PATH
    errno = 0;
    CHECK(futimens(99, NULL) == -1 && errno == EBADF);
    if (!test_root_on_disk())
    {
        errno = 0;
        CHECK(utimensat(AT_FDCWD, "/usr/tests/ext2", NULL, 0) == -1 && errno == EROFS); // the initrd
    }
    CHECK(stat(UF, &st) == 0 && st.st_atime == 1100000000 && st.st_mtime == 1700000000);

    CHECK(unlink(UF) == 0);
#undef UF
}

/*
 * Symlinks: link (a fast ext2 symlink to hello.txt) and the fixtures grub/Makefile
 * puts in /usr/tests/links (initrd symlinks in the live boot, ext2 ones, fast and
 * slow, on the disk root). open and stat follow them, lstat and readlink don't; a
 * relative target goes from the link's directory, an absolute one from /; a chain;
 * a directory through a link (with a '/' too; getcwd gives the real path); ENOENT
 * for a dangling one, ELOOP for a loop; readlink cuts without a '\0' and refuses a
 * file. A rename keeps a link a link. On the disk root a fast and a slow one are
 * unlinked (e2fsck checks the slow one's block came back).
 */
static void test_symlinks(void)
{
#define LINKS "/usr/tests/links"
#define HELLO_TEXT "Hello from the disk!\n"
    struct stat st, hello;
    char buffer[128];

    // On ext2: open and stat follow; lstat and readlink see the link
    expect_text(MNT "/link", HELLO_TEXT);
    CHECK(stat(MNT "/link", &st) == 0 && stat(MNT "/hello.txt", &hello) == 0);
    CHECK(S_ISREG(st.st_mode) && st.st_ino == hello.st_ino);
    CHECK(lstat(MNT "/link", &st) == 0 && S_ISLNK(st.st_mode) && st.st_size == 9);
    CHECK(st.st_ino != hello.st_ino && (st.st_mode & 07777) == 0777);
    CHECK(readlink(MNT "/link", buffer, sizeof(buffer)) == 9 && memcmp(buffer, "hello.txt", 9) == 0);
    CHECK(readlink(MNT "/link", buffer, 5) == 5 && memcmp(buffer, "hello", 5) == 0); // cut, no '\0'
    errno = 0;
    CHECK(readlink(MNT "/hello.txt", buffer, sizeof(buffer)) == -1 && errno == EINVAL);
    errno = 0;
    CHECK(readlink(MNT "/nope", buffer, sizeof(buffer)) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(lstat(MNT "/link/", &st) == -1 && errno == ENOTDIR); // the '/' follows it, to a file

    // The fixtures: relative from links/, a chain, a target past 59 characters
    CHECK(stat("/usr/tests/hello", &hello) == 0);
    CHECK(stat(LINKS "/relative", &st) == 0 && st.st_ino == hello.st_ino); // ../hello
    CHECK(stat(LINKS "/chain1", &st) == 0 && st.st_ino == hello.st_ino);   // → chain2 → relative
    CHECK(stat(LINKS "/long", &st) == 0 && st.st_ino == hello.st_ino);     // "./" x 30, then ../hello
    CHECK(lstat(LINKS "/long", &st) == 0 && S_ISLNK(st.st_mode) && st.st_size == 68);
    CHECK(readlink(LINKS "/long", buffer, sizeof(buffer)) == 68 && memcmp(buffer + 60, "../hello", 8) == 0);

    // A directory through an absolute link, with or without '/', and through two in a row
    CHECK(stat(LINKS "/directory", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(lstat(LINKS "/directory", &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(lstat(LINKS "/directory/", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(stat(LINKS "/directory/hello", &st) == 0 && st.st_ino == hello.st_ino);
    CHECK(stat(LINKS "/directory/links/directory/links/relative", &st) == 0 && st.st_ino == hello.st_ino);

    // Inside a directory reached through a link, getcwd gives its own path
    char start[64];
    CHECK(getcwd(start, sizeof(start)) != NULL);
    CHECK(chdir(LINKS "/directory") == 0);
    CHECK(getcwd(buffer, sizeof(buffer)) != NULL && strcmp(buffer, "/usr/tests") == 0);
    CHECK(chdir(start) == 0);

    // Dangling and looping
    errno = 0;
    CHECK(stat(LINKS "/dangling", &st) == -1 && errno == ENOENT);
    CHECK(lstat(LINKS "/dangling", &st) == 0 && S_ISLNK(st.st_mode));
    errno = 0;
    CHECK(open(LINKS "/loop", O_RDONLY) == -1 && errno == ELOOP);
    errno = 0;
    CHECK(stat(LINKS "/loop/x", &st) == -1 && errno == ELOOP);
    CHECK(lstat(LINKS "/loop", &st) == 0 && S_ISLNK(st.st_mode)); // the link itself is fine

    // A listing shows them as links
    int links = 0;
    DIR *dir = opendir(LINKS);
    CHECK(dir != NULL);
    for (struct dirent *entry; dir != NULL && (entry = readdir(dir)) != NULL;)
        links += entry->d_type == DT_LNK;
    if (dir != NULL)
        closedir(dir);
    CHECK(links == 7);

    // A rename keeps a link a link (its record's file type, which e2fsck checks)
    CHECK(rename(MNT "/link", MNT "/grow/moved-link") == 0);
    CHECK(lstat(MNT "/grow/moved-link", &st) == 0 && S_ISLNK(st.st_mode));
    errno = 0;
    CHECK(stat(MNT "/grow/moved-link", &st) == -1 && errno == ENOENT); // relative: grow/hello.txt now
    CHECK(rename(MNT "/grow/moved-link", MNT "/link") == 0);
    expect_text(MNT "/link", HELLO_TEXT);

    // Removing links: ext2's on the disk root (the target stays); the initrd's are read-only
    if (test_root_on_disk())
    {
        CHECK(unlink(LINKS "/dangling") == 0); // fast: its inode goes, no block
        CHECK(unlink(LINKS "/long") == 0);     // slow: its block goes too
        errno = 0;
        CHECK(lstat(LINKS "/long", &st) == -1 && errno == ENOENT);
        CHECK(stat("/usr/tests/hello", &st) == 0 && st.st_ino == hello.st_ino);
    }
    else
    {
        errno = 0;
        CHECK(unlink(LINKS "/dangling") == -1 && errno == EROFS);
    }
#undef HELLO_TEXT
#undef LINKS
}

// A target `length` characters long (at least 12) leading from grow/ to hello.txt: "./"
// repeated (one more '/' for an odd length), then "../hello.txt"
static void make_target(char *out, size_t length)
{
    size_t prefix = length - 12;
    for (size_t i = 0; i < prefix; i++)
        out[i] = (i % 2 == 0 && i + 1 < prefix) ? '.' : '/';
    memcpy(out + prefix, "../hello.txt", 13);
}

// symlink(target, path) made a link holding exactly target, which leads to hello.txt
static int made_link(const char *target, const char *path, const struct stat *hello)
{
    static char buffer[1100];
    struct stat st;
    size_t length = strlen(target);

    if (symlink(target, path) != 0)
    {
        printf("symlink of %zu characters at %s failed: %s\n", length, path, strerror(errno));
        return 0;
    }
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode) && (st.st_mode & 07777) == 0777 &&
           st.st_size == (off_t)length && st.st_nlink == 1 &&
           readlink(path, buffer, sizeof(buffer)) == (ssize_t)length && memcmp(buffer, target, length) == 0 &&
           stat(path, &st) == 0 && st.st_ino == hello->st_ino;
}

/*
 * Making symlinks (symlink(), what ln -s calls), in grow/ on the test disk: a fast one
 * (59 characters, the most i_block's 60 bytes hold with Linux's '\0'), slow ones (a data
 * block: 60 characters, and 1023, the most a 1 KiB block holds), each read back and
 * followed, and a dangling one. The fast one and the longest stay for e2fsck to check;
 * the other slow one is unlinked (e2fsck checks its block came back). Then the refusals:
 * EEXIST (a file, a link, a dangling link, "/"), ENOENT (an empty target, a missing
 * directory, "name/"), ENOTDIR, ENAMETOOLONG (a whole block), EROFS (devfs; the initrd in
 * the live boot).
 */
static void test_make_symlinks(void)
{
#define GROW MNT "/grow"
    static char target[1100];
    struct stat st, hello;
    CHECK(stat(MNT "/hello.txt", &hello) == 0);

    make_target(target, 59);
    CHECK(made_link(target, GROW "/fast", &hello));
    make_target(target, 60);
    CHECK(made_link(target, GROW "/slow", &hello));
    make_target(target, 1023);
    CHECK(made_link(target, GROW "/longest", &hello));
    CHECK(unlink(GROW "/slow") == 0);
    errno = 0;
    CHECK(lstat(GROW "/slow", &st) == -1 && errno == ENOENT);

    // Dangling: made all the same; its name is taken like any other
    CHECK(symlink("nowhere", GROW "/dangling") == 0);
    errno = 0;
    CHECK(stat(GROW "/dangling", &st) == -1 && errno == ENOENT);
    CHECK(lstat(GROW "/dangling", &st) == 0 && S_ISLNK(st.st_mode) && st.st_size == 7);
    errno = 0;
    CHECK(symlink("x", GROW "/dangling") == -1 && errno == EEXIST);
    CHECK(unlink(GROW "/dangling") == 0);

    // Refusals
    errno = 0;
    CHECK(symlink("x", GROW "/small") == -1 && errno == EEXIST);
    errno = 0;
    CHECK(symlink("x", GROW "/fast") == -1 && errno == EEXIST);
    errno = 0;
    CHECK(symlink("x", "/") == -1 && errno == EEXIST);
    errno = 0;
    CHECK(symlink("", GROW "/empty") == -1 && errno == ENOENT); // an empty target names nothing
    errno = 0;
    CHECK(symlink("x", GROW "/nope/link") == -1 && errno == ENOENT);
    errno = 0;
    CHECK(symlink("x", GROW "/new/") == -1 && errno == ENOENT); // a link is never a directory
    errno = 0;
    CHECK(symlink("x", MNT "/hello.txt/link") == -1 && errno == ENOTDIR);
    make_target(target, 1024);
    errno = 0;
    CHECK(symlink(target, GROW "/toolong") == -1 && errno == ENAMETOOLONG);
    errno = 0;
    CHECK(lstat(GROW "/toolong", &st) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(symlink("x", "/dev/link") == -1 && errno == EROFS);
    if (test_root_on_disk())
        CHECK(symlink("hello", "/usr/tests/made") == 0 && unlink("/usr/tests/made") == 0);
    else
    {
        errno = 0;
        CHECK(symlink("hello", "/usr/tests/made") == -1 && errno == EROFS); // the initrd
    }
#undef GROW
}

// The permissions (with the set-id and sticky bits) of path itself, or -1
static int permissions(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 ? (int)(st.st_mode & 07777) : -1;
}

static int owned_by(const char *path, uid_t uid, gid_t gid)
{
    struct stat st;
    return lstat(path, &st) == 0 && st.st_uid == uid && st.st_gid == gid;
}

#define PF MNT "/grow/perm"
#define PL MNT "/grow/permlink"
#define PD MNT "/grow/permdir"

/*
 * chmod and its family, in grow/: every permission bit, the type bits ignored, ctime set
 * and mtime left, an open fd (fchmod), a link followed (its own mode can't change:
 * EOPNOTSUPP), a directory; then the refusals.
 */
static void test_chmod(void)
{
    struct stat st;
    make_file(PF, "x");
    CHECK(permissions(PF) == 0644);

    struct timespec old[2] = {{1000000000, 0}, {1000000000, 0}};
    CHECK(utimensat(AT_FDCWD, PF, old, 0) == 0);
    time_t before = time(NULL);
    CHECK(chmod(PF, 07777) == 0 && permissions(PF) == 07777);
    CHECK(stat(PF, &st) == 0 && st.st_ctime >= before && st.st_mtime == 1000000000);
    CHECK(chmod(PF, S_IFDIR) == 0); // only the permissions are taken
    CHECK(stat(PF, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 07777) == 0);

    int fd = open(PF, O_RDONLY);
    CHECK(fd >= 0);
    CHECK(fchmod(fd, 0751) == 0 && fstat(fd, &st) == 0 && (st.st_mode & 07777) == 0751);
    close(fd);
    CHECK(permissions(PF) == 0751);
    CHECK(fchmodat(AT_FDCWD, PF, 0640, 0) == 0 && permissions(PF) == 0640);
    CHECK(fchmodat(AT_FDCWD, PF, 0604, AT_SYMLINK_NOFOLLOW) == 0 && permissions(PF) == 0604); // not a link

    // A link: followed, or refused
    CHECK(symlink("perm", PL) == 0);
    CHECK(chmod(PL, 0660) == 0 && permissions(PF) == 0660 && permissions(PL) == 0777);
    errno = 0;
    CHECK(fchmodat(AT_FDCWD, PL, 0600, AT_SYMLINK_NOFOLLOW) == -1 && errno == EOPNOTSUPP);
    CHECK(permissions(PF) == 0660 && permissions(PL) == 0777);

    CHECK(mkdir(PD, 0700) == 0 && chmod(PD, 01777) == 0 && permissions(PD) == 01777);
    CHECK(stat(PD, &st) == 0 && S_ISDIR(st.st_mode));

    errno = 0;
    CHECK(chmod(MNT "/grow/nope", 0600) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(chmod("", 0600) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(chmod(PF "/x", 0600) == -1 && errno == ENOTDIR);
    errno = 0;
    CHECK(chmod((const char *)8, 0600) == -1 && errno == EFAULT);
    errno = 0;
    CHECK(fchmod(99, 0600) == -1 && errno == EBADF);
    errno = 0;
    CHECK(fchmodat(AT_FDCWD, PF, 0600, 0x8000) == -1 && errno == EINVAL);
    if (!test_root_on_disk())
    {
        errno = 0;
        CHECK(chmod("/usr/tests/ext2", 0600) == -1 && errno == EROFS); // the initrd
    }
    CHECK(permissions(PF) == 0660);

    CHECK(unlink(PL) == 0 && unlink(PF) == 0 && rmdir(PD) == 0);
}

/*
 * chown and its family, in grow/: ids past 16 bits (ext2 keeps the halves apart), -1
 * leaving one, an open fd, a link followed (chown) or changed itself (lchown); a file's
 * set-id bits cleared (set-group-id only with group execute), a directory's kept. "owned"
 * stays, for debugfs: 100000:200000, 0751.
 */
static void test_chown(void)
{
    struct stat st;
    char target[8];
    make_file(PF, "x");
    CHECK(owned_by(PF, 0, 0));

    time_t before = time(NULL);
    CHECK(chown(PF, 100000, 200000) == 0 && owned_by(PF, 100000, 200000));
    CHECK(stat(PF, &st) == 0 && st.st_ctime >= before && (st.st_mode & 07777) == 0644);
    CHECK(chown(PF, (uid_t)-1, 7) == 0 && owned_by(PF, 100000, 7));
    CHECK(chown(PF, 5, (gid_t)-1) == 0 && owned_by(PF, 5, 7));
    CHECK(chown(PF, (uid_t)-1, (gid_t)-1) == 0 && owned_by(PF, 5, 7));

    int fd = open(PF, O_RDONLY);
    CHECK(fd >= 0);
    CHECK(fchown(fd, 8, 9) == 0 && fstat(fd, &st) == 0 && st.st_uid == 8 && st.st_gid == 9);
    CHECK(fchownat(fd, "", 10, 11, AT_EMPTY_PATH) == 0);
    close(fd);
    CHECK(owned_by(PF, 10, 11));

    CHECK(symlink("perm", PL) == 0);
    CHECK(chown(PL, 12, 13) == 0 && owned_by(PF, 12, 13) && owned_by(PL, 0, 0));
    CHECK(lchown(PL, 14, 15) == 0 && owned_by(PF, 12, 13) && owned_by(PL, 14, 15));
    CHECK(permissions(PL) == 0777 && readlink(PL, target, sizeof(target)) == 4); // still the same link

    // Set-id bits
    CHECK(chmod(PF, 06755) == 0 && chown(PF, 1, 1) == 0 && permissions(PF) == 0755);
    CHECK(chmod(PF, 06744) == 0 && chown(PF, (uid_t)-1, 2) == 0 && permissions(PF) == 02744);
    CHECK(mkdir(PD, 0755) == 0 && chmod(PD, 06755) == 0);
    CHECK(chown(PD, 3, 4) == 0 && owned_by(PD, 3, 4) && permissions(PD) == 06755);

    errno = 0;
    CHECK(chown(MNT "/grow/nope", 0, 0) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(fchown(99, 0, 0) == -1 && errno == EBADF);
    errno = 0;
    CHECK(fchownat(AT_FDCWD, PF, 0, 0, 0x8000) == -1 && errno == EINVAL);
    errno = 0;
    CHECK(chown((const char *)8, 0, 0) == -1 && errno == EFAULT);
    CHECK(owned_by(PF, 1, 2));

    CHECK(unlink(PL) == 0 && unlink(PF) == 0 && rmdir(PD) == 0);

    make_file(MNT "/grow/owned", "owned\n");
    CHECK(chown(MNT "/grow/owned", 100000, 200000) == 0 && chmod(MNT "/grow/owned", 0751) == 0);
}

/*
 * umask: init's 022 reaches here (through fork and exec), it applies to open and mkdir and
 * not to symlink, only its permission bits count, and a forked child gets a copy of its own.
 */
static void test_umask(void)
{
    CHECK(umask(027) == 022);
    int fd = open(PF, O_WRONLY | O_CREAT | O_EXCL, 0666);
    CHECK(fd >= 0);
    close(fd);
    CHECK(mkdir(PD, 0777) == 0 && symlink("perm", PL) == 0);
    CHECK(permissions(PF) == 0640 && permissions(PD) == 0750 && permissions(PL) == 0777);
    CHECK(chmod(PF, 0666) == 0 && permissions(PF) == 0666); // chmod doesn't use it
    CHECK(unlink(PF) == 0 && rmdir(PD) == 0 && unlink(PL) == 0);

    CHECK(umask(0) == 027);
    fd = open(PF, O_WRONLY | O_CREAT | O_EXCL, 0666);
    CHECK(fd >= 0);
    close(fd);
    CHECK(mkdir(PD, 0777) == 0);
    CHECK(permissions(PF) == 0666 && permissions(PD) == 0777);
    CHECK(unlink(PF) == 0 && rmdir(PD) == 0);

    CHECK(umask(01077) == 0 && umask(07) == 077);

    int status;
    pid_t pid = fork();
    if (pid == 0)
        _exit(umask(077) == 07 ? 0 : 1);
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(umask(022) == 07);
}

#undef PF
#undef PL
#undef PD

/*
 * The empty path names nothing (POSIX: ENOENT), from inside a directory of the disk: a path
 * that has no name must not make, remove or move anything in the working directory.
 */
static void test_empty_paths(void)
{
    char start[128];

    CHECK(getcwd(start, sizeof(start)) != NULL);
    CHECK(mkdir(MNT "/grow/nameless", 0755) == 0 && chdir(MNT "/grow/nameless") == 0);
    make_file("f", "f");

    errno = 0;
    CHECK(open("", O_RDONLY) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(open("", O_WRONLY | O_CREAT, 0644) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(open("", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(mkdir("", 0755) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(rmdir("") == -1 && errno == ENOENT);
    errno = 0;
    CHECK(unlink("") == -1 && errno == ENOENT);
    errno = 0;
    CHECK(symlink("f", "") == -1 && errno == ENOENT);
    CHECK(refused("", "g", ENOENT) && refused("f", "", ENOENT));
    errno = 0;
    CHECK(chdir("") == -1 && errno == ENOENT);

    // Only f was ever in it: rmdir would refuse a directory with anything left
    expect_text("f", "f");
    CHECK(unlink("f") == 0);
    CHECK(chdir(start) == 0 && rmdir(MNT "/grow/nameless") == 0);
}

static void test_refusals(void)
{
    char buffer[64];

    errno = 0;
    CHECK(open(MNT "/hello.txt/", O_RDONLY) == -1 && errno == ENOTDIR);
    errno = 0;
    CHECK(open(MNT "/nope", O_RDONLY) == -1 && errno == ENOENT);
    errno = 0;
    CHECK(opendir(MNT "/hello.txt") == NULL && errno == ENOTDIR);

    int fd = open(MNT "/docs", O_RDONLY);
    CHECK(fd >= 0);
    errno = 0;
    CHECK(read(fd, buffer, sizeof(buffer)) == -1 && errno == EISDIR);
    close(fd);

    fd = open(MNT "/hello.txt", O_RDONLY);
    errno = 0;
    CHECK(write(fd, "x", 1) == -1 && errno == EBADF);
    errno = 0;
    CHECK(test_directory_records(fd, buffer, sizeof(buffer)) == -1 && errno == ENOTDIR);
    close(fd);
}

int main(void)
{
    memset(long_name, 'a', LONG_NAME_LENGTH);
    memcpy(long_path, MNT "/", sizeof(MNT));
    memcpy(long_path + sizeof(MNT), long_name, LONG_NAME_LENGTH + 1);

    test_listing();
    test_stat();
    test_reads();
    test_writes();
    test_grow();
    test_truncate();
    test_create();
    test_unlink();
    test_dirs();
    test_rename();
    test_times();
    test_utimes();
    test_symlinks();
    test_make_symlinks();
    test_chmod();
    test_chown();
    test_umask();
    test_empty_paths();
    test_refusals();

    // Every fd and stream was closed: the next open gets fd 3 again
    int fd = open("/", O_RDONLY);
    CHECK(fd == 3);
    close(fd);

    return test_status();
}
