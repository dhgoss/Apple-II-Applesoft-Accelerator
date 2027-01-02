#ifndef ACCEL_BOARD_H
#define ACCEL_BOARD_H

#include <stdbool.h>
#include <stdint.h>

extern volatile bool active;
extern volatile bool reset;
extern volatile bool app_ready;
extern volatile uint32_t session_request;
extern volatile uint8_t session_ack;
extern volatile uint8_t active_slot;

uint8_t board_current_slot(void);
void board(void);

#endif
