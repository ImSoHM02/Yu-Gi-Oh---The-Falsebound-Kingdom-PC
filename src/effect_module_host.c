/*
 * Host replacement of the effect module loader (src/game/effect_module.c).
 *
 * The original reads a relocatable PowerPC module (effect/*_MODULE.MRG) into the game arena, OSLinks it
 * and calls its prolog, effect entry and epilog through 32-bit function offsets in the module header.
 * That cannot run on the host (user decision 2026-10-07: the modules are decompiled, never translated),
 * and the header's u32 offsets cannot hold host function pointers anyway. This unit keeps the loader's
 * whole state machine (module entries FREE/LOADING/LINKED/IDLE, eviction by priority, four effect slots,
 * the command protocol of effect_update, argument publishing, delay and pause) with the same API
 * (include/game/effect_module.h), and swaps what a module IS: a table of host function pointers
 * (PortEffectModule, effect_modules.h) instead of an image in the arena.
 *
 * Which code a module has (port/docs/effects.md):
 *   - a module whose src/effect/<m>.c is completely in C (tools/gen_effect_modules.py finds them at configure
 *     time) runs its decompiled code: port_effect_module_table, built from the wrappers in decomp_effects;
 *   - every other module, and every module that `--effects stub` / PORT_EFFECTS=stub / PORT_EFFECT_STUB=b032,z061
 *     asks for, is the stub: its entry reports "finished" (EFFECT_RESULT_DONE, 5) at once, the effect is freed
 *     inside effect_start (its on_end callback runs, the module goes IDLE) and the call returns -1, which is the
 *     loader's own "entry function finished at once" result; battle code has an apply-at-once path for it (the
 *     effect's visuals, hit animations and hit sounds are lost, the hit applies immediately).
 * The choice is made when a module is loaded (effect_module_load), so a switch applies to the next load.
 *
 * A module is "loaded" the moment it is requested (state LINKED at once, never LOADING): there is no OSLink
 * and no DVD read of *_MODULE.MRG. The decompiled modules have no writable statics (every object of
 * decomp_effects has empty .data and .bss; tools/check_effect_data.py), so the console's "fresh image on each
 * load" (.data as on disc, .bss zeroed) holds without a copy. What is not kept: the arena image slots
 * (game_arena_base + 0xC8000, 16 x 0x8000) are no longer written, the .bss block is never allocated, and
 * effect_module_read_done (the DVD callback) has nothing to do. The effect work areas (arena + 0x148000, 4 x 0x8000) are
 * passed to the entry functions as on the console.
 */
#include <dolphin/os.h>
#include <game/camera.h>
#include <game/dvd_file.h>
#include <game/effect_module.h>
#include <game/sys_init.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "effect_modules.h"
#include "port_debug.h"
#include "port_fx_skin.h"
#include "port_loop.h"
#include "port_settings.h"

static void stub_hook(void)
{
}

static int stub_entry(void* work, int cmd)
{
    (void)work;
    (void)cmd;
    return EFFECT_RESULT_DONE;
}

static const unsigned stub_work_size = 1;
static const PortEffectModule stub_module = { "stub", -1, -1, stub_hook, stub_hook, stub_entry, &stub_work_size };

/* ---- settings and switches -------------------------------------------------------------------------------------- */

static const char* const k_effects_modes[] = { "c", "stub", NULL };

static const PortSettingDef k_effects_settings[] = {
    { "effects.mode", PORT_SETTING_ENUM, "Effects", "Battle effects", 0, 0.0f, NULL, 0, 1, 0.0f, 0.0f, k_effects_modes,
      "c: run the decompiled effect modules (every module that is completely in C); stub: every effect finishes at once "
      "(no visuals, no hit sounds). Applies to the next module load. --effects c|stub, PORT_EFFECTS.", 0 },
};

void port_effects_define_settings(void)
{
    port_settings_define(&k_effects_settings[0]);
}

/* PORT_EFFECT_STUB=b032,z061: modules forced back to the stub (a bisecting aid). Parsed on first use. */
#define STUB_LIST_MAX 64
static char stub_list[STUB_LIST_MAX][8];
static int stub_list_count;
static int stub_list_ready;

