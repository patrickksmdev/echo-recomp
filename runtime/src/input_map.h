#pragma once
/* Remappable controller and keyboard bindings persisted in $NIER_DATA/input_map.ini. */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    INPUT_ACT_A = 0,     /* Switch A (Confirm / Right on Switch) */
    INPUT_ACT_B,         /* Switch B (Cancel / Bottom on Switch) */
    INPUT_ACT_X,         /* Switch X (Top) */
    INPUT_ACT_Y,         /* Switch Y (Left) */
    INPUT_ACT_L,         /* L / LB / L1 */
    INPUT_ACT_R,         /* R / RB / R1 */
    INPUT_ACT_ZL,        /* ZL / LT / L2 */
    INPUT_ACT_ZR,        /* ZR / RT / R2 */
    INPUT_ACT_L3,        /* Left stick click */
    INPUT_ACT_R3,        /* Right stick click */
    INPUT_ACT_PLUS,      /* Plus / Start / Menu */
    INPUT_ACT_MINUS,     /* Minus / Back / View */
    INPUT_ACT_DPAD_UP,
    INPUT_ACT_DPAD_DOWN,
    INPUT_ACT_DPAD_LEFT,
    INPUT_ACT_DPAD_RIGHT,
    INPUT_ACT_MOVE_UP,   /* Left stick Up (keyboard) */
    INPUT_ACT_MOVE_DOWN, /* Left stick Down (keyboard) */
    INPUT_ACT_MOVE_LEFT, /* Left stick Left (keyboard) */
    INPUT_ACT_MOVE_RIGHT,/* Left stick Right (keyboard) */
    INPUT_ACT_COUNT
} InputAction;

/* Special pad binding values for analog triggers (stored in pad_btn[]). */
#define INPUT_PAD_UNBOUND (-1)
#define INPUT_PAD_LT      (-2)
#define INPUT_PAD_RT      (-3)

void input_map_load_once(void);
void input_map_save(void);
void input_map_reset_defaults(void);

const char *input_map_action_id(InputAction act);
const char *input_map_action_label(InputAction act);

/* Gamepad binding (SDL_GameControllerButton, INPUT_PAD_LT, INPUT_PAD_RT, or INPUT_PAD_UNBOUND). */
int input_map_get_pad(InputAction act);
void input_map_set_pad(InputAction act, int pad_code);
const char *input_map_pad_name(int pad_code);
const char *input_map_pad_name_for_style(int pad_code, int pad_style);
bool input_map_face_buttons_default(void);

/* Keyboard binding (SDL_Scancode, or 0 for unbound). */
int input_map_get_key(InputAction act);
void input_map_set_key(InputAction act, int scancode);
const char *input_map_key_name(int scancode);

#ifdef __cplusplus
}
#endif
