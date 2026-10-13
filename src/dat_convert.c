/* See dat_convert.h. No error recovery beyond counting what does not fit. */
#include "dat_convert.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct MemoEntry {
    uint32_t off;
    uint32_t tag;          /* 1 = single object, 2 = array of objects, 3 = array of pointers, 4 = array of pointers to arrays */
    const DatType* type;
    void* dst;
} MemoEntry;

typedef struct Range {
    uint32_t start;
    uint32_t len;
    const DatType* type;
} Range;

typedef struct Chunk {
    struct Chunk* next;
    size_t used;
    size_t size;
    uint8_t mem[1];
} Chunk;

typedef struct ArrRec {
    uint32_t start;
    uint32_t n;
    const DatType* type;
    void* dst;
} ArrRec;

typedef struct Fixup {
    uint8_t* slot;
    uint32_t tgt;
} Fixup;

struct DatCtx {
    uint8_t* file;
    size_t file_size;
    int in_place;
    uint8_t* data;
    uint32_t data_size;
    uint32_t nb_reloc;
    uint32_t* reloc;
    uint32_t* targets;        /* sorted unique values the relocated slots point at */
    uint32_t ntargets;
    uint8_t* reloc_bits;
    uint8_t* consumed_bits;
    const DatType** typeat;   /* per 4-byte word: type of the single object converted there */
    void** hostat;            /* per 4-byte word: its host address */
    Fixup* fix;
    size_t nfix, cfix;
    ArrRec* arrs;             /* arrays converted so far (shared tails are aliased, not converted twice) */
    size_t narrs, carrs;
    uint32_t nb_public;
    uint32_t* pub;            /* pairs: offset, symbol */
    const char* symbols;
    MemoEntry* memo;
    size_t memo_cap;
    size_t memo_used;
    Range* ranges;
    size_t nranges, cranges;
    int ranges_sorted;
    Chunk* chunks;
    DatStats st;
    int flat;                 /* TPL style: no header and no relocation table, every non-zero pointer slot is an offset from the start of the file */
    uint32_t base;            /* flat only: a pointer slot holds base + offset instead (a table with absolute GameCube addresses) */
    uint8_t* user_arena;      /* converted structs go here (flat only) until it is full, then into chunks as usual */
    size_t user_size, user_used;
    int arena_overflow;       /* something did not fit into user_arena */
    uint32_t* ext;            /* DP_BLOB fields with `extent`: pairs (data offset, length), sorted on first use */
    size_t next, cext;
    int ext_sorted;
    int trimmed;              /* dat_trim has freed the work tables */
    uint32_t depth;           /* current nesting of convert_obj / convert_array */
    struct DatCtx* live_next; /* contexts that are open, for dat_blob_extent */
};

static DatCtx* g_live;

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }

static int bit(const uint8_t* b, uint32_t i) { return (b[i >> 3] >> (i & 7)) & 1; }
static void setbit(uint8_t* b, uint32_t i) { b[i >> 3] |= (uint8_t)(1u << (i & 7)); }

static void* arena_alloc(DatCtx* c, size_t n)
{
    Chunk* ch = c->chunks;
    void* p;
    n = (n + 15) & ~(size_t)15;
    if (c->user_arena) {
        if (c->user_used + n <= c->user_size) {
            p = c->user_arena + c->user_used;
            c->user_used += n;
            c->st.host_bytes += n;
            return p;
        }
        c->arena_overflow = 1;   /* the caller must discard the result; the chunk below is freed by dat_close */
    }
    if (!ch || ch->used + n > ch->size) {
        /* an archive's structs take about a fifth of its data (spike: 20%, MONSTER.MRG), so the chunks follow the size
         * of the data instead of a fixed 1 MiB: a model that stays loaded costs about what it needs. */
        size_t want = c->data_size / 4 + 0x4000;
        size_t sz = want > (1u << 20) ? (1u << 20) : want;
        if (n > sz) sz = n;
        Chunk* nc = (Chunk*)calloc(1, sizeof(Chunk) + sz);
        nc->size = sz;
        nc->next = c->chunks;
        c->chunks = nc;
        ch = nc;
    }
    p = ch->mem + ch->used;
    ch->used += n;
    c->st.host_bytes += n;
    return p;
}

