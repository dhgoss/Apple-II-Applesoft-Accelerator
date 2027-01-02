#include "applesoft/prodos.h"
#include "applesoft/program.h"
#include "apple_bus/mailbox.h"
#include "display/text_console.h"
#include "applesoft/io.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * R15 ProDOS BAS bridge.
 *
 * File access is performed by the real ProDOS MLI in the Apple II.  The
 * RP2350 only prepares parameter blocks and moves data through a 256-byte
 * bounce buffer.  OPEN's required 1024-byte I/O buffer is Apple RAM $0800.
 * That may overlap the native Applesoft copy, but the accelerated copy is
 * authoritative while the card owns the machine and NATIVE re-exports it.
 */
#define MLI_ADDR       0xBF00u
#define PRODOS_DEVNUM   0xBF30u
#define PRODOS_DEVCNT   0xBF31u
#define PRODOS_DEVLST   0xBF32u
#define PARAM_ADDR     0x0300u
#define PATH_ADDR      0x0340u
#define PATH2_ADDR     0x0381u
#define IO_BUFFER_ADDR 0x0800u
#define DATA_ADDR      0x0C00u
#define DATA_CHUNK     0x00FFu /* mailbox block count is one byte */

#define MLI_CREATE        0xC0u
#define MLI_DESTROY       0xC1u
#define MLI_RENAME        0xC2u
#define MLI_SET_FILE_INFO 0xC3u
#define MLI_GET_FILE_INFO 0xC4u
#define MLI_ON_LINE       0xC5u
#define MLI_SET_PREFIX    0xC6u
#define MLI_GET_PREFIX    0xC7u
#define MLI_OPEN          0xC8u
#define MLI_READ          0xCAu
#define MLI_WRITE         0xCBu
#define MLI_CLOSE         0xCCu
#define MLI_SET_EOF       0xD0u
#define MLI_GET_EOF       0xD1u

#define PRODOS_FILE_NOT_FOUND 0x46u
#define PRODOS_FILE_TYPE_BAS  0xFCu
#define PRODOS_BAS_AUX         0x0801u
#define PRODOS_ACCESS_DEFAULT  0xE3u

#define BAS_IMAGE_MAX ((AS_MAX_LINES * (AS_MAX_LINE_BYTES + 5u)) + 2u)

static uint8_t image[BAS_IMAGE_MAX];
static uint8_t last_error;

uint8_t as_prodos_last_error(void) { return last_error; }

const char *as_prodos_error_text(uint8_t e) {
    switch (e) {
        case 0x00: return "OK";
        case 0x27: return "I/O ERROR";
        case 0x28: return "NO DEVICE CONNECTED";
        case 0x2B: return "WRITE PROTECTED";
        case 0x40: return "INVALID PATHNAME";
        case 0x43: return "INVALID REFERENCE";
        case 0x44: return "PATH NOT FOUND";
        case 0x45: return "VOLUME NOT FOUND";
        case 0x46: return "FILE NOT FOUND";
        case 0x47: return "DUPLICATE FILENAME";
        case 0x48: return "DISK FULL";
        case 0x49: return "DIRECTORY FULL";
        case 0x4A: return "INCOMPATIBLE FILE";
        case 0x4B: return "UNSUPPORTED STORAGE";
        case 0x4C: return "END OF FILE";
        case 0x4D: return "POSITION RANGE";
        case 0x4E: return "ACCESS ERROR";
        case 0x50: return "FILE OPEN";
        case 0x51: return "DIRECTORY FULL";
        case 0x52: return "NOT A PRODOS VOLUME";
        case 0x53: return "INVALID PARAMETER";
        case 0x54: return "VOLUME CONTROL BLOCK FULL";
        case 0x55: return "VOLUME DIRECTORY FULL";
        case 0x56: return "BAD BUFFER ADDRESS";
        case 0x57: return "DUPLICATE VOLUME";
        case 0x5A: return "BITMAP ERROR";
        default: return "PRODOS ERROR";
    }
}

