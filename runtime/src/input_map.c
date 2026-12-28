#include "input_map.h"
#include "pad_style.h"

#include <SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *id;
    const char *label;
    int default_pad;
    int default_key;
} ActionDef;

static const ActionDef kDefs[INPUT_ACT_COUNT] = {
    {"a",          "A (Confirm)",       SDL_CONTROLLER_BUTTON_B,             SDL_SCANCODE_Z},
    {"b",          "B (Cancel)",        SDL_CONTROLLER_BUTTON_A,             SDL_SCANCODE_X},
    {"x",          "X",                 SDL_CONTROLLER_BUTTON_Y,             SDL_SCANCODE_C},
    {"y",          "Y",                 SDL_CONTROLLER_BUTTON_X,             SDL_SCANCODE_V},
    {"l",          "L / LB / L1",       SDL_CONTROLLER_BUTTON_LEFTSHOULDER,  SDL_SCANCODE_Q},
    {"r",          "R / RB / R1",       SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_SCANCODE_E},
    {"zl",         "ZL / LT / L2",      INPUT_PAD_LT,                        SDL_SCANCODE_1},
    {"zr",         "ZR / RT / R2",      INPUT_PAD_RT,                        SDL_SCANCODE_3},
    {"l3",         "L3 (Stick Click)",  SDL_CONTROLLER_BUTTON_LEFTSTICK,     0},
    {"r3",         "R3 (Stick Click)",  SDL_CONTROLLER_BUTTON_RIGHTSTICK,    0},
    {"plus",       "Plus / Start",      SDL_CONTROLLER_BUTTON_START,         SDL_SCANCODE_TAB},
    {"minus",      "Minus / Select",    SDL_CONTROLLER_BUTTON_BACK,          SDL_SCANCODE_M},
    {"dpad_up",    "D-Pad Up",          SDL_CONTROLLER_BUTTON_DPAD_UP,       SDL_SCANCODE_UP},
    {"dpad_down",  "D-Pad Down",        SDL_CONTROLLER_BUTTON_DPAD_DOWN,     SDL_SCANCODE_DOWN},
    {"dpad_left",  "D-Pad Left",        SDL_CONTROLLER_BUTTON_DPAD_LEFT,     SDL_SCANCODE_LEFT},
    {"dpad_right", "D-Pad Right",       SDL_CONTROLLER_BUTTON_DPAD_RIGHT,    SDL_SCANCODE_RIGHT},
    {"move_up",    "Move Up (Key)",     INPUT_PAD_UNBOUND,                   SDL_SCANCODE_W},
    {"move_down",  "Move Down (Key)",   INPUT_PAD_UNBOUND,                   SDL_SCANCODE_S},
    {"move_left",  "Move Left (Key)",   INPUT_PAD_UNBOUND,                   SDL_SCANCODE_A},
    {"move_right", "Move Right (Key)",  INPUT_PAD_UNBOUND,                   SDL_SCANCODE_D},
};

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_loaded = 0;
static int g_pad_map[INPUT_ACT_COUNT];
static int g_key_map[INPUT_ACT_COUNT];

static void get_ini_path(char *out, size_t cap) {
    const char *nd = getenv("NIER_DATA");
    if (nd && nd[0]) {
        snprintf(out, cap, "%s/input_map.ini", nd);
        return;
    }
#ifdef _WIN32
    const char *la = getenv("LOCALAPPDATA");
    if (la && la[0]) {
        snprintf(out, cap, "%s\\echo-recomp\\input_map.ini", la);
        return;
    }
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0]) {
        snprintf(out, cap, "%s/echo-recomp/input_map.ini", xdg);
        return;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, cap, "%s/.local/share/echo-recomp/input_map.ini", home);
        return;
    }
#endif
    snprintf(out, cap, "input_map.ini");
}