static int u32_cmp(const void* a, const void* b)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

DatCtx* dat_open(uint8_t* file, size_t file_size, int in_place)
{
    DatCtx* c;
    uint32_t fs, ds, nr, np, ne, off, i;

    if (file_size < 0x20) return NULL;
    fs = be32(file); ds = be32(file + 4); nr = be32(file + 8); np = be32(file + 12); ne = be32(file + 16);
    if (fs > file_size || (uint64_t)ds + 0x20 > fs) return NULL;
    if (in_place && sizeof(void*) != 4) return NULL;
    c = (DatCtx*)calloc(1, sizeof(DatCtx));
    c->file = file; c->file_size = file_size; c->in_place = in_place;
    c->data = file + 0x20; c->data_size = ds;
    off = 0x20 + ds;
    c->nb_reloc = nr;
    c->reloc = (uint32_t*)malloc((nr ? nr : 1) * 4);
    c->reloc_bits = (uint8_t*)calloc((ds / 4 + 8) / 8 + 1, 1);
    c->consumed_bits = (uint8_t*)calloc((ds / 4 + 8) / 8 + 1, 1);
    c->typeat = (const DatType**)calloc(ds / 4 + 2, sizeof(void*));
    c->hostat = (void**)calloc(ds / 4 + 2, sizeof(void*));
    for (i = 0; i < nr; i++) {
        uint32_t o = be32(file + off + i * 4);
        c->reloc[i] = o;
        if (o + 4 <= ds) setbit(c->reloc_bits, o / 4);
    }
    /* sorted unique pointer targets: the end of an array of unknown length is the next one */
    c->targets = (uint32_t*)malloc((nr ? nr : 1) * 4);
    for (i = 0; i < nr; i++) {
        uint32_t o = c->reloc[i];
        c->targets[i] = (o + 4 <= ds) ? be32(file + 0x20 + o) : 0xFFFFFFFFu;
    }
    qsort(c->targets, nr, 4, u32_cmp);
    c->ntargets = 0;
    for (i = 0; i < nr; i++)
        if (c->targets[i] != 0xFFFFFFFFu && (c->ntargets == 0 || c->targets[c->ntargets - 1] != c->targets[i])) c->targets[c->ntargets++] = c->targets[i];
    off += nr * 4;
    c->nb_public = np;
    c->pub = (uint32_t*)malloc((np ? np : 1) * 8);
    for (i = 0; i < np; i++) {
        c->pub[i * 2] = be32(file + off + i * 8);
        c->pub[i * 2 + 1] = be32(file + off + i * 8 + 4);
    }
    off += np * 8 + ne * 8;
    c->symbols = (const char*)file + off;
    c->memo_cap = 1u << 12;
    c->memo = (MemoEntry*)calloc(c->memo_cap, sizeof(MemoEntry));
    c->st.reloc_total = nr;
    c->live_next = g_live;
    g_live = c;
    return c;
}

void* dat_live_mark(void) { return g_live; }

/* Closes every context opened after `mark` (a dat_live_mark value taken before): used when a conversion was cut short by an exception and
 * its context was never closed, so that no stale context stays in the list of open archives (dat_blob_extent). */
void dat_close_since(void* mark)
{
    while (g_live && g_live != (DatCtx*)mark) {
        dat_close(g_live);
    }
}

DatCtx* dat_open_flat(uint8_t* file, size_t file_size)
{
    return dat_open_flat_ex(file, file_size, 0, NULL, 0);
}

int dat_arena_overflowed(const DatCtx* c) { return c->arena_overflow; }

DatCtx* dat_open_flat_ex(uint8_t* file, size_t file_size, uint32_t base, void* arena, size_t arena_size)
{
    DatCtx* c;

    if (file_size < 4 || file_size > 0x7FFFFFF0u) return NULL;
    c = (DatCtx*)calloc(1, sizeof(DatCtx));
    c->file = file; c->file_size = file_size; c->flat = 1;
    c->base = base;
    c->user_arena = (uint8_t*)arena; c->user_size = arena ? arena_size : 0;
    c->data = file; c->data_size = (uint32_t)file_size;
    c->reloc = (uint32_t*)malloc(4);
    c->targets = (uint32_t*)malloc(4);
    c->reloc_bits = (uint8_t*)calloc((c->data_size / 4 + 8) / 8 + 1, 1);
    c->consumed_bits = (uint8_t*)calloc((c->data_size / 4 + 8) / 8 + 1, 1);
    c->typeat = (const DatType**)calloc(c->data_size / 4 + 2, sizeof(void*));
    c->hostat = (void**)calloc(c->data_size / 4 + 2, sizeof(void*));
    c->pub = (uint32_t*)malloc(8);
    c->symbols = "";
    c->memo_cap = 1u << 12;
    c->memo = (MemoEntry*)calloc(c->memo_cap, sizeof(MemoEntry));
    c->live_next = g_live;
    g_live = c;
    return c;
}

