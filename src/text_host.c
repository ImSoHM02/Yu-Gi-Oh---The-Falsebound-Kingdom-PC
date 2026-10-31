/*
 * Host version of the text layer (src/game/text.c) with a text bank that mods can override (port_text.h).
 *
 * The decomp file is compiled as part of this unit (included below, not copied; the same idea as dvd_host.c and asset_host.c),
 * with its two bank tables redirected to writable copies:
 *
 *   text_msg_index (u32 message starts, in u16 units)  ->  port_msg_index
 *   text_bank (u16 glyph codes of all messages)   ->  port_msg_blob   (the DOL's blob plus override texts; grows on demand)
 *
 * The DOL's own tables (read from the disc image's main.dol at start: port_dol_data.h) stay untouched and are the source of every reset. Overriding message N appends the new run of glyph codes to the blob and points port_msg_index[N] at it. The
 * game's decoder and the reference nodes inside other messages read the copies, so nothing else has to change.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/types.h>
#include <game/card.h>
#include <game/text.h>

#include "port_dol_data.h"
#include "port_missions.h"
#include "port_stages.h"
#include "port_text.h"

/* The DOL's bank: the bank of the disc image's main.dol (port_dol_data.h; any layout the editor wrote, the message starts say where each
 * message is). The program has no copy of its own. Sizes come from config/GYFEA4/symbols.txt: 0x4ADC bytes of u32, 0x57940 bytes of u16. */
static const u32* rom_index;
static const u16* rom_blob;

#define PORT_MSG_COUNT (0x4ADC / 4)
/* Messages after the retail bank: PORT_MSG_EXTRA reserved ids (until 2026-10-31 the texts of the 68 new monster ids of 8-bit ids; kept so
 * the numbers below stay), the titles of new missions (port_missions.h), the base texts of new stages (port_stages.h); 0x4000..0x7FFF are
 * free for a mod's own lines ([text]). The index covers every 16-bit id, so an id a script names that no text has reads as the space
 * message instead of past the table (text_get_message does not check its id). From PORT_MSG_NEWMON_FIRST (0x10000) the eight texts of
 * each new monster id (port_monsters.c, port/docs/monster-limit.md 5.4): message ids of monsters are `int` on every path the game takes. */
#define PORT_MSG_EXTRA (68 * 8)
#define PORT_MSG_TOTAL (PORT_MSG_NEWMON_FIRST + 8 * (MONSTER_CAP - MONSTER_COUNT))
_Static_assert(PORT_MSG_MISSION_TITLE_FIRST == PORT_MSG_COUNT + PORT_MSG_EXTRA, "the new missions' titles follow the new monsters' texts");
_Static_assert(PORT_MSG_STAGE_BASE_FIRST == PORT_MSG_MISSION_TITLE_FIRST + PORT_MSG_MISSION_TITLE_COUNT, "the new stages' base texts follow the titles");
_Static_assert(PORT_MSG_STAGE_BASE_FIRST + PORT_MSG_STAGE_BASE_COUNT <= PORT_MSG_MOD_FIRST, "the base texts lie below the mods' own ids");
#define PORT_BLOB_COUNT (0x57940 / 2)
#define PORT_BLOB_EXTRA 0x80000 /* spare u16 for override texts at the start (1 MB); the blob grows past it when needed */

u32 port_msg_index[PORT_MSG_TOTAL];
/* The blob: one contiguous block (the index holds offsets into it). It grows by doubling; an outgrown block is kept, never freed, because
 * the game may still hold a pointer into a message it is drawing (text_get_message returns one). */
static u16* g_blob;
static size_t g_blob_cap;
u16 (*port_msg_blob_p)[];
#define port_msg_blob (*port_msg_blob_p)
static int g_blob_used = PORT_BLOB_COUNT;
static int g_ready;

