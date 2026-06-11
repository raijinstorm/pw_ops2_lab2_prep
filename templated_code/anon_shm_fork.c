// =============================================================================
// TEMPLATE: ANONYMOUS SHARED MEMORY + fork() CHILDREN
// -----------------------------------------------------------------------------
// The pattern for: parent maps a MAP_SHARED|MAP_ANONYMOUS region, initializes
// the synchronization primitives in it, forks N children that all inherit the
// mapping, everyone works on it, parent reaps and cleans up.
//
//   Covers: keyboard cleaning, Bitronka shop, char-counting, Monte-Carlo pi.
//
// This template shows the full toolbox in one place:
//   * a sync struct in anon shm holding a BARRIER, per-element ROBUST mutexes,
//     and a shared counter/flag (all process-shared)
//   * a SEPARATE anon mapping for the bulk DATA array
//   * a barrier used as an init gate (children wait until parent finished init)
//   * robust mutex recovery when a child abort()s mid-update
//
// Drop whichever pieces a given task does not need. What YOU fill in:
//   * the data type + the per-element work in child_work()
//   * how many barrier participants (here: N children + 1 parent)
// =============================================================================
#include "sync_common.h"

#define MIN_CHILDREN 1
#define MAX_CHILDREN 64

// Scalar sync state kept in anonymous shared memory. The per-element mutex array
// is a flexible array member so one mapping covers "however many elements" the
// task needs (one mutex per shelf / key / cell).
typedef struct
{
    pthread_barrier_t barrier;   // init gate: N children + 1 parent
    pthread_mutex_t count_mtx;   // guards `alive`
    int alive;                   // example shared counter
    pthread_mutex_t elem_mtx[];  // one robust mutex per data element
}
sync_t;

void usage(char* name)
{
    fprintf(stderr, "USAGE: %s N S\n", name);
    fprintf(stderr, "  N - number of child processes (%d..%d)\n", MIN_CHILDREN, MAX_CHILDREN);
    fprintf(stderr, "  S - number of data elements (one mutex each)\n");
    exit(EXIT_FAILURE);
}

// Each child shares `sync` and `data` with the parent and every sibling.
void child_work(int id, int n_elems, sync_t* sync, int* data)
{
    (void)id;
    srand(getpid());

    // INIT GATE: block until the parent has finished initializing `data`.
    // (Every participant counted in init_shared_barrier must reach this.)
    pthread_barrier_wait(&sync->barrier);

    // ---- TODO: replace this demo loop with the real per-element work ----
    for (int iter = 0; iter < 10; iter++)
    {
        int idx = rand() % n_elems;

        // Per-element robust lock. If a previous owner abort()ed while holding
        // it, lock_robust returns 1 and we get the chance to repair state.
        if (lock_robust(&sync->elem_mtx[idx]) == 1)
        {
            // someone died holding this element mid-update -> fix invariant here
            printf("Child %d: found element %d left inconsistent, repairing\n", getpid(), idx);
        }

        // critical section on data[idx]
        data[idx] += 1;
        ms_sleep(50);

        // OPTIONAL crash simulation: 1% chance to die holding the lock. With a
        // robust mutex the next locker recovers via EOWNERDEAD.
        // if (rand() % 100 == 0) { printf("Child %d: died\n", getpid()); abort(); }

        if (pthread_mutex_unlock(&sync->elem_mtx[idx]))
            ERR("pthread_mutex_unlock");
    }
}

int main(int argc, char** argv)
{
    if (argc != 3)
        usage(argv[0]);
    int n = atoi(argv[1]);
    int s = atoi(argv[2]);
    if (n < MIN_CHILDREN || n > MAX_CHILDREN || s < 1)
        usage(argv[0]);

    srand(getpid());

    // Writing to a robust mutex held by a dead process must not kill us with a
    // signal; ignore SIGPIPE-style hazards is N/A here, but a dead child while
    // we hold nothing is fine. (No special signal setup needed for this shape.)

    // ANON SHM #1: the sync block. Size = struct + s robust mutexes.
    size_t sync_size = sizeof(sync_t) + (size_t)s * sizeof(pthread_mutex_t);
    sync_t* sync = mmap(NULL, sync_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (sync == MAP_FAILED)
        ERR("mmap sync");

    // ANON SHM #2: the bulk data array (kept separate from the sync struct).
    int* data = mmap(NULL, (size_t)s * sizeof(int), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (data == MAP_FAILED)
        ERR("mmap data");

    // INIT the shared primitives BEFORE forking so children inherit them ready.
    init_shared_barrier(&sync->barrier, n + 1);  // n children + this parent
    init_shared_mutex(&sync->count_mtx, 0);
    sync->alive = n;
    for (int i = 0; i < s; i++)
        init_shared_mutex(&sync->elem_mtx[i], 1);  // robust per-element mutexes

    // ---- TODO: initialize the data array (still safe, no child runs yet, but
    //            the barrier below is the real guarantee). ----
    for (int i = 0; i < s; i++)
        data[i] = 0;

    for (int i = 0; i < n; i++)
    {
        switch (fork())
        {
            case 0:
                child_work(i, s, sync, data);
                exit(EXIT_SUCCESS);
            case -1:
                ERR("fork");
        }
    }

    // Parent is the (n+1)-th barrier participant: releasing it lets children go.
    // (A real task might do extra setup here first.)
    pthread_barrier_wait(&sync->barrier);

    while (wait(NULL) > 0)
        ;
    if (errno != ECHILD)
        ERR("wait");

    // ---- TODO: consume / print results from `data` here ----

    // DESTROY primitives, then unmap both regions.
    for (int i = 0; i < s; i++)
        pthread_mutex_destroy(&sync->elem_mtx[i]);
    pthread_mutex_destroy(&sync->count_mtx);
    pthread_barrier_destroy(&sync->barrier);

    if (munmap(data, (size_t)s * sizeof(int)))
        ERR("munmap data");
    if (munmap(sync, sync_size))
        ERR("munmap sync");

    return EXIT_SUCCESS;
}
