/*
 * The text bank of the game with text overrides (port/src/text_host.c; data mods, port/docs/mods.md "Stage 2").
 *
 * The game's messages are runs of 16-bit glyph codes in two tables of main.dol (text_msg_index: where each message starts,
 * text_bank: the codes), read from the disc image at start (port_dol_data.h). text_host.c builds src/game/text.c with both names
 * redirected to writable copies of those tables, so the game's own message decoder (text_get_message, and the reference nodes inside messages) reads the copies.
 * Overriding message N appends a new run of glyph codes to the copy of the blob and points entry N at it; nothing else moves,
 * so every reader (menus, battle texts, messages that quote another message) sees the new text.
 *
 * A text is plain ASCII (letters, digits, punctuation, space) and "\n" for a line break; the glyph codes are made by the game's
 * own printf-to-glyph converter (text_format_codes), so a text looks like the game's own ASCII text. Anything else is refused at
 * scan time. A message can also be given as raw glyph codes (an array), for characters the converter does not produce.
 */
#ifndef PORT_TEXT_H
#define PORT_TEXT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Copies the DOL's bank into the writable tables on the first call. Call before the game reads a message. */
void port_text_init(void);

/* Messages in the game's bank (4791). Message ids 0..3 are control messages (line break, space, base glyphs) and cannot be overridden. */
int port_text_message_count(void);

/* Back to the DOL's bank. */
void port_text_reset(void);

/* Messages past the retail bank (up to port_text_total_count() - 1): the new missions' titles, the new stages' base texts, the mods' own
 * lines (0x4000..0x7FFF), and from PORT_MSG_NEWMON_FIRST the eight texts of each new monster id (mods stage 3, port_monsters.c:
 * PORT_MSG_NEWMON_FIRST + 8 * (id - 0xBB) + which; port/docs/monster-limit.md 5.4). port_text_alias points one of them at the glyph run of
 * message `src` (a donor's text); port_text_set_ex replaces it. */
#define PORT_MSG_NEWMON_FIRST 0x10000
int port_text_total_count(void);
int port_text_alias(int msg, int src);

/* Is `utf8` a text the converter can make (ASCII 0x20..0x7E and '\n', at most 250 characters)? 0 and a reason otherwise. */
int port_text_check(const char* utf8, char* why, size_t why_size);

/* Replaces message `msg` (4 <= msg < count) with `utf8` (when not NULL) or with `n_codes` raw glyph codes. Returns 0 when it does not fit
 * (the blob's spare room is used up, or the text is refused). */
int port_text_set(int msg, const char* utf8, const uint16_t* codes, int n_codes);

/* The same with the glyph set to use for a text: wide = 0 the game's half-width ASCII glyphs (what names and dialogue use), wide = 1 the full-width
 * ASCII glyphs (24 pixels a letter, used by 39 messages of the retail bank, mostly headings). */
int port_text_set_ex(int msg, const char* utf8, const uint16_t* codes, int n_codes, int wide);
/* Message `dst` shows message `src`'s text (the index entry copied; a later set of `dst` replaces it). 0 for an id out of range. */
int port_text_copy(int dst, int src);

/* Message `msg` as text, glyphs that are not ASCII written as \u{NNNN} (the glyph code in hex). Returns the number of characters (or
 * -1 for a bad id); `plain` (when not NULL) is set to 1 when every glyph was plain ASCII. For tools and the self test. */
int port_text_decode(int msg, char* out, size_t out_size, int* plain);

/* Writes the bank in the mod format: `[text]` has `id = "text"` for the messages that the converter reproduces exactly with the half-width glyphs and
 * `id = [glyph codes]` (with the decoded text as a comment) for the few it does not; `[text.wide]` has the messages that are all full-width glyphs.
 * Loading the output as a mod changes no message. Returns the number of messages written. */
int port_text_dump(FILE* f);

/* The glyph codes the game would draw for message `msg`, as text_get_message expands them. Returns the count. */
int port_text_codes(int msg, uint16_t* out, int max);

#ifdef __cplusplus
}
#endif

#endif
