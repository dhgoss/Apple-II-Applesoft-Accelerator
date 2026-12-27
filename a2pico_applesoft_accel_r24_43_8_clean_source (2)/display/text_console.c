#include <stdint.h>
#include <string.h>

#include "display/text_console.h"
#include "apple_bus/mailbox.h"
#include "protocol/opcodes.h"

#define TEXT_COLS 40u
#define TEXT_ROWS 24u
#define DIRTY_NONE 0xFFu

static uint8_t shadow[TEXT_ROWS][TEXT_COLS];
static uint8_t dirty_first[TEXT_ROWS];
static uint8_t dirty_last[TEXT_ROWS];
static uint8_t cursor_x;
static uint8_t cursor_y;
static uint8_t char_mode;
static uint8_t window_left;
static uint8_t window_width;
static uint8_t window_top;
static uint8_t window_bottom;
static bool shadow_valid;
static bool cursor_overlay;
static uint8_t overlay_x;
static uint8_t overlay_y;

/* Native Apple II 40-column text-page-1 row addresses. */
static const uint16_t row_addr[TEXT_ROWS] = {
    0x0400, 0x0480, 0x0500, 0x0580,
    0x0600, 0x0680, 0x0700, 0x0780,
    0x0428, 0x04A8, 0x0528, 0x05A8,
    0x0628, 0x06A8, 0x0728, 0x07A8,
    0x0450, 0x04D0, 0x0550, 0x05D0,
    0x0650, 0x06D0, 0x0750, 0x07D0
};

static void ensure_shadow_valid(void) {
    if (shadow_valid) return;
    for (uint8_t y = 0; y < TEXT_ROWS; ++y) {
        if (!mb_out_mem_read_block(row_addr[y], shadow[y], TEXT_COLS)) {
            /* Keep the previous shadow if a bus read ever fails; the next
               access will retry rather than committing a partial import. */
            return;
        }
    }
    for (uint8_t y = 0; y < TEXT_ROWS; ++y) {
        dirty_first[y] = DIRTY_NONE;
        dirty_last[y] = 0;
    }
    shadow_valid = true;
}

void text_console_invalidate(void) {
    /* Never discard ownership of a physical flashing cursor byte.  If an
       overlay is still live, restore its underlying shadow cell before the
       shadow is invalidated. */
    if (cursor_overlay) text_console_cursor_hide();
    shadow_valid = false;
    cursor_overlay = false;
    for (uint8_t y = 0; y < TEXT_ROWS; ++y) {
        dirty_first[y] = DIRTY_NONE;
        dirty_last[y] = 0;
    }
}

static uint16_t text_bas_addr(void) {
    uint8_t y = cursor_y < TEXT_ROWS ? cursor_y : (TEXT_ROWS - 1u);
    return row_addr[y];
}

void text_console_prepare_native_call(void) {
    /* A cursor is a real flashing byte already written into Apple screen RAM.
       Remove it before native code or a later shadow invalidation, otherwise
       that byte can be imported as ordinary screen contents and become a
       permanent second cursor. */
    text_console_cursor_hide();
    uint8_t zp[6] = { window_left, window_width, window_top, window_bottom, cursor_x, cursor_y };
    mb_out_emit_mem_write(0x0020u, zp, 6u);

    /* R24.23: BASL/BASH ($28/$29) are just as important as CH/CV.  Monitor
       routines such as CLREOL (CALL -868) use BASL/BASH as the physical base
       of the current text row.  Old BASIC programs also PEEK 40/41 directly
       when drawing their own flashing cursor.  Keep the native zero-page pair
       coherent with our virtual CV before every native CALL. */
    uint16_t bas = text_bas_addr();
    uint8_t bas_pair[2] = { (uint8_t)bas, (uint8_t)(bas >> 8) };
    mb_out_emit_mem_write(0x0028u, bas_pair, 2u);
}

