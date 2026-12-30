/* PS4 DualShock 4 backend of gamepad.h (gamepad_ps4.c). */
#ifndef FGO_GAMEPAD_PS4_H
#define FGO_GAMEPAD_PS4_H
#include "gamepad.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The DualShock 4 of the console's initial user. UNAVAILABLE when the pad library cannot start. */
fgo_status fgo_gamepad_create_ps4(fgo_gamepad **);
/* Pure mapping of the pad's raw state (button bits, 0..255 sticks centred on 128, 0..255 triggers). */
void fgo_gamepad_from_ps4(uint32_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, uint8_t l2, uint8_t r2, fgo_gamepad_state *out);
/* The touch pad at the last poll (fingers 0..2, coordinates in the pad's own resolution, about 1920 x 943). */
typedef struct { uint32_t fingers, click; uint16_t x[2], y[2]; uint8_t id[2]; } fgo_ps4_touch;
int fgo_gamepad_ps4_touch(fgo_ps4_touch *out);
#ifdef __cplusplus
}
#endif
#endif
