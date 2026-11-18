/*
 * Self test of the settings menu's logic (--selftest, called from port_selftest.c): the settings round trip through the
 * file, forced values, the bindings (saved and applied to the PAD layer), the rebinding capture, that an open menu or a text
 * field keeps the keyboard from the game, the menu key, the gamepad shortcut's timer, the script parser, the volume gains,
 * the diagnostic switches and the card folder. Runs without a drawn frame; the drawing itself is checked with screenshots
 * (docs/settings-menu.md).
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <dolphin/pad.h>

#include "port_audio.h"
#include "port_card.h"
#include "port_debug.h"
#include "port_input.h"
#include "port_menu.h"
#include "port_settings.h"
#include "port_mods_fs.h"

void port_PADClamp_one(PADStatus* status); /* decomp_shims.c: the game's clamp of one port (Aurora's for a device) */
void port_sdk_PADClamp(PADStatus* status); /* sdk_padclamp.c: the console's PADClamp (the decomp's PadClamp.c) */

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
    aurora_update(); /* delivers it to Aurora's input layers, as the main loop does once per frame */
}

static int slot_index(const char* id)
{
    int i;

    for (i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
        if (strcmp(port_input_slot(i)->id, id) == 0) {
            return i;
        }
    }
    return -1;
}

static int file_has_line(const char* path, const char* line)
{
    FILE* f = fopen(path, "r");
    char buf[512];
    int found = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(buf, sizeof(buf), f) != NULL) {
        size_t n = strlen(buf);

        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) {
            buf[--n] = '\0';
        }
        if (strcmp(buf, line) == 0) {
            found = 1;
        }
    }
    fclose(f);
    return found;
}

static void test_settings_file(const char* tmp)
{
    char err[160];

    port_settings_set_int("audio.master", 70);
    port_settings_set_int("audio.music", 35);
    port_settings_set_int("audio.sfx", 20);
    port_settings_set_int("audio.mute", 1);
    port_settings_set_int("graphics.resolution", 2);
    port_settings_set_int("graphics.msaa", 2);
    port_settings_set_float("input.deadzone", 0.3f);
    port_settings_set_string("menu.toggle_key", "F2");
    port_settings_set_string("input.key.a", "G");
    port_settings_set_string("input.pad.a", "x");
    check(port_settings_save() && file_has_line(tmp, "audio.music = 35") && file_has_line(tmp, "audio.sfx = 20") &&
              file_has_line(tmp, "audio.mute = true") && file_has_line(tmp, "graphics.resolution = 2x") &&
              file_has_line(tmp, "graphics.msaa = 4x") && file_has_line(tmp, "menu.toggle_key = F2") &&
              file_has_line(tmp, "input.key.a = G") && file_has_line(tmp, "input.pad.a = x") &&
              file_has_line(tmp, "input.deadzone = 0.3"),
          "menu settings (audio, graphics, deadzone, menu key, key and pad bindings) are written to the settings file");

    port_settings_set_int("audio.music", 99);
    port_settings_set_string("input.key.a", "Space");
    port_settings_set_int("graphics.resolution", 0);
    check(port_settings_load() && port_settings_get_int("audio.music") == 35 && strcmp(port_settings_get_string("input.key.a"), "G") == 0 &&
              port_settings_get_int("graphics.resolution") == 2 && port_settings_get_int("audio.mute") == 1,
          "reading the file back restores every value");

    /* A flag or variable forces a value for the run and is never written. Start from a known saved value: the player's
     * own settings file (loaded at startup) may hold any aspect. */
    port_settings_set_int("display.aspect", 0);
    check(port_settings_set_text("display.aspect", "wide", PORT_SETTING_FROM_CLI, err, sizeof(err)) &&
              port_settings_overridden("display.aspect") == 1 && port_settings_get_int("display.aspect") == 1,
          "a command-line value is in force and reported as an override");
    check(port_settings_save() && !file_has_line(tmp, "display.aspect = wide") && file_has_line(tmp, "display.aspect = 4:3"),
          "the file keeps the saved value, not the command-line one");
    port_settings_set_int("display.aspect", 0);
    check(port_settings_overridden("display.aspect") == 0, "the user changing it takes the override away");
    check(port_settings_find("graphics.msaa") != NULL && (port_settings_find("graphics.msaa")->flags & PORT_SETTING_RESTART) != 0,
          "MSAA is marked as needing a restart");

    /* back to the defaults */
    port_settings_reset("audio.master");
    port_settings_reset("audio.music");
    port_settings_reset("audio.sfx");
    port_settings_reset("audio.mute");
    port_settings_reset("graphics.resolution");
    port_settings_reset("graphics.msaa");
    port_settings_reset("input.deadzone");
    port_settings_reset("menu.toggle_key");
    port_settings_reset("input.key.a");
    port_settings_reset("input.pad.a");
    port_settings_reset("display.aspect");
}

