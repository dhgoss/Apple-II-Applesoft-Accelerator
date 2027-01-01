#include "applesoft/persistence.h"
#include "applesoft/program.h"
#include "applesoft/runtime.h"
#include "apple_bus/mailbox.h"
#include "protocol/opcodes.h"

#include <hardware/flash.h>
#include <hardware/regs/addressmap.h>
#include <pico/flash.h>
#include <pico/stdlib.h>
#include <string.h>

/* Pico 2 has 4 MiB flash. Reserve the final 256 KiB as two 128 KiB banks.
   Each save is compact: line number + length + token bytes. The inactive bank
   is erased/programmed first, and its header page is written LAST. Therefore
   the previous bank remains valid if power/reset occurs during a save. */
#define PERSIST_MAGIC       0x41535031u /* "ASP1" */
#define PERSIST_VERSION     1u
#define PERSIST_BANK_SIZE   (128u * 1024u)
#define PERSIST_REGION_SIZE (2u * PERSIST_BANK_SIZE)
#define PERSIST_HEADER_SIZE FLASH_PAGE_SIZE
#define PERSIST_BANK0_OFF   (PICO_FLASH_SIZE_BYTES - PERSIST_REGION_SIZE)
#define PERSIST_BANK1_OFF   (PICO_FLASH_SIZE_BYTES - PERSIST_BANK_SIZE)
#define PERSIST_MAX_PAYLOAD (PERSIST_BANK_SIZE - PERSIST_HEADER_SIZE)
#define PERSIST_ACK_TIMEOUT_US 2000000u
#define PERSIST_SYNC_MAGIC 0x53594E43u /* "SYNC" */
#define PERSIST_BASE_MAGIC 0x42415345u /* "BASE" */

/* Keep on-flash header in exactly one flash page. */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;
    uint32_t generation;
    uint32_t payload_len;
    uint16_t line_count;
    uint16_t reserved0;
    uint32_t payload_crc32;
    /* R14 reuses the first bytes that were $FF-filled reserved space in R11-
       R13.  Keeping PERSIST_VERSION at 1 makes old autosaves load normally;
       sync metadata is considered present only when sync_magic matches. */
    uint32_t sync_magic;
    uint32_t native_baseline_checksum;
    /* R24.43 consumes another slice of the old $FF-filled reserved area.
       Old version-1 images remain valid and default to $0801 when BASE is
       absent. */
    uint32_t base_magic;
    uint16_t program_base;
    uint16_t reserved1;
    uint8_t  reserved[PERSIST_HEADER_SIZE - 40u];
} PersistHeader;

_Static_assert(sizeof(PersistHeader) == PERSIST_HEADER_SIZE, "persist header must be one flash page");

/* Max serialized program is 512 * (line no + len + 240 data) = 124,928 B. */
static uint8_t persist_payload[PERSIST_MAX_PAYLOAD];
static uint8_t header_page[PERSIST_HEADER_SIZE];
static int active_bank = -1;
static uint32_t active_generation;
static bool have_image;
static bool native_baseline_valid;
static uint32_t native_baseline_checksum;

