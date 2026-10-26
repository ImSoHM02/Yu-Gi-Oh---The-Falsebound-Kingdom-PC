/*
 * Mouse support of the PC port: the device layer. See port_mouse.h and port/docs/mouse.md.
 *
 * An Aurora input layer sits just below the game's PAD layer (aurora.pad, priority 0) and far below Dear ImGui (200), so a click on
 * the settings menu never reaches the game and a rebind in progress takes the next mouse button for itself. The layer only records:
 * the pointer position, the buttons, the wheel and the drag. Once per game tick port_mouse_begin_frame turns that into what the game
 * will see (buttons as pad buttons, wheel and drag as trigger and C stick values), and port_PADRead adds it to the pad.
 */
#include "port_mouse.h"

#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/input.hpp>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "port_debug.h"
#include "port_display.h"
#include "port_input.h"
#include "port_settings.h"

#ifdef _WIN32
#define port_stricmp _stricmp
#else
#include <strings.h>
#define port_stricmp strcasecmp
#endif

namespace {

using aurora::input::EventResult;
using aurora::input::InputEvent;
using aurora::input::InputSource;
using aurora::input::PointerMode;

// PADButton bits (dolphin/pad.h); the port's menu library does not see the decomp's headers.
constexpr unsigned kPadZ = 0x0010, kPadR = 0x0020, kPadL = 0x0040, kPadA = 0x0100, kPadB = 0x0200, kPadX = 0x0400, kPadY = 0x0800,
                   kPadStart = 0x1000;
constexpr unsigned kPadLeft = 0x0001, kPadRight = 0x0002, kPadDown = 0x0004, kPadUp = 0x0008;

// What the game reads from a stick axis is not what the PAD source says: Aurora's PADClamp (called on the host where the console's PadClamp
// cut the value) takes `min` = 15 off, maps the rest, 0..112, linearly onto 0..max (72 for the main stick, 59 for the C stick) and rounds down
// (measured through the autoplay state line's stk=, port/docs/mouse.md). The raw value that comes out as `e` is 15 + ceil(e * 112 / max).
constexpr int kStickMin = 15, kStickMaxMain = 72, kStickMaxC = 59;

int stick_raw(int e, int max)
{
    if (e == 0) {
        return 0;
    }
    const int raw = kStickMin + (int)std::ceil((float)std::abs(e) * (float)(127 - kStickMin) / (float)max);

    return e > 0 ? raw : -raw;
}

// The battle camera (effect.c battle_turn_step, phases 5 and 8): the main stick's Y moves the camera's depth by 4 * stick / 72 units a tick; the
// D-pad steps it through a grid of viewpoints, one step for each press (an edge: a press is followed by a tick of release).
constexpr float kBattleZoomPerNotch = 24.0f; // camera depth units for one wheel notch
constexpr float kBattleDepthPerTick = 4.0f;  // the most the game applies in a tick (stick 72)
constexpr float kBattleStepShare = 0.05f;    // a drag of this share of the window's width is one camera step (at least 32 pixels)
constexpr int kButtons = 5;                  // left, middle, right, side 1 (SDL's X1), side 2 (X2)

const char* const kButtonNames[] = {"none", "a", "b", "x", "y", "z", "l", "r", "start", nullptr};
constexpr unsigned kButtonBits[] = {0, kPadA, kPadB, kPadX, kPadY, kPadZ, kPadL, kPadR, kPadStart};
const char* const kCursorNames[] = {"show", "auto", "hide", nullptr};

const PortSettingDef kSettings[] = {
    {"mouse.enabled", PORT_SETTING_BOOL, "Mouse", "Use the mouse in the game (experimental)", 0, 0, nullptr, 0, 0, 0, 0, nullptr,
     "EXPERIMENTAL, off by default (port/docs/mouse.md). The mouse places the map cursor, selects menu items under the pointer, clicks press pad buttons and the wheel zooms the map. Not every screen follows the mouse yet. --mouse or PORT_MOUSE=1 turns it on for a run, --no-mouse or PORT_MOUSE=0 off"},
    {"mouse.cursor", PORT_SETTING_ENUM, "Mouse", "System pointer", 0, 0, nullptr, 0, 0, 0, 0, kCursorNames,
     "show: always visible; auto: hidden after two seconds without moving; hide: never shown over the game (the menu always shows it)"},
    {"mouse.left", PORT_SETTING_ENUM, "Mouse", "Left button", 1, 0, nullptr, 0, 0, 0, 0, kButtonNames,
     "the pad button a left click presses (a button bound to Mouse 1 in the Controls table works on its own and replaces this)"},
    {"mouse.right", PORT_SETTING_ENUM, "Mouse", "Right button", 2, 0, nullptr, 0, 0, 0, 0, kButtonNames,
     "the pad button a right click presses"},
    {"mouse.middle", PORT_SETTING_ENUM, "Mouse", "Middle button", 4, 0, nullptr, 0, 0, 0, 0, kButtonNames,
     "the pad button a middle click presses (Y: the info of the unit under the pointer on the map, the info button of the menus); on the map "
     "holding it and moving turns the camera instead, and a click that moved is not a press"},
    {"mouse.hover_select", PORT_SETTING_BOOL, "Mouse", "Menus follow the pointer", 1, 0, nullptr, 0, 0, 0, 0, nullptr,
     "in menus that have an item layout the port knows, the item under the pointer is selected; a click then confirms it"},
    {"mouse.edge_pan", PORT_SETTING_BOOL, "Mouse", "Scroll the map at the screen edge", 1, 0, nullptr, 0, 0, 0, 0, nullptr,
     "the map scrolls while the pointer is within a few percent of the window's edge"},
    {"mouse.edge_pan_speed", PORT_SETTING_FLOAT, "Mouse", "Edge scroll speed", 0, 1.0f, nullptr, 0, 0, 0.25f, 3.0f, nullptr,
     "1 is about the speed of the main stick at full travel"},
    {"mouse.wheel_zoom", PORT_SETTING_BOOL, "Mouse", "Wheel zooms the map", 1, 0, nullptr, 0, 0, 0, 0, nullptr,
     "the wheel moves the map camera in and out (the game's L and R triggers)"},
    {"mouse.zoom_step", PORT_SETTING_FLOAT, "Mouse", "Zoom per wheel notch", 0, 40.0f, nullptr, 0, 0, 10.0f, 120.0f, nullptr,
     "map camera distance per notch (the camera's range is 100 to 700, it starts at 300)"},
    {"mouse.drag_rotate", PORT_SETTING_BOOL, "Mouse", "Middle drag turns the map camera and the monster previews", 1, 0, nullptr, 0, 0, 0, 0, nullptr,
     "holding the middle button and moving turns and tilts the map camera and the 3D monster in Team Make Up (the C stick)"},
    {"mouse.rotate_speed", PORT_SETTING_FLOAT, "Mouse", "Camera turn speed", 0, 1.0f, nullptr, 0, 0, 0.25f, 3.0f, nullptr, nullptr},
    {"mouse.battle_camera", PORT_SETTING_BOOL, "Mouse", "Wheel and middle drag move the battle camera", 1, 0, nullptr, 0, 0, 0, 0, nullptr,
     "in a battle's command menu the wheel zooms the camera (the main stick) and holding the middle button and dragging steps it to the next "
     "viewpoint (the D-pad); while a target is chosen a sideways drag steps the view"},
    {"mouse.x1", PORT_SETTING_ENUM, "Mouse", "Side button 1 (back)", 3, 0, nullptr, 0, 0, 0, 0, kButtonNames,
     "the pad button the first side button presses (X: queue a unit in the map's unit list, mark an item in a shop). A button bound to Mouse4 "
     "in the Controls table replaces this"},
    {"mouse.x2", PORT_SETTING_ENUM, "Mouse", "Side button 2 (forward)", 8, 0, nullptr, 0, 0, 0, 0, kButtonNames,
     "the pad button the second side button presses (START: pause on the map). A button bound to Mouse5 in the Controls table replaces this"},
};

struct Options {
    unsigned generation = ~0u;
    bool enabled = true;
    int cursor = 0;
    unsigned pad_bit[kButtons] = {kPadA, 0, kPadB, kPadX, kPadStart}; // left, middle, right, side 1, side 2 (the settings override these)
    bool bound[kButtons] = {}; // mouse button n is bound to a pad slot in the Controls table: the PAD layer handles it
    PortMouseOptions game{};
};

struct State {
    aurora::input::LayerId layer = aurora::input::kInvalidLayerId;
    aurora::input::SourceId test_source = aurora::input::kInvalidSourceId;
    Options opt;
    bool hermetic = false;
    bool blocked = false;
    // The pointer, in window units.
    bool present = false;
    float wx = 0.0f, wy = 0.0f;
    bool moved = false;
    unsigned serial = 0; // counts moves and button presses: a consumer that compares it sees every one, whoever takes `moved`
    unsigned presses = 0; // left button down edges
    unsigned right_presses = 0; // right button down edges
    // Buttons: left, middle, right, side 1, side 2.
    PortMouseButtonState btn[kButtons] = {};
    // Wheel (notches, positive = away from the user) and drag (window units) waiting to be turned into pad values.
    float wheel = 0.0f;
    float menu_wheel = 0.0f; // the same notches for the menus (lists scroll), taken by port_mouse_take_menu_wheel
    float zoom_budget = 0.0f; // camera distance units still to apply
    float battle_zoom_budget = 0.0f; // the battle camera's depth units still to apply
    int step_gap = 0;         // ticks of release the battle camera's D-pad needs before the next step
    float drag_dx = 0.0f, drag_dy = 0.0f;
    float mid_travel = 0.0f; // window units the pointer moved while the middle button was down: a click is a press, a drag turns the camera
    int mid_clicks = 0;      // middle clicks (down and up without a drag) waiting to be shown
    // What the game sees this tick.
    unsigned short overlay_buttons = 0;
    signed char overlay_sx = 0, overlay_sy = 0;
    signed char overlay_cx = 0, overlay_cy = 0;
    unsigned char overlay_tl = 0, overlay_tr = 0;
    unsigned events_seen = 0;
};

State g;

bool trace()
{
    return port_debug(PORT_DBG_TRACE_MOUSE) != 0;
}

void read_options()
{
    if (g.opt.generation == port_settings_generation()) {
        return;
    }
    Options& o = g.opt;

    o.generation = port_settings_generation();
    o.enabled = port_settings_get_int("mouse.enabled") != 0;
    o.cursor = port_settings_get_int("mouse.cursor");
    o.pad_bit[0] = kButtonBits[port_settings_get_int("mouse.left")];
    o.pad_bit[2] = kButtonBits[port_settings_get_int("mouse.right")];
    o.pad_bit[1] = kButtonBits[port_settings_get_int("mouse.middle")];
    o.pad_bit[3] = kButtonBits[port_settings_get_int("mouse.x1")];
    o.pad_bit[4] = kButtonBits[port_settings_get_int("mouse.x2")];
    for (bool& b : o.bound) {
        b = false;
    }
    // A pad slot bound to a mouse button (Controls tab, "Mouse 1" is the left button, 2 the middle, 3 the right) belongs to the PAD
    // layer, which sees the same events: this layer must not press a second button for it.
    for (int i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
        const PortInputSlot* s = port_input_slot(i);
        const char* v = s != nullptr ? port_settings_get_string(s->key_setting) : "";

        if (v != nullptr && port_stricmp(v, "Mouse1") == 0) o.bound[0] = true;
        if (v != nullptr && port_stricmp(v, "Mouse2") == 0) o.bound[1] = true;
        if (v != nullptr && port_stricmp(v, "Mouse3") == 0) o.bound[2] = true;
        if (v != nullptr && port_stricmp(v, "Mouse4") == 0) o.bound[3] = true;
        if (v != nullptr && port_stricmp(v, "Mouse5") == 0) o.bound[4] = true;
    }
    o.game.hover_select = port_settings_get_int("mouse.hover_select");
    o.game.edge_pan = port_settings_get_int("mouse.edge_pan");
    o.game.edge_pan_speed = port_settings_get_float("mouse.edge_pan_speed");
    o.game.wheel_zoom = port_settings_get_int("mouse.wheel_zoom");
    o.game.zoom_step = port_settings_get_float("mouse.zoom_step");
    o.game.drag_rotate = port_settings_get_int("mouse.drag_rotate");
    o.game.rotate_speed = port_settings_get_float("mouse.rotate_speed");
    o.game.battle_camera = port_settings_get_int("mouse.battle_camera");
}

void release_all()
{
    for (auto& b : g.btn) {
        b = {};
    }
    g.wheel = g.zoom_budget = g.battle_zoom_budget = g.drag_dx = g.drag_dy = g.menu_wheel = 0.0f;
    g.step_gap = 0;
    g.mid_clicks = 0;
}

int button_index(unsigned sdl_button)
{
    switch (sdl_button) {
    case SDL_BUTTON_LEFT: return 0;
    case SDL_BUTTON_MIDDLE: return 1;
    case SDL_BUTTON_RIGHT: return 2;
    case SDL_BUTTON_X1: return 3;
    case SDL_BUTTON_X2: return 4;
    default: return -1;
    }
}

EventResult on_event(const InputEvent& ev, void*)
{
    using aurora::input::InputSource;

    if (ev.source.kind != InputSource::Kind::Mouse) {
        return EventResult::Pass;
    }
    if (ev.payload.is<InputEvent::Cancelled>()) {
        release_all(); // the menu took the mouse, the window lost focus...: nothing stays held
        return EventResult::Pass;
    }
    if (g.hermetic && ev.source.origin == InputSource::Origin::Physical) {
        return EventResult::Pass; // a scripted or autoplay run: only injected events count
    }
    g.events_seen++;
    if (const auto* p = ev.payload.get_if<InputEvent::PointerChanged>()) {
        using Phase = InputEvent::PointerChanged::Phase;

        if (p->phase == Phase::Move) {
            if (!g.present || std::fabs(p->position.x - g.wx) >= 0.5f || std::fabs(p->position.y - g.wy) >= 0.5f) {
                g.moved = true;
                g.serial++;
            }
            if (g.btn[1].down) {
                g.drag_dx += p->delta.x;
                g.drag_dy += p->delta.y;
                g.mid_travel += std::fabs(p->delta.x) + std::fabs(p->delta.y);
            }
            g.wx = p->position.x;
            g.wy = p->position.y;
            g.present = true;
        } else if (p->phase == Phase::Down || p->phase == Phase::Up) {
            int i = button_index(p->button);

            if (!g.present || std::fabs(p->position.x - g.wx) >= 0.5f || std::fabs(p->position.y - g.wy) >= 0.5f) {
                g.moved = true;
                g.serial++;
            }
            g.wx = p->position.x;
            g.wy = p->position.y;
            g.present = true;
            if (i >= 0) {
                if (p->phase == Phase::Down) {
                    g.btn[i].down = 1;
                    g.btn[i].pending++;
                    if (i == 0) g.presses++;
                    if (i == 2) g.right_presses++;
                    if (i == 1) g.mid_travel = 0.0f;
                    g.moved = true; // a click places the pointer first (the game reads it a tick later)
                    g.serial++;
                } else {
                    if (i == 1 && g.btn[1].down && g.mid_travel < 6.0f) g.mid_clicks++;
                    g.btn[i].down = 0;
                }
                if (trace()) {
                    std::printf("[mouse] button %d %s at window (%.1f, %.1f)\n", p->button, p->phase == Phase::Down ? "down" : "up", p->position.x,
                                p->position.y);
                }
            }
        }
    } else if (const auto* s = ev.payload.get_if<InputEvent::Scroll>()) {
        g.wheel += -s->delta.y; // Aurora: positive = toward the user; here positive = away (up)
        g.menu_wheel = std::clamp(g.menu_wheel - s->delta.y, -64.0f, 64.0f);
        if (trace()) {
            std::printf("[mouse] wheel %.2f\n", -s->delta.y);
        }
    }
    return EventResult::Pass;
}

PointerMode pointer_mode(void*)
{
    if (g.hermetic || !g.opt.enabled) {
        return PointerMode::Visible;
    }
    switch (g.opt.cursor) {
    case 1: return PointerMode::AutoHide;
    case 2: return PointerMode::Hidden;
    default: return PointerMode::Visible;
    }
}

float window_w_h(float* w, float* h)
{
    int iw = 0, ih = 0;
    SDL_Window* win = aurora_get_window();

    if (win != nullptr) {
        SDL_GetWindowSize(win, &iw, &ih);
    }
    *w = (float)iw;
    *h = (float)ih;
    return ih > 0 ? (float)iw / (float)ih : 4.0f / 3.0f;
}

aurora::input::InputSource test_source()
{
    if (g.test_source == aurora::input::kInvalidSourceId) {
        g.test_source = aurora::input::create_source(InputSource::Kind::Mouse, "port.mouse.test").id;
    }
    auto src = aurora::input::find_source(g.test_source);
    return src.has_value() ? *src : InputSource{};
}

void inject(InputEvent::Payload payload)
{
    InputEvent ev;

    ev.source = test_source();
    ev.timestampNs = SDL_GetTicksNS();
    ev.payload = std::move(payload);
    aurora::input::inject(std::move(ev));
}

} // namespace

