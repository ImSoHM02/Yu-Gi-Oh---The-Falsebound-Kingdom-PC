/*
 * The online versus game check's panel and its developer test: see port_menu_versus_check.h.
 */
#include "port_menu_versus_check.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <imgui.h>

#include "port_menu_internal.hpp"

namespace {

/* What is the same, in one line each, for the areas that have no difference line. */
void draw_same(const PortManifest* mine, const PortManifest* theirs, const PortManifestDiff* diff)
{
    bool disc = true, mods = true, settings = true;

    if (theirs == nullptr) {
        return;
    }
    for (int i = 0; i < diff->n; i++) {
        disc &= diff->line[i].area != PORT_MANIFEST_AREA_DISC;
        mods &= diff->line[i].area != PORT_MANIFEST_AREA_MODS;
        settings &= diff->line[i].area != PORT_MANIFEST_AREA_SETTINGS;
        if (diff->line[i].area == PORT_MANIFEST_AREA_FORMAT) {
            return; /* nothing else was compared */
        }
    }
    if (disc) {
        ImGui::TextDisabled("Disc: the same %s", mine->disc_retail ? "retail disc image (USA, GYFEA4)" : "disc image (not the retail dump: edited, or dumped another way)");
    }
    if (mods) {
        if (mine->n_mods == 0) {
            ImGui::TextDisabled("Mods: none on either side");
        } else {
            ImGui::TextDisabled("Mods: the same %d mod%s in the same order", mine->n_mods, mine->n_mods == 1 ? "" : "s");
        }
    }
    if (settings) {
        ImGui::TextDisabled("Game settings: the same");
    }
}

} // namespace

