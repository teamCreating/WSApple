// Exercise libSystem's joinable pthread path independently of libdispatch.
typedef void *pthread_t;
extern int pthread_create(pthread_t *, const void *, void *(*)(void *), void *);
extern int pthread_join(pthread_t, void **);
extern pthread_t pthread_self(void);
extern int pthread_main_np(void);
extern unsigned pthread_mach_thread_np(pthread_t);
extern int thread_suspend(unsigned);
extern int thread_resume(unsigned);
extern int thread_get_state(unsigned, int, unsigned *, unsigned *);
extern int pthread_threadid_np(pthread_t, unsigned long long *);
extern long write(int, const void *, unsigned long);
extern int usleep(unsigned);

struct Result {
    pthread_t self;
    unsigned long long id;
    unsigned port;
    int on_main;
    unsigned slot;
};

static void *worker(void *arg) {
    struct Result *result = arg;
    result->self = pthread_self();
    result->port = pthread_mach_thread_np(result->self);
    if (pthread_threadid_np(0, &result->id)) return 0;
    result->on_main = pthread_main_np();
    return &result->on_main;
}

// Force two simultaneous pthreads and a join on a still-running thread.
static _Atomic unsigned ready, proceed;
static void *pooled(void *arg) {
    while (!proceed) usleep(10000);
    return arg;
}
static _Atomic unsigned ticks[2];
static void *parallel(void *arg) {
    unsigned slot = ((struct Result *)arg)->slot;
    ++ready;
    while (!proceed) ++ticks[slot];
    return worker(arg);
}

int main(void) {
    pthread_t main_thread = pthread_self();
    if (!main_thread || !pthread_main_np()) return 1;
    struct Result pair[2] = {{.slot = 0}, {.slot = 1}};
    pthread_t children[2];
    for (int i = 0; i < 2; ++i)
        if (pthread_create(children + i, 0, parallel, pair + i)) return 3;
    while (ready != 2) {}
    unsigned port = pthread_mach_thread_np(children[0]);
    if (thread_resume(port) != 5 || thread_suspend(port) || thread_suspend(port)) return 8;
    unsigned frozen = ticks[0];
    unsigned long long state[34];
    unsigned count = 67;
    if (thread_get_state(port, 6, (unsigned *)state, &count) != 4) return 250;
    count = 68;
    if (thread_get_state(port, 6, (unsigned *)state, &count) || count != 68 ||
        !state[31] || (state[31] & 15) || !state[32] || (state[32] & 3)) return 251;
    for (int i = 0; i < 2; ++i) {
        unsigned before = ticks[1];
        while (ticks[1] == before) {}
        if (ticks[0] != frozen || thread_resume(port)) return 9;
    }
    while (ticks[0] == frozen) {}
    proceed = 1;
    for (int i = 0; i < 2; ++i) {
        void *value;
        if (pthread_join(children[i], &value) || value != &pair[i].on_main) return 4;
        if (pair[i].on_main || children[i] != pair[i].self) return 5;
    }
    if (pair[0].id == pair[1].id || pair[0].port == pair[1].port) return 6;

    // Startup pools stay resident while a managed runtime starts its timers.
    // Sleep instead of burning a guest quantum for every blocked worker.
    enum { poolSize = 40 };
    pthread_t pool[poolSize];
    proceed = 0;
    for (int i = 0; i < poolSize; ++i)
        if (pthread_create(&pool[i], 0, pooled, &pool[i])) return 252;
    proceed = 1;
    for (int i = 0; i < poolSize; ++i) {
        void *value = 0;
        if (pthread_join(pool[i], &value) || value != &pool[i]) return 253;
    }

    // Each join must return this round's pointer, even if pthread_t is reused.
    enum { rounds = 40 };
    struct Result results[rounds];
    for (int i = 0; i < rounds; ++i) {
        struct Result *result = &results[i];
        result->self = 0;
        result->on_main = -1;
        pthread_t thread = 0;
        void *value = 0;
        if (pthread_create(&thread, 0, worker, result)) return 10 + i;
        if (!thread || thread == main_thread) return 130 + i;
        if (pthread_join(thread, &value)) return 50 + i;
        if (value != &result->on_main) return 90 + i;
        if (result->self != thread) return 130 + i;
        if (result->on_main) return 170 + i;
        if (!result->port || !result->id || (i && results[i - 1].id == result->id)) return 7;
        if (!pthread_main_np() || pthread_self() != main_thread) return 210 + i;
    }
    static const char ok[] = "pthread ok\n";
    return write(1, ok, sizeof ok - 1) == sizeof ok - 1 ? 0 : 2;
}
