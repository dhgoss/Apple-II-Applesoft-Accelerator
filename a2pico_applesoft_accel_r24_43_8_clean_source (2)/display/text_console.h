#ifndef ACCEL_TEXT_CONSOLE_H
#define ACCEL_TEXT_CONSOLE_H
#include <stdint.h>
#include <stdbool.h>
void text_console_init(void);
void text_console_clear(void);
void text_console_putc(uint8_t c);
void text_console_puts(const char *s);
void text_console_flush(void);
void text_console_cursor_show(void);
void text_console_cursor_hide(void);
bool text_console_cursor_visible(void);
void text_console_set_mode(uint8_t mode); /* 0 normal,1 inverse,2 flash */
void text_console_set_cursor(uint8_t x,uint8_t y);
void text_console_set_window_top(uint8_t y);
void text_console_set_full_window(uint8_t top);
uint8_t text_console_window_top(void);
uint8_t text_console_x(void);
uint8_t text_console_y(void);
void text_console_spaces(uint8_t n);
bool text_console_poke(uint16_t addr,uint8_t value);
bool text_console_peek(uint16_t addr,uint8_t *value);
void text_console_invalidate(void);
void text_console_adopt_native_screen(void);
void text_console_prepare_native_call(void);
void text_console_finish_native_call(void);
#endif
