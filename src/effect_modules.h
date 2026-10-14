/*
 * The decompiled effect modules as the PC build links them (port/docs/effects.md).
 *
 * port/tools/gen_effect_modules.py finds the modules whose src/effect/<m>.c is completely in C and writes the table
 * below (build dir, effect_modules_gen.c) plus one wrapper translation unit per module that renames the module's
 * `_prolog`, `_epilog` and `_unresolved` (every module uses these retail names) to fxmod_<m>_prolog and so on.
 * effect_module_host.c looks (kind, id) up in this table; a module that is not in it keeps the "finished at once" stub.
 */
#ifndef PORT_EFFECT_MODULES_H
#define PORT_EFFECT_MODULES_H

#define EFFECT_WORK_BYTES 0x8000u /* work area of one effect slot (the console's arena + 0x148000 + slot * 0x8000) */
#define EFFECT_TEST_BYTES 0x9000u /* the self test's private work area: 0x8000 bytes and a 0x1000-byte guard */

typedef struct PortEffectModule {
    const char* name;                           /* "b012": archive letter and the 3-digit slot */
    int kind;                                   /* 0 = B_MODULE.MRG, 1 = Z_MODULE.MRG */
    int id;                                     /* slot number in the archive */
    void (*prolog)(void);                       /* the first effect of the module starts */
    void (*epilog)(void);                       /* the last effect of the module ended */
    int (*entry)(void* work, int cmd);          /* EffectCmd protocol: >= 0 create, -1 tick, -2 pause, -3 stop; 5 = done */
    const unsigned* work_size;                  /* sizeof the work struct `entry` takes (host layout; 0 = untyped, not checked) */
} PortEffectModule;

extern const PortEffectModule port_effect_module_table[];
extern const int port_effect_module_count;

/* Registers effects.mode (the loader's c / stub choice, --effects, PORT_EFFECTS). Call with the other settings. */
void port_effects_define_settings(void);

/* The work areas of the effect slots, in the low 4 GB (effect_host.c, port/docs/effects.md "Layout"): NULL when the
 * process got no low memory, in which case no C module is used. */
int port_effect_low_memory_ok(void);
void* port_effect_work_area(int slot);
void* port_effect_test_area(void); /* EFFECT_TEST_BYTES, for the self test */

/* Texture handles (the effect prelude's wrappers translate them): the handle of a game pointer, and back. A number that was
 * never issued becomes NULL and is counted. */
unsigned port_fx_tex_handle(const void* real);
void* port_fx_tex_real(unsigned handle);
unsigned port_fx_tex_bad_count(void);

/* Probes of the effect library's helpers, compiled with the effect flags (effect_probe_gen.c, written by gen_effect_modules.py): the
 * numbers the host build gives must be the console's. fx_sqrtf is the square root with the frsqrte refinement; fx_beam_aim sets the two
 * angles (32768 = pi) that aim an effect from point a at point b, from the pitch of the line (needs the root) and its heading. */
float port_fx_probe_sqrtf(float x);
void port_fx_probe_aim(const float a[3], const float b[3], int* rx, int* ry);

/* Test hook (port_selftest.c): while set, every module that is loaded is the stub, whatever the settings say. */
extern int g_port_effects_force_stub;

/* The table entry of module (kind, id), NULL when it is not in C yet. */
const PortEffectModule* port_effect_find(int kind, int id);

#endif /* PORT_EFFECT_MODULES_H */
