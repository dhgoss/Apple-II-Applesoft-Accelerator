#include <stdint.h>
#include <ctype.h>
#include <string.h>
#include "apple_bus/mailbox.h"
#include "display/text_console.h"
#include "display/hgr.h"
#include "display/lores.h"
#include "applesoft/sync.h"
#include "applesoft/native_commands.h"
#include "applesoft/io.h"
#include "apple_bus/board.h"


#define ACCEL_ACTIVE_MARKER_ADDR 0x5FFEu
static bool accel_active_marker;

void as_cmd_set_active_marker(bool active) {
    /* R24.43: do not write the marker into Apple RAM. A pure Applesoft program
       relocated to $4001 can legitimately span $5FFE/$5FFF. The accelerated
       PEEK path virtualizes these two bytes instead; native Applesoft sees the
       real RAM contents and therefore naturally reports AF=0. */
    accel_active_marker = active;
}

bool as_cmd_active_marker_peek(uint16_t addr, uint8_t *value) {
    if (!accel_active_marker || !value) return false;
    if (addr == ACCEL_ACTIVE_MARKER_ADDR) { *value = 0xA5u; return true; }
    if (addr == ACCEL_ACTIVE_MARKER_ADDR + 1u) { *value = 0x5Au; return true; }
    return false;
}

static void flush_all_display_batches(void) {
    text_console_flush();
    lores_flush();
    hgr_flush();
}

/* The explicit NATIVE command must not return into a suspended PR# output
   call (possibly inside GETLN). Start a fresh native command loop instead.
   Recognize the standard BASIC.SYSTEM and DOS 3.3 page-3 warm vectors;
   don't jump through an arbitrary uninitialized page-3 address. */
static uint16_t native_warm_entry(void) {
    uint8_t v[6], mli[3], basic[3];
    if (!mb_out_mem_read_block(0x03D0u, v, sizeof v)) return 0xE003u;
    if (v[0] == 0x4Cu && v[1] == 0x00u && v[2] == 0xBEu &&
        mb_out_mem_read_block(0xBF00u, mli, sizeof mli) &&
        mli[0] == 0x4Cu && mli[2] == 0xBFu &&
        mb_out_mem_read_block(0xBE00u, basic, sizeof basic) &&
        basic[0] == 0x4Cu && basic[2] >= 0x08u && basic[2] < 0xBEu)
        return 0x03D0u;
    if (v[0] == 0x4Cu && v[1] == 0xBFu && v[2] == 0x9Du &&
        v[3] == 0x4Cu && v[4] == 0x84u && v[5] == 0x9Du)
        return 0x03D0u;
    return 0xE003u;
}

bool as_cmd_native(void) {
    text_console_cursor_hide();
    as_io_reset_devices();
    flush_all_display_batches();

    /* Three-way sync records this export as the common native/accelerated
       baseline before the card disengages. */
    if (!as_sync_prepare_native_exit()) return false;

    const uint16_t target = native_warm_entry();
    /* Execute from RAM after the existing non-returning exit has released
       C800 and restored scratch and I/O. STKINI is the ROM stack/temp reset
       used after errors; it preserves the exported program and memory limits.
       This short helper is dead before the ROM starts reading into page 2. */
    const uint8_t warm[] = {
        0xD8,                   /* CLD */
        0x20, 0x83, 0xD6,       /* JSR $D683 (STKINI) */
        0xA9, 0x00,             /* LDA #0 */
        0x85, 0xD8,             /* STA ERRFLG */
        0xA9, 0xFF,             /* LDA #$FF */
        0x85, 0x76,             /* STA CURLIN+1 (direct mode) */
        0x4C, (uint8_t)target, (uint8_t)(target >> 8)
    };
    mb_out_emit_mem_write(0x02E2u, warm, sizeof warm);
    as_cmd_set_active_marker(false);
    mb_out_emit_exit_to(0x02E2u);
    return true;
}

void as_cmd_monitor(void) {
    text_console_cursor_hide();
    as_io_reset_devices();
    flush_all_display_batches();
    as_cmd_set_active_marker(false);
    mb_out_emit_exit_monitor();
}