static void test_gains(void)
{
    port_settings_set_int("audio.master", 70);
    port_settings_set_int("audio.music", 50);
    port_settings_set_int("audio.sfx", 20);
    check(port_audio_master_gain() > 0.699f && port_audio_master_gain() < 0.701f && port_audio_music_gain() == 0.5f &&
              port_audio_sfx_gain() > 0.199f && port_audio_sfx_gain() < 0.201f,
          "the volume settings become gains (70 percent, 50 percent, 20 percent)");
    port_settings_set_int("audio.mute", 1);
    check(port_audio_master_gain() == 0.0f, "mute makes the master gain 0");
    port_settings_reset("audio.master");
    port_settings_reset("audio.music");
    port_settings_reset("audio.sfx");
    port_settings_reset("audio.mute");
    check(port_audio_master_gain() == 1.0f && port_audio_music_gain() == 1.0f && port_audio_sfx_gain() == 1.0f,
          "the defaults are gains of exactly 1.0 (the mix is unchanged)");
}

static void test_bindings(const char* tmp)
{
    int a = slot_index("a"), b = slot_index("b");
    const char* swapped;
    PADStatus st;

    port_input_reset_defaults();
    port_input_begin_frame(0);
    key(SDL_SCANCODE_SPACE, true);
    check(read_pad().button == PAD_BUTTON_A, "default: Space is A");
    key(SDL_SCANCODE_SPACE, false);

    check(port_input_assign(a, 0, "G") == NULL && strcmp(port_settings_get_string("input.key.a"), "G") == 0,
          "binding G to A is stored in the settings");
    port_input_begin_frame(0); /* the bindings follow the settings at the next frame */
    key(SDL_SCANCODE_G, true);
    st = read_pad();
    check(st.button == PAD_BUTTON_A, "a new binding is applied: G is A");
    key(SDL_SCANCODE_G, false);
    key(SDL_SCANCODE_SPACE, true);
    check(read_pad().button == 0, "the old key no longer does anything");
    key(SDL_SCANCODE_SPACE, false);

    swapped = port_input_assign(a, 0, "Left Shift"); /* B's key */
    check(swapped != NULL && strcmp(swapped, "B") == 0 && strcmp(port_settings_get_string("input.key.b"), "G") == 0 &&
              strcmp(port_settings_get_string("input.key.a"), "Left Shift") == 0,
          "taking a key that another input has swaps the two bindings");
    port_input_begin_frame(0);
    key(SDL_SCANCODE_LSHIFT, true);
    check(read_pad().button == PAD_BUTTON_A, "after the swap Left Shift is A");
    key(SDL_SCANCODE_LSHIFT, false);
    key(SDL_SCANCODE_G, true);
    check(read_pad().button == PAD_BUTTON_B, "after the swap G is B");
    key(SDL_SCANCODE_G, false);

    port_input_assign(a, 0, "Mouse1");
    port_input_begin_frame(0);
    {
        SDL_Event e;

        memset(&e, 0, sizeof(e));
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.down = true;
        SDL_PushEvent(&e);
        aurora_update();
        check(read_pad().button == PAD_BUTTON_A, "a mouse button can be bound (Mouse1 = A)");
        e.type = SDL_EVENT_MOUSE_BUTTON_UP;
        e.button.down = false;
        SDL_PushEvent(&e);
        aurora_update();
    }

    port_input_clear(a, 0);
    check(strcmp(port_settings_get_string("input.key.a"), "") == 0, "clearing a keyboard binding leaves it empty (none)");
    port_input_begin_frame(0);
    key(SDL_SCANCODE_LSHIFT, true);
    check(read_pad().button == 0, "an unbound input does nothing");
    key(SDL_SCANCODE_LSHIFT, false);

    port_input_assign(b, 0, "H");
    check(port_settings_save() && file_has_line(tmp, "input.key.b = H") && file_has_line(tmp, "input.key.a = "),
          "bindings (and an empty one) are saved in the settings file");
    port_input_reset_defaults();
    port_input_begin_frame(0);
    key(SDL_SCANCODE_SPACE, true);
    check(read_pad().button == PAD_BUTTON_A, "reset to defaults: Space is A again");
    key(SDL_SCANCODE_SPACE, false);
    key(SDL_SCANCODE_LSHIFT, true);
    check(read_pad().button == PAD_BUTTON_B, "reset to defaults: Left Shift is B again");
    key(SDL_SCANCODE_LSHIFT, false);
    check(port_settings_get_float("input.deadzone") > 0.24f && port_settings_get_float("input.deadzone") < 0.25f,
          "reset to defaults: the deadzone is Aurora's 8000/32767");
}

