/*
 * Effect skins (mods, stage 3b; port/docs/mods.md "Mods, stage 3b: effect skins").
 *
 * A skin changes how the attack effects of the monsters that use it look, with no code in the mod: it replaces textures of the
 * battle effect texture set (Texture/EFFECT.MRG, `asset_get_image(4, 0, n)`, the only textures the effect modules ask for) with
 * pictures from the mod, and tints (multiplies, optionally hue-rotates) the colours of what the effect draws. It applies only
 * while an effect that a monster with the skin started is running: the effect loader (effect_module_host.c) decides the skin when
 * an effect starts in a slot and makes it current around every call of that slot's module; the texture lookup of the effect
 * prelude and the prim submission of gxstate_host.c ask this unit while it is current. Other effects, the HUD and the models
 * are not touched.
 *
 * The data side (`[effect_skin.<name>]`, `effect_skin = "<name>"` in `[monster.N]` / `[new_monster.<key>]`) is resolved by
 * port_data_tables.c, checked and decoded by port_mods_data.c and installed through the calls below. An effect composer can use
 * the same calls (define a skin, assign it, read the current one).
 */
#ifndef PORT_FX_SKIN_H
#define PORT_FX_SKIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_FX_SKIN_MAX 64          /* skins of an installed set */
#define PORT_FX_SKIN_NAME_MAX 48     /* bytes of a name, with the terminating zero */
#define PORT_FX_SKIN_TEX_COUNT 66    /* images of the battle effect texture set (Texture/EFFECT.MRG) */
#define PORT_FX_SKIN_TEX_MIN_SIDE 4
#define PORT_FX_SKIN_TEX_MAX_SIDE 1024
#define PORT_FX_SKIN_FILE_MAX (8u << 20) /* bytes of a picture file */

/* Attributes of a skin (the members of `[effect_skin.<name>]`). */
enum {
    PORT_SKIN_ATTR_TEXTURE,     /* texture.<n> = "picture.png" */
    PORT_SKIN_ATTR_TINT,        /* tint = [r, g, b] or [r, g, b, a], 0..255 each, 255 = unchanged */
    PORT_SKIN_ATTR_HUE,         /* hue = degrees, -180..180, rotates the hue of the drawn colours */
    PORT_SKIN_ATTR_TINT_SCREEN, /* tint_screen = true/false: also tint the prims that draw a copy of the screen (default true) */
    PORT_SKIN_ATTR_BASIC,       /* basic = true/false: the skin applies to the basic attack (default true) */
    PORT_SKIN_ATTR_SPECIAL,     /* special = true/false: ... and to the special attack (default true) */
    PORT_SKIN_ATTR_TINT_MODELS, /* tint_models = true/false: also tint the copies of monster models the effect draws (default true) */
};

/* ---- pictures --------------------------------------------------------------------------------------------------------------- */

/* Decodes a PNG and encodes it as a GameCube RGBA8 texture (4x4 tiles, the AR block then the GB block, as GX reads it). Width and
 * height must be powers of two from PORT_FX_SKIN_TEX_MIN_SIDE to PORT_FX_SKIN_TEX_MAX_SIDE. Returns 1 and a malloc'd buffer (free it)
 * of width * height * 4 bytes, or 0 and a one-line reason. */
int port_fx_skin_encode_png(const void* bytes, size_t size, uint8_t** gx, size_t* gx_size, int* width, int* height, char* err, size_t err_size);

/* The same from RGBA rows (for tools and the self test). `gx` must hold width * height * 4 bytes. */
void port_fx_skin_encode_rgba8(const uint8_t* rgba, int width, int height, uint8_t* gx);

/* ---- installing (main thread; port_mods_data.c) ----------------------------------------------------------------------------- */

/* Removes every skin and every monster's skin. Pictures of the old set stay allocated (the GPU side may still hold a texture made
 * from them this frame); an identical picture of the next set reuses its buffer. */
void port_fx_skins_reset(void);

