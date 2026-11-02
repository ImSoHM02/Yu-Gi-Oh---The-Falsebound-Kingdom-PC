/*
 * Input of the PC port: settings-driven bindings of the pad on port 0 and scripted input. See port_input.h and
 * docs/input.md.
 *
 * Aurora's PAD layer (lib/dolphin/pad) turns SDL gamepad and keyboard events into the PADStatus that PADRead
 * returns; the game's HSD_PadRenewStatus reads that, as the console's read of the controller port. This file
 * only configures that layer:
 *   - the keyboard source needs bindings and has none by default (every key is PAD_KEY_INVALID): the bindings of the
 *     settings (input.key.*, default layout in input.md) are applied to port 0;
 *   - a gamepad keeps Aurora's mapping for its type unless a setting (input.pad.*) overrides an input; the deadzones come
 *     from the settings as well, on every port: input.deadzone_gc* for a GameCube controller (SDL_GAMEPAD_TYPE_GAMECUBE, an
 *     adapter, or the Switch Online GameCube controller 057E:2073), input.deadzone* for any other pad;
 *   - PADSetVirtualStatus injects a status below PADRead (Aurora's own test hook), which the scripted input uses.
 * The menu rebinds by writing the settings; port_input_begin_frame applies a change at the next frame. Aurora's own
 * keyboard_bindings.dat is not used (the settings file is the one store).
 */
#include "port_input.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <dolphin/pad.h>

#include "port_mouse.h"
#include "port_net_game.h"
#include "port_settings.h"

#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define strtok_s strtok_r /* the MSVC strtok_s has strtok_r's arguments */
#endif

/*
 * The game reads the pads through HSD_PadRenewStatus (controller.c), which calls PADRead; CMakeLists.txt compiles that
 * file with PADRead redirected here. Enter is START, and Alt+Enter toggles fullscreen (port_display.c), so while Alt is held the
 * keyboard's START is not passed on: the toggle must not also press START in the game. Everything else is Aurora's PADRead.
 */
static int virtual_active;     /* a virtual status is currently installed on port 0 */
static PADStatus virtual_status; /* ... and that status (the script's or autoplay's values, before Aurora's PAD layer) */

/*
 * The stick clamp (input.md, "The stick clamp"; release checklist D7). The game clamps the sticks with the SDK's PADClamp
 * (pad.c game_pad_adjust_sticks, through port_PADClamp_one). Aurora's PADClamp rescales a stick by max / (127 - min) first, which
 * suits a real controller (modern sticks reach 127, a GameCube stick about 100) but makes a recorded or scripted input come out
 * one unit off on some diagonals. So a stick pair that came from the injected status alone takes the SDK's exact clamp: the read
 * notes, for port 0, which pairs equal the installed virtual status (no device and no mouse added anything), and the first clamp
 * after the read (port 0: game_pad_adjust_sticks clamps the four ports in order right after HSD_PadRenewStatus) takes the note.
 * --scripted-clamp aurora keeps Aurora's clamp for injected input too (tapes recorded before 2026-10-31).
 */
static int scripted_clamp_sdk = 1;
static int clamp_note_pending;
static int clamp_note_bits;

void port_input_set_scripted_clamp(int sdk)
{
    scripted_clamp_sdk = sdk != 0;
}

int port_input_scripted_clamp(void)
{
    return scripted_clamp_sdk;
}

int port_input_take_sdk_clamp(void)
{
    int bits = clamp_note_pending ? clamp_note_bits : 0;

    clamp_note_pending = 0;
    clamp_note_bits = 0;
    return bits;
}

static void note_clamp_source(const PADStatus* st)
{
    clamp_note_bits = 0;
    if (scripted_clamp_sdk && virtual_active && st->err == PAD_ERR_NONE) {
        if (st->stickX == virtual_status.stickX && st->stickY == virtual_status.stickY) {
            clamp_note_bits |= PORT_SDK_CLAMP_MAIN;
        }
        if (st->substickX == virtual_status.substickX && st->substickY == virtual_status.substickY) {
            clamp_note_bits |= PORT_SDK_CLAMP_C;
        }
    }
    clamp_note_pending = 1;
}

