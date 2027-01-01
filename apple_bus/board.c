#include <stdint.h>
#include <stdbool.h>
#include <a2pico.h>
#include "apple_bus/board.h"
#include "apple_bus/mailbox.h"

/* Embedded 6502 firmware, from firmware/slot_stub.s via incbin.S. */
extern const __attribute__((aligned(4))) uint8_t firmware[];

volatile bool active;
volatile bool reset;
volatile bool app_ready;
volatile uint32_t session_request;
volatile uint8_t session_ack;
volatile uint8_t active_slot;

uint8_t board_current_slot(void) { return active_slot; }

/* C0nX register indexes */
enum {
    REG_DATA    = 0x0,
    REG_STATUS  = 0x1,
    REG_ACKIRQ  = 0x2,
    REG_SESSION = 0x3,
};

static void __time_critical_func(reset_handler)(bool asserted) {
    if (asserted) {
        a2pico_irq(false);
        active = false;
    } else {
        reset = true;
    }
}

void __time_critical_func(board)(void) {
    a2pico_init();
    a2pico_resethandler(&reset_handler);

    while (true) {
        uint32_t pico = a2pico_getaddr();
        uint32_t addr = pico & 0x0FFF;
        uint32_t io   = pico & 0x0F00;  /* IOSTRB or IOSEL */
        uint32_t strb = pico & 0x0800;  /* IOSTRB */
        uint32_t read = pico & RW_BIT;  /* R/W */

        if (read) {
            if (!io) {  /* DEVSEL: C0nX softswitch/register area */
                switch (addr & 0xF) {
                    case REG_DATA:
                        a2pico_putdata(mb_out_pop_core1());
                        break;
                    case REG_STATUS:
                        a2pico_putdata(mb_status_core1() | (app_ready ? 0x20u : 0u));
                        break;
                    case REG_SESSION:
                        __dmb();
                        a2pico_putdata(session_ack);
                        break;
                    default:
                        a2pico_putdata(0);
                        break;
                }
            } else {
                /* Slot ROM ($Cn00-$CnFF) or active expansion ROM ($C800-$CFFE).
                   Remember the physical slot page selected on entry so native
                   BASIC.SYSTEM bridges can return with the correct PR#n. */
                if (!strb && addr >= 0x0100u && addr <= 0x07FFu) {
                    active_slot = (uint8_t)((addr >> 8) & 7u);
                }
                if (!strb || (active && (addr != 0x0FFF))) {
                    a2pico_putdata(firmware[addr]);
                }
            }
        } else {
            uint32_t data = a2pico_getdata();
            if (!io) {  /* DEVSEL: C0nX write */
                switch (addr & 0xF) {
                    case REG_DATA:
                        (void)mb_in_push_core1((uint8_t)data);
                        break;
                    case REG_STATUS:
                    case REG_ACKIRQ:
                        a2pico_irq(false);
                        break;
                    case REG_SESSION:
                        /* R24.8: this request/ack channel intentionally does not
                           use either mailbox ring.  Core 0 performs the reset and
                           publishes $A5 only when the new session is clean. */
                        session_ack = 0;
                        __dmb();
                        session_request++;
                        __dmb();
                        a2pico_irq(false);
                        break;
                    default:
                        break;
                }
            }
        }

        /* Match a2pico demo expansion ROM behavior. */
        if (io && !strb) {
            active = true;
        } else if (addr == 0x0FFF) {
            active = false;
        }
    }
}
