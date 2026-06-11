// =============================================================================
// TEMPLATE: mmap() OF A REAL FILE  (read-only view + read/write + msync)
// -----------------------------------------------------------------------------
// Two file-mapping shapes that recur in the labs:
//   1. READ-ONLY: map an input file and treat its bytes as an array (no stdio,
//      no read()). Size comes from fstat(). Used for char-counting input.
//   2. READ/WRITE: size a file with ftruncate(), map it MAP_SHARED, write into
//      it like an array, and msync() to force the changes to disk. Used for the
//      pi log.txt and the Bitronka shop file.
//
// Note the difference vs the shm templates: here the backing store is a normal
// FILE on disk (durable, survives the program), not a /dev/shm object. The map/
// unmap mechanics are otherwise identical.
//
// What YOU fill in: the per-byte processing and what gets written.
// =============================================================================
#include "sync_common.h"

#define REC_SIZE 12  // bytes per fixed-width record in the read/write demo

// ---- 1. READ-ONLY: map an existing file and scan it like a byte array -------
void process_file_readonly(const char* path)
{
    int fd = open(path, O_RDONLY);
    if (fd == -1)
        ERR("open");

    struct stat st;
    if (fstat(fd, &st) == -1)  // file size -> mapping length
        ERR("fstat");
    size_t size = (size_t)st.st_size;

    if (size == 0)  // mmap of length 0 is invalid; nothing to do
    {
        if (close(fd))
            ERR("close");
        return;
    }

    // PROT_READ + MAP_PRIVATE: a read-only copy-on-write view; we never write,
    // so nothing propagates back to the file.
    char* bytes = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (bytes == MAP_FAILED)
        ERR("mmap");
    if (close(fd))  // the mapping stays valid after closing the fd
        ERR("close");

    // ---- TODO: process the bytes. Demo: print them to stdout. ----
    for (size_t i = 0; i < size; i++)
        putchar(bytes[i]);

    if (munmap(bytes, size))
        ERR("munmap");
}

// ---- 2. READ/WRITE: create + size a file, map it, write, flush --------------
void write_mapped_file(const char* path, int n_records)
{
    const size_t rec = REC_SIZE;  // bytes per record (TODO: your record size)
    size_t size = (size_t)n_records * rec;

    // O_TRUNC starts empty; ftruncate sets the exact size we will map.
    int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0666);
    if (fd == -1)
        ERR("open");
    if (ftruncate(fd, (off_t)size))
        ERR("ftruncate");

    char* map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED)
        ERR("mmap");
    if (close(fd))
        ERR("close");

    // ---- TODO: fill the mapping. Demo: write one fixed-width line per record.
    for (int i = 0; i < n_records; i++)
    {
        char buf[REC_SIZE + 1];  // record bytes + '\0'
        snprintf(buf, sizeof(buf), "%11d\n", i);  // 11 cols + '\n' == REC_SIZE
        memcpy(map + (size_t)i * rec, buf, rec);
    }

    // msync forces the dirty pages out to the underlying file (like fflush).
    if (msync(map, size, MS_SYNC))
        ERR("msync");
    if (munmap(map, size))
        ERR("munmap");
}

void usage(char* name)
{
    fprintf(stderr, "USAGE: %s read  <path>          -- map read-only and dump\n", name);
    fprintf(stderr, "       %s write <path> <count>  -- create, map, write count records\n", name);
    exit(EXIT_FAILURE);
}

int main(int argc, char** argv)
{
    if (argc >= 3 && strcmp(argv[1], "read") == 0)
        process_file_readonly(argv[2]);
    else if (argc == 4 && strcmp(argv[1], "write") == 0)
        write_mapped_file(argv[2], atoi(argv[3]));
    else
        usage(argv[0]);
    return EXIT_SUCCESS;
}
