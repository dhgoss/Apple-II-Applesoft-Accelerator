#include "apple_bus/mailbox.h"
#include "pico/stdlib.h"
#include "hardware/sync.h"

volatile uint16_t mb_out_head;
volatile uint16_t mb_out_tail;
volatile uint16_t mb_in_head;
volatile uint16_t mb_in_tail;

uint8_t mb_out_buf[MB_OUT_SIZE];
uint8_t mb_in_buf[MB_IN_SIZE];

#define MB_KEY_SIZE 128u
static uint8_t mb_key_buf[MB_KEY_SIZE];
static uint16_t mb_key_head;
static uint16_t mb_key_tail;

static inline bool key_fifo_empty(void) { return mb_key_head == mb_key_tail; }
static inline bool key_fifo_full(void) { return (uint16_t)(mb_key_head - mb_key_tail) >= (MB_KEY_SIZE - 1u); }

static void key_fifo_push(uint8_t v) {
    /* Only 7-bit keyboard/session bytes belong here.  128 entries is far more
       than a human can type during one synchronous Apple transaction.  If it
       ever does fill, keep the newest input rather than deadlocking protocol
       traffic behind a full keyboard FIFO. */
    if (key_fifo_full()) mb_key_tail++;
    mb_key_buf[mb_key_head & (MB_KEY_SIZE - 1u)] = (uint8_t)(v & 0x7Fu);
    mb_key_head++;
}

static uint8_t wait_reply_tag(uint8_t tag) {
    uint8_t b;
    for (;;) {
        while (!mb_in_get(&b)) tight_loop_contents();
        if (b == tag) return b;
        if (b < 0x80u) key_fifo_push(b);
        /* Other high-bit bytes are stale/foreign protocol tags.  They cannot
           be Apple keyboard data, so ignore them while waiting for our tag. */
    }
}

bool mb_key_get(uint8_t *v) {
    if (!key_fifo_empty()) {
        *v = mb_key_buf[mb_key_tail & (MB_KEY_SIZE - 1u)];
        mb_key_tail++;
        return true;
    }
    uint8_t b;
    while (mb_in_get(&b)) {
        if (b < 0x80u) { *v = b; return true; }
        /* No synchronous protocol is active while callers use mb_key_get().
           A high-bit byte here is therefore a stale reply tag, never a key. */
    }
    return false;
}

bool mb_key_peek(uint8_t *v) {
    if (!key_fifo_empty()) {
        *v = mb_key_buf[mb_key_tail & (MB_KEY_SIZE - 1u)];
        return true;
    }
    uint8_t b;
    while (mb_in_get(&b)) {
        if (b < 0x80u) {
            key_fifo_push(b);
            *v = b;
            return true;
        }
    }
    return false;
}

void mb_init(void) {
    uint32_t save = save_and_disable_interrupts();
    mb_out_head = mb_out_tail = 0;
    mb_in_head = mb_in_tail = 0;
    mb_key_head = mb_key_tail = 0;
    restore_interrupts(save);
}

bool mb_in_get(uint8_t *v) {
    if (mb_in_head == mb_in_tail) return false;
    __dmb();
    *v = mb_in_buf[mb_in_tail & (MB_IN_SIZE - 1u)];
    __dmb();
    mb_in_tail++;
    return true;
}


bool mb_in_peek(uint8_t *v) {
    if (mb_in_head == mb_in_tail) return false;
    __dmb();
    *v = mb_in_buf[mb_in_tail & (MB_IN_SIZE - 1u)];
    return true;
}

static void wait_out_space(uint16_t len) {
    while (mb_out_space() < len) {
        tight_loop_contents();
    }
}

/*
 * Commit rule: data are copied first, then mb_out_head is advanced once.
 * The Apple side never sees a partial command become available.
 */
bool mb_out_emit_packet(const uint8_t *data, uint16_t len) {
    if (len >= MB_OUT_SIZE) return false;
    wait_out_space(len);

    uint16_t h = mb_out_head;
    for (uint16_t i = 0; i < len; i++) {
        mb_out_buf[(h + i) & (MB_OUT_SIZE - 1u)] = data[i];
    }

    __dmb();
    mb_out_head = (uint16_t)(h + len);
    return true;
}

void mb_out_emit_byte(uint8_t b) {
    mb_out_emit_packet(&b, 1);
}

void mb_out_emit_mem_write(uint16_t addr, const uint8_t *data, uint8_t count) {
    if (count == 0) return;
    uint8_t packet[4 + 255];
    packet[0] = OP_MEM_WRITE;
    packet[1] = (uint8_t)(addr & 0xFF);
    packet[2] = (uint8_t)(addr >> 8);
    packet[3] = count;
    memcpy(&packet[4], data, count);
    mb_out_emit_packet(packet, (uint16_t)(4u + count));
}

void mb_out_emit_mem_fill(uint16_t addr, uint8_t count, uint8_t value) {
    if (count == 0) return;
    uint8_t packet[5];
    packet[0] = OP_MEM_FILL;
    packet[1] = (uint8_t)(addr & 0xFF);
    packet[2] = (uint8_t)(addr >> 8);
    packet[3] = count;
    packet[4] = value;
    mb_out_emit_packet(packet, sizeof(packet));
}

void mb_out_emit_mem_fill_pages(uint16_t addr, uint8_t pages, uint8_t value) {
    if (pages == 0) return;
    uint8_t packet[5];
    packet[0] = OP_MEM_FILL_PAGES;
    packet[1] = (uint8_t)(addr & 0xFF);
    packet[2] = (uint8_t)(addr >> 8);
    packet[3] = pages;
    packet[4] = value;
    mb_out_emit_packet(packet, sizeof(packet));
}