void dat_close(DatCtx* c)
{
    Chunk* ch;
    DatCtx** pp;
    if (!c) return;
    for (pp = &g_live; *pp; pp = &(*pp)->live_next)
        if (*pp == c) { *pp = c->live_next; break; }
    ch = c->chunks;
    while (ch) { Chunk* n = ch->next; free(ch); ch = n; }
    free(c->reloc); free(c->targets); free(c->reloc_bits); free(c->consumed_bits); free(c->typeat); free(c->hostat);
    free(c->fix); free(c->arrs); free(c->pub); free(c->memo); free(c->ranges); free(c->ext); free(c);
}

static int ext_cmp(const void* a, const void* b);

void dat_trim(DatCtx* c)
{
    if (!c || c->trimmed) return;
    (void)dat_stats(c);   /* settle reloc_explained while the tables exist */
    free(c->reloc); free(c->targets); free(c->reloc_bits); free(c->consumed_bits); free(c->typeat); free(c->hostat);
    free(c->fix); free(c->arrs); free(c->pub); free(c->memo); free(c->ranges);
    c->reloc = NULL; c->targets = NULL; c->reloc_bits = NULL; c->consumed_bits = NULL; c->typeat = NULL; c->hostat = NULL;
    c->fix = NULL; c->arrs = NULL; c->pub = NULL; c->memo = NULL; c->ranges = NULL;
    c->nb_reloc = 0; c->ntargets = 0; c->nfix = c->cfix = 0; c->narrs = c->carrs = 0; c->nb_public = 0;
    c->memo_cap = c->memo_used = 0; c->nranges = c->cranges = 0;
    if (!c->ext_sorted && c->next) { qsort(c->ext, c->next, 2 * sizeof(uint32_t), ext_cmp); c->ext_sorted = 1; }
    c->trimmed = 1;
}

const uint8_t* dat_data(const DatCtx* c) { return c->data; }
uint32_t dat_data_size(const DatCtx* c) { return c->data_size; }

uint32_t dat_public(const DatCtx* c, const char* name)
{
    uint32_t i;
    for (i = 0; i < c->nb_public; i++)
        if (strcmp(c->symbols + c->pub[i * 2 + 1], name) == 0) return c->pub[i * 2];
    return 0xFFFFFFFFu;
}

/* ---- memo and ranges ---------------------------------------------------- */

static size_t memo_hash(uint32_t off, uint32_t tag) { return ((size_t)off * 2654435761u) ^ ((size_t)tag * 40503u); }

static MemoEntry* memo_find(DatCtx* c, uint32_t off, uint32_t tag, const DatType* t)
{
    size_t i = memo_hash(off, tag) & (c->memo_cap - 1);
    while (c->memo[i].dst) {
        if (c->memo[i].off == off && c->memo[i].tag == tag && c->memo[i].type == t) return &c->memo[i];
        i = (i + 1) & (c->memo_cap - 1);
    }
    return NULL;
}

static void memo_put(DatCtx* c, uint32_t off, uint32_t tag, const DatType* t, void* dst)
{
    size_t i;
    if ((c->memo_used + 1) * 2 > c->memo_cap) {
        MemoEntry* old = c->memo;
        size_t oc = c->memo_cap, k;
        c->memo_cap *= 2;
        c->memo = (MemoEntry*)calloc(c->memo_cap, sizeof(MemoEntry));
        c->memo_used = 0;
        for (k = 0; k < oc; k++) if (old[k].dst) memo_put(c, old[k].off, old[k].tag, old[k].type, old[k].dst);
        free(old);
    }
    i = memo_hash(off, tag) & (c->memo_cap - 1);
    while (c->memo[i].dst) i = (i + 1) & (c->memo_cap - 1);
    c->memo[i].off = off; c->memo[i].tag = tag; c->memo[i].type = t; c->memo[i].dst = dst;
    c->memo_used++;
}