/* Room for `n` more glyph codes; 0 when memory runs out. */
static int blob_reserve(size_t n)
{
    size_t cap;
    u16* p;

    if (g_blob != NULL && (size_t)g_blob_used + n <= g_blob_cap) {
        return 1;
    }
    cap = g_blob_cap != 0 ? g_blob_cap : (size_t)PORT_BLOB_COUNT + PORT_BLOB_EXTRA;
    while ((size_t)g_blob_used + n > cap) {
        cap *= 2;
    }
    p = (u16*)calloc(cap, sizeof(u16));
    if (p == NULL) {
        return 0;
    }
    if (g_blob != NULL) {
        memcpy(p, g_blob, (size_t)g_blob_used * sizeof(u16)); /* the old block stays allocated (see above) */
    }
    g_blob = p;
    g_blob_cap = cap;
    port_msg_blob_p = (u16 (*)[])g_blob;
    return 1;
}

/* text.c declares the index `extern const u32 text_msg_index[]` (the matched form); reach the writable copy through a
 * pointer to a const array so that declaration stays compatible. */
const u32 (*port_msg_index_ro)[] = (const u32 (*)[])port_msg_index;
#define text_msg_index (*port_msg_index_ro)
#define text_bank (*port_msg_blob_p)
#include "../../src/game/text.c"
#undef text_msg_index
#undef text_bank

static int text_to_codes(const char* s, uint16_t* out, int max, int style);

/* The neutral names of the bases of new stages (port_stages.h): "Base 1" ... "Base 8" for every stage 23-28 until a mod's
 * base.<n>.name replaces them; the descriptions stay the space message. One run of glyph codes per node, shared by the stages. */
static void default_base_names(void)
{
    int node, st;

    for (node = 0; node < 8; node++) {
        uint16_t codes[16];
        char name[16];
        int n, i;

        snprintf(name, sizeof(name), "Base %d", node + 1);
        n = text_to_codes(name, codes, 16, 0);
        if (n <= 0 || !blob_reserve((size_t)n)) {
            return;
        }
        for (i = 0; i < n; i++) {
            port_msg_blob[g_blob_used + i] = (u16)((codes[i] & 0x3FFF) | (i == n - 1 ? 0x8000 : 0));
        }
        for (st = PORT_STAGE_NEW_FIRST; st <= PORT_STAGE_NEW_LAST; st++) {
            port_msg_index[port_stage_base_msg_id(st, node, 0)] = (u32)g_blob_used;
        }
        g_blob_used += n;
    }
}

void port_text_reset(void)
{
    int i;

    port_doldata_init();
    if (!port_doldata_text(&rom_index, &rom_blob)) {
        /* the disc's main.dol was not read (the start check refuses to run the game then): an empty bank */
        memset(port_msg_index, 0, sizeof(port_msg_index));
        g_blob_used = 0;
        blob_reserve(PORT_BLOB_COUNT);
        memset(g_blob, 0, g_blob_cap * sizeof(u16));
        port_msg_blob[0] = 0x8000;
        g_blob_used = PORT_BLOB_COUNT;
        return;
    }
    memcpy(port_msg_index, rom_index, (size_t)PORT_MSG_COUNT * sizeof(u32));
    for (i = PORT_MSG_COUNT; i < PORT_MSG_TOTAL; i++) {
        port_msg_index[i] = rom_index[1]; /* an unused new-monster text reads as the space message until a monster is defined */
    }
    g_blob_used = 0;
    blob_reserve(PORT_BLOB_COUNT); /* the block of the last run is reused: a reset keeps its size */
    memcpy(port_msg_blob, rom_blob, (size_t)PORT_BLOB_COUNT * sizeof(u16));
    g_blob_used = PORT_BLOB_COUNT;
    default_base_names();
}

int port_text_alias(int msg, int src)
{
    port_text_init();
    if (msg < PORT_MSG_COUNT || msg >= PORT_MSG_TOTAL || src < 0 || src >= PORT_MSG_TOTAL) {
        return 0;
    }
    port_msg_index[msg] = port_msg_index[src];
    return 1;
}

