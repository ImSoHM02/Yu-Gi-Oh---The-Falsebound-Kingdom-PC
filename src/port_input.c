/*
 * Input of the PC port: default keyboard layout and scripted input. See port_input.h and port/docs/input.md.
 *
 * Aurora's PAD layer (lib/dolphin/pad) turns SDL gamepad and keyboard events into the PADStatus that PADRead
 * returns; the game's HSD_PadRenewStatus reads that, as the console's read of the controller port. This file
 * only configures that layer:
 *   - the keyboard source needs bindings and has none by default (every key is PAD_KEY_INVALID): the default
 *     layout is set here, for port 0;
 *   - PADSetVirtualStatus injects a status below PADRead (Aurora's own test hook), which the scripted input uses.
 */
#include "port_input.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <dolphin/pad.h>

/*
 * The game reads the pads through HSD_PadRenewStatus (controller.c), which calls PADRead; port/CMakeLists.txt compiles that
 * file with PADRead redirected here. Enter is START, and Alt+Enter toggles fullscreen (port_display.c), so while Alt is held the
 * keyboard's START is not passed on: the toggle must not also press START in the game. Everything else is Aurora's PADRead.
 */
u32 port_PADRead(PADStatus* status)
{
    u32 r = PADRead(status);

    if ((SDL_GetModState() & SDL_KMOD_ALT) != 0) {
        int i;

        for (i = 0; i < 4; i++) {
            status[i].button &= (u16)~PAD_BUTTON_START;
        }
    }
    return r;
}

/* ---- default keyboard layout ------------------------------------------------------------------------ */

void port_input_init(void)
{
    /* GameCube button                     key
     * A / B / X / Y                       Space / Left Shift / F / R
     * Z / L / R                           Tab / Q / E
     * START                               Enter
     * D-pad up, down, left, right         arrow keys
     * main stick up, left, down, right    W A S D
     * C-stick up, left, down, right       I J K L
     * (L and R are digital: Aurora reads a pressed L or R as a full analog press, 180.) */
    PADKeyButtonBinding buttons[PAD_BUTTON_COUNT] = {
        { SDL_SCANCODE_SPACE, PAD_BUTTON_A },   { SDL_SCANCODE_LSHIFT, PAD_BUTTON_B }, { SDL_SCANCODE_F, PAD_BUTTON_X },
        { SDL_SCANCODE_R, PAD_BUTTON_Y },       { SDL_SCANCODE_RETURN, PAD_BUTTON_START }, { SDL_SCANCODE_TAB, PAD_TRIGGER_Z },
        { SDL_SCANCODE_Q, PAD_TRIGGER_L },      { SDL_SCANCODE_E, PAD_TRIGGER_R },     { SDL_SCANCODE_UP, PAD_BUTTON_UP },
        { SDL_SCANCODE_DOWN, PAD_BUTTON_DOWN }, { SDL_SCANCODE_LEFT, PAD_BUTTON_LEFT }, { SDL_SCANCODE_RIGHT, PAD_BUTTON_RIGHT },
    };
    PADKeyAxisBinding axes[PAD_AXIS_COUNT] = {
        { SDL_SCANCODE_D, PAD_AXIS_LEFT_X_POS, 1 },  { SDL_SCANCODE_A, PAD_AXIS_LEFT_X_NEG, 1 },
        { SDL_SCANCODE_W, PAD_AXIS_LEFT_Y_POS, 1 },  { SDL_SCANCODE_S, PAD_AXIS_LEFT_Y_NEG, 1 },
        { SDL_SCANCODE_L, PAD_AXIS_RIGHT_X_POS, 1 }, { SDL_SCANCODE_J, PAD_AXIS_RIGHT_X_NEG, 1 },
        { SDL_SCANCODE_I, PAD_AXIS_RIGHT_Y_POS, 1 }, { SDL_SCANCODE_K, PAD_AXIS_RIGHT_Y_NEG, 1 },
        { PAD_KEY_INVALID, PAD_AXIS_TRIGGER_L, 0 },  { PAD_KEY_INVALID, PAD_AXIS_TRIGGER_R, 0 },
    };
    u32 count = 0;

    PADInit(); /* loads the user's saved bindings, if any */
    if (PADGetKeyButtonBindings(PAD_CHAN0, &count) != NULL) {
        return; /* the keyboard of port 0 is already set up (saved bindings): keep them */
    }
    PADSetKeyButtonBindings(PAD_CHAN0, buttons);
    PADSetKeyAxisBindings(PAD_CHAN0, axes);
    PADSetKeyboardActive(PAD_CHAN0, TRUE);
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
} ScriptEvent;

static ScriptEvent script[SCRIPT_MAX_EVENTS];
static int script_count;
static int virtual_active; /* a virtual status is currently installed on port 0 */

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

void port_input_begin_frame(int game_frame)
{
    PADStatus st;
    int active = 0;
    int i;

    if (script_count == 0) {
        return;
    }
    memset(&st, 0, sizeof(st));
    for (i = 0; i < script_count; i++) {
        const ScriptEvent* ev = &script[i];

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
    virtual_active = 1;
    (void)active;
}
