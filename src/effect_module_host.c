/*
 * Host replacement of the effect module loader (src/game/effect_module.c).
 *
 * The original reads a relocatable PowerPC module (effect/*_MODULE.MRG) into the game arena, OSLinks it
 * and calls its prolog, effect entry and epilog through 32-bit function offsets in the module header.
 * That cannot run on the host (user decision 2026-10-07: the modules are decompiled, never translated),
 * and the header's u32 offsets cannot hold host function pointers anyway. This unit keeps the loader's
 * whole state machine (module entries FREE/LOADING/LINKED/IDLE, eviction by priority, four effect slots,
 * the command protocol of fn_800A8D9C, argument publishing, delay and pause) with the same API
 * (include/game/effect_module.h), and swaps what a module IS: a table of host function pointers
 * (PortEffectModule) instead of an image in the arena.
 *
 * STUB: until a module is decompiled, every (kind, id) maps to `stub_module`, whose entry reports
 * "finished" (EFFECT_RESULT_DONE, 5) at once: no OSLink, no DVD read of *_MODULE.MRG. A module is
 * "loaded" the moment it is requested (state LINKED at once, never LOADING). An effect that starts
 * is therefore freed again inside fn_800A8BA8 (its on_end callback runs, the module goes IDLE) and the
 * call returns -1, which is the loader's own "entry function finished at once" result; battle code has
 * an apply-at-once path for it (the effect's visuals and hit animations are lost, the hit applies
 * immediately). Decompiled modules plug in by returning their PortEffectModule from
 * port_effect_module_code().
 *
 * What is not kept: the arena image slots (game_arena_base + 0xC8000, 16 x 0x8000) are no longer
 * written, the .bss block is never allocated, and fn_800A8F48 (the DVD callback) has nothing to do.
 * The effect work areas (arena + 0x148000, 4 x 0x8000) are still passed to the entry functions.
 */
#include <dolphin/os.h>
#include <game/dvd_file.h>
#include <game/effect_module.h>
#include <game/sys_init.h>
#include <string.h>

/* The code of one effect module, as host function pointers (the table that replaces the REL image). */
typedef struct PortEffectModule {
    void (*prolog)(void);                  /* first effect of the module starts */
    void (*epilog)(void);                  /* last effect of the module ended */
    int (*entry)(void* work, int cmd);     /* EffectCmd protocol: >= 0 create, -1 tick, -2 pause, -3 stop; 5 = done */
} PortEffectModule;

static void stub_hook(void)
{
}

static int stub_entry(void* work, int cmd)
{
    (void)work;
    (void)cmd;
    return EFFECT_RESULT_DONE;
}

static const PortEffectModule stub_module = { stub_hook, stub_hook, stub_entry };

/* The code behind module (kind, id). Every module is the stub until it has been decompiled. */
static const PortEffectModule* port_effect_module_code(int kind, int id)
{
    (void)kind;
    (void)id;
    return &stub_module;
}

/* Code of the linked module in each entry of the state (parallel to EffectModuleState.modules). */
static const PortEffectModule* module_code[EFFECT_MODULE_COUNT];

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

EffectModuleState lbl_801BF220;

s32 fn_800A8684(void)
{
    return lbl_801BF220.cur_arg_c;
}

void fn_800A8694(s32 value)
{
    lbl_801BF220.cur_arg_c = value;
}

s32 fn_800A86A4(void)
{
    return lbl_801BF220.cur_arg_b;
}

void fn_800A86B4(s32 value)
{
    lbl_801BF220.cur_arg_b = value;
}

int fn_800A86C4(int slot, int delay)
{
    BOOL level;
    EffectSlot* s = &lbl_801BF220.slots[slot];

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

int fn_800A8750(int slot)
{
    EffectSlot* s = &lbl_801BF220.slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return -1;
    }
    if (s->state == EFFECT_SLOT_FREE) {
        return -1;
    }
    return s->count;
}

int fn_800A879C(int slot)
{
    EffectSlot* s = &lbl_801BF220.slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return -1;
    }
    if (s->state == EFFECT_SLOT_FREE) {
        return -1;
    }
    return s->result;
}

