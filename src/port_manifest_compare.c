/*
 * The versus manifest, second half: comparing two manifests in words a player understands, and the "Copy details" text. See
 * port_manifest.h. Pure apart from the table titles (port_doldata_info).
 */
#include "port_manifest.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_dol_data.h"

const char* port_manifest_area_name(PortManifestArea area)
{
    switch (area) {
    case PORT_MANIFEST_AREA_FORMAT: return "Release";
    case PORT_MANIFEST_AREA_PROGRAM: return "Program";
    case PORT_MANIFEST_AREA_PLATFORM: return "System";
    case PORT_MANIFEST_AREA_DISC: return "Disc";
    case PORT_MANIFEST_AREA_MODS: return "Mods";
    case PORT_MANIFEST_AREA_SETTINGS: return "Settings";
    }
    return "?";
}

static int ieq(const char* a, const char* b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;

        if (x != y) {
            return 0;
        }
    }
    return *a == *b;
}

static void say(PortManifestDiff* d, PortManifestArea area, const char* fmt, ...)
{
    va_list ap;
    PortManifestDiffLine* l;

    d->same = 0;
    if (d->n >= PORT_MANIFEST_MAX_DIFFS) {
        d->more++;
        return;
    }
    l = &d->line[d->n++];
    l->area = area;
    va_start(ap, fmt);
    vsnprintf(l->text, sizeof(l->text), fmt, ap);
    va_end(ap);
    if (l->text[0] >= 'a' && l->text[0] <= 'z') {
        l->text[0] = (char)(l->text[0] - 32); /* "the other player's mod ..." starts a sentence */
    }
}

static const char* platform_title(const char* p)
{
    return strcmp(p, "windows") == 0 ? "Windows" : strcmp(p, "linux") == 0 ? "Linux" : strcmp(p, "macos") == 0 ? "macOS" : p;
}

static const char* table_title(const char* name)
{
    int i;

    for (i = 0; i < PDT_COUNT; i++) {
        const PortDolTableInfo* info = port_doldata_info(i);

        if (info != NULL && info->name != NULL && strcmp(info->name, name) == 0) {
            return info->title;
        }
    }
    return name;
}

static int find_mod(const PortManifest* m, const char* name)
{
    int i;

    for (i = 0; i < m->n_mods; i++) {
        if (ieq(m->mod[i].name, name)) {
            return i;
        }
    }
    return -1;
}

static const char* version_text(const char* v)
{
    return v[0] != '\0' ? v : "(no version)";
}

/* One mod on both sides with different digests: lines that name the files, when both lists are known. */
static void compare_files(PortManifestDiff* d, const PortManifestMod* a, const PortManifestMod* b, const char* other)
{
    const int max_shown = 6;
    int i = 0, j = 0, shown = 0, hidden = 0;

    if (a->file == NULL || b->file == NULL) {
        return;
    }
    while (i < a->files || j < b->files) {
        int c = i >= a->files ? 1 : j >= b->files ? -1 : strcmp(a->file[i].rel, b->file[j].rel);
        char text[400];

        text[0] = '\0';
        if (c < 0) {
            snprintf(text, sizeof(text), "Mod \"%s\": %s is only on your side.", a->title, a->file[i].rel);
            i++;
        } else if (c > 0) {
            snprintf(text, sizeof(text), "Mod \"%s\": %s is only on %s's side.", a->title, b->file[j].rel, other);
            j++;
        } else {
            if (strcmp(a->file[i].sha256, b->file[j].sha256) != 0 || a->file[i].size != b->file[j].size) {
                snprintf(text, sizeof(text), "Mod \"%s\": %s differs (%llu bytes on your side, %llu on %s's).", a->title, a->file[i].rel,
                         (unsigned long long)a->file[i].size, (unsigned long long)b->file[j].size, other);
            }
            i++;
            j++;
        }
        if (text[0] != '\0') {
            if (shown < max_shown) {
                say(d, PORT_MANIFEST_AREA_MODS, "%s", text);
                shown++;
            } else {
                hidden++;
            }
        }
    }
    if (hidden > 0) {
        say(d, PORT_MANIFEST_AREA_MODS, "Mod \"%s\": %d more file(s) differ (Copy details lists every file).", a->title, hidden);
    }
}

