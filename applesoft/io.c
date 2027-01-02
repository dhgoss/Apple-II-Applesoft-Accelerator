#include "applesoft/io.h"
#include "apple_bus/mailbox.h"
#include "display/text_console.h"
#include "pico/stdlib.h"

#define IO_BUF_SIZE 192u

static uint8_t out_device;
static uint8_t in_device;
static uint8_t out_buf[IO_BUF_SIZE];
static uint8_t out_len;
static uint16_t out_column;
static uint8_t kbd_last;

static void update_column(uint8_t c) {
    if (c == '\r' || c == '\n') {
        out_column = 0;
    } else if (c == 8 || c == 0x7f) {
        if (out_column) --out_column;
    } else if (c >= 0x20) {
        if (out_column < 255u) ++out_column;
    }
}

void as_io_init(void) {
    out_device = 0;
    in_device = 0;
    out_len = 0;
    out_column = 0;
    kbd_last = 0;
}

void as_io_session_reset(void) {
    /* The Cn00 entry resets the real Apple vectors before sending the session
       marker. Keep the RP-side routing state in lock-step without issuing a
       mailbox command while the entry stub is still starting. */
    out_device = 0;
    in_device = 0;
    out_len = 0;
    out_column = text_console_x();
    kbd_last = 0;
}

void as_io_flush(void) {
    if (out_device == 0) {
        text_console_flush();
        return;
    }
    if (out_len) {
        mb_out_io_write(out_device, out_buf, out_len);
        out_len = 0;
    }
}

bool as_io_select_output(uint8_t slot) {
    if (slot > 7u) return false;
    as_io_flush();
    uint8_t effective = 0;
    if (!mb_out_io_select(0, slot, &effective)) return false;
    out_device = effective;
    out_len = 0;
    out_column = (effective == 0) ? text_console_x() : text_console_x();
    return true;
}

bool as_io_select_input(uint8_t slot) {
    if (slot > 7u) return false;
    uint8_t effective = 0;
    if (!mb_out_io_select(1, slot, &effective)) return false;
    in_device = effective;
    return true;
}

void as_io_reset_devices(void) {
    as_io_flush();
    uint8_t ignored;
    (void)mb_out_io_select(0, 0, &ignored);
    (void)mb_out_io_select(1, 0, &ignored);
    out_device = 0;
    in_device = 0;
    out_len = 0;
    out_column = text_console_x();
}

uint8_t as_io_output_device(void) { return out_device; }
uint8_t as_io_input_device(void) { return in_device; }

void as_io_putc(uint8_t c) {
    if (out_device == 0) {
        text_console_putc((char)c);
        out_column = text_console_x();
        return;
    }

    if (out_len == IO_BUF_SIZE) as_io_flush();
    out_buf[out_len++] = c;
    update_column(c);

    /* CR is a natural device boundary and keeps printers/terminals responsive. */
    if (c == '\r' || out_len == IO_BUF_SIZE) as_io_flush();
}

void as_io_puts(const char *s) {
    if (!s) return;
    while (*s) as_io_putc((uint8_t)*s++);
}

void as_io_write(const uint8_t *data, size_t len) {
    while (len--) as_io_putc(*data++);
}

bool as_io_list_continue(void) {
    uint8_t c;
    if (!mb_key_peek(&c)) return true;
    c &= 0x7Fu;

    if (c == 0x03u) {              /* Ctrl-C: abort LIST */
        (void)mb_key_get(&c);
        kbd_last = 0x03u;
        return false;
    }

    if (c != 0x13u) return true;   /* Only Ctrl-S pauses. */

    (void)mb_key_get(&c);
    kbd_last = 0x13u;
    as_io_flush();

    /* Native-style LIST pause. Ctrl-S again, Ctrl-Q, RETURN, or any
       printable key resumes. Ctrl-C aborts while paused. */
    for (;;) {
        while (!mb_key_get(&c)) tight_loop_contents();
        c &= 0x7Fu;
        kbd_last = c;
        if (c == 0x03u) return false;
        if (c == 0x13u || c == 0x11u || c == 0x0Du || c >= 0x20u) return true;
        /* Ignore other control characters while paused. */
    }
}

uint8_t as_io_getc(void) {
    if (in_device != 0) {
        as_io_flush();
        uint8_t c = mb_out_io_read(in_device);
        kbd_last = (uint8_t)(c & 0x7Fu);
        return c;
    }
    uint8_t c;
    while (!mb_key_get(&c)) tight_loop_contents();
    kbd_last = (uint8_t)(c & 0x7Fu);
    return c;
}

uint8_t as_io_kbd_peek(void) {
    uint8_t c;
    if (mb_key_peek(&c)) {
        /* Apple KBD returns the ASCII byte with bit 7 set while the strobe is
           pending.  Do not consume it here; repeated PEEKs must see the same
           key until $C010 is accessed. */
        return (uint8_t)(c | 0x80u);
    }
    return (uint8_t)(kbd_last & 0x7Fu);
}

void as_io_kbd_clear_strobe(void) {
    uint8_t c;
    if (mb_key_peek(&c)) {
        (void)mb_key_get(&c);
        kbd_last = (uint8_t)(c & 0x7Fu);
    }
}

uint16_t as_io_column(void) {
    return (out_device == 0) ? text_console_x() : out_column;
}

void as_io_set_column(uint16_t col) {
    out_column = col;
}

void as_io_cursor_show(void) {
    if (out_device == 0) text_console_cursor_show();
}

void as_io_cursor_hide(void) {
    if (out_device == 0) text_console_cursor_hide();
}