static bool mli(uint8_t cmd, uint16_t param) {
    uint8_t e = 0;
    bool ok = mb_out_mli(cmd, param, &e);
    last_error = ok ? 0 : e;
    return ok;
}

bool as_prodos_available(void) {
    uint8_t sig[3];
    if (!mb_out_mem_read_block(MLI_ADDR, sig, sizeof sig)) return false;
    /* ProDOS global page begins with JMP to another address in page $BF. */
    return sig[0] == 0x4Cu && sig[2] == 0xBFu;
}

/* GET_PREFIX may legally return a zero-length prefix.  In that state ProDOS
 * rejects relative pathnames with $40.  ON_LINE gives us a volume name we can
 * use to turn a relative pathname into a fully-qualified one. */
static bool get_prefix(char *out, size_t cap);

static bool get_volume_for_unit(uint8_t unit, char *out, size_t cap) {
    /* DEVLST/DEVNUM may carry an ID nibble in bits 0..3.  ON_LINE takes the
       canonical DSSS0000 unit number, so discard that nibble. */
    unit &= 0xF0u;
    if (!unit) return false;

    uint8_t p[4] = { 2, unit, (uint8_t)DATA_ADDR, (uint8_t)(DATA_ADDR >> 8) };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    if (!mli(MLI_ON_LINE, PARAM_ADDR)) return false;

    uint8_t raw[16];
    if (!mb_out_mem_read_block(DATA_ADDR, raw, sizeof raw)) return false;
    uint8_t n = raw[0] & 0x0Fu;
    if (!n) {
        /* A device-specific ON_LINE error is returned in byte 1 while the MLI
           call itself succeeds. */
        if (raw[1]) last_error = raw[1];
        return false;
    }
    if (n > 15u || (size_t)n + 2u > cap) { last_error = 0x40; return false; }
    out[0] = '/';
    for (uint8_t i = 0; i < n; ++i)
        out[i + 1u] = (char)(raw[i + 1u] & 0x7Fu);
    out[n + 1u] = 0;
    last_error = 0;
    return true;
}

static bool get_first_online_volume(char *out, size_t cap) {
    /* R16 used ON_LINE with unit 0, which makes ProDOS walk every configured
       device.  On real hardware that can enter unrelated slot drivers while
       the accelerator is active.  Instead, use the global device list and
       query one concrete unit at a time.  Prefer DEVNUM (most recently used),
       then walk DEVLST in ProDOS search order. */
    uint8_t globals[16];
    if (!mb_out_mem_read_block(PRODOS_DEVNUM, globals, sizeof globals)) return false;

    uint8_t devnum = globals[0];
    uint8_t devcnt = globals[1];
    if (devnum && get_volume_for_unit(devnum, out, cap)) return true;

    /* DEVCNT is count-minus-one; $FF means no configured disk devices. */
    if (devcnt == 0xFFu) { last_error = 0x45; return false; }
    uint8_t count = (uint8_t)(devcnt + 1u);
    if (count > 14u) count = 14u;

    /* DEVLST begins at globals[2].  Search from the end, matching ProDOS's
       documented access order, skipping duplicates and DEVNUM. */
    for (int i = (int)count - 1; i >= 0; --i) {
        uint8_t unit = globals[2 + i];
        if (!unit || ((unit ^ devnum) & 0xF0u) == 0) continue;
        if (get_volume_for_unit(unit, out, cap)) return true;
    }
    if (!last_error) last_error = 0x45;
    return false;
}

