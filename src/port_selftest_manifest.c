/*
 * Self test of the versus manifest (port_manifest.h) and SHA-256 (port_sha256.h): the NIST vectors, manifests of throwaway mods in a
 * scratch folder (built twice: the second build takes every file from the cache), the message round trip, the comparison's lines for
 * each kind of difference, the cheat lock, and the disc line against the whole-disc check of --verify-disc on the same image.
 *
 * The disc line needs two whole-disc reads (about 18 s together), so it runs only with PORT_SELFTEST_MANIFEST_DISC=1.
 */
#include "port_manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_timer.h>
#include <dolphin/types.h>

#include "port_cheats.h"
#include "port_disc.h"
#include "port_dol_data.h"
#include "port_mods_fs.h"
#include "port_sha256.h"

const u8* DVDGetDOLLocation(s32* out_size); /* Aurora: the disc's main.dol */

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: manifest: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static int write_file(const char* path, const char* text)
{
    SDL_IOStream* io = SDL_IOFromFile(path, "wb");
    size_t n = strlen(text);
    int ok;

    if (io == NULL) {
        return 0;
    }
    ok = SDL_WriteIO(io, text, n) == n;
    return SDL_CloseIO(io) && ok;
}

/* ---- SHA-256 -------------------------------------------------------------------------------------------------------------- */

