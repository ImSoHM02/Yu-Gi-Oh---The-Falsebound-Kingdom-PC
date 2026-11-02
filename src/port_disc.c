/*
 * The game disc: picking it, the header check, the whole-image check. See port_disc.h.
 */
#include "port_disc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_atomic.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_mutex.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_thread.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <aurora/dvd.h>

#ifdef PORT_HAVE_NOD
#include <nod.h>
#endif

#include "port_dol_data.h"
#include "port_sha256.h"
#include "port_events.h"
#include "port_settings.h"
#include "win_console.h"

#define BOX_TITLE "Yu-Gi-Oh! The Falsebound Kingdom"
#define PATH_MAX_LEN 1024

static const PortSettingDef k_disc_settings[] = {
    { "disc.path", PORT_SETTING_STRING, "Disc", "Disc image", 0, 0, "", 0, 0, 0, 0, NULL,
      "the GameCube disc image (USA, GYFEA4) the game starts with when neither --disc nor YUGIOH_DISC names one; written when an image "
      "is picked in the start-up dialog or with Change disc... on the Help tab. Read when the game starts",
      PORT_SETTING_RESTART },
};

static char g_path[PATH_MAX_LEN];
static PortDiscSource g_source;

void port_disc_define_settings(void)
{
    port_settings_define(&k_disc_settings[0]);
}

/* ---- the order ------------------------------------------------------------------------------------------------------------------ */

static int given(const char* s)
{
    return s != NULL && s[0] != '\0';
}

PortDiscSource port_disc_choose(const char* cli, const char* env, const char* setting, const char** path)
{
    PortDiscSource src = PORT_DISC_FROM_NONE;
    const char* p = NULL;

    if (given(cli)) {
        src = PORT_DISC_FROM_CLI;
        p = cli;
    } else if (given(env)) {
        src = PORT_DISC_FROM_ENV;
        p = env;
    } else if (given(setting)) {
        src = PORT_DISC_FROM_SETTING;
        p = setting;
    }
    if (path != NULL) {
        *path = p;
    }
    return src;
}

const char* port_disc_source_name(PortDiscSource source)
{
    switch (source) {
    case PORT_DISC_FROM_CLI: return "the command line (--disc)";
    case PORT_DISC_FROM_ENV: return "the environment (YUGIOH_DISC)";
    case PORT_DISC_FROM_SETTING: return "the setting disc.path";
    case PORT_DISC_FROM_DIALOG: return "picked at this start (saved as disc.path)";
    default: return "none";
    }
}

/* ---- the header ----------------------------------------------------------------------------------------------------------------- */

static void printable(const char* in, size_t n, char* out)
{
    size_t i;

    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i];

        out[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[n] = '\0';
}

int port_disc_check_id(const char id[6], const char* title, char* msg, size_t msg_size)
{
    char shown[7], name[65] = "";
    const char* region;

    if (memcmp(id, PORT_DISC_GAME_ID, 6) == 0) {
        if (msg != NULL && msg_size > 0) {
            msg[0] = '\0';
        }
        return 1;
    }
    printable(id, 6, shown);
    if (title != NULL) {
        size_t n = 0;

        while (n < 64 && title[n] != '\0') {
            n++;
        }
        printable(title, n, name);
        while (n > 0 && name[n - 1] == ' ') {
            name[--n] = '\0';
        }
    }
    if (memcmp(id, "GYF", 3) == 0) {
        switch (id[3]) {
        case 'E': region = "a USA disc with another maker code"; break;
        case 'P': region = "the European version"; break;
        case 'J': region = "the Japanese version"; break;
        default: region = "another version"; break;
        }
        snprintf(msg, msg_size, "This disc is %s, %s; only the USA version (GYFEA4) is supported.", shown, region);
    } else if (name[0] != '\0') {
        snprintf(msg, msg_size, "This disc is %s (\"%s\"), not Yu-Gi-Oh! The Falsebound Kingdom; only the USA version (GYFEA4) is supported.",
                 shown, name);
    } else {
        snprintf(msg, msg_size, "This disc is %s, not Yu-Gi-Oh! The Falsebound Kingdom; only the USA version (GYFEA4) is supported.", shown);
    }
    return 0;
}