u32 port_PADRead(PADStatus* status)
{
    u32 r = PADRead(status);

    if ((SDL_GetModState() & SDL_KMOD_ALT) != 0) {
        int i;

        for (i = 0; i < 4; i++) {
            status[i].button &= (u16)~PAD_BUTTON_START;
        }
    }
    if (status[0].err == PAD_ERR_NONE) {
        /* The mouse, as one more source for port 0: clicks as buttons, the wheel and a middle drag as triggers and the C stick
         * (port_mouse.h). It is added after the read because it is made once per game tick, not by Aurora's PAD layer. */
        port_mouse_pad_overlay(&status[0].button, &status[0].stickX, &status[0].stickY, &status[0].substickX, &status[0].substickY,
                               &status[0].triggerLeft, &status[0].triggerRight);
    }
    note_clamp_source(&status[0]);
    /* Online versus: in lockstep the game reads the host's pad on port 0 and the guest's on port 1, both a few ticks late, on both
     * PCs; this PC's own read above is sent for a later tick (port_net_game.h, docs/netcore.md). No change outside a session. */
    r = port_net_game_pad_read(status, r, &clamp_note_bits);
    return r;
}

/* ---- the bindings as settings ----------------------------------------------------------------------------- */

/* Default keyboard layout (port 0). The game never reads L and R as analog values from a keyboard: Aurora turns a pressed L or R
 * into a full analog press (180).
 *   A / B / X / Y         Space / Left Shift / F / R
 *   Z / L / R             Tab / Q / E
 *   START                 Enter
 *   D-pad                 arrow keys
 *   main stick            W A S D
 *   C-stick               I J K L                                                                                  */
typedef struct SlotDef {
    PortInputSlot pub;
    const char* default_key;
    unsigned pad_button; /* PADButton, or 0 */
    unsigned pad_axis_plus; /* for stick directions: the PADAxis */
} SlotDef;

#define BTN(id, label, keydef, button) \
    { { id, label, PORT_SLOT_BUTTON, "input.key." id, "input.pad." id }, keydef, button, 0 }
#define DPAD(id, label, keydef, button) \
    { { id, label, PORT_SLOT_DPAD, "input.key." id, "input.pad." id }, keydef, button, 0 }
#define MAINST(id, label, keydef, axis) \
    { { id, label, PORT_SLOT_MAIN_STICK, "input.key." id, "input.pad." id }, keydef, 0, axis }
#define CST(id, label, keydef, axis) \
    { { id, label, PORT_SLOT_C_STICK, "input.key." id, "input.pad." id }, keydef, 0, axis }

static const SlotDef k_slots[PORT_INPUT_SLOT_COUNT] = {
    BTN("a", "A", "Space", PAD_BUTTON_A),
    BTN("b", "B", "Left Shift", PAD_BUTTON_B),
    BTN("x", "X", "F", PAD_BUTTON_X),
    BTN("y", "Y", "R", PAD_BUTTON_Y),
    BTN("z", "Z", "Tab", PAD_TRIGGER_Z),
    BTN("l", "L", "Q", PAD_TRIGGER_L),
    BTN("r", "R", "E", PAD_TRIGGER_R),
    BTN("start", "START", "Return", PAD_BUTTON_START),
    DPAD("dpad_up", "D-pad up", "Up", PAD_BUTTON_UP),
    DPAD("dpad_down", "D-pad down", "Down", PAD_BUTTON_DOWN),
    DPAD("dpad_left", "D-pad left", "Left", PAD_BUTTON_LEFT),
    DPAD("dpad_right", "D-pad right", "Right", PAD_BUTTON_RIGHT),
    MAINST("lstick_up", "Main stick up", "W", PAD_AXIS_LEFT_Y_POS),
    MAINST("lstick_down", "Main stick down", "S", PAD_AXIS_LEFT_Y_NEG),
    MAINST("lstick_left", "Main stick left", "A", PAD_AXIS_LEFT_X_NEG),
    MAINST("lstick_right", "Main stick right", "D", PAD_AXIS_LEFT_X_POS),
    CST("cstick_up", "C-stick up", "I", PAD_AXIS_RIGHT_Y_POS),
    CST("cstick_down", "C-stick down", "K", PAD_AXIS_RIGHT_Y_NEG),
    CST("cstick_left", "C-stick left", "J", PAD_AXIS_RIGHT_X_NEG),
    CST("cstick_right", "C-stick right", "L", PAD_AXIS_RIGHT_X_POS),
};

/* 20 keyboard + 20 gamepad definitions, built at start-up from the table above (PortSettingDef is a plain struct kept alive by
 * the store, so these live in static storage). */
static PortSettingDef g_key_defs[PORT_INPUT_SLOT_COUNT];
static PortSettingDef g_pad_defs[PORT_INPUT_SLOT_COUNT];
static char g_key_help[PORT_INPUT_SLOT_COUNT][96];
static char g_pad_help[PORT_INPUT_SLOT_COUNT][96];
static char g_label_key[PORT_INPUT_SLOT_COUNT][40];
static char g_label_pad[PORT_INPUT_SLOT_COUNT][40];