extern "C" int port_menu_versus_check_draw(const PortManifest* mine, const PortManifest* theirs, const PortManifestDiff* diff)
{
    int back = 0;

    ImGui::PushID("versus_check");
    ImGui::TextColored(menu::strong_colour(), "%s", diff->same ? "The two games are the same." : "Cannot start: the two games are not the same.");
    ImGui::Spacing();
    if (!diff->same && ImGui::BeginTable("##diff", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("area", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("text", ImGuiTableColumnFlags_WidthStretch);
        for (int i = 0; i < diff->n; i++) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (i == 0 || diff->line[i - 1].area != diff->line[i].area) {
                ImGui::TextUnformatted(port_manifest_area_name(diff->line[i].area));
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", diff->line[i].text);
        }
        if (diff->more > 0) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::TextDisabled("and %d more (Copy details has every line)", diff->more);
        }
        ImGui::EndTable();
    }
    draw_same(mine, theirs, diff);
    ImGui::Spacing();
    if (ImGui::Button("Copy details")) {
        char* text = port_manifest_report(mine, theirs, diff);

        if (text != nullptr) {
            ImGui::SetClipboardText(text);
            std::free(text);
            menu::toast("The game check is on the clipboard");
        }
    }
    menu::tooltip("Both games' full check (every mod file with its SHA-256) as text, to compare them in a chat.");
    menu::flow("Back");
    if (ImGui::Button("Back")) {
        back = 1;
    }
    menu::take_open_focus("Back");
    ImGui::PopID();
    return back;
}

/* ---- the developer test (Developer tab, --menu-script vscheck=<case>) ----------------------------------------------------- */

namespace menu {

namespace {

const char* const kCases[] = {
    "the same game",
    "battle effects the other way",
    "the first mod missing",
    "an extra mod",
    "a mod one version up",
    "mods in reverse order",
    "another disc image",
    "another build of the program",
    "the other system",
    "cheats on",
    "another release",
};
constexpr int kCaseCount = (int)(sizeof(kCases) / sizeof(kCases[0]));

struct VsTest {
    int sim = 0;
    bool shown = false;      /* a build was asked for */
    const PortManifest* mine = nullptr;
    PortManifest* theirs = nullptr;
    PortManifestDiff diff{};
    int built_sim = -1;
    const PortManifest* built_mine = nullptr;
};
VsTest g_vs;

void simulate(const PortManifest* mine, int sim, PortManifest* out)
{
    port_manifest_free(out);
    port_manifest_copy(out, mine);
    switch (sim) {
    case 1: {
        const char* v = "stub";

        for (int i = 0; i < out->n_settings; i++) {
            if (std::strcmp(out->setting[i].key, "effects.mode") == 0 && std::strcmp(out->setting[i].value, "stub") == 0) {
                v = "c";
            }
        }
        port_manifest_set_setting(out, "effects.mode", "Battle effects", v);
        break;
    }
    case 2:
        if (out->n_mods > 0) {
            std::free(out->mod[0].file);
            std::memmove(&out->mod[0], &out->mod[1], (size_t)(out->n_mods - 1) * sizeof(out->mod[0]));
            out->n_mods--;
        }
        break;
    case 3:
        if (out->n_mods < PORT_MANIFEST_MAX_MODS) {
            PortManifestMod* m = &out->mod[out->n_mods++];

            std::memset(m, 0, sizeof(*m));
            std::snprintf(m->name, sizeof(m->name), "DarkDuelPack");
            std::snprintf(m->title, sizeof(m->title), "Dark Duel Pack");
            std::snprintf(m->version, sizeof(m->version), "1.2");
            std::memset(m->sha256, 'a', 64);
            m->files = 12;
        }
        break;
    case 4:
        if (out->n_mods > 0) {
            std::snprintf(out->mod[0].version, sizeof(out->mod[0].version), "%s+1", mine->mod[0].version[0] != '\0' ? mine->mod[0].version : "1.0");
        }
        break;
    case 5:
        for (int i = 0; i < out->n_mods / 2; i++) {
            PortManifestMod t = out->mod[i];

            out->mod[i] = out->mod[out->n_mods - 1 - i];
            out->mod[out->n_mods - 1 - i] = t;
        }
        break;
    case 6:
        out->disc_sha256[0] = out->disc_sha256[0] == 'f' ? 'e' : 'f';
        out->disc_retail = 0;
        if (out->n_tables > 0) {
            out->table[0].sha256[0] = out->table[0].sha256[0] == 'f' ? 'e' : 'f';
            out->table[0].changed = 1;
        }
        break;
    case 7:
        out->program_sha256[0] = out->program_sha256[0] == 'f' ? 'e' : 'f';
        break;
    case 8:
        std::snprintf(out->platform, sizeof(out->platform), "%s", std::strcmp(mine->platform, "linux") == 0 ? "windows" : "linux");
        break;
    case 9:
        port_manifest_set_setting(out, "cheats", "Cheats", "on");
        break;
    case 10:
        out->format = PORT_MANIFEST_FORMAT + 1;
        break;
    default:
        break;
    }
}

} // namespace

int versus_check_script_op(const char* arg, bool run, char* err, int errlen)
{
    int sim = std::atoi(arg);

    if (arg[0] < '0' || arg[0] > '9' || sim < 0 || sim >= kCaseCount) {
        std::snprintf(err, (size_t)errlen, "menu script: vscheck=<0..%d>, not '%s'", kCaseCount - 1, arg);
        return -1;
    }
    if (run) {
        g_vs.sim = sim;
        g_vs.shown = true;
        g_vs.built_sim = -1;
        port_manifest_local_begin();
    }
    return 0;
}

void draw_versus_check_section()
{
    char msg[256];
    float progress = 0.0f;

    section("Online versus: game check (test)");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("The check two players' games go through before an online versus game (docs/multiplayer-plan.md, section 4): the "
                        "program, the disc image, the disc's tables, the enabled mods and the game settings, each with SHA-256. The other "
                        "player is simulated here from this game's own check. The first build reads the whole disc image (a few seconds); "
                        "later ones take it from the cache.");
    ImGui::PopTextWrapPos();
    if (ImGui::Button("Build this game's check")) {
        g_vs.shown = true;
        g_vs.built_sim = -1;
        port_manifest_local_begin();
    }
    if (!g_vs.shown) {
        return;
    }
    const PortManifest* mine = nullptr;
    int st = port_manifest_local_poll(&mine, &progress, msg, sizeof(msg));

    if (st == 0) {
        ImGui::ProgressBar(progress, ImVec2(-1.0f, 0.0f), progress < 0.9f ? "Reading the disc image..." : "Hashing the mods...");
        return;
    }
    if (st < 0) {
        ImGui::TextColored(menu::note_colour(), "The check failed: %s", msg);
        return;
    }
    if (msg[0] != '\0') {
        ImGui::TextColored(menu::strong_colour(), "%s", msg);
    }
    {
        size_t size = 0;
        char* text = port_manifest_serialize(mine, 0, &size);

        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("This game: %s (build %.12s), disc %.12s%s, %d table(s), %d mod(s); message %u bytes", mine->program_version,
                            mine->program_sha256, mine->disc_sha256, mine->disc_retail ? " (retail)" : "", mine->n_tables, mine->n_mods,
                            (unsigned)size);
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Copy this game's check") && text != nullptr) {
            ImGui::SetClipboardText(text);
            toast("This game's check is on the clipboard");
        }
        std::free(text);
    }
    row_label("The other player (simulated)");
    menu::combo("##vssim", &g_vs.sim, kCases, kCaseCount);
    if (g_vs.theirs == nullptr) {
        g_vs.theirs = (PortManifest*)std::calloc(1, sizeof(PortManifest));
        if (g_vs.theirs == nullptr) {
            return;
        }
    }
    if (g_vs.built_sim != g_vs.sim || g_vs.built_mine != mine) {
        simulate(mine, g_vs.sim, g_vs.theirs);
        port_manifest_compare(mine, g_vs.theirs, nullptr, &g_vs.diff);
        g_vs.built_sim = g_vs.sim;
        g_vs.built_mine = mine;
    }
    ImGui::Separator();
    if (port_menu_versus_check_draw(mine, g_vs.theirs, &g_vs.diff)) {
        g_vs.sim = 0;
    }
}

} // namespace menu