#ifdef PORT_HAVE_NOD
static int64_t io_read_at(void* user, uint64_t offset, void* out, size_t len)
{
    SDL_IOStream* io = (SDL_IOStream*)user;
    size_t total = 0;

    if (io == NULL || out == NULL || SDL_SeekIO(io, (Sint64)offset, SDL_IO_SEEK_SET) < 0) {
        return -1;
    }
    while (total < len) {
        size_t got = SDL_ReadIO(io, (uint8_t*)out + total, len - total);

        if (got == 0) {
            break;
        }
        total += got;
    }
    return (int64_t)total;
}

static int64_t io_len(void* user)
{
    Sint64 n = SDL_GetIOSize((SDL_IOStream*)user);

    return n < 0 ? -1 : (int64_t)n;
}

static void io_close(void* user)
{
    if (user != NULL) {
        SDL_CloseIO((SDL_IOStream*)user);
    }
}

/* Opens an image through nod as Aurora's DVD layer does (SDL file, UTF-8 path). 0 and a message on failure. */
static int nod_open(const char* path, uint32_t preload, NodHandle** out, char* msg, size_t msg_size)
{
    SDL_IOStream* io = SDL_IOFromFile(path, "rb");
    NodDiscStream stream;
    NodDiscOptions options;

    *out = NULL;
    if (io == NULL) {
        snprintf(msg, msg_size, "Cannot open the game disc image: %s (the file does not exist or cannot be read).", path);
        return 0;
    }
    memset(&stream, 0, sizeof(stream));
    memset(&options, 0, sizeof(options));
    stream.user_data = io;
    stream.read_at = io_read_at;
    stream.stream_len = io_len;
    stream.close = io_close;
    options.preloader_threads = preload;
    if (nod_disc_open_stream(&stream, &options, out) != NOD_RESULT_OK || *out == NULL) {
        /* nod owns the stream from here on, also when it fails (Aurora's aurora_dvd_open does not close it either) */
        snprintf(msg, msg_size,
                 "Cannot open the game disc image: %s: it is not a disc image this program can read (ISO or GCM, RVZ, WIA, WBFS, CISO, GCZ, "
                 "NFS or TGC).",
                 path);
        *out = NULL;
        return 0;
    }
    return 1;
}
#endif

int port_disc_read_id(const char* path, char id[6], char title[65], char* msg, size_t msg_size)
{
#ifdef PORT_HAVE_NOD
    NodHandle* disc;
    NodDiscHeader header;

    if (!nod_open(path, 0, &disc, msg, msg_size)) {
        return 0;
    }
    memset(&header, 0, sizeof(header));
    if (nod_disc_header(disc, &header) != NOD_RESULT_OK) {
        nod_free(disc);
        snprintf(msg, msg_size, "Cannot open the game disc image: %s: its header cannot be read.", path);
        return 0;
    }
    nod_free(disc);
    memcpy(id, header.game_id, 6);
    if (title != NULL) {
        memcpy(title, header.game_title, 64);
        title[64] = '\0';
    }
    return 1;
#else
    (void)path;
    memcpy(id, PORT_DISC_GAME_ID, 6); /* a build without nod (no DVD layer) cannot read a header; the DOL checks still run */
    if (title != NULL) {
        title[0] = '\0';
    }
    if (msg != NULL && msg_size > 0) {
        msg[0] = '\0';
    }
    return 1;
#endif
}

int port_disc_open(const char* path, char* msg, size_t msg_size)
{
    char id[6], title[65];

    if (!given(path)) {
        snprintf(msg, msg_size, "No game disc image was given.");
        return 0;
    }
    if (!port_disc_read_id(path, id, title, msg, msg_size)) {
        return 0;
    }
    if (!port_disc_check_id(id, title, msg, msg_size)) {
        return 0;
    }
    if (!aurora_dvd_open(path)) {
        snprintf(msg, msg_size, "Cannot open the game disc image: %s.", path);
        return 0;
    }
    /* the game data: every table, the text bank, the font and the cut-scenes come from the disc's main.dol (dol-data.md); read again
     * for every image, so that a refused image leaves nothing behind for the next */
    port_doldata_reinit();
    port_events_reload();
    if (!port_doldata_start_check(msg, msg_size)) {
        aurora_dvd_close();
        return 0;
    }
    return 1;
}

/* ---- messages --------------------------------------------------------------------------------------------------------------- */

static int hook_active(void)
{
    return getenv("PORT_DISC_DIALOG") != NULL;
}

/* Prints the message; shows it in a box when `gui` and boxes are allowed (never while PORT_DISC_DIALOG answers, never with
 * PORT_NO_MESSAGE_BOX=1). */
