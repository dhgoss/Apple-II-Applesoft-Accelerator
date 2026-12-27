#ifndef ACCEL_APPLESOFT_TOKENIZER_H
#define ACCEL_APPLESOFT_TOKENIZER_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

bool as_tokenize(const char *src, uint8_t *dst, size_t cap, uint16_t *out_len);
void as_detokenize(const uint8_t *src, uint16_t len, char *dst, size_t cap);

#endif