static void stub_list_parse(void)
{
    const char* v = getenv("PORT_EFFECT_STUB");

    stub_list_ready = 1;
    stub_list_count = 0;
    while (v != NULL && *v != '\0' && stub_list_count < STUB_LIST_MAX) {
        size_t n = strcspn(v, ", ;");

        if (n > 0 && n < sizeof(stub_list[0])) {
            memcpy(stub_list[stub_list_count], v, n);
            stub_list[stub_list_count][n] = '\0';
            stub_list_count++;
        }
        v += n;
        while (*v == ',' || *v == ' ' || *v == ';') {
            v++;
        }
    }
}

static int forced_stub(const char* name)
{
    int i;

    if (!stub_list_ready) {
        stub_list_parse();
    }
    for (i = 0; i < stub_list_count; i++) {
        if (strcmp(stub_list[i], name) == 0) {
            return 1;
        }
    }
    return 0;
}

#define EFFECT_TRACE(level) (port_debug(PORT_DBG_TRACE_EFFECTS) >= (level))
#define FX_PRINT(fmt, ...) printf("[effects] f%d " fmt, g_port_game_frame, __VA_ARGS__) /* f<n>: the game frame it happened in */

static const char kind_letter[] = "bze";

/* ", monster 12" (and whether the module runs on a model it was not made for); only for traces. */
static const char* port_fx_monster_note(int monster, int foreign)
{
    static char buf[64];

    snprintf(buf, sizeof(buf), ", monster %d%s", monster, foreign ? " (module made for another model)" : "");
    return buf;
}

/* "b012" for (0, 12); only for traces. */
static const char* module_label(int kind, int id)
{
    static char buf[4][12];
    static int next;
    char* out = buf[next++ & 3];

    snprintf(out, sizeof(buf[0]), "%c%03d", kind >= 0 && kind < 3 ? kind_letter[kind] : '?', id);
    return out;
}

/* ---- the module table ------------------------------------------------------------------------------------------- */

const PortEffectModule* port_effect_find(int kind, int id)
{
    int i;

    for (i = 0; i < port_effect_module_count; i++) {
        const PortEffectModule* m = &port_effect_module_table[i];

        if (m->kind == kind && m->id == id) {
            return m;
        }
    }
    return NULL;
}

/*
 * The work area of effect slot j. The console's is game_arena_base + 0x148000 + j * 0x8000. A module keeps pointers to
 * tables inside its work area in 32-bit members (effect_host.c), so the host's is in the low 4 GB; nothing but the
 * module looks at the area. The arena's copy is the fallback for the stub, which never touches the area.
 */
static u8* slot_work_area(int j)
{
    u8* w = (u8*)port_effect_work_area(j);

    return w != NULL ? w : (u8*)((uintptr_t)game_arena_base + 0x148000 + ((uintptr_t)j << 15));
}

int g_port_effects_force_stub; /* test hook (effect_modules.h): every module loaded now is the stub */

/*
 * PORT_FX_FORCE_B=<n> (test hook): every kind-0 module (a monster's basic attack) runs the code of module b<n>, started by the
 * battle's own code in its own context (arguments, camera state, timing), whatever monster attacks. The loader's bookkeeping
 * still goes by the requested (kind, id). Used to look at one module in a natural battle instead of through the gallery.
 */
static int force_b_id(void)
{
    static int id = -2;

    if (id == -2) {
        const char* v = getenv("PORT_FX_FORCE_B");

        id = (v != NULL && v[0] != '\0') ? atoi(v) : -1;
    }
    return id;
}

/* The code behind module (kind, id): its decompiled module, or the stub. */
static const PortEffectModule* port_effect_module_code(int kind, int id)
{
    const PortEffectModule* m;

    if (kind == 0 && force_b_id() >= 0) {
        id = force_b_id();
    }
    if (g_port_effects_force_stub || port_settings_get_int("effects.mode") != 0 || !port_effect_low_memory_ok()) {
        return &stub_module;
    }
    m = port_effect_find(kind, id);
    if (m == NULL || forced_stub(m->name)) {
        return &stub_module;
    }
    if (*m->work_size > EFFECT_WORK_BYTES) {
        fprintf(stderr, "[effects] %s: work struct is %u bytes on this host, over the %u-byte slot: stubbed\n", m->name,
                *m->work_size, EFFECT_WORK_BYTES);
        return &stub_module;
    }
    return m;
}

/* Code of the linked module in each entry of the state (parallel to EffectModuleState.modules). */
static const PortEffectModule* module_code[EFFECT_MODULE_COUNT];

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

EffectModuleState g_effect_modules;