static void tell(const char* msg, int gui, void* window)
{
    const char* nobox = getenv("PORT_NO_MESSAGE_BOX");

    fprintf(stderr, "%s\n", msg);
    if (gui && !hook_active() && !(nobox != NULL && strcmp(nobox, "0") != 0)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, BOX_TITLE, msg, (SDL_Window*)window);
    } else if (gui) {
        fprintf(stderr, "[disc] (message box not shown: test run)\n");
    }
}

/* ---- the dialog --------------------------------------------------------------------------------------------------------------- */

static const SDL_DialogFileFilter k_filters[] = {
    { "GameCube disc images (iso, gcm, rvz, wia, wbfs, ciso, gcz, nfs, tgc)", "iso;gcm;rvz;wia;wbfs;ciso;gcz;nfs;tgc" },
    { "All files", "*" },
};

typedef struct DialogReply {
    SDL_AtomicInt state; /* 0 waiting, 1 a file, 2 cancelled, 3 error */
    char path[PATH_MAX_LEN];
} DialogReply;

static DialogReply g_reply;
static int g_hook_index;

static void SDLCALL dialog_cb(void* user, const char* const* files, int filter)
{
    DialogReply* r = (DialogReply*)user;

    (void)filter;
    if (files == NULL) {
        SDL_SetAtomicInt(&r->state, 3);
    } else if (files[0] == NULL) {
        SDL_SetAtomicInt(&r->state, 2);
    } else {
        snprintf(r->path, sizeof(r->path), "%s", files[0]);
        SDL_SetAtomicInt(&r->state, 1);
    }
}

/* The next answer of PORT_DISC_DIALOG: 1 and a path, or 0 for cancel (also after the last one). */
static int hook_answer(char* out, size_t size)
{
    static char seen[2048];
    const char* list = getenv("PORT_DISC_DIALOG");
    const char* p = list;
    int i;

    if (list != NULL && strcmp(list, seen) != 0) {
        snprintf(seen, sizeof(seen), "%s", list); /* a new list (the self test sets its own): from its first answer */
        g_hook_index = 0;
    }
    for (i = 0; p != NULL && i < g_hook_index; i++) {
        p = strchr(p, '|');
        if (p != NULL) {
            p++;
        }
    }
    g_hook_index++;
    if (p == NULL || *p == '\0') {
        return 0;
    }
    {
        const char* end = strchr(p, '|');
        size_t n = end != NULL ? (size_t)(end - p) : strlen(p);

        if (n >= size) {
            n = size - 1;
        }
        memcpy(out, p, n);
        out[n] = '\0';
    }
    if (strcmp(out, "cancel") == 0) {
        return 0;
    }
    return 1;
}

static void dialog_start(void* window, const char* start_path)
{
    char folder[PATH_MAX_LEN] = "";

    if (given(start_path)) {
        char* slash;

        snprintf(folder, sizeof(folder), "%s", start_path);
        slash = strrchr(folder, '/');
        if (strrchr(folder, '\\') > slash) {
            slash = strrchr(folder, '\\');
        }
        if (slash != NULL) {
            slash[1] = '\0';
        } else {
            folder[0] = '\0';
        }
    }
    g_reply.path[0] = '\0';
    SDL_SetAtomicInt(&g_reply.state, 0);
    {
        /* SDL_ShowOpenFileDialog with a title (SDL 3.2's properties form; the filters must outlive the dialog: static). The set is kept
         * until the next dialog, in case a platform reads it after the call returns. */
        static SDL_PropertiesID props;

        if (props != 0) {
            SDL_DestroyProperties(props);
        }
        props = SDL_CreateProperties();

        SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, (void*)k_filters);
        SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, (Sint64)(sizeof(k_filters) / sizeof(k_filters[0])));
        if (window != NULL) {
            SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, window);
        }
        if (folder[0] != '\0') {
            SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, folder);
        }
        SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING,
                              "Choose your Yu-Gi-Oh! The Falsebound Kingdom disc image (USA, GYFEA4)");
        SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFILE, dialog_cb, &g_reply, props);
    }
}

/* Asks for an image and waits for the answer (pumping events: the dialog is asynchronous). 1 and the path, 0 for cancel, -1 when no
 * dialog can be shown. */
