#define _DEFAULT_SOURCE   /* localtime_r under -std=c99 on host */
#include "log.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* bs_log is called from the worker thread, the UI thread and
 * sysutil callbacks. Without a lock, two appends can interleave
 * mid-line (and localtime's static buffer can tear). The mutex
 * is created in bs_log_init, which main() runs before any
 * thread exists; a NULL mutex (tests that never init) simply
 * skips locking. */
#ifdef BS_HOST
#include <pthread.h>
static pthread_mutex_t *log_lock;
#else
#include <SDL.h>
static SDL_mutex *log_lock;
#endif

static char log_path[512];
static unsigned log_calls;

static void lock_acquire(void)
{
    if (!log_lock) return;
#ifdef BS_HOST
    pthread_mutex_lock(log_lock);
#else
    SDL_mutexP(log_lock);
#endif
}

static void lock_release(void)
{
    if (!log_lock) return;
#ifdef BS_HOST
    pthread_mutex_unlock(log_lock);
#else
    SDL_mutexV(log_lock);
#endif
}

void bs_log_init(const char *path)
{
    if (path) snprintf(log_path, sizeof(log_path), "%s", path);
    else log_path[0] = 0;
    if (!log_lock) {
#ifdef BS_HOST
        static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
        log_lock = &m;
#else
        log_lock = SDL_CreateMutex();
#endif
    }
}

static long log_size(void)
{
    FILE *f = fopen(log_path, "rb");
    if (!f) return -1;
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    fclose(f);
    return size;
}

static void rotate_locked(void)
{
    if (log_size() < BS_LOG_MAX_BYTES) return;
    char old[560];
    snprintf(old, sizeof(old), "%s.old", log_path);
    remove(old);
    rename(log_path, old);
}

void bs_log(const char *fmt, ...)
{
    if (!log_path[0]) return;
    lock_acquire();
    /* Startup rotation alone would let one very long session
     * outgrow the cap; re-check cheaply every 128 lines. */
    if ((++log_calls & 127) == 0) rotate_locked();
    FILE *f = fopen(log_path, "a");
    if (f) {
        time_t now = time(NULL);
        struct tm lt;
        if (localtime_r(&now, &lt))
            fprintf(f, "[%02d:%02d:%02d] ", lt.tm_hour, lt.tm_min, lt.tm_sec);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fputc('\n', f);
        fclose(f);
    }
    lock_release();
}

void bs_log_rotate(void)
{
    if (!log_path[0]) return;
    lock_acquire();
    rotate_locked();
    lock_release();
}
