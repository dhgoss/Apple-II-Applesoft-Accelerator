#include <strings.h>
#include <stdio.h>
#include <pico/stdlib.h>
#include <pico/multicore.h>
#include <hardware/clocks.h>
#include <hardware/structs/busctrl.h>
#include <a2pico.h>
#include "apple_bus/board.h"
#include "apple_bus/mailbox.h"
#include "applesoft/native_commands.h"
#include "applesoft/basic.h"
#include "applesoft/program.h"
#include "applesoft/persistence.h"
#include "applesoft/native_transfer.h"
#include "applesoft/sync.h"
#include "applesoft/runtime.h"
#include "applesoft/io.h"
#include "display/text_console.h"

static char line[256];
static uint16_t line_len;
static bool native_handoff_waiting;
static AsSyncResult session_sync = AS_SYNC_SAME;

static void prompt(void) {
    text_console_puts("]");
    text_console_flush();
    text_console_cursor_show();
}

static void show_session(void) {
    line_len = 0;
    as_io_session_reset();
    text_console_cursor_hide();
    text_console_set_window_top(0);
    text_console_clear();
    switch (session_sync) {
        case AS_SYNC_NATIVE_IMPORTED:
            text_console_puts("NATIVE EDITS IMPORTED\r");
            break;
        case AS_SYNC_ACCEL_NEWER:
            text_console_puts("ACCELERATED COPY IS NEWER\r");
            break;
        case AS_SYNC_CONFLICT:
            text_console_puts("SYNC CONFLICT - USE IMPORT OR EXPORT\r");
            break;
        case AS_SYNC_NATIVE_INVALID:
            text_console_puts("NATIVE PROGRAM NOT AVAILABLE\r");
            break;
        case AS_SYNC_EMPTY_NATIVE_IGNORED:
            text_console_puts("EMPTY NATIVE COPY IGNORED - IMPORT TO USE\r");
            break;
        case AS_SYNC_ERROR:
            text_console_putc(7);
            text_console_puts("?PROGRAM SYNC ERROR\r");
            break;
        case AS_SYNC_SAME:
        default:
            break;
    }
    prompt();
}

static void execute_line(void) {
    line[line_len] = 0;
    uint32_t gen_before = as_program_generation();
    bool persistence_handled = false;

    if (line_len == 0) {
        /* nothing */
    } else if (!strcasecmp(line, "NATIVE")) {
        line_len = 0;
        if (as_cmd_native()) { native_handoff_waiting = true; return; }
        {
            char msg[96];
            snprintf(msg, sizeof msg,
                     "?NATIVE SYNC ERROR TXTTAB=$%04X MEMSIZ=$%04X NEED=%lu BYTES\r",
                     (unsigned)as_native_export_start(),
                     (unsigned)as_native_export_memsiz(),
                     (unsigned long)as_native_export_required());
            text_console_putc(7);
            text_console_puts(msg);
        }
    } else if (!strcasecmp(line, "IMPORT")) {
        if (as_sync_import_native()) {
            persistence_handled = true;
            text_console_puts("NATIVE PROGRAM IMPORTED\r");
        } else {
            text_console_putc(7);
            text_console_puts("?NATIVE IMPORT ERROR\r");
        }
    } else if (!strcasecmp(line, "EXPORT")) {
        if (as_sync_export_native()) {
            text_console_puts("NATIVE PROGRAM UPDATED\r");
        } else {
            char msg[96];
            snprintf(msg, sizeof msg,
                     "?NATIVE EXPORT ERROR TXTTAB=$%04X MEMSIZ=$%04X NEED=%lu BYTES\r",
                     (unsigned)as_native_export_start(),
                     (unsigned)as_native_export_memsiz(),
                     (unsigned long)as_native_export_required());
            text_console_putc(7);
            text_console_puts(msg);
        }
    } else if (!strcasecmp(line, "MONITOR")) {
        as_cmd_monitor();
        line_len = 0;
        return;
    } else if (!strcasecmp(line, "DEMO")) {
        as_cmd_print_demo();
        text_console_puts("BATCH WRITE SENT\r");
    } else if (as_cmd_catalog_bridge_candidate(line)) {
        AsCatalogResult result = as_cmd_catalog_bridge(line);
        if (result == AS_CAT_HANDOFF) {
            line_len = 0;
            native_handoff_waiting = true;
            return;
        }
        if (result == AS_CAT_FAILED) {
            text_console_putc(7);
            text_console_puts("?CATALOG BRIDGE ERROR\r");
        }
    } else if (as_cmd_native_fallback_candidate(line)) {
        /* R24.30: export/sync the accelerated program, then let the real
           BASIC.SYSTEM consume the original command through a one-shot KSW
           feeder.  Return immediately so no accelerated prompt is queued
           behind OP_EXIT_NATIVE. */
        if (as_cmd_native_fallback(line)) {
            line_len = 0;
            return;
        }
        {
            char msg[112];
            snprintf(msg, sizeof msg,
                     "?NATIVE FALLBACK ERROR TXTTAB=$%04X MEMSIZ=$%04X NEED=%lu BYTES\r",
                     (unsigned)as_native_export_start(),
                     (unsigned)as_native_export_memsiz(),
                     (unsigned long)as_native_export_required());
            text_console_putc(7);
            text_console_puts(msg);
        }
    } else {
        applesoft_submit_ascii(line);
        if (as_runtime_take_native_exit()) {
            native_handoff_waiting = true;
            line_len = 0;
            return; /* No prompt or autosave behind the final exit packet. */
        }
    }

    if (!persistence_handled && as_program_generation() != gen_before) {
        text_console_flush();
        if (!as_persist_save()) { text_console_putc(7); text_console_puts("?AUTOSAVE ERROR\r"); }
    }
    line_len = 0;
    prompt();
}

