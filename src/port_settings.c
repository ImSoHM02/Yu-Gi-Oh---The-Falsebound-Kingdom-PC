/*
 * The port's central settings store. See port_settings.h and port/docs/display.md.
 */
#include "port_settings.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define MAX_SETTINGS 224 /* display, audio, menu and mouse settings plus the 40-odd key and pad bindings of the controls tab */
#define MAX_PENDING 192
#define STR_MAX 1024 /* a string setting: up to 1023 characters (mods.order lists every mod folder) */

typedef struct Value {
    int i;
    float f;
    char s[STR_MAX];
} Value;

typedef struct Entry {
    const PortSettingDef* def;
    Value cur;   /* what the game uses */
    Value saved; /* what the file gets (an environment or command-line override is not in it) */
    Value filev; /* what the file has now (as loaded or last saved): saved != filev means there is something to write */
    PortSettingSource source;
} Entry;

typedef struct Pending {
    char key[64];
    char text[STR_MAX];
} Pending;

static Entry g_entries[MAX_SETTINGS];
static int g_count;
static Pending g_pending[MAX_PENDING];
static int g_pending_count;
static unsigned g_generation = 1;
static char g_path[512];

/* ---- helpers --------------------------------------------------------------------------------------- */

static int enum_count(const PortSettingDef* d)
{
    int n = 0;

    while (d->names != NULL && d->names[n] != NULL) {
        n++;
    }
    return n;
}

static Entry* find_entry(const char* key)
{
    int i;

    for (i = 0; i < g_count; i++) {
        if (strcmp(g_entries[i].def->key, key) == 0) {
            return &g_entries[i];
        }
    }
    return NULL;
}

static Entry* need_entry(const char* key)
{
    Entry* e = find_entry(key);

    if (e == NULL) {
        static int warned;

        if (warned++ < 8) {
            fprintf(stderr, "[settings] unknown setting '%s'\n", key);
        }
    }
    return e;
}

static int clamp_int(const PortSettingDef* d, int v)
{
    int lo = d->min, hi = d->max;

    if (d->kind == PORT_SETTING_BOOL) {
        return v != 0;
    }
    if (d->kind == PORT_SETTING_ENUM) {
        lo = 0;
        hi = enum_count(d) - 1;
    }
    if (hi < lo) {
        return v; /* no range given */
    }
    return v < lo ? lo : (v > hi ? hi : v);
}

static float clamp_float(const PortSettingDef* d, float v)
{
    if (d->fmax < d->fmin || !isfinite(v)) {
        return isfinite(v) ? v : d->def_float;
    }
    return v < d->fmin ? d->fmin : (v > d->fmax ? d->fmax : v);
}

static void value_default(const PortSettingDef* d, Value* v)
{
    memset(v, 0, sizeof(*v));
    v->i = clamp_int(d, d->def_int);
    v->f = d->def_float;
    if (d->def_string != NULL) {
        snprintf(v->s, sizeof(v->s), "%s", d->def_string);
    }
}

static int value_equal(const PortSettingDef* d, const Value* a, const Value* b)
{
    switch (d->kind) {
    case PORT_SETTING_FLOAT:
        return a->f == b->f;
    case PORT_SETTING_STRING:
        return strcmp(a->s, b->s) == 0;
    default:
        return a->i == b->i;
    }
}

static void trim(char* s)
{
    char* p = s;
    size_t n;

    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
    n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[--n] = '\0';
    }
}

static int ieq(const char* a, const char* b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
    }
    return *a == *b;
}