static void test_capture(void)
{
    int a = slot_index("a"), b = slot_index("b");
    PADStatus st;

    port_input_reset_defaults();
    port_input_begin_frame(0);
    port_menu_test_begin_capture(b, 1);
    check(port_menu_test_capturing() == 1, "capture starts");
    key(SDL_SCANCODE_SPACE, true); /* A's key: the capture takes it, the game does not see A */
    st = read_pad();
    check(st.button == 0, "while a rebind waits, the press does not reach the game");
    key(SDL_SCANCODE_SPACE, false);
    port_menu_test_pump();
    check(port_menu_test_capturing() == 0 && strcmp(port_settings_get_string("input.key.b"), "Space") == 0 &&
              strcmp(port_settings_get_string("input.key.a"), "Left Shift") == 0,
          "the captured key is bound (and A, which had it, got B's old key)");

    port_menu_test_begin_capture(a, 1);
    key(SDL_SCANCODE_ESCAPE, true);
    key(SDL_SCANCODE_ESCAPE, false);
    port_menu_test_pump();
    check(port_menu_test_capturing() == 0 && strcmp(port_settings_get_string("input.key.a"), "Left Shift") == 0, "Esc cancels the rebind");

    port_menu_test_begin_capture(a, 0); /* the gamepad cell waits for a gamepad input: a key is the wrong kind */
    key(SDL_SCANCODE_G, true);
    key(SDL_SCANCODE_G, false);
    port_menu_test_pump();
    check(port_menu_test_capturing() == 1 && strcmp(port_settings_get_string("input.pad.a"), "") == 0,
          "a key does not satisfy a gamepad rebind: it keeps waiting");
    port_menu_test_cancel_capture();
    check(port_menu_test_capturing() == 0, "capture can be cancelled");

    port_menu_test_begin_capture(-2, 1);
    key(SDL_SCANCODE_F5, true);
    key(SDL_SCANCODE_F5, false);
    port_menu_test_pump();
    check(strcmp(port_settings_get_string("menu.toggle_key"), "F5") == 0 && port_menu_test_toggle_scancode() == (int)SDL_SCANCODE_F5,
          "the menu key can be rebound by pressing it");
    port_settings_reset("menu.toggle_key");
    port_input_reset_defaults();
    port_input_begin_frame(0);
}

static AuroraEvent key_event(SDL_Scancode sc, bool repeat)
{
    AuroraEvent ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = AURORA_SDL_EVENT;
    ev.sdl.type = SDL_EVENT_KEY_DOWN;
    ev.sdl.key.scancode = sc;
    ev.sdl.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    ev.sdl.key.down = true;
    ev.sdl.key.repeat = repeat;
    return ev;
}

