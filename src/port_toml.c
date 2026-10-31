/*
 * The TOML subset reader of the data mods. See port_toml.h for what is accepted.
 */
#include "port_toml.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ENTRIES 400000
#define MAX_NAME 255
#define MAX_STRING 65536
#define MAX_ARRAY 4096

typedef struct Parser {
    const char* p;
    const char* end;
    int line;
    char* err;
    size_t err_size;
} Parser;

static void* xalloc(size_t n)
{
    void* p = malloc(n > 0 ? n : 1);

    if (p == NULL) {
        fprintf(stderr, "[mods] out of memory\n");
        abort();
    }
    return p;
}

static char* xdup(const char* s, size_t n)
{
    char* d = (char*)xalloc(n + 1);

    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

static int fail(Parser* ps, const char* fmt, ...)
{
    char text[200];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (ps->err != NULL && ps->err_size > 0 && ps->err[0] == '\0') {
        snprintf(ps->err, ps->err_size, "line %d: %s", ps->line, text);
    }
    return 0;
}

static void free_value(PortTomlValue* v)
{
    int i;

    free(v->s);
    for (i = 0; i < v->n_items; i++) {
        free_value(&v->items[i]); /* an item may be an array itself (one level: an enemy route's points) */
    }
    free(v->items);
    memset(v, 0, sizeof(*v));
}

void port_toml_free(PortToml* t)
{
    int i;

    if (t == NULL) {
        return;
    }
    for (i = 0; i < t->n_entries; i++) {
        free(t->entries[i].table);
        free(t->entries[i].key);
        free_value(&t->entries[i].value);
    }
    free(t->entries);
    memset(t, 0, sizeof(*t));
}

static int at_end(const Parser* ps)
{
    return ps->p >= ps->end;
}

static void skip_ws(Parser* ps)
{
    while (!at_end(ps) && (*ps->p == ' ' || *ps->p == '\t')) {
        ps->p++;
    }
}

static void skip_comment(Parser* ps)
{
    if (!at_end(ps) && *ps->p == '#') {
        while (!at_end(ps) && *ps->p != '\n') {
            ps->p++;
        }
    }
}

/* Spaces, tabs, comments and line ends (inside an array). */
static void skip_blank(Parser* ps)
{
    for (;;) {
        skip_ws(ps);
        if (at_end(ps)) {
            return;
        }
        if (*ps->p == '#') {
            skip_comment(ps);
        } else if (*ps->p == '\n') {
            ps->line++;
            ps->p++;
        } else if (*ps->p == '\r') {
            ps->p++;
        } else {
            return;
        }
    }
}

static int is_bare(int c)
{
    return isalnum((unsigned char)c) || c == '_' || c == '-';
}

/* A dotted run of bare keys ("a.b.c", spaces around the dots allowed) into a new string. */
static char* parse_dotted(Parser* ps, int what_is_header)
{
    char buf[MAX_NAME + 1];
    size_t n = 0;

    for (;;) {
        const char* s = ps->p;

        while (!at_end(ps) && is_bare(*ps->p)) {
            ps->p++;
        }
        if (ps->p == s) {
            if (!at_end(ps) && (*ps->p == '"' || *ps->p == '\'')) {
                fail(ps, "quoted keys are not supported");
            } else {
                fail(ps, what_is_header ? "expected a table name (letters, digits, '_' or '-')" : "expected a key (letters, digits, '_' or '-')");
            }
            return NULL;
        }
        if (n + (size_t)(ps->p - s) + 1 >= sizeof(buf)) {
            fail(ps, "name longer than %d characters", MAX_NAME);
            return NULL;
        }
        memcpy(buf + n, s, (size_t)(ps->p - s));
        n += (size_t)(ps->p - s);
        skip_ws(ps);
        if (!at_end(ps) && *ps->p == '.') {
            ps->p++;
            skip_ws(ps);
            buf[n++] = '.';
            continue;
        }
        break;
    }
    buf[n] = '\0';
    return xdup(buf, n);
}

static int put_utf8(char* out, size_t* n, uint32_t cp)
{
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return 0;
    }
    if (cp < 0x80) {
        out[(*n)++] = (char)cp;
    } else if (cp < 0x800) {
        out[(*n)++] = (char)(0xC0 | (cp >> 6));
        out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out[(*n)++] = (char)(0xE0 | (cp >> 12));
        out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        out[(*n)++] = (char)(0xF0 | (cp >> 18));
        out[(*n)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    }
    return 1;
}

static int parse_string(Parser* ps, PortTomlValue* v)
{
    char quote = *ps->p;
    char* buf = (char*)xalloc(MAX_STRING + 8);
    size_t n = 0;

    if (ps->end - ps->p >= 3 && ps->p[1] == quote && ps->p[2] == quote) {
        free(buf);
        return fail(ps, "multi-line strings are not supported (write \\n inside a \"basic string\")");
    }
    ps->p++;
    for (;;) {
        char c;

        if (at_end(ps) || *ps->p == '\n') {
            free(buf);
            return fail(ps, "unterminated string");
        }
        c = *ps->p++;
        if (c == quote) {
            break;
        }
        if (n >= MAX_STRING) {
            free(buf);
            return fail(ps, "string longer than %d bytes", MAX_STRING);
        }
        if (quote == '"' && c == '\\') {
            if (at_end(ps)) {
                free(buf);
                return fail(ps, "unterminated string");
            }
            c = *ps->p++;
            switch (c) {
            case 'b': buf[n++] = '\b'; break;
            case 't': buf[n++] = '\t'; break;
            case 'n': buf[n++] = '\n'; break;
            case 'f': buf[n++] = '\f'; break;
            case 'r': buf[n++] = '\r'; break;
            case '"': buf[n++] = '"'; break;
            case '\\': buf[n++] = '\\'; break;
            case 'u':
            case 'U': {
                int digits = c == 'u' ? 4 : 8;
                uint32_t cp = 0;
                int i;

                for (i = 0; i < digits; i++) {
                    int d;

                    if (at_end(ps) || !isxdigit((unsigned char)*ps->p)) {
                        free(buf);
                        return fail(ps, "bad \\%c escape: %d hex digits expected", c, digits);
                    }
                    d = isdigit((unsigned char)*ps->p) ? *ps->p - '0' : (tolower((unsigned char)*ps->p) - 'a' + 10);
                    cp = (cp << 4) | (uint32_t)d;
                    ps->p++;
                }
                if (!put_utf8(buf, &n, cp)) {
                    free(buf);
                    return fail(ps, "bad \\%c escape: not a valid character", c);
                }
                break;
            }
            default:
                free(buf);
                return fail(ps, "unknown escape \\%c in a string", c);
            }
        } else if ((unsigned char)c < 0x20 && c != '\t') {
            free(buf);
            return fail(ps, "a control character inside a string");
        } else {
            buf[n++] = c;
        }
    }
    v->kind = PTOML_STR;
    v->s = xdup(buf, n);
    free(buf);
    return 1;
}

static int parse_number(Parser* ps, PortTomlValue* v)
{
    const char* s = ps->p;
    char tok[80];
    size_t n = 0;
    size_t i, k = 0;
    int neg = 0, is_float = 0;
    int base = 10;
    char clean[80];

    while (!at_end(ps) && !isspace((unsigned char)*ps->p) && *ps->p != ',' && *ps->p != ']' && *ps->p != '#') {
        ps->p++;
    }
    n = (size_t)(ps->p - s);
    if (n == 0) {
        return fail(ps, "a value is missing");
    }
    if (n >= sizeof(tok)) {
        return fail(ps, "unsupported value");
    }
    memcpy(tok, s, n);
    tok[n] = '\0';
    if (strcmp(tok, "true") == 0 || strcmp(tok, "false") == 0) {
        v->kind = PTOML_BOOL;
        v->i = tok[0] == 't';
        return 1;
    }
    if (strstr(tok, "nan") != NULL || strstr(tok, "inf") != NULL) {
        return fail(ps, "nan and inf are not supported");
    }
    i = 0;
    if (tok[i] == '+' || tok[i] == '-') {
        neg = tok[i] == '-';
        i++;
    }
    if (tok[i] == '0' && (tok[i + 1] == 'x' || tok[i + 1] == 'o' || tok[i + 1] == 'b')) {
        if (i != 0) {
            return fail(ps, "a sign on a 0x/0o/0b number is not allowed");
        }
        base = tok[1] == 'x' ? 16 : tok[1] == 'o' ? 8 : 2;
        i = 2;
    }
    /* digits and '_' separators (between digits only) */
    for (; i < n; i++) {
        char c = tok[i];

        if (c == '_') {
            if (k == 0 || i + 1 >= n || !isxdigit((unsigned char)tok[i + 1])) {
                return fail(ps, "a '_' in a number must sit between digits");
            }
            continue;
        }
        if (base == 10 && (c == '.' || c == 'e' || c == 'E' || ((c == '+' || c == '-') && k > 0 && (clean[k - 1] == 'e' || clean[k - 1] == 'E')))) {
            if (c == '.' || c == 'e' || c == 'E') {
                is_float = 1;
            }
            clean[k++] = c;
            continue;
        }
        if (base == 16 ? !isxdigit((unsigned char)c) : !isdigit((unsigned char)c)) {
            return fail(ps, "unsupported value \"%s\" (a number, true, false, a \"string\" or an array was expected)", tok);
        }
        if (base != 16 && ((base == 8 && c > '7') || (base == 2 && c > '1'))) {
            return fail(ps, "bad digit in the number \"%s\"", tok);
        }
        clean[k++] = c;
    }
    if (k == 0) {
        return fail(ps, "unsupported value \"%s\"", tok);
    }
    clean[k] = '\0';
    if (is_float) {
        char* e;
        double d;

        if (clean[0] == '.' || clean[k - 1] == '.' || strstr(clean, ".e") != NULL || strstr(clean, ".E") != NULL) {
            return fail(ps, "a float needs digits on both sides of the '.'");
        }
        errno = 0;
        d = strtod(clean, &e);
        if (*e != '\0' || errno == ERANGE || !isfinite(d)) {
            return fail(ps, "bad number \"%s\"", tok);
        }
        v->kind = PTOML_FLOAT;
        v->f = neg ? -d : d;
        return 1;
    } else {
        unsigned long long u = 0;
        size_t j;

        if (base == 10 && k > 1 && clean[0] == '0') {
            return fail(ps, "leading zeros are not allowed in \"%s\"", tok);
        }
        for (j = 0; j < k; j++) {
            unsigned d = isdigit((unsigned char)clean[j]) ? (unsigned)(clean[j] - '0') : (unsigned)(tolower((unsigned char)clean[j]) - 'a' + 10);

            if (u > (0xFFFFFFFFFFFFFFFFull - d) / (unsigned)base) {
                return fail(ps, "the number \"%s\" is too large", tok);
            }
            u = u * (unsigned)base + d;
        }
        if (u > (neg ? 0x8000000000000000ull : 0x7FFFFFFFFFFFFFFFull)) {
            return fail(ps, "the number \"%s\" is too large", tok);
        }
        v->kind = PTOML_INT;
        v->i = neg ? (int64_t)(0ull - u) : (int64_t)u;
        return 1;
    }
}

static int parse_scalar(Parser* ps, PortTomlValue* v)
{
    if (at_end(ps)) {
        return fail(ps, "a value is missing");
    }
    if (*ps->p == '"' || *ps->p == '\'') {
        return parse_string(ps, v);
    }
    if (*ps->p == '{') {
        return fail(ps, "inline tables are not supported");
    }
    if (*ps->p == '[') {
        return fail(ps, "arrays nested more than one level deep are not supported");
    }
    return parse_number(ps, v);
}

/* `depth` 0: a key's value; 1: an item of an array, which may be an array of scalars itself (`[[100, -300], "base:2"]`, the points
 * of an enemy route), as TOML allows; deeper nesting is refused. */
static int parse_value_at(Parser* ps, PortTomlValue* v, int depth)
{
    if (at_end(ps)) {
        return fail(ps, "a value is missing");
    }
    if (*ps->p == '[' && depth <= 1) {
        int cap = 0;

        ps->p++;
        v->kind = PTOML_ARRAY;
        for (;;) {
            PortTomlValue item;

            skip_blank(ps);
            if (at_end(ps)) {
                return fail(ps, "unterminated array");
            }
            if (*ps->p == ']') {
                ps->p++;
                return 1;
            }
            memset(&item, 0, sizeof(item));
            if (!parse_value_at(ps, &item, depth + 1)) {
                free_value(&item);
                return 0;
            }
            if (v->n_items >= MAX_ARRAY) {
                free_value(&item);
                return fail(ps, "array longer than %d items", MAX_ARRAY);
            }
            if (v->n_items >= cap) {
                cap = cap ? cap * 2 : 8;
                v->items = (PortTomlValue*)realloc(v->items, (size_t)cap * sizeof(PortTomlValue));
                if (v->items == NULL) {
                    abort();
                }
            }
            v->items[v->n_items++] = item;
            skip_blank(ps);
            if (!at_end(ps) && *ps->p == ',') {
                ps->p++;
                continue;
            }
            skip_blank(ps);
            if (at_end(ps)) {
                return fail(ps, "unterminated array");
            }
            if (*ps->p == ']') {
                continue;
            }
            return fail(ps, "expected ',' or ']' in an array");
        }
    }
    return parse_scalar(ps, v);
}

static int parse_value(Parser* ps, PortTomlValue* v)
{
    return parse_value_at(ps, v, 0);
}

static int add_entry(PortToml* t, const char* table, char* key, PortTomlValue* v, int line)
{
    PortTomlEntry* e;

    if (t->n_entries >= MAX_ENTRIES) {
        return 0;
    }
    if (t->n_entries >= t->cap_entries) {
        t->cap_entries = t->cap_entries ? t->cap_entries * 2 : 64;
        t->entries = (PortTomlEntry*)realloc(t->entries, (size_t)t->cap_entries * sizeof(PortTomlEntry));
        if (t->entries == NULL) {
            abort();
        }
    }
    e = &t->entries[t->n_entries++];
    e->table = xdup(table, strlen(table));
    e->key = key;
    e->value = *v;
    e->line = line;
    return 1;
}

typedef struct DupItem {
    const char* table;
    const char* key;
    int line;
} DupItem;

static int dup_cmp(const void* a, const void* b)
{
    const DupItem* x = (const DupItem*)a;
    const DupItem* y = (const DupItem*)b;
    int c = strcmp(x->table, y->table);

    if (c == 0) {
        c = strcmp(x->key, y->key);
    }
    if (c == 0) {
        c = x->line < y->line ? -1 : x->line > y->line;
    }
    return c;
}

int port_toml_parse(const char* text, size_t n, PortToml* out, char* err, size_t err_size)
{
    Parser ps;
    char* table = xdup("", 0);
    DupItem* items;
    int ok = 1;
    int i;

    memset(out, 0, sizeof(*out));
    if (err != NULL && err_size > 0) {
        err[0] = '\0';
    }
    ps.p = text;
    ps.end = text + n;
    ps.line = 1;
    ps.err = err;
    ps.err_size = err_size;
    if (n >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
        ps.p += 3;
    }
    while (ok) {
        int stmt_line;

        skip_blank(&ps);
        if (at_end(&ps)) {
            break;
        }
        stmt_line = ps.line;
        if (*ps.p == '[') {
            char* name;

            ps.p++;
            if (!at_end(&ps) && *ps.p == '[') {
                ok = fail(&ps, "arrays of tables ([[x]]) are not supported");
                break;
            }
            skip_ws(&ps);
            name = parse_dotted(&ps, 1);
            if (name == NULL) {
                ok = 0;
                break;
            }
            skip_ws(&ps);
            if (at_end(&ps) || *ps.p != ']') {
                free(name);
                ok = fail(&ps, "expected ']' after the table name");
                break;
            }
            ps.p++;
            free(table);
            table = name;
            /* a header is recorded as an entry with an empty key, so duplicates and the table list survive */
            {
                PortTomlValue none;
                char* empty = xdup("", 0);

                memset(&none, 0, sizeof(none));
                none.kind = PTOML_BOOL;
                if (!add_entry(out, table, empty, &none, stmt_line)) {
                    free(empty);
                    ok = fail(&ps, "too many entries");
                    break;
                }
            }
        } else {
            char* key = parse_dotted(&ps, 0);
            PortTomlValue v;

            if (key == NULL) {
                ok = 0;
                break;
            }
            skip_ws(&ps);
            if (at_end(&ps) || *ps.p != '=') {
                free(key);
                ok = fail(&ps, "expected '=' after the key");
                break;
            }
            ps.p++;
            skip_ws(&ps);
            memset(&v, 0, sizeof(v));
            if (!parse_value(&ps, &v)) {
                free(key);
                free_value(&v);
                ok = 0;
                break;
            }
            if (!add_entry(out, table, key, &v, stmt_line)) {
                free(key);
                free_value(&v);
                ok = fail(&ps, "too many entries");
                break;
            }
        }
        skip_ws(&ps);
        skip_comment(&ps);
        if (!at_end(&ps) && *ps.p != '\n' && *ps.p != '\r') {
            ok = fail(&ps, "unexpected text after the value");
            break;
        }
    }
    free(table);
    if (ok && out->n_entries > 1) {
        items = (DupItem*)xalloc((size_t)out->n_entries * sizeof(DupItem));
        for (i = 0; i < out->n_entries; i++) {
            items[i].table = out->entries[i].table;
            items[i].key = out->entries[i].key;
            items[i].line = out->entries[i].line;
        }
        qsort(items, (size_t)out->n_entries, sizeof(DupItem), dup_cmp);
        for (i = 1; i < out->n_entries; i++) {
            if (strcmp(items[i].table, items[i - 1].table) == 0 && strcmp(items[i].key, items[i - 1].key) == 0) {
                ps.line = items[i].line;
                if (items[i].key[0] == '\0') {
                    fail(&ps, "the table [%s] is defined twice (first at line %d)", items[i].table, items[i - 1].line);
                } else {
                    fail(&ps, "the key \"%s\" is set twice in [%s] (first at line %d)", items[i].key, items[i].table, items[i - 1].line);
                }
                ok = 0;
                break;
            }
        }
        free(items);
    }
    if (!ok) {
        port_toml_free(out);
        if (err != NULL && err_size > 0 && err[0] == '\0') {
            snprintf(err, err_size, "line %d: syntax error", ps.line);
        }
        return 0;
    }
    return 1;
}

int port_toml_load_file(const char* path, size_t max_bytes, PortToml* out, char* err, size_t err_size)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* buf;
    size_t got;
    int ok;

    memset(out, 0, sizeof(*out));
    if (f == NULL) {
        snprintf(err, err_size, "cannot open the file");
        return 0;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || (size_t)size > max_bytes) {
        fclose(f);
        snprintf(err, err_size, "the file is larger than %zu bytes", max_bytes);
        return 0;
    }
    buf = (char*)xalloc((size_t)size + 1);
    got = fread(buf, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        free(buf);
        snprintf(err, err_size, "cannot read the file");
        return 0;
    }
    ok = port_toml_parse(buf, got, out, err, err_size);
    free(buf);
    return ok;
}