/* Parses `text` for the kind of `d` into *out (clamped). Returns 1 on success. */
static int parse_value(const PortSettingDef* d, const char* text, Value* out, char* err, int errlen)
{
    char* end;

    *out = (Value){ 0 };
    switch (d->kind) {
    case PORT_SETTING_BOOL:
        if (ieq(text, "1") || ieq(text, "true") || ieq(text, "on") || ieq(text, "yes")) {
            out->i = 1;
        } else if (ieq(text, "0") || ieq(text, "false") || ieq(text, "off") || ieq(text, "no")) {
            out->i = 0;
        } else {
            snprintf(err, (size_t)errlen, "%s: '%s' is not a boolean (0/1, true/false, on/off)", d->key, text);
            return 0;
        }
        return 1;
    case PORT_SETTING_INT: {
        long v = strtol(text, &end, 0);

        if (end == text || *end != '\0') {
            snprintf(err, (size_t)errlen, "%s: '%s' is not a number", d->key, text);
            return 0;
        }
        out->i = clamp_int(d, (int)v);
        return 1;
    }
    case PORT_SETTING_FLOAT: {
        double v = strtod(text, &end);

        if (end == text || *end != '\0') {
            snprintf(err, (size_t)errlen, "%s: '%s' is not a number", d->key, text);
            return 0;
        }
        out->f = clamp_float(d, (float)v);
        return 1;
    }
    case PORT_SETTING_ENUM: {
        int n = enum_count(d), i;
        long v;

        for (i = 0; i < n; i++) {
            if (ieq(text, d->names[i])) {
                out->i = i;
                return 1;
            }
        }
        v = strtol(text, &end, 10);
        if (end != text && *end == '\0' && v >= 0 && v < n) {
            out->i = (int)v;
            return 1;
        }
        {
            char list[160] = "";

            for (i = 0; i < n; i++) {
                size_t len = strlen(list);

                snprintf(list + len, sizeof(list) - len, "%s%s", i ? ", " : "", d->names[i]);
            }
            snprintf(err, (size_t)errlen, "%s: '%s' is not one of: %s", d->key, text, list);
        }
        return 0;
    }
    case PORT_SETTING_STRING:
        snprintf(out->s, sizeof(out->s), "%s", text);
        return 1;
    }
    return 0;
}

static void format_value(const PortSettingDef* d, const Value* v, char* out, size_t n)
{
    switch (d->kind) {
    case PORT_SETTING_BOOL:
        snprintf(out, n, "%s", v->i ? "true" : "false");
        break;
    case PORT_SETTING_INT:
        snprintf(out, n, "%d", v->i);
        break;
    case PORT_SETTING_FLOAT:
        snprintf(out, n, "%g", (double)v->f);
        break;
    case PORT_SETTING_ENUM:
        snprintf(out, n, "%s", v->i >= 0 && v->i < enum_count(d) ? d->names[v->i] : "");
        break;
    case PORT_SETTING_STRING:
        snprintf(out, n, "%s", v->s);
        break;
    }
}

static void note_changed(void)
{
    g_generation++;
}

/* ---- registration ---------------------------------------------------------------------------------- */

void port_settings_define(const PortSettingDef* def)
{
    Entry* e;
    int i;

    if (find_entry(def->key) != NULL || g_count >= MAX_SETTINGS) {
        return;
    }
    e = &g_entries[g_count++];
    e->def = def;
    value_default(def, &e->cur);
    e->saved = e->cur;
    e->filev = e->cur;
    e->source = PORT_SETTING_FROM_DEFAULT;
    for (i = 0; i < g_pending_count; i++) {
        if (strcmp(g_pending[i].key, def->key) == 0) {
            char err[160];
            Value v;

            if (parse_value(def, g_pending[i].text, &v, err, sizeof(err))) {
                e->cur = v;
                e->saved = v;
                e->filev = v;
                e->source = PORT_SETTING_FROM_FILE;
            } else {
                fprintf(stderr, "[settings] %s: %s (using the default)\n", port_settings_path(), err);
            }
            g_pending[i] = g_pending[--g_pending_count];
            break;
        }
    }
    note_changed();
}

int port_settings_count(void)
{
    return g_count;
}

const PortSettingDef* port_settings_def_at(int index)
{
    return index >= 0 && index < g_count ? g_entries[index].def : NULL;
}

const PortSettingDef* port_settings_find(const char* key)
{
    Entry* e = find_entry(key);

    return e != NULL ? e->def : NULL;
}

/* ---- access ---------------------------------------------------------------------------------------- */

int port_settings_get_int(const char* key)
{
    Entry* e = need_entry(key);

    return e != NULL ? e->cur.i : 0;
}

float port_settings_get_float(const char* key)
{
    Entry* e = need_entry(key);

    return e != NULL ? e->cur.f : 0.0f;
}

const char* port_settings_get_string(const char* key)
{
    Entry* e = need_entry(key);

    return e != NULL ? e->cur.s : "";
}

const char* port_settings_get_enum_name(const char* key)
{
    Entry* e = need_entry(key);

    if (e == NULL || e->def->kind != PORT_SETTING_ENUM || e->cur.i < 0 || e->cur.i >= enum_count(e->def)) {
        return "";
    }
    return e->def->names[e->cur.i];
}