/* The mods of `m` that `other` has too, in m's order, as "A", "B". */
static void order_text(const PortManifest* m, const PortManifest* other, char* out, size_t size)
{
    size_t n = 0;
    int i, first = 1;

    out[0] = '\0';
    for (i = 0; i < m->n_mods && n + 1 < size; i++) {
        if (find_mod(other, m->mod[i].name) >= 0) {
            n += (size_t)snprintf(out + n, size - n, "%s\"%s\"", first ? "" : ", ", m->mod[i].title);
            first = 0;
        }
    }
}

/* The mods both sides have: in the same relative order? */
static int same_order(const PortManifest* a, const PortManifest* b)
{
    int i, j = 0;

    for (i = 0; i < a->n_mods; i++) {
        int k = find_mod(b, a->mod[i].name);

        if (k < 0) {
            continue;
        }
        while (j < b->n_mods && find_mod(a, b->mod[j].name) < 0) {
            j++;
        }
        if (k != j) {
            return 0;
        }
        j++;
    }
    return 1;
}

static const PortManifestSetting* find_setting(const PortManifest* m, const char* key)
{
    int i;

    for (i = 0; i < m->n_settings; i++) {
        if (strcmp(m->setting[i].key, key) == 0) {
            return &m->setting[i];
        }
    }
    return NULL;
}

static void compare_settings(PortManifestDiff* out, const PortManifest* mine, const PortManifest* theirs, const char* other)
{
    const PortManifestSetting* cm = find_setting(mine, "cheats");
    const PortManifestSetting* ct = find_setting(theirs, "cheats");
    int i;

    /* cheats: only "on" matters ("off" and "off (locked)" are the same game) */
    {
        int mine_on = cm != NULL && strncmp(cm->value, "on", 2) == 0;
        int theirs_on = ct != NULL && strncmp(ct->value, "on", 2) == 0;

        if (mine_on || theirs_on) {
            say(out, PORT_MANIFEST_AREA_SETTINGS, "Cheats are on on %s: both players need them off.",
                mine_on && theirs_on ? "both sides" : mine_on ? "your side" : "the other side");
        }
    }
    for (i = 0; i < mine->n_settings; i++) {
        const PortManifestSetting* s = &mine->setting[i];
        const PortManifestSetting* t = find_setting(theirs, s->key);

        if (strcmp(s->key, "cheats") == 0) {
            continue;
        }
        if (t == NULL) {
            say(out, PORT_MANIFEST_AREA_SETTINGS, "%s: %s on your side, not set on %s's.", s->label, s->value, other);
        } else if (strcmp(s->value, t->value) != 0) {
            if (strcmp(s->key, "effects.mode") == 0) {
                say(out, PORT_MANIFEST_AREA_SETTINGS, "Battle effects: %s, %s %s (Settings > Enhancements > Battle effects).",
                    strcmp(s->value, "stub") == 0 ? "yours are turned off (stub)" : "you run the effect modules (c)", other,
                    strcmp(t->value, "stub") == 0 ? "has them turned off (stub)" : "runs the effect modules (c)");
            } else {
                say(out, PORT_MANIFEST_AREA_SETTINGS, "%s: yours is %s, %s's is %s.", s->label, s->value, other, t->value);
            }
        }
    }
    for (i = 0; i < theirs->n_settings; i++) {
        const PortManifestSetting* t = &theirs->setting[i];

        if (strcmp(t->key, "cheats") != 0 && find_setting(mine, t->key) == NULL) {
            say(out, PORT_MANIFEST_AREA_SETTINGS, "%s: %s on %s's side, not set on yours.", t->label, t->value, other);
        }
    }
}