/* Do not export a program into RAM that the boot ROM is about to replace.
   The accelerator flash copy remains intact. Finish every queued operation
   before transferring control; never wait for a boot-ROM RTS/reply. */
void as_cmd_boot_slot6(void) {
    text_console_cursor_hide();
    as_io_reset_devices();
    flush_all_display_batches();
    as_cmd_set_active_marker(false);
    mb_out_emit_exit_to(0xC600u);
}

void as_cmd_print_demo(void) {
    static const uint8_t msg[] = {
        'B'|0x80,'A'|0x80,'T'|0x80,'C'|0x80,'H'|0x80,' '|0x80,
        'M'|0x80,'E'|0x80,'M'|0x80,' '|0x80,'W'|0x80,'R'|0x80,'I'|0x80,'T'|0x80,'E'|0x80,
        ' '|0x80,'O'|0x80,'K'|0x80
    };
    mb_out_emit_mem_write(0x07D0, msg, (uint8_t)sizeof(msg));
}


#define FALLBACK_CMD_ADDR  0x0280u
#define FALLBACK_TMP_ADDR  0x02DEu
#define FALLBACK_INDEX_ADDR 0x02DFu
#define FALLBACK_FEED_ADDR 0x02E0u
#define FALLBACK_MAX_CHARS  92u
#define KSWL_ADDR           0x0038u

/* RAM keyboard feeder used only for the first native prompt after an automatic
   BASIC.SYSTEM fallback.  RDKEY jumps through KSW, so each call returns one
   high-bit-set character from $0280.  When the synthetic CR is returned the
   feeder restores KSW to the normal ROM KEYIN entry ($FD1B).  The routine and
   source text live in the monitor input-buffer page, outside the Applesoft
   program image, and the command is capped so GETLN cannot overwrite the
   feeder before it has consumed the source text. */
static const uint8_t fallback_keyfeed[] = {
    0xAE, 0xDF, 0x02,       /* LDX $02DF */
    0xBD, 0x80, 0x02,       /* LDA $0280,X */
    0xE8,                   /* INX */
    0x8E, 0xDF, 0x02,       /* STX $02DF */
    0xC9, 0x0D,             /* CMP #$0D */
    0xD0, 0x0A,             /* BNE return_char */
    0x48,                   /* PHA */
    0xA9, 0x1B,             /* LDA #<KEYIN */
    0x85, 0x38,             /* STA KSWL */
    0xA9, 0xFD,             /* LDA #>KEYIN */
    0x85, 0x39,             /* STA KSWH */
    0x68,                   /* PLA */
    0x09, 0x80,             /* return_char: ORA #$80 */
    0x60                    /* RTS */
};

static const char *skip_spaces(const char *p) {
    while (*p && isspace((unsigned char)*p)) ++p;
    return p;
}

static bool native_only_word(const char *line, const char *word) {
    const char *p = skip_spaces(line);
    size_t n = strlen(word);
    for (size_t i = 0; i < n; ++i) {
        if (!p[i] || toupper((unsigned char)p[i]) != word[i]) return false;
    }
    return p[n] == 0 || isspace((unsigned char)p[n]) || p[n] == ',';
}

bool as_cmd_native_fallback_candidate(const char *line) {
    const char *p = skip_spaces(line);
    if (!*p) return false;

    /* BASIC.SYSTEM's dash launcher is also native-only. */
    if (*p == '-') return true;

    /* Keep common BAS/file-management commands accelerated.  These are the
       BASIC.SYSTEM commands whose semantics depend on native memory, open-file
       state, EXEC processing, or binary load/run behavior and are therefore
       safer to delegate to the real interpreter. */
    static const char *const words[] = {
        "BLOAD", "BSAVE", "BRUN", "EXEC",
        "OPEN", "CLOSE", "READ", "WRITE", "APPEND", "POSITION",
        "FLUSH", "VERIFY", "BYE"
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
        if (native_only_word(p, words[i])) return true;
    }
    return false;
}

