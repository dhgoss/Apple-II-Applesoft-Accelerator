#include "applesoft/benchmark.h"
#include "applesoft/program.h"
#include "applesoft/tokenizer.h"
#include "applesoft/runtime.h"
#include "applesoft/io.h"
#include "apple_bus/mailbox.h"
#include "display/hgr.h"
#include "protocol/opcodes.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *name; const char *const *lines; } Bench;

static const char *const b_hgr[] = {
 "10 HGR",
 "20 FOR I=1 TO 1000",
 "30 X=INT(RND(1)*280):Y=INT(RND(1)*160)",
 "40 HCOLOR=I AND 7:HPLOT X,Y",
 "50 NEXT I",
 "60 TEXT",
 "70 END",
 NULL
};

static const Bench basic_benches[] = {
    {"HGR 1K", b_hgr},
};

static int add_ascii_line(const char *src) {
    char *end;
    long n = strtol(src, &end, 10);
    if (end == src || n < 0 || n > 63999) return 0;
    while (*end == ' ') ++end;
    uint8_t tok[AS_MAX_LINE_BYTES];
    uint16_t len = 0;
    if (*end && !as_tokenize(end, tok, sizeof tok, &len)) return 0;
    return as_program_store((uint16_t)n, tok, *end ? len : 0);
}

static void print_time(const char *name, uint64_t us, AsError e) {
    char b[96];
    if (e == AS_OK) {
        snprintf(b, sizeof b, "%-12s %lu.%03lu MS\r", name,
                 (unsigned long)(us / 1000u),
                 (unsigned long)(us % 1000u));
    } else {
        snprintf(b, sizeof b, "%-12s ERROR %s\r", name, as_error_text(e));
    }
    as_io_puts(b);
    as_io_flush();
}

static AsError load_basic_bench(const Bench *bench) {
    as_program_new();
    as_runtime_clear();
    for (const char *const *ln = bench->lines; *ln; ++ln) {
        if (!add_ascii_line(*ln)) return AS_ERR_NOMEM;
    }
    return AS_OK;
}

static void run_basic_bench(const Bench *bench, bool sync_after) {
    AsError e = load_basic_bench(bench);
    if (e != AS_OK) {
        print_time(bench->name, 0, e);
        return;
    }

    uint64_t t0 = time_us_64();
    e = as_runtime_run(0);
    if (e == AS_OK && sync_after) {
        /* Force all prior Apple-side HGR writes to complete before timing
           stops.  A synchronous read reply cannot arrive until the 6502 has
           drained every older queued command. */
        (void)mb_out_mem_read(0x2000u);
    }
    uint64_t dt = time_us_64() - t0;
    print_time(sync_after ? "HGR SYNC 1K" : bench->name, dt, e);
}

#define RUN_PACKET_MAX 2048u

static void emit_run_packet(uint8_t *packet, uint16_t len, uint8_t runs) {
    if (!runs) return;
    packet[0] = OP_MEM_WRITE_RUNS;
    packet[1] = runs;
    (void)mb_out_emit_packet(packet, len);
}

static void emit_hgr_copy_runs(uint16_t base_addr, uint16_t total) {
    static uint8_t packet[RUN_PACKET_MAX];
    uint16_t pos = 2;
    uint8_t runs = 0;
    uint16_t off = 0;

    while (off < total) {
        uint8_t n = (uint8_t)(((uint16_t)(total - off) > 255u) ? 255u : (uint16_t)(total - off));
        if ((uint16_t)(pos + 3u + n) > RUN_PACKET_MAX || runs == 255u) {
            emit_run_packet(packet, pos, runs);
            pos = 2;
            runs = 0;
        }
        uint16_t addr = (uint16_t)(base_addr + off);
        packet[pos++] = (uint8_t)addr;
        packet[pos++] = (uint8_t)(addr >> 8);
        packet[pos++] = n;
        for (uint16_t j = 0; j < n; ++j) {
            uint16_t k = (uint16_t)(off + j);
            packet[pos++] = (uint8_t)(((k * 13u) + (k >> 3) + 0x55u) & 0xFFu);
        }
        runs++;
        off = (uint16_t)(off + n);
    }
    emit_run_packet(packet, pos, runs);
}