static void reset_defaults_locked(void) {
    for (int i = 0; i < INPUT_ACT_COUNT; i++) {
        __atomic_store_n(&g_pad_map[i], kDefs[i].default_pad, __ATOMIC_RELAXED);
        __atomic_store_n(&g_key_map[i], kDefs[i].default_key, __ATOMIC_RELAXED);
    }
}

void input_map_load_once(void) {
    if (__atomic_load_n(&g_loaded, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&g_mu);
    if (!g_loaded) {
        reset_defaults_locked();
        char path[1024];
        get_ini_path(path, sizeof path);
        FILE *f = fopen(path, "rb");
        if (f) {
            char line[256];
            while (fgets(line, sizeof line, f)) {
                char *eq = strchr(line, '=');
                if (!eq || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
                *eq = '\0';
                char *k = line;
                while (*k == ' ' || *k == '\t') k++;
                char *ke = eq;
                while (ke > k && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = '\0';
                int val = atoi(eq + 1);
                for (int i = 0; i < INPUT_ACT_COUNT; i++) {
                    char kp[48], kk[48];
                    snprintf(kp, sizeof kp, "%s_pad", kDefs[i].id);
                    snprintf(kk, sizeof kk, "%s_key", kDefs[i].id);
                    if (strcmp(k, kp) == 0 && val >= INPUT_PAD_RT && val < SDL_CONTROLLER_BUTTON_MAX) {
                        __atomic_store_n(&g_pad_map[i], val, __ATOMIC_RELAXED);
                    } else if (strcmp(k, kk) == 0 && val >= 0 && val < SDL_NUM_SCANCODES) {
                        __atomic_store_n(&g_key_map[i], val, __ATOMIC_RELAXED);
                    }
                }
            }
            fclose(f);
        }
        __atomic_store_n(&g_loaded, 1, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&g_mu);
}

void input_map_save(void) {
    input_map_load_once();
    char path[1024], tmp[1040];
    get_ini_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    fprintf(f, "# echo-recomp input bindings\n");
    for (int i = 0; i < INPUT_ACT_COUNT; i++) {
        fprintf(f, "%s_pad=%d\n", kDefs[i].id, __atomic_load_n(&g_pad_map[i], __ATOMIC_RELAXED));
        fprintf(f, "%s_key=%d\n", kDefs[i].id, __atomic_load_n(&g_key_map[i], __ATOMIC_RELAXED));
    }
    fclose(f);
    if (rename(tmp, path) != 0) {
        remove(path);
        rename(tmp, path);
    }
}

void input_map_reset_defaults(void) {
    input_map_load_once();
    pthread_mutex_lock(&g_mu);
    reset_defaults_locked();
    pthread_mutex_unlock(&g_mu);
    input_map_save();
}

const char *input_map_action_id(InputAction act) {
    return (act >= 0 && act < INPUT_ACT_COUNT) ? kDefs[act].id : "";
}

const char *input_map_action_label(InputAction act) {
    return (act >= 0 && act < INPUT_ACT_COUNT) ? kDefs[act].label : "";
}

int input_map_get_pad(InputAction act) {
    input_map_load_once();
    return (act >= 0 && act < INPUT_ACT_COUNT) ? __atomic_load_n(&g_pad_map[act], __ATOMIC_RELAXED) : INPUT_PAD_UNBOUND;
}

void input_map_set_pad(InputAction act, int pad_code) {
    input_map_load_once();
    if (act >= 0 && act < INPUT_ACT_COUNT) {
        __atomic_store_n(&g_pad_map[act], pad_code, __ATOMIC_RELAXED);
        input_map_save();
    }
}

const char *input_map_pad_name_for_style(int pad_code, int pad_style) {
    if (pad_code == INPUT_PAD_UNBOUND) return "None";
    if (pad_code == INPUT_PAD_LT) {
        if (pad_style == PAD_STYLE_NINTENDO) return "ZL";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "L2";
        return "LT";
    }
    if (pad_code == INPUT_PAD_RT) {
        if (pad_style == PAD_STYLE_NINTENDO) return "ZR";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "R2";
        return "RT";
    }
    switch (pad_code) {
    case SDL_CONTROLLER_BUTTON_A:
        if (pad_style == PAD_STYLE_NINTENDO) return "B";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "Cross";
        return "A";
    case SDL_CONTROLLER_BUTTON_B:
        if (pad_style == PAD_STYLE_NINTENDO) return "A";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "Circle";
        return "B";
    case SDL_CONTROLLER_BUTTON_X:
        if (pad_style == PAD_STYLE_NINTENDO) return "Y";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "Square";
        return "X";
    case SDL_CONTROLLER_BUTTON_Y:
        if (pad_style == PAD_STYLE_NINTENDO) return "X";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "Triangle";
        return "Y";
    case SDL_CONTROLLER_BUTTON_BACK:
        if (pad_style == PAD_STYLE_NINTENDO) return "Minus (-)";
        if (pad_style == PAD_STYLE_PS5) return "Create";
        if (pad_style == PAD_STYLE_PS4) return "Share";
        return "View";
    case SDL_CONTROLLER_BUTTON_GUIDE:
        if (pad_style == PAD_STYLE_NINTENDO) return "Home";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "PS";
        return "Guide";
    case SDL_CONTROLLER_BUTTON_START:
        if (pad_style == PAD_STYLE_NINTENDO) return "Plus (+)";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "Options";
        return "Menu";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK:
        return (pad_style == PAD_STYLE_XBOX) ? "LS" : "L3";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK:
        return (pad_style == PAD_STYLE_XBOX) ? "RS" : "R3";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
        if (pad_style == PAD_STYLE_NINTENDO) return "L";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "L1";
        return "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
        if (pad_style == PAD_STYLE_NINTENDO) return "R";
        if (pad_style == PAD_STYLE_PS5 || pad_style == PAD_STYLE_PS4) return "R1";
        return "RB";
    case SDL_CONTROLLER_BUTTON_DPAD_UP:       return "D-Pad Up";
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:     return "D-Pad Down";
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:     return "D-Pad Left";
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:    return "D-Pad Right";
    case SDL_CONTROLLER_BUTTON_TOUCHPAD:      return "Touchpad";
    default: {
        const char *s = SDL_GameControllerGetStringForButton((SDL_GameControllerButton)pad_code);
        return (s && s[0]) ? s : "?";
    }
    }
}

const char *input_map_pad_name(int pad_code) {
    return input_map_pad_name_for_style(pad_code, PAD_STYLE_XBOX);
}

bool input_map_face_buttons_default(void) {
    input_map_load_once();
    return __atomic_load_n(&g_pad_map[INPUT_ACT_A], __ATOMIC_RELAXED) == kDefs[INPUT_ACT_A].default_pad &&
           __atomic_load_n(&g_pad_map[INPUT_ACT_B], __ATOMIC_RELAXED) == kDefs[INPUT_ACT_B].default_pad &&
           __atomic_load_n(&g_pad_map[INPUT_ACT_X], __ATOMIC_RELAXED) == kDefs[INPUT_ACT_X].default_pad &&
           __atomic_load_n(&g_pad_map[INPUT_ACT_Y], __ATOMIC_RELAXED) == kDefs[INPUT_ACT_Y].default_pad;
}

int input_map_get_key(InputAction act) {
    input_map_load_once();
    return (act >= 0 && act < INPUT_ACT_COUNT) ? __atomic_load_n(&g_key_map[act], __ATOMIC_RELAXED) : 0;
}

void input_map_set_key(InputAction act, int scancode) {
    input_map_load_once();
    if (act >= 0 && act < INPUT_ACT_COUNT) {
        __atomic_store_n(&g_key_map[act], scancode, __ATOMIC_RELAXED);
        input_map_save();
    }
}

const char *input_map_key_name(int scancode) {
    if (scancode <= 0 || scancode >= SDL_NUM_SCANCODES) return "None";
    const char *n = SDL_GetScancodeName((SDL_Scancode)scancode);
    return (n && n[0]) ? n : "?";
}
