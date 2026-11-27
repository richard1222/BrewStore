#include "runtime.h"
#include "log.h"
#include <SDL.h>
#include <sysutil/sysutil.h>

#define BS_CALLBACK_SLOT 0

/* system_flags bits (system_state_event mapping, as in SaberFetch):
 * 0x0101 exit, 0x0121 draw-suspend on, 0x0122 off,
 * 0x0131 menu on, 0x0132 off. */
#define BS_SYS_EXIT 0x01
#define BS_SYS_DRAW 0x02
#define BS_SYS_MENU 0x04

static SDL_atomic_t system_flags;
static SDL_atomic_t osk_event;
static SDL_atomic_t osk_unloaded;
static SDL_atomic_t osk_finish;
static SDL_atomic_t osk_trace;

static void system_event(u64 status, u64 parameter, void *userdata) {
    int flags;
    (void)parameter; (void)userdata;
    if (SDL_AtomicGet(&osk_trace)
        && ((status >= 0x0502 && status <= 0x0506)
            || status == 0x0121 || status == 0x0122
            || status == 0x0131 || status == 0x0132)) {
        bs_log("sysutil event=0x%04llx", (unsigned long long)status);
    }
    /* OSK dialog events are recorded for osk.c to poll. */
    if (status >= 0x0502 && status <= 0x0506)
        SDL_AtomicSet(&osk_event, (int)status);
    /* Finish events go into a sticky latch (first one wins): on
     * confirm the firmware delivers ENTERED/DONE and UNLOADED
     * back-to-back, and UNLOADED would overwrite the finish event
     * in the last-event-wins slot before the poller sees it. */
    if ((status == SYSUTIL_OSK_INPUT_ENTERED
         || status == SYSUTIL_OSK_INPUT_CANCELED
         || status == SYSUTIL_OSK_DONE)
        && SDL_AtomicGet(&osk_finish) == 0)
        SDL_AtomicSet(&osk_finish, (int)status);
    if (status == SYSUTIL_OSK_UNLOADED)
        SDL_AtomicSet(&osk_unloaded, 1);

    flags = SDL_AtomicGet(&system_flags);
    switch (status) {
    case 0x0101: flags |= BS_SYS_EXIT; break;
    case 0x0121: flags |= BS_SYS_DRAW; break;
    case 0x0122: flags &= ~BS_SYS_DRAW; break;
    case 0x0131: flags |= BS_SYS_MENU; break;
    case 0x0132: flags &= ~BS_SYS_MENU; break;
    default: break;
    }
    SDL_AtomicSet(&system_flags, flags);
}

int runtime_init(void) {
    SDL_AtomicSet(&system_flags, 0);
    SDL_AtomicSet(&osk_event, 0);
    SDL_AtomicSet(&osk_unloaded, 0);
    SDL_AtomicSet(&osk_finish, 0);
    SDL_AtomicSet(&osk_trace, 0);
    return sysUtilRegisterCallback(BS_CALLBACK_SLOT, system_event, NULL) != 0;
}

int runtime_exit_requested(void) {
    return SDL_AtomicGet(&system_flags) & BS_SYS_EXIT;
}

int runtime_draw_suspended(void) {
    return SDL_AtomicGet(&system_flags) & (BS_SYS_DRAW | BS_SYS_MENU);
}

void runtime_shutdown(void) {
    sysUtilUnregisterCallback(BS_CALLBACK_SLOT);
}

int runtime_osk_event(void) { return SDL_AtomicGet(&osk_event); }

void runtime_osk_reset(void) {
    SDL_AtomicSet(&osk_event, 0);
    SDL_AtomicSet(&osk_unloaded, 0);
    SDL_AtomicSet(&osk_finish, 0);
}

int runtime_osk_unloaded_take(void) {
    int v = SDL_AtomicGet(&osk_unloaded);
    if (v) SDL_AtomicSet(&osk_unloaded, 0);
    return v;
}

int runtime_osk_finish_take(void) {
    int v = SDL_AtomicGet(&osk_finish);
    if (v) SDL_AtomicSet(&osk_finish, 0);
    return v;
}

int runtime_osk_finish_peek(void) { return SDL_AtomicGet(&osk_finish); }

void runtime_osk_trace(int on) { SDL_AtomicSet(&osk_trace, on ? 1 : 0); }