static void range_add(DatCtx* c, uint32_t start, uint32_t len, const DatType* t)
{
    if (c->nranges == c->cranges) {
        c->cranges = c->cranges ? c->cranges * 2 : 1024;
        c->ranges = (Range*)realloc(c->ranges, c->cranges * sizeof(Range));
    }
    c->ranges[c->nranges].start = start; c->ranges[c->nranges].len = len; c->ranges[c->nranges].type = t;
    c->nranges++;
    c->ranges_sorted = 0;
}

static int range_cmp(const void* a, const void* b)
{
    const Range* x = (const Range*)a; const Range* y = (const Range*)b;
    return x->start < y->start ? -1 : x->start > y->start;
}

const char* dat_owner_of(const DatCtx* cc, uint32_t off, uint32_t* start)
{
    DatCtx* c = (DatCtx*)cc;
    long lo = 0, hi = (long)c->nranges - 1, best = -1, k;
    if (!c->ranges_sorted) { qsort(c->ranges, c->nranges, sizeof(Range), range_cmp); c->ranges_sorted = 1; }
    while (lo <= hi) {
        long mid = (lo + hi) / 2;
        if (c->ranges[mid].start <= off) { best = mid; lo = mid + 1; } else hi = mid - 1;
    }
    /* arrays and their elements overlap; scan back a little */
    for (k = best; k >= 0 && k > best - 64; k--) {
        if (off >= c->ranges[k].start && off < c->ranges[k].start + c->ranges[k].len) {
            if (start) *start = c->ranges[k].start;
            return c->ranges[k].type->name;
        }
    }
    return NULL;
}

/* ---- conversion --------------------------------------------------------- */

static void* convert_obj(DatCtx* c, const DatType* t, uint32_t off);
static void convert_fields(DatCtx* c, const DatType* t, uint32_t off, uint8_t* dst);

static int kind_width(int kind) { return kind <= DK_S8 ? 1 : kind <= DK_S16 ? 2 : 4; }

static void put_ptr(uint8_t* where, void* p)
{
    if (sizeof(void*) == 4) { uint32_t v = (uint32_t)(uintptr_t)p; memcpy(where, &v, 4); }
    else memcpy(where, &p, sizeof(void*));
}

static void write_scalar(DatCtx* c, const DatField* f, uint32_t off, uint8_t* dst)
{
    const uint8_t* s = c->data + off + f->file_off;
    int i;
    for (i = 0; i < f->n; i++) {
        switch (f->kind) {
        case DK_U8: case DK_S8: dst[f->host_off + i] = s[i]; break;
        case DK_U16: case DK_S16: { uint16_t v = be16(s + 2 * i); memcpy(dst + f->host_off + 2 * i, &v, 2); } break;
        default: { uint32_t v = be32(s + 4 * i); memcpy(dst + f->host_off + 4 * i, &v, 4); } break;
        }
    }
}

static int slot_is_reloc(const DatCtx* c, uint32_t slot) { return slot % 4 == 0 && slot + 4 <= c->data_size && bit(c->reloc_bits, slot / 4); }

/* Does the word at `slot` hold a pointer? An HSD archive says so in its relocation table; a flat file by being non-zero. */
static int slot_is_ptr(const DatCtx* c, uint32_t slot)
{
    if (c->flat) return slot + 4 <= c->data_size && be32(c->data + slot) != 0;
    return slot_is_reloc(c, slot);
}

/* Elements of `t` from tgt to the next pointer target (or the end of the data). */
static int extent_count(const DatCtx* c, uint32_t tgt, int elem_size)
{
    uint32_t lo = 0, hi = c->ntargets, end;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (c->targets[mid] > tgt) hi = mid; else lo = mid + 1;
    }
    end = lo < c->ntargets ? c->targets[lo] : c->data_size;
    return (int)((end - tgt) / (uint32_t)elem_size);
}

/* ---- blob extents (vertex arrays) ----------------------------------------------- */