static void process_key(uint8_t c) {
    if (c == 0x00) {
        native_handoff_waiting = false;
        session_sync = as_sync_on_entry();
        /* R24.43 dual-mode BASIC contract: a game can distinguish accelerated
           execution from native Applesoft without an accelerator-only statement.
           $5FFE/$5FFF are now virtualized by accelerated PEEK, so a relocated
           $4001 BASIC program may safely occupy those physical RAM addresses. */
        as_cmd_set_active_marker(true);
        if (as_cmd_take_catalog_return_pending()) {
            line_len = 0;
            as_io_session_reset();
            text_console_adopt_native_screen();
            text_console_putc('\r');
            prompt();
        } else {
            show_session();
        }
        return;
    }

    /* Discard stale keyboard bytes after a non-returning boot/monitor exit.
       A fresh session marker re-enables the accelerator console. */
    if (native_handoff_waiting) return;

    /* Remove the flashing overlay before changing the underlying shadow cell. */
    text_console_cursor_hide();

    if (c == 0x0D || c == 0x0A) {
        text_console_putc('\r');
        text_console_flush();
        execute_line();
        return;
    }
    if (c == 0x08 || c == 0x7F) {
        if (line_len) {
            --line_len;
            text_console_putc(8);
            text_console_flush();
        }
        text_console_cursor_show();
        return;
    }
    if (c >= 0x20 && c <= 0x7E && line_len < sizeof(line) - 1u) {
        line[line_len++] = (char)c;
        text_console_putc(c);
        text_console_flush();
    }
    text_console_cursor_show();
}

int main(void) {
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_PROC1_BITS;

    /* R24.7 cold-start fix: bring up the Apple bus service before doing any
       potentially slow BASIC/persistence initialization.  A cold Apple II can
       reach the BASIC prompt and issue PR#n while core 0 is still restoring
       the accelerator program from flash; core 1 must already be able to serve
       Cn00/C800 by then. */
    set_sys_clock_khz(200000, false);
    mb_init();
    session_request = 0;
    session_ack = 0;
    active_slot = 0;
    app_ready = false;
    multicore_launch_core1(board);

    text_console_init();
    applesoft_init();

    /* Must be established before APP_READY is published.  Once Apple sees
       APP_READY it may issue REG_SESSION immediately on core 1. */
    uint32_t session_seen = 0;
    __dmb();
    app_ready = true;
    if (a2pico_led() >= 0) {
        gpio_init(a2pico_led());
        gpio_set_dir(a2pico_led(), GPIO_OUT);
    }
    while (true) {
        /* R24.8 deterministic PR# entry handshake.  Service this before
           consuming keyboard/mailbox input, because the whole point is to
           discard anything left from an earlier or partially-started session. */
        uint32_t req = session_request;
        if (req != session_seen) {
            session_seen = req;
            session_ack = 0;
            __dmb();

            mb_init();
            line_len = 0;
            as_io_session_reset();
            reset = false;

            __dmb();
            session_ack = 0xA5u;
            __dmb();
        }

        uint8_t c;
        while (mb_key_get(&c)) process_key(c);
        if (reset) {
            reset = false;
            line_len = 0;
        }
        if (a2pico_led() >= 0) gpio_put(a2pico_led(), active);
        tight_loop_contents();
    }
}
