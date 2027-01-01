#include "applesoft/fac.h"
#include <math.h>
#include <stdint.h>
#include <stdbool.h>

void as_fac_from_double(double value, uint8_t fac[6]) {
    for (unsigned i=0;i<6;i++) fac[i]=0;
    if (value == 0.0 || !isfinite(value)) return;

    bool neg = value < 0.0;
    double a = fabs(value);
    int exp2 = 0;
    double m = frexp(a, &exp2); /* a = m * 2^exp2, .5 <= m < 1 */
    int be = exp2 + 0x80;
    if (be <= 0) return; /* underflow to Applesoft zero */
    if (be >= 0x100) {  /* saturate at largest representable finite value */
        be = 0xFF;
        m = nextafter(1.0, 0.0);
    }

    long double scaled = (long double)m * 4294967296.0L;
    uint64_t q = (uint64_t)llroundl(scaled);
    if (q >= 0x100000000ULL) {
        q >>= 1;
        if (++be >= 0x100) { be=0xFF; q=0xFFFFFFFFULL; }
    }
    if (q < 0x80000000ULL) q = 0x80000000ULL;

    fac[0]=(uint8_t)be;
    fac[1]=(uint8_t)(q>>24);
    fac[2]=(uint8_t)(q>>16);
    fac[3]=(uint8_t)(q>>8);
    fac[4]=(uint8_t)q;
    fac[5]=neg?0xFF:0x00;
}

double as_fac_to_double(const uint8_t fac[6]) {
    if (fac[0] == 0) return 0.0;
    uint32_t q=((uint32_t)fac[1]<<24)|((uint32_t)fac[2]<<16)|((uint32_t)fac[3]<<8)|fac[4];
    double m=(double)q/4294967296.0;
    double v=ldexp(m,(int)fac[0]-0x80);
    return (fac[5]&0x80)?-v:v;
}
