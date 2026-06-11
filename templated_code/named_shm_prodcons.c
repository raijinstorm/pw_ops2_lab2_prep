// =============================================================================
// TEMPLATE: NAMED SHARED MEMORY + CONDITION VARIABLES (producer / consumer)
// -----------------------------------------------------------------------------
// A blocking single-slot channel in named shared memory: one producer puts a
// buffer, one of many consumers takes it. produce() blocks while the slot is
// full; consume() blocks while it is empty. A "depleted" state lets the
// producer signal end-of-stream so every blocked consumer wakes and returns.
//
//   Covers: the data-channel task (site_task3).
//
// Key ideas pre-wired:
//   * a STATUS field (UNINIT / EMPTY / OCCUPIED / DEPLETED) is the real shared
//     state; the cond vars only wake waiters to re-check it (always in a while).
//   * one process-shared mutex guards {status, length, data}; two process-shared
//     cond vars: producers wait on one, consumers on the other.
//   * the same semaphore init-gate trick as named_shm_gate.c for first-time init.
//
// This file is self-contained (channel logic + a demo main). In a real task you
// would split channel_open/close/produce/consume into their own .c/.h.
// =============================================================================
#include "sync_common.h"
#include <linux/limits.h>

#define CHANNEL_SIZE 4096

#define CH_UNINIT 0x00  // fresh zero-filled shm; needs primitive init
#define CH_EMPTY 0x01   // no data; safe to produce, consume blocks
#define CH_OCCUPIED 0x02  // data present; safe to consume, produce blocks
#define CH_DEPLETED 0x04  // producer is done; consumers return end-of-stream

typedef struct
{
    uint8_t status;
    uint16_t length;
    char data[CHANNEL_SIZE];
    pthread_mutex_t mtx;     // guards status, length, data
    pthread_cond_t prod_cv;  // producers wait here while OCCUPIED
    pthread_cond_t cons_cv;  // consumers wait here while EMPTY
}
channel_t;

// Open (creating + initializing once, under a named-sem gate) a channel by name.
channel_t* channel_open(const char* path)
{
    char sem_name[PATH_MAX];
    snprintf(sem_name, sizeof(sem_name), "/sem_%s", path + 1);  // path starts with '/'
    sem_t* gate = sem_gate_open(sem_name);

    int fd = shm_open(path, O_CREAT | O_RDWR, 0666);
    if (fd == -1)
        ERR("shm_open");
    if (ftruncate(fd, sizeof(channel_t)) == -1)
        ERR("ftruncate");
    channel_t* ch = mmap(NULL, sizeof(channel_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ch == MAP_FAILED)
        ERR("mmap");
    if (close(fd))
        ERR("close");

    if (TEMP_FAILURE_RETRY(sem_wait(gate)) == -1)
        ERR("sem_wait");
    if (ch->status == CH_UNINIT)  // first opener initializes the primitives
    {
        init_shared_mutex(&ch->mtx, 0);
        init_shared_cond(&ch->prod_cv);
        init_shared_cond(&ch->cons_cv);
        ch->length = 0;
        ch->status = CH_EMPTY;
    }
    if (sem_post(gate))
        ERR("sem_post");
    if (sem_close(gate))
        ERR("sem_close");
    return ch;
}

void channel_close(channel_t* ch)
{
    if (munmap(ch, sizeof(channel_t)))
        ERR("munmap");
}

// Put `length` bytes. Blocks while the slot is OCCUPIED. Returns 0, or 1 if the
// payload does not fit.
int channel_produce(channel_t* ch, const char* src, uint16_t length)
{
    if (length > CHANNEL_SIZE)
        return 1;
    if (pthread_mutex_lock(&ch->mtx))
        ERR("pthread_mutex_lock");
    while (ch->status == CH_OCCUPIED)  // while, not if: re-check after wakeup
        if (pthread_cond_wait(&ch->prod_cv, &ch->mtx))
            ERR("pthread_cond_wait");

    memcpy(ch->data, src, length);
    ch->length = length;
    ch->status = CH_OCCUPIED;

    if (pthread_cond_signal(&ch->cons_cv))  // wake one consumer
        ERR("pthread_cond_signal");
    if (pthread_mutex_unlock(&ch->mtx))
        ERR("pthread_mutex_unlock");
    return 0;
}

// Take a buffer into dst (size >= CHANNEL_SIZE). Blocks while EMPTY. Returns 0
// on data, or 1 if the channel is DEPLETED (end of stream).
int channel_consume(channel_t* ch, char* dst, uint16_t* length)
{
    if (pthread_mutex_lock(&ch->mtx))
        ERR("pthread_mutex_lock");
    while (ch->status == CH_EMPTY)
        if (pthread_cond_wait(&ch->cons_cv, &ch->mtx))
            ERR("pthread_cond_wait");

    if (ch->status == CH_DEPLETED)
    {
        if (pthread_mutex_unlock(&ch->mtx))
            ERR("pthread_mutex_unlock");
        return 1;
    }

    memcpy(dst, ch->data, ch->length);
    *length = ch->length;
    ch->length = 0;
    ch->status = CH_EMPTY;

    if (pthread_cond_signal(&ch->prod_cv))  // wake one producer
        ERR("pthread_cond_signal");
    if (pthread_mutex_unlock(&ch->mtx))
        ERR("pthread_mutex_unlock");
    return 0;
}

// Mark the channel depleted and wake EVERY blocked consumer (broadcast) so they
// each observe the end-of-stream and return.
// IMPORTANT: wait for the slot to drain first (like a final producer would),
// otherwise we would overwrite an in-flight OCCUPIED message that no consumer
// has read yet and silently lose the last payload.
void channel_deplete(channel_t* ch)
{
    if (pthread_mutex_lock(&ch->mtx))
        ERR("pthread_mutex_lock");
    while (ch->status == CH_OCCUPIED)
        if (pthread_cond_wait(&ch->prod_cv, &ch->mtx))
            ERR("pthread_cond_wait");
    ch->status = CH_DEPLETED;
    if (pthread_cond_broadcast(&ch->cons_cv))
        ERR("pthread_cond_broadcast");
    if (pthread_mutex_unlock(&ch->mtx))
        ERR("pthread_mutex_unlock");
}

void usage(const char* name)
{
    fprintf(stderr, "USAGE: %s in_channel out_channel\n", name);
    fprintf(stderr, "  reads from in_channel, transforms, writes to out_channel\n");
    exit(EXIT_FAILURE);
}

int main(int argc, char** argv)
{
    if (argc != 3)
        usage(argv[0]);

    channel_t* in = channel_open(argv[1]);
    channel_t* out = channel_open(argv[2]);

    // ---- TODO: real processing loop. Skeleton: pull, transform, push. ----
    char buf[CHANNEL_SIZE];
    uint16_t len;
    while (channel_consume(in, buf, &len) == 0)
    {
        // transform `buf`/`len` here, then forward it
        if (channel_produce(out, buf, len) == 1)
            fprintf(stderr, "payload too big for out channel\n");
    }
    // input depleted -> propagate end-of-stream downstream
    channel_deplete(out);

    channel_close(in);
    channel_close(out);
    return EXIT_SUCCESS;
}