s32 effect_get_arg_c(void)
{
    return g_effect_modules.cur_arg_c;
}

void effect_set_arg_c(s32 value)
{
    g_effect_modules.cur_arg_c = value;
}

s32 effect_get_arg_b(void)
{
    return g_effect_modules.cur_arg_b;
}

void effect_set_arg_b(s32 value)
{
    g_effect_modules.cur_arg_b = value;
}

int effect_set_delay(int slot, int delay)
{
    BOOL level;
    EffectSlot* s = &g_effect_modules.slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return 0;
    }
    level = OSDisableInterrupts();
    if (s->state == EFFECT_SLOT_FREE) {
        OSRestoreInterrupts(level);
        return 0;
    }
    s->delay = delay;
    OSRestoreInterrupts(level);
    return 1;
}

int effect_slot_age(int slot)
{
    EffectSlot* s = &g_effect_modules.slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return -1;
    }
    if (s->state == EFFECT_SLOT_FREE) {
        return -1;
    }
    return s->count;
}

int effect_slot_result(int slot)
{
    EffectSlot* s = &g_effect_modules.slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return -1;
    }
    if (s->state == EFFECT_SLOT_FREE) {
        return -1;
    }
    return s->result;
}

int effect_slots_status(int kind, int id)
{
    EffectSlot* s = g_effect_modules.slots;
    int flags = 0;
    int i;

    for (i = 0; i < EFFECT_SLOT_COUNT; i++, s++) {
        if (kind >= 0 && s->kind != kind) {
            continue;
        }
        if (id >= 0 && s->id != id) {
            continue;
        }
        if (s->state == EFFECT_SLOT_FREE) {
            continue;
        }
        if (s->state == EFFECT_SLOT_RUNNING) {
            flags |= 1;
        }
        if (s->state == EFFECT_SLOT_WAITING) {
            flags |= 2;
        }
        if (s->pause_req) {
            flags |= 4;
        }
        if (s->stop_req) {
            flags |= 8;
        }
    }
    return flags;
}

int effect_slot_status(int slot)
{
    EffectSlot* s = &g_effect_modules.slots[slot];
    int flags = 0;

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return 0;
    }
    if (s->state == EFFECT_SLOT_FREE) {
        return 0;
    }
    if (s->state == EFFECT_SLOT_RUNNING) {
        flags |= 1;
    }
    if (s->state == EFFECT_SLOT_WAITING) {
        flags |= 2;
    }
    if (s->pause_req) {
        flags |= 4;
    }
    if (s->stop_req) {
        flags |= 8;
    }
    return flags;
}

int effect_slot_set_pause(int slot, int pause)
{
    EffectSlot* s = &g_effect_modules.slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return 0;
    }
    if (s->state == EFFECT_SLOT_FREE) {
        return 0;
    }
    if (pause != 0) {
        if (s->state != EFFECT_SLOT_RUNNING) {
            return 0;
        }
    } else {
        if (s->state == EFFECT_SLOT_WAITING) {
            s->state = EFFECT_SLOT_RUNNING;
        }
    }
    s->pause_req = pause;
    return 1;
}

int effect_free_slots(int kind, int id)
{
    EffectSlot* s = g_effect_modules.slots;
    int freed = 0;
    int i = 0;

    for (; i < EFFECT_SLOT_COUNT; i++, s++) {
        if (kind >= 0 && s->kind != kind) {
            continue;
        }
        if (id >= 0 && s->id != id) {
            continue;
        }
        freed |= effect_slot_free(i);
    }
    return freed;
}

int effect_slot_free(int slot)
{
    BOOL level;
    EffectModule* m;
    EffectModuleState* g = &g_effect_modules;
    EffectSlot* s = &g->slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return 0;
    }
    level = OSDisableInterrupts();
    if (s->state == EFFECT_SLOT_FREE) {
        OSRestoreInterrupts(level);
        return 0;
    }
    if (EFFECT_TRACE(1)) {
        FX_PRINT("end slot %d %s after %u calls (result %d)\n", slot, module_label(s->kind, s->id), (unsigned)s->count,
               (int)s->result);
    }
    if (s->on_end != NULL) {
        s->on_end(s->user);
    }
    s->state = EFFECT_SLOT_FREE;
    m = effect_module_search(s->kind, s->id, EFFECT_MODULE_LINKED);
    if (m != NULL && effect_slots_status(s->kind, s->id) == 0) {
        module_code[m - g->modules]->epilog();
        m->state = EFFECT_MODULE_IDLE;
    }
    port_fx_skin_slot_clear(slot);
    OSRestoreInterrupts(level);
    return 1;
}