static const PortSettingDef k_dead_defs[] = {
    { "input.deadzone", PORT_SETTING_FLOAT, "Gamepad", "Main stick deadzone", 0, 0.2441f, NULL, 0, 0, 0.0f, 0.6f, NULL,
      "how far the main stick must move before the game sees it (a fraction of full travel); 0.24 is Aurora's own default" },
    { "input.deadzone_c", PORT_SETTING_FLOAT, "Gamepad", "C-stick deadzone", 0, 0.2441f, NULL, 0, 0, 0.0f, 0.6f, NULL,
      "the same for the C-stick" },
    /* A GameCube controller through an adapter (SDL_GAMEPAD_TYPE_GAMECUBE): SDL calibrates its stick (about +-100 raw) onto the full
     * axis, so 0.15 is a raw 15, the console's own dead zone (PADClamp takes 15 off each axis). input.md "A GameCube controller". */
    { "input.deadzone_gc", PORT_SETTING_FLOAT, "Gamepad", "GameCube main stick deadzone", 0, 0.15f, NULL, 0, 0, 0.0f, 0.6f, NULL,
      "the main stick deadzone for a GameCube controller through an adapter; 0.15 is the console's own" },
    { "input.deadzone_gc_c", PORT_SETTING_FLOAT, "Gamepad", "GameCube C-stick deadzone", 0, 0.15f, NULL, 0, 0, 0.0f, 0.6f, NULL,
      "the same for the GameCube controller's C-stick" },
};

void port_input_define_settings(void)
{
    int i;

    for (i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
        const SlotDef* s = &k_slots[i];

        snprintf(g_label_key[i], sizeof(g_label_key[i]), "Keyboard: %s", s->pub.label);
        snprintf(g_label_pad[i], sizeof(g_label_pad[i]), "Gamepad: %s", s->pub.label);
        snprintf(g_key_help[i], sizeof(g_key_help[i]), "SDL key name (Space, Left Shift, ...), Mouse1..Mouse5 or empty for none");
        snprintf(g_pad_help[i], sizeof(g_pad_help[i]), "SDL gamepad button, or axis with a sign (lefty-); empty = the controller's default");
        g_key_defs[i] = (PortSettingDef){ s->pub.key_setting, PORT_SETTING_STRING, "Keyboard", g_label_key[i], 0, 0, s->default_key, 0, 0, 0, 0, NULL, g_key_help[i], 0 };
        g_pad_defs[i] = (PortSettingDef){ s->pub.pad_setting, PORT_SETTING_STRING, "Gamepad", g_label_pad[i], 0, 0, "", 0, 0, 0, 0, NULL, g_pad_help[i], 0 };
        port_settings_define(&g_key_defs[i]);
        port_settings_define(&g_pad_defs[i]);
    }
    for (i = 0; i < (int)(sizeof(k_dead_defs) / sizeof(k_dead_defs[0])); i++) {
        port_settings_define(&k_dead_defs[i]);
    }
}

const PortInputSlot* port_input_slot(int index)
{
    return index >= 0 && index < PORT_INPUT_SLOT_COUNT ? &k_slots[index].pub : NULL;
}

/* ---- names <-> Aurora's numbers --------------------------------------------------------------------------- */

#define MOUSE_PREFIX "Mouse"

/* "Space" -> scancode, "Mouse2" -> -(2 + 1) (Aurora's encoding of SDL_BUTTON_n), "" / unknown -> PAD_KEY_INVALID. */
static int key_code(const char* name)
{
    if (name == NULL || name[0] == '\0' || _stricmp(name, "none") == 0) {
        return PAD_KEY_INVALID;
    }
    if (_strnicmp(name, MOUSE_PREFIX, 5) == 0 && name[5] >= '1' && name[5] <= '5' && name[6] == '\0') {
        return -((name[5] - '0') + 1);
    }
    {
        SDL_Scancode sc = SDL_GetScancodeFromName(name);

        if (sc == SDL_SCANCODE_UNKNOWN) {
            static int warned;

            if (warned++ < 8) {
                fprintf(stderr, "[input] unknown key name '%s' (using none)\n", name);
            }
            return PAD_KEY_INVALID;
        }
        return (int)sc;
    }
}

typedef struct PadSource {
    int valid;
    int is_axis;
    int native; /* SDL_GamepadButton or SDL_GamepadAxis */
    int sign;   /* axis: +1 / -1 */
} PadSource;

