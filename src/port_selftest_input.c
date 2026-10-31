/*
 * Self test of the input layer (--selftest, called from port_selftest.c): the script parser, the scripted
 * input as seen by PADRead (the call the game's HSD_PadRenewStatus makes), and the default keyboard layout,
 * driven with real SDL key events through Aurora's event pump.
 */
#include "port_loop.h"

#include <stdio.h>
#include <string.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <dolphin/pad.h>

#include "port_display.h"
#include "port_input.h"
#include "port_settings.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static PADStatus read_pad(void)
{
    PADStatus status[PAD_CHANMAX];

    PADRead(status);
    return status[PAD_CHAN0];
}

static void key(SDL_Scancode scancode, bool down)
{
    SDL_Event e;

    memset(&e, 0, sizeof(e));
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = SDL_GetTicksNS();
    e.key.scancode = scancode;
    e.key.key = SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false);
    e.key.down = down;
    SDL_PushEvent(&e);
    aurora_update(); /* the pump that delivers it to the PAD layer (the main loop calls it once per frame) */
}

static void test_script(void)
{
    char err[160];
    PADStatus st;
    int f;

    check(port_input_set_script("120:START,180:A", err, sizeof(err)) == 0 && port_input_script_events() == 2,
          "a two-event script parses");
    check(port_input_set_script("10:SELECT", err, sizeof(err)) == -1, "an unknown button is refused");
    check(port_input_set_script("START", err, sizeof(err)) == -1, "an item without FRAME: is refused");
    check(port_input_set_script("5:A/0", err, sizeof(err)) == -1, "a hold of zero frames is refused");
    check(port_input_set_script("5:FOO=3", err, sizeof(err)) == -1, "an unknown analog input is refused");

    check(port_input_set_script("2:START/2,5:A+UP/3,9:LX=100+CY=-50/2,12:L+TR=200", err, sizeof(err)) == 0 &&
              port_input_script_events() == 4,
          "a script with buttons, holds and sticks parses");
    for (f = 0; f < 16; f++) {
        port_input_begin_frame(f);
        st = read_pad();
        if (f == 0 || f == 1) {
            check(st.err == 0 && st.button == 0, "before an event the pad is idle and connected");
        } else if (f == 2) {
            check(st.button == PAD_BUTTON_START, "frame 2: START is down at the PAD source");
        } else if (f == 5) {
            check(st.button == (PAD_BUTTON_A | PAD_BUTTON_UP), "frame 5: A and UP together");
        } else if (f == 7) {
            check((st.button & PAD_BUTTON_A) != 0, "frame 7: the hold of 3 frames is still running");
        } else if (f == 8) {
            check(st.button == 0, "frame 8: released after the hold");
        } else if (f == 9) {
            check(st.stickX == 100 && st.substickY == -50, "frame 9: stick values arrive scaled as given");
        } else if (f == 11) {
            check(st.stickX == 0 && st.substickY == 0, "frame 11: sticks back at rest");
        } else if (f == 12) {
            check((st.button & PAD_TRIGGER_L) != 0 && st.triggerRight == 200, "frame 12: L (digital) and the right trigger value");
        }
    }
    port_input_set_script("", err, sizeof(err));
    port_input_begin_frame(16);
    check(read_pad().button == 0, "the script leaves nothing behind");
}

