#include "applesoft/native_transfer.h"
#include "applesoft/program.h"
#include "applesoft/runtime.h"
#include "apple_bus/mailbox.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define ZP_TXTTAB  0x0067u
#define ZP_VARTAB  0x0069u
#define ZP_MEMSIZ  0x0073u
#define ZP_PRGEND  0x00AFu

#define NATIVE_MIN_FREE 256u

static uint16_t last_start;
static uint16_t last_end;
static uint16_t last_memsiz;
static uint32_t last_required;

static uint32_t checksum_byte(uint32_t h, uint8_t b) {
    h ^= b;
    return h * 16777619u;
}

static uint16_t read16(uint16_t addr) {
    uint8_t b[2];
    (void)mb_out_mem_read_block(addr, b, 2);
    return (uint16_t)b[0] | ((uint16_t)b[1] << 8);
}

static void write16(uint16_t addr, uint16_t value) {
    uint8_t b[2] = { (uint8_t)value, (uint8_t)(value >> 8) };
    mb_out_emit_mem_write(addr, b, 2);
}

static bool native_bounds(uint16_t *start_out, uint16_t *memsiz_out) {
    uint16_t start = read16(ZP_TXTTAB);
    uint16_t memsiz = read16(ZP_MEMSIZ);
    if (start < 0x0300u || start >= 0xC000u || memsiz <= start || memsiz > 0xC000u)
        return false;
    *start_out = start;
    *memsiz_out = memsiz;
    return true;
}

bool as_native_probe_program(AsNativeProgramInfo *info) {
    AsNativeProgramInfo tmp;
    memset(&tmp, 0, sizeof tmp);

    uint16_t start, memsiz;
    if (!native_bounds(&start, &memsiz)) {
        if (info) *info = tmp;
        return false;
    }

    tmp.start = start;
    tmp.memsiz = memsiz;

    uint16_t addr = start;
    uint16_t previous_line = 0;
    uint16_t line_count = 0;
    uint32_t h = 2166136261u;
    uint8_t hdr[4];
    uint8_t body[AS_MAX_LINE_BYTES + 1u];

    for (;;) {
        if ((uint32_t)addr + 2u > memsiz) goto bad;
        if (!mb_out_mem_read_block(addr, hdr, 4)) goto bad;
        uint16_t next = (uint16_t)hdr[0] | ((uint16_t)hdr[1] << 8);

        if (next == 0u) {
            tmp.end = (uint16_t)(addr + 2u);
            break;
        }

        if (line_count >= AS_MAX_LINES) goto bad;
        if (next <= addr || (uint32_t)addr + 5u > next || next > memsiz) goto bad;
        uint16_t len = (uint16_t)(next - addr - 5u);
        if (len > AS_MAX_LINE_BYTES) goto bad;

        uint16_t number = (uint16_t)hdr[2] | ((uint16_t)hdr[3] << 8);
        if (number > 63999u) goto bad;
        if (line_count && number <= previous_line) goto bad;

        if (!mb_out_mem_read_block((uint16_t)(addr + 4u), body, (uint8_t)(len + 1u))) goto bad;
        if (body[len] != 0u) goto bad;

        h = checksum_byte(h, (uint8_t)number);
        h = checksum_byte(h, (uint8_t)(number >> 8));
        h = checksum_byte(h, (uint8_t)len);
        h = checksum_byte(h, (uint8_t)(len >> 8));
        for (uint16_t i = 0; i < len; ++i) h = checksum_byte(h, body[i]);

        previous_line = number;
        ++line_count;
        addr = next;
    }

    h = checksum_byte(h, (uint8_t)line_count);
    h = checksum_byte(h, (uint8_t)(line_count >> 8));
    tmp.line_count = line_count;
    tmp.checksum = h;
    tmp.valid = true;
    if (info) *info = tmp;
    return true;

bad:
    if (info) *info = tmp;
    return false;
}

