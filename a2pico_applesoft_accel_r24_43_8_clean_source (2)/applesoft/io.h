#ifndef ACCEL_APPLESOFT_IO_H
#define ACCEL_APPLESOFT_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Accelerated Applesoft character I/O routing.
 * Device 0 is the accelerator's fast screen / Apple keyboard path.
 * Devices 1..7 are bridged through the Apple II monitor CSW/KSW vectors. */
void as_io_init(void);
void as_io_session_reset(void);
bool as_io_select_output(uint8_t slot);
bool as_io_select_input(uint8_t slot);
void as_io_reset_devices(void);
uint8_t as_io_output_device(void);
uint8_t as_io_input_device(void);

void as_io_putc(uint8_t c);
void as_io_puts(const char *s);
void as_io_write(const uint8_t *data, size_t len);
void as_io_flush(void);
uint8_t as_io_getc(void);

/* LIST flow control. Returns false when Ctrl-C requests an abort. Ctrl-S
 * pauses until Ctrl-S/Ctrl-Q/another key resumes (Ctrl-C still aborts). */
bool as_io_list_continue(void);

/* Native Apple keyboard latch compatibility.  The 6502 slot stub consumes
 * the physical $C000/$C010 strobe and forwards low-7-bit key bytes through
 * the mailbox, so accelerated PEEK/POKE of $C000/$C010 must observe the
 * virtual latch rather than the already-cleared hardware latch. */
uint8_t as_io_kbd_peek(void);
void as_io_kbd_clear_strobe(void);
uint16_t as_io_column(void);
void as_io_set_column(uint16_t col);

/* Cursor overlay applies only to the accelerator's local text console. */
void as_io_cursor_show(void);
void as_io_cursor_hide(void);

#endif