/* The skin named `name`, defined if it is new (an empty skin changes nothing). -1 when all PORT_FX_SKIN_MAX are used. */
int port_fx_skin_define(const char* name, const char* mod);
int port_fx_skin_find(const char* name);
const char* port_fx_skin_name(int skin);
int port_fx_skin_count(void);

void port_fx_skin_set_texture(int skin, int index, const uint8_t* gx, size_t gx_size, int width, int height);
void port_fx_skin_set_tint(int skin, int r, int g, int b, int a);
void port_fx_skin_set_hue(int skin, double degrees);
void port_fx_skin_set_flag(int skin, int attr, int on); /* PORT_SKIN_ATTR_TINT_SCREEN, _TINT_MODELS, _BASIC, _SPECIAL */

/* Monster `id` (0..0xFE) uses skin `skin` for its attack effects (-1: none). */
void port_fx_skin_assign(int id, int skin);
int port_fx_skin_of_monster(int id);

/* One line per skin and per monster that uses one, for the log. */
void port_fx_skins_log(void);

/* ---- while the game runs (effect_module_host.c, the effect prelude, gxstate_host.c) ------------------------------------------ */

/* An effect of module (kind, id) starts in slot `slot` (0..3): finds the battle monster that started it and its skin. Returns the
 * skin, -1 for none. `monster` gets the monster id (or -1) and `foreign` 1 when the module runs on a model it was not made for (a
 * module a mod chose, a new monster). */
int port_fx_skin_effect_start(int slot, int kind, int id, int* monster, int* foreign);
void port_fx_skin_slot_clear(int slot);
int port_fx_skin_slot(int slot);

/* Around every call of a slot's module (start and tick): the slot's skin is current in between. Calls nest only to depth one. */
void port_fx_skin_enter(int slot);
void port_fx_skin_leave(void);
int port_fx_skin_current(void);      /* the current skin, -1 */
int port_fx_skin_current_slot(void); /* the slot whose module is running, -1 outside a module call */

/* The effect prelude's texture lookup: the skin's picture for (kind 4, sub 0, index) when the current skin replaces it, else `orig`.
 * `orig` (the game's descriptor) gives the wrap and filter modes. */
const void* port_fx_skin_texture(int kind, int sub, int index, const void* orig);

/* gxstate_host.c: is a tint active now, and tint a prim (a copy in the prim buffer, or a copy about to be drawn). */
int port_fx_skin_tint_active(void);
void port_fx_skin_tint_prim(void* prim);
/* Tints one colour (r, g, b, a bytes) with the current skin; nothing outside a skin. */
void port_fx_skin_tint_rgba(uint8_t* rgba);
/* The same for the colour of a copy of a monster's model (a target's afterimage, battle_model_afterimage): nothing when the skin has tint_models = false. */
void port_fx_skin_tint_model_rgba(uint8_t* rgba);

/* What a prim draws, for the tint switches: 0 = its own colours and textures, 1 = a copy of the screen (tint_screen), 2 = a copy of a
 * monster's model (tint_models). See port_fx_skin.c. */
int port_fx_skin_prim_copy_kind(const void* prim);

/* Counters for the self test and the trace: prims tinted, textures replaced, attachment points a module asked for and did not get. */
void port_fx_skin_stats(unsigned* prims, unsigned* textures, unsigned* missing_points);
void port_fx_skin_stats_reset(void);

/* The effect prelude's notes on what a module asks of the models (port/docs/effects.md "What a module asks of the models"):
 * attachment point `index` was given joint `joint` (battle_model_set_attach_joint / model_set_attach_joint), and attachment point `index` was asked for and
 * found or not (battle_model_attach_pos). Logged once per module and point when the running effect is foreign, or with PORT_TRACE_EFFECTS. */
void port_fx_note_joint(int index, int joint, int ok);
void port_fx_note_point(int index, int ok);
const char* port_fx_current_module(void);

#ifdef __cplusplus
}
#endif

#endif