bool as_native_import_program(const AsNativeProgramInfo *known) {
    AsNativeProgramInfo probed;
    const AsNativeProgramInfo *info = known;
    if (!info || !info->valid) {
        if (!as_native_probe_program(&probed)) return false;
        info = &probed;
    }

    /* Rebuild from the validated linked list.  No native code is executing
       while the card owns control, so the program cannot mutate underneath us. */
    as_program_new();
    uint16_t addr = info->start;
    uint8_t hdr[4];
    uint8_t body[AS_MAX_LINE_BYTES + 1u];

    for (uint16_t n = 0; n < info->line_count; ++n) {
        if (!mb_out_mem_read_block(addr, hdr, 4)) goto bad;
        uint16_t next = (uint16_t)hdr[0] | ((uint16_t)hdr[1] << 8);
        uint16_t number = (uint16_t)hdr[2] | ((uint16_t)hdr[3] << 8);
        if (next <= addr || (uint32_t)addr + 5u > next) goto bad;
        uint16_t len = (uint16_t)(next - addr - 5u);
        if (len > AS_MAX_LINE_BYTES) goto bad;
        if (!mb_out_mem_read_block((uint16_t)(addr + 4u), body, (uint8_t)(len + 1u))) goto bad;
        if (body[len] != 0u || !as_program_store(number, body, len)) goto bad;
        addr = next;
    }

    if (as_program_checksum() != info->checksum) goto bad;
    return true;

bad:
    /* A validated source should not fail during this second pass.  If it does,
       leave an empty program rather than a partially imported one. */
    as_program_new();
    return false;
}

bool as_native_export_program(void) {
    /* R24.43: the RP copy remembers the logical Applesoft program base.
       Do not fall back to a cold native $0801 TXTTAB when a persisted program
       was deliberately relocated (for example to $4001 above HGR page 1). */
    const uint16_t start = as_runtime_program_base();
    const uint16_t memsiz = read16(ZP_MEMSIZ);
    last_start = start;
    last_memsiz = memsiz;
    last_end = 0;
    last_required = 0;

    if (start < 0x0300u || start >= 0xC000u || memsiz <= start || memsiz > 0xC000u)
        return false;

    uint32_t required = 2u; /* terminal $0000 link */
    const uint16_t count = as_program_count();
    for (uint16_t i = 0; i < count; ++i) {
        const AsProgramLine *ln = as_program_line(i);
        if (!ln) return false;
        required += 5u + ln->len;
    }

    last_required = required;
    const uint32_t prgend32 = (uint32_t)start + required;
    uint32_t vartab32 = prgend32;
    const uint16_t logical_lomem = as_runtime_lomem();
    if ((uint32_t)logical_lomem > vartab32) vartab32 = logical_lomem;
    if (prgend32 > 0xFFFFu || vartab32 > 0xFFFFu || vartab32 + NATIVE_MIN_FREE >= memsiz)
        return false;
    const uint16_t prgend = (uint16_t)prgend32;
    const uint16_t vartab = (uint16_t)vartab32;

    if (start != 0u) {
        const uint8_t zero = 0;
        mb_out_emit_mem_write((uint16_t)(start - 1u), &zero, 1);
    }

    uint16_t addr = start;
    uint8_t image[4u + AS_MAX_LINE_BYTES + 1u];
    for (uint16_t i = 0; i < count; ++i) {
        const AsProgramLine *ln = as_program_line(i);
        const uint16_t next = (uint16_t)(addr + 5u + ln->len);

        image[0] = (uint8_t)next;
        image[1] = (uint8_t)(next >> 8);
        image[2] = (uint8_t)ln->number;
        image[3] = (uint8_t)(ln->number >> 8);
        memcpy(&image[4], ln->data, ln->len);
        image[4u + ln->len] = 0;

        mb_out_emit_mem_write(addr, image, (uint8_t)(5u + ln->len));
        addr = next;
    }

    {
        const uint8_t endmark[2] = {0, 0};
        mb_out_emit_mem_write(addr, endmark, 2);
    }

    /* Publish the logical program base before returning control to native
       Applesoft/BASIC.SYSTEM. */
    write16(ZP_TXTTAB, start);

    {
        uint8_t p[8] = {
            (uint8_t)vartab, (uint8_t)(vartab >> 8),
            (uint8_t)vartab, (uint8_t)(vartab >> 8),
            (uint8_t)vartab, (uint8_t)(vartab >> 8),
            (uint8_t)memsiz, (uint8_t)(memsiz >> 8)
        };
        mb_out_emit_mem_write(ZP_VARTAB, p, sizeof p);
    }
    /* LOMEM: may deliberately leave a protected gap between PRGEND and
       VARTAB.  Preserve that gap when handing the program to native Applesoft. */
    write16(ZP_PRGEND, prgend);

    last_start = start;
    last_end = prgend;
    return true;
}

uint16_t as_native_export_start(void) { return last_start; }
uint16_t as_native_export_end(void) { return last_end; }
uint16_t as_native_export_memsiz(void) { return last_memsiz; }
uint32_t as_native_export_required(void) { return last_required; }
