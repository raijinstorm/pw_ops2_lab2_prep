# L6 Shared Memory + Synchronization — template cheat sheet

These templates split along **two axes**. Pick one row from each table; almost
every lab is one *(memory source)* × one-or-two *(primitive/pattern)*.

## Axis 1 — where the shared memory comes from

| Source | How | Use when | Template |
|---|---|---|---|
| Anonymous `mmap` | `mmap(NULL,sz,…,MAP_SHARED\|MAP_ANONYMOUS,-1,0)` | one parent + its `fork` children share a region | `anon_shm_fork.c` |
| Named SHM | `shm_open` → `ftruncate` → `mmap` | **unrelated** processes share by name | `named_shm_gate.c`, `named_shm_prodcons.c`, `named_shm_server/client.c` |
| Mapped file | `open` → (`ftruncate`) → `mmap` → `msync` | data must persist to a real file on disk | `mmap_file.c` |

Cleanup rule: every process `munmap`s its own mapping; for named SHM exactly one
"owner" (last to detach, or the server) calls `shm_unlink`. Anonymous mappings
need no unlink (they vanish when the last mapper exits).

## Axis 2 — which primitive / coordination pattern

| Pattern | Primitive | Use when | Lives in |
|---|---|---|---|
| Mutual exclusion | process-shared **mutex** | several fields updated together | shared mem |
| Crash recovery | **robust** mutex + `EOWNERDEAD` + `pthread_mutex_consistent` | an owner may `abort`/die holding the lock | shared mem |
| Phase / init gate | **barrier** (`init_shared_barrier`) | all N must reach a point before any continue | shared mem |
| Producer / consumer | **cond vars** + status field | block until shared state changes | shared mem |
| One-time init | **named semaphore** gate (value 1) | unrelated procs race to initialize one SHM | named sem |
| Limited capacity | **counting semaphore** (value K) | at most K processes in a region | named sem |

`sync_common.h` has a ready helper for each: `init_shared_mutex(&m, robust)`,
`init_shared_cond(&c)`, `init_shared_barrier(&b, n)`, `lock_robust(&m)`,
`sem_gate_open(name)`.

## Template ↔ lab map

| Template | Mirrors | Shows |
|---|---|---|
| `anon_shm_fork.c` | keyboards, Bitronka shop, char-count, pi | anon shm + barrier gate + per-element robust mutexes + crash sim |
| `named_shm_gate.c` | shared Monte-Carlo integration | shm_open + sem init gate + join/detach counter, last one cleans up |
| `named_shm_prodcons.c` | data channel | named shm + cond vars, blocking produce/consume, depletion broadcast |
| `mmap_file.c` | pi `log.txt`, shop file, char-count input | read-only byte view; read/write + `msync` |
| `named_shm_server/client.c` | lecture board | one O_EXCL creator owns lifetime; clients only open existing |

## The two race traps these pre-solve

1. **Init race** (named SHM): `shm_open` gives you zero-filled memory, but two
   processes can both map it before either initializes the mutex. Fix: a named
   semaphore (value 1) gates init; a zero field (`process_count`/`status ==
   UNINIT`) means "still fresh". → `named_shm_gate.c`, `channel_open`.

2. **Dead owner** (any shared mutex): a process that dies holding a normal
   process-shared mutex blocks everyone forever. Fix: make it **robust**; the
   next locker gets `EOWNERDEAD`, repairs state, calls `pthread_mutex_consistent`.
   → `lock_robust` in `sync_common.h`.

## Recipes you'll retype constantly

```c
// process-shared robust mutex
pthread_mutexattr_t a; pthread_mutexattr_init(&a);
pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
pthread_mutexattr_setrobust(&a, PTHREAD_MUTEX_ROBUST);
pthread_mutex_init(&shared->mtx, &a);
pthread_mutexattr_destroy(&a);

// cond-var wait — ALWAYS a while, never an if
pthread_mutex_lock(&m);
while (!condition) pthread_cond_wait(&cv, &m);
... // act; mutex is held here
pthread_mutex_unlock(&m);

// lock two mutexes without deadlock: always lowest index first
if (i > j) { int t=i; i=j; j=t; }
pthread_mutex_lock(&mtx[i]); pthread_mutex_lock(&mtx[j]);
... pthread_mutex_unlock(&mtx[j]); pthread_mutex_unlock(&mtx[i]);
```

## Pitfalls (the ones that actually bite)

- Check `mmap` against `MAP_FAILED`, **not** `NULL`.
- New named SHM has size 0 — `ftruncate` before `mmap` or you `SIGBUS`.
- `mmap` of length 0 fails — guard empty input files.
- `pthread_barrier`/`pthread_cond` need the **pshared attr** to work across
  processes; without it they silently only work within one process.
- A process-shared mutex/cond/barrier **must physically live in shared memory**.
- Depleting a single-slot channel must wait for the slot to drain first, or the
  last in-flight message is lost (see `channel_deplete`).
- Build/link flag: `-pthread -lrt`.

## Build

`make` (sanitizers on) or `make CI=1` (strict `-Werror`). Each template also
compiles standalone, e.g. `gcc -std=c17 anon_shm_fork.c -o x -pthread -lrt`.
