#ifndef WILI_CUSTOM_CORE_RUNTIME_H
#define WILI_CUSTOM_CORE_RUNTIME_H
#include <stdint.h>
#include "me_bridge.h"
enum {
    CORE_IDLE = 0,
    CORE_JOB = 1,
    CORE_STOP = 2,
    CORE_SET_CLOCK = 3,
    CORE_SYNC_CACHE = 4
};
enum { CORE_STARTING, CORE_READY, CORE_RUNNING, CORE_STOPPED };
typedef struct { unsigned command, state; int result; unsigned rpc_count; } CustomCoreStatus;
typedef struct { unsigned image_bytes, reset, ram, high, low; } CustomCoreBoot;
static inline uintptr_t customCoreUncachedAddress(uintptr_t address)
{
    /* Kernel modules may be relocated to a physical or cached kernel address. */
    return (address & 0x1fffffffu) | 0xa0000000u;
}
int customCoreStart(uint32_t entry, CustomCoreBoot *boot);
void customCoreSetEntry(uint32_t entry);
void customCoreSyncCache(void);
void customCoreSubmit(MeJob *job);
void customCoreSetClock(uint32_t cpu_num, uint32_t cpu_den, uint32_t bus_num, uint32_t bus_den);
void customCoreStop(void);
CustomCoreStatus customCoreStatus(void);
/* Restores the saved ME reset vector after a boot failure or explicit module
 * unload. Normal playback shutdown keeps the lightweight Custom Core resident
 * on ME so Sony scePowerSetClockFrequency() RPCs continue working seamlessly. */
void customCoreRestore(void);
#endif
