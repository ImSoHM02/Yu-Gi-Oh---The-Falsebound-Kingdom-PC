/*
 * Aurora's starter pipeline cache (port/docs/pipeline-seed.md).
 *
 * Aurora merges initial_pipeline_cache.db from its resources path (the program's folder: SDL_GetBasePath, so a shortcut or a command
 * line from another folder finds it too) into the player's pipeline_cache.db at start and compiles every listed pipeline in the
 * background. The port takes no part in that; it only keeps what Aurora logs about the file so that the self test can check it.
 */
#include "port_pipeline_seed.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <aurora/gfx.h>

/* The longest a frame waits for the pipelines its draws need (pipeline-seed.md "Waiting for a frame's pipelines"): a cold first start
 * reaches a duel or a map while the warm-up still compiles; without the wait the first frames of the scene miss whatever needs a
 * pipeline that is not ready (the floor, a monster, the menu's bars). */
#define PIPELINE_WAIT_MS 500

void port_pipeline_wait_configure(void)
{
    const char* env = getenv("PORT_PIPELINE_WAIT_MS");
    int ms = env != NULL && env[0] != '\0' ? atoi(env) : PIPELINE_WAIT_MS;

    if (ms < 0) {
        ms = 0;
    }
    aurora_set_pipeline_wait((uint32_t)ms);
    if (env != NULL) {
        printf("[gpu] a frame waits up to %d ms for the pipelines its draws need (PORT_PIPELINE_WAIT_MS)\n", ms);
    }
}

enum { SEED_UNKNOWN, SEED_MERGED, SEED_MISSING, SEED_REFUSED };

static int seed_state = SEED_UNKNOWN;
static unsigned seed_merged, seed_skipped;
static char seed_path[512];

static void keep_path(const char* message)
{
    const char* a = strchr(message, '\'');
    const char* b = a != NULL ? strchr(a + 1, '\'') : NULL;
    size_t n;

    if (b == NULL) {
        return;
    }
    n = (size_t)(b - a - 1);
    if (n >= sizeof(seed_path)) {
        n = sizeof(seed_path) - 1;
    }
    memcpy(seed_path, a + 1, n);
    seed_path[n] = '\0';
}

void port_pipeline_seed_configure(AuroraConfig* config)
{
    /* Test hook: PORT_PIPELINE_SEED=0 points Aurora's resources path at a folder that does not exist, so the seed is not merged
     * (make_pipeline_seed.py records the pipelines a run really draws with; the cold-cache measurements compare with and without). */
    const char* env = getenv("PORT_PIPELINE_SEED");
    static char path[512];
    const char* base;

    if (env == NULL || strcmp(env, "0") != 0) {
        return;
    }
    base = SDL_GetBasePath();
    snprintf(path, sizeof(path), "%sno-pipeline-seed/", base != NULL ? base : "");
    config->resourcesPath = path;
    printf("[gpu] starter pipeline cache off (PORT_PIPELINE_SEED=0)\n");
}

void port_pipeline_seed_note(const char* module, const char* message)
{
    const char* p;

    if (module == NULL || message == NULL || strcmp(module, "aurora::gfx::pipeline_cache") != 0) {
        return;
    }
    /* pipeline_cache.cpp, seed_pipeline_cache / open_pipeline_cache_seed_db */
    if (strncmp(message, "Seeded pipeline cache from '", 28) == 0) {
        keep_path(message);
        p = strstr(message, "' (");
        if (p != NULL && sscanf(p, "' (%u rows merged, %u rows skipped)", &seed_merged, &seed_skipped) == 2) {
            seed_state = SEED_MERGED;
        }
    } else if (strncmp(message, "No bundled initial pipeline cache found at '", 44) == 0) {
        keep_path(message);
        seed_state = SEED_MISSING;
    } else if (strstr(message, "undled pipeline cache") != NULL) { /* a schema mismatch or an unreadable file */
        keep_path(message);
        seed_state = SEED_REFUSED;
    }
}

int port_selftest_pipeline_seed(void)
{
    const char* base = SDL_GetBasePath();
    int ok_found = seed_state == SEED_MERGED;
    int ok_rows = ok_found && seed_merged > 0 && seed_skipped == 0;
    int ok_place = base != NULL && seed_path[0] != '\0' && strncmp(seed_path, base, strlen(base)) == 0;
    int failures = 0;

    printf("[selftest] %s: the starter pipeline cache was merged at start (%s; %u rows, %u skipped)\n", ok_rows ? "PASS" : "FAIL",
           seed_state == SEED_MERGED    ? "merged"
           : seed_state == SEED_MISSING ? "not found"
           : seed_state == SEED_REFUSED ? "refused by Aurora"
                                        : "no word from Aurora",
           seed_merged, seed_skipped);
    failures += !ok_rows;
    printf("[selftest] %s: it was read from the program's folder (%s)\n", ok_place ? "PASS" : "FAIL", seed_path);
    failures += !ok_place;
    return failures;
}