static void run_hgr_copy_bench(const char *name, uint16_t total) {
    /* Put Apple display into HGR and clear the page before the timed copy so
       the measurement isolates the queued write-run transfer itself. */
    mb_out_emit_byte(OP_SET_HGR);
    mb_out_emit_mem_fill_pages(0x2000u, 32u, 0u);
    (void)mb_out_mem_read(0x2000u);

    uint64_t t0 = time_us_64();
    emit_hgr_copy_runs(0x2000u, total);
    (void)mb_out_mem_read((uint16_t)(0x2000u + total - 1u));
    uint64_t dt = time_us_64() - t0;

    /* Restore the visible text screen outside the timed interval. */
    mb_out_emit_byte(OP_SET_TEXT);
    (void)mb_out_mem_read(0x2000u);
    print_time(name, dt, AS_OK);
}

static void run_hgr_sparse_bench(void) {
    /* 1,024 changed bytes spread across a 4 KiB HGR address range, with
       exactly three clean bytes between changes.  R24.34 should merge those
       short gaps because retransmitting 1-3 correct bytes is cheaper than
       paying another Apple-side run setup. */
    hgr_clear();
    hgr_flush();
    (void)mb_out_mem_read(0x2000u);

    for (uint16_t i = 0; i < 1024u; ++i) {
        uint16_t addr = (uint16_t)(0x2000u + (i << 2));
        uint8_t value = (uint8_t)(((i * 13u) + 0x55u) | 1u);
        (void)hgr_poke(addr, value);
    }

    uint64_t t0 = time_us_64();
    hgr_flush();
    (void)mb_out_mem_read(0x2FFCu);
    uint64_t dt = time_us_64() - t0;

    mb_out_emit_byte(OP_SET_TEXT);
    (void)mb_out_mem_read(0x2000u);
    print_time("SPARSE 1K", dt, AS_OK);
}

void as_benchmark_run(void) {
    uint16_t saved_count = as_program_count();
    size_t saved_bytes = 0;
    for (uint16_t i = 0; i < saved_count; i++) {
        const AsProgramLine *l = as_program_line(i);
        saved_bytes += 4u + l->len;
    }

    uint8_t *saved = NULL;
    if (saved_bytes) {
        saved = (uint8_t *)malloc(saved_bytes);
        if (!saved) {
            as_io_puts("?BENCH OUT OF MEMORY\r");
            as_io_flush();
            return;
        }
        uint8_t *w = saved;
        for (uint16_t i = 0; i < saved_count; i++) {
            const AsProgramLine *l = as_program_line(i);
            *w++ = (uint8_t)l->number;
            *w++ = (uint8_t)(l->number >> 8);
            *w++ = (uint8_t)l->len;
            *w++ = (uint8_t)(l->len >> 8);
            memcpy(w, l->data, l->len);
            w += l->len;
        }
    }

    as_io_puts("R24.43.7 V6.11 BASELINE BENCHMARK\r");
    as_io_puts("LOWER TIMES ARE FASTER\r");
    as_io_puts("HGR SYNC/COPY INCLUDE APPLE-SIDE COMPLETION\r");
    as_io_flush();

    run_basic_bench(&basic_benches[0], false);
    run_basic_bench(&basic_benches[0], true);
    run_hgr_copy_bench("HGR COPY 4K", 4096u);
    run_hgr_copy_bench("HGR COPY 8K", 8192u);
    run_hgr_sparse_bench();

    as_program_new();
    if (saved) {
        const uint8_t *r = saved;
        for (uint16_t i = 0; i < saved_count; i++) {
            uint16_t n = (uint16_t)r[0] | ((uint16_t)r[1] << 8);
            uint16_t len = (uint16_t)r[2] | ((uint16_t)r[3] << 8);
            r += 4;
            (void)as_program_store(n, r, len);
            r += len;
        }
    }
    free(saved);
    as_runtime_clear();
    as_io_puts("BENCH DONE - PROGRAM RESTORED\r");
    as_io_flush();
}