int effect_start(int kind, int id, int arg, s32 arg_b, s32 arg_c, EffectCallback on_end, void* user)
{
    EffectModuleState* g = &g_effect_modules;
    EffectSlot* s = &g->slots[EFFECT_SLOT_COUNT - 1];
    EffectModule* m;
    const PortEffectModule* code;
    int j;
    int result;
    int skin = -1, skin_monster = -1, skin_foreign = 0;

    if (kind < 0 || kind >= EFFECT_KIND_COUNT) {
        return -1;
    }
    if (id < 0 || id >= 0xFFFF) {
        return -1;
    }
    m = effect_module_find(kind, id);
    if (m == NULL) {
        return -1;
    }
    code = module_code[m - g->modules];
    for (j = EFFECT_SLOT_COUNT - 1; j >= 0; j--, s--) {
        u8* work = slot_work_area(j);

        if (s->state != EFFECT_SLOT_FREE) {
            continue;
        }
        if (effect_slots_status(s->kind, s->id) == 0) {
            code->prolog();
        }
        if (code != &stub_module && ((uintptr_t)work > 0xFFFFFFFFu || (uintptr_t)work + EFFECT_WORK_BYTES > 0x100000000ull)) {
            /* The module keeps 32-bit pointers into its work area (port_effect_prelude.h): an area above 4 GB would be truncated. */
            fprintf(stderr, "[effects] work area %p of slot %d is above 4 GB: effect %s not started\n", (void*)work, j, code->name);
            return -1;
        }
        if (code != &stub_module && g_port_game_frame > 0 && g_cur_cam_slot != CAM_SLOT_3D && g_cam_stack_depth == 0) {
            /*
             * The game starts an effect inside the scene's update, where main.c has selected the 3D camera. A start with the HUD
             * camera selected (the top or the end of a frame) makes the camera-shake modules (b014, b047, b053, b070, b097, b111,
             * b148, b160, b165, b166) save the HUD camera's pose and later put it on the 3D camera: the battle then looks from below
             * the ground. Nothing in the game does this; it is how the first gallery harness went wrong (port/docs/effects.md, "Camera shake modules").
             */
            static int warned;

            if (!warned) {
                warned = 1;
                fprintf(stderr, "[effects] warning: %s started with camera slot %d selected, not the 3D camera (slot 0)\n", code->name,
                        (int)g_cur_cam_slot);
            }
        }
        effect_set_arg_b(arg_b);
        effect_set_arg_c(arg_c);
        /* effect skins (mods stage 3b): the monster that started the effect, and its skin, current while its module runs */
        skin = port_fx_skin_effect_start(j, kind, id, &skin_monster, &skin_foreign);
        port_fx_skin_enter(j);
        result = code->entry(work, arg);
        port_fx_skin_leave();
        s->state = EFFECT_SLOT_RUNNING;
        s->kind = kind;
        s->id = id;
        s->arg = arg;
        s->arg_b = arg_b;
        s->arg_c = arg_c;
        s->pause_req = 0;
        s->stop_req = 0;
        s->count = 0;
        s->delay = 0;
        s->result = 0;
        s->on_end = on_end;
        s->user = user;
        if (EFFECT_TRACE(1)) {
            FX_PRINT("start slot %d %s (%s) arg %d b 0x%X c 0x%X -> %d (camera slot %d, stack %d, model camera %d)%s%s%s\n", j,
                   module_label(kind, id), code->name, arg, (unsigned)arg_b, (unsigned)arg_c, result, (int)g_cur_cam_slot,
                   (int)g_cam_stack_depth, (int)g_cur_model_cam,
                   skin_monster >= 0 ? port_fx_monster_note(skin_monster, skin_foreign) : "", skin >= 0 ? ", skin " : "",
                   skin >= 0 ? port_fx_skin_name(skin) : "");
        }
        if (result == EFFECT_RESULT_DONE) {
            effect_slot_free(j);
            j = -1;
        }
        return j;
    }
    if (EFFECT_TRACE(1)) {
        FX_PRINT("start %s refused: all %d slots busy\n", module_label(kind, id), EFFECT_SLOT_COUNT);
    }
    return -1;
}