static int ask(void* window, const char* start_path, char* out, size_t size)
{
    int st;

    if (hook_active()) {
        int r = hook_answer(out, size);

        printf("[disc] file dialog answered by PORT_DISC_DIALOG: %s\n", r ? out : "cancel");
        return r;
    }
    printf("[disc] opening the file dialog to choose the disc image\n");
    dialog_start(window, start_path);
    while ((st = SDL_GetAtomicInt(&g_reply.state)) == 0) {
        SDL_PumpEvents();
        SDL_Delay(15);
    }
    if (st == 3) {
        fprintf(stderr, "[disc] the file dialog could not be shown: %s\n", SDL_GetError());
        return -1;
    }
    if (st == 2 || SDL_HasEvent(SDL_EVENT_QUIT)) {
        return 0;
    }
    snprintf(out, size, "%s", g_reply.path);
    return 1;
}

static void remember(const char* path)
{
    port_settings_set_string("disc.path", path);
    if (!port_settings_save()) {
        fprintf(stderr, "[disc] the choice could not be written to %s; it is used for this run only\n", port_settings_path());
    } else {
        printf("[disc] disc.path = %s (written to %s)\n", path, port_settings_path());
    }
}

/* ---- the start-up ------------------------------------------------------------------------------------------------------------ */

static void in_use(const char* path, PortDiscSource src)
{
    snprintf(g_path, sizeof(g_path), "%s", path);
    g_source = src;
    printf("[disc] %s (from %s)\n", g_path, port_disc_source_name(src));
}

PortDiscStart port_disc_startup(const char* cli, const char* env, int allow_dialog, void* window)
{
    const char* setting = port_settings_get_string("disc.path");
    const char* path = NULL;
    PortDiscSource src = port_disc_choose(cli, env, setting, &path);
    char msg[1600], picked[PATH_MAX_LEN];
    int dialog = allow_dialog || hook_active();

    if (src == PORT_DISC_FROM_CLI || src == PORT_DISC_FROM_ENV) {
        if (port_disc_open(path, msg, sizeof(msg))) {
            in_use(path, src);
            return PORT_DISC_START_OK;
        }
        tell(msg, !port_console_present(), window); /* as before 2026-10-29: scripts rely on the message and status 1 */
        return PORT_DISC_START_FAILED;
    }
    if (src == PORT_DISC_FROM_SETTING) {
        if (port_disc_open(path, msg, sizeof(msg))) {
            in_use(path, src);
            return PORT_DISC_START_OK;
        }
        if (!dialog) {
            tell(msg, !port_console_present(), window);
            return PORT_DISC_START_FAILED;
        }
        snprintf(msg + strlen(msg), sizeof(msg) - strlen(msg), "\n\nThe disc image saved in the settings (disc.path) cannot be used. "
                                                               "Choose the disc image again.");
        tell(msg, 1, window);
    } else if (!dialog) {
        snprintf(msg, sizeof(msg), "Cannot open the game disc image. Pass --disc <GYFEA4 image>, set YUGIOH_DISC or set disc.path in %s.",
                 port_settings_path());
        tell(msg, !port_console_present(), window);
        return PORT_DISC_START_FAILED;
    }
    for (;;) {
        int r = ask(window, path, picked, sizeof(picked));

        if (r < 0) {
            snprintf(msg, sizeof(msg), "The file dialog cannot be shown. Pass --disc <GYFEA4 image>, set YUGIOH_DISC or set disc.path in %s.",
                     port_settings_path());
            tell(msg, !port_console_present(), window);
            return PORT_DISC_START_FAILED;
        }
        if (r == 0) {
            printf("[disc] no disc image chosen: the game ends\n");
            return PORT_DISC_START_CANCELLED;
        }
        if (port_disc_open(picked, msg, sizeof(msg))) {
            in_use(picked, PORT_DISC_FROM_DIALOG);
            remember(picked);
            return PORT_DISC_START_OK;
        }
        snprintf(msg + strlen(msg), sizeof(msg) - strlen(msg), "\n\nChoose another disc image.");
        tell(msg, 1, window);
        path = picked;
    }
}

const char* port_disc_tool_path(const char* cli, const char* env, PortDiscSource* source)
{
    const char* path = NULL;
    PortDiscSource src = port_disc_choose(cli, env, port_settings_get_string("disc.path"), &path);

    if (source != NULL) {
        *source = src;
    }
    return path;
}

const char* port_disc_path(void)
{
    return g_path;
}

PortDiscSource port_disc_source(void)
{
    return g_source;
}