static void ext_add(DatCtx* c, uint32_t off, uint32_t len)
{
    if (c->next == c->cext) {
        c->cext = c->cext ? c->cext * 2 : 256;
        c->ext = (uint32_t*)realloc(c->ext, c->cext * 2 * sizeof(uint32_t));
    }
    c->ext[c->next * 2] = off;
    c->ext[c->next * 2 + 1] = len;
    c->next++;
    c->ext_sorted = 0;
    c->st.extents++;
}

static int ext_cmp(const void* a, const void* b)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

size_t dat_blob_extent(const void* p)
{
    DatCtx* c;
    const uint8_t* q = (const uint8_t*)p;

    for (c = g_live; c; c = c->live_next) {
        size_t lo, hi;
        uint32_t off;
        if (q < c->data || q >= c->data + c->data_size) continue;
        if (!c->ext_sorted) { qsort(c->ext, c->next, 2 * sizeof(uint32_t), ext_cmp); c->ext_sorted = 1; }
        off = (uint32_t)(q - c->data);
        lo = 0; hi = c->next;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (c->ext[mid * 2] < off) lo = mid + 1; else hi = mid;
        }
        return lo < c->next && c->ext[lo * 2] == off ? c->ext[lo * 2 + 1] : 0;
    }
    return 0;
}

int dat_in_live_data(const void* p)
{
    const DatCtx* c;
    const uint8_t* q = (const uint8_t*)p;

    for (c = g_live; c; c = c->live_next)
        if (q >= c->data && q < c->data + c->data_size) return 1;
    return 0;
}

static const ArrRec* arr_starting_at(const DatCtx* c, const DatType* t, uint32_t off)
{
    size_t k;
    for (k = 0; k < c->narrs; k++)
        if (c->arrs[k].type == t && c->arrs[k].start == off) return &c->arrs[k];
    return NULL;
}

/*
 * Arrays of unknown length (vertex lists end in a sentinel element) can be shared by several owners in
 * overlapping ways: one list may be the tail of another. Reading a sentinel out of data that was already
 * converted in place would fail, so overlaps are resolved first:
 *   - a start inside an array converted earlier is an alias into it;
 *   - an array that runs into the start of one converted earlier takes its elements over.
 */
static void* convert_array(DatCtx* c, const DatType* t, uint32_t tgt, int n)
{
    void* out;
    const ArrRec* tail = NULL;
    int i, n_own, n_tail = 0;
    MemoEntry* m = memo_find(c, tgt, 2, t);
    size_t k;
    if (m) return m->dst;
    for (k = 0; k < c->narrs; k++) {
        const ArrRec* a = &c->arrs[k];
        if (a->type == t && tgt > a->start && tgt < a->start + a->n * t->file_size && (tgt - a->start) % t->file_size == 0)
            return (uint8_t*)a->dst + (size_t)((tgt - a->start) / t->file_size) * t->host_size;
    }
    if (n < 0) {
        n = 0;
        for (;;) {
            if (tgt + (uint64_t)(n + 1) * t->file_size > c->data_size) break;
            if (t->is_end && t->is_end(c->data + tgt + n * t->file_size)) { n++; break; }
            n++;
            if ((tail = arr_starting_at(c, t, tgt + (uint32_t)n * t->file_size)) != NULL) { n_tail = (int)tail->n; break; }
        }
    }
    n_own = n;
    n += n_tail;
    if (n <= 0 || tgt + (uint64_t)n * t->file_size > c->data_size) return NULL;
    if (c->depth >= DAT_MAX_DEPTH) { c->st.too_deep++; return NULL; }
    out = c->in_place ? (void*)(c->data + tgt) : arena_alloc(c, (size_t)n * t->host_size);
    memo_put(c, tgt, 2, t, out);
    if (c->narrs == c->carrs) { c->carrs = c->carrs ? c->carrs * 2 : 64; c->arrs = (ArrRec*)realloc(c->arrs, c->carrs * sizeof(ArrRec)); }
    c->arrs[c->narrs].start = tgt; c->arrs[c->narrs].n = (uint32_t)n; c->arrs[c->narrs].type = t; c->arrs[c->narrs].dst = out; c->narrs++;
    range_add(c, tgt, (uint32_t)n * t->file_size, t);
    c->depth++;
    if (c->depth > c->st.max_depth) c->st.max_depth = c->depth;
    for (i = 0; i < n_own; i++) {
        convert_fields(c, t, tgt + i * t->file_size, (uint8_t*)out + (size_t)i * t->host_size);
        c->st.objects++;
    }
    c->depth--;
    if (tail && !c->in_place) memcpy((uint8_t*)out + (size_t)n_own * t->host_size, tail->dst, (size_t)n_tail * t->host_size);
    return out;
}

