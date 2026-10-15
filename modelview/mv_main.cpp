/*
 * fk_modelview: model viewer and extractor for Yu-Gi-Oh! The Falsebound Kingdom (a separate program from the PC port).
 *
 *   fk_modelview --disc <iso> [options]
 *
 * Browse and view (default): a window with the list of every model archive of the disc (monsters by id and name, event scenes,
 * arena and stage scenery) and every TPL texture file; the selected model is drawn by the game's own HSD library through
 * Aurora, with an orbit camera, a light, the animation sets of the archive and a Dear ImGui panel. Extract: glTF 2.0 and PNG.
 * Options and what is and is not exported: port/docs/modelview.md. Reads the user's disc; never writes anywhere but the
 * folders named on the command line.
 */
#include <imgui.h>

#include <aurora/aurora.h>
#include <aurora/dvd.h>
#include <aurora/event.h>
#include <aurora/imgui.h>
#include <aurora/main.h> /* `#define main aurora_main` */

#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_video.h>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "mv_core.h"
#include "mv_import.h"
#include "mv_arcwalk.h"
#include "mv_hsdarc.h"
#include "port_screenshot.h"

extern "C" void port_attach_console(void); /* src/win_console.c (its header has no extern "C") */

namespace {

void log_cb(AuroraLogLevel level, const char* module, const char* message, unsigned int len)
{
    static const char* const names[] = { "DEBUG", "INFO", "WARNING", "ERROR", "FATAL" };
    (void)len;
    if (level >= LOG_WARNING) {
        std::fprintf(level >= LOG_ERROR ? stderr : stdout, "[%s: %s;%s]\n", names[level], module, message);
    }
    if (level == LOG_FATAL) {
        std::fflush(stdout);
        std::abort();
    }
}

struct Options {
    std::string disc, out_dir, user_dir, screenshot, shot_dir, select, shot_ids, export_all, export_textures_dir, dump_text;
    int win_x = -1, win_y = -1, win_w = 1280, win_h = 720;
    bool list = false, verify = true, anim = true, shot_ui = false, export_ids_set = false, shot_grid = true, follow = false;
    int fps = 30;
    float shot_yaw = 0.55f, shot_pitch = 0.18f;
    int shot_set = -1;
    float shot_frame = 0;
    std::string export_ids, info_ids, export_groups, test_ui;
    std::string roundtrip, roundtrip_groups; /* archive writer round trip (mv_arctest.c) */
    std::string arcdump;                     /* --arcdump: the raw structure of an archive (mv_arcwalk.c) */
    std::string import_gltf, import_donor, import_out; /* --import (mv_import.c, port/modelview/IMPORT.md) */
    std::vector<std::string> overrides;      /* --override id=file.dat */
    int tex_format = -1;
    bool keep_matanim = false;
};

struct App {
    Options opt;
    MvDisc* disc = nullptr;
    MvCatalog* cat = nullptr;
    int selected = -1;
    MvModel* model = nullptr;
    MvTpl* tpl = nullptr;
    char status[300] = "";
    MvView view{};
    int anim_set = -1;
    float frame = 0;
    bool playing = true;
    float speed = 1.0f;
    int group = 0;
    char filter[64] = "";
    int tpl_image = 0;
    std::vector<ImTextureID> tpl_tex; /* per image of the selected TPL (created on demand) */
    std::vector<MvImage> tpl_imgs;
    char out_dir[512] = "";
    bool export_anim = true;
    bool follow = false; /* the camera follows the posed model */
    char export_msg[400] = "";
    float panel_w = 360.0f;
    /* export folder (docs: port/docs/modelview.md, "Export folder") */
    std::string user_path, settings_file;
    bool dir_cli = false, dir_changed = false; /* --export-dir was given / the user picked or typed a folder this run */
    int pending = 0, job_req = 0;              /* Act waiting for the folder picker / a batch job to start (Act::None = 0) */
    bool job_running = false;
};

uint64_t g_tick_ns;

enum Act { ACT_NONE = 0, ACT_MODEL, ACT_MODEL_TEX, ACT_TPL_IMAGES, ACT_ALL_MONSTERS, ACT_ALL_TEXTURES };

/* Every GUI export shows its result in the panel and on stdout. */
void set_msg(App& a, const std::string& text)
{
    std::snprintf(a.export_msg, sizeof(a.export_msg), "%s", text.c_str());
    std::printf("[export] %s\n", a.export_msg);
}

std::vector<std::string> g_job_errors; /* the first failures of the running batch job (shown in the panel) */

void report_fail(const char* fmt, ...)
{
    char line[400];
    va_list ap;

    va_start(ap, fmt);
    std::vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    std::printf("%s", line);
    if (g_job_errors.size() < 3 && std::strncmp(line, "FAIL", 4) == 0) {
        std::string s = line;

        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) {
            s.pop_back();
        }
        g_job_errors.push_back(s);
    }
}

/* ---- export folder: picker, checks, settings ------------------------------------------------------------------------------------- */

/* SDL_ShowOpenFolderDialog answers from another thread (or the dialog's own): the callback only stores the answer, the main loop takes it. */
struct PickResult {
    std::mutex m;
    bool ready = false, ok = false;
    std::string path, error;
} g_pick;
bool g_pick_open = false; /* main thread: a dialog (or the test hook) is waiting for its answer */

void SDLCALL on_folder_picked(void*, const char* const* list, int)
{
    std::lock_guard<std::mutex> lock(g_pick.m);

    g_pick.ready = true;
    g_pick.ok = false;
    g_pick.path.clear();
    g_pick.error.clear();
    if (list == nullptr) {
        g_pick.error = SDL_GetError();
    } else if (list[0] != nullptr) {
        g_pick.ok = true;
        g_pick.path = list[0];
    } /* an empty list: the user cancelled */
}

void browse_folder(App& a)
{
    if (g_pick_open) {
        return;
    }
    g_pick_open = true;
    if (const char* t = std::getenv("MV_TEST_PICK")) {
        /* Test hook (the native dialog cannot be driven by a script): MV_TEST_PICK=<folder> answers like the dialog would, from another thread;
         * MV_TEST_PICK=cancel answers like a cancelled dialog. */
        std::string path = t;

        std::thread([path]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            const char* list[2] = { path.c_str(), nullptr };
            const char* none[1] = { nullptr };

            on_folder_picked(nullptr, path == "cancel" ? none : list, 0);
        }).detach();
        return;
    }
    SDL_ShowOpenFolderDialog(on_folder_picked, nullptr, aurora_get_window(), a.out_dir[0] != '\0' ? a.out_dir : nullptr, false);
}

/* The exporter writes with fopen and a narrow path, which on Windows is the ANSI code page: a UTF-8 folder name goes through it, and a name it
 * cannot hold is refused instead of exporting somewhere else. */
bool to_native_path(const std::string& utf8, std::string& out, std::string& why)
{
#ifdef _WIN32
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.c_str(), -1, nullptr, 0);
    std::wstring w;

    if (wn <= 0) {
        out = utf8; /* not valid UTF-8: typed or already native, use it as it is */
        return true;
    }
    w.resize((size_t)wn);
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), wn);
    BOOL used_default = FALSE;
    int an = WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, nullptr, 0, nullptr, &used_default);

    out.assign((size_t)(an > 0 ? an : 1), '\0');
    WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, out.data(), an, nullptr, &used_default);
    out.resize(std::strlen(out.c_str()));
    if (used_default) {
        why = "the folder name has characters the exporter cannot write (it uses the system code page); choose a folder with a plain name";
        return false;
    }
    return true;
#else
    (void)why;
    out = utf8;
    return true;
#endif
}

/* Creates the folder if needed and proves that a file can be written in it. */
bool check_folder(const std::string& dir, std::string& why)
{
    namespace fs = std::filesystem;
    std::error_code ec;

    if (dir.empty()) {
        why = "no folder chosen";
        return false;
    }
    fs::create_directories(dir, ec);
    if (ec) {
        why = "cannot create the folder \"" + dir + "\": " + ec.message();
        return false;
    }
    if (!fs::is_directory(dir, ec)) {
        why = "\"" + dir + "\" is not a folder";
        return false;
    }
    fs::path probe = fs::path(dir) / ".fk_modelview_write_test";
    {
        std::ofstream f(probe, std::ios::binary);

        if (!f || !(f << "x") || !f.flush()) {
            why = "cannot write into the folder \"" + dir + "\" (no permission, read-only or full)";
            return false;
        }
    }
    fs::remove(probe, ec);
    return true;
}

