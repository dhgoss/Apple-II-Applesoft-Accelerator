#ifndef ACCEL_HGR_H
#define ACCEL_HGR_H
#include <stdint.h>
#include <stdbool.h>
void hgr_init(void);
void hgr_clear(void);
void hgr_clear2(void);
void hgr_set_color(uint8_t c);
uint8_t hgr_color(void);
void hgr_plot(int x,int y);
void hgr_xplot(int x,int y);
void hgr_line(int x0,int y0,int x1,int y1);
void hgr_flush(void);
bool hgr_poke(uint16_t addr,uint8_t value);
bool hgr_peek(uint16_t addr,uint8_t *value);
void hgr_invalidate(void);
#endif