void text_console_finish_native_call(void) {
    uint8_t zp[6];
    if (mb_out_mem_read_block(0x0020u, zp, 6u)) {
        window_left = zp[0];
        window_width = zp[1] ? zp[1] : 40u;
        window_top = zp[2] < TEXT_ROWS ? zp[2] : 0u;
        window_bottom = (zp[3] > window_top && zp[3] <= TEXT_ROWS) ? zp[3] : TEXT_ROWS;
        cursor_x = zp[4];
        cursor_y = zp[5] < TEXT_ROWS ? zp[5] : (TEXT_ROWS - 1u);
    }
    text_console_invalidate();
}

void text_console_adopt_native_screen(void) {
    /* Native BASIC.SYSTEM has just drawn directly into text page 1.  There is
       no accelerator cursor overlay at this point, so discard the old shadow
       without trying to restore it, import native window/cursor state, then
       lazily re-read the physical 40-column screen. */
    cursor_overlay = false;
    shadow_valid = false;
    uint8_t zp[6];
    if (mb_out_mem_read_block(0x0020u, zp, 6u)) {
        window_left = zp[0];
        window_width = zp[1] ? zp[1] : 40u;
        window_top = zp[2] < TEXT_ROWS ? zp[2] : 0u;
        window_bottom = (zp[3] > window_top && zp[3] <= TEXT_ROWS) ? zp[3] : TEXT_ROWS;
        cursor_x = zp[4];
        cursor_y = zp[5] < TEXT_ROWS ? zp[5] : (TEXT_ROWS - 1u);
    } else {
        window_left = 0; window_width = 40; window_top = 0; window_bottom = 24;
        cursor_x = 0; cursor_y = 23;
    }
    char_mode = 0;
    for (uint8_t y = 0; y < TEXT_ROWS; ++y) { dirty_first[y] = DIRTY_NONE; dirty_last[y] = 0; }
    ensure_shadow_valid();
}

static inline uint8_t apple_char(uint8_t c) {
    if (char_mode == 1) return (uint8_t)(c & 0x3Fu);
    if (char_mode == 2) return (uint8_t)((c & 0x3Fu) | 0x40u);
    return (uint8_t)(c | 0x80u);
}
void text_console_set_mode(uint8_t mode) { char_mode = mode > 2 ? 0 : mode; }

static void mark_dirty(uint8_t y, uint8_t x0, uint8_t x1) {
    if (dirty_first[y] == DIRTY_NONE || x0 < dirty_first[y]) dirty_first[y] = x0;
    if (dirty_first[y] == DIRTY_NONE || x1 > dirty_last[y]) dirty_last[y] = x1;
}

static void mark_row_all(uint8_t y) {
    dirty_first[y] = 0;
    dirty_last[y] = TEXT_COLS - 1u;
}

static uint16_t window_right_logical(void) {
    uint16_t width = window_width ? window_width : 40u;
    uint16_t r = (uint16_t)window_left + width;
    if (r <= (uint16_t)window_left) r = (uint16_t)window_left + 1u;
    return r;
}

static bool visible_window_span(uint8_t *x0, uint8_t *x1_exclusive) {
    uint16_t left = window_left;
    uint16_t right = window_right_logical();
    if (left >= TEXT_COLS || right == 0u) return false;
    if (right > TEXT_COLS) right = TEXT_COLS;
    if (right <= left) return false;
    *x0 = (uint8_t)left;
    *x1_exclusive = (uint8_t)right;
    return true;
}

static void mark_dirty_span(uint8_t y, uint8_t x0, uint8_t x1_exclusive) {
    if (x1_exclusive <= x0) return;
    mark_dirty(y, x0, (uint8_t)(x1_exclusive - 1u));
}

/* R24.17: the Apple monitor allows WNDLFT to move beyond column 39.  Old
   software uses that to animate objects into view from off-screen.  Keep the
   logical window/cursor position intact, but clip only the actual visible
   screen-memory writes to columns 0..39. */
