/*
 * --autoplay: a developer tool that lets a controller process play the game from its state (docs/playability.md).
 *
 * A scripted run (--input-script) presses buttons at fixed game frames, which breaks whenever the game takes a few frames more
 * or less (a movie, a fade, a different random number). This module closes the loop without touching the game: once per game
 * frame, before the game reads the pad, it prints one line of the game's state on stdout and waits for the controller's answer on
 * stdin, which becomes the virtual pad status at the PAD source (the same place --input-script uses, port_input_set_virtual). The game
 * code is not called and nothing above PADRead changes: it is a person with a very fast reading of the screen.
 *
 *   game -> controller, one line per frame:      @S f=123 scene=6 stack=1 ...        (key=value tokens; lists are comma-separated)
 *   controller -> game, any number of lines of:  SHOT <path>   a screenshot (the frame that was presented last)
 *                                                LOG <text>    printed as "[autoplay] <text>"
 *                                                MOUSE <x> <y>  the mouse moves to a point of the view space (mouse.md; also MOUSEPM x y in
 *                                                               thousandths of the window, MBTN <1|2|3> <0|1>, WHEEL <notches>)
 *                                                CHEAT <op>    a cheat action as --menu-script's cheat=<op> (cheats.md: on, gold_set:N, monsters:all:99, ...)
 *                                                FF <0|1|auto>  forces hold-to-fast-forward down / up, or back to the real key (fast-forward.md)
 *                                                TERRAIN       prints the map's 90 x 90 terrain id grid as "@T <hex>" (map scene only)
 *                                                FLIGHT        saves the flight recorder's frames (flight-recorder.md; needs dev.flight_enabled),
 *                                                              the capture that also works where SHOT does not (Linux, linux.md)
 *                                                QUIT          the game leaves its loop after this frame
 *                                                and then exactly one line that ends the frame:
 *                                                PAD [A B X Y Z L R START UP DOWN LEFT RIGHT] [LX=n LY=n CX=n CY=n TL=n TR=n]
 *   Standard input closing, or an unreadable line, ends the autoplay (the pad is released and the game runs on).
 *
 * Off unless asked for; nothing in a normal run reads stdin or prints a state line. The state line has no game content in it beyond
 * numbers (positions, flags, hit points), and the tool is a debugging aid in the same sense as --input-script and the PORT_TRACE_*
 * switches (port_debug.h).
 */
#include "port_autoplay.h"
#include "port_audio.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define strtok_s strtok_r /* the MSVC strtok_s has strtok_r's arguments */
#endif

#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/battle.h>
#include <game/game.h>
#include <game/map_types.h>
#include <game/save.h>
#include <game/sound_if.h>
#include <game/sys_init.h>
#include <game/scene.h>
#include <game/map.h>
#include <game/card_menu.h>
#include <game/title.h>
#include <game/event.h>
#include <game/hub.h>
#include <sysdolphin/baselib/controller.h>
#include <sysdolphin/baselib/random.h>
#include <dolphin/vi.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <aurora/aurora.h>

#include "port_cardjump.h"
#include "port_cheats.h"
#include "port_enemy_routes.h"
#include "port_fastfwd.h"
#include "port_flight.h"
#include "port_input.h"
#include "port_menu.h"
#include "port_mouse.h"
#include "port_mouse_game.h"
#include "port_screenshot.h"

extern BattleState g_battle; /* battle.c */
extern TitleState title_state;  /* title.c: not static under TARGET_PC */
void* save_get_ctx(void);         /* map.c: the memory card work context (SaveCtx) in the arena */
int movie_get_cur_frame(void);           /* thp.c: number of the movie frame that is drawn, -1 unless playing */

static int g_active;
static int g_quit;
static unsigned g_lines;

int port_autoplay_enable(void)
{
    g_active = 1;
    g_quit = 0;
    return 1;
}

int port_autoplay_active(void)
{
    return g_active;
}

int port_autoplay_quit_requested(void)
{
    return g_quit;
}

/* ---- the state line ------------------------------------------------------------------------------------------------- */

static void put(char** p, char* end, const char* fmt, ...) __attribute__((format(printf, 3, 4)));

#include <stdarg.h>

/* PORT_AUTOPLAY_PRECISE=1: extra full-precision fields for console comparisons (read once) */
static int precise_fields(void)
{
    static int v = -1;

    if (v < 0) {
        const char* e = getenv("PORT_AUTOPLAY_PRECISE");
        v = e != NULL && e[0] == '1';
    }
    return v;
}

static void put(char** p, char* end, const char* fmt, ...)
{
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(*p, (size_t)(end - *p), fmt, ap);
    va_end(ap);
    if (n > 0) {
        *p += (n < end - *p) ? n : (end - *p - 1);
    }
}

/* CRC-32 of the part of GameData that a save file holds (the first GAMEDATA_SAVE_SIZE bytes: the ranking, the skill cards, the money, the
 * roster, the marshals, the formations; the runtime army slots behind them are not saved): a load must give back what was saved. */