int effect_start_simple(int kind, int id, int arg, s32 arg_b, s32 arg_c)
{
    return effect_start(kind, id, arg, arg_b, arg_c, NULL, NULL);
}

void effect_update(int kind, int id)
{
    EffectModuleState* g = &g_effect_modules;
    EffectSlot* s = g->slots;
    int j;

    for (j = 0; j < EFFECT_SLOT_COUNT; j++, s++) {
        u8* work = slot_work_area(j);
        int cmd = -1;

        if (s->state == EFFECT_SLOT_RUNNING && (kind < 0 || s->kind == kind) && (id < 0 || s->id == id)) {
            EffectModule* m = effect_module_search(s->kind, s->id, EFFECT_MODULE_LINKED);

            if (m != NULL) {
                if (s->delay != 0) {
                    s->delay--;
                } else {
                    if (s->pause_req) {
                        cmd = EFFECT_CMD_PAUSE;
                    }
                    if (s->stop_req) {
                        cmd = EFFECT_CMD_STOP;
                    }
                    effect_set_arg_b(s->arg_b);
                    effect_set_arg_c(s->arg_c);
                    port_fx_skin_enter(j);
                    s->result = module_code[m - g->modules]->entry(work, cmd);
                    port_fx_skin_leave();
                    s->count++;
                    if (EFFECT_TRACE(2)) {
                        FX_PRINT("tick slot %d %s cmd %d -> %d (call %u)\n", j, module_label(s->kind, s->id), cmd,
                               (int)s->result, (unsigned)s->count);
                    }
                    if (cmd == EFFECT_CMD_PAUSE) {
                        if (s->result == EFFECT_RESULT_DONE) {
                            s->state = EFFECT_SLOT_WAITING;
                        }
                    } else if (s->result == EFFECT_RESULT_DONE) {
                        effect_slot_free(j);
                    }
                }
            }
        }
    }
}

/* The original's DVD completion callback (read and OSLink the module). Nothing is ever queued here. */
void effect_module_read_done(DvdRequest* req, int ok)
{
    (void)req;
    (void)ok;
}

int effect_module_load(int kind, int id, int priority, int force)
{
    EffectModuleState* g = &g_effect_modules;
    EffectModule* m;
    int prio;
    BOOL level;

    if (kind < 0 || kind >= EFFECT_KIND_COUNT) {
        return 0;
    }
    if (id < 0 || id >= 0xFFFF) {
        return 0;
    }
    level = OSDisableInterrupts();
    /* A module is never in the LOADING state here, so the original's two waits on it fall through. */
    m = effect_module_find(kind, id);
    if (m != NULL) {
        if (priority < 0 || priority > 0xFF) {
            priority = m->priority;
        }
        if (!force) {
            m->priority = priority;
            OSRestoreInterrupts(level);
            return 1;
        }
        effect_module_unload(kind, id);
    }
    m = effect_module_search(-1, -1, EFFECT_MODULE_FREE);
    if (m == NULL) {
        m = effect_module_search(-1, -1, EFFECT_MODULE_IDLE);
        if (m == NULL) {
            OSRestoreInterrupts(level);
            return 0;
        }
        effect_module_unload(m->kind, m->id);
    }
    prio = MIN(MAX(priority, 0), 0xFF);
    /* "Read and link" the module: it is available at once. */
    module_code[m - g->modules] = port_effect_module_code(kind, id);
    m->kind = kind;
    m->id = id;
    m->priority = prio;
    m->bss = NULL;
    m->state = EFFECT_MODULE_LINKED;
    if (EFFECT_TRACE(1)) {
        FX_PRINT("load %s into entry %d, priority %d%s: %s\n", module_label(kind, id), (int)(m - g->modules), prio,
               force ? " (forced)" : "", module_code[m - g->modules] == &stub_module ? "stub" : "C");
    }
    OSRestoreInterrupts(level);
    return 1;
}

int effect_module_mark_idle(int kind, int id)
{
    BOOL level;
    EffectModule* m;
    int count;
    int i;

    level = OSDisableInterrupts();
    count = 0;
    i = 0;
    m = g_effect_modules.modules;
    for (; i < EFFECT_MODULE_COUNT; i++, m++) {
        if (kind >= 0 && m->kind != kind) {
            continue;
        }
        if (id >= 0 && m->id != id) {
            continue;
        }
        if (m->state == EFFECT_MODULE_LINKED && effect_slots_status(m->kind, m->id) == 0) {
            m->state = EFFECT_MODULE_IDLE;
            count++;
        }
    }
    OSRestoreInterrupts(level);
    return count;
}

