/* A small JSON reader for the glTF importer. See mv_json.h. */
#include "mv_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct P {
    const char* s;
    size_t n, i;
    char* err;
    int err_size;
    int failed;
    int depth;
} P;

static void fail(P* p, const char* what)
{
    if (!p->failed && p->err != NULL) {
        snprintf(p->err, (size_t)p->err_size, "JSON: %s at byte %zu", what, p->i);
    }
    p->failed = 1;
}

static void ws(P* p)
{
    while (p->i < p->n && (p->s[p->i] == ' ' || p->s[p->i] == '\t' || p->s[p->i] == '\n' || p->s[p->i] == '\r')) {
        p->i++;
    }
}

static void put_utf8(char* o, size_t* k, unsigned c)
{
    if (c < 0x80) {
        o[(*k)++] = (char)c;
    } else if (c < 0x800) {
        o[(*k)++] = (char)(0xC0 | (c >> 6));
        o[(*k)++] = (char)(0x80 | (c & 0x3F));
    } else {
        o[(*k)++] = (char)(0xE0 | (c >> 12));
        o[(*k)++] = (char)(0x80 | ((c >> 6) & 0x3F));
        o[(*k)++] = (char)(0x80 | (c & 0x3F));
    }
}

static char* str(P* p)
{
    size_t start, k = 0;
    char* o;

    if (p->s[p->i] != '"') {
        fail(p, "string expected");
        return NULL;
    }
    start = ++p->i;
    while (p->i < p->n && p->s[p->i] != '"') {
        if (p->s[p->i] == '\\') {
            p->i++;
        }
        p->i++;
    }
    if (p->i >= p->n) {
        fail(p, "unterminated string");
        return NULL;
    }
    o = (char*)malloc(p->i - start + 4);
    {
        size_t j;

        for (j = start; j < p->i; j++) {
            char c = p->s[j];

            if (c != '\\') {
                o[k++] = c;
                continue;
            }
            c = p->s[++j];
            switch (c) {
            case 'n': o[k++] = '\n'; break;
            case 't': o[k++] = '\t'; break;
            case 'r': o[k++] = '\r'; break;
            case 'b': o[k++] = '\b'; break;
            case 'f': o[k++] = '\f'; break;
            case 'u': {
                unsigned u = 0;
                int d;

                for (d = 0; d < 4 && j + 1 < p->i; d++) {
                    char h = p->s[++j];

                    u = u * 16 + (unsigned)(h >= 'a' ? h - 'a' + 10 : (h >= 'A' ? h - 'A' + 10 : h - '0'));
                }
                put_utf8(o, &k, u);
                break;
            }
            default: o[k++] = c; break;
            }
        }
    }
    o[k] = '\0';
    p->i++;
    return o;
}

static void value(P* p, MjVal* v);

static void push(MjVal* v, int* cap)
{
    if (v->n == *cap) {
        *cap = *cap * 2 + 4;
        v->items = (MjVal*)realloc(v->items, (size_t)*cap * sizeof(MjVal));
        if (v->t == MJ_OBJ) {
            v->keys = (char**)realloc(v->keys, (size_t)*cap * sizeof(char*));
        }
    }
    memset(&v->items[v->n], 0, sizeof(MjVal));
    v->n++;
}