/* "a" -> button, "lefty-" -> axis with a sign, "" / unknown -> invalid. */
static PadSource pad_source(const char* text)
{
    PadSource r = { 0, 0, 0, 0 };
    char name[40];
    size_t n;

    if (text == NULL || text[0] == '\0') {
        return r;
    }
    snprintf(name, sizeof(name), "%s", text);
    n = strlen(name);
    if (n > 1 && (name[n - 1] == '+' || name[n - 1] == '-')) {
        SDL_GamepadAxis axis;

        r.sign = name[n - 1] == '+' ? 1 : -1;
        name[n - 1] = '\0';
        axis = SDL_GetGamepadAxisFromString(name);
        if (axis != SDL_GAMEPAD_AXIS_INVALID) {
            r.valid = 1;
            r.is_axis = 1;
            r.native = (int)axis;
        }
    } else {
        SDL_GamepadButton button = SDL_GetGamepadButtonFromString(name);

        if (button != SDL_GAMEPAD_BUTTON_INVALID) {
            r.valid = 1;
            r.native = (int)button;
        }
    }
    return r;
}

void port_input_key_label(int slot, char* out, int size)
{
    const char* v;

    if (size <= 0) {
        return;
    }
    out[0] = '\0';
    if (slot < 0 || slot >= PORT_INPUT_SLOT_COUNT) {
        return;
    }
    v = port_settings_get_string(k_slots[slot].pub.key_setting);
    if (key_code(v) == PAD_KEY_INVALID) {
        snprintf(out, (size_t)size, "none");
    } else if (_strnicmp(v, MOUSE_PREFIX, 5) == 0) {
        snprintf(out, (size_t)size, "Mouse %c", v[5]);
    } else {
        snprintf(out, (size_t)size, "%s", SDL_GetScancodeName((SDL_Scancode)key_code(v)));
    }
}

const char* port_input_controller_name(void)
{
    const char* name = PADGetName(PAD_CHAN0);

    return name != NULL ? name : "";
}

int port_input_pad_label(int slot, char* out, int size, int* is_default)
{
    const char* v;
    const SlotDef* s;
    u32 n = 0;

    if (size <= 0) {
        return 0;
    }
    out[0] = '\0';
    if (is_default != NULL) {
        *is_default = 0;
    }
    if (slot < 0 || slot >= PORT_INPUT_SLOT_COUNT) {
        return 0;
    }
    s = &k_slots[slot];
    v = port_settings_get_string(s->pub.pad_setting);
    if (v[0] != '\0') {
        snprintf(out, (size_t)size, "%s", v);
        return 1;
    }
    if (is_default != NULL) {
        *is_default = 1;
    }
    if (PADGetName(PAD_CHAN0) == NULL) {
        return 0;
    }
    if (s->pad_button != 0) {
        PADButtonMapping* m = PADGetButtonMappings(PAD_CHAN0, &n);
        u32 i;

        for (i = 0; m != NULL && i < n; i++) {
            if (m[i].padButton == s->pad_button) {
                if (m[i].nativeButton != PAD_NATIVE_BUTTON_INVALID) {
                    snprintf(out, (size_t)size, "%s", PADGetNativeButtonName(m[i].nativeButton));
                    return 1;
                }
                break;
            }
        }
        if (s->pad_button == PAD_TRIGGER_L || s->pad_button == PAD_TRIGGER_R) { /* no button: the analog trigger presses it */
            snprintf(out, (size_t)size, "%s", s->pad_button == PAD_TRIGGER_L ? "lefttrigger+" : "righttrigger+");
            return 1;
        }
        return 0;
    } else {
        PADAxisMapping* m = PADGetAxisMappings(PAD_CHAN0, &n);
        u32 i;

        for (i = 0; m != NULL && i < n; i++) {
            if (m[i].padAxis == s->pad_axis_plus) {
                if (m[i].nativeAxis.nativeAxis >= 0) {
                    snprintf(out, (size_t)size, "%s%c", PADGetNativeAxisName(m[i].nativeAxis),
                             m[i].nativeAxis.sign == AXIS_SIGN_NEGATIVE ? '-' : '+');
                    return 1;
                }
                if (m[i].nativeButton >= 0) {
                    snprintf(out, (size_t)size, "%s", PADGetNativeButtonName((u32)m[i].nativeButton));
                    return 1;
                }
                break;
            }
        }
    }
    return 0;
}

/* ---- applying the settings to Aurora ---------------------------------------------------------------------- */

static unsigned g_applied_generation;
static int g_applied_valid;