int fn_800A87E4(int kind, int id)
{
    EffectSlot* s = lbl_801BF220.slots;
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

int fn_800A88F0(int slot)
{
    EffectSlot* s = &lbl_801BF220.slots[slot];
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

int fn_800A8974(int slot, int pause)
{
    EffectSlot* s = &lbl_801BF220.slots[slot];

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

int fn_800A89F4(int kind, int id)
{
    EffectSlot* s = lbl_801BF220.slots;
    int freed = 0;
    int i = 0;

    for (; i < EFFECT_SLOT_COUNT; i++, s++) {
        if (kind >= 0 && s->kind != kind) {
            continue;
        }
        if (id >= 0 && s->id != id) {
            continue;
        }
        freed |= fn_800A8A7C(i);
    }
    return freed;
}

int fn_800A8A7C(int slot)
{
    BOOL level;
    EffectModule* m;
    EffectModuleState* g = &lbl_801BF220;
    EffectSlot* s = &g->slots[slot];

    if (slot < 0 || slot >= EFFECT_SLOT_COUNT) {
        return 0;
    }
    level = OSDisableInterrupts();
    if (s->state == EFFECT_SLOT_FREE) {
        OSRestoreInterrupts(level);
        return 0;
    }
    if (s->on_end != NULL) {
        s->on_end(s->user);
    }
    s->state = EFFECT_SLOT_FREE;
    m = fn_800A9700(s->kind, s->id, EFFECT_MODULE_LINKED);
    if (m != NULL && fn_800A87E4(s->kind, s->id) == 0) {
        module_code[m - g->modules]->epilog();
        m->state = EFFECT_MODULE_IDLE;
    }
    OSRestoreInterrupts(level);
    return 1;
}

int fn_800A8BA8(int kind, int id, int arg, s32 arg_b, s32 arg_c, EffectCallback on_end, void* user)
{
    EffectModuleState* g = &lbl_801BF220;
    EffectSlot* s = &g->slots[EFFECT_SLOT_COUNT - 1];
    EffectModule* m;
    const PortEffectModule* code;
    int j;
    int result;
    uintptr_t base2;

    if (kind < 0 || kind >= EFFECT_KIND_COUNT) {
        return -1;
    }
    if (id < 0 || id >= 0xFFFF) {
        return -1;
    }
    m = fn_800A9504(kind, id);
    if (m == NULL) {
        return -1;
    }
    code = module_code[m - g->modules];
    base2 = (uintptr_t)game_arena_base + 0x148000;
    for (j = EFFECT_SLOT_COUNT - 1; j >= 0; j--, s--) {
        u8* work = (u8*)(base2 + (j << 15));

        if (s->state != EFFECT_SLOT_FREE) {
            continue;
        }
        if (fn_800A87E4(s->kind, s->id) == 0) {
            code->prolog();
        }
        fn_800A86B4(arg_b);
        fn_800A8694(arg_c);
        result = code->entry(work, arg);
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
        if (result == EFFECT_RESULT_DONE) {
            fn_800A8A7C(j);
            j = -1;
        }
        return j;
    }
    return -1;
}

int fn_800A8D74(int kind, int id, int arg, s32 arg_b, s32 arg_c)
{
    return fn_800A8BA8(kind, id, arg, arg_b, arg_c, NULL, NULL);
}

void fn_800A8D9C(int kind, int id)
{
    EffectModuleState* g = &lbl_801BF220;
    EffectSlot* s = g->slots;
    int j;

    for (j = 0; j < EFFECT_SLOT_COUNT; j++, s++) {
        u8* work = (u8*)((intptr_t)game_arena_base + 0x150000 + (j << 15) - 0x8000);
        int cmd = -1;

        if (s->state == EFFECT_SLOT_RUNNING && (kind < 0 || s->kind == kind) && (id < 0 || s->id == id)) {
            EffectModule* m = fn_800A9700(s->kind, s->id, EFFECT_MODULE_LINKED);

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
                    fn_800A86B4(s->arg_b);
                    fn_800A8694(s->arg_c);
                    s->result = module_code[m - g->modules]->entry(work, cmd);
                    s->count++;
                    if (cmd == EFFECT_CMD_PAUSE) {
                        if (s->result == EFFECT_RESULT_DONE) {
                            s->state = EFFECT_SLOT_WAITING;
                        }
                    } else if (s->result == EFFECT_RESULT_DONE) {
                        fn_800A8A7C(j);
                    }
                }
            }
        }
    }
}

/* The original's DVD completion callback (read and OSLink the module). Nothing is ever queued here. */
void fn_800A8F48(DvdRequest* req, int ok)
{
    (void)req;
    (void)ok;
}

int fn_800A90AC(int kind, int id, int priority, int force)
{
    EffectModuleState* g = &lbl_801BF220;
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
    m = fn_800A9504(kind, id);
    if (m != NULL) {
        if (priority < 0 || priority > 0xFF) {
            priority = m->priority;
        }
        if (!force) {
            m->priority = priority;
            OSRestoreInterrupts(level);
            return 1;
        }
        fn_800A95EC(kind, id);
    }
    m = fn_800A9700(-1, -1, EFFECT_MODULE_FREE);
    if (m == NULL) {
        m = fn_800A9700(-1, -1, EFFECT_MODULE_IDLE);
        if (m == NULL) {
            OSRestoreInterrupts(level);
            return 0;
        }
        fn_800A95EC(m->kind, m->id);
    }
    prio = MIN(MAX(priority, 0), 0xFF);
    /* "Read and link" the module: it is available at once. */
    module_code[m - g->modules] = port_effect_module_code(kind, id);
    m->kind = kind;
    m->id = id;
    m->priority = prio;
    m->bss = NULL;
    m->state = EFFECT_MODULE_LINKED;
    OSRestoreInterrupts(level);
    return 1;
}

int fn_800A93E0(int kind, int id)
{
    BOOL level;
    EffectModule* m;
    int count;
    int i;

    level = OSDisableInterrupts();
    count = 0;
    i = 0;
    m = lbl_801BF220.modules;
    for (; i < EFFECT_MODULE_COUNT; i++, m++) {
        if (kind >= 0 && m->kind != kind) {
            continue;
        }
        if (id >= 0 && m->id != id) {
            continue;
        }
        if (m->state == EFFECT_MODULE_LINKED && fn_800A87E4(m->kind, m->id) == 0) {
            m->state = EFFECT_MODULE_IDLE;
            count++;
        }
    }
    OSRestoreInterrupts(level);
    return count;
}

int fn_800A9498(int kind, int id)
{
    BOOL level;
    EffectModule* m;
    int count;

    level = OSDisableInterrupts();
    count = 0;
    for (;;) {
        m = fn_800A9700(kind, id, EFFECT_MODULE_IDLE);
        if (m == NULL) {
            break;
        }
        m->state = EFFECT_MODULE_LINKED;
        count++;
    }
    OSRestoreInterrupts(level);
    return count;
}

EffectModule* fn_800A9504(int kind, int id)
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
    m = fn_800A9700(kind, id, EFFECT_MODULE_LINKED);
    if (m != NULL) {
        OSRestoreInterrupts(level);
        return m;
    }
    m = fn_800A9700(kind, id, EFFECT_MODULE_IDLE);
    if (m != NULL) {
        m->state = EFFECT_MODULE_LINKED;
        OSRestoreInterrupts(level);
        return m;
    }
    OSRestoreInterrupts(level);
    return NULL;
}

int fn_800A95EC(int kind, int id)
{
    BOOL level;
    EffectModule* m;
    int ret;
    int i;

    level = OSDisableInterrupts();
    ret = 0;
    i = 0;
    m = lbl_801BF220.modules;
    for (; i < EFFECT_MODULE_COUNT; i++, m++) {
        if (m->state != EFFECT_MODULE_FREE && m->state != EFFECT_MODULE_LOADING) {
            if (kind >= 0 && m->kind != kind) {
                continue;
            }
            if (id >= 0 && m->id != id) {
                continue;
            }
            fn_800A89F4(m->kind, m->id);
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

EffectModule* fn_800A9700(int kind, int id, int state)
{
    BOOL level;
    EffectModule* best;
    EffectModule* m;
    int best_prio;
    int i;

    level = OSDisableInterrupts();
    best = NULL;
    best_prio = 0x100;
    m = lbl_801BF220.modules;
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

void fn_800A9830(const char* dir)
{
    EffectModuleState* g = &lbl_801BF220;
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

void fn_800A98C4(void)
{
    EffectModuleState* g = &lbl_801BF220;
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
    fn_800A9830("effect/org");
}
