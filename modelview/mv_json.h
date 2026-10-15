/* A small JSON reader (the glTF importer's): a tree of values, numbers as double. */
#ifndef MV_JSON_H
#define MV_JSON_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { MJ_NULL, MJ_BOOL, MJ_NUM, MJ_STR, MJ_ARR, MJ_OBJ } MjType;

typedef struct MjVal {
    MjType t;
    double num;
    char* str;            /* MJ_STR */
    struct MjVal* items;  /* MJ_ARR / MJ_OBJ values */
    char** keys;          /* MJ_OBJ keys */
    int n;
} MjVal;

/* Parses `text` (len bytes). NULL and a message (with the byte offset) on failure. */
MjVal* mj_parse(const char* text, size_t len, char* err, int err_size);
void mj_free(MjVal* v);

const MjVal* mj_get(const MjVal* obj, const char* key);   /* NULL if absent or not an object */
const MjVal* mj_at(const MjVal* arr, int i);              /* NULL if out of range */
int mj_len(const MjVal* arr);                              /* 0 unless an array */
double mj_num(const MjVal* v, double def);
int mj_int(const MjVal* v, int def);
const char* mj_str(const MjVal* v, const char* def);

#ifdef __cplusplus
}
#endif

#endif
