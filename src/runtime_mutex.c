/* PS4 mutex handles backed by native Windows winpthreads. */
#define _GNU_SOURCE
#include "runtime.h"
#include "diagnostic_trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#define MUTEX_POOL_CAP 65536
#define COND_POOL_CAP 65536
typedef struct { int type; } GuestAttr;
typedef struct { pthread_mutex_t native; uint32_t state; uint32_t pad; } GuestMutex;
static GuestMutex mutex_pool[MUTEX_POOL_CAP];
static size_t mutex_pool_next;
static _Atomic size_t created, locks, unlocks;
static GuestMutex *valid_mutex(uintptr_t value) {
    uintptr_t base = (uintptr_t)mutex_pool;
    if (value < base || value >= base + sizeof(mutex_pool)) return NULL;
    if ((value - base) % sizeof(GuestMutex) != 0) return NULL;
    GuestMutex *m = (GuestMutex *)value;
    return __atomic_load_n(&m->state, __ATOMIC_ACQUIRE) == 1 ? m : NULL;
}
static int32_t orbis_error(int e) {
    if (!e) return 0;
    unsigned code;
    switch (e) {
    case EPERM: code=1; break;
    case ENOMEM: code=12; break;
    case EBUSY: code=16; break;
    case EINVAL: code=22; break;
    case EAGAIN: code=35; break;
    case EDEADLK: code=11; break;
    default: fprintf(stderr, "STOP: unmapped host pthread error %d\n", e); _exit(21);
    }
    return (int32_t)(UINT32_C(0x80020000) | code);
}
static ABI int32_t attr_init(GuestAttr **out) {
    if (!out) return orbis_error(EINVAL);
    GuestAttr *attr = malloc(sizeof(*attr));
    if (!attr) return orbis_error(ENOMEM);
    attr->type = 1; *out = attr; return 0;
}
static ABI int32_t attr_type(GuestAttr **attr, int type) {
    if (!attr || !*attr || type < 1 || type > 4) return orbis_error(EINVAL);
    (*attr)->type = type; return 0;
}
/* Priority protocols need a PS4 scheduler; the value is validated and recorded only. */
static ABI int32_t attr_protocol(GuestAttr **attr, int protocol) {
    if (!attr || !*attr || protocol < 0 || protocol > 2) return orbis_error(EINVAL);
    return 0;
}
static ABI int32_t attr_destroy(GuestAttr **attr) {
    if (!attr || !*attr) return orbis_error(EINVAL);
    free(*attr); *attr = NULL; return 0;
}
static ABI int32_t mutex_init(GuestMutex **out, GuestAttr **attr, const char *name) {
    (void)name;
    if (!out || (attr && !*attr)) return orbis_error(EINVAL);
    int type = attr ? (*attr)->type : 1;
    if (type < 1 || type > 4) return orbis_error(EINVAL);
    size_t idx = __atomic_fetch_add(&mutex_pool_next, 1, __ATOMIC_RELAXED);
    if (idx >= MUTEX_POOL_CAP) return orbis_error(ENOMEM);
    GuestMutex *mutex = &mutex_pool[idx];
    pthread_mutexattr_t native_attr;
    int e = pthread_mutexattr_init(&native_attr);
    if (e) return orbis_error(e);
    int native_type = type == 2 ? PTHREAD_MUTEX_RECURSIVE : type == 3 ? PTHREAD_MUTEX_NORMAL : PTHREAD_MUTEX_ERRORCHECK;
    e = pthread_mutexattr_settype(&native_attr, native_type);
    if (!e) e = pthread_mutex_init(&mutex->native, &native_attr);
    pthread_mutexattr_destroy(&native_attr);
    if (e) return orbis_error(e);
    __atomic_store_n(&mutex->state, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(out, mutex, __ATOMIC_RELEASE); ++created; return 0;
}
static pthread_mutex_t static_init = PTHREAD_MUTEX_INITIALIZER;
/* Statically initialized handles (0/1) are created once, even under contention.
 * Returns the validated pointer via *out so callers never dereference stale or uninitialized guest bytes. */
static int32_t ensure_mutex(GuestMutex **mutex, GuestMutex **out) {
    if (!mutex) return orbis_error(EINVAL);
    uintptr_t value = __atomic_load_n((uintptr_t *)mutex, __ATOMIC_ACQUIRE);
    if (value == 2) return orbis_error(EINVAL);
    if (value > 2) {
        GuestMutex *m = valid_mutex(value);
        if (!m) return orbis_error(EINVAL);
        *out = m;
        return 0;
    }
    pthread_mutex_lock(&static_init);
    int32_t e = 0;
    value = __atomic_load_n((uintptr_t *)mutex, __ATOMIC_ACQUIRE);
    if (value < 2) {
        GuestMutex *created_mutex = NULL;
        e = mutex_init(&created_mutex, NULL, NULL);
        if (!e) {
            __atomic_store_n(mutex, created_mutex, __ATOMIC_RELEASE);
            value = (uintptr_t)created_mutex;
        }
    } else if (value == 2) {
        e = orbis_error(EINVAL);
    }
    pthread_mutex_unlock(&static_init);
    if (!e) {
        GuestMutex *m = valid_mutex(value);
        if (!m) return orbis_error(EINVAL);
        *out = m;
    }
    return e;
}
static ABI int32_t mutex_lock(GuestMutex **mutex) {
    GuestMutex *m = NULL;
    int32_t e = ensure_mutex(mutex, &m);
    if (e) return e;
    So5DiagScope diagnostic = so5_diag_begin(SO5_DIAG_MUTEX, (uintptr_t)m);
    e = orbis_error(pthread_mutex_lock(&m->native));
    so5_diag_end(diagnostic);
    if (!e) ++locks;
    return e;
}
static ABI int32_t mutex_trylock(GuestMutex **mutex) {
    GuestMutex *m = NULL;
    int32_t e = ensure_mutex(mutex, &m);
    if (e) return e;
    e = orbis_error(pthread_mutex_trylock(&m->native));
    if (!e) ++locks;
    return e;
}
static ABI int32_t mutex_unlock(GuestMutex **mutex) {
    if (!mutex) return orbis_error(EINVAL);
    uintptr_t value = __atomic_load_n((uintptr_t *)mutex, __ATOMIC_ACQUIRE);
    if (value == 2) return orbis_error(EINVAL);
    if (value < 2) return orbis_error(EPERM);
    GuestMutex *m = valid_mutex(value);
    if (!m) return orbis_error(EINVAL);
    int32_t e = orbis_error(pthread_mutex_unlock(&m->native));
    if (!e) ++unlocks;
    return e;
}
static ABI int32_t mutex_destroy(GuestMutex **mutex) {
    if (!mutex) return orbis_error(EINVAL);
    uintptr_t value = __atomic_load_n((uintptr_t *)mutex, __ATOMIC_ACQUIRE);
    if (value == 2) return orbis_error(EINVAL);
    if (value < 2) {
        __atomic_store_n((uintptr_t *)mutex, (uintptr_t)2, __ATOMIC_RELEASE);
        return 0;
    }
    if (!valid_mutex(value)) return orbis_error(EINVAL);
    if (!__atomic_compare_exchange_n((uintptr_t *)mutex, &value, (uintptr_t)2, 0,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return orbis_error(EINVAL);
    }
    /* Retire without calling pthread_mutex_destroy/free: concurrent middleware threads
     * may still hold `value` loaded just before destroy and finish their lock/unlock safely. */
    return 0;
}
static int deadline_after(struct timespec *end, uint64_t usec) {
    if (clock_gettime(CLOCK_REALTIME, end)) return errno;
    uint64_t ns = (uint64_t)end->tv_nsec + (usec % 1000000) * 1000;
    end->tv_sec += (time_t)(usec / 1000000 + ns / 1000000000);
    end->tv_nsec = (long)(ns % 1000000000);
    return 0;
}
static int32_t timed_error(int e) { return e == ETIMEDOUT ? (int32_t)UINT32_C(0x8002003c) : orbis_error(e); }
static ABI int32_t mutex_timedlock(GuestMutex **mutex, uint32_t usec) {
    GuestMutex *m = NULL;
    int32_t e = ensure_mutex(mutex, &m);
    if (e) return e;
    struct timespec end;
    if (deadline_after(&end, usec)) return orbis_error(EINVAL);
    So5DiagScope diagnostic = so5_diag_begin(SO5_DIAG_MUTEX, (uintptr_t)m);
    e = timed_error(pthread_mutex_timedlock(&m->native, &end));
    so5_diag_end(diagnostic);
    if (!e) ++locks;
    return e;
}
/* Condition variables: opaque handles over host pthread_cond (CLOCK_REALTIME,
 * like FreeBSD's default), sharing the host mutex behind GuestMutex. */
typedef struct { pthread_cond_t native; uint32_t state; uint32_t pad; } GuestCond;
static GuestCond cond_pool[COND_POOL_CAP];
static size_t cond_pool_next;
static _Atomic size_t conds, waits, wakeups;
static GuestCond *valid_cond(uintptr_t value) {
    uintptr_t base = (uintptr_t)cond_pool;
    if (value < base || value >= base + sizeof(cond_pool)) return NULL;
    if ((value - base) % sizeof(GuestCond) != 0) return NULL;
    GuestCond *c = (GuestCond *)value;
    return __atomic_load_n(&c->state, __ATOMIC_ACQUIRE) == 1 ? c : NULL;
}
static ABI int32_t cond_init(GuestCond **out, void **attr, const char *name) {
    (void)attr; (void)name;
    if (!out) return orbis_error(EINVAL);
    size_t idx = __atomic_fetch_add(&cond_pool_next, 1, __ATOMIC_RELAXED);
    if (idx >= COND_POOL_CAP) return orbis_error(ENOMEM);
    GuestCond *c = &cond_pool[idx];
    int e = pthread_cond_init(&c->native, NULL);
    if (e) return orbis_error(e);
    __atomic_store_n(&c->state, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(out, c, __ATOMIC_RELEASE); ++conds; return 0;
}
static int32_t ensure_cond(GuestCond **cond, GuestCond **out) {
    if (!cond) return orbis_error(EINVAL);
    uintptr_t value = __atomic_load_n((uintptr_t *)cond, __ATOMIC_ACQUIRE);
    if (value > 2) {
        GuestCond *c = valid_cond(value);
        if (!c) return orbis_error(EINVAL);
        *out = c;
        return 0;
    }
    pthread_mutex_lock(&static_init);
    int32_t e = 0;
    value = __atomic_load_n((uintptr_t *)cond, __ATOMIC_ACQUIRE);
    if (value <= 2) {
        GuestCond *c = NULL;
        e = cond_init(&c, NULL, NULL);
        if (!e) {
            __atomic_store_n(cond, c, __ATOMIC_RELEASE);
            value = (uintptr_t)c;
        }
    }
    pthread_mutex_unlock(&static_init);
    if (!e) {
        GuestCond *c = valid_cond(value);
        if (!c) return orbis_error(EINVAL);
        *out = c;
    }
    return e;
}
static ABI int32_t cond_destroy(GuestCond **cond) {
    if (!cond) return orbis_error(EINVAL);
    uintptr_t value = __atomic_load_n((uintptr_t *)cond, __ATOMIC_ACQUIRE);
    if (value < 2) return 0;
    if (!valid_cond(value)) return orbis_error(EINVAL);
    __atomic_store_n((uintptr_t *)cond, (uintptr_t)0, __ATOMIC_RELEASE);
    /* Retire without calling pthread_cond_destroy/free so concurrent waiters/signalers stay safe. */
    return 0;
}
static ABI int32_t cond_wait(GuestCond **cond, GuestMutex **mutex) {
    GuestCond *c = NULL;
    int32_t e = ensure_cond(cond, &c);
    if (e) return e;
    if (!mutex) return orbis_error(EINVAL);
    uintptr_t mv = __atomic_load_n((uintptr_t *)mutex, __ATOMIC_ACQUIRE);
    GuestMutex *m = valid_mutex(mv);
    if (!m) return orbis_error(EINVAL);
    ++waits;
    So5DiagScope diagnostic = so5_diag_begin(SO5_DIAG_CONDITION, (uintptr_t)c);
    e = orbis_error(pthread_cond_wait(&c->native, &m->native));
    so5_diag_end(diagnostic);
    return e;
}
static int32_t cond_wait_until(GuestCond **cond, GuestMutex **mutex, const struct timespec *end) {
    GuestCond *c = NULL;
    int32_t e = ensure_cond(cond, &c);
    if (e) return e;
    if (!mutex || !end) return orbis_error(EINVAL);
    uintptr_t mv = __atomic_load_n((uintptr_t *)mutex, __ATOMIC_ACQUIRE);
    GuestMutex *m = valid_mutex(mv);
    if (!m) return orbis_error(EINVAL);
    ++waits;
    So5DiagScope diagnostic = so5_diag_begin(SO5_DIAG_CONDITION, (uintptr_t)c);
    e = timed_error(pthread_cond_timedwait(&c->native, &m->native, end));
    so5_diag_end(diagnostic);
    return e;
}
static ABI int32_t cond_timedwait(GuestCond **cond, GuestMutex **mutex, uint32_t usec) {
    struct timespec end;
    if (deadline_after(&end, usec)) return orbis_error(EINVAL);
    return cond_wait_until(cond, mutex, &end);
}
static ABI int32_t cond_signal(GuestCond **cond) {
    GuestCond *c = NULL;
    int32_t e = ensure_cond(cond, &c);
    if (e) return e;
    ++wakeups; return orbis_error(pthread_cond_signal(&c->native));
}
static ABI int32_t cond_broadcast(GuestCond **cond) {
    GuestCond *c = NULL;
    int32_t e = ensure_cond(cond, &c);
    if (e) return e;
    ++wakeups; return orbis_error(pthread_cond_broadcast(&c->native));
}
/* PS4 timespec uses two signed 64-bit fields: seconds and nanoseconds. */
typedef struct { int64_t sec, nsec; } GuestTimespec;
static ABI int32_t cond_abs_timedwait(GuestCond **cond, GuestMutex **mutex, const GuestTimespec *abs) {
    if (!abs || abs->nsec < 0 || abs->nsec >= 1000000000) return orbis_error(EINVAL);
    struct timespec end = {.tv_sec = (time_t)abs->sec, .tv_nsec = (long)abs->nsec};
    return cond_wait_until(cond, mutex, &end);
}
/* POSIX pthread APIs return positive guest errno values, unlike scePthread. */
static int32_t posix_result(int32_t result) { return result ? (int32_t)((uint32_t)result & 0xffff) : 0; }
static ABI int32_t posix_attr_init(GuestAttr **out) { return posix_result(attr_init(out)); }
static ABI int32_t posix_attr_type(GuestAttr **attr,int type) { return posix_result(attr_type(attr,type)); }
static ABI int32_t posix_attr_destroy(GuestAttr **attr) { return posix_result(attr_destroy(attr)); }
static ABI int32_t posix_mutex_init(GuestMutex **out,GuestAttr **attr) { return posix_result(mutex_init(out,attr,NULL)); }
static ABI int32_t posix_mutex_destroy(GuestMutex **m) { return posix_result(mutex_destroy(m)); }
static ABI int32_t posix_mutex_lock(GuestMutex **m) { return posix_result(mutex_lock(m)); }
static ABI int32_t posix_mutex_trylock(GuestMutex **m) { return posix_result(mutex_trylock(m)); }
static ABI int32_t posix_mutex_unlock(GuestMutex **m) { return posix_result(mutex_unlock(m)); }
static ABI int32_t posix_cond_init(GuestCond **c, void **a) { return posix_result(cond_init(c, a, NULL)); }
static ABI int32_t posix_cond_destroy(GuestCond **c) { return posix_result(cond_destroy(c)); }
static ABI int32_t posix_cond_wait(GuestCond **c, GuestMutex **m) { return posix_result(cond_wait(c, m)); }
static ABI int32_t posix_cond_timedwait(GuestCond **c, GuestMutex **m, const GuestTimespec *t) { return posix_result(cond_abs_timedwait(c, m, t)); }
static ABI int32_t posix_cond_signal(GuestCond **c) { return posix_result(cond_signal(c)); }
static ABI int32_t posix_cond_broadcast(GuestCond **c) { return posix_result(cond_broadcast(c)); }
static ABI int32_t cond_signalto(GuestCond **cond, void *thread) {
    (void)thread;
    return cond_broadcast(cond);
}
static ABI int32_t condattr_init(void **attr) {
    if (!attr) return (int32_t)0x80020016; /* EINVAL */
    *attr=calloc(1,16);
    return *attr ? 0 : (int32_t)0x8002000C; /* ENOMEM */
}
static ABI int32_t condattr_destroy(void **attr) {
    if (!attr || !*attr) return (int32_t)0x80020016;
    free(*attr); *attr=NULL; return 0;
}
uintptr_t runtime_mutex_resolve(const char *name) {
    if (!strcmp(name,"o69RpYO-Mu0#libkernel")) return (uintptr_t)cond_signalto;
    if (!strcmp(name,"m5-2bsNfv7s#libkernel")) return (uintptr_t)condattr_init;
    if (!strcmp(name,"waPcxYiR3WA#libkernel")) return (uintptr_t)condattr_destroy;
    if (!strcmp(name,"0TyVk4MSLt0#libkernel")) return (uintptr_t)posix_cond_init;
    if (!strcmp(name,"RXXqi4CtF8w#libkernel")) return (uintptr_t)posix_cond_destroy;
    if (!strcmp(name,"Op8TBGY5KHg#libkernel")) return (uintptr_t)posix_cond_wait;
    if (!strcmp(name,"27bAgiJmOh0#libkernel")) return (uintptr_t)posix_cond_timedwait;
    if (!strcmp(name,"2MOy+rUfuhQ#libkernel")) return (uintptr_t)posix_cond_signal;
    if (!strcmp(name,"mkx2fVhNMsg#libkernel")) return (uintptr_t)posix_cond_broadcast;
    if (!strcmp(name,"2Tb92quprl0#libkernel")) return (uintptr_t)cond_init;
    if (!strcmp(name,"g+PZd2hiacg#libkernel")) return (uintptr_t)cond_destroy;
    if (!strcmp(name,"WKAXJ4XBPQ4#libkernel")) return (uintptr_t)cond_wait;
    if (!strcmp(name,"BmMjYxmew1w#libkernel")) return (uintptr_t)cond_timedwait;
    if (!strcmp(name,"kDh-NfxgMtE#libkernel")) return (uintptr_t)cond_signal;
    if (!strcmp(name,"JGgj7Uvrl+A#libkernel")) return (uintptr_t)cond_broadcast;
    if (!strcmp(name,"IafI2PxcPnQ#libkernel")) return (uintptr_t)mutex_timedlock;
    if (!strcmp(name,"dQHWEsJtoE4#libkernel")) return (uintptr_t)posix_attr_init;
    if (!strcmp(name,"mDmgMOGVUqg#libkernel")) return (uintptr_t)posix_attr_type;
    if (!strcmp(name,"HF7lK46xzjY#libkernel")) return (uintptr_t)posix_attr_destroy;
    if (!strcmp(name,"ttHNfU+qDBU#libkernel")) return (uintptr_t)posix_mutex_init;
    if (!strcmp(name,"ltCfaGr2JGE#libkernel")) return (uintptr_t)posix_mutex_destroy;
    if (!strcmp(name,"7H0iTOciTLo#libkernel")) return (uintptr_t)posix_mutex_lock;
    if (!strcmp(name,"K-jXhbt2gn4#libkernel")) return (uintptr_t)posix_mutex_trylock;
    if (!strcmp(name,"2Z+PpY6CaJg#libkernel")) return (uintptr_t)posix_mutex_unlock;
    if (!strcmp(name, "F8bUHwAG284#libkernel")) return (uintptr_t)attr_init;
    if (!strcmp(name, "iMp8QpE+XO4#libkernel")) return (uintptr_t)attr_type;
    if (!strcmp(name, "smWEktiyyG0#libkernel")) return (uintptr_t)attr_destroy;
    if (!strcmp(name, "1FGvU0i9saQ#libkernel")) return (uintptr_t)attr_protocol;
    if (!strcmp(name, "cmo1RIYva9o#libkernel")) return (uintptr_t)mutex_init;
    if (!strcmp(name, "9UK1vLZQft4#libkernel")) return (uintptr_t)mutex_lock;
    if (!strcmp(name, "upoVrzMHFeE#libkernel")) return (uintptr_t)mutex_trylock;
    if (!strcmp(name, "tn3VlD0hG60#libkernel")) return (uintptr_t)mutex_unlock;
    if (!strcmp(name, "2Of0f+3mhhE#libkernel")) return (uintptr_t)mutex_destroy;
    return 0;
}
void runtime_mutex_report(void) {
    printf("Runtime: mutexes created=%zu, locks=%zu, unlocks=%zu\n",
           (size_t)created, (size_t)locks, (size_t)unlocks);
    printf("Runtime: condition variables created=%zu, waits=%zu, wakeups=%zu\n",
           (size_t)conds, (size_t)waits, (size_t)wakeups);
}