/* ---- Change disc... ---------------------------------------------------------------------------------------------------------- */

static int g_change; /* 0 idle, 1 the dialog is up, 2 an answer from the hook is waiting in g_reply */

void port_disc_change_begin(void* window)
{
    if (g_change != 0) {
        return;
    }
    if (hook_active()) {
        g_reply.path[0] = '\0';
        SDL_SetAtomicInt(&g_reply.state, hook_answer(g_reply.path, sizeof(g_reply.path)) ? 1 : 2);
        printf("[disc] Change disc: answered by PORT_DISC_DIALOG: %s\n", g_reply.path[0] != '\0' ? g_reply.path : "cancel");
        g_change = 2;
        return;
    }
    dialog_start(window, g_path);
    g_change = 1;
}

int port_disc_change_pending(void)
{
    return g_change != 0;
}

int port_disc_change_poll(char* msg, size_t msg_size)
{
    int st;
    char id[6], title[65];

    if (g_change == 0) {
        return 0;
    }
    st = SDL_GetAtomicInt(&g_reply.state);
    if (st == 0) {
        return 0;
    }
    g_change = 0;
    if (st == 3) {
        snprintf(msg, msg_size, "The file dialog cannot be shown: %s", SDL_GetError());
        return -1;
    }
    if (st == 2) {
        snprintf(msg, msg_size, "No disc image chosen; nothing changed.");
        return -1;
    }
    if (!port_disc_read_id(g_reply.path, id, title, msg, msg_size) || !port_disc_check_id(id, title, msg, msg_size)) {
        printf("[disc] Change disc refused: %s\n", msg);
        return -1;
    }
    remember(g_reply.path);
    snprintf(msg, msg_size, "Saved: the game starts with %s from the next start (its game data is checked then).", g_reply.path);
    return 1;
}

/* ---- the whole-image check ------------------------------------------------------------------------------------------------------- */

void port_disc_verify_verdict(PortDiscVerifyState state, const char* sha1, uint64_t size, char* msg, size_t msg_size)
{
    switch (state) {
    case PORT_DISC_VERIFY_MATCH:
        snprintf(msg, msg_size, "The disc image matches the retail disc (USA, GYFEA4; redump.org): SHA-1 %s.", sha1);
        break;
    case PORT_DISC_VERIFY_DIFFERS:
        snprintf(msg, msg_size,
                 "Warning: the disc image differs from the retail disc (SHA-1 %s, %llu bytes; the retail disc's is %s, %llu bytes). The "
                 "game still runs as long as the image passes the start-up checks (its header and its game data); a difference can be an "
                 "edited image, a damaged one, or a dump whose unused filler areas were removed.",
                 sha1, (unsigned long long)size, PORT_DISC_RETAIL_SHA1, (unsigned long long)PORT_DISC_RETAIL_SIZE);
        break;
    default:
        break;
    }
}

static SDL_Mutex* g_vmu;
static PortDiscVerify g_v;
static SDL_Thread* g_vthread;
static SDL_AtomicInt g_vcancel;
static char g_vpath[PATH_MAX_LEN];

static void v_set(const PortDiscVerify* v)
{
    if (g_vmu != NULL) {
        SDL_LockMutex(g_vmu);
    }
    g_v = *v;
    if (g_vmu != NULL) {
        SDL_UnlockMutex(g_vmu);
    }
}