PortSettingSource port_settings_source(const char* key)
{
    Entry* e = find_entry(key);

    return e != NULL ? e->source : PORT_SETTING_FROM_DEFAULT;
}

int port_settings_overridden(const char* key)
{
    PortSettingSource src = port_settings_source(key);

    return src == PORT_SETTING_FROM_ENV || src == PORT_SETTING_FROM_CLI;
}

void port_settings_env_name(const char* key, char* out, int size)
{
    int n = 0;
    const char* prefix = "PORT_";

    if (size <= 0) {
        return;
    }
    for (; *prefix != '\0' && n + 1 < size; prefix++) {
        out[n++] = *prefix;
    }
    for (; *key != '\0' && n + 1 < size; key++) {
        out[n++] = *key == '.' ? '_' : (char)toupper((unsigned char)*key);
    }
    out[n] = '\0';
}

unsigned port_settings_generation(void)
{
    return g_generation;
}

/* Sets cur (and saved when `save`) from v. Returns 1 when cur changed. */
static int commit(Entry* e, const Value* v, PortSettingSource source, int save)
{
    int changed = !value_equal(e->def, &e->cur, v);

    e->cur = *v;
    if (save) {
        e->saved = *v;
    }
    e->source = source;
    if (changed) {
        note_changed();
    }
    return changed;
}

int port_settings_set_int(const char* key, int value)
{
    Entry* e = need_entry(key);
    Value v;

    if (e == NULL) {
        return 0;
    }
    v = e->cur;
    v.i = clamp_int(e->def, value);
    return commit(e, &v, PORT_SETTING_FROM_USER, 1);
}

int port_settings_set_float(const char* key, float value)
{
    Entry* e = need_entry(key);
    Value v;

    if (e == NULL) {
        return 0;
    }
    v = e->cur;
    v.f = clamp_float(e->def, value);
    return commit(e, &v, PORT_SETTING_FROM_USER, 1);
}

int port_settings_set_string(const char* key, const char* value)
{
    Entry* e = need_entry(key);
    Value v;

    if (e == NULL) {
        return 0;
    }
    v = e->cur;
    snprintf(v.s, sizeof(v.s), "%s", value != NULL ? value : "");
    return commit(e, &v, PORT_SETTING_FROM_USER, 1);
}

void port_settings_reset(const char* key)
{
    Entry* e = need_entry(key);
    Value v;

    if (e != NULL) {
        value_default(e->def, &v);
        commit(e, &v, PORT_SETTING_FROM_USER, 1);
    }
}

int port_settings_set_text(const char* key, const char* text, PortSettingSource source, char* err, int errlen)
{
    Entry* e = find_entry(key);
    Value v;
    char local[160];

    if (err == NULL) {
        err = local;
        errlen = (int)sizeof(local);
    }
    if (e == NULL) {
        snprintf(err, (size_t)errlen, "unknown setting '%s'", key);
        return 0;
    }
    if (!parse_value(e->def, text, &v, err, errlen)) {
        return 0;
    }
    commit(e, &v, source, source == PORT_SETTING_FROM_FILE || source == PORT_SETTING_FROM_USER);
    if (source == PORT_SETTING_FROM_FILE) {
        e->filev = e->saved;
    }
    return 1;
}

void port_settings_apply_env(void)
{
    int i;

    for (i = 0; i < g_count; i++) {
        char name[96] = "PORT_";
        size_t n = strlen(name);
        const char* k = g_entries[i].def->key;
        const char* v;
        char err[160];

        for (; *k != '\0' && n + 1 < sizeof(name); k++) {
            name[n++] = *k == '.' ? '_' : (char)toupper((unsigned char)*k);
        }
        name[n] = '\0';
        v = getenv(name);
        if (v != NULL && v[0] != '\0' && !port_settings_set_text(g_entries[i].def->key, v, PORT_SETTING_FROM_ENV, err, sizeof(err))) {
            fprintf(stderr, "[settings] %s: %s\n", name, err);
        }
    }
}

/* ---- the file -------------------------------------------------------------------------------------- */

void port_settings_set_path(const char* path)
{
    snprintf(g_path, sizeof(g_path), "%s", path != NULL ? path : "");
}

