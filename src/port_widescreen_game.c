/*
 * The places where game code tests whether something is on the screen against the 4:3 picture (port/docs/display.md,
 * "Culling"). The view of a widescreen display is wider than the 4:3 rectangle that the game's tests know (x in -320..320
 * after the projection with focal length 633), so a model or a unit that is inside the view but outside that rectangle would
 * be skipped, and appear when it crosses the old edge. Both tests below are widened by the display layer's factor
 * (port_display_wide_factor: the 4:3 picture's share of the screen width, 1 when nothing is widened).
 *
 * No decomp source is edited: model_host.c compiles model.c with math_world_to_view redirected to port_cull_project (its only
 * use there is model_is_in_view's visibility test), and port/CMakeLists.txt compiles unit_800060C8.c with map_sphere_visible redirected to
 * port_on_screen_wide.
 */
#include <dolphin/mtx.h>
#include <dolphin/types.h>

#include <game/camera.h>
#include <game/math.h>
#include <game/unit_80026718.h>

#include "port_display_gx.h"

/*
 * model_is_in_view (model.c) projects a model's bounding sphere with math_world_to_view and rejects it when it lies outside
 * +-320 by +-240 at focal length 633. Scaling the view-space x by the factor widens the accepted x range by 1/factor and
 * leaves the radius term alone (a little more is kept than strictly needed, never less).
 */
s32 port_cull_project(Vec* pos, MtxPtr view, Vec* view_pos, f32* depth)
{
    s32 r = math_world_to_view(pos, view, view_pos, depth);

    view_pos->x *= port_display_wide_factor();
    return r;
}

/*
 * map_sphere_visible (unit_80026718.c) says whether a sphere (centre and radius) is in view: it projects the centre and the
 * points one radius away along three axes and answers 1 when one of them lies inside +-320 by +-240. This is that function
 * with the x limit widened; the map scene asks it before it draws a unit's marker and label (unit_800060C8.c). Keep it in
 * step with the original.
 */
int port_on_screen_wide(Vec* center, f32 radius)
{
    f32 half_w = 320.0f / port_display_wide_factor();
    f32 depth;
    Mtx view;
    Vec out;
    Vec pts[6];
    int i;

    for (i = 0; i < 6; i++) {
        pts[i] = *center;
    }
    pts[1].x -= radius;
    pts[2].x += radius;
    pts[3].z -= radius;
    pts[4].z += radius;
    pts[5].y += radius;
    cam_copy_view_mtx(view);
    for (i = 0; i < 6; i++) {
        f32 scale;

        math_world_to_view(&pts[i], view, &out, &depth);
        scale = 633.0f / depth;
        out.x = out.x * scale;
        out.y = out.y * scale;
        if (out.x > -half_w && out.x < half_w && out.y > -240.0f && out.y < 240.0f) {
            return 1;
        }
    }
    return 0;
}

/*
 * The selection cursor (hud_draw_tile_cursor in unit_80026718.c: two square pieces just outside the selected rectangle, 16 units, 18 for 7 frames
 * of every 20). port/CMakeLists.txt compiles unit_80026718.c with the definition renamed to port_hud_cursor_orig; this is the function
 * every caller reaches. The display layer needs to know which prims are the cursor's: they stick out of their window and must never
 * make two windows one group (port/docs/display.md, "Anchor changes", cause 4).
 */
void port_hud_cursor_orig(int mode, int x, int y, int w, int h, u8 alpha);

void hud_draw_tile_cursor(int mode, int x, int y, int w, int h, u8 alpha)
{
    port_display_hud_cursor_begin();
    port_hud_cursor_orig(mode, x, y, w, h, alpha);
    port_display_hud_cursor_end();
}