/* `publish`: the Help tab's status follows the check (the background thread); a synchronous run leaves that status alone. */
static PortDiscVerifyState verify_body(const char* path, PortDiscVerify* v, int print, int publish)
{
    memset(v, 0, sizeof(*v));
    v->state = PORT_DISC_VERIFY_RUNNING;
#ifdef PORT_HAVE_NOD
    {
        NodHandle* disc;
        PortSha1 c;
        PortSha256 c256;
        uint8_t* buf;
        const size_t chunk = 4u << 20;
        int last_pct = -1;

        if (!nod_open(path, 1, &disc, v->msg, sizeof(v->msg))) {
            v->state = PORT_DISC_VERIFY_ERROR;
            return v->state;
        }
        v->total = nod_disc_size(disc);
        buf = (uint8_t*)malloc(chunk);
        if (buf == NULL) {
            nod_free(disc);
            snprintf(v->msg, sizeof(v->msg), "Out of memory.");
            v->state = PORT_DISC_VERIFY_ERROR;
            return v->state;
        }
        port_sha1_init(&c);
        port_sha256_init(&c256);
        if (publish) {
            v_set(v);
        }
        for (;;) {
            int64_t got = nod_read(disc, buf, chunk);

            if (got < 0) {
                const char* e = nod_error_message();

                snprintf(v->msg, sizeof(v->msg), "The disc image cannot be read to the end (at byte %llu): %s.", (unsigned long long)v->done,
                         e != NULL ? e : "read error");
                v->state = PORT_DISC_VERIFY_ERROR;
                break;
            }
            if (got == 0) {
                break;
            }
            port_sha1_update(&c, buf, (size_t)got);
            port_sha256_update(&c256, buf, (size_t)got);
            v->done += (uint64_t)got;
            if (SDL_GetAtomicInt(&g_vcancel)) {
                snprintf(v->msg, sizeof(v->msg), "Stopped.");
                v->state = PORT_DISC_VERIFY_ERROR;
                break;
            }
            if (publish) {
                v_set(v);
            }
            if (print && v->total > 0) {
                int pct = (int)(v->done * 100 / v->total);

                if (pct / 10 != last_pct / 10) {
                    printf("[disc] verify: %d%%\n", pct);
                    last_pct = pct;
                }
            }
        }
        free(buf);
        nod_free(disc);
        if (v->state == PORT_DISC_VERIFY_RUNNING) {
            port_sha1_final(&c, v->sha1);
            port_sha256_final_hex(&c256, v->sha256);
            v->state = strcmp(v->sha1, PORT_DISC_RETAIL_SHA1) == 0 && v->done == PORT_DISC_RETAIL_SIZE ? PORT_DISC_VERIFY_MATCH
                                                                                                        : PORT_DISC_VERIFY_DIFFERS;
            port_disc_verify_verdict(v->state, v->sha1, v->done, v->msg, sizeof(v->msg));
        }
    }
#else
    (void)path;
    (void)print;
    snprintf(v->msg, sizeof(v->msg), "This build has no disc reader.");
    v->state = PORT_DISC_VERIFY_ERROR;
#endif
    return v->state;
}

static int SDLCALL verify_thread(void* data)
{
    PortDiscVerify v;

    (void)data;
    verify_body(g_vpath, &v, 0, 1);
    v_set(&v);
    printf("[disc] verify: %s\n", v.msg);
    return 0;
}

void port_disc_verify_begin(const char* path)
{
    PortDiscVerify v;

    if (g_vmu == NULL) {
        g_vmu = SDL_CreateMutex();
    }
    port_disc_verify_status(&v);
    if (v.state == PORT_DISC_VERIFY_RUNNING) {
        return;
    }
    if (g_vthread != NULL) {
        SDL_WaitThread(g_vthread, NULL);
        g_vthread = NULL;
    }
    snprintf(g_vpath, sizeof(g_vpath), "%s", path != NULL ? path : "");
    memset(&v, 0, sizeof(v));
    v.state = PORT_DISC_VERIFY_RUNNING;
    v_set(&v);
    SDL_SetAtomicInt(&g_vcancel, 0);
    g_vthread = SDL_CreateThread(verify_thread, "disc-verify", NULL);
    if (g_vthread == NULL) {
        snprintf(v.msg, sizeof(v.msg), "The check cannot be started: %s", SDL_GetError());
        v.state = PORT_DISC_VERIFY_ERROR;
        v_set(&v);
    }
}

void port_disc_verify_status(PortDiscVerify* out)
{
    if (g_vmu != NULL) {
        SDL_LockMutex(g_vmu);
    }
    *out = g_v;
    if (g_vmu != NULL) {
        SDL_UnlockMutex(g_vmu);
    }
}

PortDiscVerifyState port_disc_verify_run(const char* path, PortDiscVerify* out)
{
    PortDiscVerify v;

    verify_body(path, &v, 1, 0);
    if (out != NULL) {
        *out = v;
    }
    return v.state;
}

PortDiscVerifyState port_disc_verify_run_quiet(const char* path, PortDiscVerify* out)
{
    PortDiscVerify v;

    verify_body(path, &v, 0, 0);
    if (out != NULL) {
        *out = v;
    }
    return v.state;
}

void port_disc_shutdown(void)
{
    if (g_vthread != NULL) {
        SDL_SetAtomicInt(&g_vcancel, 1);
        SDL_WaitThread(g_vthread, NULL);
        g_vthread = NULL;
    }
}