// ---- setup -------------------------------------------------------------------------------------------------------------------

extern "C" void port_mouse_define_settings(void)
{
    for (const PortSettingDef& d : kSettings) {
        port_settings_define(&d);
    }
}

extern "C" void port_mouse_reset_defaults(void)
{
    for (const PortSettingDef& d : kSettings) {
        port_settings_reset(d.key);
    }
}

extern "C" void port_mouse_init(void)
{
    if (g.layer != aurora::input::kInvalidLayerId) {
        return;
    }
    // Just below the PAD layer: the pad sees every mouse event first (Mouse 1 bound to a slot), this layer never consumes one.
    g.layer = aurora::input::register_layer({
        .label = "port.mouse",
        .priority = aurora::input::kGameLayerPriority - 1,
        .onEvent = on_event,
        .pointerMode = pointer_mode,
    });
}

extern "C" void port_mouse_shutdown(void)
{
    if (g.layer != aurora::input::kInvalidLayerId) {
        aurora::input::unregister_layer(g.layer);
        g.layer = aurora::input::kInvalidLayerId;
    }
}

extern "C" void port_mouse_set_hermetic(int on)
{
    g.hermetic = on != 0;
}

extern "C" int port_mouse_hermetic(void)
{
    return g.hermetic ? 1 : 0;
}