int port_input_pad_is_gamecube(int port)
{
    u32 vid = 0, pid = 0;

    /* The Nintendo Switch Online GameCube controller (Switch 2), told by its vendor and product first: Aurora's own
     * PADGetControllerTypeForIndex expects SDL to call it a Switch Pro controller, while SDL 3.4.10 gives a virtual 057E:2073 pad
     * SDL_GAMEPAD_TYPE_GAMECUBE; either way it is this one. Owner's decision 2026-10-31. */
    PADGetVidPid((u32)port, &vid, &pid);
    if (vid == 0x057E && pid == 0x2073) {
        return PORT_PAD_GAMECUBE_NSO;
    }
    /* Aurora's PADGetControllerType returns SDL_GetGamepadType cast to its enum, whose order is SDL's (PAD_TYPE_GAMECUBE = 11). */
    if (PADGetControllerType((u32)port) == (PADControllerType)SDL_GAMEPAD_TYPE_GAMECUBE) {
        return PORT_PAD_GAMECUBE_ADAPTER;
    }
    return 0;
}

/* The deadzones of each port's controller, by its type. Aurora keeps them in the controller (GameController::m_deadZones, 8000 when
 * it is added), not in the port, so a pad plugged in or moved to another port starts at Aurora's default: this runs every frame and
 * writes only what differs. */
static void apply_dead_zones(void)
{
    u32 chan;

    for (chan = 0; chan < PAD_CHANMAX; chan++) {
        PADDeadZones* dz = PADGetDeadZones(chan);
        int gc;
        u16 main, sub;

        if (dz == NULL) {
            continue;
        }
        gc = port_input_pad_is_gamecube((int)chan) != 0;
        main = (u16)(port_settings_get_float(gc ? "input.deadzone_gc" : "input.deadzone") * 32767.0f);
        sub = (u16)(port_settings_get_float(gc ? "input.deadzone_gc_c" : "input.deadzone_c") * 32767.0f);
        if (!dz->useDeadzones || dz->stickDeadZone != main || dz->substickDeadZone != sub) {
            dz->useDeadzones = true;
            dz->stickDeadZone = main;
            dz->substickDeadZone = sub;
        }
    }
}
static char g_applied_controller[96];
static u32 g_applied_pad_count;

void port_input_apply_bindings(void)
{
    PADKeyButtonBinding kb[PAD_BUTTON_COUNT];
    PADKeyAxisBinding ka[PAD_AXIS_COUNT];
    int nb = 0, na = 0, i;

    for (i = 0; i < PAD_AXIS_COUNT; i++) {
        ka[i] = (PADKeyAxisBinding){ PAD_KEY_INVALID, (PADAxis)i, 0 };
    }
    for (i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
        const SlotDef* s = &k_slots[i];
        int code = key_code(port_settings_get_string(s->pub.key_setting));

        if (s->pad_button != 0) {
            kb[nb++] = (PADKeyButtonBinding){ code, (PADButton)s->pad_button };
        } else {
            ka[s->pad_axis_plus].scancode = code;
            ka[s->pad_axis_plus].influence = 1; /* full deflection (Aurora ignores it; kept as the old layout had it) */
            na++;
        }
    }
    (void)na;
    PADSetKeyButtonBindings(PAD_CHAN0, kb);
    PADSetKeyAxisBindings(PAD_CHAN0, ka);
    PADSetKeyboardActive(PAD_CHAN0, TRUE);

    /* The gamepad: the controller type's own mapping, then the overrides of the settings. */
    if (PADGetName(PAD_CHAN0) != NULL) {
        PADRestoreDefaultMapping(PAD_CHAN0);
        for (i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
            const SlotDef* s = &k_slots[i];
            PadSource src = pad_source(port_settings_get_string(s->pub.pad_setting));

            if (!src.valid) {
                continue;
            }
            if (s->pad_button != 0) {
                if (src.is_axis) {
                    /* An analog source for a button (a trigger for L or R): the analog trigger axis of the pad, no button. */
                    PADButtonMapping bm = { PAD_NATIVE_BUTTON_INVALID, (PADButton)s->pad_button };
                    PADSetButtonMapping(PAD_CHAN0, bm);
                    if (s->pad_button == PAD_TRIGGER_L || s->pad_button == PAD_TRIGGER_R) {
                        PADAxisMapping am = { { src.native, src.sign > 0 ? AXIS_SIGN_POSITIVE : AXIS_SIGN_NEGATIVE },
                                              SDL_GAMEPAD_BUTTON_INVALID,
                                              s->pad_button == PAD_TRIGGER_L ? PAD_AXIS_TRIGGER_L : PAD_AXIS_TRIGGER_R };
                        PADSetAxisMapping(PAD_CHAN0, am);
                    }
                } else {
                    PADButtonMapping bm = { (u32)src.native, (PADButton)s->pad_button };
                    PADSetButtonMapping(PAD_CHAN0, bm);
                    if (s->pad_button == PAD_TRIGGER_L || s->pad_button == PAD_TRIGGER_R) { /* a button replaces the analog trigger */
                        PADAxisMapping am = { { -1, AXIS_SIGN_POSITIVE }, SDL_GAMEPAD_BUTTON_INVALID,
                                              s->pad_button == PAD_TRIGGER_L ? PAD_AXIS_TRIGGER_L : PAD_AXIS_TRIGGER_R };
                        PADSetAxisMapping(PAD_CHAN0, am);
                    }
                }
            } else {
                PADAxisMapping am;

                if (src.is_axis) {
                    am = (PADAxisMapping){ { src.native, src.sign > 0 ? AXIS_SIGN_POSITIVE : AXIS_SIGN_NEGATIVE },
                                           SDL_GAMEPAD_BUTTON_INVALID, (PADAxis)s->pad_axis_plus };
                } else {
                    am = (PADAxisMapping){ { -1, AXIS_SIGN_POSITIVE }, src.native, (PADAxis)s->pad_axis_plus };
                }
                PADSetAxisMapping(PAD_CHAN0, am);
            }
        }
    }
    apply_dead_zones();
    g_applied_generation = port_settings_generation();
    g_applied_valid = 1;
    snprintf(g_applied_controller, sizeof(g_applied_controller), "%s", port_input_controller_name());
    g_applied_pad_count = PADCount();
}

