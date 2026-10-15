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

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "mv_core.h"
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
    std::string export_ids, info_ids, export_groups;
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
};

uint64_t g_tick_ns;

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
    if (a.model == nullptr) {
        return;
    }
    char base[64];
    MvExportOptions o{};
    MvExportStats st{};
    char err[200] = "";
    const MvEntry* e = mv_model_entry(a.model);

    entry_base(*e, base, sizeof(base));
    o.animations = a.export_anim;
    o.bake_fps = a.opt.fps;
    if (mv_export_gltf(a.model, dir, base, &o, &st, err, sizeof(err)) == 0) {
        std::snprintf(a.export_msg, sizeof(a.export_msg), "Wrote %s/%s.gltf: %d nodes, %d meshes, %d triangles, %d textures, %d animation clips", dir, base,
                      st.nodes, st.meshes, st.tris, st.textures, st.anim_clips);
    } else {
        std::snprintf(a.export_msg, sizeof(a.export_msg), "Export failed: %s", err);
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

        ImGui::SeparatorText("Export");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##out", "export folder", a.out_dir, sizeof(a.out_dir));
        ImGui::Checkbox("with animations (baked at 30 samples/s)", &a.export_anim);
        ImGui::BeginDisabled(a.out_dir[0] == '\0');
        if (ImGui::Button("glTF")) {
            export_selected(a, a.out_dir);
        }
        ImGui::SameLine();
        if (ImGui::Button("Textures (PNG)")) {
            char base[64];
            const MvEntry* e = mv_model_entry(a.model);

            entry_base(*e, base, sizeof(base));
            int n = mv_export_textures(a.model, a.out_dir, base);
            std::snprintf(a.export_msg, sizeof(a.export_msg), "Wrote %d texture(s) to %s", n, a.out_dir);
        }
        ImGui::EndDisabled();
        if (a.export_msg[0] != '\0') {
            ImGui::TextWrapped("%s", a.export_msg);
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
        ImGui::BeginDisabled(a.out_dir[0] == '\0');
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##outt", "export folder", a.out_dir, sizeof(a.out_dir));
        ImGui::EndDisabled();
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
        else if (s == "--out") next(o.out_dir);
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
        else if (s == "--window-pos" && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &o.win_x, &o.win_y);
        else if (s == "--window" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &o.win_w, &o.win_h);
        else if (s == "--help" || s == "-h") {
            std::printf("fk_modelview --disc <iso> [--window-pos X,Y] [--window WxH] [--user-dir D] [--out D]\n"
                        "  --list                       print the catalogue\n"
                        "  --text <id>                  print a message of the text bank\n"
                        "  --info <sel,sel,..>          print what model archives hold (no window); sel = monster id, or group:id (1 scenes, 2 arena pieces id = arena*100+piece, 3 stage pieces)\n"
                        "  --select <monster:ID>        open an entry at start (ID may be 0x..)\n"
                        "  --export-all <dir>           export every monster to glTF (+ PNG textures), then exit\n"
                        "  --export-ids <a,b,..>        with --export-all: only these ids\n"
                        "  --export-groups <g,g,..>     with --export-all: catalogue groups to export (0 monsters, 1 event scenes, 2 arena scenery, 3 stage scenery; default 0)\n"
                        "  --export-textures <dir>      export every TPL texture file and the textures of every model as PNG, then exit\n"
                        "  --no-anim, --fps N           glTF export without animations / baked at N samples per second\n"
                        "  --screenshot <png> --select S   draw the entry once and save the window as PNG, then exit\n"
                        "  --screenshot-dir <dir> --shot-ids a,b,..   one PNG per monster id\n"
                        "  --shot-yaw/--shot-pitch/--shot-set/--shot-frame, --shot-ui   camera, pose and panel for screenshots\n"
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
    aurora_initialize(argc, argv, &config);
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
    std::snprintf(a.out_dir, sizeof(a.out_dir), "%s", o.out_dir.c_str());
    a.export_anim = o.anim;
    a.follow = o.follow;

    /* batch work, one item per frame so the window stays alive */
    enum class Job { None, ExportAll, ExportTextures, Screenshots } job = Job::None;
    std::vector<int> job_items;
    size_t job_pos = 0;
    int shot_wait = 0, shot_tries = 0;
    int ok = 0, failed = 0, skipped = 0;
    std::string job_dir;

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
        const bool clean = job != Job::None && !o.shot_ui;
        float sx = io.DisplaySize.x > 0 ? (float)ws.fb_width / io.DisplaySize.x : 1.0f;
        float sy = io.DisplaySize.y > 0 ? (float)ws.fb_height / io.DisplaySize.y : 1.0f;
        float panel = clean ? 0.0f : a.panel_w;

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
                        std::printf("FAIL load %s: %s\n", e.label, err2);
                        failed++;
                    } else {
                        MvExportOptions eo{};
                        MvExportStats st{};

                        eo.animations = o.anim;
                        eo.bake_fps = o.fps;
                        if (mv_export_gltf(m, job_dir.c_str(), base, &eo, &st, err2, sizeof(err2)) == 0) {
                            std::printf("OK   %s: %d nodes, %d prims, %d tris, %d tex, %d skinned, %d clips, pose offset %.2f, %d IK/scaled%s%s\n", e.label, st.nodes, st.prims, st.tris,
                                        st.textures, st.skinned_prims, st.anim_clips, st.skin_bind_error, st.rest_differs, st.shape_prims_skipped ? " [shape anims skipped]" : "",
                                        st.right_matrix_prims ? " [non-root envelope]" : "");
                            ok++;
                        } else {
                            std::printf("FAIL export %s: %s\n", e.label, err2);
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
                                std::printf("FAIL %s image %d: cannot decode\n", e.label, k);
                                failed++;
                            }
                        }
                        mv_tpl_free(t);
                    } else if (std::strstr(err2, "not a TPL") != nullptr) {
                        std::printf("SKIP %s: %s (no picture in this member)\n", e.label, err2);
                        skipped++;
                    } else {
                        std::printf("FAIL %s: %s\n", e.label, err2);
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
                            std::printf("FAIL %s: %d of %d textures decoded\n", e.label, got, want);
                            failed += want - got;
                        }
                        mv_model_free(m);
                    } else {
                        std::printf("FAIL %s: %s\n", e.label, err2);
                        failed++;
                    }
                }
                if (job_pos % 20 == 0) {
                    std::printf("... %zu of %zu\n", job_pos, job_items.size());
                }
            } else {
                std::printf("%s: %d ok, %d failed, %d skipped\n", job == Job::ExportAll ? "export" : "textures", ok, failed, skipped);
                exit_code = failed != 0 ? 1 : 0;
                exiting = true;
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
                        std::printf("FAIL screenshot %s\n", e.label);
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
        if (job != Job::None && job != Job::Screenshots) {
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