static void test_keyboard(void)
{
    static const struct {
        SDL_Scancode key;
        u16 button;
        const char* name;
    } buttons[] = {
        { SDL_SCANCODE_SPACE, PAD_BUTTON_A, "Space = A" },        { SDL_SCANCODE_LSHIFT, PAD_BUTTON_B, "Left Shift = B" },
        { SDL_SCANCODE_F, PAD_BUTTON_X, "F = X" },                { SDL_SCANCODE_R, PAD_BUTTON_Y, "R = Y" },
        { SDL_SCANCODE_TAB, PAD_TRIGGER_Z, "Tab = Z" },           { SDL_SCANCODE_Q, PAD_TRIGGER_L, "Q = L" },
        { SDL_SCANCODE_E, PAD_TRIGGER_R, "E = R" },               { SDL_SCANCODE_RETURN, PAD_BUTTON_START, "Enter = START" },
        { SDL_SCANCODE_UP, PAD_BUTTON_UP, "Up = D-pad up" },      { SDL_SCANCODE_DOWN, PAD_BUTTON_DOWN, "Down = D-pad down" },
        { SDL_SCANCODE_LEFT, PAD_BUTTON_LEFT, "Left = D-pad left" }, { SDL_SCANCODE_RIGHT, PAD_BUTTON_RIGHT, "Right = D-pad right" },
    };
    PADStatus st;
    size_t i;

    aurora_update(); /* drain what the tests before queued (window events): the first key must not meet them */
    st = read_pad();
    check(st.err == PAD_ERR_NONE, "port 0 reads as a connected pad with no key down");
    for (i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        key(buttons[i].key, true);
        st = read_pad();
        check(st.button == buttons[i].button, buttons[i].name);
        if (st.button != buttons[i].button) {
            printf("[selftest]   button word %04X, wanted %04X\n", (unsigned)st.button, (unsigned)buttons[i].button);
        }
        key(buttons[i].key, false);
    }
    check(read_pad().button == 0, "all keys up: no button");

    key(SDL_SCANCODE_W, true);
    st = read_pad();
    check(st.stickY > 100 && st.stickX == 0, "W pushes the main stick up");
    key(SDL_SCANCODE_W, false);
    key(SDL_SCANCODE_A, true);
    check(read_pad().stickX < -100, "A pushes the main stick left");
    key(SDL_SCANCODE_A, false);
    key(SDL_SCANCODE_S, true);
    check(read_pad().stickY < -100, "S pushes the main stick down");
    key(SDL_SCANCODE_S, false);
    key(SDL_SCANCODE_D, true);
    check(read_pad().stickX > 100, "D pushes the main stick right");
    key(SDL_SCANCODE_D, false);
    key(SDL_SCANCODE_I, true);
    check(read_pad().substickY > 100, "I pushes the C-stick up");
    key(SDL_SCANCODE_I, false);
    key(SDL_SCANCODE_J, true);
    check(read_pad().substickX < -100, "J pushes the C-stick left");
    key(SDL_SCANCODE_J, false);
    key(SDL_SCANCODE_K, true);
    check(read_pad().substickY < -100, "K pushes the C-stick down");
    key(SDL_SCANCODE_K, false);
    key(SDL_SCANCODE_L, true);
    check(read_pad().substickX > 100, "L pushes the C-stick right");
    key(SDL_SCANCODE_L, false);

    key(SDL_SCANCODE_Q, true);
    st = read_pad();
    check((st.button & PAD_TRIGGER_L) != 0 && st.triggerLeft > 100, "Q (digital L) also reads as an analog trigger press");
    key(SDL_SCANCODE_Q, false);
    st = read_pad();
    check(st.stickX == 0 && st.stickY == 0 && st.substickX == 0 && st.substickY == 0 && st.button == 0,
          "everything released");
}

u32 port_PADRead(PADStatus* status); /* port_input.c: HSD's pad read, with START withheld while Alt is held */
void port_PADClamp_one(PADStatus* status); /* decomp_shims.c: the game's PADClamp of one entry */
void port_sdk_PADClamp(PADStatus* status); /* sdk_padclamp.c: the decomp's PadClamp.c */

/* The clamp of one entry by a four-entry clamp function, as port_PADClamp_one does it. */
static PADStatus clamp_by(PADStatus raw, void (*clamp)(PADStatus*))
{
    PADStatus s[PAD_CHANMAX];
    int i;

    memset(s, 0, sizeof(s));
    for (i = 1; i < PAD_CHANMAX; i++) {
        s[i].err = PAD_ERR_NO_CONTROLLER;
    }
    s[0] = raw;
    clamp(s);
    return s[0];
}

/* One pad read and the game's clamp of port 0 and then port 1 (the same values), as game_pad_adjust_sticks does after
 * HSD_PadRenewStatus. Returns the raw read too. */
static PADStatus read_and_clamp(PADStatus* p0, PADStatus* p1)
{
    PADStatus st[PAD_CHANMAX];

    port_PADRead(st);
    st[PAD_CHAN0].button = 0;
    *p0 = st[PAD_CHAN0];
    port_PADClamp_one(p0);
    *p1 = st[PAD_CHAN0];
    port_PADClamp_one(p1);
    return st[PAD_CHAN0];
}

static int same_sticks(const PADStatus* a, const PADStatus* b)
{
    return a->stickX == b->stickX && a->stickY == b->stickY && a->substickX == b->substickX && a->substickY == b->substickY;
}

/* The stick clamp (input.md, "The stick clamp"): injected input gets the SDK's exact clamp, a device Aurora's rescaling one. The
 * values: CONSOLE34's tape frame, raw 127,83, is 106,69 after HSD's radial clamp to 127, then the console's 48,28 or Aurora's 49,28. */