/* Apply again when the store changed or another controller appeared; the deadzones every frame (a pad swapped on a port). */
static void refresh_bindings(void)
{
    apply_dead_zones();
    if (g_applied_valid && g_applied_generation == port_settings_generation() && g_applied_pad_count == PADCount() &&
        strcmp(g_applied_controller, port_input_controller_name()) == 0) {
        return;
    }
    port_input_apply_bindings();
}

const char* port_input_assign(int slot, int gamepad, const char* value)
{
    const char* swapped = NULL;
    const char* mine;
    int i;

    if (slot < 0 || slot >= PORT_INPUT_SLOT_COUNT) {
        return NULL;
    }
    mine = port_settings_get_string(gamepad ? k_slots[slot].pub.pad_setting : k_slots[slot].pub.key_setting);
    if (gamepad && mine[0] == '\0') { /* the old binding is the controller's default: show what it was so the other slot can take it */
        static char eff[40];

        if (port_input_pad_label(slot, eff, sizeof(eff), NULL)) {
            mine = eff;
        }
    }
    {
        char old[48];

        snprintf(old, sizeof(old), "%s", mine);
        for (i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
            const char* theirs;
            char eff2[40];
            int same;

            if (i == slot) {
                continue;
            }
            if (gamepad) {
                int is_def = 0;

                port_input_pad_label(i, eff2, sizeof(eff2), &is_def);
                theirs = eff2;
                same = theirs[0] != '\0' && strcmp(theirs, value) == 0;
            } else {
                theirs = port_settings_get_string(k_slots[i].pub.key_setting);
                same = key_code(theirs) != PAD_KEY_INVALID && key_code(theirs) == key_code(value);
            }
            if (same) {
                port_settings_set_string(gamepad ? k_slots[i].pub.pad_setting : k_slots[i].pub.key_setting, old);
                swapped = k_slots[i].pub.label;
                break;
            }
        }
    }
    port_settings_set_string(gamepad ? k_slots[slot].pub.pad_setting : k_slots[slot].pub.key_setting, value);
    return swapped;
}

void port_input_clear(int slot, int gamepad)
{
    if (slot >= 0 && slot < PORT_INPUT_SLOT_COUNT) {
        port_settings_set_string(gamepad ? k_slots[slot].pub.pad_setting : k_slots[slot].pub.key_setting, "");
    }
}

void port_input_reset_defaults(void)
{
    int i;

    for (i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
        port_settings_reset(k_slots[i].pub.key_setting);
        port_settings_reset(k_slots[i].pub.pad_setting);
    }
    port_settings_reset("input.deadzone");
    port_settings_reset("input.deadzone_c");
    port_settings_reset("input.deadzone_gc");
    port_settings_reset("input.deadzone_gc_c");
}

static int g_blocked;

void port_input_set_blocked(int blocked)
{
    blocked = blocked != 0;
    if (blocked != g_blocked) {
        g_blocked = blocked;
        PADBlockInput(blocked != 0);
    }
    port_mouse_set_blocked(blocked); /* the menu has the mouse as well as the pad */
}

int port_input_blocked(void)
{
    return g_blocked;
}

void port_input_init(void)
{
    PADInit(); /* the game's own HSD_PadInit calls it again later: a no-op */
    port_input_apply_bindings();
}

/* ---- scripted input --------------------------------------------------------------------------------- */

#define SCRIPT_MAX_EVENTS 1024
#define SCRIPT_DEFAULT_HOLD 4

