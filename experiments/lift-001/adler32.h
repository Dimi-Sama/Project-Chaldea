#ifndef FGOAC_LIFT001_ADLER32_H
#define FGOAC_LIFT001_ADLER32_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Owned Adler-32 update, informed by RVA 0x10BDC70; no original bytes.
 * data must name length readable bytes. Null resets to 1 except that
 * (data == null && length == 1) is outside the supported contract.
 * The initial canonical seed is 1. The short-input branches intentionally
 * retain the observed behavior for noncanonical uint32_t seeds.
 */
uint32_t fgoac_lift001_adler32(uint32_t seed, const uint8_t *data,
                             uint32_t length);

typedef uint32_t fgoac_lift001_outcome;
enum { FGOAC_LIFT001_VALUE = 0, FGOAC_LIFT001_WOULD_FAULT = 1,
       FGOAC_LIFT001_INVALID_RESULT = 2 };
/* Model the confirmed null/length-1 fault without invoking undefined C
 * behavior. Other non-null pointers still require length readable bytes.
 * WOULD_FAULT and INVALID_RESULT leave the result untouched. */
fgoac_lift001_outcome fgoac_lift001_adler32_checked(
    uint32_t seed, const uint8_t *data, uint32_t length, uint32_t *result);

#ifdef __cplusplus
}
#endif
#endif
