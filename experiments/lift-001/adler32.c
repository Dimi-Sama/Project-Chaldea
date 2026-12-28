#include "adler32.h"

fgoac_lift001_outcome fgoac_lift001_adler32_checked(
    uint32_t seed, const uint8_t *data, uint32_t length, uint32_t *result)
{
    if (result == 0) return FGOAC_LIFT001_INVALID_RESULT;
    if (data == 0 && length == 1) return FGOAC_LIFT001_WOULD_FAULT;
    *result = fgoac_lift001_adler32(seed, data, length);
    return FGOAC_LIFT001_VALUE;
}

uint32_t fgoac_lift001_adler32(uint32_t seed, const uint8_t *data,
                             uint32_t length)
{
    const uint32_t base = UINT32_C(65521);
    uint32_t low = seed & UINT32_C(65535);
    uint32_t high = seed >> 16;

    if (length == 1) {
        low += data[0];
        if (low >= base) low -= base;
        high += low;
        if (high >= base) high -= base;
        return (high << 16) | low;
    }
    if (data == 0) return UINT32_C(1);

    if (length < 16) {
        while (length-- != 0) {
            low += *data++;
            high += low;
        }
        if (low >= base) low -= base;
        high %= base;
        return (high << 16) | low;
    }

    while (length != 0) {
        uint32_t count = length > UINT32_C(5552) ? UINT32_C(5552) : length;
        length -= count;
        while (count-- != 0) {
            low += *data++;
            high += low;
        }
        low %= base;
        high %= base;
    }
    return (high << 16) | low;
}