static void scroll_up(void) {
    uint8_t top = window_top < TEXT_ROWS ? window_top : 0u;
    uint8_t bottom = (window_bottom > top && window_bottom <= TEXT_ROWS) ? window_bottom : TEXT_ROWS;
    uint8_t left, right;
    if (visible_window_span(&left, &right)) {
        for (uint8_t y = top; (uint8_t)(y + 1u) < bottom; ++y) {
            memcpy(&shadow[y][left], &shadow[y + 1u][left], (size_t)(right - left));
            mark_dirty_span(y, left, right);
        }
        memset(&shadow[bottom - 1u][left], 0xA0, (size_t)(right - left));
        mark_dirty_span((uint8_t)(bottom - 1u), left, right);
    }
    cursor_x = window_left;
    cursor_y = (uint8_t)(bottom - 1u);
}

void text_console_init(void) {
    cursor_x = 0;
    cursor_y = 0;
    char_mode = 0;
    window_left = 0;
    window_width = 40;
    window_top = 0;
    window_bottom = 24;
    shadow_valid = true;
    cursor_overlay = false;
    for (uint8_t y = 0; y < TEXT_ROWS; ++y) {
        memset(shadow[y], 0xA0, TEXT_COLS);
        dirty_first[y] = DIRTY_NONE;
        dirty_last[y] = 0;
    }
}

void text_console_clear(void) {
    ensure_shadow_valid();
    if (cursor_overlay) text_console_cursor_hide();
    uint8_t top = window_top < TEXT_ROWS ? window_top : 0u;
    uint8_t bottom = (window_bottom > top && window_bottom <= TEXT_ROWS) ? window_bottom : TEXT_ROWS;
    uint8_t left, right;
    cursor_x = window_left;
    cursor_y = top;
    if (!visible_window_span(&left, &right)) return;
    for (uint8_t y = top; y < bottom; ++y) {
        memset(&shadow[y][left], 0xA0, (size_t)(right - left));
        mark_dirty_span(y, left, right);
    }
}

void text_console_putc(uint8_t c) {
    /* BEL is a control character, not a screen cell.  Flush earlier text
       before asking the already-installed Apple slot ROM to sound BELL. */
    if (c == 7u) {
        text_console_flush();
        mb_out_emit_byte(OP_BELL);
        return;
    }
    ensure_shadow_valid();
    if (cursor_overlay) text_console_cursor_hide();

    uint16_t left = window_left;
    uint16_t right = window_right_logical();
    uint8_t top = window_top < TEXT_ROWS ? window_top : 0u;
    uint8_t bottom = (window_bottom > top && window_bottom <= TEXT_ROWS) ? window_bottom : TEXT_ROWS;
    if ((uint16_t)cursor_x < left || (uint16_t)cursor_x >= right) cursor_x = window_left;
    /* R24.18: do NOT force CV up to WNDTOP.  Applesoft programs may
       explicitly VTAB into the graphics portion of a mixed GR/HGR screen and
       then PRINT raw page-1 bytes there.  Lemonade Stand draws its title this
       way after GR (WNDTOP=20, VTAB 2). */
    if (cursor_y >= TEXT_ROWS) cursor_y = (uint8_t)(TEXT_ROWS - 1u);

    if (c == '\r' || c == '\n') {
        cursor_x = window_left;
        if (++cursor_y >= bottom) scroll_up();
        return;
    }

    if (c == 0x08 || c == 0x7F) {
        if ((uint16_t)cursor_x > left) {
            --cursor_x;
            if (cursor_x < TEXT_COLS) {
                shadow[cursor_y][cursor_x] = 0xA0;
                mark_dirty(cursor_y, cursor_x, cursor_x);
            }
        }
        return;
    }

    if (c < 0x20 || c > 0x7E) return;

    /* Off-screen logical columns must advance exactly like visible columns,
       but must not alias back onto column zero or index beyond shadow[]. */
    if (cursor_x < TEXT_COLS) {
        shadow[cursor_y][cursor_x] = apple_char(c);
        mark_dirty(cursor_y, cursor_x, cursor_x);
    }

    uint16_t next = (uint16_t)cursor_x + 1u;
    if (next >= right || next > 255u) {
        cursor_x = window_left;
        if (++cursor_y >= bottom) scroll_up();
    } else {
        cursor_x = (uint8_t)next;
    }
}