void port_manifest_compare(const PortManifest* mine, const PortManifest* theirs, const char* other_name, PortManifestDiff* out)
{
    const char* other = other_name != NULL && other_name[0] != '\0' ? other_name : "the other player";
    int i, j;

    memset(out, 0, sizeof(*out));
    out->same = 1;

    /* another release: nothing else is comparable */
    if (mine->format != theirs->format) {
        say(out, PORT_MANIFEST_AREA_FORMAT,
            "The two games are different releases (game check format %d on your side, %d on %s's). Both players need the same release.",
            mine->format, theirs->format, other);
        return;
    }
    if (strcmp(mine->program_version, theirs->program_version) != 0) {
        say(out, PORT_MANIFEST_AREA_PROGRAM, "Different releases: you run %s, %s runs %s. Both players need the same release.",
            mine->program_version, other, theirs->program_version);
    } else if (mine->program_sha256[0] == '\0' || theirs->program_sha256[0] == '\0') {
        say(out, PORT_MANIFEST_AREA_PROGRAM, "The program could not be identified on %s side.", mine->program_sha256[0] == '\0' ? "your" : "the other");
    } else if (strcmp(mine->program_sha256, theirs->program_sha256) != 0) {
        say(out, PORT_MANIFEST_AREA_PROGRAM,
            "The same release (%s) but a different build of the program (yours %.12s, %s's %.12s). Both players need the same download.",
            mine->program_version, mine->program_sha256, other, theirs->program_sha256);
    }
    if (strcmp(mine->platform, theirs->platform) != 0) {
        say(out, PORT_MANIFEST_AREA_PLATFORM, "You play on %s, %s on %s: games between different systems are not supported yet.",
            platform_title(mine->platform), other, platform_title(theirs->platform));
    }

    /* the disc, then the tables that name the difference */
    if (mine->disc_sha256[0] == '\0' || theirs->disc_sha256[0] == '\0') {
        say(out, PORT_MANIFEST_AREA_DISC, "The disc image could not be checked on %s side.", mine->disc_sha256[0] == '\0' ? "your" : "the other");
    } else if (strcmp(mine->disc_sha256, theirs->disc_sha256) != 0 || mine->disc_size != theirs->disc_size) {
        if (mine->disc_retail && !theirs->disc_retail) {
            say(out, PORT_MANIFEST_AREA_DISC, "Different disc images: yours is the retail disc image (USA, redump.org), %s's is another image (SHA-256 %.12s).",
                other, theirs->disc_sha256);
        } else if (!mine->disc_retail && theirs->disc_retail) {
            say(out, PORT_MANIFEST_AREA_DISC, "Different disc images: yours is another image (SHA-256 %.12s), %s's is the retail disc image (USA, redump.org).",
                mine->disc_sha256, other);
        } else {
            say(out, PORT_MANIFEST_AREA_DISC, "Different disc images: neither is the retail disc image, and they are not the same (yours %.12s, %s's %.12s).",
                mine->disc_sha256, other, theirs->disc_sha256);
        }
    }
    for (i = 0; i < mine->n_tables; i++) {
        for (j = 0; j < theirs->n_tables; j++) {
            if (strcmp(mine->table[i].name, theirs->table[j].name) == 0) {
                break;
            }
        }
        if (j < theirs->n_tables && strcmp(mine->table[i].sha256, theirs->table[j].sha256) != 0) {
            say(out, PORT_MANIFEST_AREA_DISC, "The disc's %s table differs (%s on your side, %s on %s's).", table_title(mine->table[i].name),
                mine->table[i].changed ? "edited" : "retail", theirs->table[j].changed ? "edited" : "retail", other);
        }
    }

    /* mods, matched by folder name */
    for (i = 0; i < mine->n_mods; i++) {
        const PortManifestMod* a = &mine->mod[i];
        int k = find_mod(theirs, a->name);

        if (k < 0) {
            say(out, PORT_MANIFEST_AREA_MODS, "Mod \"%s\" is enabled only on your side%s.", a->title,
                theirs->mods_on ? "" : " (mods are off on the other side)");
        } else if (strcmp(a->version, theirs->mod[k].version) != 0) {
            say(out, PORT_MANIFEST_AREA_MODS, "%s's mod \"%s\" is version %s, yours is %s.", other, a->title, version_text(theirs->mod[k].version),
                version_text(a->version));
        } else if (strcmp(a->sha256, theirs->mod[k].sha256) != 0) {
            say(out, PORT_MANIFEST_AREA_MODS, "Mod \"%s\" (%s on both sides) has different files (%d file(s) on your side, %d on %s's).", a->title,
                a->version[0] != '\0' ? a->version : "no version", a->files, theirs->mod[k].files, other);
            compare_files(out, a, &theirs->mod[k], other);
        }
    }
    for (i = 0; i < theirs->n_mods; i++) {
        if (find_mod(mine, theirs->mod[i].name) < 0) {
            say(out, PORT_MANIFEST_AREA_MODS, "Mod \"%s\" is enabled only on %s's side%s.", theirs->mod[i].title, other,
                mine->mods_on ? "" : " (mods are off on yours: Settings > Mods)");
        }
    }
    if (!same_order(mine, theirs)) {
        char a[600], b[600];

        order_text(mine, theirs, a, sizeof(a));
        order_text(theirs, mine, b, sizeof(b));
        say(out, PORT_MANIFEST_AREA_MODS, "The mods are in a different load order: yours %s; %s's %s (Settings > Mods).", a, other, b);
    }

    compare_settings(out, mine, theirs, other);
}