/* The viewer's own settings file, in its user dir (Aurora's user path: --user-dir, or the per-user folder of this program), never next to the
 * game's yugioh_fk.ini. One line: export_dir=<folder>. */
void load_settings(App& a)
{
    std::ifstream f(a.settings_file);
    std::string line;

    while (f && std::getline(f, line)) {
        if (line.rfind("export_dir=", 0) == 0) {
            std::snprintf(a.out_dir, sizeof(a.out_dir), "%s", line.c_str() + 11);
        }
    }
}

void save_settings(App& a)
{
    if (a.settings_file.empty()) {
        return;
    }
    std::ofstream f(a.settings_file, std::ios::trunc);

    f << "# fk_modelview settings (this program only)\nexport_dir=" << a.out_dir << "\n";
    if (!f) {
        std::printf("[export] cannot write the settings file %s\n", a.settings_file.c_str());
    }
}

void open_folder(const char* dir)
{
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", dir, nullptr, nullptr, SW_SHOWNORMAL);
#else
    (void)dir;
#endif
}

/* ---- the single-model exports (the batch jobs run in main's loop) ------------------------------------------------------------------ */


void reset_camera(App& a)
{
    const MvModelInfo* in = a.model != nullptr ? mv_model_info(a.model) : nullptr;
    float c[3] = { 0, 0, 0 }, r = 100.0f;

    if (in != nullptr) {
        float dx = in->bmax[0] - in->bmin[0], dy = in->bmax[1] - in->bmin[1], dz = in->bmax[2] - in->bmin[2];

        for (int i = 0; i < 3; i++) {
            c[i] = (in->bmin[i] + in->bmax[i]) * 0.5f;
        }
        r = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
        if (r < 1.0f) {
            r = 100.0f;
        }
    }
    a.view.target[0] = c[0];
    a.view.target[1] = c[1];
    a.view.target[2] = c[2];
    a.view.dist = r * 2.6f;
    a.view.yaw = a.opt.shot_yaw;
    a.view.pitch = a.opt.shot_pitch;
}

/* File name stem of an exported entry: monster_042, scene_07, battle06_03, local12_00. */
void entry_base(const MvEntry& e, char* base, size_t n)
{
    switch (e.group) {
    case 0:
        std::snprintf(base, n, "monster_%03d", e.id);
        break;
    case 1:
        std::snprintf(base, n, "scene_%02d", e.id);
        break;
    case 2:
        std::snprintf(base, n, "battle%02d_%02d", e.id / 100, e.id % 100);
        break;
    default:
        std::snprintf(base, n, "local%02d_%02d", e.id / 100, e.id % 100);
        break;
    }
}

void free_tpl_view(App& a)
{
    for (MvImage& im : a.tpl_imgs) {
        mv_image_free(&im);
    }
    a.tpl_imgs.clear();
    a.tpl_tex.clear();
}

void select_entry(App& a, int index)
{
    if (a.model != nullptr) {
        mv_model_free(a.model);
        a.model = nullptr;
    }
    if (a.tpl != nullptr) {
        mv_tpl_free(a.tpl);
        a.tpl = nullptr;
    }
    free_tpl_view(a);
    a.selected = index;
    a.anim_set = -1;
    a.frame = 0;
    a.status[0] = '\0';
    if (index < 0 || index >= a.cat->n) {
        return;
    }
    const MvEntry* e = &a.cat->e[index];
    char err[200] = "";

    if (e->kind == MV_KIND_MODEL) {
        a.model = mv_model_load(a.disc, e, err, sizeof(err));
        if (a.model == nullptr) {
            std::snprintf(a.status, sizeof(a.status), "Cannot load: %s", err);
            return;
        }
        if (!mv_model_build(a.model)) {
            std::snprintf(a.status, sizeof(a.status), "The archive has no joint tree to draw");
        }
        int lens[MV_MAX_SETS];
        mv_model_anim_lengths(a.model, lens);
        for (int i = 0; i < MV_MAX_SETS; i++) {
            if (lens[i] > 0) {
                a.anim_set = i;
                break;
            }
        }
        reset_camera(a);
    } else {
        a.tpl = mv_tpl_load(a.disc, e, err, sizeof(err));
        if (a.tpl == nullptr) {
            std::snprintf(a.status, sizeof(a.status), "Cannot load: %s", err);
            return;
        }
        a.tpl_image = 0;
    }
}

bool passes_filter(const App& a, const MvEntry& e)
{
    if (a.filter[0] == '\0') {
        return true;
    }
    std::string l = e.label, f = a.filter;
    std::transform(l.begin(), l.end(), l.begin(), ::tolower);
    std::transform(f.begin(), f.end(), f.begin(), ::tolower);
    return l.find(f) != std::string::npos;
}

ImTextureID tpl_texture(App& a, int i)
{
    if (a.tpl_tex.size() < (size_t)mv_tpl_count(a.tpl)) {
        a.tpl_tex.assign((size_t)mv_tpl_count(a.tpl), (ImTextureID)0);
        a.tpl_imgs.assign((size_t)mv_tpl_count(a.tpl), MvImage{});
    }
    if (a.tpl_tex[i] == (ImTextureID)0 && mv_tpl_image(a.tpl, i, &a.tpl_imgs[i])) {
        a.tpl_tex[i] = aurora_imgui_add_texture((uint32_t)a.tpl_imgs[i].w, (uint32_t)a.tpl_imgs[i].h, a.tpl_imgs[i].rgba);
    }
    return a.tpl_tex[i];
}

void export_selected(App& a, const char* dir)
{
    char base[64];
    MvExportOptions o{};
    MvExportStats st{};
    char err[200] = "";
    const MvEntry* e = mv_model_entry(a.model);
    char msg[500];

    entry_base(*e, base, sizeof(base));
    o.animations = a.export_anim;
    o.bake_fps = a.opt.fps;
    if (mv_export_gltf(a.model, dir, base, &o, &st, err, sizeof(err)) == 0) {
        std::snprintf(msg, sizeof(msg), "Exported %s to %s: %d files (%s.gltf, %s.bin, %d textures); %d nodes, %d triangles, %d animation clips", e->label, dir,
                      2 + st.textures, base, base, st.textures, st.nodes, st.tris, st.anim_clips);
    } else {
        std::snprintf(msg, sizeof(msg), "Export of %s to %s failed: %s", e->label, dir, err);
    }
    set_msg(a, msg);
}

void export_model_textures(App& a, const char* dir)
{
    char base[64], msg[500];
    const MvEntry* e = mv_model_entry(a.model);
    int want = mv_model_info(a.model)->textures;

    entry_base(*e, base, sizeof(base));
    int n = mv_export_textures(a.model, dir, base);
    if (n == want) {
        std::snprintf(msg, sizeof(msg), "Exported %d texture(s) of %s to %s", n, e->label, dir);
    } else {
        std::snprintf(msg, sizeof(msg), "Exported %d of %d texture(s) of %s to %s; %d could not be decoded or written", n, want, e->label, dir, want - n);
    }
    set_msg(a, msg);
}

void export_tpl_images(App& a, const char* dir)
{
    const MvEntry* e = &a.cat->e[a.selected];
    const char* slash = std::strrchr(e->path, '/');
    std::string stem = slash != nullptr ? slash + 1 : e->path;
    int ok = 0, bad = 0;
    char msg[500];

    stem = stem.substr(0, stem.find('.'));
    std::transform(stem.begin(), stem.end(), stem.begin(), ::tolower);
    for (int k = 0; k < mv_tpl_count(a.tpl); k++) {
        MvImage im;
        char p[700];

        std::snprintf(p, sizeof(p), "%s/%s_%03d_%d.png", dir, stem.c_str(), e->id, k);
        if (mv_tpl_image(a.tpl, k, &im)) {
            if (mv_png_write(p, im.rgba, im.w, im.h)) {
                ok++;
            } else {
                bad++;
            }
            mv_image_free(&im);
        } else {
            bad++;
        }
    }
    if (bad == 0) {
        std::snprintf(msg, sizeof(msg), "Exported %d image(s) of %s to %s", ok, e->label, dir);
    } else {
        std::snprintf(msg, sizeof(msg), "Exported %d image(s) of %s to %s; %d failed", ok, e->label, dir, bad);
    }
    set_msg(a, msg);
}

