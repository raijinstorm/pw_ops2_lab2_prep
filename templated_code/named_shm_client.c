// =============================================================================
// TEMPLATE: NAMED SHM CLIENT  (attaches to a server-created shared object)
// -----------------------------------------------------------------------------
// Pairs with named_shm_server.c. The client only ever OPENS an existing object
// (plain O_RDWR, no O_CREAT, no init, no semaphore gate) and uses the robust
// mutex the server already initialized. If the client dies holding the lock,
// the server (or the next client) recovers it via EOWNERDEAD.
//
//   ./named_shm_server myboard      # must already be running
//   ./named_shm_client myboard
//
// What YOU fill in: the work performed against the shared payload.
// =============================================================================
#include "sync_common.h"

#define DATA_LEN 64

// MUST match the server's layout exactly (same struct, same order).
typedef struct
{
    pthread_mutex_t mtx;
    int data[DATA_LEN];
}
shared_t;

void usage(char* name)
{
    fprintf(stderr, "USAGE: %s <name>\n", name);
    fprintf(stderr, "  attaches to the /<name> shared memory created by the server\n");
    exit(EXIT_FAILURE);
}

int main(int argc, char** argv)
{
    if (argc != 2)
        usage(argv[0]);

    char shm_name[64];
    snprintf(shm_name, sizeof(shm_name), "/%s", argv[1]);
    srand(getpid());

    // OPEN existing object only (no O_CREAT): fails if the server isn't running.
    int fd = shm_open(shm_name, O_RDWR, 0666);
    if (fd == -1)
        ERR("shm_open (is the server running?)");
    shared_t* sh = mmap(NULL, sizeof(shared_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED)
        ERR("mmap");
    if (close(fd))
        ERR("close");

    // ---- WORK: a few locked interactions with the shared state ----
    for (int round = 0; round < 5; round++)
    {
        if (lock_robust(&sh->mtx) == 1)
            printf("[%d] recovered shared state from a dead peer\n", getpid());

        // ---- TODO: real critical section on sh->data ----
        int idx = rand() % DATA_LEN;
        printf("[%d] data[%d] = %d\n", getpid(), idx, sh->data[idx]);
        sh->data[idx] = 0;

        if (pthread_mutex_unlock(&sh->mtx))
            ERR("pthread_mutex_unlock");

        ms_sleep(1000);
    }

    // Client only detaches; it does NOT shm_unlink (the server owns the object).
    if (munmap(sh, sizeof(shared_t)))
        ERR("munmap");
    return EXIT_SUCCESS;
}
