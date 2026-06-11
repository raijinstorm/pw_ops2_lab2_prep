// =============================================================================
// TEMPLATE: NAMED SHARED MEMORY + SEMAPHORE INIT GATE + JOIN/DETACH COUNTER
// -----------------------------------------------------------------------------
// The pattern for INDEPENDENT processes (no parent/child relationship) that
// cooperate on one named shared-memory object. Each freshly started instance
// "joins" the computation; the LAST one to leave summarizes and cleans up.
//
//   Covers: shared Monte-Carlo integration (site_task2).
//
// The two hard parts this template pre-wires:
//   * the INIT RACE: shm_open creates a zero-filled object, but several procs
//     may map it before anyone initializes the mutex. A named semaphore (value
//     1) serializes first-time init; `process_count == 0` means "still fresh".
//   * the LIFECYCLE: increment a shared counter on join, decrement on leave;
//     whoever drops it to 0 prints the result and shm_unlink/sem_unlink.
//
// Run several at once:  ./named_shm_gate &  ./named_shm_gate &  ./named_shm_gate
// What YOU fill in: the shared fields and the per-batch work loop.
// =============================================================================
#include "sync_common.h"

#define SHM_NAME "/template_gate_shm"
#define SEM_NAME "/template_gate_sem"

typedef struct
{
    pthread_mutex_t mtx;  // guards everything below
    int process_count;    // how many processes have joined and not yet left
    uint64_t work_done;   // example accumulator (e.g. samples processed)
    uint64_t result_acc;  // example accumulator (e.g. successful hits)
    // ---- TODO: add shared parameters you want every joiner to agree on ----
}
shared_t;

volatile sig_atomic_t should_work = 1;

void sigint_handler(int sig)
{
    (void)sig;
    should_work = 0;  // finish the current batch, then detach
}

int main(void)
{
    struct sigaction act = {0};
    act.sa_handler = sigint_handler;
    if (sigaction(SIGINT, &act, NULL))
        ERR("sigaction");

    srand(getpid());

    // INIT GATE semaphore (value 1) + named shm.
    sem_t* gate = sem_gate_open(SEM_NAME);

    int fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
    if (fd == -1)
        ERR("shm_open");
    if (ftruncate(fd, sizeof(shared_t)) == -1)
        ERR("ftruncate");
    shared_t* sh = mmap(NULL, sizeof(shared_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED)
        ERR("mmap");
    if (close(fd))
        ERR("close");

    // ---- ONE-TIME INIT under the gate -------------------------------------
    // Only one process runs the body at a time. A brand-new shm object is
    // zero-filled, so process_count == 0 marks "needs initialization".
    if (TEMP_FAILURE_RETRY(sem_wait(gate)) == -1)
        ERR("sem_wait");
    if (sh->process_count == 0)
    {
        init_shared_mutex(&sh->mtx, 1);  // robust: a joiner may die mid-update
        sh->work_done = 0;
        sh->result_acc = 0;
        // ---- TODO: initialize shared parameters here ----
    }
    // join: count ourselves in while still under the gate is fine, but it can
    // also be done under sh->mtx. We use the mutex so the gate is only for init.
    if (sem_post(gate))
        ERR("sem_post");

    // JOIN: increment the live-process counter.
    lock_robust(&sh->mtx);
    sh->process_count++;
    int collaborators = sh->process_count;
    if (pthread_mutex_unlock(&sh->mtx))
        ERR("pthread_mutex_unlock");
    printf("[%d] joined, collaborators now: %d\n", getpid(), collaborators);

    // ---- WORK LOOP --------------------------------------------------------
    while (should_work)
    {
        // do a private batch of work OUTSIDE the lock ...
        uint64_t batch_work = 1;     // TODO: real batch size
        uint64_t batch_result = 0;   // TODO: real batch result
        ms_sleep(200);               // stand-in for computation

        // ... then fold the result into shared memory under the lock.
        if (lock_robust(&sh->mtx) == 1)
        {
            // a previous owner died here mid-update -> treat them as detached so
            // finalization still reaches zero (see site_task2 stage 4).
            sh->process_count--;
            printf("[%d] recovered a dead collaborator\n", getpid());
        }
        sh->work_done += batch_work;
        sh->result_acc += batch_result;
        if (pthread_mutex_unlock(&sh->mtx))
            ERR("pthread_mutex_unlock");

        // demo: stop after a few batches so the template terminates on its own
        if (sh->work_done >= 3)
            break;
    }

    // ---- DETACH: last one out cleans up -----------------------------------
    lock_robust(&sh->mtx);
    sh->process_count--;
    int is_last = (sh->process_count == 0);
    uint64_t final_work = sh->work_done;
    uint64_t final_result = sh->result_acc;
    if (pthread_mutex_unlock(&sh->mtx))
        ERR("pthread_mutex_unlock");

    if (is_last)
    {
        // ---- TODO: print the final summary from final_work / final_result ----
        printf("[%d] last to leave. work=%lu result=%lu\n", getpid(),
               (unsigned long)final_work, (unsigned long)final_result);
        pthread_mutex_destroy(&sh->mtx);
        if (shm_unlink(SHM_NAME) == -1)
            ERR("shm_unlink");
        if (sem_unlink(SEM_NAME) == -1)
            ERR("sem_unlink");
    }

    if (sem_close(gate))
        ERR("sem_close");
    if (munmap(sh, sizeof(shared_t)))
        ERR("munmap");
    return EXIT_SUCCESS;
}