static void test_clamp(void)
{
    char err[16];
    PADStatus raw, a, b, want;

    memset(&raw, 0, sizeof(raw));
    raw.stickX = 106;
    raw.stickY = 69;
    raw.substickX = -127;
    raw.substickY = 83;
    raw.triggerLeft = 200;
    a = clamp_by(raw, port_sdk_PADClamp);
    check(a.stickX == 48 && a.stickY == 28 && a.substickX == -38 && a.substickY == 23 && a.triggerLeft == 150,
          "the SDK's clamp (decomp PadClamp.c): stick 106,69 is 48,28, C stick -127,83 is -38,23, trigger 200 is 150");
    b = clamp_by(raw, PADClamp);
    check(b.stickX == 49 && b.stickY == 28 && b.substickX == -38 && b.substickY == 22 && b.triggerLeft == 150,
          "Aurora's clamp rescales first: stick 49,28, C stick -38,22, the trigger the same");

    port_input_set_virtual(0, 106, 69, -127, 83, 0, 0);
    raw = read_and_clamp(&a, &b);
    check(raw.stickX == 106 && raw.stickY == 69 && raw.substickX == -127 && raw.substickY == 83, "the injected values arrive unchanged");
    want = clamp_by(raw, port_sdk_PADClamp);
    check(same_sticks(&a, &want) && a.stickX == 48, "injected input (autoplay, a script, a tape) takes the SDK's clamp on port 0");
    want = clamp_by(raw, PADClamp);
    check(same_sticks(&b, &want) && b.stickX == 49, "the note is taken once: the next entry clamped (port 1) gets Aurora's");
    port_input_set_scripted_clamp(0);
    read_and_clamp(&a, &b);
    check(a.stickX == 49 && a.stickY == 28, "--scripted-clamp aurora: injected input takes Aurora's clamp (tapes recorded before 2026-10-31)");
    port_input_set_scripted_clamp(1);

    aurora_update();
    key(SDL_SCANCODE_A, true); /* the keyboard's stick left, added to the injected value: a device changed the main stick */
    raw = read_and_clamp(&a, &b);
    want = clamp_by(raw, PADClamp);
    check(raw.stickX != 106 && a.stickX == want.stickX && a.stickY == want.stickY, "a stick pair a device changed takes Aurora's clamp");
    want = clamp_by(raw, port_sdk_PADClamp);
    check(a.substickX == want.substickX && a.substickY == want.substickY && a.substickY == 23, "the untouched C stick keeps the SDK's");
    key(SDL_SCANCODE_A, false);
    aurora_update();

    port_input_set_script("", err, sizeof(err)); /* removes the virtual status */
    read_and_clamp(&a, &b);
    check(port_input_take_sdk_clamp() == 0 && a.stickX == 0 && a.stickY == 0, "without injected input nothing is noted");
}

static void test_alt_enter(void)
{
    PADStatus st[PAD_CHANMAX];
    AuroraEvent ev;
    int before = port_settings_get_int("display.fullscreen");

    /* Enter is START; Alt+Enter toggles fullscreen and must not press START in the game */
    key(SDL_SCANCODE_RETURN, true);
    port_PADRead(st);
    check((st[PAD_CHAN0].button & PAD_BUTTON_START) != 0, "Enter alone reaches the game as START");
    SDL_SetModState(SDL_KMOD_LALT);
    port_PADRead(st);
    check((st[PAD_CHAN0].button & PAD_BUTTON_START) == 0, "with Alt held the game does not see START");
    SDL_SetModState(SDL_KMOD_NONE);
    key(SDL_SCANCODE_RETURN, false);

    memset(&ev, 0, sizeof(ev));
    ev.type = AURORA_SDL_EVENT;
    ev.sdl.type = SDL_EVENT_KEY_DOWN;
    ev.sdl.key.key = SDLK_RETURN;
    ev.sdl.key.mod = SDL_KMOD_LALT;
    port_display_handle_event(&ev);
    check(port_settings_get_int("display.fullscreen") != before, "Alt+Enter flips display.fullscreen");
    ev.sdl.key.key = SDLK_F11;
    ev.sdl.key.mod = SDL_KMOD_NONE;
    port_display_handle_event(&ev);
    check(port_settings_get_int("display.fullscreen") == before, "F11 flips it back");
    ev.sdl.key.key = SDLK_RETURN;
    ev.sdl.key.mod = SDL_KMOD_NONE;
    port_display_handle_event(&ev);
    check(port_settings_get_int("display.fullscreen") == before, "Enter alone does not toggle fullscreen");
}

int port_selftest_input(void)
{
    failures = 0;
    test_script();
    test_keyboard();
    test_alt_enter();
    test_clamp();
    return failures;
}