/* What the panel's export buttons do. With no folder yet, the picker opens first and the action runs when a folder comes back. A folder that cannot be
 * created or written is refused with the reason. Batch jobs are started by main's loop (a.job_req). */
void request_action(App& a, int act)
{
    std::string why, native;

    if (a.out_dir[0] == '\0') {
        a.pending = act;
        set_msg(a, "Choose an export folder first; the export runs when you have picked one.");
        browse_folder(a);
        return;
    }
    if (!to_native_path(a.out_dir, native, why) || !check_folder(native, why)) {
        while (!why.empty() && why.back() == '.') {
            why.pop_back(); /* system messages end with a full stop */
        }
        set_msg(a, "Export refused: " + why + ".");
        return;
    }
    std::snprintf(a.out_dir, sizeof(a.out_dir), "%s", native.c_str());
    if (a.dir_changed) {
        save_settings(a); /* a folder that works is the one to remember */
        a.dir_changed = false;
    }
    switch (act) {
    case ACT_MODEL:
        if (a.model != nullptr) {
            export_selected(a, native.c_str());
        }
        break;
    case ACT_MODEL_TEX:
        if (a.model != nullptr) {
            export_model_textures(a, native.c_str());
        }
        break;
    case ACT_TPL_IMAGES:
        if (a.tpl != nullptr) {
            export_tpl_images(a, native.c_str());
        }
        break;
    default:
        a.job_req = act;
        break;
    }
}

/* The answer of the folder dialog, taken on the main thread. */
void poll_folder_pick(App& a)
{
    bool ready, ok;
    std::string path, error;

    {
        std::lock_guard<std::mutex> lock(g_pick.m);

        ready = g_pick.ready;
        ok = g_pick.ok;
        path = g_pick.path;
        error = g_pick.error;
        g_pick.ready = false;
    }
    if (!ready) {
        return;
    }
    g_pick_open = false;
    int act = a.pending;

    a.pending = ACT_NONE;
    if (!ok) {
        set_msg(a, error.empty() ? "No folder chosen: nothing was exported." : "The folder dialog failed: " + error);
        return;
    }
    std::string native, why;

    if (!to_native_path(path, native, why)) {
        set_msg(a, "Folder refused: " + why + ".");
        return;
    }
    std::snprintf(a.out_dir, sizeof(a.out_dir), "%s", native.c_str());
    a.dir_changed = true;
    if (act != ACT_NONE) {
        request_action(a, act);
    } else if (check_folder(native, why)) {
        save_settings(a);
        a.dir_changed = false;
        set_msg(a, "Export folder: " + native);
    } else {
        set_msg(a, "Folder refused: " + why + ".");
    }
}

void draw_ui(App& a)
{
    ImGuiIO& io = ImGui::GetIO();
    const float scale = 1.0f;
    (void)scale;

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(a.panel_w, io.DisplaySize.y));
    ImGui::Begin("##panel", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse);

    /* group selector and filter */
    {
        std::string current = a.cat->group_name[a.group];

        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##group", current.c_str())) {
            for (int g = 0; g < a.cat->n_groups; g++) {
                bool any = false;
                for (int i = 0; i < a.cat->n && !any; i++) {
                    any = a.cat->e[i].group == g;
                }
                if (any && ImGui::Selectable(a.cat->group_name[g], g == a.group)) {
                    a.group = g;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "filter (name or id)", a.filter, sizeof(a.filter));
    }
    if (ImGui::BeginChild("##list", ImVec2(0, io.DisplaySize.y * 0.33f), ImGuiChildFlags_Borders)) {
        for (int i = 0; i < a.cat->n; i++) {
            const MvEntry& e = a.cat->e[i];

            if (e.group != a.group || !passes_filter(a, e)) {
                continue;
            }
            if (ImGui::Selectable(e.label, i == a.selected) && i != a.selected) {
                select_entry(a, i);
            }
            if (i == a.selected && ImGui::IsWindowAppearing()) {
                ImGui::SetScrollHereY();
            }
        }
    }
    ImGui::EndChild();
    if (a.status[0] != '\0') {
        ImGui::TextWrapped("%s", a.status);
    }

    if (a.model != nullptr) {
        const MvModelInfo* in = mv_model_info(a.model);
        int lens[MV_MAX_SETS];

        mv_model_anim_lengths(a.model, lens);
        ImGui::SeparatorText("Model");
        ImGui::Text("%s", mv_model_entry(a.model)->label);
        ImGui::TextDisabled("%u bytes, %d model set(s), %d joints, %d meshes, %d textures%s%s", in->raw_size, in->n_sets, in->joints, in->pobjs, in->textures,
                            in->envelope_pobjs ? ", skinned" : "", in->shape_pobjs ? ", shape animated" : "");
        ImGui::TextDisabled("bounds %.0f x %.0f x %.0f", in->bmax[0] - in->bmin[0], in->bmax[1] - in->bmin[1], in->bmax[2] - in->bmin[2]);

        ImGui::SeparatorText("Animation");
        {
            char preview[64];

            if (a.anim_set < 0) {
                std::snprintf(preview, sizeof(preview), "rest pose");
            } else {
                std::snprintf(preview, sizeof(preview), "set %d (%d frames)", a.anim_set, lens[a.anim_set]);
            }
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##set", preview)) {
                if (ImGui::Selectable("rest pose", a.anim_set < 0)) {
                    a.anim_set = -1;
                }
                for (int i = 0; i < MV_MAX_SETS; i++) {
                    if (lens[i] > 0) {
                        char l[64];

                        std::snprintf(l, sizeof(l), "set %d (%d frames, %.2f s)", i, lens[i], lens[i] / 30.0f);
                        if (ImGui::Selectable(l, a.anim_set == i)) {
                            a.anim_set = i;
                            a.frame = 0;
                        }
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (a.anim_set >= 0) {
            ImGui::Checkbox("Play", &a.playing);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100);
            ImGui::SliderFloat("speed", &a.speed, 0.1f, 2.0f, "%.1fx");
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderFloat("##frame", &a.frame, 0.0f, (float)lens[a.anim_set], "frame %.1f");
        }
    }
    if (a.tpl != nullptr) {
        int n = mv_tpl_count(a.tpl);

        ImGui::SeparatorText("Texture file");
        ImGui::Text("%d image(s)", n);
        if (n > 1) {
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderInt("##img", &a.tpl_image, 0, n - 1, "image %d");
        }
    }

    ImGui::SeparatorText("Export");
    ImGui::TextUnformatted("Export folder");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##out", "no folder chosen yet (Browse...)", a.out_dir, sizeof(a.out_dir))) {
        a.dir_changed = true;
    }
    if (ImGui::Button("Browse...")) {
        browse_folder(a);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(a.out_dir[0] == '\0');
    if (ImGui::Button("Open folder")) {
        open_folder(a.out_dir);
    }
    ImGui::EndDisabled();
    ImGui::Checkbox("with animations (baked at 30 samples/s)", &a.export_anim);
    ImGui::BeginDisabled(a.job_running);
    if (a.model != nullptr) {
        if (ImGui::Button("glTF (this model)")) {
            request_action(a, ACT_MODEL);
        }
        ImGui::SameLine();
        if (ImGui::Button("Textures (this model)")) {
            request_action(a, ACT_MODEL_TEX);
        }
    }
    if (a.tpl != nullptr && ImGui::Button("Images of this texture file (PNG)")) {
        request_action(a, ACT_TPL_IMAGES);
    }
    if (ImGui::Button("All monsters (glTF)")) {
        request_action(a, ACT_ALL_MONSTERS);
    }
    ImGui::SameLine();
    if (ImGui::Button("All textures (PNG)")) {
        request_action(a, ACT_ALL_TEXTURES);
    }
    ImGui::EndDisabled();
    if (a.export_msg[0] != '\0') {
        ImGui::TextWrapped("%s", a.export_msg);
    }

    ImGui::SeparatorText("View");
    ImGui::Checkbox("Lit", (bool*)&a.view.lighting);
    ImGui::SameLine();
    ImGui::Checkbox("Grid", (bool*)&a.view.grid);
    ImGui::SameLine();
    ImGui::Checkbox("Translucent", (bool*)&a.view.show_xlu);
    if (a.view.lighting) {
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##amb", &a.view.light_ambient, 0.0f, 1.0f, "ambient %.2f");
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##dif", &a.view.light_diffuse, 0.0f, 1.0f, "light %.2f");
        ImGui::Checkbox("Light follows the camera", (bool*)&a.view.light_follows_camera);
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##ly", &a.view.light_yaw, -3.14f, 3.14f, "light yaw %.2f");
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##lp", &a.view.light_pitch, -1.5f, 1.5f, "light pitch %.2f");
    }
    ImGui::ColorEdit3("Background", a.view.bg, ImGuiColorEditFlags_NoInputs);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##fov", &a.view.fov_deg, 10.0f, 90.0f, "field of view %.0f");
    ImGui::Checkbox("Follow the animation", &a.follow);
    if (ImGui::Button("Reset camera")) {
        reset_camera(a);
    }
    ImGui::TextDisabled("Left drag: orbit. Right or middle drag: pan. Wheel: zoom.");
    ImGui::End();

    if (a.tpl != nullptr && a.selected >= 0) {
        ImTextureID t = tpl_texture(a, std::min(a.tpl_image, mv_tpl_count(a.tpl) - 1));

        ImGui::SetNextWindowPos(ImVec2(a.panel_w, 0));
        ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x - a.panel_w, io.DisplaySize.y));
        ImGui::Begin("##texview", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_HorizontalScrollbar);
        if (t != (ImTextureID)0 && a.tpl_image < (int)a.tpl_imgs.size()) {
            const MvImage& im = a.tpl_imgs[std::min(a.tpl_image, (int)a.tpl_imgs.size() - 1)];
            float avail = std::min(io.DisplaySize.x - a.panel_w - 40.0f, io.DisplaySize.y - 60.0f);
            float s = std::max(1.0f, std::floor(avail / (float)std::max(im.w, im.h)));

            ImGui::Text("%d x %d, GX format %d", im.w, im.h, im.format);
            ImGui::Image(t, ImVec2((float)im.w * s, (float)im.h * s));
        } else {
            ImGui::TextUnformatted("This texture could not be decoded.");
        }
        ImGui::End();
    }
}