static bool normalize_path(const char *src, char *resolved, size_t cap,
                           bool allow_empty, bool resolve_null_prefix) {
    while (*src && isspace((unsigned char)*src)) ++src;
    size_t n = strlen(src);
    while (n && isspace((unsigned char)src[n-1])) --n;
    if (n >= 2 && src[0] == '"' && src[n-1] == '"') { ++src; n -= 2; }
    while (n && isspace((unsigned char)src[n-1])) --n;
    if (!n) {
        if (!allow_empty) { last_error = 0x40; return false; }
        resolved[0] = 0;
        return true;
    }
    if (n > 64 || n + 1u > cap) { last_error = 0x40; return false; }

    if (src[0] != '/' && resolve_null_prefix) {
        char prefix[66];
        if (!get_prefix(prefix, sizeof prefix)) return false;
        if (!prefix[0]) {
            char volume[18];
            if (!get_first_online_volume(volume, sizeof volume)) return false;
            size_t vn = strlen(volume);
            if (vn + 1u + n > 64u || vn + 1u + n + 1u > cap) {
                last_error = 0x40; return false;
            }
            memcpy(resolved, volume, vn);
            resolved[vn] = '/';
            memcpy(resolved + vn + 1u, src, n);
            resolved[vn + 1u + n] = 0;
            return true;
        }
    }

    memcpy(resolved, src, n);
    resolved[n] = 0;
    return true;
}

static bool write_path_at(const char *src, uint16_t addr,
                          bool allow_empty, bool resolve_null_prefix) {
    char resolved[66];
    if (!normalize_path(src, resolved, sizeof resolved,
                        allow_empty, resolve_null_prefix)) return false;
    size_t n = strlen(resolved);
    uint8_t p[65];
    p[0] = (uint8_t)n;
    for (size_t i = 0; i < n; ++i)
        p[i+1] = (uint8_t)toupper((unsigned char)resolved[i]);
    mb_out_emit_mem_write(addr, p, (uint8_t)(n + 1u));
    return true;
}

static bool write_path(const char *src) {
    return write_path_at(src, PATH_ADDR, false, true);
}

static bool close_file(uint8_t ref) {
    uint8_t p[2] = { 1, ref };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    return mli(MLI_CLOSE, PARAM_ADDR);
}

static bool get_file_info_full(uint8_t p[18]) {
    memset(p, 0, 18);
    p[0] = 0x0A;
    p[1] = (uint8_t)PATH_ADDR;
    p[2] = (uint8_t)(PATH_ADDR >> 8);
    mb_out_emit_mem_write(PARAM_ADDR, p, 18);
    if (!mli(MLI_GET_FILE_INFO, PARAM_ADDR)) return false;
    return mb_out_mem_read_block(PARAM_ADDR, p, 18);
}

static bool get_file_info(uint8_t *type, uint16_t *aux) {
    uint8_t p[18];
    if (!get_file_info_full(p)) return false;
    if (type) *type = p[4];
    if (aux) *aux = (uint16_t)p[5] | ((uint16_t)p[6] << 8);
    return true;
}

static bool open_file(uint8_t *ref) {
    uint8_t p[6] = {
        3,
        (uint8_t)PATH_ADDR, (uint8_t)(PATH_ADDR >> 8),
        (uint8_t)IO_BUFFER_ADDR, (uint8_t)(IO_BUFFER_ADDR >> 8),
        0
    };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    if (!mli(MLI_OPEN, PARAM_ADDR)) return false;
    if (!mb_out_mem_read_block(PARAM_ADDR, p, sizeof p)) return false;
    *ref = p[5];
    return true;
}

static bool get_eof(uint8_t ref, uint32_t *eof) {
    uint8_t p[5] = { 2, ref, 0, 0, 0 };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    if (!mli(MLI_GET_EOF, PARAM_ADDR)) return false;
    if (!mb_out_mem_read_block(PARAM_ADDR, p, sizeof p)) return false;
    *eof = (uint32_t)p[2] | ((uint32_t)p[3] << 8) | ((uint32_t)p[4] << 16);
    return true;
}

