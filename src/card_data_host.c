/*
 * Host version of src/game/card_data.c: the accessors of the static tables, with the arena table (ArenaDef[20],
 * lbl_8015B230) and the stage table (StageDef, lbl_80167170) redirected to the host-layout copies that
 * static_tables.c builds (port_static_tables_init, called before game_init). The decomp file is compiled as part of
 * this unit (included, not copied; the same idea as model_host.c and asset_host.c) and is not edited; the
 * two names are redirected before its header declares them, so fn_800A5900 and fn_800A592C return pointers into the
 * converted arrays. Everything else in the file reads the other tables, which are typed C data with the host's own
 * layout, and is unchanged.
 */
#define lbl_8015B230 port_arena_words
#define lbl_80167170 port_stage_words
#include "../../src/game/card_data.c"
#undef lbl_8015B230
#undef lbl_80167170