static void convert_pointer(DatCtx* c, const DatField* f, uint32_t off, uint8_t* dst)
{
    uint32_t slot = off + f->file_off;
    uint32_t tgt = be32(c->data + slot);
    int rel = slot_is_ptr(c, slot);
    void* out = NULL;

    if (!rel) {
        if (tgt != 0) c->st.unrelocated_ptr++;
        put_ptr(dst + f->host_off, NULL);
        return;
    }
    if (c->flat) tgt -= c->base;   /* an absolute address; one below `base` wraps to a huge offset and is rejected below */
    setbit(c->consumed_bits, slot / 4);
    if (tgt >= c->data_size) { c->st.unrelocated_ptr++; put_ptr(dst + f->host_off, NULL); return; }

    switch (f->mode) {
    case DP_OBJ:
        out = convert_obj(c, f->target, tgt);
        break;
    case DP_OBJ_ARRAY:
        out = convert_array(c, f->target, tgt, f->count ? f->count(dst) : f->extent ? extent_count(c, tgt, f->target->file_size) : -1);
        break;
    case DP_PTR_ARRAY:
    case DP_PTR_ARRAY_OF_ARRAYS: {
        const DatType* t = f->target;
        uint32_t tag = f->mode == DP_PTR_ARRAY ? 3 : 4;
        MemoEntry* m = memo_find(c, tgt, tag, t);
        int n, i;
        if (m) { out = m->dst; break; }
        n = f->count ? f->count(dst) : -1;
        if (n < 0) {
            n = 0;
            while (tgt + (n + 1) * 4 <= c->data_size && (slot_is_ptr(c, tgt + n * 4) || be32(c->data + tgt + n * 4) != 0)) n++;
            n++; /* the NULL terminator */
        }
        if (n <= 0 || tgt + (uint64_t)n * 4 > c->data_size) { out = NULL; break; }
        out = c->in_place ? (void*)(c->data + tgt) : arena_alloc(c, (size_t)n * sizeof(void*));
        memo_put(c, tgt, tag, t, out);
        for (i = 0; i < n; i++) {
            uint32_t eslot = tgt + i * 4;
            uint32_t et = be32(c->data + eslot);
            void* ep = NULL;
            if (slot_is_ptr(c, eslot)) {
                setbit(c->consumed_bits, eslot / 4);
                if (et < c->data_size) {
                    if (f->mode == DP_PTR_ARRAY_OF_ARRAYS) ep = convert_array(c, t, et, -1);
                    else ep = t ? convert_obj(c, t, et) : (void*)(c->data + et);
                }
            } else if (et != 0) c->st.unrelocated_ptr++;
            put_ptr((uint8_t*)out + (size_t)i * sizeof(void*), ep);
        }
        break;
    }
    case DP_BLOB: {
        int n = f->count ? f->count(dst) : 0;
        out = c->data + tgt;
        c->st.blobs++;
        if (n > 0 && tgt + (uint64_t)n <= c->data_size) c->st.blob_bytes_known += (uint32_t)n;
        if (f->extent) ext_add(c, tgt, (uint32_t)extent_count(c, tgt, 1));
        break;
    }
    case DP_STRING:
        out = c->data + tgt;
        break;
    case DP_ID:
        /* resolved after the whole graph exists (dat_convert_root) */
        if (c->nfix == c->cfix) { c->cfix = c->cfix ? c->cfix * 2 : 256; c->fix = (Fixup*)realloc(c->fix, c->cfix * sizeof(Fixup)); }
        c->fix[c->nfix].slot = dst + f->host_off; c->fix[c->nfix].tgt = tgt; c->nfix++;
        out = c->data + tgt;
        break;
    default:
        c->st.untyped_ptr++;
        out = c->data + tgt;
        break;
    }
    put_ptr(dst + f->host_off, out);
}