static bool set_eof(uint8_t ref, uint32_t eof) {
    uint8_t p[5] = { 2, ref, (uint8_t)eof, (uint8_t)(eof >> 8), (uint8_t)(eof >> 16) };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    return mli(MLI_SET_EOF, PARAM_ADDR);
}

static bool read_chunk(uint8_t ref, uint8_t *dst, uint16_t want, uint16_t *got) {
    uint8_t p[8] = {
        4, ref,
        (uint8_t)DATA_ADDR, (uint8_t)(DATA_ADDR >> 8),
        (uint8_t)want, (uint8_t)(want >> 8),
        0, 0
    };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    if (!mli(MLI_READ, PARAM_ADDR)) return false;
    if (!mb_out_mem_read_block(PARAM_ADDR, p, sizeof p)) return false;
    uint16_t n = (uint16_t)p[6] | ((uint16_t)p[7] << 8);
    if (n > want) { last_error = 0x53; return false; }
    uint16_t off = 0;
    while (off < n) {
        uint16_t remain = (uint16_t)(n - off);
        uint8_t part = (uint8_t)(remain > 255u ? 255u : remain);
        if (!mb_out_mem_read_block((uint16_t)(DATA_ADDR + off), dst + off, part)) return false;
        off = (uint16_t)(off + part);
    }
    *got = n;
    return true;
}

static bool write_chunk(uint8_t ref, const uint8_t *src, uint16_t n) {
    uint16_t off = 0;
    while (off < n) {
        uint16_t remain = (uint16_t)(n - off);
        uint8_t part = (uint8_t)(remain > 255u ? 255u : remain);
        mb_out_emit_mem_write((uint16_t)(DATA_ADDR + off), src + off, part);
        off = (uint16_t)(off + part);
    }
    uint8_t p[8] = {
        4, ref,
        (uint8_t)DATA_ADDR, (uint8_t)(DATA_ADDR >> 8),
        (uint8_t)n, (uint8_t)(n >> 8),
        0, 0
    };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    if (!mli(MLI_WRITE, PARAM_ADDR)) return false;
    if (!mb_out_mem_read_block(PARAM_ADDR, p, sizeof p)) return false;
    uint16_t done = (uint16_t)p[6] | ((uint16_t)p[7] << 8);
    if (done != n) { last_error = 0x27; return false; }
    return true;
}

static bool validate_bas(const uint8_t *src, uint32_t size, uint16_t base, uint16_t *line_count) {
    uint32_t off = 0;
    uint16_t prev = 0;
    uint16_t count = 0;
    for (;;) {
        if (off + 2u > size) return false;
        uint16_t next = (uint16_t)src[off] | ((uint16_t)src[off+1] << 8);
        if (!next) {
            if (off + 2u > size) return false;
            if (line_count) *line_count = count;
            return true;
        }
        if (count >= AS_MAX_LINES || off + 5u > size) return false;
        uint32_t cur_addr = (uint32_t)base + off;
        if (next <= cur_addr) return false;
        uint32_t next_off = (uint32_t)next - base;
        if (next_off > size || next_off < off + 5u) return false;
        uint16_t len = (uint16_t)(next_off - off - 5u);
        if (len > AS_MAX_LINE_BYTES) return false;
        if (src[off + 4u + len] != 0) return false;
        uint16_t ln = (uint16_t)src[off+2] | ((uint16_t)src[off+3] << 8);
        if (ln > 63999u || (count && ln <= prev)) return false;
        prev = ln;
        ++count;
        off = next_off;
    }
}

static bool import_bas(const uint8_t *src, uint32_t size, uint16_t base) {
    uint16_t count;
    if (!validate_bas(src, size, base, &count)) { last_error = 0x4A; return false; }
    as_program_new();
    uint32_t off = 0;
    for (uint16_t i = 0; i < count; ++i) {
        uint16_t next = (uint16_t)src[off] | ((uint16_t)src[off+1] << 8);
        uint32_t next_off = (uint32_t)next - base;
        uint16_t len = (uint16_t)(next_off - off - 5u);
        uint16_t ln = (uint16_t)src[off+2] | ((uint16_t)src[off+3] << 8);
        if (!as_program_store(ln, src + off + 4u, len)) { last_error = 0x48; return false; }
        off = next_off;
    }
    return true;
}

