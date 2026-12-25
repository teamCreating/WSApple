// Exercise Darwin libpthread's contended psynch rwlock slow path.
typedef struct { long sig; char storage[192]; } pthread_rwlock_t;
extern int pthread_rwlock_init(pthread_rwlock_t *, const void *);
extern int pthread_rwlock_rdlock(pthread_rwlock_t *);
extern int pthread_rwlock_tryrdlock(pthread_rwlock_t *);
extern int pthread_rwlock_wrlock(pthread_rwlock_t *);
extern int pthread_rwlock_trywrlock(pthread_rwlock_t *);
extern int pthread_rwlock_unlock(pthread_rwlock_t *);
extern int pthread_rwlock_destroy(pthread_rwlock_t *);
extern int sched_yield(void);
extern int usleep(unsigned);
extern void *dispatch_get_global_queue(long, unsigned long);
extern void dispatch_async_f(void *, void *, void (*)(void *));
extern void *dispatch_semaphore_create(long);
extern long dispatch_semaphore_wait(void *, unsigned long long);
extern long dispatch_semaphore_signal(void *);
extern void dispatch_release(void *);
extern long write(int, const void *, unsigned long);

enum { EBUSY = 16 };
static pthread_rwlock_t rw;
static void *done;
static _Atomic int stage;
static _Atomic int errors;
static _Atomic int reads_ok;
static _Atomic int writes_ok;
static int shared_value;

static void reader_after_writer(void *unused) {
    (void)unused;
    if (pthread_rwlock_tryrdlock(&rw) != EBUSY) { errors = 10; dispatch_semaphore_signal(done); return; }
    stage += 1;
    if (pthread_rwlock_rdlock(&rw)) { errors = 11; dispatch_semaphore_signal(done); return; }
    if (shared_value != 41) errors = 12;
    reads_ok += 1;
    if (pthread_rwlock_unlock(&rw)) errors = 13;
    dispatch_semaphore_signal(done);
}

static void writer_after_reader(void *unused) {
    (void)unused;
    if (pthread_rwlock_trywrlock(&rw) != EBUSY) { errors = 20; dispatch_semaphore_signal(done); return; }
    stage = 1;
    if (pthread_rwlock_wrlock(&rw)) { errors = 21; dispatch_semaphore_signal(done); return; }
    if (shared_value != 41) errors = 22;
    shared_value = 42;
    writes_ok += 1;
    if (pthread_rwlock_unlock(&rw)) errors = 23;
    dispatch_semaphore_signal(done);
}

static void trailing_reader(void *unused) {
    (void)unused;
    if (pthread_rwlock_rdlock(&rw)) { errors = 30; dispatch_semaphore_signal(done); return; }
    if (shared_value != 42) errors = 31;
    reads_ok += 1;
    if (pthread_rwlock_unlock(&rw)) errors = 32;
    dispatch_semaphore_signal(done);
}

static void stress_worker(void *ctx) {
    int id = (int)(long)ctx;
    for (int i = 0; i < 40; ++i) {
        if ((i + id) % 3 == 0) {
            if (pthread_rwlock_wrlock(&rw)) { errors = 40; break; }
            ++shared_value;
            if (pthread_rwlock_unlock(&rw)) { errors = 41; break; }
        } else {
            if (pthread_rwlock_rdlock(&rw)) { errors = 42; break; }
            volatile int v = shared_value;
            if (v < 42) errors = 43;
            if ((i & 3) == 0) sched_yield();
            if (pthread_rwlock_unlock(&rw)) { errors = 44; break; }
        }
    }
    dispatch_semaphore_signal(done);
}

int main(void) {
    if (pthread_rwlock_init(&rw, 0)) return 1;
    void *queue = dispatch_get_global_queue(0, 0);
    done = dispatch_semaphore_create(0);
    if (!queue || !done) return 2;

    // 1. Writer blocks two concurrent readers, then wakes both on unlock.
    stage = 0;
    if (pthread_rwlock_wrlock(&rw)) return 3;
    shared_value = 10;
    dispatch_async_f(queue, 0, reader_after_writer);
    dispatch_async_f(queue, 0, reader_after_writer);
    for (int i = 0; i < 5000 && stage < 2; ++i) sched_yield();
    if (stage != 2 || errors) return 4;
    shared_value = 41;
    if (pthread_rwlock_unlock(&rw)) return 5;
    if (dispatch_semaphore_wait(done, ~0ull) || dispatch_semaphore_wait(done, ~0ull)) return 6;
    if (errors || reads_ok != 2) return 7;

    // 2. Reader blocks a writer and a trailing reader behind the writer.
    stage = 0;
    if (pthread_rwlock_rdlock(&rw)) return 8;
    dispatch_async_f(queue, 0, writer_after_reader);
    for (int i = 0; i < 5000 && stage < 1; ++i) sched_yield();
    if (stage != 1 || errors) return 9;
    dispatch_async_f(queue, 0, trailing_reader);
    usleep(5000);
    if (pthread_rwlock_unlock(&rw)) return 10;
    if (dispatch_semaphore_wait(done, ~0ull) || dispatch_semaphore_wait(done, ~0ull)) return 11;
    if (errors || writes_ok != 1 || reads_ok != 3 || shared_value != 42) return 12;

    // 3. Contended mixed reader/writer stress loop (4 workers x 40 ops).
    for (long w = 0; w < 4; ++w)
        dispatch_async_f(queue, (void *)w, stress_worker);
    for (int w = 0; w < 4; ++w)
        if (dispatch_semaphore_wait(done, ~0ull)) return 13;
    // Worker w writes when (i + w) % 3 == 0 for i in 0..39:
    // w=0: 14, w=1: 13, w=2: 13, w=3: 14 => 54 writes total.
    if (errors || shared_value != 42 + 54) return 14;

    dispatch_release(done);
    if (pthread_rwlock_destroy(&rw)) return 15;
    static const char ok[] = "rwlock ok\n";
    write(1, ok, sizeof ok - 1);
    return 0;
}