static unsigned game_data_crc(void)
{
    const unsigned char* p = (const unsigned char*)&g_game;
    unsigned crc = 0xFFFFFFFFu;
    unsigned i;
    int k;

    /* the saved payload up to the key table of new monsters: the save writes the keys into the file only, so the live table is zero until a
     * load copies the file's keys back (a CRC over it would differ after any load with new monsters installed) */
    for (i = 0; i < (unsigned)GAME_OFFSETOF(GameData, player.mon_key); i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static void state_line(char* buf, size_t size, int frame)
{
    char* p = buf;
    char* end = buf + size;
    const MapScene* m = &g_map;
    const BattleState* b = &g_battle;
    const HubScene* h = &g_hub;
    const HubScript* hs = &g_hub_script;
    const CardMenu* c = &g_cmenu;
    int scene = g_sys.cur_scene;
    int i;
    int side;

    put(&p, end, "@S f=%d scene=%d stack=%d fade=%d/%d started=%d mv=%d", frame, scene, (int)g_sys.stack_depth, (int)g_sys.fade_state,
        (int)g_sys.fade_level, (int)g_sys.started, movie_get_cur_frame());
    put(&p, end, " story=%d mission=%d gold=%u gd=%08x", (int)g_game.story, (int)g_game.mission, (unsigned)g_game.gold,
        game_data_crc());
    /* the outcome random generator's state (HSD_Rand's seed, the word at 0x802849B8 on the console) and the virtual retrace count: the
     * generator steps once per retrace and once per draw, so two lines tell how many values the frame drew (tools/rng_predict.py) */
    put(&p, end, " rng=%08x,%u", (unsigned)*HSD_RandSeedPtr, (unsigned)VIGetRetraceCount());
    /* the cheats (cheats.md), only once they have been switched on: enabled, invincible, one-hit, hit point losses undone, first-hit defeats,
     * actions; and hold-to-fast-forward while it is on: the ticks per group */
    {
        PortCheatsStats cs;

        port_cheats_stats(&cs);
        if (port_cheats_enabled() || cs.actions != 0 || cs.blocked != 0 || cs.one_hits != 0) {
            put(&p, end, " cheat=%d,%d,%d,%llu,%llu,%llu", port_cheats_enabled(), port_cheats_invincible(), port_cheats_one_hit(), cs.blocked,
                cs.one_hits, cs.actions);
        }
        /* cheats v2: freeze, team speed, my damage, enemy damage (percent), infinite energy, experience factor; then the counters: energy
         * losses undone, experience gains multiplied, hits scaled, clock ticks held, ticks it ran on at an event minute, things given, wins;
         * and whether "win now" could start at this moment */
        {
            PortCheatsStats2 c2;

            port_cheats_stats2(&c2);
            if (port_cheats_enabled() || c2.given != 0 || c2.wins != 0 || c2.energy_kept != 0 || c2.exp_scaled != 0 || c2.dmg_scaled != 0) {
                put(&p, end, " cheat2=%d,%d,%d,%d,%d,%d,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%d", port_cheats_freeze_clock(), port_cheats_move_speed(),
                    port_cheats_damage_mine(), port_cheats_damage_enemy(), port_cheats_infinite_energy(), port_cheats_exp_mult(), c2.energy_kept,
                    c2.exp_scaled, c2.dmg_scaled, c2.clock_held, c2.clock_ran_on, c2.given, c2.wins, port_cheats_win_unavailable() == NULL);
            }
        }
        if (port_ff_active()) {
            put(&p, end, " ff=%d", port_ff_speed());
        }
        if (sys_paused_get() != 0) {
            put(&p, end, " paused=1"); /* the pause screen is up (SYSFLAG_PAUSED) */
        }
    }
    /* the sound driver's voices: AX voices running, acquired, parked (stopped, left behind by the driver), and the driver's own table slots in
     * use (story_run.py records them per mission: a count that only grows would be a leak) */
    put(&p, end, " snd=%u,%u,%u,%u", (unsigned)port_ax_running_voices(), (unsigned)port_ax_acquired_voices(), (unsigned)port_ax_parked_voices(),
        (unsigned)port_snd_driver_voices());
    /* the roster: monsters the game flags as owned (ids below 0xB1, the ids with a roster record) and marshal slots unlocked */
    {
        int k, owned = 0, marshals = 0;

        for (k = 0; k < 0xB1; k++) {
            owned += monster_is_owned(SIDE_PLAYER, k) != 0;
        }
        for (k = 0; k < MARSHAL_SLOTS; k++) {
            marshals += marshal_is_unlocked(SIDE_PLAYER, k) != 0;
        }
        put(&p, end, " own=%d,%d cards=%d", owned, marshals, skill_card_count());
        /* which of them: bit k of the hex digits (4 ids per digit, id 0 in the first digit's low bit) */
        put(&p, end, " ownbits=");
        for (k = 0; k < 0xB1; k += 4) {
            int d = 0;
            int j;

            for (j = 0; j < 4 && k + j < 0xB1; j++) {
                d |= (monster_is_owned(SIDE_PLAYER, k + j) != 0) << j;
            }
            put(&p, end, "%x", d);
        }
    }
    /* the levels of the player's teams (the unlocked slots: a locked slot's formation is NEW GAME's zeroed one), read from the roster and the
     * marshal records: lv=team:marshal/monster/monster/monster (0 = none), */
    {
        int k;
        int j;
        int any = 0;

        for (k = 0; k < MARSHAL_SLOTS; k++) {
            const Formation* f = formation_get(SIDE_PLAYER, k);
            const MarshalRec* mr = marshal_rec_get(SIDE_PLAYER, k);

            if (f == NULL || mr == NULL || f->marshal >= MARSHAL_COUNT || !marshal_is_unlocked(SIDE_PLAYER, k)) {
                continue;
            }
            put(&p, end, "%s%d:%d", any ? "," : " lv=", k, exp_to_level(mr->exp));
            for (j = 0; j < ARMY_MONSTERS; j++) {
                const MonsterRoster* r = MON_IS_ROSTER(f->monster[j]) ? roster_get(SIDE_PLAYER, f->monster[j]) : NULL;

                put(&p, end, "/%d", r != NULL ? exp_to_level(r->exp) : 0);
            }
            any = 1;
        }
        /* the same teams' experience points (cheats.md: the experience multiplier): xp=team:marshal/monster/monster/monster */
        any = 0;
        for (k = 0; k < MARSHAL_SLOTS; k++) {
            const Formation* f = formation_get(SIDE_PLAYER, k);
            const MarshalRec* mr = marshal_rec_get(SIDE_PLAYER, k);

            if (f == NULL || mr == NULL || f->marshal >= MARSHAL_COUNT || !marshal_is_unlocked(SIDE_PLAYER, k)) {
                continue;
            }
            put(&p, end, "%s%d:%d", any ? "," : " xp=", k, (int)mr->exp);
            for (j = 0; j < ARMY_MONSTERS; j++) {
                const MonsterRoster* r = MON_IS_ROSTER(f->monster[j]) ? roster_get(SIDE_PLAYER, f->monster[j]) : NULL;

                put(&p, end, "/%d", r != NULL ? (int)r->exp : 0);
            }
            any = 1;
        }
    }
    /* what the game's pad layer holds for port 0: the copy's buttons, trigger edges and error, whether it is connected, the raw queue fill */
    put(&p, end, " pad=%x,%x,e%d,c%d,q%d", (unsigned)HSD_PadCopyStatus[0].button, (unsigned)HSD_PadCopyStatus[0].trigger,
        (int)HSD_PadCopyStatus[0].err, (int)HSD_PadCopyStatus[0].connected, (int)HSD_PadLibData.qcount);
    /* the analog values the game reads after the pad library's clamp (the mouse's wheel and drag are made to come out right here): stick, C stick, triggers */
    put(&p, end, " stk=%d,%d,%d,%d,%d,%d", (int)HSD_PadCopyStatus[0].stickX, (int)HSD_PadCopyStatus[0].stickY, (int)HSD_PadCopyStatus[0].subStickX,
        (int)HSD_PadCopyStatus[0].subStickY, (int)HSD_PadCopyStatus[0].analogL, (int)HSD_PadCopyStatus[0].analogR);
    if (scene == 5 || scene == 8) {
        const SaveCtx* sc = (const SaveCtx*)save_get_ctx();

        if (sc != NULL) {
            /* msg: the last message a card step chose; shown: the text id on screen (save_msg_draw) */
            put(&p, end, " save=%d,%d,%d,%d,msg%x,choice%d,mode%d,card%d,shown%x", (int)sc->state, (int)sc->sub, (int)sc->step,
                (int)sc->substep, (unsigned)sc->message, (int)sc->choice, (int)sc->mode, (int)sc->card_result, (unsigned)sc->shown_message);
        }
    }
    if (scene == 5) {
        put(&p, end, " hub=%d,%d,%d,%d,%d", (int)h->mode, (int)h->timer, (int)hs->mode, (int)hs->pc, (int)hs->wait);
        /* the options window: row, stereo, SWAP MODE, BGM and SE volume */
        put(&p, end, " hubopt=%d,%d,%d,%d,%d", (int)h->opt_row, (int)h->opt_stereo, (int)h->opt_swap_off, snd_get_vol_b(), snd_get_vol_a());
    }
    /* a cut-scene of the event script player runs in the hub and in the map scene (a mission's opcode 12; S17 opens with one) */
    if (scene == 5 || scene == 6) {
        if (evt_state.pc != NULL) {
            /* the event script player: running script, the window it waits on, and the command it stands at (group, command, argument) */
            const EvtState* ev = &evt_state;

            put(&p, end, " evt=%d,sel%d,wait%d,cmd%d.%d.%d", (int)ev->script, (int)ev->sel, (int)ev->wait, (int)ev->pc[0], (int)ev->pc[1],
                (int)ev->pc[2]);
        }
    }
    if (scene == -1) {
        /* the original debug menu (debug-menu.md): selected row, whether an event script runs over it (the EVENT row), and the 16 row
         * values; make_pipeline_seed.py drives the menu through the pad */
        put(&p, end, " dbg=%d,%d", (int)g_sys.debug_row, evt_state.pc != NULL);
        for (i = 0; i < 16; i++) {
            put(&p, end, ",%d", (int)g_sys.debug_var[i]);
        }
    }
    if (scene == 8) {
        /* the title menu: step and the four selections (first menu, second menu, hero, list); the mouse flows read them */
        put(&p, end, " title=%d,%d,%d,%d,%d", (int)title_state.state, (int)title_state.sel[0], (int)title_state.sel[1],
            (int)title_state.sel[2], (int)title_state.sel[3]);
    }
    if (scene == 1 || scene == 2) {
        /* mode, previous mode, slot, formation, grid column, grid row, first grid row, skill row, first skill, skill list row, challenge mode,
           the monster list's sort key, the detail window's page */
        put(&p, end, " cardmenu=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", (int)c->mode[0], (int)c->mode[1], (int)c->sel, (int)c->cur, (int)c->grid_col,
            (int)c->grid_row, (int)c->grid_top, (int)c->skill_slot, (int)c->skill_top, (int)c->skill_row, (int)c->rank_mode, (int)c->sort_key[0],
            (int)c->detail_page, (int)c->cam_pitch, (int)c->cam_yaw);
        /* the monster grid (mods stage 3): entries, the id under the cursor, the first position that holds a new monster (-1 none); the
           selected formation's three monster ids */
        {
            const Formation* f = formation_get(c->side, c->cur);
            int pos = -1, k;
            int cell;

            for (k = 0; k < (int)c->list_count; k++) {
                if (c->list[k] >= MONSTER_COUNT && c->list[k] != MONSTER_NONE) {
                    pos = k;
                    break;
                }
            }
            cell = c->grid_col + (c->grid_top + c->grid_row) * 3;
            put(&p, end, " grid=%d,%d,%d", (int)c->list_count, cell < CARD_LIST_ROOM ? (int)c->list[cell] : -1, pos);
            if (f != NULL) {
                put(&p, end, " fmon=%d,%d,%d", (int)f->monster[0], (int)f->monster[1], (int)f->monster[2]);
            }
        }
        {
            /* the card menu jumps' number prompt (port_cardjump.c): up, and the digits typed (-1 none); only while it is up */
            int jp = 0, jv = -1;

            port_cardjump_state(&jp, &jv);
            if (jp) {
                put(&p, end, " jump=%d,%d", jp, jv);
            }
        }
    }
    if (scene == 6) {
        const MapUnit* u;

        put(&p, end, " map=%d,%d day=%d,%d,%d,%d left=%d mflags=%x,%x,%x", (int)m->mode, (int)m->phase, (int)m->day, (int)m->hour, (int)m->minute,
            (int)m->second, (int)m->time_left, (unsigned)m->flags, (unsigned)m->flags2, (unsigned)m->cannon_flags);
        put(&p, end, " mgold=%d", (int)m->gold); /* the scene's own gold counter (GameData's gold is written from it when the map ends) */
        put(&p, end, " hover=%d.%d.%d sel=%d,%d,%d ptr=%.1f,%.1f dest=%.1f,%.1f menu=%d,%d,%d selq=%d,%d,%d", (int)m->hover_side, (int)m->hover_unit,
            (int)m->hover_count, (int)m->sel_player, (int)m->sel_enemy, (int)m->sel_node, m->pointer.pos.x, m->pointer.pos.z, m->pointer.dest.x,
            m->pointer.dest.z, (int)m->menu_base, (int)m->menu_slot, (int)m->menu_kind, (int)m->sel_count, (int)m->sel_side, (int)m->sel_unit);
        put(&p, end, " popup=%x,%x", (unsigned)m->popup[0].flags, (unsigned)m->popup[1].flags);
        /* the windows the menus' item layouts hang on (mouse.md): command window, garrison list, unit info; and the cursor's input guard */
        put(&p, end, " mwin=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", (int)m->win_x, (int)m->win_y, (int)m->list_x, (int)m->list_y, (int)m->list_h, (int)m->info_x,
            (int)m->info_y, (int)m->input_guard, (int)m->menu_item, (int)m->menu_mon);
        put(&p, end, " minfo=%d,%d,%d", (int)m->tip_mon, (int)m->tip_skill, (int)m->info_mon);
        {
            /* the unit list (Z): the row spacing, the rows of the tab, the units listed per tab (player, enemy, bases), the status window's rectangle
               (x, y, width, progress), its monster, and the HUD anchors of the tabs, the rows and the status window (mouse.md) */
            int sstep, rows, ta, ra, sa;

            port_mouse_ui_debug_unit_list(&sstep, &rows, &ta, &ra, &sa);
            put(&p, end, " mlist=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", sstep, rows, (int)m->player_units, (int)m->enemy_units, (int)m->node_count,
                (int)m->stat_x, (int)m->stat_y, (int)m->stat_w, (int)m->stat_prog, (int)m->stat_mon, ta, ra, sa);
        }
        {
            int aw, al, ai, au, ad, at0;

            port_mouse_ui_debug_map_anchors(&aw, &al, &ai, &au, &ad, &at0);
            put(&p, end, " manch=%d,%d,%d,%d,%d,%d", aw, al, ai, au, ad, at0);
        }
        {
            int icon, anchor, alpha;
            float x, y, w;

            put(&p, end, " mpanel=");
            for (i = 0; i < 6; i++) {
                if (port_mouse_ui_debug_map_panel(i, &icon, &x, &y, &w, &anchor, &alpha)) {
                    put(&p, end, "%s%d:%.0f:%.0f:%.0f:%d:%d", p[-1] == '=' ? "" : ",", icon, x, y, w, anchor, alpha);
                }
            }
        }
        put(&p, end, " nodes=%d units=%d,%d mask=%x script=%d,%d,%d,%d", (int)m->node_count, (int)m->player_units, (int)m->enemy_units,
            (unsigned)m->player_node_mask, (int)hs->mode, (int)hs->pc, (int)hs->sp, (int)hs->wait);
        /* the stage (MapScene.stage, the mission table's stage_id) and the arena of the next battle (new-maps.md: a new stage's grid picks it) */
        put(&p, end, " stage=%d,%d arena=%d", (int)m->stage, (int)m->stage_id, (int)m->battle_arena);
        /* the units' heights (MapUnit.y, from the terrain under them, map_terrain_at) */
        for (side = 0; side < 2; side++) {
            put(&p, end, " uy%d=", side);
            for (i = 0; i < 8; i++) {
                put(&p, end, "%s%.1f", i == 0 ? "" : ",", g_map_units[side][i].y);
            }
        }
        for (side = 0; side < 2; side++) {
            put(&p, end, " u%d=", side);
            for (i = 0; i < 8; i++) {
                u = &g_map_units[side][i];
                put(&p, end, "%s%x:%.1f:%.1f:%d", i == 0 ? "" : ",", (unsigned)u->flags, u->x, u->z, (int)u->base);
            }
        }
        /* glitchbot.md (the wall invariant): the switched-on units whose centre the game's own lookup map_terrain_at puts in a 0x63 cell,
           as uwall=side.unit,... (only when there is one; the positions above are rounded to 0.1, which cannot tell an edge) */
        {
            int any = 0;

            for (side = 0; side < 2; side++) {
                for (i = 0; i < 8; i++) {
                    Vec c;

                    u = &g_map_units[side][i];
                    if (!(u->flags & 1)) {
                        continue;
                    }
                    c.x = u->x;
                    c.y = 0.0f;
                    c.z = u->z;
                    if (map_terrain_at(&c) == 0x63) {
                        put(&p, end, "%s%d.%d", any ? "," : " uwall=", side, i);
                        any = 1;
                    }
                }
            }
        }
        /* the marshal of each unit (MapUnit.id), per side, and each base's garrison (unit indices in the order of the base menu's team
           tiles, '.' between them): story_run.py sends the one team a mission wants (Y13: Mai's team must be the one that beats Joey) */
        for (side = 0; side < 2; side++) {
            put(&p, end, " um%d=", side);
            for (i = 0; i < 8; i++) {
                put(&p, end, "%s%d", i == 0 ? "" : ",", (int)g_map_units[side][i].id);
            }
        }
        /* the base menu's sub-menus (EQUIPMENT, HEALING): the monster and the side picked, the marked rows, the gold the menu offers; and
           each base's two facility kinds (4 = healing: HEALING is offered there): story_run.py builds and uses a healing facility */
        put(&p, end, " mmon=%d,%d,%x,%d", (int)m->menu_mon, (int)m->menu_item, (unsigned)m->menu_flags, (int)m->menu_amount);
        put(&p, end, " nfac=");
        for (i = 0; i < 8 && i < (int)m->node_count; i++) {
            const MapNode* n = (const MapNode*)g_map_units[2][i].data;

            put(&p, end, "%s%d.%d", i == 0 ? "" : ",", n != NULL ? (int)n->facility_a : 0, n != NULL ? (int)n->facility_b : 0);
        }
        /* each unit's radius (MapUnit.radius; units of one side may not come closer than 1.2 x the sum, move_blocked): story_path.py
           simulates a unit's straight walk to pick waypoints the game will really walk */
        for (side = 0; side < 2; side++) {
            put(&p, end, " urad%d=", side);
            for (i = 0; i < 8; i++) {
                put(&p, end, "%s%.0f", i == 0 ? "" : ",", g_map_units[side][i].radius);
            }
        }
        /* the player's units' map speed classes (MapUnit.speed_class, 0 fastest .. 4 slowest): story_run.py sends the fastest team
           to a base that must not fall */
        put(&p, end, " usp0=");
        for (i = 0; i < 8; i++) {
            put(&p, end, "%s%d", i == 0 ? "" : ",", (int)(g_map_units[0][i].speed_class & 0xF));
        }
        put(&p, end, " gar=");
        for (i = 0; i < 8 && i < (int)m->node_count; i++) {
            const MapNode* n = (const MapNode*)g_map_units[2][i].data;
            int k;

            put(&p, end, "%s", i == 0 ? "" : ",");
            for (k = 0; n != NULL && k < (int)n->garrison_count && k < 8; k++) {
                put(&p, end, "%s%d", k == 0 ? "" : ".", (int)n->garrison[k]);
            }
        }
        /* where the player's units are heading (MapUnit.target_x/z): story_run.py checks that an order took */
        put(&p, end, " ut0=");
        for (i = 0; i < 8; i++) {
            u = &g_map_units[0][i];
            put(&p, end, "%s%.0f:%.0f", i == 0 ? "" : ",", u->target_x, u->target_z);
        }
        for (side = 0; side < 2; side++) {
            put(&p, end, " hp%d=", side);
            for (i = 0; i < 8; i++) {
                const ArmySlot* a = (const ArmySlot*)g_map_units[side][i].data;

                if (a != NULL && (g_map_units[side][i].flags & 1) != 0 || (a != NULL && side == 0 && i < m->player_units)) {
                    put(&p, end, "%s%d:%d:%d", i == 0 ? "" : ",", (int)a->monster[0].stats.hp, (int)a->monster[1].stats.hp, (int)a->monster[2].stats.hp);
                } else {
                    put(&p, end, "%s-", i == 0 ? "" : ",");
                }
            }
        }
        /* the player's units' maximum hit points, as hp0= (story_run.py sends a hurt team to a base's HEALING) */
        put(&p, end, " hpm0=");
        for (i = 0; i < 8; i++) {
            const ArmySlot* a = (const ArmySlot*)g_map_units[0][i].data;

            if (a != NULL && i < m->player_units) {
                put(&p, end, "%s%d:%d:%d", i == 0 ? "" : ",", (int)a->monster[0].stats.hp_max, (int)a->monster[1].stats.hp_max,
                    (int)a->monster[2].stats.hp_max);
            } else {
                put(&p, end, "%s-", i == 0 ? "" : ",");
            }
        }
        /* the mouse tests: where the game sees the pointer on the screen (view space), the camera, and where the units and bases
           are on the screen (view space, y up) */
        put(&p, end, " pscr=%.1f,%.1f cam=%.3f,%.3f,%.1f", m->pointer.screen_x, m->pointer.screen_y, g_map_camera.yaw, g_map_camera.pitch,
            g_map_camera.distance);
        /* console comparisons (lighting.md "Mission 1 against the console"): the camera focus and the pointer at full precision, only
           with PORT_AUTOPLAY_PRECISE=1 so that the state line and the glitch bot's traces stay as they are otherwise */
        if (precise_fields()) {
            put(&p, end, " camf=%.4f,%.4f ptrp=%.4f,%.4f", g_map_camera.focus[0], g_map_camera.focus[2], m->pointer.pos.x, m->pointer.pos.z);
        }
        for (side = 0; side < 2; side++) {
            put(&p, end, " us%d=", side);
            for (i = 0; i < 8; i++) {
                Vec scr;

                u = &g_map_units[side][i];
                map_world_to_screen((Vec*)&u->x, &scr);
                put(&p, end, "%s%.0f:%.0f", i == 0 ? "" : ",", scr.x, scr.y);
            }
        }
        put(&p, end, " ns=");
        for (i = 0; i < 8 && i < (int)m->node_count; i++) {
            Vec scr;

            map_world_to_screen((Vec*)&g_map_units[2][i].x, &scr);
            put(&p, end, "%s%.0f:%.0f", i == 0 ? "" : ",", scr.x, scr.y);
        }
        put(&p, end, " nodeown=");
        for (i = 0; i < 8 && i < (int)m->node_count; i++) {
            const MapNode* n = (const MapNode*)g_map_units[2][i].data;

            put(&p, end, "%s%d", i == 0 ? "" : ",", n != NULL ? (int)n->owner : -1);
        }
        put(&p, end, " nodepos=");
        for (i = 0; i < 8 && i < (int)m->node_count; i++) {
            put(&p, end, "%s%.0f:%.0f", i == 0 ? "" : ",", g_map_units[2][i].x, g_map_units[2][i].z);
        }
        {
            /* enemy routes of mods (enemy-routes.md): unit:route:next point:state per unit on a route; absent without routes */
            char routes[200];

            if (port_routes_state_text(routes, sizeof(routes)) > 0) {
                put(&p, end, " routes=%s", routes);
            }
        }
    }
    if (scene == 3) {
        /* phase, order head and position, the acting monster, side and monster of the info window, banner, skill slot, and the info window's page and row */
        put(&p, end, " bat=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", (int)b->phase, (int)b->order_head, (int)b->order_pos, (int)b->acting, (int)b->phase_scratch,
            (int)b->phase_arg, (int)b->banner, (int)b->skill_slot, (int)b->phase_mode, (int)b->info_row);
        /* the battle's arena and the trait terrain battle_enter set from it (new arenas: docs/new-arenas.md) */
        put(&p, end, " barena=%d,%d", (int)b->arena, game_get_terrain());
        /* the camera's viewpoint (column, row, target group, target group) and its depth at that viewpoint (mouse.md, "Battle camera") */
        put(&p, end, " bcam=%d,%d,%d,%d,%.2f", (int)b->cam_pos_idx[0], (int)b->cam_pos_idx[1], (int)b->cam_pos_idx[2], (int)b->cam_pos_idx[3],
            b->cam[b->cam_pos_idx[0] % 10][b->cam_pos_idx[1] % 3]);
        {
            int at, ar, al, arr;

            port_mouse_ui_debug_battle_info(&at, &ar, &al, &arr);
            put(&p, end, " binfo=%d,%d,%d,%d", at, ar, al, arr);
        }
        /* the monsters' ids and maximum hit points (mods stage 3: a new monster fights with its own definition) */
        put(&p, end, " bid=");
        for (side = 0; side < BATTLE_SIDES; side++) {
            for (i = 0; i < BATTLE_MONSTERS; i++) {
                const BattleMonster* mo = &b->side[side].monster[i];

                put(&p, end, "%s%d:%d", (side == 0 && i == 0) ? "" : ",", mo->slot != NULL ? (int)mo->slot->id : -1,
                    mo->slot != NULL ? (int)mo->slot->stats.hp_max : -1);
            }
        }
        put(&p, end, " bhp=");
        for (side = 0; side < BATTLE_SIDES; side++) {
            for (i = 0; i < BATTLE_MONSTERS; i++) {
                const BattleMonster* mo = &b->side[side].monster[i];

                put(&p, end, "%s%d", (side == 0 && i == 0) ? "" : ",", mo->slot != NULL ? (int)mo->slot->stats.hp : -1);
            }
        }
        put(&p, end, " ben=");
        for (side = 0; side < BATTLE_SIDES; side++) {
            for (i = 0; i < BATTLE_MONSTERS; i++) {
                put(&p, end, "%s%d", (side == 0 && i == 0) ? "" : ",", (int)b->side[side].monster[i].energy);
            }
        }
        /* what the acting monster of the player's side may do (story_run.py's battle player), read through the game's own pure queries
           that build the command menu (battle_menu_row_build): bact=mon,can,special,items,smode,skind with can bit 0 attack (battle_mon_can_act), bit 1
           special (battle_special_ready), bit 2 an item (battle_usable_skills); special and items are the target/slot masks; smode and skind the special's
           target mode and kind (MonsterDef.fx). bsk= the three equipped skills id:uses:category:effect:target_mode (-1 empty). */
        for (i = 0; i < BATTLE_MONSTERS; i++) {
            if (b->acting & (1 << i)) {
                const BattleMonster* mo = &b->side[0].monster[i];
                int can = 0, sp = 0, it = 0, k;

                if (mo->slot == NULL) {
                    break;
                }
                if (battle_mon_can_act(0, i)) {
                    can |= 1;
                }
                sp = battle_special_ready(0, i, NULL);
                it = battle_usable_skills(0, i, NULL);
                if (sp) {
                    can |= 2;
                }
                if (it) {
                    can |= 4;
                }
                put(&p, end, " bact=%d,%d,%x,%x,%d,%d", i, can, (unsigned)sp, (unsigned)it, (int)mo->slot->def->fx.target_mode,
                    (int)mo->slot->def->fx.target_kind);
                put(&p, end, " bsk=");
                for (k = 0; k < 3; k++) {
                    const SkillDef* sk = skill_def_get(mo->slot->stats.skill[k].id);

                    if (sk == NULL) {
                        put(&p, end, "%s-1", k ? "," : "");
                    } else {
                        put(&p, end, "%s%d:%d:%d:%d:%d", k ? "," : "", (int)mo->slot->stats.skill[k].id, (int)mo->slot->stats.skill[k].uses,
                            (int)sk->category, (int)sk->effect, (int)sk->target_mode);
                    }
                }
                break;
            }
        }
    }
    {
        /* what the last drawn frame offered to click: button prompts (icon:x:y:w:alpha:anchor) and battle target markers (side:monster:x:y:anchor), screen units;
           anchor 0 centre, 1 left, 2 right (display.md) */
        int style, alpha, mside, mon, anchor;
        float x, y, w;

        put(&p, end, " prompts=");
        for (i = 0; port_mouse_ui_debug_prompt(i, &style, &x, &y, &w, &alpha, &anchor); i++) {
            put(&p, end, "%s%d:%.0f:%.0f:%.0f:%d:%d", i == 0 ? "" : ",", style, x, y, w, alpha, anchor);
        }
        put(&p, end, " marks=");
        for (i = 0; port_mouse_ui_debug_marker(i, &mside, &mon, &x, &y, &anchor); i++) {
            put(&p, end, "%s%d:%d:%.0f:%.0f:%d", i == 0 ? "" : ",", mside, mon, x, y, anchor);
        }
    }
    put(&p, end, "\n");
}

/* ---- the controller's answer ---------------------------------------------------------------------------------------- */

static const struct {
    const char* name;
    unsigned bit;
} k_buttons[] = {
    { "A", 0x0100 }, { "B", 0x0200 }, { "X", 0x0400 }, { "Y", 0x0800 }, { "START", 0x1000 }, { "UP", 0x0008 },
    { "DOWN", 0x0004 }, { "LEFT", 0x0001 }, { "RIGHT", 0x0002 }, { "Z", 0x0010 }, { "R", 0x0020 }, { "L", 0x0040 },
};

static int clampi(long v, long lo, long hi)
{
    return (int)(v < lo ? lo : v > hi ? hi : v);
}

/* "PAD A START LX=100 ..." -> the virtual status. */
static void apply_pad(char* args)
{
    unsigned buttons = 0;
    int lx = 0, ly = 0, cx = 0, cy = 0, tl = 0, tr = 0;
    char* save = NULL;
    char* tok;

    for (tok = strtok_s(args, " \t\r\n", &save); tok != NULL; tok = strtok_s(NULL, " \t\r\n", &save)) {
        char* eq = strchr(tok, '=');
        size_t i;

        if (eq != NULL) {
            long v = strtol(eq + 1, NULL, 10);

            *eq = '\0';
            if (_stricmp(tok, "LX") == 0) lx = clampi(v, -127, 127);
            else if (_stricmp(tok, "LY") == 0) ly = clampi(v, -127, 127);
            else if (_stricmp(tok, "CX") == 0) cx = clampi(v, -127, 127);
            else if (_stricmp(tok, "CY") == 0) cy = clampi(v, -127, 127);
            else if (_stricmp(tok, "TL") == 0) tl = clampi(v, 0, 255);
            else if (_stricmp(tok, "TR") == 0) tr = clampi(v, 0, 255);
            continue;
        }
        for (i = 0; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++) {
            if (_stricmp(tok, k_buttons[i].name) == 0) {
                buttons |= k_buttons[i].bit;
            }
        }
    }
    port_input_set_virtual(buttons, lx, ly, cx, cy, tl, tr);
}

void port_autoplay_frame(int game_frame)
{
    static char state[8192];
    char line[1024];

    if (!g_active) {
        return;
    }
    state_line(state, sizeof(state), game_frame);
    fputs(state, stdout);
    fflush(stdout);
    g_lines++;
    for (;;) {
        char* s;

        if (fgets(line, sizeof(line), stdin) == NULL) {
            printf("[autoplay] the controller closed its end: the pad is released and the run goes on by itself\n");
            g_active = 0;
            port_input_set_virtual(0, 0, 0, 0, 0, 0, 0);
            return;
        }
        s = line;
        while (*s == ' ' || *s == '\t') {
            s++;
        }
        if (_strnicmp(s, "PAD", 3) == 0) {
            apply_pad(s + 3);
            return;
        } else if (_strnicmp(s, "MOUSE ", 6) == 0) {
            /* MOUSE <x> <y>: the mouse goes to a point of the game's view space (x -320..320 across the 4:3 picture, y 240 at the top) */
            float x = 0.0f, y = 0.0f;

            if (sscanf(s + 6, "%f %f", &x, &y) == 2) {
                port_mouse_inject_move_view(x, y);
            } else {
                printf("[autoplay] bad MOUSE line: %s", s);
            }
        } else if (_strnicmp(s, "MOUSEPM ", 8) == 0) {
            /* MOUSEPM <x> <y>: the same in thousandths of the window */
            int x = 0, y = 0;

            if (sscanf(s + 8, "%d %d", &x, &y) == 2) {
                port_mouse_inject_move_permille(x, y);
            }
        } else if (_strnicmp(s, "MBTN ", 5) == 0) {
            /* MBTN <1 left | 2 middle | 3 right | 4 and 5 the side buttons> <0 up | 1 down> */
            int b = 0, down = 0;

            if (sscanf(s + 5, "%d %d", &b, &down) == 2 && b >= 1 && b <= 5) {
                port_mouse_inject_button(b, down);
            }
        } else if (_strnicmp(s, "WHEEL ", 6) == 0) {
            port_mouse_inject_wheel((float)atof(s + 6));
        } else if (_strnicmp(s, "KEY ", 4) == 0) {
            /* KEY <SDL key name>: a press and release of a keyboard key as SDL events (read at the next event pump), for the keys that
               are not pad inputs (the card menu jumps: PageDown, End, 5, Return, Escape...) */
            char* name = s + 4;
            size_t n = strlen(name);
            SDL_Scancode sc;

            while (n > 0 && (name[n - 1] == '\n' || name[n - 1] == '\r' || name[n - 1] == ' ')) {
                name[--n] = '\0';
            }
            sc = SDL_GetScancodeFromName(name);
            if (sc == SDL_SCANCODE_UNKNOWN) {
                printf("[autoplay] KEY: unknown key name '%s'\n", name);
            } else {
                int k;

                for (k = 0; k < 2; k++) {
                    SDL_Event e;

                    SDL_zero(e);
                    e.type = k == 0 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                    e.key.timestamp = SDL_GetTicksNS();
                    e.key.windowID = SDL_GetWindowID(aurora_get_window());
                    e.key.scancode = sc;
                    e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
                    e.key.down = k == 0;
                    SDL_PushEvent(&e);
                }
            }
        } else if (_strnicmp(s, "SHOT ", 5) == 0) {
            char* path = s + 5;
            size_t n = strlen(path);

            while (n > 0 && (path[n - 1] == '\n' || path[n - 1] == '\r' || path[n - 1] == ' ')) {
                path[--n] = '\0';
            }
            printf("[autoplay] screenshot %s: %s\n", path, port_screenshot_png(path) ? "ok" : "failed");
        } else if (_strnicmp(s, "FLIGHT", 6) == 0) {
            printf("[autoplay] flight recorder save: %s\n", port_flight_save_now() ? "started" : "refused (off, unavailable or busy)");
        } else if (_strnicmp(s, "LOG ", 4) == 0) {
            printf("[autoplay] %s", s + 4);
            if (strchr(s, '\n') == NULL) {
                printf("\n");
            }
        } else if (_strnicmp(s, "CHEAT ", 6) == 0) {
            char err[200] = "";
            char* op = s + 6;
            size_t n = strlen(op);

            while (n > 0 && (op[n - 1] == '\n' || op[n - 1] == '\r' || op[n - 1] == ' ')) {
                op[--n] = '\0';
            }
            if (port_menu_cheat_op(op, err, (int)sizeof(err)) != 0) {
                printf("[autoplay] %s\n", err);
            } else {
                printf("[autoplay] cheat %s: %s\n", op, port_cheats_message());
            }
        } else if (_strnicmp(s, "TERRAIN", 7) == 0) {
            /* TERRAIN: the map scene's 90 x 90 terrain id grid (32 units a cell, cell (0, 0) at x = z = -1440), read through the game's own
               lookup map_terrain_at at each cell's centre, as one line "@T <8100 hex byte pairs, row by row in z>"; 0x63 is ground a unit
               cannot enter. story_run.py plans its teams' routes on it (units walk straight and stop at such cells). Map scene only. */
            if (g_sys.cur_scene == 6) {
                static char row[90 * 90 * 2 + 8];
                int gx, gz;
                char* q = row;

                for (gz = 0; gz < 90; gz++) {
                    for (gx = 0; gx < 90; gx++) {
                        Vec c;

                        c.x = -1440.0f + 32.0f * (f32)gx + 16.0f;
                        c.y = 0.0f;
                        c.z = -1440.0f + 32.0f * (f32)gz + 16.0f;
                        q += sprintf(q, "%02x", (unsigned)map_terrain_at(&c));
                    }
                }
                printf("@T %s\n", row);
            } else {
                printf("@T none\n");
            }
            fflush(stdout);
        } else if (_strnicmp(s, "ROSTER", 6) == 0) {
            /* ROSTER (glitchbot.md): the rolled stats of both sides' teams, read from GameData's rosters, as one line
               "@R side.team:marshal:level/id:level:hp:atk:def:energy:initiative/... ..." for every team with a marshal (unlocked or not:
               NEW GAME fills locked slots too). Read only; any scene. */
            static char rbuf[16384];
            char* q = rbuf;
            char* qend = rbuf + sizeof(rbuf);
            int side, k, j;

            put(&q, qend, "@R");
            for (side = 0; side < SIDE_COUNT; side++) {
                for (k = 0; k < MARSHAL_SLOTS; k++) {
                    const Formation* f = formation_get(side, k);
                    const MarshalRec* mr = marshal_rec_get(side, k);

                    if (f == NULL || mr == NULL || f->marshal >= MARSHAL_COUNT) {
                        continue;
                    }
                    put(&q, qend, " %d.%d:%d:%d", side, k, (int)f->marshal, exp_to_level(mr->exp));
                    for (j = 0; j < ARMY_MONSTERS; j++) {
                        const MonsterRoster* r = MON_IS_ROSTER(f->monster[j]) ? roster_get(side, f->monster[j]) : NULL;

                        if (r == NULL) {
                            put(&q, qend, "/-");
                        } else {
                            put(&q, qend, "/%d:%d:%d:%d:%d:%d:%d", (int)f->monster[j], exp_to_level(r->exp), (int)r->hp, (int)r->atk, (int)r->def,
                                (int)r->energy, (int)r->initiative);
                        }
                    }
                }
            }
            /* every grown roster entry (above level 1) by monster id: g<side>=id:level:hp:atk:def,... (NEW GAME grows all three
               stories' start units, mission_setup_enemy the enemy army, before any formation shows them) */
            for (side = 0; side < SIDE_COUNT; side++) {
                int any = 0;

                MON_FOR_ROSTER(j) {
                    const MonsterRoster* r = roster_get(side, j);

                    if (r != NULL && exp_to_level(r->exp) > 1) {
                        put(&q, qend, "%s%d:%d:%d:%d:%d", any ? "," : (side == 0 ? " g0=" : " g1="), j, exp_to_level(r->exp), (int)r->hp,
                            (int)r->atk, (int)r->def);
                        any = 1;
                    }
                }
            }
            printf("%s\n", rbuf);
            fflush(stdout);
        } else if (_strnicmp(s, "FF ", 3) == 0) {
            port_ff_test_force(s[3] == '1' ? 1 : (s[3] == '0' ? 0 : -1));
        } else if (_strnicmp(s, "QUIT", 4) == 0) {
            g_quit = 1;
            port_input_set_virtual(0, 0, 0, 0, 0, 0, 0);
            return;
        } else {
            printf("[autoplay] ignored line: %s", s);
        }
    }
}