int port_text_total_count(void)
{
    return PORT_MSG_TOTAL;
}

void port_text_init(void)
{
    if (g_ready) {
        return;
    }
    port_text_reset();
    g_ready = 1;
}

int port_text_message_count(void)
{
    return PORT_MSG_COUNT;
}

int port_text_check(const char* s, char* why, size_t why_size)
{
    size_t i, n = strlen(s);

    if (n == 0) {
        snprintf(why, why_size, "the text is empty");
        return 0;
    }
    if (n > 250) {
        snprintf(why, why_size, "the text is %zu characters long (250 at most)", n);
        return 0;
    }
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];

        if (c == '\n' || (c >= 0x20 && c <= 0x7E)) {
            continue;
        }
        if (c >= 0x80) {
            snprintf(why, why_size, "the text has a character outside ASCII (byte 0x%02X at position %zu); the game's font table is reached with plain "
                                    "ASCII and \\n here, or with an array of glyph codes",
                     c, i + 1);
        } else {
            snprintf(why, why_size, "the text has a control character (0x%02X at position %zu); use \\n for a line break", c, i + 1);
        }
        return 0;
    }
    return 1;
}

/* ASCII text to glyph codes, with the game's own converter; '\n' becomes the newline glyph. */
static int text_to_codes(const char* s, uint16_t* out, int max, int style)
{
    u16 nl = (u16)(port_msg_blob[port_msg_index[0]] & 0x1FFF); /* TextState.newline_code */
    int n = 0;
    const char* line = s;

    for (;;) {
        const char* e = strchr(line, '\n');
        size_t len = e != NULL ? (size_t)(e - line) : strlen(line);
        char seg[260];

        if (len > 255) {
            len = 255;
        }
        memcpy(seg, line, len);
        seg[len] = '\0';
        if (len > 0 && n < max) {
            n += text_format_codes(max - n, out + n, style, "%s", seg);
        }
        if (e == NULL) {
            break;
        }
        if (n < max) {
            out[n++] = nl;
        }
        line = e + 1;
    }
    return n;
}

int port_text_set(int msg, const char* utf8, const uint16_t* codes, int n_codes)
{
    return port_text_set_ex(msg, utf8, codes, n_codes, 0);
}

int port_text_copy(int dst, int src)
{
    port_text_init();
    if (dst < 4 || dst >= PORT_MSG_TOTAL || src < 0 || src >= PORT_MSG_TOTAL) {
        return 0;
    }
    port_msg_index[dst] = port_msg_index[src];
    return 1;
}

int port_text_set_ex(int msg, const char* utf8, const uint16_t* codes, int n_codes, int wide)
{
    uint16_t tmp[300];
    int n, i;

    port_text_init();
    if (msg < 4 || msg >= PORT_MSG_TOTAL) {
        return 0;
    }
    if (utf8 != NULL) {
        char why[8];

        if (!port_text_check(utf8, why, sizeof(why))) {
            return 0;
        }
        n = text_to_codes(utf8, tmp, 256, wide != 0);
        codes = tmp;
    } else {
        n = n_codes;
    }
    if (n <= 0 || n > 256 || codes == NULL) {
        return 0;
    }
    if (!blob_reserve((size_t)n)) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        port_msg_blob[g_blob_used + i] = (u16)((codes[i] & 0x3FFF) | (i == n - 1 ? 0x8000 : 0));
    }
    port_msg_index[msg] = (u32)g_blob_used;
    g_blob_used += n;
    return 1;
}

int port_text_codes(int msg, uint16_t* out, int max)
{
    if (msg < 0 || msg >= PORT_MSG_TOTAL) {
        return 0;
    }
    return text_get_message(max, out, msg);
}

