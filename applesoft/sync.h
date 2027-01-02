#ifndef ACCEL_APPLESOFT_SYNC_H
#define ACCEL_APPLESOFT_SYNC_H

#include <stdbool.h>

typedef enum {
    AS_SYNC_SAME = 0,
    AS_SYNC_NATIVE_IMPORTED,
    AS_SYNC_ACCEL_NEWER,
    AS_SYNC_CONFLICT,
    AS_SYNC_NATIVE_INVALID,
    AS_SYNC_EMPTY_NATIVE_IGNORED,
    AS_SYNC_ERROR
} AsSyncResult;

/* Three-way synchronization performed whenever the slot stub sends its session
   marker after PR#n/Cn00G. */
AsSyncResult as_sync_on_entry(void);

/* Explicit user overrides. */
bool as_sync_import_native(void);   /* native -> accelerator, even NEW/empty */
bool as_sync_export_native(void);   /* accelerator -> native, stay accelerated */

/* NATIVE uses this variant so an immediately-returning empty native program
   can still be recognized as a deliberate NEW during the same Pico uptime. */
bool as_sync_prepare_native_exit(void);

#endif