static uint32_t crc32_bytes(const uint8_t *p, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *p++;
        for (unsigned i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static const uint8_t *flash_ptr(uint32_t offs) {
    return (const uint8_t *)(XIP_BASE + offs);
}

static bool validate_bank(int bank, PersistHeader *out) {
    uint32_t offs = bank ? PERSIST_BANK1_OFF : PERSIST_BANK0_OFF;
    const PersistHeader *h = (const PersistHeader *)flash_ptr(offs);
    PersistHeader tmp;
    memcpy(&tmp, h, sizeof tmp);
    if (tmp.magic != PERSIST_MAGIC || tmp.version != PERSIST_VERSION ||
        tmp.header_size != PERSIST_HEADER_SIZE || tmp.payload_len > PERSIST_MAX_PAYLOAD ||
        tmp.line_count > AS_MAX_LINES) return false;
    const uint8_t *payload = flash_ptr(offs + PERSIST_HEADER_SIZE);
    if (crc32_bytes(payload, tmp.payload_len) != tmp.payload_crc32) return false;
    if (out) *out = tmp;
    return true;
}

static bool generation_newer(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) > 0;
}

static bool deserialize_bank(int bank, const PersistHeader *h) {
    uint32_t offs = bank ? PERSIST_BANK1_OFF : PERSIST_BANK0_OFF;
    const uint8_t *p = flash_ptr(offs + PERSIST_HEADER_SIZE);
    const uint8_t *end = p + h->payload_len;
    as_program_new();
    for (uint16_t i = 0; i < h->line_count; ++i) {
        if ((size_t)(end - p) < 4u) { as_program_new(); return false; }
        uint16_t number = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
        uint16_t len    = (uint16_t)p[2] | ((uint16_t)p[3] << 8);
        p += 4;
        if (len > AS_MAX_LINE_BYTES || (size_t)(end - p) < len) { as_program_new(); return false; }
        if (!as_program_store(number, p, len)) { as_program_new(); return false; }
        p += len;
    }
    if (p != end) { as_program_new(); return false; }
    return true;
}

bool as_persist_load(void) {
    PersistHeader h0, h1;
    bool v0 = validate_bank(0, &h0);
    bool v1 = validate_bank(1, &h1);
    if (!v0 && !v1) {
        active_bank = -1;
        active_generation = 0;
        have_image = false;
        native_baseline_valid = false;
        native_baseline_checksum = 0;
        return false;
    }
    int bank;
    PersistHeader *h;
    if (v0 && (!v1 || generation_newer(h0.generation, h1.generation))) { bank = 0; h = &h0; }
    else { bank = 1; h = &h1; }
    if (!deserialize_bank(bank, h)) {
        active_bank = -1;
        active_generation = 0;
        have_image = false;
        native_baseline_valid = false;
        native_baseline_checksum = 0;
        return false;
    }
    active_bank = bank;
    active_generation = h->generation;
    have_image = true;
    if (h->sync_magic == PERSIST_SYNC_MAGIC) {
        native_baseline_valid = true;
        native_baseline_checksum = h->native_baseline_checksum;
    } else {
        /* R11-R13 autosaves have $FF in this formerly-reserved area. */
        native_baseline_valid = false;
        native_baseline_checksum = 0;
    }
    if (h->base_magic == PERSIST_BASE_MAGIC &&
        h->program_base >= 0x0300u && h->program_base < 0xC000u)
        as_runtime_set_program_base(h->program_base);
    else
        as_runtime_set_program_base(0x0801u);
    return true;
}

static bool serialize_program(uint32_t *len_out, uint16_t *lines_out) {
    uint8_t *p = persist_payload;
    uint8_t *end = persist_payload + sizeof persist_payload;
    uint16_t n = as_program_count();
    for (uint16_t i = 0; i < n; ++i) {
        const AsProgramLine *ln = as_program_line(i);
        if (!ln || (size_t)(end - p) < (size_t)ln->len + 4u) return false;
        *p++ = (uint8_t)ln->number;
        *p++ = (uint8_t)(ln->number >> 8);
        *p++ = (uint8_t)ln->len;
        *p++ = (uint8_t)(ln->len >> 8);
        memcpy(p, ln->data, ln->len);
        p += ln->len;
    }
    *len_out = (uint32_t)(p - persist_payload);
    *lines_out = n;
    return true;
}

typedef struct {
    uint32_t bank_off;
    uint32_t erase_len;
    uint32_t payload_prog_len;
} FlashOp;

/* flash_safe_execute calls this with core0 IRQs disabled. Core1 remains alive
   (PICO_FLASH_ASSUME_CORE1_SAFE=1) and services only C0nX from SRAM while the
   6502 executes the quiesce loop from Apple RAM. */
static void flash_write_cb(void *param) {
    FlashOp *op = (FlashOp *)param;
    flash_range_erase(op->bank_off, op->erase_len);
    if (op->payload_prog_len)
        flash_range_program(op->bank_off + PERSIST_HEADER_SIZE,
                            persist_payload, op->payload_prog_len);
    /* Commit marker: header is deliberately programmed last. */
    flash_range_program(op->bank_off, header_page, PERSIST_HEADER_SIZE);
}

static bool wait_output_drained(uint32_t timeout_us) {
    absolute_time_t until = make_timeout_time_us(timeout_us);
    while (mb_out_count() != 0) {
        if (time_reached(until)) return false;
        tight_loop_contents();
    }
    return true;
}

static bool quiesce_apple(void) {
    if (!wait_output_drained(PERSIST_ACK_TIMEOUT_US)) return false;
    mb_out_emit_byte(OP_PERSIST_QUIESCE);
    absolute_time_t until = make_timeout_time_us(PERSIST_ACK_TIMEOUT_US);
    uint8_t b;
    for (;;) {
        if (mb_in_get(&b)) {
            if (b == PERSIST_ACK) return true;
            /* 7-bit keyboard input cannot equal PERSIST_ACK; stale key bytes
               are intentionally discarded while entering the save barrier. */
        }
        if (time_reached(until)) return false;
        tight_loop_contents();
    }
}

bool as_persist_save(void) {
    uint32_t payload_len;
    uint16_t line_count;
    if (!serialize_program(&payload_len, &line_count)) return false;

    uint32_t payload_prog_len = (payload_len + FLASH_PAGE_SIZE - 1u) & ~(FLASH_PAGE_SIZE - 1u);
    if (payload_prog_len > sizeof persist_payload) return false;
    if (payload_prog_len > payload_len)
        memset(persist_payload + payload_len, 0xFF, payload_prog_len - payload_len);

    int target_bank = (active_bank == 0) ? 1 : 0;
    uint32_t target_off = target_bank ? PERSIST_BANK1_OFF : PERSIST_BANK0_OFF;
    uint32_t total = PERSIST_HEADER_SIZE + payload_prog_len;
    uint32_t erase_len = (total + FLASH_SECTOR_SIZE - 1u) & ~(FLASH_SECTOR_SIZE - 1u);
    if (erase_len == 0) erase_len = FLASH_SECTOR_SIZE;
    if (erase_len > PERSIST_BANK_SIZE) return false;

    PersistHeader h;
    memset(&h, 0xFF, sizeof h);
    h.magic = PERSIST_MAGIC;
    h.version = PERSIST_VERSION;
    h.header_size = PERSIST_HEADER_SIZE;
    h.generation = active_generation + 1u;
    h.payload_len = payload_len;
    h.line_count = line_count;
    h.reserved0 = 0xFFFFu;
    h.payload_crc32 = crc32_bytes(persist_payload, payload_len);
    if (native_baseline_valid) {
        h.sync_magic = PERSIST_SYNC_MAGIC;
        h.native_baseline_checksum = native_baseline_checksum;
    }
    h.base_magic = PERSIST_BASE_MAGIC;
    h.program_base = as_runtime_program_base();
    h.reserved1 = 0xFFFFu;
    memcpy(header_page, &h, sizeof h);

    if (!quiesce_apple()) return false;

    FlashOp op = { target_off, erase_len, payload_prog_len };
    int rc = flash_safe_execute(flash_write_cb, &op, 5000u);

    /* XIP is live again before the Apple stub is allowed back into C800. */
    mb_out_emit_byte(OP_PERSIST_RESUME);
    if (rc != PICO_OK) return false;

    active_bank = target_bank;
    active_generation = h.generation;
    have_image = true;
    return true;
}

bool as_persist_has_image(void) { return have_image; }
uint32_t as_persist_generation(void) { return active_generation; }

bool as_persist_get_native_baseline(uint32_t *checksum) {
    if (!native_baseline_valid) return false;
    if (checksum) *checksum = native_baseline_checksum;
    return true;
}

void as_persist_set_native_baseline(uint32_t checksum) {
    native_baseline_valid = true;
    native_baseline_checksum = checksum;
}

void as_persist_clear_native_baseline(void) {
    native_baseline_valid = false;
    native_baseline_checksum = 0;
}
