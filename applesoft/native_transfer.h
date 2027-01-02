#ifndef ACCEL_APPLESOFT_NATIVE_TRANSFER_H
#define ACCEL_APPLESOFT_NATIVE_TRANSFER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool valid;
    uint16_t start;
    uint16_t end;       /* first byte after the $0000 end sentinel */
    uint16_t memsiz;
    uint16_t line_count;
    uint32_t checksum;  /* same canonical checksum as as_program_checksum() */
} AsNativeProgramInfo;

/* Inspect the Apple II's native Applesoft linked-line program without changing
   the RP2350 copy.  The Apple-side stub is active while this runs. */
bool as_native_probe_program(AsNativeProgramInfo *info);

/* Replace the RP2350 program with a previously-probed native program.  The
   Apple is stopped in the accelerator stub, so the native image cannot change
   between probe and import. */
bool as_native_import_program(const AsNativeProgramInfo *info);

/* Export the RP2350 tokenized program into the Apple II's native Applesoft
   program area.  Accelerator tokens use canonical Applesoft $80-$EA values. */
bool as_native_export_program(void);

/* Export diagnostics. */
uint16_t as_native_export_start(void);
uint16_t as_native_export_end(void);
uint16_t as_native_export_memsiz(void);
uint32_t as_native_export_required(void);

#endif