static void test_open_and_capture(void)
{
    AuroraEvent f1 = key_event(SDL_SCANCODE_F1, false);
    AuroraEvent f1_repeat = key_event(SDL_SCANCODE_F1, true);
    AuroraEvent f2 = key_event(SDL_SCANCODE_F2, false);

    port_input_reset_defaults();
    port_input_begin_frame(0);
    check(port_menu_is_open() == 0 && port_input_blocked() == 0, "the menu starts closed and the pad is not paused");
    port_menu_handle_event(&f1);
    check(port_menu_is_open() == 1 && port_input_blocked() == 1, "F1 opens the menu and pauses the game's pad");
    key(SDL_SCANCODE_SPACE, true);
    check(read_pad().button == 0, "with the menu open the game does not see Space");
    key(SDL_SCANCODE_SPACE, false);
    port_menu_handle_event(&f1_repeat);
    check(port_menu_is_open() == 1, "a key repeat does not toggle");
    port_menu_handle_event(&f1);
    check(port_menu_is_open() == 0 && port_input_blocked() == 0, "F1 closes it again and the pad is back");
    key(SDL_SCANCODE_SPACE, true);
    check(read_pad().button == PAD_BUTTON_A, "with the menu closed Space is A again");
    key(SDL_SCANCODE_SPACE, false);

    /* menu.block_input off: the menu opens but the game keeps its pad */
    port_settings_set_int("menu.block_input", 0);
    port_menu_set_open(1);
    key(SDL_SCANCODE_SPACE, true);
    check(port_input_blocked() == 0 && read_pad().button == PAD_BUTTON_A, "with menu.block_input off the pad stays with the game");
    key(SDL_SCANCODE_SPACE, false);
    port_menu_set_open(0);
    port_settings_reset("menu.block_input");

    /* a text field: ImGui wants the keyboard, so Enter must not become START */
    port_menu_test_force_text_input(1);
    key(SDL_SCANCODE_RETURN, true);
    check(read_pad().button == 0, "while a text field has the keyboard, Enter does not reach the game as START");
    port_menu_handle_event(&f1);
    check(port_menu_is_open() == 0, "and the menu key does not toggle while typing");
    key(SDL_SCANCODE_RETURN, false);
    port_menu_test_force_text_input(0);
    key(SDL_SCANCODE_RETURN, true);
    check((read_pad().button & PAD_BUTTON_START) != 0, "with the field gone, Enter is START again");
    key(SDL_SCANCODE_RETURN, false);

    /* rebinding the menu key */
    port_settings_set_string("menu.toggle_key", "F2");
    port_menu_handle_event(&f1);
    check(port_menu_is_open() == 0, "after rebinding to F2, F1 does nothing");
    port_menu_handle_event(&f2);
    check(port_menu_is_open() == 1, "and F2 opens the menu");
    port_menu_handle_event(&f2);
    port_settings_reset("menu.toggle_key");
}

static void test_script_and_hold(void)
{
    char err[200];
    static const int pressed_a[] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    static const double secs_a[] = { 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30.,
                                     1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30.,
                                     1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30., 1 / 30. };
    int pressed_b[80];
    double secs_b[80];
    int i;

    check(port_menu_set_script("10:open,20:tab=audio,40:key=F1,45:key=Down:up,50:capture=a:kb,55:cancel,70:close", err, sizeof(err)) == 0,
          "a menu script with open, tab, key, capture and close parses");
    check(port_menu_set_script("10:tab=nothing", err, sizeof(err)) == -1, "an unknown tab is refused");
    check(port_menu_set_script("10:bogus", err, sizeof(err)) == -1, "an unknown op is refused");
    check(port_menu_set_script("open", err, sizeof(err)) == -1, "an item without FRAME: is refused");
    check(port_menu_set_script("10:capture=zz:kb", err, sizeof(err)) == -1, "an unknown binding slot is refused");
    check(port_menu_set_script("10:key=NoSuchKey", err, sizeof(err)) == -1, "an unknown key name is refused");
    port_menu_set_script("", err, sizeof(err));

    check(port_menu_test_back_hold(pressed_a, secs_a, 36) == 1, "holding Back for 1.2 s fires the shortcut once");
    check(port_menu_test_back_hold(pressed_a, secs_a, 28) == 0, "holding it for 0.93 s does not");
    for (i = 0; i < 80; i++) {
        pressed_b[i] = (i < 35 || i >= 40) ? 1 : 0; /* held, released for five steps, held again */
        secs_b[i] = 1 / 30.;
    }
    check(port_menu_test_back_hold(pressed_b, secs_b, 80) == 2, "release and hold again: it fires a second time");
}

static void test_debug_and_card(void)
{
    port_debug_set(PORT_DBG_TRACE_UI, 1);
    check(port_debug(PORT_DBG_TRACE_UI) == 1, "a trace switch can be turned on while running");
    port_debug_set(PORT_DBG_TRACE_UI, 0);
    port_debug_set(PORT_DBG_TRACE_SND, 2);
    check(port_debug(PORT_DBG_TRACE_SND) == 2 && port_snd_trace() == 2, "an integer trace switch takes its level and the sound host sees it");
    port_debug_set(PORT_DBG_TRACE_SND, 0);
    check(port_snd_trace() == 0, "and turns off again");
    check(port_debug_switch(PORT_DBG_COUNT - 1) != NULL && port_debug_restart_count() > 0, "the restart-only switches are listed");

    if (port_card_directory()[0] != '\0') {
        char path[512];
        char dir[512];
        size_t i, n;

        snprintf(dir, sizeof(dir), "%s", port_card_directory());
        for (i = 0; dir[i] != '\0'; i++) {
            if (dir[i] == '\\') dir[i] = '/';
        }
        port_card_slot_a_path(path, (int)sizeof(path));
        for (i = 0; path[i] != '\0'; i++) {
            if (path[i] == '\\') path[i] = '/';
        }
        n = strlen(dir);
        check(strncmp(path, dir, n) == 0, "the memory card is inside card.dir (not Aurora's default folder)");
    }
}

