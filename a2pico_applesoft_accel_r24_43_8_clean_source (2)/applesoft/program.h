#ifndef ACCEL_APPLESOFT_PROGRAM_H
#define ACCEL_APPLESOFT_PROGRAM_H
#include <stdint.h>
#include <stdbool.h>

#define AS_MAX_LINES 512u
#define AS_MAX_LINE_BYTES 240u

typedef struct {
    uint16_t number;
    uint16_t len;
    uint8_t data[AS_MAX_LINE_BYTES];
} AsProgramLine;

void as_program_new(void);
bool as_program_store(uint16_t number, const uint8_t *data, uint16_t len);
uint16_t as_program_count(void);
const AsProgramLine *as_program_line(uint16_t index);
int as_program_find(uint16_t number);
int as_program_find_ge(uint16_t number);
void as_program_list(uint16_t first, uint16_t last);
void as_program_delete_range(uint16_t first,uint16_t last);
uint32_t as_program_generation(void);
uint32_t as_program_checksum(void);

#endif