void text_console_puts(const char *s) {
    while (*s) text_console_putc((uint8_t)*s++);
}

void text_console_flush(void) {
    /* R24.13: a bulk screen refresh used to emit as many as 24 independent
       OP_MEM_WRITE commands.  Collect all dirty rows into one
       OP_MEM_WRITE_RUNS packet instead.  Single-row updates retain the old
       compact command so interactive typing does not gain an extra header
       byte. */
    uint8_t rows[TEXT_ROWS];
    uint8_t row_count = 0;
    for (uint8_t y = 0; y < TEXT_ROWS; ++y) {
        if (dirty_first[y] != DIRTY_NONE) rows[row_count++] = y;
    }
    if (!row_count) return;

    if (row_count == 1u) {
        uint8_t y = rows[0];
        uint8_t first = dirty_first[y];
        uint8_t count = (uint8_t)(dirty_last[y] - first + 1u);
        mb_out_emit_mem_write((uint16_t)(row_addr[y] + first), &shadow[y][first], count);
        dirty_first[y] = DIRTY_NONE;
        dirty_last[y] = 0;
        return;
    }

    /* Worst case: 2-byte header + 24 * (3-byte run header + 40 data). */
    static uint8_t packet[2u + TEXT_ROWS * (3u + TEXT_COLS)];
    uint16_t pos = 2;
    packet[0] = OP_MEM_WRITE_RUNS;
    packet[1] = row_count;
    for (uint8_t i = 0; i < row_count; ++i) {
        uint8_t y = rows[i];
        uint8_t first = dirty_first[y];
        uint8_t count = (uint8_t)(dirty_last[y] - first + 1u);
        uint16_t addr = (uint16_t)(row_addr[y] + first);
        packet[pos++] = (uint8_t)addr;
        packet[pos++] = (uint8_t)(addr >> 8);
        packet[pos++] = count;
        memcpy(&packet[pos], &shadow[y][first], count);
        pos = (uint16_t)(pos + count);
    }
    (void)mb_out_emit_packet(packet, pos);
    for (uint8_t i = 0; i < row_count; ++i) {
        uint8_t y = rows[i];
        dirty_first[y] = DIRTY_NONE;
        dirty_last[y] = 0;
    }
}


void text_console_cursor_hide(void) {
    if (!cursor_overlay) return;
    uint8_t b = shadow[overlay_y][overlay_x];
    mb_out_emit_mem_write((uint16_t)(row_addr[overlay_y] + overlay_x), &b, 1);
    cursor_overlay = false;
}

void text_console_cursor_show(void) {
    ensure_shadow_valid();
    if (cursor_overlay && overlay_x == cursor_x && overlay_y == cursor_y) return;
    if (cursor_overlay) text_console_cursor_hide();
    if (cursor_x >= TEXT_COLS || cursor_y >= TEXT_ROWS) return;

    /* Inverse '>' ($3E) exists on the original 64-glyph Apple II ROM
       and stays an arrow even with the IIe alternate character set.
       A distinct high-contrast cursor marks the accelerated interpreter. */
    const uint8_t speed_cursor = 0x3Eu;
    overlay_x = cursor_x;
    overlay_y = cursor_y;
    mb_out_emit_mem_write((uint16_t)(row_addr[cursor_y] + cursor_x), &speed_cursor, 1);
    cursor_overlay = true;
}

bool text_console_cursor_visible(void) { return cursor_overlay; }