bool as_cmd_native_fallback(const char *line) {
    const char *p = skip_spaces(line);
    size_t n = strlen(p);
    while (n && isspace((unsigned char)p[n - 1u])) --n;
    if (!n || n > FALLBACK_MAX_CHARS) return false;

    text_console_cursor_hide();
    as_io_reset_devices();
    flush_all_display_batches();

    /* Export first.  The synthetic key feeder is staged only after the native
       Applesoft program image is complete so it cannot be overwritten by the
       program copy.  This also arms the normal PR#n re-entry/import path. */
    if (!as_sync_prepare_native_exit()) return false;

    uint8_t command[FALLBACK_MAX_CHARS + 1u];
    memcpy(command, p, n);
    command[n++] = 0x0Du;
    mb_out_emit_mem_write(FALLBACK_CMD_ADDR, command, (uint8_t)n);

    {
        const uint8_t zero = 0;
        mb_out_emit_mem_write(FALLBACK_INDEX_ADDR, &zero, 1);
    }
    mb_out_emit_mem_write(FALLBACK_FEED_ADDR, fallback_keyfeed,
                          (uint8_t)sizeof(fallback_keyfeed));

    {
        const uint8_t ksw[2] = {
            (uint8_t)FALLBACK_FEED_ADDR,
            (uint8_t)(FALLBACK_FEED_ADDR >> 8)
        };
        mb_out_emit_mem_write(KSWL_ADDR, ksw, 2);
    }

    as_cmd_set_active_marker(false);
    mb_out_emit_exit_native();
    return true;
}


/* R24.40: CATALOG/CAT are deliberately executed by the real BASIC.SYSTEM.
   Direct MLI directory walks can enter slot drivers while the accelerator's
   C800 ROM is active; on real hardware that can lose the C800 owner and land
   in the monitor.  A tiny feeder in unused CnE2 ROM returns the user's CATALOG
   line from $0280.  Its RAM tail releases C800 before each character returns.
   After the terminating zero, the ROM feeder re-enters this same slot; core 0
   then adopts the native catalog screen rather than clearing it. */
#define CATBRIDGE_MAX_CHARS  90u
#define CATBRIDGE_KSW_LO     0xE2u
static bool catalog_return_pending;
static const uint8_t catalog_release_tail[] = {
    0x09, 0x80,             /* ORA #$80 */
    0x2C, 0xFF, 0xCF,       /* BIT $CFFF -- release active expansion ROM */
    0x60                    /* RTS directly to native RDKEY caller */
};

bool as_cmd_catalog_bridge_candidate(const char *line) {
    return native_only_word(line, "CATALOG") || native_only_word(line, "CAT");
}

/* ProDOS 8 Technical Reference A.3.1: DOSCMD takes a high-bit command at
   $0200 ending in $8D and returns C/A. Run from RAM, with deferred-mode
   state, rather than returning into an old native GETLN frame. */
static bool catalog_prodos_present(void) {
    uint8_t mli[3], entry[6];
    return mb_out_mem_read_block(0xBF00u, mli, sizeof mli) &&
        mli[0] == 0x4Cu && mli[2] == 0xBFu &&
        mb_out_mem_read_block(0xBE00u, entry, sizeof entry) &&
        entry[0] == 0x4Cu && entry[2] >= 0x08u && entry[2] < 0xBEu &&
        entry[3] == 0x4Cu && entry[5] >= 0x08u && entry[5] < 0xBEu;
}