static void convert_fields(DatCtx* c, const DatType* t, uint32_t off, uint8_t* dst)
{
    int i;
    /* pass 1: unconditional scalars, pass 2: conditional scalars, pass 3: pointers */
    for (i = 0; i < t->nfields; i++) {
        const DatField* f = &t->fields[i];
        uint32_t a, b, slot;
        if (f->kind == DK_PTR || f->cond) continue;
        write_scalar(c, f, off, dst);
        a = off + f->file_off;
        b = a + (uint32_t)f->n * (uint32_t)kind_width(f->kind);
        for (slot = a & ~3u; slot < b; slot += 4)
            if (slot_is_reloc(c, slot)) c->st.relocated_scalar++;
    }
    for (i = 0; i < t->nfields; i++) {
        const DatField* f = &t->fields[i];
        if (f->kind == DK_PTR || !f->cond) continue;
        if (f->cond(dst)) write_scalar(c, f, off, dst);
    }
    for (i = 0; i < t->nfields; i++) {
        const DatField* f = &t->fields[i];
        if (f->kind != DK_PTR) continue;
        if (f->cond && !f->cond(dst)) continue;
        convert_pointer(c, f, off, dst);
    }
}

static void* convert_obj(DatCtx* c, const DatType* t, uint32_t off)
{
    MemoEntry* m;
    uint8_t* dst;

    if ((uint64_t)off + t->file_size > c->data_size) return NULL;
    m = memo_find(c, off, 1, t);
    if (m) return m->dst;
    if (c->typeat[off / 4] && c->typeat[off / 4] != t) {
        c->st.reached_twice_as_different_type++;
        if (c->in_place) return c->data + off;   /* cannot convert twice in place */
    }
    if (c->depth >= DAT_MAX_DEPTH) { c->st.too_deep++; return NULL; }
    c->typeat[off / 4] = t;
    dst = c->in_place ? c->data + off : (uint8_t*)arena_alloc(c, t->host_size);
    memo_put(c, off, 1, t, dst);
    c->hostat[off / 4] = dst;
    range_add(c, off, t->file_size, t);
    c->st.objects++;
    c->depth++;
    if (c->depth > c->st.max_depth) c->st.max_depth = c->depth;
    convert_fields(c, t, off, dst);
    c->depth--;
    return dst;
}

void* dat_convert_root(DatCtx* c, const DatType* type, uint32_t off)
{
    void* r = convert_obj(c, type, off);
    size_t i;
    for (i = 0; i < c->nfix; i++) {
        uint32_t tgt = c->fix[i].tgt;
        void* h = c->in_place ? (void*)(c->data + tgt) : (c->hostat[tgt / 4] ? c->hostat[tgt / 4] : (void*)(c->data + tgt));
        put_ptr(c->fix[i].slot, h);
    }
    c->nfix = 0;
    return r;
}

const DatStats* dat_stats(const DatCtx* cc)
{
    DatCtx* c = (DatCtx*)cc;
    uint32_t n = 0, i;
    if (c->trimmed) return &c->st;   /* reloc_explained was settled by dat_trim */
    for (i = 0; i < c->nb_reloc; i++) {
        uint32_t o = c->reloc[i];
        if (o % 4 == 0 && o + 4 <= c->data_size && bit(c->consumed_bits, o / 4)) n++;
    }
    c->st.reloc_explained = n;
    return &c->st;
}

int dat_slot_explained(const DatCtx* c, uint32_t slot)
{
    if (!slot_is_reloc(c, slot)) return -1;
    return bit(c->consumed_bits, slot / 4);
}
uint32_t dat_reloc_count(const DatCtx* c) { return c->nb_reloc; }
uint32_t dat_reloc_at(const DatCtx* c, uint32_t i) { return c->reloc[i]; }

uint32_t dat_unexplained(const DatCtx* c, uint32_t* out, uint32_t max)
{
    uint32_t n = 0, i;
    for (i = 0; i < c->nb_reloc; i++) {
        uint32_t o = c->reloc[i];
        if (o % 4 == 0 && o + 4 <= c->data_size && bit(c->consumed_bits, o / 4)) continue;
        if (out && n < max) out[n] = o;
        n++;
    }
    return n;
}