static uint32_t export_bas(uint8_t *dst, uint32_t cap, uint16_t base) {
    uint32_t off = 0;
    for (uint16_t i = 0; i < as_program_count(); ++i) {
        const AsProgramLine *ln = as_program_line(i);
        uint32_t rec = 5u + ln->len;
        if (off + rec + 2u > cap || (uint32_t)base + off + rec > 0xFFFFu) return 0;
        uint16_t next = (uint16_t)((uint32_t)base + off + rec);
        dst[off+0] = (uint8_t)next;
        dst[off+1] = (uint8_t)(next >> 8);
        dst[off+2] = (uint8_t)ln->number;
        dst[off+3] = (uint8_t)(ln->number >> 8);
        memcpy(dst + off + 4u, ln->data, ln->len);
        dst[off + 4u + ln->len] = 0;
        off += rec;
    }
    if (off + 2u > cap) return 0;
    dst[off++] = 0;
    dst[off++] = 0;
    return off;
}

bool as_prodos_load(const char *pathname) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }
    if (!write_path(pathname)) return false;

    uint8_t type;
    uint16_t aux;
    if (!get_file_info(&type, &aux)) return false;
    if (type != PRODOS_FILE_TYPE_BAS) { last_error = 0x4A; return false; }
    if (aux < 0x0300u || aux >= 0xBF00u) { last_error = 0x4A; return false; }

    uint8_t ref;
    if (!open_file(&ref)) return false;
    uint32_t eof;
    if (!get_eof(ref, &eof)) { uint8_t save=last_error; (void)close_file(ref); last_error=save; return false; }
    if (eof < 2u || eof > sizeof image) { (void)close_file(ref); last_error = 0x48; return false; }

    uint32_t pos = 0;
    while (pos < eof) {
        uint16_t want = (uint16_t)((eof - pos) > DATA_CHUNK ? DATA_CHUNK : (eof - pos));
        uint16_t got = 0;
        if (!read_chunk(ref, image + pos, want, &got)) { uint8_t save=last_error; (void)close_file(ref); last_error=save; return false; }
        if (!got) { (void)close_file(ref); last_error = 0x4C; return false; }
        pos += got;
    }
    if (!close_file(ref)) return false;
    return import_bas(image, eof, aux);
}

bool as_prodos_save(const char *pathname) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }
    if (!write_path(pathname)) return false;

    /* Use the standard BASIC.SYSTEM BAS load address. */
    uint32_t size = export_bas(image, sizeof image, PRODOS_BAS_AUX);
    if (!size) { last_error = 0x48; return false; }

    uint8_t type = 0;
    uint16_t aux = 0;
    bool exists = get_file_info(&type, &aux);
    if (!exists && last_error != PRODOS_FILE_NOT_FOUND) return false;

    if (exists) {
        if (type != PRODOS_FILE_TYPE_BAS || aux != PRODOS_BAS_AUX) {
            last_error = 0x4A;
            return false;
        }
    } else {
        last_error = 0;
        uint8_t p[12] = {
            7,
            (uint8_t)PATH_ADDR, (uint8_t)(PATH_ADDR >> 8),
            PRODOS_ACCESS_DEFAULT,
            PRODOS_FILE_TYPE_BAS,
            (uint8_t)PRODOS_BAS_AUX, (uint8_t)(PRODOS_BAS_AUX >> 8),
            1, /* seedling; ProDOS grows it automatically */
            0,0,
            0,0
        };
        mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
        if (!mli(MLI_CREATE, PARAM_ADDR)) return false;
    }

    uint8_t ref;
    if (!open_file(&ref)) return false;
    if (!set_eof(ref, 0)) { uint8_t save=last_error; (void)close_file(ref); last_error=save; return false; }

    uint32_t pos = 0;
    while (pos < size) {
        uint16_t n = (uint16_t)((size - pos) > DATA_CHUNK ? DATA_CHUNK : (size - pos));
        if (!write_chunk(ref, image + pos, n)) { uint8_t save=last_error; (void)close_file(ref); last_error=save; return false; }
        pos += n;
    }
    return close_file(ref);
}