void camera_input(App& a, float vp_x0)
{
    ImGuiIO& io = ImGui::GetIO();

    if (a.model == nullptr || io.WantCaptureMouse || io.MousePos.x < vp_x0) {
        return;
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) {
        a.view.yaw -= io.MouseDelta.x * 0.01f;
        a.view.pitch = std::max(-1.5f, std::min(1.5f, a.view.pitch + io.MouseDelta.y * 0.01f));
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        float k = a.view.dist * 0.0015f;
        float right[3] = { std::cos(a.view.yaw), 0.0f, -std::sin(a.view.yaw) };

        a.view.target[0] -= right[0] * io.MouseDelta.x * k;
        a.view.target[2] -= right[2] * io.MouseDelta.x * k;
        a.view.target[1] += io.MouseDelta.y * k;
    }
    if (io.MouseWheel != 0.0f) {
        a.view.dist = std::max(1.0f, a.view.dist * std::pow(0.9f, io.MouseWheel));
    }
}

/* Finds an entry by "monster:<id>" (0x.. or decimal), "<group index>:<id>" or the plain monster id. */
int find_entry(const MvCatalog* c, const std::string& sel)
{
    int group = 0;
    std::string num = sel;
    size_t colon = sel.find(':');

    if (colon != std::string::npos) {
        std::string g = sel.substr(0, colon);

        num = sel.substr(colon + 1);
        group = g == "monster" ? 0 : (g == "scene" ? 1 : std::atoi(g.c_str()));
    }
    int id = (int)std::strtol(num.c_str(), nullptr, 0);

    for (int i = 0; i < c->n; i++) {
        if (c->e[i].group == group && c->e[i].id == id) {
            return i;
        }
    }
    return -1;
}

std::vector<int> parse_ids(const std::string& list)
{
    std::vector<int> v;
    size_t p = 0;

    while (p < list.size()) {
        size_t q = list.find(',', p);

        if (q == std::string::npos) {
            q = list.size();
        }
        v.push_back((int)std::strtol(list.substr(p, q - p).c_str(), nullptr, 0));
        p = q + 1;
    }
    return v;
}

/* Is every pixel of a PNG written by port_screenshot_png (stored deflate blocks, 8-bit RGB) the same colour? A window capture that the
 * compositor has not updated yet is one flat colour. */