extern "C" void port_mouse_set_blocked(int blocked)
{
    blocked = blocked != 0;
    if (blocked == g.blocked) {
        return;
    }
    g.blocked = blocked;
    if (g.layer != aurora::input::kInvalidLayerId) {
        aurora::input::set_layer_enabled(g.layer, !blocked);
    }
    if (blocked) {
        release_all();
    }
}

extern "C" void port_mouse_handle_event(const struct AuroraEvent* event)
{
    if (event->type != AURORA_SDL_EVENT) {
        return;
    }
    switch (event->sdl.type) {
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (!g.hermetic) {
            g.present = false;
            if (trace()) {
                std::printf("[mouse] the pointer left the window\n");
            }
        }
        break;
    default:
        break;
    }
}

// ---- the mapping --------------------------------------------------------------------------------------------------------------

extern "C" int port_mouse_map_to_view(float wx, float wy, float win_w, float win_h, int aspect, float* vx, float* vy, float* a_out)
{
    const bool wide = aspect == PORT_ASPECT_WIDE;
    const bool stretch_policy = aspect == PORT_ASPECT_STRETCH || (wide && win_h > 0.0f && win_w / win_h > 4.0f / 3.0f + 0.01f);
    float a = 1.0f;
    float rx = 0.0f, ry = 0.0f, rw = win_w, rh = win_h;

    if (win_w <= 0.0f || win_h <= 0.0f) {
        *vx = *vy = 0.0f;
        if (a_out != nullptr) *a_out = 1.0f;
        return 0;
    }
    if (!stretch_policy) { // FIT: the largest 4:3 rectangle, centred
        if (win_w * 3.0f >= win_h * 4.0f) {
            rh = win_h;
            rw = win_h * 4.0f / 3.0f;
            rx = (win_w - rw) * 0.5f;
        } else {
            rw = win_w;
            rh = win_w * 3.0f / 4.0f;
            ry = (win_h - rh) * 0.5f;
        }
    } else if (wide) {
        a = (4.0f / 3.0f) * win_h / win_w;
    }
    float u = (wx - rx) / rw;
    float v = (wy - ry) / rh;
    const int inside = u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;

    u = std::clamp(u, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    *vx = (2.0f * u - 1.0f) * 320.0f / a;
    *vy = (1.0f - 2.0f * v) * 240.0f;
    if (a_out != nullptr) *a_out = a;
    return inside;
}

extern "C" int port_mouse_view_to_window(float vx, float vy, float win_w, float win_h, int aspect, float* wx, float* wy)
{
    const bool wide = aspect == PORT_ASPECT_WIDE;
    const bool stretch_policy = aspect == PORT_ASPECT_STRETCH || (wide && win_h > 0.0f && win_w / win_h > 4.0f / 3.0f + 0.01f);
    float a = 1.0f;
    float rx = 0.0f, ry = 0.0f, rw = win_w, rh = win_h;

    if (win_w <= 0.0f || win_h <= 0.0f) {
        *wx = *wy = 0.0f;
        return 0;
    }
    if (!stretch_policy) {
        if (win_w * 3.0f >= win_h * 4.0f) {
            rh = win_h;
            rw = win_h * 4.0f / 3.0f;
            rx = (win_w - rw) * 0.5f;
        } else {
            rw = win_w;
            rh = win_w * 3.0f / 4.0f;
            ry = (win_h - rh) * 0.5f;
        }
    } else if (wide) {
        a = (4.0f / 3.0f) * win_h / win_w;
    }
    const float u = (vx * a / 320.0f + 1.0f) * 0.5f;
    const float v = (1.0f - vy / 240.0f) * 0.5f;

    *wx = rx + u * rw;
    *wy = ry + v * rh;
    return u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;
}

// ---- buttons ------------------------------------------------------------------------------------------------------------------

extern "C" int port_mouse_button_tick(PortMouseButtonState* b, int hold)
{
    if (b->shown) {
        if (b->pending > 0) {
            b->shown = 0; // a tick of release between two presses
        } else {
            b->shown = b->down ? 1 : 0;
        }
    } else if (hold) {
        b->shown = 0;
    } else if (b->pending > 0) {
        b->pending--;
        b->shown = 1;
    } else {
        b->shown = b->down ? 1 : 0;
    }
    return b->shown;
}

// ---- the tick ------------------------------------------------------------------------------------------------------------------

extern "C" void port_mouse_begin_frame(int game_frame, const PortMouseTickContext* ctx)
{
    PortMouseTickContext none = {};
    const PortMouseTickContext& c = ctx != nullptr ? *ctx : none;
    unsigned buttons = 0;
    int cx = 0, cy = 0, sy = 0, tl = 0, tr = 0;

    read_options();
    g.overlay_buttons = 0;
    g.overlay_sx = g.overlay_sy = 0;
    g.overlay_cx = g.overlay_cy = 0;
    g.overlay_tl = g.overlay_tr = 0;
    if (!g.opt.enabled || g.blocked) {
        for (auto& b : g.btn) {
            b.pending = 0;
            b.shown = 0;
        }
        g.wheel = g.zoom_budget = g.battle_zoom_budget = g.drag_dx = g.drag_dy = g.menu_wheel = 0.0f;
        g.step_gap = 0;
        g.mid_clicks = 0;
        return;
    }
    // Where the middle button turns the map camera (or steps the battle camera), a click that did not move is the button and a press that
    // moved is the drag: the press happens when it is released (so that turning the camera over a unit does not open its info).
    const bool battle_drag = (c.battle_steps_h || c.battle_steps_v) && g.opt.game.battle_camera;
    const bool map_drag = c.rotate_active && g.opt.game.drag_rotate;
    const bool mid_deferred = (map_drag || battle_drag) && g.opt.pad_bit[1] != 0 && !g.opt.bound[1];

    if (!mid_deferred) {
        g.mid_clicks = 0;
    }
    for (int i = 0; i < kButtons; i++) {
        int down = port_mouse_button_tick(&g.btn[i], c.hold_press);

        if (i == 1 && mid_deferred) {
            down = 0;
            if (g.mid_clicks > 0 && !c.hold_press) {
                buttons |= g.opt.pad_bit[1];
                g.mid_clicks--;
            }
        }
        if (down && !g.opt.bound[i]) {
            if (i == 0 && c.suppress_left) {
                // the pointer is on nothing a click could mean: the press is consumed
            } else if (i == 0 && c.click_bits != 0) {
                buttons |= c.click_bits;
            } else if (i == 2 && c.right_bits != 0) {
                buttons |= c.right_bits;
            } else {
                buttons |= g.opt.pad_bit[i];
            }
            if (i == 0 && c.click_start) {
                buttons |= kPadStart;
            }
        }
    }
    // The wheel: map camera distance, through the analog triggers. The game moves the camera by 0.1 * (R - L) per tick, after its
    // PADClamp (HSD_PadRenewStatus) took 30 off a trigger and cut it at 180: a trigger of 30 + e is e. So at most 150 = 15 distance
    // units a tick.
    const float notches = g.wheel;

    g.wheel = 0.0f;
    if (c.zoom_active && g.opt.game.wheel_zoom) {
        g.zoom_budget += notches * g.opt.game.zoom_step;
        g.zoom_budget = std::clamp(g.zoom_budget, -700.0f, 700.0f);
        const float take = std::clamp(g.zoom_budget, -15.0f, 15.0f);
        const int e = (int)std::lround(take * 10.0f); // effective trigger units

        g.zoom_budget -= (float)e * 0.1f;
        if (e > 0) tl = e + 30;      // wheel away = zoom in = L
        else if (e < 0) tr = -e + 30;
    } else {
        g.zoom_budget = 0.0f;
    }
    // The battle camera's zoom: the main stick's Y, 4 * stick / 72 depth units a tick; the wheel away (zoom in) is stick up.
    if (c.battle_zoom_active && g.opt.game.battle_camera) {
        g.battle_zoom_budget = std::clamp(g.battle_zoom_budget + notches * kBattleZoomPerNotch, -400.0f, 400.0f);
        const float take = std::clamp(g.battle_zoom_budget, -kBattleDepthPerTick, kBattleDepthPerTick);
        const int e = (int)std::lround(take * ((float)kStickMaxMain / kBattleDepthPerTick)); // stick units as the game reads them, at most 72

        g.battle_zoom_budget -= (float)e * (kBattleDepthPerTick / (float)kStickMaxMain);
        sy = stick_raw(e, kStickMaxMain);
    } else {
        g.battle_zoom_budget = 0.0f;
    }
    // A middle-button drag: the C stick turns (x, yaw 0.002 per unit) and tilts (y, pitch 0.0025 per unit) the map camera: 0.004 radians a
    // pixel is e = 2 (yaw) and 1.6 (pitch) units a pixel, at most 59 (the C stick's full travel as the game reads it).
    if (map_drag && c.rotate_active && g.btn[1].down) {
        const float k = 2.0f * g.opt.game.rotate_speed;
        const float ky = 1.6f * g.opt.game.rotate_speed;
        const int ex = (int)std::clamp(std::lround(g.drag_dx * k), -(long)kStickMaxC, (long)kStickMaxC);
        const int ey = (int)std::clamp(std::lround(-g.drag_dy * ky), -(long)kStickMaxC, (long)kStickMaxC);

        g.drag_dx -= (float)ex / k;
        g.drag_dy += (float)ey / ky;
        g.drag_dx = std::clamp(g.drag_dx, -60.0f, 60.0f); // do not keep a long tail after a fast flick
        g.drag_dy = std::clamp(g.drag_dy, -60.0f, 60.0f);
        cx = stick_raw(ex, kStickMaxC);
        cy = stick_raw(ey, kStickMaxC);
    } else if (battle_drag && g.btn[1].down) {
        // The battle camera steps through a grid of viewpoints with the D-pad (an edge each): a drag of a twentieth of the window's width
        // is one step in the direction of the drag, then a tick of release, so a long drag steps again and again.
        float ww = 0.0f, wh = 0.0f;

        window_w_h(&ww, &wh);
        const float step_px = std::max(32.0f, kBattleStepShare * ww);

        if (g.step_gap > 0) {
            g.step_gap--;
        } else {
            const float ax = c.battle_steps_h ? std::fabs(g.drag_dx) : 0.0f;
            const float ay = c.battle_steps_v ? std::fabs(g.drag_dy) : 0.0f;

            if (ax >= step_px && ax >= ay) {
                buttons |= g.drag_dx > 0.0f ? kPadRight : kPadLeft;
                g.drag_dx += g.drag_dx > 0.0f ? -step_px : step_px;
                g.step_gap = 1;
            } else if (ay >= step_px) {
                buttons |= g.drag_dy > 0.0f ? kPadDown : kPadUp; // window y grows downwards
                g.drag_dy += g.drag_dy > 0.0f ? -step_px : step_px;
                g.step_gap = 1;
            }
        }
        g.drag_dx = std::clamp(g.drag_dx, -2.0f * step_px, 2.0f * step_px); // no long tail after a fast flick
        g.drag_dy = std::clamp(g.drag_dy, -2.0f * step_px, 2.0f * step_px);
    } else {
        g.drag_dx = g.drag_dy = 0.0f;
        g.step_gap = 0;
    }
    g.overlay_buttons = (unsigned short)buttons;
    g.overlay_sy = (signed char)sy;
    g.overlay_cx = (signed char)cx;
    g.overlay_cy = (signed char)cy;
    g.overlay_tl = (unsigned char)tl;
    g.overlay_tr = (unsigned char)tr;
    if (trace() && (buttons != 0 || cx != 0 || cy != 0 || sy != 0 || tl != 0 || tr != 0)) {
        std::printf("[mouse] frame %d: pad buttons %04X stick y %d c-stick %d,%d triggers %d,%d%s\n", game_frame, buttons, sy, cx, cy, tl, tr,
                    c.hold_press ? " (new presses held back one tick)" : "");
    }
}

extern "C" void port_mouse_pad_overlay(unsigned short* buttons, signed char* stick_x, signed char* stick_y, signed char* cstick_x,
                                        signed char* cstick_y, unsigned char* trigger_l, unsigned char* trigger_r)
{
    (void)stick_x; // the mouse has no use for the main stick's X
    *buttons |= g.overlay_buttons;
    if (std::abs((int)g.overlay_sy) > std::abs((int)*stick_y)) *stick_y = g.overlay_sy;
    if (std::abs((int)g.overlay_cx) > std::abs((int)*cstick_x)) *cstick_x = g.overlay_cx;
    if (std::abs((int)g.overlay_cy) > std::abs((int)*cstick_y)) *cstick_y = g.overlay_cy;
    if (g.overlay_tl > *trigger_l) *trigger_l = g.overlay_tl;
    if (g.overlay_tr > *trigger_r) *trigger_r = g.overlay_tr;
}

// ---- state for the game side ----------------------------------------------------------------------------------------------------

extern "C" void port_mouse_view(PortMouseView* out)
{
    float w = 0.0f, h = 0.0f;

    read_options();
    window_w_h(&w, &h);
    *out = {};
    out->enabled = g.opt.enabled && !g.blocked;
    out->present = g.present && w > 0.0f;
    out->win_w = w;
    out->win_h = h;
    out->moved = g.moved;
    out->serial = g.serial;
    out->presses = g.presses;
    out->right_presses = g.right_presses;
    out->left = g.btn[0].down;
    out->middle = g.btn[1].down;
    out->right = g.btn[2].down;
    out->a = 1.0f;
    out->on_picture = port_mouse_map_to_view(g.wx, g.wy, w, h, (int)port_display_aspect(), &out->x, &out->y, &out->a);
}

extern "C" int port_mouse_take_moved(void)
{
    const int m = g.moved ? 1 : 0;

    g.moved = false;
    return m;
}

extern "C" int port_mouse_take_menu_wheel(void)
{
    const int n = (int)g.menu_wheel; // truncates toward zero

    g.menu_wheel -= (float)n;
    return n;
}

extern "C" void port_mouse_options(PortMouseOptions* out)
{
    read_options();
    *out = g.opt.game;
}

extern "C" void port_mouse_window_size(float* w, float* h)
{
    window_w_h(w, h);
}

// ---- injection ------------------------------------------------------------------------------------------------------------------

extern "C" void port_mouse_inject_move(float wx, float wy)
{
    InputEvent::PointerChanged p;

    p.phase = InputEvent::PointerChanged::Phase::Move;
    p.position = {wx, wy};
    p.delta = {g.present ? wx - g.wx : 0.0f, g.present ? wy - g.wy : 0.0f};
    inject(p);
}

extern "C" void port_mouse_inject_button(int button, int down)
{
    InputEvent::PointerChanged p;

    p.phase = down ? InputEvent::PointerChanged::Phase::Down : InputEvent::PointerChanged::Phase::Up;
    p.position = {g.wx, g.wy};
    p.button = (uint8_t)button;
    inject(p);
}

extern "C" void port_mouse_inject_wheel(float notches)
{
    InputEvent::Scroll s;

    s.position = {g.wx, g.wy};
    s.delta = {0.0f, -notches};
    inject(s);
}

extern "C" void port_mouse_inject_move_permille(int mx, int my)
{
    float w = 0.0f, h = 0.0f;

    window_w_h(&w, &h);
    port_mouse_inject_move(w * (float)mx / 1000.0f, h * (float)my / 1000.0f);
}

extern "C" void port_mouse_inject_move_view(float vx, float vy)
{
    float w = 0.0f, h = 0.0f, wx = 0.0f, wy = 0.0f;

    window_w_h(&w, &h);
    port_mouse_view_to_window(vx, vy, w, h, (int)port_display_aspect(), &wx, &wy);
    port_mouse_inject_move(wx, wy);
}

// ---- self test hooks ----------------------------------------------------------------------------------------------------------

extern "C" void port_mouse_test_reset(void)
{
    release_all();
    g.present = false;
    g.moved = false;
    g.wx = g.wy = 0.0f;
    g.serial = 0;
    g.presses = 0;
    g.right_presses = 0;
    g.overlay_buttons = 0;
    g.overlay_sx = g.overlay_sy = 0;
    g.overlay_cx = g.overlay_cy = 0;
    g.overlay_tl = g.overlay_tr = 0;
    g.opt.generation = ~0u;
    g.events_seen = 0;
}

extern "C" unsigned port_mouse_test_event_count(void)
{
    return g.events_seen;
}

extern "C" void port_mouse_test_peek(unsigned short* buttons, signed char* cx, signed char* cy, unsigned char* tl, unsigned char* tr)
{
    *buttons = g.overlay_buttons;
    *cx = g.overlay_cx;
    *cy = g.overlay_cy;
    *tl = g.overlay_tl;
    *tr = g.overlay_tr;
}

extern "C" void port_mouse_test_peek_stick(signed char* sx, signed char* sy)
{
    *sx = g.overlay_sx;
    *sy = g.overlay_sy;
}

extern "C" void port_mouse_test_reconcile(void)
{
    aurora::input::reconcile();
}

extern "C" int port_mouse_test_pointer_mode(void)
{
    read_options();
    switch (pointer_mode(nullptr)) {
    case PointerMode::Visible: return 1;
    case PointerMode::AutoHide: return 2;
    case PointerMode::Hidden: return 3;
    default: return 0;
    }
}
