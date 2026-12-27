#ifndef ACCEL_APPLESOFT_RUNTIME_H
#define ACCEL_APPLESOFT_RUNTIME_H
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    AS_OK=0, AS_ERR_SYNTAX, AS_ERR_TYPE, AS_ERR_RANGE, AS_ERR_UNDEF,
    AS_ERR_NOMEM, AS_ERR_STACK, AS_ERR_NEXT, AS_ERR_RETURN, AS_ERR_DATA,
    AS_ERR_BREAK, AS_ERR_IO, AS_ERR_UNSUPPORTED
} AsError;

void as_runtime_init(void);
void as_runtime_clear(void);
AsError as_runtime_immediate(const uint8_t *code,uint16_t len);
AsError as_runtime_run(uint16_t start_line);
/* True once after a non-returning native boot/monitor handoff. */
bool as_runtime_take_native_exit(void);
const char *as_error_text(AsError e);
uint16_t as_runtime_himem(void);
uint16_t as_runtime_lomem(void);
int16_t as_runtime_fre(void);
void as_runtime_adopt_native_memory(void);
/* Logical Applesoft TXTTAB/program base. R24.43 tracks relocated BAS programs
   such as $4001 independently of the RP2350's internal line storage. */
uint16_t as_runtime_program_base(void);
void as_runtime_set_program_base(uint16_t base);

#endif