static const char *file_type_name(uint8_t t) {
    switch (t) {
        case 0x04: return "TXT";
        case 0x06: return "BIN";
        case 0x0F: return "DIR";
        case 0xFA: return "INT";
        case 0xFB: return "IVR";
        case 0xFC: return "BAS";
        case 0xFD: return "VAR";
        case 0xFE: return "REL";
        case 0xFF: return "SYS";
        default: return "---";
    }
}

/* ProDOS directory dates are packed as YYYYYYY MMMM DDDDD.  Use the last
 * modification date when present, otherwise fall back to the creation date.
 * A compact MM/DD/YY form keeps a complete catalog row within 40 columns. */
static void format_prodos_date(uint16_t packed, char out[9]) {
    unsigned day = packed & 0x1Fu;
    unsigned month = (packed >> 5) & 0x0Fu;
    unsigned year = (packed >> 9) & 0x7Fu;
    if (!packed || day < 1u || day > 31u || month < 1u || month > 12u) {
        memcpy(out, "--/--/--", 9);
        return;
    }
    (void)snprintf(out, 9, "%02u/%02u/%02u", month, day, year % 100u);
}

static bool get_prefix(char *out, size_t cap) {
    uint8_t p[3] = { 1, (uint8_t)DATA_ADDR, (uint8_t)(DATA_ADDR >> 8) };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    if (!mli(MLI_GET_PREFIX, PARAM_ADDR)) return false;
    uint8_t raw[65];
    if (!mb_out_mem_read_block(DATA_ADDR, raw, sizeof raw)) return false;
    uint8_t n = raw[0];
    if (n > 64 || n + 1u > cap) { last_error = 0x40; return false; }
    memcpy(out, raw + 1, n); out[n] = 0;
    return true;
}


bool as_prodos_prefix_get(char *out, size_t cap) {
    last_error = 0;
    if (!out || cap == 0) { last_error = 0x53; return false; }
    if (!as_prodos_available()) { last_error = 0x52; return false; }
    return get_prefix(out, cap);
}

bool as_prodos_prefix_set(const char *pathname) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }
    /* SET_PREFIX itself understands relative paths.  Do not invent a volume
       when the user explicitly asks ProDOS to change its prefix. */
    if (!write_path_at(pathname ? pathname : "", PATH_ADDR, true, false)) return false;
    uint8_t p[3] = { 1, (uint8_t)PATH_ADDR, (uint8_t)(PATH_ADDR >> 8) };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    return mli(MLI_SET_PREFIX, PARAM_ADDR);
}

bool as_prodos_delete(const char *pathname) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }
    if (!write_path(pathname)) return false;
    uint8_t p[3] = { 1, (uint8_t)PATH_ADDR, (uint8_t)(PATH_ADDR >> 8) };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    return mli(MLI_DESTROY, PARAM_ADDR);
}

static const char *last_component(const char *p) {
    const char *last = p;
    for (; *p; ++p) if (*p == '/') last = p + 1;
    return last;
}

