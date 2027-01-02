#ifndef ACCEL_APPLESOFT_PRODOS_H
#define ACCEL_APPLESOFT_PRODOS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool as_prodos_available(void);
bool as_prodos_load(const char *pathname);
bool as_prodos_save(const char *pathname);
bool as_prodos_catalog(const char *pathname);

/* R20 housekeeping / BASIC.SYSTEM-style direct commands. */
bool as_prodos_delete(const char *pathname);
bool as_prodos_rename(const char *old_pathname, const char *new_pathname);
bool as_prodos_prefix_get(char *out, size_t cap);
bool as_prodos_prefix_set(const char *pathname);
bool as_prodos_lock(const char *pathname, bool locked);
/* type_name may be NULL/empty (TXT), TXT, BAS, BIN, SYS, or DIR. */
bool as_prodos_create(const char *pathname, const char *type_name);

uint8_t as_prodos_last_error(void);
const char *as_prodos_error_text(uint8_t err);

#endif