typedef struct ScriptEvent {
    int start;  /* first game frame the inputs are down */
    int end;    /* first game frame they are up again */
    u16 buttons;
    s8 stick_x, stick_y, substick_x, substick_y;
    u8 trigger_left, trigger_right;
    /* The mouse (port_mouse.h): position in thousandths of the window, buttons (bit 0 left, 1 middle, 2 right, 3 and 4 the side buttons), wheel notches. */
    int has_mx, has_my, mx, my;
    unsigned mouse_buttons;
    int wheel;
} ScriptEvent;

static ScriptEvent script[SCRIPT_MAX_EVENTS];
static int script_count;

static const struct {
    const char* name;
    u16 bit;
} button_names[] = {
    { "A", PAD_BUTTON_A },        { "B", PAD_BUTTON_B },      { "X", PAD_BUTTON_X },       { "Y", PAD_BUTTON_Y },
    { "Z", PAD_TRIGGER_Z },       { "L", PAD_TRIGGER_L },     { "R", PAD_TRIGGER_R },      { "START", PAD_BUTTON_START },
    { "UP", PAD_BUTTON_UP },      { "DOWN", PAD_BUTTON_DOWN }, { "LEFT", PAD_BUTTON_LEFT }, { "RIGHT", PAD_BUTTON_RIGHT },
};

static int fail(char* err, int errlen, const char* fmt, const char* what)
{
    if (err != NULL && errlen > 0) {
        snprintf(err, (size_t)errlen, fmt, what);
    }
    return -1;
}

static int clamp_int(long v, long lo, long hi)
{
    return (int)(v < lo ? lo : v > hi ? hi : v);
}

/* One input of an item: a button name, or NAME=value for a stick or trigger. */
static int parse_input(ScriptEvent* ev, const char* tok, char* err, int errlen)
{
    char name[16];
    const char* eq = strchr(tok, '=');
    size_t n = eq != NULL ? (size_t)(eq - tok) : strlen(tok);
    size_t i;

    if (n == 0 || n >= sizeof(name)) {
        return fail(err, errlen, "input script: bad input \"%s\"", tok);
    }
    for (i = 0; i < n; i++) {
        name[i] = (char)toupper((unsigned char)tok[i]);
    }
    name[n] = '\0';
    if (eq == NULL) {
        if (name[0] == 'M' && name[1] >= '1' && name[1] <= '5' && name[2] == '\0') {
            ev->mouse_buttons |= 1u << (name[1] - '1'); /* M1 left, M2 middle, M3 right, M4 and M5 the side buttons */
            return 0;
        }
        for (i = 0; i < sizeof(button_names) / sizeof(button_names[0]); i++) {
            if (strcmp(name, button_names[i].name) == 0) {
                ev->buttons |= button_names[i].bit;
                return 0;
            }
        }
        return fail(err, errlen, "input script: unknown button \"%s\"", tok);
    } else {
        long v = strtol(eq + 1, NULL, 10);

        if (strcmp(name, "LX") == 0) {
            ev->stick_x = (s8)clamp_int(v, -127, 127);
        } else if (strcmp(name, "LY") == 0) {
            ev->stick_y = (s8)clamp_int(v, -127, 127);
        } else if (strcmp(name, "CX") == 0) {
            ev->substick_x = (s8)clamp_int(v, -127, 127);
        } else if (strcmp(name, "CY") == 0) {
            ev->substick_y = (s8)clamp_int(v, -127, 127);
        } else if (strcmp(name, "TL") == 0) {
            ev->trigger_left = (u8)clamp_int(v, 0, 255);
        } else if (strcmp(name, "TR") == 0) {
            ev->trigger_right = (u8)clamp_int(v, 0, 255);
        } else if (strcmp(name, "MX") == 0) {
            ev->has_mx = 1;
            ev->mx = clamp_int(v, 0, 1000);
        } else if (strcmp(name, "MY") == 0) {
            ev->has_my = 1;
            ev->my = clamp_int(v, 0, 1000);
        } else if (strcmp(name, "MW") == 0) {
            ev->wheel = clamp_int(v, -20, 20);
        } else {
            return fail(err, errlen, "input script: unknown analog input \"%s\"", tok);
        }
        return 0;
    }
}