void dat_type_tally(const DatCtx* cc, void (*fn)(const char*, uint32_t, uint32_t, void*), void* user)
{
    size_t i, k, nt = 0;
    const DatType* ty[128];
    uint32_t cnt[128], by[128];
    for (i = 0; i < cc->nranges; i++) {
        const Range* r = &cc->ranges[i];
        for (k = 0; k < nt && ty[k] != r->type; k++) {}
        if (k == nt && nt < 128) { ty[nt] = r->type; cnt[nt] = 0; by[nt] = 0; nt++; }
        if (k < nt) { cnt[k] += r->len / r->type->file_size; by[k] += r->len; }
    }
    for (k = 0; k < nt; k++) fn(ty[k]->name, cnt[k], by[k], user);
}

int dat_selfcheck(const DatType* const* types, int ntypes, int verbose)
{
    int bad = 0, i, k;
    for (i = 0; i < ntypes; i++) {
        const DatType* t = types[i];
        if (sizeof(void*) == 4 && t->file_size != t->host_size) {
            printf("  selfcheck: %s file size 0x%X != host size 0x%X\n", t->name, t->file_size, t->host_size);
            bad++;
        }
        for (k = 0; k < t->nfields; k++) {
            const DatField* f = &t->fields[k];
            int w = f->kind == DK_PTR ? 4 : kind_width(f->kind) * f->n;
            if (sizeof(void*) == 4 && f->file_off != f->host_off) {
                printf("  selfcheck: %s.%s file offset 0x%X != host offset 0x%X\n", t->name, f->name, f->file_off, f->host_off);
                bad++;
            }
            if (f->file_off + w > t->file_size) {
                printf("  selfcheck: %s.%s ends past the struct (0x%X + %d > 0x%X)\n", t->name, f->name, f->file_off, w, t->file_size);
                bad++;
            }
        }
        if (verbose) printf("  type %-18s file 0x%03X host 0x%03X fields %d\n", t->name, t->file_size, t->host_size, t->nfields);
    }
    return bad;
}

static void dig_mix(uint64_t* h, uint64_t v) { *h ^= v + 0x9E3779B97F4A7C15ull + (*h << 6) + (*h >> 2); }

/*
 * A pointer into the data or into the converted structs hashes as its offset, anything else as it is, so the value
 * does not depend on where the allocator put things. The converted structs are the arena chunks in allocation order
 * (host layout) or, converting in place, the data itself.
 */
uint64_t dat_digest(const DatCtx* c)
{
    uint64_t h = 1469598103934665603ull;
    uint64_t dlo = (uint64_t)(uintptr_t)c->data, dhi = dlo + c->data_size;

    if (c->in_place || c->flat) {
        uint32_t off;
        for (off = 0; off + 4 <= c->data_size; off += 4) {
            uint32_t w;
            memcpy(&w, c->data + off, 4);
            dig_mix(&h, (w >= dlo && w < dhi) ? 0xDA7A000000000000ull | (w - dlo) : w);
        }
    }
    if (!c->in_place) {
        const Chunk* ch;
        const Chunk** order;
        uint64_t* base;
        size_t n = 0, i, acc = 0;
        for (ch = c->chunks; ch; ch = ch->next) n++;
        order = (const Chunk**)malloc((n ? n : 1) * sizeof(*order));
        base = (uint64_t*)malloc((n ? n : 1) * sizeof(*base));
        for (ch = c->chunks, i = n; ch; ch = ch->next) order[--i] = ch;   /* oldest first */
        for (i = 0; i < n; i++) { base[i] = acc; acc += order[i]->used; }
        for (i = 0; i < n; i++) {
            size_t off, k;
            for (off = 0; off + 8 <= order[i]->used; off += 8) {
                uint64_t w;
                int hit = 0;
                memcpy(&w, order[i]->mem + off, 8);
                if (w >= dlo && w < dhi) { dig_mix(&h, 0xDA7A000000000000ull | (w - dlo)); continue; }
                for (k = 0; k < n; k++) {
                    uint64_t lo = (uint64_t)(uintptr_t)order[k]->mem;
                    if (w >= lo && w < lo + order[k]->used) { dig_mix(&h, 0xA4E7A00000000000ull | (base[k] + (w - lo))); hit = 1; break; }
                }
                if (!hit) dig_mix(&h, w);
            }
        }
        free(order);
        free(base);
    }
    return h;
}