void mb_out_emit_exit_native(void) {
    uint8_t op = OP_EXIT_NATIVE;
    mb_out_emit_packet(&op, 1);
}

/* The R24.43.4 slot ROM releases C800 from page-1 RAM, then
   jumps indirectly through this page-2 vector. Publish both the vector
   write and exit opcode atomically; the target need not return. */
void mb_out_emit_exit_to(uint16_t target) {
    const uint8_t p[] = { OP_MEM_WRITE, 0xE0, 0x02, 2,
                          (uint8_t)target, (uint8_t)(target >> 8), OP_EXIT_MONITOR };
    mb_out_emit_packet(p, sizeof p);
}

void mb_out_emit_exit_monitor(void) {
    mb_out_emit_exit_to(0xFF69u);
}

uint8_t mb_out_mem_read(uint16_t addr) {
    uint8_t p[3] = { OP_MEM_READ, (uint8_t)addr, (uint8_t)(addr >> 8) };
    mb_out_emit_packet(p, sizeof p);
    uint8_t b;
    (void)wait_reply_tag(0xFFu);
    while (!mb_in_get(&b)) tight_loop_contents();
    return b;
}

bool mb_out_mem_read_block(uint16_t addr, uint8_t *dst, uint8_t count) {
    if (!count) return true;
    uint8_t p[4] = { OP_MEM_READ_BLOCK, (uint8_t)addr, (uint8_t)(addr >> 8), count };
    mb_out_emit_packet(p, sizeof p);

    /* Keyboard input is 7-bit, so the high-bit tag is unambiguous while
       waiting for the start of this synchronous response.  Once the tag has
       arrived, the next exactly 'count' bytes are raw Apple memory and may
       have any value. */
    uint8_t b;
    (void)wait_reply_tag(MEM_READ_BLOCK_TAG);

    for (uint16_t i = 0; i < count; ++i) {
        while (!mb_in_get(&dst[i])) tight_loop_contents();
    }
    return true;
}

void mb_out_call(uint16_t addr) {
    uint8_t p[3] = { OP_CALL, (uint8_t)addr, (uint8_t)(addr >> 8) };
    mb_out_emit_packet(p, sizeof p);
    (void)wait_reply_tag(0xFEu);
}


bool mb_out_mli(uint8_t command, uint16_t param_addr, uint8_t *error_code) {
    uint8_t p[4] = { OP_MLI, command, (uint8_t)param_addr, (uint8_t)(param_addr >> 8) };
    mb_out_emit_packet(p, sizeof p);

    /* Keyboard traffic is 7-bit.  The high-bit response tag cannot be a key. */
    uint8_t b;
    (void)wait_reply_tag(MLI_REPLY_TAG);

    uint8_t failed;
    while (!mb_in_get(&failed)) tight_loop_contents();
    while (!mb_in_get(&b)) tight_loop_contents();
    if (error_code) *error_code = b;
    return failed == 0;
}

bool mb_out_io_select(uint8_t which, uint8_t slot, uint8_t *effective_slot) {
    uint8_t p[3] = { OP_IO_SELECT, which, slot };
    mb_out_emit_packet(p, sizeof p);

    /* Keyboard traffic is 7-bit, so the high-bit tag is unambiguous. */
    uint8_t b;
    (void)wait_reply_tag(IO_SELECT_TAG);
    while (!mb_in_get(&b)) tight_loop_contents();
    if (effective_slot) *effective_slot = b;
    return true;
}

void mb_out_io_write(uint8_t slot, const uint8_t *data, uint8_t count) {
    if (!count) return;
    uint8_t packet[3 + 255];
    packet[0] = OP_IO_WRITE;
    packet[1] = slot;
    packet[2] = count;
    memcpy(&packet[3], data, count);
    mb_out_emit_packet(packet, (uint16_t)(3u + count));
}

uint8_t mb_out_io_read(uint8_t slot) {
    uint8_t p[2] = { OP_IO_READ, slot };
    mb_out_emit_packet(p, sizeof p);
    uint8_t b;
    (void)wait_reply_tag(IO_READ_TAG);
    while (!mb_in_get(&b)) tight_loop_contents();
    return (uint8_t)(b & 0x7Fu);  /* Applesoft GET/INPUT consume low ASCII. */
}



uint8_t mb_out_pdl(uint8_t paddle) {
    uint8_t p[2] = { OP_PDL, paddle };
    mb_out_emit_packet(p, sizeof p);
    uint8_t b;
    (void)wait_reply_tag(PDL_REPLY_TAG);
    while (!mb_in_get(&b)) tight_loop_contents();
    return b;
}

bool mb_out_usr(const uint8_t fac_in[6], uint8_t fac_out[6]) {
    uint8_t p[7];
    p[0] = OP_USR;
    memcpy(&p[1], fac_in, 6);
    mb_out_emit_packet(p, sizeof p);
    uint8_t b;
    (void)wait_reply_tag(USR_REPLY_TAG);
    while (!mb_in_get(&b)) tight_loop_contents();
    bool ok = (b == 0);
    for (unsigned i = 0; i < 6; ++i) {
        while (!mb_in_get(&fac_out[i])) tight_loop_contents();
    }
    return ok;
}

bool mb_out_amp(uint16_t line_number, const uint8_t *tail, uint8_t count) {
    uint8_t p[5 + 240];
    if (count > 240u) return false;
    p[0] = OP_AMP;
    p[1] = (uint8_t)line_number;
    p[2] = (uint8_t)(line_number >> 8);
    p[3] = count;
    if (count) memcpy(&p[4], tail, count);
    mb_out_emit_packet(p, (uint16_t)(4u + count));
    uint8_t b;
    (void)wait_reply_tag(AMP_REPLY_TAG);
    while (!mb_in_get(&b)) tight_loop_contents();
    return b == 0;
}
