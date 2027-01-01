#ifndef ACCEL_LORES_H
#define ACCEL_LORES_H
#include <stdint.h>
#include <stdbool.h>
void lores_init(void);
void lores_clear(void);
void lores_set_color(uint8_t c);
bool lores_poke(uint16_t addr, uint8_t value);
bool lores_peek(uint16_t addr, uint8_t *value);
void lores_prepare_native_call(void);
void lores_finish_native_call(void);
void lores_plot(int x,int y);
void lores_hline(int x1,int x2,int y);
void lores_vline(int y1,int y2,int x);
uint8_t lores_scrn(int x,int y);
void lores_flush(void);
#endif
