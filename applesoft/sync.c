#include "applesoft/sync.h"
#include "applesoft/native_transfer.h"
#include "applesoft/persistence.h"
#include "applesoft/program.h"
#include "applesoft/runtime.h"

#include <stdint.h>

/* True only while this RP2350 instance has deliberately handed control to
   native Applesoft.  It is intentionally not persisted: after a power cycle we
   will not automatically interpret an empty Apple RAM program as a deliberate
   native NEW. */
static bool native_return_armed;

static bool commit_import(const AsNativeProgramInfo *native) {
    if (!as_native_import_program(native)) return false;
    as_runtime_init();
    as_runtime_set_program_base(native->start);
    as_runtime_adopt_native_memory();
    as_persist_set_native_baseline(native->checksum);
    if (!as_persist_save()) return false;
    return true;
}

static bool commit_export(bool arm_return) {
    if (!as_native_export_program()) return false;
    as_persist_set_native_baseline(as_program_checksum());
    if (!as_persist_save()) return false;
    if (arm_return) native_return_armed = true;
    return true;
}

AsSyncResult as_sync_on_entry(void) {
    AsNativeProgramInfo native;
    if (!as_native_probe_program(&native)) {
        native_return_armed = false;
        return AS_SYNC_NATIVE_INVALID;
    }

    const uint32_t accel = as_program_checksum();
    const uint32_t nsum = native.checksum;
    uint32_t base = 0;
    const bool have_base = as_persist_get_native_baseline(&base);

    if (accel == nsum) {
        /* Already identical. For a real non-empty native program, still adopt
           its TXTTAB/memory limits: checksum equality says nothing about where
           the linked-line image lives. This is essential for $4001 BAS files.
           If an R24.42 autosave contained the same program but no BASE metadata,
           persist the newly discovered relocated base now so a later cold boot
           with empty native RAM cannot silently fall back to $0801. */
        if (native.line_count != 0) {
            bool base_changed = as_runtime_program_base() != native.start;
            as_runtime_set_program_base(native.start);
            as_runtime_adopt_native_memory();
            if (base_changed) {
                as_persist_set_native_baseline(nsum);
                if (!as_persist_save()) {
                    native_return_armed = false;
                    return AS_SYNC_ERROR;
                }
            }
        }
        native_return_armed = false;
        return AS_SYNC_SAME;
    }

    /* R24.38: entering the accelerator with PR#n is an explicit request to
       accelerate the BASIC program currently loaded in Apple RAM.  Therefore
       a structurally-valid, non-empty native program wins over a different
       persisted accelerator copy.  This fixes the common workflow:
           NATIVE -> LOAD/RUN a program -> PR#n
       where the older three-way baseline logic could report a conflict and
       leave the newly loaded native program unavailable in accelerated mode.
       Empty native RAM remains protected by the logic below so a cold/warm
       Apple session cannot erase a useful persisted accelerator program. */
    if (native.line_count != 0) {
        bool ok = commit_import(&native);
        native_return_armed = false;
        return ok ? AS_SYNC_NATIVE_IMPORTED : AS_SYNC_ERROR;
    }

    if (have_base) {
        const bool accel_changed = accel != base;
        const bool native_changed = nsum != base;

        if (!accel_changed && native_changed) {
            /* Protect a persistent accelerator program from a power-cycle
               empty native RAM image.  An empty native program is imported
               automatically only when this Pico itself just executed NATIVE;
               otherwise IMPORT remains the explicit override. */
            if (native.line_count == 0 && !native_return_armed) {
                native_return_armed = false;
                return AS_SYNC_EMPTY_NATIVE_IGNORED;
            }
            bool ok = commit_import(&native);
            native_return_armed = false;
            return ok ? AS_SYNC_NATIVE_IMPORTED : AS_SYNC_ERROR;
        }

        if (accel_changed && !native_changed) {
            native_return_armed = false;
            return AS_SYNC_ACCEL_NEWER;
        }

        /* Both sides moved away from the common base and differ from each
           other.  There is no honest way to infer which edit is newer, so do
           not destroy either copy. */
        native_return_armed = false;
        return AS_SYNC_CONFLICT;
    }

    /* First R14 session after an older firmware has no common-base checksum.
       Importing a non-empty native program is unambiguous only when the RP copy
       is empty.  Otherwise preserve both and ask for IMPORT/EXPORT. */
    if (as_program_count() == 0 && native.line_count != 0) {
        bool ok = commit_import(&native);
        native_return_armed = false;
        return ok ? AS_SYNC_NATIVE_IMPORTED : AS_SYNC_ERROR;
    }

    if (native.line_count == 0) {
        native_return_armed = false;
        return AS_SYNC_ACCEL_NEWER;
    }

    native_return_armed = false;
    return AS_SYNC_CONFLICT;
}

bool as_sync_import_native(void) {
    AsNativeProgramInfo native;
    if (!as_native_probe_program(&native)) return false;
    bool ok = commit_import(&native);
    native_return_armed = false;
    return ok;
}

bool as_sync_export_native(void) {
    return commit_export(false);
}

bool as_sync_prepare_native_exit(void) {
    return commit_export(true);
}