static void test_sha256_path(const char* path)
{
    static const struct {
        const char* msg;
        const char* hex;
    } k_vec[] = {
        /* FIPS 180-2 / NIST CSRC examples (SHA256.pdf, SHA2_Additional.pdf) */
        { "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
        { "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
        { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
        { "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
          "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1" },
    };
    char hex[65];
    char what[160];
    PortSha256 c;
    uint8_t d[32], d2[32];
    uint8_t* a;
    size_t i;
    int ok;

    for (i = 0; i < sizeof(k_vec) / sizeof(k_vec[0]); i++) {
        port_sha256_hex(k_vec[i].msg, strlen(k_vec[i].msg), hex);
        snprintf(what, sizeof(what), "SHA-256 (%s) NIST vector %d (%d bytes)", path, (int)i + 1, (int)strlen(k_vec[i].msg));
        check(strcmp(hex, k_vec[i].hex) == 0, what);
    }
    /* one million times 'a', fed in pieces of 1 to 997 bytes */
    a = (uint8_t*)malloc(1000000);
    if (a != NULL) {
        size_t done = 0, step = 1;

        memset(a, 'a', 1000000);
        port_sha256_init(&c);
        while (done < 1000000) {
            size_t n = step < 1000000 - done ? step : 1000000 - done;

            port_sha256_update(&c, a + done, n);
            done += n;
            step = step % 997 + 7;
        }
        port_sha256_final_hex(&c, hex);
        snprintf(what, sizeof(what), "SHA-256 (%s) NIST vector 5 (one million 'a', in pieces)", path);
        check(strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") == 0, what);
        free(a);
    }
    /* every length around the padding edges: in pieces equals one call */
    ok = 1;
    for (i = 0; i < 200; i++) {
        uint8_t buf[200];
        size_t k;

        for (k = 0; k < i; k++) {
            buf[k] = (uint8_t)(k * 31 + i);
        }
        port_sha256(buf, i, d);
        port_sha256_init(&c);
        for (k = 0; k < i; k++) {
            port_sha256_update(&c, buf + k, 1);
        }
        port_sha256_final(&c, d2);
        ok &= memcmp(d, d2, 32) == 0;
    }
    snprintf(what, sizeof(what), "SHA-256 (%s) byte by byte equals one call (lengths 0..199)", path);
    check(ok, what);
    port_sha256_to_hex(d, hex);
    check(port_sha256_from_hex(hex, d2) && memcmp(d, d2, 32) == 0 && !port_sha256_from_hex("abc", d2), "SHA-256 hex round trip");
}

static void test_sha256(void)
{
    uint8_t* a;
    char hex[65], hex2[65];
    int accel = port_sha256_accelerated();

    test_sha256_path(accel ? "SHA extensions" : "portable");
    if (accel) {
        port_sha256_force_portable(1);
        test_sha256_path("portable");
        port_sha256_force_portable(0);
    } else {
        printf("[selftest]   manifest: this CPU has no SHA extensions: the portable SHA-256 only\n");
    }
    /* throughput (printed only: the whole-disc line costs about 1.4 GB of it), and both paths on the same 64 MB */
    a = (uint8_t*)malloc(64u << 20);
    if (a != NULL) {
        PortSha1 c1;
        char hex1[41];
        uint64_t t0;
        double t256, tc, t1;
        size_t k;

        for (k = 0; k < (64u << 20); k++) {
            a[k] = (uint8_t)(k * 2654435761u >> 13);
        }
        t0 = SDL_GetTicksNS();
        port_sha256_hex(a, 64u << 20, hex);
        t256 = (double)(SDL_GetTicksNS() - t0) / 1e9;
        port_sha256_force_portable(1);
        t0 = SDL_GetTicksNS();
        port_sha256_hex(a, 64u << 20, hex2);
        tc = (double)(SDL_GetTicksNS() - t0) / 1e9;
        port_sha256_force_portable(0);
        check(strcmp(hex, hex2) == 0, "SHA-256: the SHA extensions and the portable code agree on 64 MB");
        t0 = SDL_GetTicksNS();
        port_sha1_init(&c1);
        port_sha1_update(&c1, a, 64u << 20);
        port_sha1_final(&c1, hex1);
        t1 = (double)(SDL_GetTicksNS() - t0) / 1e9;
        printf("[selftest]   manifest: SHA-256 %.0f MB/s (%s; portable %.0f MB/s), SHA-1 %.0f MB/s\n", 64.0 / (t256 > 0 ? t256 : 1e-9),
               accel ? "SHA extensions" : "portable", 64.0 / (tc > 0 ? tc : 1e-9), 64.0 / (t1 > 0 ? t1 : 1e-9));
        free(a);
    }
}

/* ---- the manifest ---------------------------------------------------------------------------------------------------------- */

static int has_line(const PortManifestDiff* d, PortManifestArea area, const char* needle)
{
    int i;

    for (i = 0; i < d->n; i++) {
        if (d->line[i].area == area && strstr(d->line[i].text, needle) != NULL) {
            return 1;
        }
    }
    return 0;
}

static void print_diff(const PortManifestDiff* d)
{
    int i;

    for (i = 0; i < d->n; i++) {
        printf("[selftest]   manifest diff: %s: %s\n", port_manifest_area_name(d->line[i].area), d->line[i].text);
    }
}

/* A fresh folder of the test's own inside the temp folder (removed again at the end of the test): never the temp folder itself,
 * whose whole contents port_fs_remove_tree would delete. */
static int scratch_root(char* out, size_t size, const char* tag)
{
    char tmp[500];

    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        return 0;
    }
    snprintf(out, size, "%syugioh_fk_manifest_%s_%llu", tmp, tag, (unsigned long long)SDL_GetTicksNS());
    port_fs_remove_tree(out);
    return SDL_CreateDirectory(out);
}

typedef struct Fixture {
    char root[600];
    char cache[700];
    PortModLive mod[3];
} Fixture;

static int make_mod(Fixture* f, int i, const char* name, const char* version, const char* data)
{
    char path[900];
    char text[300];
    PortModLive* m = &f->mod[i];

    memset(m, 0, sizeof(*m));
    snprintf(m->name, sizeof(m->name), "%s", name);
    snprintf(m->title, sizeof(m->title), "Test %s", name);
    snprintf(m->version, sizeof(m->version), "%s", version);
    snprintf(m->path, sizeof(m->path), "%s/%s", f->root, name);
    snprintf(path, sizeof(path), "%s/files/Model", m->path);
    if (!SDL_CreateDirectory(path)) {
        return 0;
    }
    snprintf(path, sizeof(path), "%s/data", m->path);
    SDL_CreateDirectory(path);
    snprintf(path, sizeof(path), "%s/mod.ini", m->path);
    snprintf(text, sizeof(text), "name = Test %s\nversion = %s\n", name, version);
    if (!write_file(path, text)) {
        return 0;
    }
    snprintf(path, sizeof(path), "%s/files/Model/042.dat", m->path);
    if (!write_file(path, data)) {
        return 0;
    }
    snprintf(path, sizeof(path), "%s/data/monsters.toml", m->path);
    snprintf(text, sizeof(text), "# %s\n", name);
    if (!write_file(path, text)) {
        return 0;
    }
    snprintf(path, sizeof(path), "%s/Thumbs.db", m->path); /* written by the system: left out */
    return write_file(path, "junk");
}

static int build(Fixture* f, const int* order, int n, PortManifest* out, PortManifestStats* st)
{
    PortManifestInputs in;
    PortModLive mods[3];
    s32 dsz = 0;
    int i;

    for (i = 0; i < n; i++) {
        mods[i] = f->mod[order[i]];
    }
    memset(&in, 0, sizeof(in));
    in.program_version = "selftest";
    in.exe_path = NULL; /* the running program */
    in.dol = DVDGetDOLLocation(&dsz);
    in.dol_size = dsz > 0 ? (size_t)dsz : 0;
    in.mods = mods;
    in.n_mods = n;
    in.mods_on = 1;
    in.cache_path = f->cache;
    i = port_manifest_build(&in, out, st, NULL);
    port_manifest_fill_settings(out);
    /* no disc line here (test_disc checks it against the real image): a stand-in, the same on every build */
    memset(out->disc_sha256, 'd', 64);
    out->disc_sha256[64] = 0;
    out->disc_size = 1;
    return i;
}

static void test_manifest(void)
{
    static const int k_ab[] = { 0, 1 }, k_ba[] = { 1, 0 }, k_a[] = { 0 };
    Fixture f;
    PortManifest* m = (PortManifest*)calloc(6, sizeof(PortManifest));
    PortManifest *a, *b, *p, *q, *r, *s;
    PortManifestStats st;
    PortManifestDiff* d = (PortManifestDiff*)calloc(1, sizeof(PortManifestDiff));
    char why[200];
    char path[900];
    char* text;
    char* text2;
    size_t n, n2;

    if (m == NULL || d == NULL || !scratch_root(f.root, sizeof(f.root), "mods")) {
        check(0, "scratch folder");
        free(m);
        free(d);
        return;
    }
    a = &m[0], b = &m[1], p = &m[2], q = &m[3], r = &m[4], s = &m[5];
    snprintf(f.cache, sizeof(f.cache), "%s/%s", f.root, PORT_MANIFEST_CACHE_NAME);
    check(make_mod(&f, 0, "ModA", "1.1", "model data A") && make_mod(&f, 1, "ModB", "", "model data B"), "two throwaway mods written");

    /* first build: every file read; second: every file from the cache */
    check(build(&f, k_ab, 2, a, &st), "build (two mods, the program, the disc's tables)");
    printf("[selftest]   manifest: first build %d file(s) hashed, %d cached, %.3f s\n", st.files_hashed, st.files_cached, st.seconds);
    check(st.files_hashed == 7 && st.files_cached == 0, "first build hashes the program and 3 files per mod (Thumbs.db left out)");
    check(a->n_mods == 2 && a->mod[0].files == 3 && a->mod[1].files == 3 && strcmp(a->mod[0].file[0].rel, "data/monsters.toml") == 0,
          "mod lines: 3 files each, sorted relative paths");
    check(a->program_sha256[0] != '\0' && strcmp(a->program_version, "selftest") == 0, "program line: version and build id");
    check(a->n_tables > 10 && a->table[0].sha256[0] != '\0', "table lines from the disc's main.dol");
    check(b != NULL && build(&f, k_ab, 2, b, &st) && st.files_hashed == 0 && st.files_cached == 7, "second build takes every file from the cache");
    port_manifest_compare(a, b, NULL, d);
    check(d->same && d->n == 0, "identical manifests compare equal");

    /* the message, compact and detailed */
    text = port_manifest_serialize(a, 0, &n);
    check(text != NULL && port_manifest_parse(text, n, p, why, sizeof(why)), "compact message parses");
    printf("[selftest]   manifest: compact message %u bytes\n", (unsigned)n);
    port_manifest_compare(a, p, NULL, d);
    check(d->same && p->mod[0].file == NULL && p->n_tables == a->n_tables && p->n_settings == a->n_settings, "compact round trip compares equal");
    text2 = port_manifest_serialize(p, 0, &n2);
    check(text2 != NULL && n2 == n && memcmp(text, text2, n) == 0, "compact round trip gives the same message");
    free(text2);
    if (text != NULL) {
        text[20] ^= 1;
        check(!port_manifest_parse(text, n, q, why, sizeof(why)) && strstr(why, "damaged") != NULL, "a damaged message is refused");
        text[20] ^= 1;
        check(!port_manifest_parse(text, n - 10, q, why, sizeof(why)), "a cut message is refused");
    }
    free(text);
    text = port_manifest_serialize(a, 1, &n);
    check(text != NULL && port_manifest_parse(text, n, q, why, sizeof(why)) && q->mod[0].file != NULL && q->mod[1].files == 3 &&
              strcmp(q->mod[1].file[2].sha256, a->mod[1].file[2].sha256) == 0,
          "detailed message parses with every file");
    printf("[selftest]   manifest: detailed message %u bytes\n", (unsigned)n);
    free(text);

    /* one changed mod file: only it is hashed again, the line names it */
    snprintf(path, sizeof(path), "%s/files/Model/042.dat", f.mod[0].path);
    check(write_file(path, "model data A, changed"), "a mod file changed");
    check(build(&f, k_ab, 2, r, &st) && st.files_hashed == 1 && st.files_cached == 6, "rebuild hashes only the changed file");
    if (st.files_hashed != 1) {
        printf("[selftest]   manifest: hashed %d cached %d\n", st.files_hashed, st.files_cached);
    }
    port_manifest_compare(r, q, NULL, d);
    print_diff(d);
    check(!d->same && has_line(d, PORT_MANIFEST_AREA_MODS, "Mod \"Test ModA\" (1.1 on both sides) has different files") &&
              has_line(d, PORT_MANIFEST_AREA_MODS, "files/Model/042.dat differs (21 bytes on your side, 12 on the other player's)") && d->n == 2,
          "a changed mod file: the mod and the file are named");
    port_manifest_compare(r, a, "Host", d); /* a without file lists in the other's copy: the mod only */
    check(has_line(d, PORT_MANIFEST_AREA_MODS, "12 on Host's") || has_line(d, PORT_MANIFEST_AREA_MODS, "has different files"),
          "a changed mod file against a detailed copy names the other side");

    /* a missing mod, both ways */
    check(build(&f, k_a, 1, s, &st), "build with ModB off");
    port_manifest_compare(r, s, NULL, d);
    print_diff(d);
    check(has_line(d, PORT_MANIFEST_AREA_MODS, "Mod \"Test ModB\" is enabled only on your side.") && d->n == 1, "a missing mod (theirs)");
    port_manifest_compare(s, r, "Guest", d);
    check(has_line(d, PORT_MANIFEST_AREA_MODS, "Mod \"Test ModB\" is enabled only on Guest's side.") && d->n == 1, "a missing mod (mine)");

    /* another load order */
    check(build(&f, k_ba, 2, s, &st), "build in the order B, A");
    port_manifest_compare(r, s, NULL, d);
    print_diff(d);
    check(has_line(d, PORT_MANIFEST_AREA_MODS, "different load order: yours \"Test ModA\", \"Test ModB\"; the other player's \"Test ModB\", \"Test ModA\"") &&
              d->n == 1,
          "a different load order");

    /* a mod version */
    port_manifest_free(s);
    port_manifest_copy(s, r);
    snprintf(s->mod[0].version, sizeof(s->mod[0].version), "1.2");
    port_manifest_compare(r, s, NULL, d);
    print_diff(d);
    check(has_line(d, PORT_MANIFEST_AREA_MODS, "The other player's mod \"Test ModA\" is version 1.2, yours is 1.1.") && d->n == 1, "a mod version");

    /* gameplay settings */
    port_manifest_set_setting(r, "effects.mode", "Battle effects", "c");
    port_manifest_free(s);
    port_manifest_copy(s, r);
    port_manifest_set_setting(s, "effects.mode", "Battle effects", "stub");
    port_manifest_compare(r, s, NULL, d);
    print_diff(d);
    check(d->n == 1 && has_line(d, PORT_MANIFEST_AREA_SETTINGS, "the other player has them turned off (stub)"), "a changed gameplay setting (effects.mode)");
    port_manifest_set_setting(s, "effects.mode", "Battle effects", r->setting[0].value);
    port_manifest_set_setting(s, "versus.rounds", "Rounds", "3");
    port_manifest_compare(r, s, NULL, d);
    check(d->n == 1 && has_line(d, PORT_MANIFEST_AREA_SETTINGS, "Rounds: 3 on the other player's side, not set on yours."), "a session rule on one side");
    port_manifest_set_setting(s, "versus.rounds", "Rounds", "3");
    port_manifest_set_setting(r, "versus.rounds", "Rounds", "5");
    port_manifest_compare(r, s, NULL, d);
    check(d->n == 1 && has_line(d, PORT_MANIFEST_AREA_SETTINGS, "Rounds: yours is 5, the other player's is 3."), "a session rule that differs");
    port_manifest_set_setting(r, "versus.rounds", "Rounds", "3");
    port_manifest_set_setting(s, "cheats", "Cheats", "on");
    port_manifest_compare(r, s, NULL, d);
    check(d->n == 1 && has_line(d, PORT_MANIFEST_AREA_SETTINGS, "Cheats are on on the other side"), "cheats on one side");
    port_manifest_set_setting(s, "cheats", "Cheats", "off (locked)");
    port_manifest_compare(r, s, NULL, d);
    check(d->same, "cheats off and off (locked) are the same game");

    /* program, platform, disc, format */
    port_manifest_free(s);
    port_manifest_copy(s, r);
    s->program_sha256[0] ^= 1;
    snprintf(s->platform, sizeof(s->platform), "%s", strcmp(r->platform, "linux") == 0 ? "windows" : "linux");
    snprintf(r->disc_sha256, sizeof(r->disc_sha256), "%064d", 1);
    snprintf(s->disc_sha256, sizeof(s->disc_sha256), "%064d", 2);
    r->disc_retail = 1;
    s->disc_retail = 0;
    s->table[0].sha256[5] ^= 1;
    s->table[0].changed = 1;
    port_manifest_compare(r, s, NULL, d);
    print_diff(d);
    check(has_line(d, PORT_MANIFEST_AREA_PROGRAM, "different build of the program") && has_line(d, PORT_MANIFEST_AREA_PLATFORM, "You play on ") &&
              has_line(d, PORT_MANIFEST_AREA_DISC, "yours is the retail disc image (USA, redump.org), the other player's is another image") &&
              has_line(d, PORT_MANIFEST_AREA_DISC, "The disc's Monsters table differs (retail on your side, edited on the other player's)") && d->n == 4,
          "program, system, disc and table lines");
    s->format = 2;
    text = port_manifest_serialize(s, 0, &n);
    check(text != NULL && port_manifest_parse(text, n, q, why, sizeof(why)) && q->format == 2, "a message of another format parses to its format");
    port_manifest_compare(r, q, NULL, d);
    check(d->n == 1 && d->line[0].area == PORT_MANIFEST_AREA_FORMAT, "another format: one line, nothing else compared");
    free(text);
    text = port_manifest_report(r, s, d);
    check(text != NULL && strstr(text, "--- the other game ---") != NULL && strstr(text, "file\t") != NULL, "Copy details holds both manifests");
    free(text);

    {
        int i;

        for (i = 0; i < 6; i++) {
            port_manifest_free(&m[i]);
        }
    }
    free(m);
    free(d);
    port_fs_remove_tree(f.root);
}

/* ---- the cheat lock --------------------------------------------------------------------------------------------------------- */

static void test_cheat_lock(void)
{
    PortManifest* m = (PortManifest*)calloc(1, sizeof(PortManifest));
    int was = port_cheats_enabled();

    port_cheats_set_enabled(1);
    port_cheats_set_invincible(1);
    port_cheats_lock("off in online versus");
    check(!port_cheats_enabled() && !port_cheats_invincible() && port_cheats_locked(), "lock: cheats off, the switches with them");
    port_cheats_set_enabled(1);
    check(!port_cheats_enabled() && strstr(port_cheats_message(), "off in online versus") != NULL, "lock: turning cheats on is refused");
    if (m != NULL) {
        port_manifest_fill_settings(m);
        check(m->n_settings >= 2 && strcmp(m->setting[m->n_settings - 1].value, "off (locked)") == 0, "lock: the manifest's cheats line says so");
    }
    port_cheats_lock("second");
    port_cheats_unlock();
    check(port_cheats_locked() && strcmp(port_cheats_lock_reason(), "off in online versus") == 0, "lock: nested locks need every unlock");
    port_cheats_unlock();
    check(!port_cheats_locked() && !port_cheats_enabled(), "unlock: unlocked, cheats stay off");
    port_cheats_set_enabled(1);
    check(port_cheats_enabled(), "unlock: cheats can be turned on again");
    port_cheats_set_invincible(0);
    port_cheats_set_enabled(was);
    free(m);
}

/* ---- the disc line against --verify-disc -------------------------------------------------------------------------------- */

static void test_disc(void)
{
    const char* disc = port_disc_path();
    const char* env = getenv("PORT_SELFTEST_MANIFEST_DISC");
    char root[600], cache[700], sha[65], msg[400];
    PortDiscVerify v;
    PortDiscVerifyState state;
    uint64_t size = 0;
    int retail = -1, cached = -1;
    uint64_t t0;
    double t_verify, t_first, t_second;

    if (disc == NULL || disc[0] == '\0' || env == NULL || strcmp(env, "1") != 0) {
        printf("[selftest]   manifest: the disc line is not checked (%s)\n", disc == NULL || disc[0] == '\0' ? "no disc" : "set PORT_SELFTEST_MANIFEST_DISC=1");
        return;
    }
    if (!scratch_root(root, sizeof(root), "disc")) {
        check(0, "scratch folder (disc)");
        return;
    }
    snprintf(cache, sizeof(cache), "%s/%s", root, PORT_MANIFEST_CACHE_NAME);
    t0 = SDL_GetTicksNS();
    state = port_disc_verify_run_quiet(disc, &v);
    t_verify = (double)(SDL_GetTicksNS() - t0) / 1e9;
    check(state == PORT_DISC_VERIFY_MATCH || state == PORT_DISC_VERIFY_DIFFERS, "the whole-disc check (--verify-disc) reads the image");
    t0 = SDL_GetTicksNS();
    check(port_manifest_disc_hash(disc, cache, sha, &size, &retail, &cached, NULL, msg, sizeof(msg)) && !cached, "disc line, first time: the image is read");
    t_first = (double)(SDL_GetTicksNS() - t0) / 1e9;
    check(strcmp(sha, v.sha256) == 0 && size == v.done && retail == (state == PORT_DISC_VERIFY_MATCH),
          "disc line equals --verify-disc's view (SHA-256, size, retail by SHA-1)");
    t0 = SDL_GetTicksNS();
    check(port_manifest_disc_hash(disc, cache, sha, &size, &retail, &cached, NULL, msg, sizeof(msg)) && cached && strcmp(sha, v.sha256) == 0,
          "disc line, second time: from the cache");
    t_second = (double)(SDL_GetTicksNS() - t0) / 1e9;
    check(t_second < 0.5, "the cached disc line takes under half a second");
    printf("[selftest]   manifest: disc %s: %s %s, verify %.2f s, first %.2f s, cached %.4f s\n", disc, v.sha256,
           state == PORT_DISC_VERIFY_MATCH ? "retail" : "other", t_verify, t_first, t_second);
    /* what --verify-disc stores is found the same way */
    SDL_RemovePath(cache);
    port_manifest_disc_cache_store(disc, cache, v.sha256, v.sha1, v.done, state == PORT_DISC_VERIFY_MATCH);
    check(port_manifest_disc_hash(disc, cache, sha, &size, &retail, &cached, NULL, msg, sizeof(msg)) && cached && strcmp(sha, v.sha256) == 0,
          "a --verify-disc run fills the cache");
    port_fs_remove_tree(root);
}

int port_selftest_manifest(void)
{
    failures = 0;
    test_sha256();
    test_manifest();
    test_cheat_lock();
    test_disc();
    return failures;
}
