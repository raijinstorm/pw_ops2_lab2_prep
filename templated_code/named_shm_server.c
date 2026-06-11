// =============================================================================
// TEMPLATE: NAMED SHM SERVER  (creator + owner of the shared object)
// -----------------------------------------------------------------------------
// The "one creator, many attachers" shape, distinct from named_shm_gate.c:
// here ONE process (the server) owns the lifetime of the shared object. It
// O_EXCL-creates and initializes the shm, serves until SIGINT, then unlinks it.
// Clients (named_shm_client.c) only ever OPEN an already-existing object, so
// there is no init race and no init semaphore is needed.
//
//   Covers: the lecture board server/client example.
//
// Pairs with named_shm_client.c using the same name:
//   ./named_shm_server myboard      # in one terminal
//   ./named_shm_client myboard      # in another (while the server runs)
//
// SIGINT handling here uses a dedicated sigwait thread (the lecture pattern):
// the signal logic is contained in one function, no global flag, no
// TEMP_FAILURE_RETRY sprinkled everywhere.
//
// What YOU fill in: the shape of `shared_t` and what the serve loop prints/does.
// =============================================================================
#include "sync_common.h"

#define DATA_LEN 64

typedef struct
{
    pthread_mutex_t mtx;     // robust: a client may die holding it
    int data[DATA_LEN];      // example shared payload
}
shared_t;

// Arguments for the signal-handling thread.
typedef struct
{
    pthread_mutex_t mtx;  // guards `running` (ordinary, thread-local mutex)
    int running;
    sigset_t mask;
}
sig_args_t;

void* sig_thread(void* arg)
{
    sig_args_t* a = arg;
    int signo;
    if (sigwait(&a->mask, &signo))
        ERR("sigwait");
    if (pthread_mutex_lock(&a->mtx))
        ERR("pthread_mutex_lock");
    a->running = 0;
    if (pthread_mutex_unlock(&a->mtx))
        ERR("pthread_mutex_unlock");
    return NULL;
}

void usage(char* name)
{
    fprintf(stderr, "USAGE: %s <name>\n", name);
    fprintf(stderr, "  creates /<name> shared memory and serves it until SIGINT\n");
    exit(EXIT_FAILURE);
}

int main(int argc, char** argv)
{
    if (argc != 2)
        usage(argv[0]);

    char shm_name[64];
    snprintf(shm_name, sizeof(shm_name), "/%s", argv[1]);
    srand(getpid());

    // O_EXCL: creation must fail if a stale object with this name exists, so we
    // never reuse half-initialized memory from a previous crashed run.
    int fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR, 0666);
    if (fd == -1)
        ERR("shm_open (is a stale object lingering? run cleanup)");
    if (ftruncate(fd, sizeof(shared_t)) == -1)
        ERR("ftruncate");
    shared_t* sh = mmap(NULL, sizeof(shared_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED)
        ERR("mmap");
    if (close(fd))
        ERR("close");

    // Initialize the shared robust mutex and the payload (we are the sole
    // creator, so no gate is needed).
    init_shared_mutex(&sh->mtx, 1);
    for (int i = 0; i < DATA_LEN; i++)
        sh->data[i] = 1 + rand() % 9;  // TODO: real initial state

    // Block SIGINT in all threads, then let the dedicated thread sigwait on it.
    sig_args_t sa = {.running = 1};
    if (pthread_mutex_init(&sa.mtx, NULL))
        ERR("pthread_mutex_init");
    sigemptyset(&sa.mask);
    sigaddset(&sa.mask, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &sa.mask, NULL))
        ERR("pthread_sigmask");
    pthread_t tid;
    if (pthread_create(&tid, NULL, sig_thread, &sa))
        ERR("pthread_create");

    // ---- SERVE LOOP -------------------------------------------------------
    for (;;)
    {
        if (pthread_mutex_lock(&sa.mtx))
            ERR("pthread_mutex_lock");
        int running = sa.running;
        if (pthread_mutex_unlock(&sa.mtx))
            ERR("pthread_mutex_unlock");
        if (!running)
            break;

        // Show / update the shared state under the robust mutex.
        if (lock_robust(&sh->mtx) == 1)
            printf("server: recovered shared state from a dead client\n");
        // ---- TODO: read/print/modify sh->data here ----
        printf("server: data[0]=%d\n", sh->data[0]);
        if (pthread_mutex_unlock(&sh->mtx))
            ERR("pthread_mutex_unlock");

        ms_sleep(3000);
    }

    if (pthread_join(tid, NULL))
        ERR("pthread_join");

    // We own the object: destroy, unmap, and unlink it on the way out.
    pthread_mutex_destroy(&sh->mtx);
    pthread_mutex_destroy(&sa.mtx);
    if (munmap(sh, sizeof(shared_t)))
        ERR("munmap");
    if (shm_unlink(shm_name) == -1)
        ERR("shm_unlink");

    printf("server: shut down, /%s removed\n", argv[1]);
    return EXIT_SUCCESS;
}
