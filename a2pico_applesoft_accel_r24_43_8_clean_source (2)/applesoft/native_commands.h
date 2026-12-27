#ifndef APPLESOFT_NATIVE_COMMANDS_H
#define APPLESOFT_NATIVE_COMMANDS_H

#include <stdbool.h>
#include <stdint.h>

/* Returns false if the accelerated program cannot be exported to the native
   Applesoft RAM area; in that case the card remains active. */
bool as_cmd_native(void);
bool as_cmd_native_fallback_candidate(const char *line);
bool as_cmd_native_fallback(const char *line);
bool as_cmd_catalog_bridge_candidate(const char *line);
typedef enum { AS_CAT_FAILED, AS_CAT_COMPLETE, AS_CAT_HANDOFF } AsCatalogResult;
AsCatalogResult as_cmd_catalog_bridge(const char *line);
bool as_cmd_take_catalog_return_pending(void);
void as_cmd_set_active_marker(bool active);
/* R24.43 virtualizes the historical $5FFE/$5FFF marker so relocated BASIC
   programs may safely occupy those addresses. */
bool as_cmd_active_marker_peek(uint16_t addr, uint8_t *value);
void as_cmd_monitor(void);
void as_cmd_boot_slot6(void);
void as_cmd_print_demo(void);

#endif