const char* port_settings_path(void)
{
    if (g_path[0] == '\0') {
        const char* env = getenv("PORT_SETTINGS");

        if (env != NULL && env[0] != '\0') {
            snprintf(g_path, sizeof(g_path), "%s", env);
        } else {
#ifdef _WIN32
            char exe[MAX_PATH];
            DWORD n = GetModuleFileNameA(NULL, exe, (DWORD)sizeof(exe));

            if (n > 0 && n < sizeof(exe)) {
                char* slash = strrchr(exe, '\\');

                if (slash != NULL) {
                    slash[1] = '\0';
                    snprintf(g_path, sizeof(g_path), "%syugioh_fk.ini", exe);
                }
            }
#endif
            if (g_path[0] == '\0') {
                snprintf(g_path, sizeof(g_path), "yugioh_fk.ini");
            }
        }
    }
    return g_path;
}

int port_settings_load(void)
{
    FILE* f = fopen(port_settings_path(), "r");
    char line[STR_MAX + 128]; /* a long string setting (mods.order) fits one line */
    int lineno = 0;

    if (f == NULL) {
        return 1; /* no file yet */
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        char* eq;
        char key[64];
        char err[160];
        size_t n;

        lineno++;
        trim(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';' || line[0] == '[') {
            continue;
        }
        eq = strchr(line, '=');
        if (eq == NULL) {
            fprintf(stderr, "[settings] %s:%d: expected key = value\n", g_path, lineno);
            continue;
        }
        *eq = '\0';
        trim(line);
        trim(eq + 1);
        n = strlen(eq + 1);
        if (n >= 2 && eq[1] == '"' && eq[n] == '"') { /* "quoted" */
            eq[n] = '\0';
            memmove(eq + 1, eq + 2, n - 1);
        }
        snprintf(key, sizeof(key), "%s", line);
        if (find_entry(key) != NULL) {
            if (!port_settings_set_text(key, eq + 1, PORT_SETTING_FROM_FILE, err, sizeof(err))) {
                fprintf(stderr, "[settings] %s:%d: %s\n", g_path, lineno, err);
            }
        } else if (g_pending_count < MAX_PENDING) {
            snprintf(g_pending[g_pending_count].key, sizeof(g_pending[0].key), "%s", key);
            snprintf(g_pending[g_pending_count].text, sizeof(g_pending[0].text), "%s", eq + 1);
            g_pending_count++;
        }
    }
    fclose(f);
    return 1;
}

int port_settings_save(void)
{
    FILE* f = fopen(port_settings_path(), "w");
    const char* group = "";
    int i;

    if (f == NULL) {
        fprintf(stderr, "[settings] cannot write %s\n", g_path);
        return 0;
    }
    fprintf(f, "# Yu-Gi-Oh! The Falsebound Kingdom, PC port: settings.\n"
               "# One `key = value` per line. Command-line flags and PORT_* environment variables override these\n"
               "# values for a run and are never written back here. Delete a line to get its default.\n");
    for (i = 0; i < g_count; i++) {
        const Entry* e = &g_entries[i];
        const PortSettingDef* d = e->def;
        char buf[STR_MAX];

        if (d->group != NULL && strcmp(group, d->group) != 0) {
            group = d->group;
            fprintf(f, "\n# %s\n", group);
        }
        if (d->help != NULL) {
            fprintf(f, "# %s\n", d->help);
        }
        if (d->kind == PORT_SETTING_ENUM) {
            int n = enum_count(d), k;

            fprintf(f, "# one of:");
            for (k = 0; k < n; k++) {
                fprintf(f, " %s", d->names[k]);
            }
            fprintf(f, "\n");
        }
        format_value(d, &e->saved, buf, sizeof(buf));
        fprintf(f, "%s = %s\n", d->key, buf);
    }
    if (g_pending_count > 0) {
        fprintf(f, "\n# settings of modules that did not register in this run\n");
        for (i = 0; i < g_pending_count; i++) {
            fprintf(f, "%s = %s\n", g_pending[i].key, g_pending[i].text);
        }
    }
    fclose(f);
    for (i = 0; i < g_count; i++) {
        g_entries[i].filev = g_entries[i].saved;
    }
    return 1;
}

int port_settings_dirty(void)
{
    int i;

    for (i = 0; i < g_count; i++) {
        if (!value_equal(g_entries[i].def, &g_entries[i].saved, &g_entries[i].filev)) {
            return 1;
        }
    }
    return 0;
}