static AsCatalogResult catalog_prodos_call(const char *p, size_t n, uint8_t slot) {
    uint8_t input[256], io[4], state, curlin[2], errflg;
    text_console_cursor_hide();
    as_io_reset_devices();
    flush_all_display_batches();
    if (!as_sync_export_native()) return AS_CAT_FAILED;
    if (!mb_out_mem_read_block(0x0200u, input, 128) ||
        !mb_out_mem_read_block(0x0280u, input + 128, 128) ||
        !mb_out_mem_read_block(0xBE30u, io, sizeof io) ||
        !mb_out_mem_read_block(0xBE42u, &state, 1) ||
        !mb_out_mem_read_block(0x0075u, curlin, 2) ||
        !mb_out_mem_read_block(0x00D8u, &errflg, 1)) return AS_CAT_FAILED;
    uint8_t command[CATBRIDGE_MAX_CHARS + 1u];
    for (size_t i = 0; i < n; ++i) command[i] = (uint8_t)toupper((unsigned char)p[i]) | 0x80u;
    command[n] = 0x8Du;
    const uint8_t console[] = {0xF0,0xFD,0x1B,0xFD};
    const uint8_t deferred = 1, zero = 0, dummy_line[] = {0,0};
    /* Release C800 before disk I/O, reselect our slot before returning. */
    const uint8_t helper[] = {
        0xD8,                         /* CLD */
        0x2C, 0xFF, 0xCF,             /* BIT $CFFF */
        0x20, 0x03, 0xBE,             /* JSR DOSCMD */
        0x90, 0x03,                   /* BCC done */
        0x20, 0x0C, 0xBE,             /* JSR PRINTERR */
        0x2C, 0xFF, 0xCF,             /* done: BIT $CFFF */
        0xAD, 0x00, (uint8_t)(0xC0u + slot), /* LDA $Cn00 */
        0x60                          /* RTS */
    };
    mb_out_emit_mem_write(0x0200u, command, (uint8_t)(n + 1u));
    mb_out_emit_mem_write(0x0280u, helper, sizeof helper);
    mb_out_emit_mem_write(0xBE30u, console, sizeof console);
    mb_out_emit_mem_write(0xBE42u, &deferred, 1);
    mb_out_emit_mem_write(0x0075u, dummy_line, 2);
    mb_out_emit_mem_write(0x00D8u, &zero, 1);
    text_console_prepare_native_call();
    mb_out_call(0x0280u);
    mb_out_emit_mem_write(0x0200u, input, 128);
    mb_out_emit_mem_write(0x0280u, input + 128, 128);
    mb_out_emit_mem_write(0xBE30u, io, sizeof io);
    mb_out_emit_mem_write(0xBE42u, &state, 1);
    mb_out_emit_mem_write(0x0075u, curlin, 2);
    mb_out_emit_mem_write(0x00D8u, &errflg, 1);
    text_console_adopt_native_screen();
    text_console_putc('\r');
    return AS_CAT_COMPLETE;
}

AsCatalogResult as_cmd_catalog_bridge(const char *line) {
    const char *p = skip_spaces(line);
    size_t n = strlen(p);
    while (n && isspace((unsigned char)p[n-1u])) --n;
    uint8_t slot = board_current_slot();
    if (!n || n > CATBRIDGE_MAX_CHARS || slot < 1u || slot > 7u) return AS_CAT_FAILED;

    if (catalog_prodos_present()) return catalog_prodos_call(p, n, slot);

    /* Legacy non-ProDOS bridge. */
    text_console_cursor_hide();
    as_io_reset_devices();
    flush_all_display_batches();
    if (!as_sync_prepare_native_exit()) return AS_CAT_FAILED;

    uint8_t command[CATBRIDGE_MAX_CHARS + 2u];
    memcpy(command, p, n);
    command[n++] = 0x0Du;
    command[n++] = 0x00u;   /* CnE2 feeder sentinel: re-enter accelerator */
    mb_out_emit_mem_write(FALLBACK_CMD_ADDR, command, (uint8_t)n);
    { const uint8_t zero = 0; mb_out_emit_mem_write(FALLBACK_INDEX_ADDR, &zero, 1); }
    mb_out_emit_mem_write(FALLBACK_FEED_ADDR, catalog_release_tail,
                          (uint8_t)sizeof(catalog_release_tail));
    {
        const uint8_t ksw[2] = {
            CATBRIDGE_KSW_LO,
            (uint8_t)(0xC0u + slot)
        };
        mb_out_emit_mem_write(KSWL_ADDR, ksw, 2);
    }
    catalog_return_pending = true;
    as_cmd_set_active_marker(false);
    mb_out_emit_exit_native();
    return AS_CAT_HANDOFF;
}

bool as_cmd_take_catalog_return_pending(void) {
    bool v = catalog_return_pending;
    catalog_return_pending = false;
    return v;
}