void text_console_set_cursor(uint8_t x, uint8_t y) {
    if (y >= TEXT_ROWS) y = TEXT_ROWS - 1u;
    cursor_x = x; cursor_y = y;
}
void text_console_set_window_top(uint8_t y) {
    if (y >= TEXT_ROWS) y = TEXT_ROWS - 1u;
    window_top = y;
    if (cursor_y < window_top) cursor_y = window_top;
}
void text_console_set_full_window(uint8_t top) {
    if (cursor_overlay) text_console_cursor_hide();
    if (top >= TEXT_ROWS) top = TEXT_ROWS - 1u;
    window_left = 0u;
    window_width = 40u;
    window_top = top;
    window_bottom = 24u;
    if (cursor_x >= TEXT_COLS) cursor_x = 0u;
}
uint8_t text_console_window_top(void) { return window_top; }
uint8_t text_console_x(void) { return cursor_x; }
uint8_t text_console_y(void) { return cursor_y; }
void text_console_spaces(uint8_t n) { while(n--) text_console_putc(' '); }

bool text_console_poke(uint16_t addr,uint8_t value) {
    if(addr>=0x20u && addr<=0x25u) {
        switch(addr) {
            case 0x20u: window_left=value; break;
            case 0x21u: window_width=value?value:40u; break;
            case 0x22u: window_top=(value<TEXT_ROWS)?value:0u; break;
            case 0x23u: window_bottom=(value>window_top && value<=TEXT_ROWS)?value:TEXT_ROWS; break;
            case 0x24u: cursor_x=value; break;
            case 0x25u: cursor_y=(value<TEXT_ROWS)?value:(TEXT_ROWS-1u); break;
        }
        mb_out_emit_mem_write(addr,&value,1u);
        return true;
    }
    /* BASL/BASH are normally derived from CV by VTAB.  A direct POKE still
       reaches real Apple zero page for native code, while PEEK 40/41 below
       reports the coherent base for our current virtual text row. */
    if(addr==0x28u || addr==0x29u) {
        mb_out_emit_mem_write(addr,&value,1u);
        return true;
    }
    ensure_shadow_valid();
    for(uint8_t y=0;y<TEXT_ROWS;y++) {
        if(addr>=row_addr[y] && addr<row_addr[y]+TEXT_COLS) {
            uint8_t x=(uint8_t)(addr-row_addr[y]);
            /* R24.24: many classic Applesoft programs draw their own input
               cursor with
                   POKE PEEK(40)+PEEK(41)*256+PEEK(36),96
               where $60 is a flashing space.  That byte is an overlay, not
               permanent screen contents.  If it is written at the current
               cursor cell, keep the underlying shadow unchanged so our later
               INPUT/GET cursor hide restores the real character instead of
               restoring another flashing space. */
            if(value==0x60u && x==cursor_x && y==cursor_y) {
                if(cursor_overlay) text_console_cursor_hide();
                overlay_x=x; overlay_y=y;
                mb_out_emit_mem_write(addr,&value,1u);
                cursor_overlay=true;
                return true;
            }
            if(cursor_overlay && x==overlay_x && y==overlay_y) text_console_cursor_hide();
            shadow[y][x]=value; mark_dirty(y,x,x); return true;
        }
    }
    return false;
}
bool text_console_peek(uint16_t addr,uint8_t *value) {
    if(addr>=0x20u && addr<=0x25u) {
        switch(addr) {
            case 0x20u:*value=window_left;break; case 0x21u:*value=window_width;break;
            case 0x22u:*value=window_top;break; case 0x23u:*value=window_bottom;break;
            case 0x24u:*value=cursor_x;break; default:*value=cursor_y;break;
        }
        return true;
    }
    if(addr==0x28u || addr==0x29u) {
        uint16_t bas=text_bas_addr();
        *value=(addr==0x28u)?(uint8_t)bas:(uint8_t)(bas>>8);
        return true;
    }
    ensure_shadow_valid();
    for(uint8_t y=0;y<TEXT_ROWS;y++) {
        if(addr>=row_addr[y] && addr<row_addr[y]+TEXT_COLS) {
            *value=shadow[y][(uint8_t)(addr-row_addr[y])]; return true;
        }
    }
    return false;
}
