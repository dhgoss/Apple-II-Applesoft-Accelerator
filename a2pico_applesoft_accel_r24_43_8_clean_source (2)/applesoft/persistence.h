#ifndef ACCEL_APPLESOFT_PERSISTENCE_H
#define ACCEL_APPLESOFT_PERSISTENCE_H

#include <stdbool.h>
#include <stdint.h>

/* Load the newest valid autosave from Pico flash. Safe before core1 starts. */
bool as_persist_load(void);

/* Save the current tokenized program to Pico flash. The Apple-side stub must
   be active; this routine temporarily moves it into Apple RAM while XIP is
   unavailable. */
bool as_persist_save(void);

/* Metadata for diagnostics/UI. */
bool as_persist_has_image(void);
uint32_t as_persist_generation(void);

/* Checksum of the last program state deliberately shared with native
   Applesoft.  This is the three-way-sync base used by R14. */
bool as_persist_get_native_baseline(uint32_t *checksum);
void as_persist_set_native_baseline(uint32_t checksum);
void as_persist_clear_native_baseline(void);

#endif