static void value(P* p, MjVal* v)
{
    memset(v, 0, sizeof(*v));
    ws(p);
    if (p->i >= p->n) {
        fail(p, "value expected");
        return;
    }
    if (++p->depth > 200) {
        fail(p, "nested too deeply");
        return;
    }
    switch (p->s[p->i]) {
    case '{': {
        int cap = 0;

        v->t = MJ_OBJ;
        p->i++;
        ws(p);
        if (p->i < p->n && p->s[p->i] == '}') {
            p->i++;
            break;
        }
        while (!p->failed) {
            char* k;

            ws(p);
            k = str(p);
            if (k == NULL) {
                break;
            }
            push(v, &cap);
            v->keys[v->n - 1] = k;
            ws(p);
            if (p->i >= p->n || p->s[p->i] != ':') {
                fail(p, "':' expected");
                break;
            }
            p->i++;
            value(p, &v->items[v->n - 1]);
            ws(p);
            if (p->i < p->n && p->s[p->i] == ',') {
                p->i++;
                continue;
            }
            if (p->i < p->n && p->s[p->i] == '}') {
                p->i++;
                break;
            }
            fail(p, "',' or '}' expected");
        }
        break;
    }
    case '[': {
        int cap = 0;

        v->t = MJ_ARR;
        p->i++;
        ws(p);
        if (p->i < p->n && p->s[p->i] == ']') {
            p->i++;
            break;
        }
        while (!p->failed) {
            push(v, &cap);
            value(p, &v->items[v->n - 1]);
            ws(p);
            if (p->i < p->n && p->s[p->i] == ',') {
                p->i++;
                continue;
            }
            if (p->i < p->n && p->s[p->i] == ']') {
                p->i++;
                break;
            }
            fail(p, "',' or ']' expected");
        }
        break;
    }
    case '"':
        v->t = MJ_STR;
        v->str = str(p);
        break;
    case 't':
    case 'f':
    case 'n':
        if (p->n - p->i >= 4 && memcmp(p->s + p->i, "true", 4) == 0) {
            v->t = MJ_BOOL;
            v->num = 1;
            p->i += 4;
        } else if (p->n - p->i >= 5 && memcmp(p->s + p->i, "false", 5) == 0) {
            v->t = MJ_BOOL;
            p->i += 5;
        } else if (p->n - p->i >= 4 && memcmp(p->s + p->i, "null", 4) == 0) {
            v->t = MJ_NULL;
            p->i += 4;
        } else {
            fail(p, "bad literal");
        }
        break;
    default: {
        char buf[64];
        size_t k = 0;

        while (p->i < p->n && k < sizeof(buf) - 1 && strchr("+-0123456789.eE", p->s[p->i]) != NULL) {
            buf[k++] = p->s[p->i++];
        }
        buf[k] = '\0';
        if (k == 0) {
            fail(p, "unexpected character");
            break;
        }
        v->t = MJ_NUM;
        v->num = strtod(buf, NULL);
        break;
    }
    }
    p->depth--;
}

MjVal* mj_parse(const char* text, size_t len, char* err, int err_size)
{
    P p;
    MjVal* v = (MjVal*)calloc(1, sizeof(MjVal));

    memset(&p, 0, sizeof(p));
    p.s = text;
    p.n = len;
    p.err = err;
    p.err_size = err_size;
    value(&p, v);
    if (p.failed) {
        mj_free(v);
        return NULL;
    }
    return v;
}

static void free_inner(MjVal* v)
{
    int i;

    for (i = 0; i < v->n; i++) {
        free_inner(&v->items[i]);
        if (v->t == MJ_OBJ) {
            free(v->keys[i]);
        }
    }
    free(v->items);
    free(v->keys);
    free(v->str);
}

void mj_free(MjVal* v)
{
    if (v != NULL) {
        free_inner(v);
        free(v);
    }
}

const MjVal* mj_get(const MjVal* o, const char* key)
{
    int i;

    if (o == NULL || o->t != MJ_OBJ) {
        return NULL;
    }
    for (i = 0; i < o->n; i++) {
        if (strcmp(o->keys[i], key) == 0) {
            return &o->items[i];
        }
    }
    return NULL;
}

const MjVal* mj_at(const MjVal* a, int i)
{
    return a != NULL && a->t == MJ_ARR && i >= 0 && i < a->n ? &a->items[i] : NULL;
}

int mj_len(const MjVal* a)
{
    return a != NULL && a->t == MJ_ARR ? a->n : 0;
}

double mj_num(const MjVal* v, double def)
{
    return v != NULL && (v->t == MJ_NUM || v->t == MJ_BOOL) ? v->num : def;
}

int mj_int(const MjVal* v, int def)
{
    return v != NULL && (v->t == MJ_NUM || v->t == MJ_BOOL) ? (int)v->num : def;
}

const char* mj_str(const MjVal* v, const char* def)
{
    return v != NULL && v->t == MJ_STR && v->str != NULL ? v->str : def;
}