int port_text_decode(int msg, char* out, size_t out_size, int* plain)
{
    u16 codes[300];
    int n, i;
    size_t len = 0;
    int base_a = (port_msg_blob[port_msg_index[2]] & 0x1FFF);
    int base_b = (port_msg_blob[port_msg_index[3]] & 0x1FFF);
    int nl = (port_msg_blob[port_msg_index[0]] & 0x1FFF);
    int all_plain = 1;

    if (msg < 0 || msg >= PORT_MSG_TOTAL) {
        return -1;
    }
    n = text_get_message(299, codes, msg);
    for (i = 0; i < n && len + 12 < out_size; i++) {
        int g = codes[i] & 0x3FFF;
        int c = g & 0x1FFF;

        if (c == nl) {
            out[len++] = '\n';
        } else if ((g & 0x2000) && c >= base_a && c - base_a < 95) {
            out[len++] = (char)(0x20 + (c - base_a));
        } else if (!(g & 0x2000) && c >= base_b && c - base_b < 95) {
            out[len++] = (char)(0x20 + (c - base_b));
        } else {
            len += (size_t)snprintf(out + len, out_size - len, "{g%04X}", g);
            all_plain = 0;
        }
    }
    out[len] = '\0';
    if (plain != NULL) {
        *plain = all_plain;
    }
    return (int)len;
}

/* Does `text` (as plain ASCII) convert to exactly the glyph codes `orig[0..n)` with the given glyph set? */
static int reproduces(const char* text, const uint16_t* orig, int n, int style)
{
    uint16_t codes[400];
    int m = text_to_codes(text, codes, 399, style);

    return m == n && memcmp(codes, orig, (size_t)n * sizeof(uint16_t)) == 0;
}

static void put_ascii(FILE* f, const char* text)
{
    const char* p;

    fputc('"', f);
    for (p = text; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', f);
            fputc(*p, f);
        } else if (*p == '\n') {
            fputs("\\n", f);
        } else {
            fputc(*p, f);
        }
    }
    fputc('"', f);
}

int port_text_dump(FILE* f)
{
    int msg, written = 0, pass, raw = 0, wide_n = 0;
    char text[2400];
    uint16_t orig[400];
    int plain;

    port_text_init();
    fputs("# Text bank of the game: message id = text. Half-width ASCII text is a string; a message the converter cannot reproduce exactly is given as\n"
          "# its glyph codes; messages made of full-width glyphs are in [text.wide].\n[text]\n", f);
    for (pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            fputs("\n[text.wide]\n", f);
        }
        for (msg = 4; msg < PORT_MSG_COUNT; msg++) {
            int n = text_get_message(399, orig, msg);

            if (n <= 0 || port_text_decode(msg, text, sizeof(text), &plain) < 0) {
                continue;
            }
            if (pass == 0) {
                if (plain && reproduces(text, orig, n, 0)) {
                    fprintf(f, "%d = ", msg);
                    put_ascii(f, text);
                    fputc('\n', f);
                } else if (plain && reproduces(text, orig, n, 1)) {
                    continue; /* in [text.wide] */
                } else {
                    int i;

                    fprintf(f, "# %d: %s\n%d = [", msg, plain ? "not reproduced exactly by the converter; the glyph codes" : "has glyphs outside ASCII", msg);
                    for (i = 0; i < n; i++) {
                        fprintf(f, "%s%u", i ? ", " : "", (unsigned)(orig[i] & 0x3FFF));
                    }
                    fputs("]\n", f);
                    raw++;
                }
                written++;
            } else if (plain && !reproduces(text, orig, n, 0) && reproduces(text, orig, n, 1)) {
                fprintf(f, "%d = ", msg);
                put_ascii(f, text);
                fputc('\n', f);
                wide_n++;
                written++;
            }
        }
    }
    fprintf(f, "\n# %d messages as glyph codes, %d full-width\n", raw, wide_n);
    return written;
}