/*
 * The gamepad paths, with an SDL virtual gamepad (SDL_AttachVirtualJoystick): Aurora sees it as a controller on port 0, the
 * bindings of the settings are applied to it, a rebind captures its buttons, its deadzone follows the settings and the menu's
 * Back-button shortcut sees it. No hardware needed; what is not covered is a real device's own mapping and rumble.
 */
static void vbutton(SDL_Joystick* joy, SDL_GamepadButton b, bool down)
{
    SDL_SetJoystickVirtualButton(joy, (int)b, down);
    aurora_update();
}

static void vaxis(SDL_Joystick* joy, SDL_GamepadAxis a, float v)
{
    SDL_SetJoystickVirtualAxis(joy, (int)a, (Sint16)(v * 32767.0f));
    aurora_update();
}

static void test_virtual_gamepad(void)
{
    SDL_VirtualJoystickDesc desc;
    SDL_JoystickID id;
    SDL_Joystick* joy;
    PADStatus st;
    int a = slot_index("a"), b = slot_index("b"), x = slot_index("x");
    char label[48];
    int is_default = 0;

    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Port selftest gamepad";
    aurora_set_background_input(true); /* the test window may not have the focus */
    id = SDL_AttachVirtualJoystick(&desc);
    joy = id != 0 ? SDL_OpenJoystick(id) : NULL;
    aurora_update();
    aurora_update();
    check(id != 0 && joy != NULL && PADCount() >= 1 && PADGetName(PAD_CHAN0) != NULL, "a virtual gamepad connects and is port 0's controller");
    if (joy == NULL || PADGetName(PAD_CHAN0) == NULL) {
        if (joy != NULL) {
            SDL_CloseJoystick(joy);
        }
        if (id != 0) {
            SDL_DetachVirtualJoystick(id);
        }
        aurora_set_background_input(false);
        return;
    }
    port_input_reset_defaults();
    port_input_begin_frame(0);
    check(strcmp(port_input_controller_name(), "Port selftest gamepad") == 0, "port_input_controller_name reports it");

    vbutton(joy, SDL_GAMEPAD_BUTTON_SOUTH, true);
    check(read_pad().button == PAD_BUTTON_A, "gamepad default: the south button is A");
    vbutton(joy, SDL_GAMEPAD_BUTTON_SOUTH, false);
    check(port_input_pad_label(a, label, sizeof(label), &is_default) == 1 && is_default == 1 && strcmp(label, "a") == 0,
          "the effective label of A is the controller's default ('a', default)");

    /* rebind A to the west button: X had it, so X takes the south button (a swap) */
    check(port_input_assign(a, 1, "x") != NULL && strcmp(port_settings_get_string("input.pad.a"), "x") == 0 &&
              strcmp(port_settings_get_string("input.pad.x"), "a") == 0,
          "a gamepad rebind swaps with the input that had the button");
    port_input_begin_frame(0);
    vbutton(joy, SDL_GAMEPAD_BUTTON_WEST, true);
    check(read_pad().button == PAD_BUTTON_A, "after the rebind the west button is A");
    vbutton(joy, SDL_GAMEPAD_BUTTON_WEST, false);
    vbutton(joy, SDL_GAMEPAD_BUTTON_SOUTH, true);
    check(read_pad().button == PAD_BUTTON_X, "and the south button is X");
    vbutton(joy, SDL_GAMEPAD_BUTTON_SOUTH, false);

    /* capture a gamepad button for B */
    port_menu_test_begin_capture(b, 0);
    vbutton(joy, SDL_GAMEPAD_BUTTON_NORTH, true);
    check(read_pad().button == 0, "while a gamepad rebind waits the press does not reach the game");
    vbutton(joy, SDL_GAMEPAD_BUTTON_NORTH, false);
    port_menu_test_pump();
    check(port_menu_test_capturing() == 0 && strcmp(port_settings_get_string("input.pad.b"), "y") == 0,
          "the captured gamepad button is stored by its SDL name (north = 'y')");
    port_input_begin_frame(0);
    vbutton(joy, SDL_GAMEPAD_BUTTON_NORTH, true);
    check(read_pad().button == PAD_BUTTON_B, "and it works: the north button is B");
    vbutton(joy, SDL_GAMEPAD_BUTTON_NORTH, false);

    /* an axis for a trigger: the left trigger axis for L is the default; bind L to a button instead */
    port_input_assign(slot_index("l"), 1, "leftshoulder");
    port_input_begin_frame(0);
    vbutton(joy, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
    st = read_pad();
    check((st.button & PAD_TRIGGER_L) != 0 && st.triggerLeft > 100, "L bound to the left bumper (a digital L reads as a full analog press)");
    vbutton(joy, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false);

    /* deadzone */
    port_input_reset_defaults();
    port_input_begin_frame(0);
    vaxis(joy, SDL_GAMEPAD_AXIS_LEFTY, -0.55f); /* SDL's y is down: this is up */
    st = read_pad();
    check(st.stickY > 20, "a stick pushed to 55 percent moves the main stick with the default deadzone");
    port_settings_set_float("input.deadzone", 0.6f);
    port_input_begin_frame(0);
    st = read_pad();
    check(st.stickY == 0, "the same push is inside a 60 percent deadzone: the game sees nothing");
    port_settings_reset("input.deadzone");
    port_input_begin_frame(0);
    vaxis(joy, SDL_GAMEPAD_AXIS_LEFTY, 0.0f);
    check(port_input_pad_is_gamecube(0) == 0 && PADGetDeadZones(PAD_CHAN0) != NULL &&
              PADGetDeadZones(PAD_CHAN0)->stickDeadZone == (u16)(0.2441f * 32767.0f) &&
              PADGetDeadZones(PAD_CHAN0)->substickDeadZone == (u16)(0.2441f * 32767.0f),
          "an ordinary pad is not a GameCube controller and keeps the deadzones 0.2441 (input.deadzone, input.deadzone_c)");

    /* stick direction on a button: main stick up on the d-pad up button of the pad */
    port_input_assign(slot_index("lstick_up"), 1, "dpup");
    port_input_begin_frame(0);
    vbutton(joy, SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    st = read_pad();
    check(st.stickY > 100, "the main stick's up direction can be bound to a button of the pad");
    vbutton(joy, SDL_GAMEPAD_BUTTON_DPAD_UP, false);

    /* the menu's shortcut */
    check(port_menu_test_gamepad_back() == 0, "Back is not held");
    vbutton(joy, SDL_GAMEPAD_BUTTON_BACK, true);
    check(port_menu_test_gamepad_back() == 1, "the shortcut sees the gamepad's Back button held");
    vbutton(joy, SDL_GAMEPAD_BUTTON_BACK, false);

    (void)x;
    port_input_reset_defaults();
    port_input_begin_frame(0);
    SDL_CloseJoystick(joy);
    SDL_DetachVirtualJoystick(id);
    aurora_update();
    aurora_update();
    aurora_set_background_input(false);
    port_input_begin_frame(0);
    check(port_input_controller_name()[0] == '\0', "the controller is gone after it is detached");
}

/* A virtual joystick SDL classifies as a GameCube controller: the vendor and product of Nintendo's Wii U / Switch adapter. */
static SDL_JoystickID attach_pad(const char* name, Uint16 vendor, Uint16 product, SDL_Joystick** joy)
{
    SDL_VirtualJoystickDesc desc;
    SDL_JoystickID id;

    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.vendor_id = vendor;
    desc.product_id = product;
    desc.name = name;
    id = SDL_AttachVirtualJoystick(&desc);
    *joy = id != 0 ? SDL_OpenJoystick(id) : NULL;
    aurora_update();
    aurora_update();
    return id;
}

static void detach_pad(SDL_JoystickID id, SDL_Joystick* joy)
{
    if (joy != NULL) {
        SDL_CloseJoystick(joy);
    }
    if (id != 0) {
        SDL_DetachVirtualJoystick(id);
    }
    aurora_update();
    aurora_update();
}

/* The main stick X the game works with after its clamp (Aurora's PADClamp for a device), for an SDL axis value. */
static int game_stick_x(SDL_Joystick* joy, Sint16 sdl, int* status_x)
{
    PADStatus st;

    /* Back to the centre first: Aurora's bindings take a held axis again only when it moves after a deadzone change. */
    SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFTX, 0);
    aurora_update();
    SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFTX, sdl);
    aurora_update();
    st = read_pad();
    *status_x = st.stickX;
    port_PADClamp_one(&st);
    return st.stickX;
}

