#ifndef ACCEL_MAILBOX_H
#define ACCEL_MAILBOX_H

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "hardware/sync.h"
#include "protocol/opcodes.h"

/*
 * Single-producer/single-consumer rings.
 *
 * out: core0 AppleSoft engine -> core1 a2pico board -> Apple II reads C0n0
 * in : Apple II writes C0n0 -> core1 a2pico board -> core0 AppleSoft engine
 *
 * Core 1 uses only the tiny inline functions here; keep them simple.
 */

#define MB_OUT_SIZE 8192u
#define MB_IN_SIZE  512u

#if (MB_OUT_SIZE & (MB_OUT_SIZE - 1))
#error MB_OUT_SIZE must be power of two
#endif
#if (MB_IN_SIZE & (MB_IN_SIZE - 1))
#error MB_IN_SIZE must be power of two
#endif

extern volatile uint16_t mb_out_head;
extern volatile uint16_t mb_out_tail;
extern volatile uint16_t mb_in_head;
extern volatile uint16_t mb_in_tail;

extern uint8_t mb_out_buf[MB_OUT_SIZE];
extern uint8_t mb_in_buf[MB_IN_SIZE];

static inline uint16_t mb_out_count(void) {
    return (uint16_t)(mb_out_head - mb_out_tail);
}

static inline uint16_t mb_out_space(void) {
    return (uint16_t)((MB_OUT_SIZE - 1u) - mb_out_count());
}

static inline bool mb_out_avail(void) {
    return mb_out_head != mb_out_tail;
}

static inline uint8_t mb_out_pop_core1(void) {
    if (mb_out_head == mb_out_tail) return 0;
    __dmb();
    uint8_t v = mb_out_buf[mb_out_tail & (MB_OUT_SIZE - 1u)];
    __dmb();
    mb_out_tail++;
    return v;
}

static inline uint16_t mb_in_count(void) {
    return (uint16_t)(mb_in_head - mb_in_tail);
}

static inline uint16_t mb_in_space(void) {
    return (uint16_t)((MB_IN_SIZE - 1u) - mb_in_count());
}

static inline bool mb_in_avail(void) {
    return mb_in_head != mb_in_tail;
}

static inline bool mb_in_push_core1(uint8_t v) {
    if (mb_in_space() == 0) return false;
    mb_in_buf[mb_in_head & (MB_IN_SIZE - 1u)] = v;
    __dmb();
    mb_in_head++;
    return true;
}

static inline uint8_t mb_status_core1(void) {
    uint8_t s = 0;
    if (mb_out_avail()) s |= ST_OUT_AVAIL;
    if (mb_in_space())  s |= ST_IN_SPACE;
    return s;
}

void mb_init(void);
bool mb_in_get(uint8_t *v);
bool mb_in_peek(uint8_t *v);

/* R24.21 preserved keyboard FIFO.  Protocol waits divert any low-7-bit
 * Apple keyboard bytes here instead of discarding them while looking for a
 * high-bit reply tag.  GET/INPUT and direct $C000 polling share this FIFO. */
bool mb_key_get(uint8_t *v);
bool mb_key_peek(uint8_t *v);
bool mb_out_emit_packet(const uint8_t *data, uint16_t len);
void mb_out_emit_byte(uint8_t b);
void mb_out_emit_mem_write(uint16_t addr, const uint8_t *data, uint8_t count);
void mb_out_emit_mem_fill(uint16_t addr, uint8_t count, uint8_t value);
void mb_out_emit_mem_fill_pages(uint16_t addr, uint8_t pages, uint8_t value);
uint8_t mb_out_mem_read(uint16_t addr);
bool mb_out_mem_read_block(uint16_t addr, uint8_t *dst, uint8_t count);
void mb_out_call(uint16_t addr);
bool mb_out_mli(uint8_t command, uint16_t param_addr, uint8_t *error_code);
bool mb_out_io_select(uint8_t which, uint8_t slot, uint8_t *effective_slot);
void mb_out_io_write(uint8_t slot, const uint8_t *data, uint8_t count);
uint8_t mb_out_io_read(uint8_t slot);
uint8_t mb_out_pdl(uint8_t paddle);
bool mb_out_usr(const uint8_t fac_in[6], uint8_t fac_out[6]);
bool mb_out_amp(uint16_t line_number, const uint8_t *tail, uint8_t count);
void mb_out_emit_exit_native(void);
void mb_out_emit_exit_monitor(void);
void mb_out_emit_exit_to(uint16_t target);

#endif