int effect_module_revive(int kind, int id)
{
    BOOL level;
    EffectModule* m;
    int count;

    level = OSDisableInterrupts();
    count = 0;
    for (;;) {
        m = effect_module_search(kind, id, EFFECT_MODULE_IDLE);
        if (m == NULL) {
            break;
        }
        m->state = EFFECT_MODULE_LINKED;
        count++;
    }
    OSRestoreInterrupts(level);
    return count;
}

EffectModule* effect_module_find(int kind, int id)
{
    BOOL level;
    EffectModule* m;

    if (kind < 0 || kind >= EFFECT_KIND_COUNT) {
        return NULL;
    }
    if (id < 0 || id >= 0xFFFF) {
        return NULL;
    }
    level = OSDisableInterrupts();
    m = effect_module_search(kind, id, EFFECT_MODULE_LINKED);
    if (m != NULL) {
        OSRestoreInterrupts(level);
        return m;
    }
    m = effect_module_search(kind, id, EFFECT_MODULE_IDLE);
    if (m != NULL) {
        m->state = EFFECT_MODULE_LINKED;
        OSRestoreInterrupts(level);
        return m;
    }
    OSRestoreInterrupts(level);
    return NULL;
}

int effect_module_unload(int kind, int id)
{
    BOOL level;
    EffectModule* m;
    int ret;
    int i;

    level = OSDisableInterrupts();
    ret = 0;
    i = 0;
    m = g_effect_modules.modules;
    for (; i < EFFECT_MODULE_COUNT; i++, m++) {
        if (m->state != EFFECT_MODULE_FREE && m->state != EFFECT_MODULE_LOADING) {
            if (kind >= 0 && m->kind != kind) {
                continue;
            }
            if (id >= 0 && m->id != id) {
                continue;
            }
            effect_free_slots(m->kind, m->id);
            if (EFFECT_TRACE(1)) {
                FX_PRINT("unload %s from entry %d\n", module_label(m->kind, m->id), i);
            }
            module_code[i] = NULL;
            m->bss = NULL;
            m->kind = EFFECT_KIND_NONE;
            m->id = EFFECT_ID_NONE;
            m->priority = 0;
            m->state = EFFECT_MODULE_FREE;
            ret = 1;
        }
    }
    OSRestoreInterrupts(level);
    return ret;
}

EffectModule* effect_module_search(int kind, int id, int state)
{
    BOOL level;
    EffectModule* best;
    EffectModule* m;
    int best_prio;
    int i;

    level = OSDisableInterrupts();
    best = NULL;
    best_prio = 0x100;
    m = g_effect_modules.modules;
    for (i = 0; i < EFFECT_MODULE_COUNT; i++, m++) {
        if (kind >= 0 && m->kind != kind) {
            continue;
        }
        if (id >= 0 && m->id != id) {
            continue;
        }
        if (state >= 0 && m->state != state) {
            continue;
        }
        if (best == NULL || m->priority < best_prio) {
            best_prio = m->priority;
            best = m;
        }
    }
    OSRestoreInterrupts(level);
    return best;
}

void effect_module_set_dir(const char* dir)
{
    EffectModuleState* g = &g_effect_modules;
    size_t len;

    if (dir != NULL) {
        len = strlen(dir);
        strcpy(g->dir, dir);
        if (len > 1 && g->dir[len - 1] != '/') {
            strcat(g->dir, "/");
        }
    } else {
        strcpy(g->dir, "");
    }
}

void effect_module_init(void)
{
    EffectModuleState* g = &g_effect_modules;
    EffectModule* m = g->modules;
    EffectSlot* s;
    int i;

    for (i = 0; i < EFFECT_MODULE_COUNT; i++, m++) {
        m->kind = EFFECT_KIND_NONE;
        m->id = EFFECT_ID_NONE;
        m->priority = 0;
        m->state = EFFECT_MODULE_FREE;
        m->bss = NULL;
        module_code[i] = NULL;
    }
    s = g->slots;
    for (i = 0; i < EFFECT_SLOT_COUNT; i++, s++) {
        s->state = EFFECT_SLOT_FREE;
    }
    g->cur_arg_b = 0;
    g->cur_arg_c = 0;
    effect_module_set_dir("effect/org");
}