bool png_uniform(const char* path)
{
    FILE* f = std::fopen(path, "rb");
    std::vector<uint8_t> d;
    size_t pos = 8;
    uint32_t width = 0;
    std::vector<uint8_t> idat;

    if (f == nullptr) {
        return false;
    }
    {
        uint8_t buf[65536];
        size_t n;

        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
            d.insert(d.end(), buf, buf + n);
        }
        std::fclose(f);
    }
    while (pos + 12 <= d.size()) {
        uint32_t len = (uint32_t)d[pos] << 24 | (uint32_t)d[pos + 1] << 16 | (uint32_t)d[pos + 2] << 8 | d[pos + 3];

        if (std::memcmp(&d[pos + 4], "IHDR", 4) == 0) {
            width = (uint32_t)d[pos + 8] << 24 | (uint32_t)d[pos + 9] << 16 | (uint32_t)d[pos + 10] << 8 | d[pos + 11];
        } else if (std::memcmp(&d[pos + 4], "IDAT", 4) == 0 && pos + 8 + len <= d.size()) {
            idat.insert(idat.end(), d.begin() + (long)pos + 8, d.begin() + (long)pos + 8 + len);
        }
        pos += 12 + len;
    }
    if (idat.size() < 8 || width == 0) {
        return false;
    }
    {
        /* raw = rows of (filter byte + width * 3 bytes), inside stored blocks: header byte, LEN, NLEN */
        std::vector<uint8_t> raw;
        size_t p = 2;

        while (p + 5 <= idat.size()) {
            size_t n = idat[p + 1] | (size_t)idat[p + 2] << 8;

            if (p + 5 + n > idat.size()) {
                break;
            }
            raw.insert(raw.end(), idat.begin() + (long)p + 5, idat.begin() + (long)p + 5 + (long)n);
            if (idat[p] & 1) {
                break;
            }
            p += 5 + n;
        }
        size_t row = (size_t)width * 3 + 1;

        if (raw.size() < row + 4) {
            return false;
        }
        for (size_t i = 0; i < raw.size(); i++) {
            if (i % row != 0 && raw[i] != raw[1 + (i % row - 1) % 3]) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

int main(int argc, char* argv[])
{
    App a;
    Options& o = a.opt;
    char err[300] = "";

    port_attach_console();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (const char* d = std::getenv("YUGIOH_DISC")) {
        o.disc = d;
    }
    for (int i = 1; i < argc; i++) {
        std::string s = argv[i];
        auto next = [&](std::string& dst) {
            if (i + 1 < argc) {
                dst = argv[++i];
            }
        };

        if (s == "--disc") next(o.disc);
        else if (s == "--out" || s == "--export-dir") next(o.out_dir);
        else if (s == "--test-ui") next(o.test_ui);
        else if (s == "--user-dir") next(o.user_dir);
        else if (s == "--screenshot") next(o.screenshot);
        else if (s == "--screenshot-dir") next(o.shot_dir);
        else if (s == "--shot-ids") next(o.shot_ids);
        else if (s == "--select") next(o.select);
        else if (s == "--export-all") next(o.export_all);
        else if (s == "--export-ids") next(o.export_ids);
        else if (s == "--export-groups") next(o.export_groups);
        else if (s == "--export-textures") next(o.export_textures_dir);
        else if (s == "--list") o.list = true;
        else if (s == "--no-verify") o.verify = false;
        else if (s == "--no-anim") o.anim = false;
        else if (s == "--shot-ui") o.shot_ui = true;
        else if (s == "--shot-no-grid") o.shot_grid = false;
        else if (s == "--follow") o.follow = true;
        else if (s == "--fps" && i + 1 < argc) o.fps = std::max(1, std::atoi(argv[++i]));
        else if (s == "--shot-yaw" && i + 1 < argc) o.shot_yaw = (float)std::atof(argv[++i]);
        else if (s == "--shot-pitch" && i + 1 < argc) o.shot_pitch = (float)std::atof(argv[++i]);
        else if (s == "--shot-set" && i + 1 < argc) o.shot_set = std::atoi(argv[++i]);
        else if (s == "--shot-frame" && i + 1 < argc) o.shot_frame = (float)std::atof(argv[++i]);
        else if (s == "--text" && i + 1 < argc) o.dump_text = argv[++i];
        else if (s == "--info" && i + 1 < argc) o.info_ids = argv[++i];
        else if (s == "--roundtrip" && i + 1 < argc) o.roundtrip = argv[++i];
        else if (s == "--arcdump" && i + 1 < argc) o.arcdump = argv[++i];
        else if (s == "--import" && i + 1 < argc) o.import_gltf = argv[++i];
        else if (s == "--donor" && i + 1 < argc) o.import_donor = argv[++i];
        else if (s == "--import-out" && i + 1 < argc) o.import_out = argv[++i];
        else if (s == "--override" && i + 1 < argc) o.overrides.push_back(argv[++i]);
        else if (s == "--keep-matanim") o.keep_matanim = true;
        else if (s == "--tex-format" && i + 1 < argc) {
            std::string f = argv[++i];
            o.tex_format = f == "cmpr" ? 14 : f == "rgb5a3" ? 5 : f == "rgba8" ? 6 : -1;
        }
        else if (s == "--roundtrip-groups" && i + 1 < argc) o.roundtrip_groups = argv[++i];
        else if (s == "--window-pos" && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &o.win_x, &o.win_y);
        else if (s == "--window" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &o.win_w, &o.win_h);
        else if (s == "--help" || s == "-h") {
            std::printf("fk_modelview --disc <iso> [--window-pos X,Y] [--window WxH] [--user-dir D] [--out D]\n"
                        "  --list                       print the catalogue\n"
                        "  --text <id>                  print a message of the text bank\n"
                        "  --info <sel,sel,..>          print what model archives hold (no window); sel = monster id, or group:id (1 scenes, 2 arena pieces id = arena*100+piece, 3 stage pieces)\n"
                        "  --select <monster:ID>        open an entry at start (ID may be 0x..)\n"
                        "  --export-dir <dir>           the export folder of the panel for this run (otherwise the last one used, kept in the user dir)\n"
                        "  --test-ui <a,..>             test hook: run panel actions (model,modeltex,tpl,allmonsters,alltextures,browse) without clicks, then exit\n"
                        "  --export-all <dir>           export every monster to glTF (+ PNG textures), then exit\n"
                        "  --export-ids <a,b,..>        with --export-all: only these ids\n"
                        "  --export-groups <g,g,..>     with --export-all: catalogue groups to export (0 monsters, 1 event scenes, 2 arena scenery, 3 stage scenery; default 0)\n"
                        "  --export-textures <dir>      export every TPL texture file and the textures of every model as PNG, then exit\n"
                        "  --no-anim, --fps N           glTF export without animations / baked at N samples per second\n"
                        "  --screenshot <png> --select S   draw the entry once and save the window as PNG, then exit\n"
                        "  --screenshot-dir <dir> --shot-ids a,b,..   one PNG per monster id\n"
                        "  --shot-yaw/--shot-pitch/--shot-set/--shot-frame, --shot-ui   camera, pose and panel for screenshots\n"
                        "  --roundtrip <ids|all>        archive writer test: write each model archive back (original layout: byte compare; every block\n"
                        "                               moved: relocations and the decoded model compared), no window; --roundtrip-groups g,g (default 0)\n"
                        "  --import <file.gltf|.glb> --donor <monster id> --import-out <file.dat>\n"
                        "                               import a model onto the donor's skeleton and animations (port/modelview/IMPORT.md); with\n"
                        "                               --screenshot the result is drawn; --tex-format cmpr|rgb5a3|rgba8, --keep-matanim\n"
                        "  --override <id>=<file.dat>   show this archive for monster <id> instead of the disc's (repeatable)\n"
                        "  --arcdump <sel>              print the joints, DObjs, PObjs and vertex formats of an archive\n"
                        "  --no-verify                  accept a disc that is not the USA GYFEA4\n");
            return 0;
        }
    }
    if (o.disc.empty()) {
        std::fprintf(stderr, "fk_modelview: pass --disc <GYFEA4 image> (or set YUGIOH_DISC). --help lists the options.\n");
        return 2;
    }
    a.disc = mv_disc_open(o.disc.c_str(), o.verify ? 1 : 0, err, sizeof(err));
    if (a.disc == nullptr) {
        std::fprintf(stderr, "fk_modelview: %s\n", err);
        return 1;
    }
    if (err[0] != '\0') {
        std::fprintf(stderr, "fk_modelview: %s\n", err);
    }
    a.cat = mv_catalog_build(a.disc);
    if (a.cat == nullptr || a.cat->n == 0) {
        std::fprintf(stderr, "fk_modelview: the disc has none of the expected archives\n");
        return 1;
    }
    if (!o.dump_text.empty()) {
        for (int id : parse_ids(o.dump_text)) {
            char t[512];

            mv_text_message(a.disc, id, t, sizeof(t));
            std::printf("%d: %s\n", id, t);
        }
        return 0;
    }
    if (o.list) {
        for (int i = 0; i < a.cat->n; i++) {
            std::printf("%4d  [%s]  %s  (%s +0x%X, %u bytes)\n", i, a.cat->group_name[a.cat->e[i].group], a.cat->e[i].label, a.cat->e[i].path,
                        (unsigned)a.cat->e[i].offset, (unsigned)a.cat->e[i].size);
        }
        return 0;
    }

    if (!o.arcdump.empty()) { /* no window: joints, DObjs, PObjs and vertex formats of an archive as the importer sees them */
        int e = find_entry(a.cat, o.arcdump);
        char err2[200] = "";
        MvModel* m = e >= 0 ? mv_model_load(a.disc, &a.cat->e[e], err2, sizeof(err2)) : nullptr;

        if (m == nullptr) {
            std::printf("%s: cannot load %s\n", o.arcdump.c_str(), err2);
            return 1;
        }
        size_t rn = 0;
        const uint8_t* raw = mv_model_raw(m, &rn);
        HaArc* arc = ha_parse(raw, rn, err2, sizeof(err2));
        AwModel wm;

        if (arc == nullptr || !aw_walk(arc, &wm, err2, sizeof(err2))) {
            std::printf("cannot walk: %s\n", err2);
            return 1;
        }
        aw_dump(&wm, stdout);
        aw_free(&wm);
        ha_free(arc);
        mv_model_free(m);
        return 0;
    }

    if (!o.roundtrip.empty()) { /* no window: the archive writer's round trip (port/docs/model-import.md) */
        std::vector<int> ids = o.roundtrip == "all" ? std::vector<int>() : parse_ids(o.roundtrip);
        std::vector<int> groups = o.roundtrip_groups.empty() ? std::vector<int>{ 0 } : parse_ids(o.roundtrip_groups);
        int n = 0, ident = 0, moved = 0, equiv = 0, fail = 0;

        for (int i = 0; i < a.cat->n; i++) {
            const MvEntry& en = a.cat->e[i];
            MvRoundtrip r;

            if (en.kind != MV_KIND_MODEL || std::find(groups.begin(), groups.end(), en.group) == groups.end() ||
                (!ids.empty() && std::find(ids.begin(), ids.end(), en.id) == ids.end())) {
                continue;
            }
            n++;
            if (!mv_roundtrip_entry(a.disc, &en, &r)) {
                std::printf("%-40s FAILED: %s\n", en.label, r.msg);
                fail++;
                continue;
            }
            ident += r.identical;
            moved += r.moved_relocs_ok;
            equiv += r.moved_equivalent;
            std::printf("%-40s %7u bytes %5d blocks %5d pointers  original layout: %s%s  moved: relocations %s, model %s%s%s\n", en.label,
                        (unsigned)r.file_size, r.blocks, r.pointers, r.identical ? "identical" : "DIFFERS", r.tail_zero ? "" : " (record tail not zero)",
                        r.moved_relocs_ok ? "ok" : "BAD", r.moved_equivalent ? "same" : "DIFFERS", r.msg[0] ? ": " : "", r.msg);
            if (!r.identical) {
                std::printf("    first difference at 0x%X (written %u bytes)\n", (unsigned)r.first_diff, (unsigned)r.written_size);
            }
        }
        std::printf("round trip: %d archives, %d byte-identical, %d moved with correct relocations, %d decode the same, %d failed\n", n, ident, moved, equiv,
                    fail);
        return (ident == n && equiv == n) ? 0 : 1;
    }

    if (!o.info_ids.empty()) { /* no window: what a model archive holds (the rest pose is the file's, without the game's IK solve) */
        std::vector<std::string> sels;
        for (size_t p = 0; p < o.info_ids.size();) {
            size_t q = o.info_ids.find(',', p);

            if (q == std::string::npos) {
                q = o.info_ids.size();
            }
            sels.push_back(o.info_ids.substr(p, q - p));
            p = q + 1;
        }
        for (const std::string& sel : sels) {
            int e = find_entry(a.cat, sel);
            char err2[200] = "";

            if (e < 0) {
                std::printf("%s: no such entry\n", sel.c_str());
                continue;
            }
            MvModel* m = mv_model_load(a.disc, &a.cat->e[e], err2, sizeof(err2));

            if (m == nullptr) {
                std::printf("%s: cannot load: %s\n", a.cat->e[e].label, err2);
                continue;
            }
            const MvModelInfo* in = mv_model_info(m);
            int lens[MV_MAX_SETS];

            mv_model_anim_lengths(m, lens);
            std::printf("%s\n  archive %u bytes, %d model set(s), %d joints, %d DObjs, %d PObjs (%d envelope, %d shape-animated), %d MObjs, %d textures, camera %d, lights %d, fog %d\n  animation sets (frames):",
                        a.cat->e[e].label, in->raw_size, in->n_sets, in->joints, in->dobjs, in->pobjs, in->envelope_pobjs, in->shape_pobjs, in->mobjs, in->textures,
                        in->has_camera, in->n_lights, in->has_fog);
            for (int i = 0; i < MV_MAX_SETS; i++) {
                if (lens[i] > 0) {
                    std::printf(" %d:%d", i, lens[i]);
                }
            }
            std::printf("\n  rest-pose bounds: %.1f %.1f %.1f .. %.1f %.1f %.1f\n", in->bmin[0], in->bmin[1], in->bmin[2], in->bmax[0], in->bmax[1], in->bmax[2]);
            mv_model_free(m);
        }
        return 0;
    }

    /* graphics */
    AuroraConfig config = {};
    config.appName = "fk_modelview";
    config.logCallback = log_cb;
    config.logLevel = LOG_INFO;
    config.mem1Size = MEM1_DEFAULT_SIZE;
    config.mem2Size = 0;
    config.windowWidth = (uint32_t)o.win_w;
    config.windowHeight = (uint32_t)o.win_h;
    config.windowPosX = o.win_x;
    config.windowPosY = o.win_y;
    config.vsync = true;
    config.msaa = 4;
    if (!o.user_dir.empty()) {
        mv_mkdir(o.user_dir.c_str());
        config.userPath = o.user_dir.c_str();
    }
    AuroraInfo init_info = aurora_initialize(argc, argv, &config);
    if (!aurora_dvd_open(o.disc.c_str())) { /* HSD_InitComponent calls DVDInit, which needs a disc open */
        std::fprintf(stderr, "fk_modelview: Aurora cannot open the disc\n");
        aurora_shutdown();
        return 1;
    }
    if (!mv_gfx_init()) {
        std::fprintf(stderr, "fk_modelview: the HSD library did not start\n");
        aurora_shutdown();
        return 1;
    }
    for (const std::string& ov : o.overrides) { /* --override id=file.dat */
        size_t eq = ov.find('=');
        int e = eq == std::string::npos ? -1 : find_entry(a.cat, "monster:" + ov.substr(0, eq));
        std::ifstream in(eq == std::string::npos ? std::string() : ov.substr(eq + 1), std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

        if (e < 0 || bytes.empty()) {
            std::fprintf(stderr, "fk_modelview: --override %s: no such monster or file\n", ov.c_str());
            aurora_shutdown();
            return 1;
        }
        mv_model_set_override(a.cat->e[e].path, a.cat->e[e].offset, bytes.data(), bytes.size());
    }
    if (!o.import_gltf.empty()) { /* import: needs HSD up (the donor's rest pose comes from the game's own joint tree) */
        int e = find_entry(a.cat, "monster:" + (o.import_donor.empty() ? std::string("0") : o.import_donor));
        char err2[400] = "";
        MvModel* donor = e >= 0 ? mv_model_load(a.disc, &a.cat->e[e], err2, sizeof(err2)) : nullptr;
        MvImportOptions io{};
        MvImportReport rep{};
        size_t n = 0;

        if (donor == nullptr) {
            std::fprintf(stderr, "fk_modelview: donor %s: %s\n", o.import_donor.c_str(), e < 0 ? "no such monster" : err2);
            aurora_shutdown();
            return 1;
        }
        io.tex_format = o.tex_format;
        io.keep_matanim = o.keep_matanim ? 1 : 0;
        io.pos_s16 = -1;
        io.size_cap = 0x80000;
        uint8_t* arc = mv_import_gltf(donor, o.import_gltf.c_str(), &io, &n, &rep, err2, sizeof(err2));
        std::printf("%s", rep.log);
        if (arc == nullptr) {
            std::fprintf(stderr, "fk_modelview: import failed: %s\n", err2);
            mv_model_free(donor);
            aurora_shutdown();
            return 1;
        }
        std::printf("import: %d meshes, %d primitives, %d vertices, %d triangles -> %d DObjs, %d PObjs, %d envelopes; materials %d reused, %d new; "
                    "textures %d reused, %d new; %d blocks dropped; archive %u -> %u bytes (record 0x80000)\n",
                    rep.meshes, rep.prims, rep.verts, rep.tris, rep.dobjs, rep.pobjs, rep.envelopes, rep.materials_reused, rep.materials_new,
                    rep.textures_reused, rep.textures_new, rep.dropped_blocks, (unsigned)rep.old_size, (unsigned)rep.new_size);
        /* check: the converter must accept the result */
        {
            MvModel* chk = mv_model_load_bytes(&a.cat->e[e], arc, n, err2, sizeof(err2));

            if (chk == nullptr) {
                std::fprintf(stderr, "fk_modelview: the imported archive does not load: %s\n", err2);
                free(arc);
                mv_model_free(donor);
                aurora_shutdown();
                return 1;
            }
            const MvModelInfo* in = mv_model_info(chk);
            std::printf("loads: %d joints, %d DObjs, %d PObjs (%d envelope), %d textures\n", in->joints, in->dobjs, in->pobjs, in->envelope_pobjs, in->textures);
            mv_model_free(chk);
        }
        if (!o.import_out.empty()) {
            FILE* f = std::fopen(o.import_out.c_str(), "wb");

            if (f == nullptr || std::fwrite(arc, 1, n, f) != n) {
                std::fprintf(stderr, "fk_modelview: cannot write %s\n", o.import_out.c_str());
                if (f != nullptr) {
                    std::fclose(f);
                }
                free(arc);
                aurora_shutdown();
                return 1;
            }
            std::fclose(f);
            std::printf("wrote %s\n", o.import_out.c_str());
        }
        mv_model_set_override(a.cat->e[e].path, a.cat->e[e].offset, arc, n);
        free(arc);
        mv_model_free(donor);
        if (o.screenshot.empty() && o.shot_dir.empty() && o.export_all.empty()) {
            aurora_shutdown();
            return 0;
        }
        if (o.select.empty()) {
            o.select = "monster:" + o.import_donor;
        }
    }
    a.view.fov_deg = 40.0f;
    a.view.lighting = 1;
    a.view.grid = o.shot_grid ? 1 : 0;
    a.view.show_xlu = 1;
    a.view.light_ambient = 0.55f;
    a.view.light_diffuse = 0.75f;
    a.view.light_follows_camera = 1;
    a.view.light_yaw = -0.6f;
    a.view.light_pitch = 0.7f;
    a.view.bg[0] = 0.16f;
    a.view.bg[1] = 0.17f;
    a.view.bg[2] = 0.20f;
    a.view.dist = 300.0f;
    a.view.pitch = 0.18f;
    a.view.yaw = 0.55f;
    if (init_info.userPath != nullptr && init_info.userPath[0] != '\0') {
        a.user_path = init_info.userPath;
        a.settings_file = a.user_path + ((a.user_path.back() == '/' || a.user_path.back() == '\\') ? "" : "/") + "fk_modelview.ini";
        load_settings(a);
    }
    if (!o.out_dir.empty()) {
        std::snprintf(a.out_dir, sizeof(a.out_dir), "%s", o.out_dir.c_str()); /* the flag wins over the remembered folder for this run */
        a.dir_cli = true;
    }
    a.export_anim = o.anim;
    a.follow = o.follow;

    /* batch work, one item per frame so the window stays alive */
    enum class Job { None, ExportAll, ExportTextures, Screenshots } job = Job::None;
    std::vector<int> job_items;
    size_t job_pos = 0;
    int shot_wait = 0, shot_tries = 0;
    int ok = 0, failed = 0, skipped = 0;
    std::string job_dir;
    bool job_gui = false; /* started from the panel (or the test hook): the window stays, the result goes to the panel */
    std::vector<int> test_acts;
    size_t test_pos = 0;
    int test_wait = 20;

    if (!o.export_all.empty()) {
        job = Job::ExportAll;
        job_dir = o.export_all;
        std::vector<int> ids = o.export_ids.empty() ? std::vector<int>() : parse_ids(o.export_ids);
        std::vector<int> groups = o.export_groups.empty() ? std::vector<int>{ 0 } : parse_ids(o.export_groups);
        for (int i = 0; i < a.cat->n; i++) {
            const MvEntry& en = a.cat->e[i];

            if (en.kind == MV_KIND_MODEL && std::find(groups.begin(), groups.end(), en.group) != groups.end() &&
                (ids.empty() || std::find(ids.begin(), ids.end(), en.id) != ids.end())) {
                job_items.push_back(i);
            }
        }
    } else if (!o.export_textures_dir.empty()) {
        job = Job::ExportTextures;
        job_dir = o.export_textures_dir;
        for (int i = 0; i < a.cat->n; i++) {
            job_items.push_back(i);
        }
    } else if (!o.shot_dir.empty() || !o.screenshot.empty()) {
        job = Job::Screenshots;
        if (!o.shot_dir.empty()) {
            mv_mkdir(o.shot_dir.c_str());
            for (int id : parse_ids(o.shot_ids)) {
                int e = find_entry(a.cat, "monster:" + std::to_string(id));

                if (e >= 0) {
                    job_items.push_back(e);
                }
            }
        } else {
            int e = find_entry(a.cat, o.select.empty() ? "monster:0" : o.select);

            if (e >= 0) {
                job_items.push_back(e);
            }
        }
    } else if (!o.select.empty()) {
        int e = find_entry(a.cat, o.select);

        if (e >= 0) {
            select_entry(a, e);
            a.group = a.cat->e[e].group;
        }
    } else {
        for (int i = 0; i < a.cat->n; i++) { /* start on the first monster */
            if (a.cat->e[i].group == 0) {
                select_entry(a, i);
                break;
            }
        }
    }
    if (job != Job::None && job_items.empty()) {
        std::fprintf(stderr, "fk_modelview: nothing to do (check --select / --shot-ids / --export-ids)\n");
        aurora_shutdown();
        return 1;
    }

    bool exiting = false, paused = false;
    int exit_code = 0;
    unsigned frame_no = 0;
    double last_t = 0;
    (void)last_t;

    while (!exiting) {
        const AuroraEvent* event = aurora_update();
        for (; event != nullptr && event->type != AURORA_NONE; ++event) {
            if (event->type == AURORA_EXIT) {
                exiting = true;
            } else if (event->type == AURORA_PAUSED) {
                paused = true;
            } else if (event->type == AURORA_UNPAUSED) {
                paused = false;
            }
        }
        if (exiting || paused || !aurora_begin_frame()) {
            continue;
        }
        frame_no++;
        AuroraWindowSize ws = aurora_get_window_size();
        ImGuiIO& io = ImGui::GetIO();
        const bool clean = job != Job::None && !job_gui && !o.shot_ui;
        float sx = io.DisplaySize.x > 0 ? (float)ws.fb_width / io.DisplaySize.x : 1.0f;
        float sy = io.DisplaySize.y > 0 ? (float)ws.fb_height / io.DisplaySize.y : 1.0f;
        float panel = clean ? 0.0f : a.panel_w;

        /* folder dialog answer, panel-started batch jobs, test hook */
        poll_folder_pick(a);
        if (a.job_req != ACT_NONE && job == Job::None) {
            std::vector<int> ids = o.export_ids.empty() ? std::vector<int>() : parse_ids(o.export_ids);

            job = a.job_req == ACT_ALL_MONSTERS ? Job::ExportAll : Job::ExportTextures;
            job_dir = a.out_dir;
            job_items.clear();
            job_pos = 0;
            ok = failed = skipped = 0;
            g_job_errors.clear();
            for (int i = 0; i < a.cat->n; i++) {
                const MvEntry& en = a.cat->e[i];

                if (job == Job::ExportAll) {
                    if (en.group == 0 && (ids.empty() || std::find(ids.begin(), ids.end(), en.id) != ids.end())) {
                        job_items.push_back(i);
                    }
                } else {
                    job_items.push_back(i);
                }
            }
            job_gui = true;
            a.job_req = ACT_NONE;
        }
        a.job_running = job_gui && job != Job::None;
        if (!o.test_ui.empty() && test_acts.empty() && test_pos == 0) {
            size_t p = 0;

            while (p < o.test_ui.size()) {
                size_t q = o.test_ui.find(',', p);
                std::string t = o.test_ui.substr(p, q == std::string::npos ? std::string::npos : q - p);

                test_acts.push_back(t == "model" ? ACT_MODEL : t == "modeltex" ? ACT_MODEL_TEX : t == "tpl" ? ACT_TPL_IMAGES : t == "allmonsters" ? ACT_ALL_MONSTERS :
                                    t == "alltextures" ? ACT_ALL_TEXTURES : -1);
                p = q == std::string::npos ? o.test_ui.size() : q + 1;
            }
        }
        if (!o.test_ui.empty() && !a.job_running && !g_pick_open && a.pending == ACT_NONE && a.job_req == ACT_NONE) {
            if (test_wait > 0) {
                test_wait--;
            } else if (test_pos < test_acts.size()) {
                int act = test_acts[test_pos++];

                std::printf("[test-ui] action %d\n", act);
                if (act < 0) {
                    browse_folder(a);
                } else {
                    request_action(a, act);
                }
                test_wait = 20;
            } else {
                exiting = true; /* everything ran and no dialog or job is pending */
            }
        }

        /* jobs */
        if (job == Job::ExportAll || job == Job::ExportTextures) {
            if (job_pos < job_items.size()) {
                const MvEntry& e = a.cat->e[job_items[job_pos]];
                char base[64], err2[200] = "";

                job_pos++;
                if (job == Job::ExportAll) {
                    MvModel* m = mv_model_load(a.disc, &e, err2, sizeof(err2));

                    entry_base(e, base, sizeof(base));
                    if (m == nullptr) {
                        report_fail("FAIL load %s: %s\n", e.label, err2);
                        failed++;
                    } else {
                        MvExportOptions eo{};
                        MvExportStats st{};

                        eo.animations = a.export_anim;
                        eo.bake_fps = o.fps;
                        if (mv_export_gltf(m, job_dir.c_str(), base, &eo, &st, err2, sizeof(err2)) == 0) {
                            std::printf("OK   %s: %d nodes, %d prims, %d tris, %d tex, %d skinned, %d clips, pose offset %.2f, %d IK/scaled%s%s\n", e.label, st.nodes, st.prims, st.tris,
                                        st.textures, st.skinned_prims, st.anim_clips, st.skin_bind_error, st.rest_differs, st.shape_prims_skipped ? " [shape anims skipped]" : "",
                                        st.right_matrix_prims ? " [non-root envelope]" : "");
                            ok++;
                        } else {
                            report_fail("FAIL export %s: %s\n", e.label, err2);
                            failed++;
                        }
                        mv_model_free(m);
                    }
                } else if (e.kind == MV_KIND_TPL) {
                    MvTpl* t = mv_tpl_load(a.disc, &e, err2, sizeof(err2));
                    std::string sub = job_dir + "/textures/" + (e.path + 8);

                    if (t != nullptr) {
                        mv_mkdir(sub.c_str());
                        for (int k = 0; k < mv_tpl_count(t); k++) {
                            MvImage im;
                            char p[700];

                            if (mv_tpl_image(t, k, &im)) {
                                std::snprintf(p, sizeof(p), "%s/%s_%03d_%d.png", sub.c_str(), e.group >= 4 ? "tex" : "tex", e.id, k);
                                if (mv_png_write(p, im.rgba, im.w, im.h)) {
                                    ok++;
                                } else {
                                    failed++;
                                }
                                mv_image_free(&im);
                            } else {
                                report_fail("FAIL %s image %d: cannot decode\n", e.label, k);
                                failed++;
                            }
                        }
                        mv_tpl_free(t);
                    } else if (std::strstr(err2, "not a TPL") != nullptr) {
                        report_fail("SKIP %s: %s (no picture in this member)\n", e.label, err2);
                        skipped++;
                    } else {
                        report_fail("FAIL %s: %s\n", e.label, err2);
                        failed++;
                    }
                } else {
                    MvModel* m = mv_model_load(a.disc, &e, err2, sizeof(err2));

                    if (m != nullptr) {
                        entry_base(e, base, sizeof(base));
                        std::string sub = job_dir + "/model_textures";
                        int want = mv_model_info(m)->textures, got = mv_export_textures(m, sub.c_str(), base);

                        ok += got;
                        if (got != want) {
                            report_fail("FAIL %s: %d of %d textures decoded\n", e.label, got, want);
                            failed += want - got;
                        }
                        mv_model_free(m);
                    } else {
                        report_fail("FAIL %s: %s\n", e.label, err2);
                        failed++;
                    }
                }
                if (job_pos % 20 == 0) {
                    std::printf("... %zu of %zu\n", job_pos, job_items.size());
                }
                if (job_gui) {
                    std::snprintf(a.export_msg, sizeof(a.export_msg), "Exporting %zu of %zu to %s ...", job_pos, job_items.size(), job_dir.c_str());
                }
            } else {
                std::printf("%s: %d ok, %d failed, %d skipped\n", job == Job::ExportAll ? "export" : "textures", ok, failed, skipped);
                if (job_gui) {
                    std::string m = std::string(job == Job::ExportAll ? "Exported " : "Exported textures: ") + std::to_string(ok) +
                                    (job == Job::ExportAll ? " monster(s)" : " image(s)") + " to " + job_dir + (failed != 0 ? "; " + std::to_string(failed) + " failed" : "") +
                                    (skipped != 0 ? "; " + std::to_string(skipped) + " skipped (no picture)" : "") + ".";
                    for (const std::string& er : g_job_errors) {
                        m += "\n" + er;
                    }
                    set_msg(a, m);
                    job = Job::None;
                    job_gui = false;
                    job_items.clear();
                    job_pos = 0;
                } else {
                    exit_code = failed != 0 ? 1 : 0;
                    exiting = true;
                }
            }
        } else if (job == Job::Screenshots) {
            if (shot_wait == 0 && job_pos < job_items.size()) {
                select_entry(a, job_items[job_pos]);
                if (o.shot_set >= 0 && a.model != nullptr) {
                    a.anim_set = o.shot_set;
                    a.frame = o.shot_frame;
                } else {
                    a.anim_set = -1;
                }
                a.playing = false;
                shot_wait = 16; /* frames until the picture is on screen for the window capture (6 was not always enough) */
            } else if (shot_wait > 0 && --shot_wait == 0) {
                char p[700];
                const MvEntry& e = a.cat->e[job_items[job_pos]];

                if (!o.shot_dir.empty()) {
                    std::snprintf(p, sizeof(p), "%s/monster_%03d.png", o.shot_dir.c_str(), e.id);
                } else {
                    std::snprintf(p, sizeof(p), "%s", o.screenshot.c_str());
                }
                bool saved = port_screenshot_png(p) != 0;

                if (saved && png_uniform(p) && shot_tries < 6) {
                    shot_tries++; /* the compositor had not shown the picture yet (or nothing was drawn): wait and capture again */
                    shot_wait = 15;
                } else {
                    if (saved) {
                        if (shot_tries > 0) {
                            std::printf("(captured after %d retries)\n", shot_tries);
                        }
                        std::printf("OK   %s -> %s\n", e.label, p);
                        std::printf("camera target %.4f %.4f %.4f dist %.4f yaw %.4f pitch %.4f fov %.2f viewport %dx%d\n", a.view.target[0], a.view.target[1],
                                    a.view.target[2], a.view.dist, a.view.yaw, a.view.pitch, a.view.fov_deg, a.view.vp_w, a.view.vp_h);
                        ok++;
                    } else {
                        report_fail("FAIL screenshot %s\n", e.label);
                        failed++;
                    }
                    shot_tries = 0;
                    job_pos++;
                }
            }
            if (job_pos >= job_items.size() && shot_wait == 0) {
                exit_code = failed != 0 ? 1 : 0;
                exiting = true;
            }
        }

        /* animation */
        if (a.model != nullptr) {
            int lens[MV_MAX_SETS];

            mv_model_anim_lengths(a.model, lens);
            if (a.anim_set >= 0 && lens[a.anim_set] > 0) {
                if (a.playing) {
                    a.frame += io.DeltaTime * 30.0f * a.speed;
                    if (a.frame > (float)lens[a.anim_set]) {
                        a.frame = std::fmod(a.frame, (float)lens[a.anim_set]);
                    }
                }
                mv_model_pose(a.model, a.anim_set, a.frame);
            } else {
                mv_model_pose(a.model, -1, 0);
            }
            if (a.follow && a.anim_set >= 0) {
                float bmin[3], bmax[3];

                if (mv_model_pose_bounds(a.model, bmin, bmax)) {
                    float dx = bmax[0] - bmin[0], dy = bmax[1] - bmin[1], dz = bmax[2] - bmin[2];
                    float r = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
                    const MvModelInfo* in = mv_model_info(a.model);
                    float rest = 0.5f * std::sqrt((in->bmax[0] - in->bmin[0]) * (in->bmax[0] - in->bmin[0]) + (in->bmax[1] - in->bmin[1]) * (in->bmax[1] - in->bmin[1]) +
                                                  (in->bmax[2] - in->bmin[2]) * (in->bmax[2] - in->bmin[2]));

                    r = std::max(r, rest * 0.6f); /* the joints are a loose box: never closer than 60% of the rest pose's size */
                    for (int k = 0; k < 3; k++) {
                        a.view.target[k] = (bmin[k] + bmax[k]) * 0.5f;
                    }
                    a.view.dist = std::max(1.0f, r * 2.6f);
                }
            }
        }

        if (!clean) {
            draw_ui(a);
            camera_input(a, panel);
        }
        a.view.vp_x = (int)(panel * sx);
        a.view.vp_y = 0;
        a.view.vp_w = (int)ws.fb_width - a.view.vp_x;
        a.view.vp_h = (int)ws.fb_height;
        if (job != Job::None && job != Job::Screenshots && !job_gui) {
            ImGui::SetNextWindowPos(ImVec2(10, 10));
            ImGui::Begin("##job", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar);
            ImGui::Text("%s: %zu of %zu (%d ok, %d failed)", job == Job::ExportAll ? "Exporting monsters" : "Exporting textures", job_pos, job_items.size(), ok, failed);
            ImGui::End();
        }
        (void)sy;
        mv_model_draw(a.model, &a.view);
        aurora_end_frame();
    }
    mv_model_free(a.model);
    mv_tpl_free(a.tpl);
    mv_catalog_free(a.cat);
    aurora_shutdown();
    mv_disc_close(a.disc);
    return exit_code;
}