static int console_stick_x(int raw)
{
    PADStatus st[PAD_CHANMAX];
    int i;

    memset(st, 0, sizeof(st));
    for (i = 1; i < PAD_CHANMAX; i++) {
        st[i].err = PAD_ERR_NO_CONTROLLER;
    }
    st[0].stickX = (s8)raw;
    port_sdk_PADClamp(st);
    return st[0].stickX;
}

/*
 * A GameCube controller through an adapter (input.md "A GameCube controller through an adapter"): a virtual pad with the adapter's
 * vendor and product is SDL_GAMEPAD_TYPE_GAMECUBE and takes input.deadzone_gc / _gc_c (0.15) while an ordinary pad on another port
 * keeps 0.2441, also when they are plugged in while the game runs; the player's setting wins. Prints the raw-to-game table of input.md.
 */
static void test_gamecube_deadzone(void)
{
    SDL_Joystick* gjoy = NULL;
    SDL_Joystick* ojoy = NULL;
    SDL_JoystickID gid, oid;
    PADDeadZones* dz;
    const u16 gc = (u16)(0.15f * 32767.0f), std = (u16)(0.2441f * 32767.0f);
    int sx, v, r;

    aurora_set_background_input(true);
    port_input_reset_defaults();
    port_input_begin_frame(0);
    gid = attach_pad("Port selftest GameCube", 0x057E, 0x0337, &gjoy);
    check(gid != 0 && gjoy != NULL && SDL_GetGamepadTypeForID(gid) == SDL_GAMEPAD_TYPE_GAMECUBE,
          "a virtual pad with the adapter's vendor 057E and product 0337 is SDL_GAMEPAD_TYPE_GAMECUBE");
    port_input_begin_frame(0); /* plugged in while the game runs: the next frame gives it its deadzones */
    dz = PADGetDeadZones(PAD_CHAN0);
    check(port_input_pad_is_gamecube(0) == 1 && dz != NULL && dz->useDeadzones && dz->stickDeadZone == gc && dz->substickDeadZone == gc,
          "a GameCube controller on port 0 takes the GameCube deadzones (0.15 for both sticks)");
    oid = attach_pad("Port selftest gamepad 2", 0, 0, &ojoy);
    port_input_begin_frame(0);
    dz = PADGetDeadZones(PAD_CHAN1);
    check(oid != 0 && port_input_pad_is_gamecube(1) == 0 && dz != NULL && dz->stickDeadZone == std && dz->substickDeadZone == std &&
              PADGetDeadZones(PAD_CHAN0)->stickDeadZone == gc,
          "an ordinary pad plugged in next to it (port 1) keeps 0.2441, the GameCube controller on port 0 keeps 0.15");

    if (gjoy != NULL && port_input_pad_is_gamecube(0)) {
        game_stick_x(gjoy, (Sint16)(0.16f * 32767.0f), &sx);
        check(sx != 0, "GameCube controller: a push of 0.16 passes the 0.15 deadzone");
        game_stick_x(gjoy, (Sint16)(0.14f * 32767.0f), &sx);
        check(sx == 0, "GameCube controller: a push of 0.14 is inside it");
        port_settings_set_float("input.deadzone_gc", 0.3f);
        port_settings_set_float("input.deadzone_gc_c", 0.35f);
        port_input_begin_frame(0);
        dz = PADGetDeadZones(PAD_CHAN0);
        check(dz->stickDeadZone == (u16)(0.3f * 32767.0f) && dz->substickDeadZone == (u16)(0.35f * 32767.0f) &&
                  PADGetDeadZones(PAD_CHAN1)->stickDeadZone == std,
              "the player's GameCube deadzones win, and change only the GameCube controller");
        game_stick_x(gjoy, (Sint16)(0.25f * 32767.0f), &sx);
        check(sx == 0, "GameCube controller at 0.3: a push of 0.25 is inside it");
        port_settings_set_float("input.deadzone", 0.4f);
        port_input_begin_frame(0);
        check(PADGetDeadZones(PAD_CHAN0)->stickDeadZone == (u16)(0.3f * 32767.0f) &&
                  PADGetDeadZones(PAD_CHAN1)->stickDeadZone == (u16)(0.4f * 32767.0f),
              "input.deadzone changes the ordinary pad only");
        port_input_reset_defaults();
        port_input_begin_frame(0);
        check(PADGetDeadZones(PAD_CHAN0)->stickDeadZone == gc && PADGetDeadZones(PAD_CHAN0)->substickDeadZone == gc &&
                  PADGetDeadZones(PAD_CHAN1)->stickDeadZone == std && port_settings_get_float("input.deadzone_gc") == 0.15f,
              "reset to defaults: the GameCube deadzones are 0.15 again, the other pad's 0.2441");

        /* The table of input.md: a raw GameCube stick offset (SDL calibrates about +-100 raw onto the full axis), the SDL value, the
         * game's value after its clamp on the PC at 0.15 and at 0.2441, and the console's (the SDK's PADClamp of the raw offset). */
        printf("[selftest] deadzone table: raw | SDL s8 | PC 0.15 status/game | PC 0.2441 status/game | console\n");
        for (r = 10; r <= 100; r = r < 40 ? r + 1 : r == 40 ? 50 : r == 50 ? 100 : 101) {
            const Sint16 sdl = (Sint16)((r * 32767 + 50) / 100);
            int s15, g15, s24, g24;

            g15 = game_stick_x(gjoy, sdl, &s15);
            port_settings_set_float("input.deadzone_gc", 0.2441f);
            port_input_begin_frame(0);
            g24 = game_stick_x(gjoy, sdl, &s24);
            port_settings_reset("input.deadzone_gc");
            port_input_begin_frame(0);
            printf("[selftest] deadzone table: %d | %d | %d/%d | %d/%d | %d\n", r, (int)((sdl * 127 + 16383) / 32767), s15, g15, s24, g24,
                   console_stick_x(r));
        }
        v = game_stick_x(gjoy, 0, &sx);
        (void)v;
        check(console_stick_x(15) == 0 && console_stick_x(16) == 1, "the console's clamp: a raw 15 is 0, a raw 16 is 1");
    }

    detach_pad(oid, ojoy);
    detach_pad(gid, gjoy);

    /* The Nintendo Switch Online GameCube controller (057E:2073): a Switch Pro controller to SDL, told by vendor and product. */
    gid = attach_pad("Port selftest NSO GameCube", 0x057E, 0x2073, &gjoy);
    oid = attach_pad("Port selftest gamepad 3", 0, 0, &ojoy);
    port_input_begin_frame(0);
    dz = PADGetDeadZones(PAD_CHAN0);
    check(gid != 0 && port_input_pad_is_gamecube(0) == PORT_PAD_GAMECUBE_NSO && dz != NULL && dz->stickDeadZone == gc &&
              dz->substickDeadZone == gc,
          "the Switch Online GameCube controller (057E:2073) takes the GameCube deadzones (0.15)");
    dz = PADGetDeadZones(PAD_CHAN1);
    check(oid != 0 && port_input_pad_is_gamecube(1) == 0 && dz != NULL && dz->stickDeadZone == std && dz->substickDeadZone == std,
          "an ordinary pad next to it keeps 0.2441");
    if (gjoy != NULL && port_input_pad_is_gamecube(0)) {
        game_stick_x(gjoy, (Sint16)(0.16f * 32767.0f), &sx);
        check(sx != 0, "Switch Online GameCube controller: a push of 0.16 passes the 0.15 deadzone");
        game_stick_x(gjoy, 0, &sx);
    }
    detach_pad(oid, ojoy);
    detach_pad(gid, gjoy);
    port_input_reset_defaults();
    port_input_begin_frame(0);
    aurora_set_background_input(false);
    check(port_input_controller_name()[0] == '\0', "both pads are gone after they are detached");
}

int port_selftest_menu(void)
{
    char tmp[600];
    char orig[600];
    char temp[600];

    failures = 0;
    if (!port_fs_temp_dir(temp, sizeof(temp))) { /* the temp folder (TEMP; TMPDIR or /tmp), never the current folder */
        snprintf(temp, sizeof(temp), ".");
    }
    snprintf(orig, sizeof(orig), "%s", port_settings_path());
    snprintf(tmp, sizeof(tmp), "%s/fbk_selftest_menu.ini", temp);
    remove(tmp);
    port_settings_set_path(tmp); /* the test writes its own file, never the one the run was given */
    test_settings_file(tmp);
    test_gains();
    test_bindings(tmp);
    test_capture();
    test_open_and_capture();
    test_virtual_gamepad();
    test_gamecube_deadzone();
    test_script_and_hold();
    test_debug_and_card();
    port_settings_set_path(orig);
    remove(tmp);
    return failures;
}