int port_input_set_script(const char* text, char* err, int errlen)
{
    const char* p = text;

    script_count = 0;
    if (virtual_active) {
        PADClearVirtualStatus(PAD_CHAN0); /* replacing a script that stopped mid-event leaves nothing behind */
        virtual_active = 0;
    }
    while (*p != '\0') {
        char item[128];
        const char* end = strchr(p, ',');
        size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
        char* colon;
        char* slash;
        char* tok;
        char* save = NULL;
        ScriptEvent ev;
        long frame;
        long hold = SCRIPT_DEFAULT_HOLD;

        if (len >= sizeof(item)) {
            return fail(err, errlen, "input script: item too long: \"%s\"", p);
        }
        memcpy(item, p, len);
        item[len] = '\0';
        p = end != NULL ? end + 1 : p + len;
        if (item[0] == '\0') {
            continue; /* a stray comma */
        }
        colon = strchr(item, ':');
        if (colon == NULL) {
            return fail(err, errlen, "input script: expected FRAME:INPUTS in \"%s\"", item);
        }
        *colon = '\0';
        frame = strtol(item, NULL, 10);
        if (frame < 0) {
            return fail(err, errlen, "input script: negative frame in \"%s\"", item);
        }
        slash = strchr(colon + 1, '/');
        if (slash != NULL) {
            *slash = '\0';
            hold = strtol(slash + 1, NULL, 10);
            if (hold < 1) {
                return fail(err, errlen, "input script: hold must be at least one frame in \"%s\"", item);
            }
        }
        memset(&ev, 0, sizeof(ev));
        ev.start = (int)frame;
        ev.end = (int)(frame + hold);
        for (tok = strtok_s(colon + 1, "+", &save); tok != NULL; tok = strtok_s(NULL, "+", &save)) {
            if (parse_input(&ev, tok, err, errlen) != 0) {
                return -1;
            }
        }
        if (ev.has_mx != ev.has_my) {
            return fail(err, errlen, "input script: MX and MY go together in \"%s\"", item);
        }
        if (script_count >= SCRIPT_MAX_EVENTS) {
            return fail(err, errlen, "input script: too many events (limit %s)", "1024");
        }
        script[script_count++] = ev;
    }
    return 0;
}

int port_input_script_events(void)
{
    return script_count;
}

void port_input_set_virtual(unsigned buttons, int lx, int ly, int cx, int cy, int tl, int tr)
{
    PADStatus st;

    memset(&st, 0, sizeof(st));
    st.button = (u16)buttons;
    st.stickX = (s8)clamp_int(lx, -127, 127);
    st.stickY = (s8)clamp_int(ly, -127, 127);
    st.substickX = (s8)clamp_int(cx, -127, 127);
    st.substickY = (s8)clamp_int(cy, -127, 127);
    st.triggerLeft = (u8)clamp_int(tl, 0, 255);
    st.triggerRight = (u8)clamp_int(tr, 0, 255);
    PADSetVirtualStatus(PAD_CHAN0, &st);
    virtual_status = st;
    virtual_active = 1;
}

void port_input_begin_frame(int game_frame)
{
    PADStatus st;
    int active = 0;
    int i;

    refresh_bindings(); /* a rebind in the menu, or a controller that was plugged in */
    if (script_count == 0) {
        return;
    }
    memset(&st, 0, sizeof(st));
    for (i = 0; i < script_count; i++) {
        const ScriptEvent* ev = &script[i];

        /* The mouse items go through Aurora's input router as a synthetic mouse (port_mouse_inject_*): the position, the wheel and
         * the pressing of the buttons at the first frame, their release at the end of the hold. */
        if (game_frame == ev->start) {
            if (ev->has_mx) port_mouse_inject_move_permille(ev->mx, ev->my);
            if (ev->wheel != 0) port_mouse_inject_wheel((float)ev->wheel);
            for (int b = 0; b < 5; b++) {
                if ((ev->mouse_buttons & (1u << b)) != 0) port_mouse_inject_button(b + 1, 1);
            }
        }
        if (game_frame == ev->end) {
            for (int b = 0; b < 5; b++) {
                if ((ev->mouse_buttons & (1u << b)) != 0) port_mouse_inject_button(b + 1, 0);
            }
        }
        if (game_frame < ev->start || game_frame >= ev->end) {
            continue;
        }
        active = 1;
        st.button |= ev->buttons;
        if (ev->stick_x != 0) st.stickX = ev->stick_x;
        if (ev->stick_y != 0) st.stickY = ev->stick_y;
        if (ev->substick_x != 0) st.substickX = ev->substick_x;
        if (ev->substick_y != 0) st.substickY = ev->substick_y;
        if (ev->trigger_left != 0) st.triggerLeft = ev->trigger_left;
        if (ev->trigger_right != 0) st.triggerRight = ev->trigger_right;
    }
    /* A scripted run owns the pad: between events a neutral status stays installed, so that a real keyboard or controller
     * (stick drift, a key pressed in another window) cannot change what the script does. */
    PADSetVirtualStatus(PAD_CHAN0, &st);
    virtual_status = st;
    virtual_active = 1;
    (void)active;
}