/* ---- the "Copy details" text ----------------------------------------------------------------------------------------------- */

typedef struct Text {
    char* p;
    size_t n, cap;
    int fail;
} Text;

static void put(Text* o, const char* s)
{
    size_t len = strlen(s);

    if (o->fail) {
        return;
    }
    if (o->n + len + 1 > o->cap) {
        size_t cap = (o->cap > 0 ? o->cap * 2 : 4096) + len;
        char* p = (char*)realloc(o->p, cap);

        if (p == NULL) {
            o->fail = 1;
            return;
        }
        o->p = p;
        o->cap = cap;
    }
    memcpy(o->p + o->n, s, len + 1);
    o->n += len;
}

char* port_manifest_report(const PortManifest* mine, const PortManifest* theirs, const PortManifestDiff* diff)
{
    Text o = { 0 };
    char* a = port_manifest_serialize(mine, 1, NULL);
    char* b = theirs != NULL ? port_manifest_serialize(theirs, 1, NULL) : NULL;
    char line[600];
    int i;

    put(&o, "Yu-Gi-Oh! The Falsebound Kingdom: online versus game check\n");
    if (diff != NULL) {
        put(&o, diff->same ? "The two games are the same.\n" : "The two games are not the same:\n");
        for (i = 0; i < diff->n; i++) {
            snprintf(line, sizeof(line), "  %s: %s\n", port_manifest_area_name(diff->line[i].area), diff->line[i].text);
            put(&o, line);
        }
        if (diff->more > 0) {
            snprintf(line, sizeof(line), "  (%d more)\n", diff->more);
            put(&o, line);
        }
    }
    put(&o, "\n--- this game ---\n");
    put(&o, a != NULL ? a : "(out of memory)\n");
    if (theirs != NULL) {
        put(&o, "\n--- the other game ---\n");
        put(&o, b != NULL ? b : "(out of memory)\n");
    }
    free(a);
    free(b);
    if (o.fail) {
        free(o.p);
        return NULL;
    }
    return o.p;
}