bool as_prodos_rename(const char *old_pathname, const char *new_pathname) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }

    char old_full[66], new_full[66];
    if (!normalize_path(old_pathname, old_full, sizeof old_full, false, true)) return false;
    if (!normalize_path(new_pathname, new_full, sizeof new_full, false, false)) return false;

    /* BASIC.SYSTEM accepts RENAME /VOL/DIR/OLD,NEW.  The MLI requires both
       pathnames to name the same directory, so graft a bare NEW name onto the
       directory portion of the old fully-qualified pathname. */
    if (new_full[0] != '/' && strchr(new_full, '/') == NULL) {
        const char *leaf = last_component(old_full);
        size_t dirn = (size_t)(leaf - old_full);
        size_t nn = strlen(new_full);
        if (dirn) {
            if (dirn + nn > 64u) { last_error = 0x40; return false; }
            char temp[66];
            memcpy(temp, old_full, dirn);
            memcpy(temp + dirn, new_full, nn + 1u);
            memcpy(new_full, temp, dirn + nn + 1u);
        }
        /* With two bare relative filenames, let ProDOS apply the same current
           prefix to both. */
    } else if (new_full[0] != '/') {
        /* Resolve a relative path against the current prefix/null-prefix volume. */
        if (!normalize_path(new_pathname, new_full, sizeof new_full, false, true)) return false;
    }

    if (!write_path_at(old_full, PATH_ADDR, false, false)) return false;
    if (!write_path_at(new_full, PATH2_ADDR, false, false)) return false;
    uint8_t p[5] = {
        2,
        (uint8_t)PATH_ADDR, (uint8_t)(PATH_ADDR >> 8),
        (uint8_t)PATH2_ADDR, (uint8_t)(PATH2_ADDR >> 8)
    };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    return mli(MLI_RENAME, PARAM_ADDR);
}

bool as_prodos_lock(const char *pathname, bool locked) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }
    if (!write_path(pathname)) return false;

    uint8_t info[18];
    if (!get_file_info_full(info)) return false;
    uint8_t access = info[3];
    if (locked) {
        /* Keep read permission, remove destroy/rename/write. */
        access &= 0x01u;
    } else {
        /* Restore the conventional unlocked D/RN/W bits while retaining R. */
        access = (uint8_t)((access & 0x01u) | 0xC2u);
    }

    uint8_t p[14] = {0};
    p[0] = 7;
    p[1] = (uint8_t)PATH_ADDR;
    p[2] = (uint8_t)(PATH_ADDR >> 8);
    p[3] = access;
    p[4] = info[4];
    p[5] = info[5]; p[6] = info[6];
    /* bytes 7..9 are the SET_FILE_INFO null field */
    p[10] = info[10]; p[11] = info[11];
    p[12] = info[12]; p[13] = info[13];
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    return mli(MLI_SET_FILE_INFO, PARAM_ADDR);
}

static bool create_type(const char *name, uint8_t *file_type, uint8_t *storage,
                        uint8_t *access, uint16_t *aux) {
    *file_type = 0x00; /* BASIC.SYSTEM CREATE default: typeless */
    *storage = 1;      /* seedling */
    *access = 0xC3;    /* standard unlocked */
    *aux = 0;
    if (!name) return true;
    while (*name && isspace((unsigned char)*name)) ++name;
    if (!*name) return true;
    if (*name == 'T' || *name == 't') ++name;
    char t[8]; size_t n=0;
    while (*name && !isspace((unsigned char)*name) && n+1<sizeof t)
        t[n++] = (char)toupper((unsigned char)*name++);
    t[n] = 0;
    if (!strcmp(t,"TXT")) { *file_type=0x04; return true; }
    if (!strcmp(t,"BAS")) { *file_type=0xFC; *aux=PRODOS_BAS_AUX; return true; }
    if (!strcmp(t,"BIN")) { *file_type=0x06; return true; }
    if (!strcmp(t,"SYS")) { *file_type=0xFF; return true; }
    if (!strcmp(t,"DIR")) { *file_type=0x0F; *storage=0x0D; *access=0xC1; return true; }
    last_error = 0x53;
    return false;
}

