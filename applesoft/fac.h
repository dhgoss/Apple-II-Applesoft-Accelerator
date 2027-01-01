#ifndef ACCEL_APPLESOFT_FAC_H
#define ACCEL_APPLESOFT_FAC_H
#include <stdint.h>

/* Applesoft's unpacked floating accumulator at $9D-$A2:
   exponent, four mantissa bytes, separate sign byte. */
void as_fac_from_double(double value, uint8_t fac[6]);
double as_fac_to_double(const uint8_t fac[6]);

#endif