bool as_prodos_create(const char *pathname, const char *type_name) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }
    if (!write_path(pathname)) return false;
    uint8_t type, storage, access; uint16_t aux;
    if (!create_type(type_name, &type, &storage, &access, &aux)) return false;
    uint8_t p[12] = {
        7,
        (uint8_t)PATH_ADDR, (uint8_t)(PATH_ADDR >> 8),
        access, type,
        (uint8_t)aux, (uint8_t)(aux >> 8),
        storage,
        0,0, 0,0
    };
    mb_out_emit_mem_write(PARAM_ADDR, p, sizeof p);
    return mli(MLI_CREATE, PARAM_ADDR);
}

bool as_prodos_catalog(const char *pathname) {
    last_error = 0;
    if (!as_prodos_available()) { last_error = 0x52; return false; }

    char prefix[66];
    const char *use = pathname;
    while (use && *use && isspace((unsigned char)*use)) ++use;
    if (!use || !*use) {
        if (!get_prefix(prefix, sizeof prefix)) return false;
        if (!prefix[0]) {
            if (!get_first_online_volume(prefix, sizeof prefix)) return false;
        }
        use = prefix;
    }
    if (!write_path(use)) return false;

    uint8_t ref;
    if (!open_file(&ref)) return false;

    uint8_t block[512];
    uint16_t got = 0;
    if (!read_chunk(ref, block, sizeof block, &got) || got != sizeof block) {
        uint8_t save=last_error; (void)close_file(ref); last_error=save?save:0x27; return false;
    }
    uint8_t entry_len = block[0x23];
    uint8_t per_block = block[0x24];
    uint16_t file_count = (uint16_t)block[0x25] | ((uint16_t)block[0x26] << 8);
    if (entry_len < 0x27 || per_block < 2) { (void)close_file(ref); last_error=0x4A; return false; }

    as_io_puts("\r");
    as_io_puts(use);
    as_io_puts("\r");
    as_io_puts("NAME            TYP BLOCKS DATE\r");

    uint16_t active = 0;
    uint8_t entry_num = 2;
    uint16_t ptr = (uint16_t)(4u + entry_len);

    while (active < file_count) {
        if (ptr + entry_len > sizeof block || entry_num > per_block) {
            got = 0;
            if (!read_chunk(ref, block, sizeof block, &got) || got != sizeof block) {
                uint8_t save=last_error; (void)close_file(ref); last_error=save?save:0x27; return false;
            }
            ptr = 4;
            entry_num = 1;
        }

        uint8_t stn = block[ptr];
        uint8_t n = stn & 0x0Fu;
        if ((stn >> 4) != 0 && n) {
            if (n > 15) n = 15;

            char name[16];
            for (uint8_t i = 0; i < n; ++i) name[i] = (char)block[ptr + 1u + i];
            name[n] = 0;

            const char *ft = file_type_name(block[ptr + 0x10u]);
            uint16_t blocks = (uint16_t)block[ptr + 0x13u]
                            | ((uint16_t)block[ptr + 0x14u] << 8);

            uint16_t mod_date = (uint16_t)block[ptr + 0x21u]
                              | ((uint16_t)block[ptr + 0x22u] << 8);
            if (!mod_date) {
                mod_date = (uint16_t)block[ptr + 0x18u]
                         | ((uint16_t)block[ptr + 0x19u] << 8);
            }
            char date[9];
            format_prodos_date(mod_date, date);

            /* 15 + 1 + 3 + 1 + 5 + 1 + 8 = 34 columns.  Leave margin so
             * text_console_putc() never auto-wraps before the explicit CR. */
            char line[40];
            (void)snprintf(line, sizeof line, "%-15s %3s %5u %s",
                           name, ft, (unsigned)blocks, date);
            as_io_puts(line);
            as_io_putc('\r');
            ++active;
        }
        ptr = (uint16_t)(ptr + entry_len);
        ++entry_num;
    }
    return close_file(ref);
}
