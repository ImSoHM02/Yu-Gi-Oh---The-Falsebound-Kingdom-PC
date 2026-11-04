/*
 * The Mods tab of the settings menu: the mods found in the mods folder in load order, enable and disable, move up and down,
 * the problems the scan found (refused files, warnings), the conflicts between mods, and the actions (apply, rescan, open the
 * folder). The mod loader itself is port_mods.c; this file only shows it and writes the order and the enabled state to the
 * settings (mods.order, mods.disabled). See docs/mods.md and docs/settings-menu.md, "Mods".
 */
#include <cstdio>
#include <cstring>
#include <string>

#include <imgui.h>
#include <imgui_internal.h> /* RenderTextEllipsis, the row's window */

#include <algorithm>
#include <cmath>

#include "port_menu_internal.hpp"
#include "port_mods.h"
#include "port_settings.h"

namespace menu {

namespace {

std::string g_selected; /* folder name of the mod whose details are shown */

ImVec4 level_color(int level)
{
    if (level >= 1) {
        return menu::note_colour(); /* refused or a warning: something is wrong, the system's amber (the words say which) */
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

void draw_mod_details(int position)
{
    PortModUi m;
    char line[512]; /* a message holds up to 480 characters (mod_msg) */

    if (!port_mods_ui_get(position, &m)) {
        return;
    }
    ImGui::PushFont(menu::font(menu::FONT_STRONG));
    ImGui::TextUnformatted(m.title);
    ImGui::PopFont();
    if (m.version[0] != '\0') {
        ImGui::SameLine();
        ImGui::TextDisabled("Version %s", m.version);
    }
    if (m.author[0] != '\0') {
        ImGui::TextDisabled("by %s", m.author);
    }
    if (m.description[0] != '\0') {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextWrapped("%s", m.description);
        ImGui::PopTextWrapPos();
    }
    ImGui::TextDisabled("Folder: %s", menu::display_path(m.path).c_str());
    if (m.requires_line[0] != '\0') {
        ImGui::TextDisabled("Requires: %s", m.requires_line);
    }
    {
        char counts[300];

        snprintf(counts, sizeof(counts), "It replaces %d file(s) and %d record(s) and makes %d table edit(s) and %d text edit(s); %d of its changes win over other mods.",
                 m.whole_files, m.records, m.data_edits, m.text_edits, m.winning);
        menu::paragraph("%s", menu::clean_text(counts).c_str());
    }
    if (m.messages > 0) {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        for (int i = 0; i < m.messages; i++) {
            int level = 0;

            if (port_mods_ui_message(position, i, &level, line, sizeof(line))) {
                ImGui::PushStyleColor(ImGuiCol_Text, level_color(level));
                ImGui::TextWrapped("%s%s", level >= 2 ? "Refused: " : (level == 1 ? "Warning: " : ""), menu::clean_text(line).c_str());
                ImGui::PopStyleColor();
            }
        }
        ImGui::PopTextWrapPos();
    }
}

} // namespace

void draw_mods_tab()
{
    PortModIndexInfo live;
    const bool forced_off = port_mods_ui_forced_off() != 0;
    const bool have_live = port_mods_ui_installed(&live) != 0;
    const int count = port_mods_ui_count();

    section("Mods");
    if (forced_off) {
        ImGui::TextColored(menu::note_colour(), "Mods are off for this run, because of how the game was started: the game runs as on the disc.");
    }
    setting_bool("mods.enabled");
    ImGui::TextDisabled("Folder: %s", menu::display_path(port_mods_ui_dir()).c_str());
    tooltip("The folder the game reads mods from when it starts.");
    if (ImGui::Button("Open mods folder")) {
        if (!port_mods_ui_open_folder()) {
            toast("Could not open the mods folder in the file manager");
        }
    }
    tooltip("Shows the folder in your file manager (created if it does not exist). Put one folder per mod in it.");
    menu::flow("Rescan");
    if (ImGui::Button("Rescan")) {
        port_mods_ui_rescan();
        toast("Found %d mod(s) in the mods folder", port_mods_ui_count());
    }
    tooltip("Reads the folder again for new, removed or changed mods. Apply to use what it finds.");

    if (have_live) {
        char loaded[300];

        snprintf(loaded, sizeof(loaded), "Loaded now: %d of %d mod(s), %d file(s) and %d record(s) replaced, %d table edit(s) and %d text edit(s), %d conflict(s).",
                 live.active_mods, live.mods, live.whole_files, live.records, live.data_edits, live.text_edits, live.conflicts);
        menu::paragraph("%s", menu::clean_text(loaded).c_str());
    } else {
        ImGui::TextDisabled("No mods loaded this run.");
    }

    const bool pending = port_mods_ui_pending() != 0;

    if (pending) {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(menu::note_colour(), "The list below differs from what is loaded.");
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Apply now")) {
            char why[300];

            if (port_mods_ui_apply(why, sizeof(why))) {
                toast("Mods applied: files the game loads from now on use them");
            } else {
                toast("%s", why);
            }
        }
        tooltip("Changes the mods for every file the game opens from now on. Models, pictures and files that are already in memory "
                "keep their old contents until their scene is loaded again; a restart applies everything at once.");
        ImGui::SameLine();
        ImGui::TextDisabled("or restart the game");
    }

    section("Installed mods (load order)");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("Where two mods change the same file or record, the lower one wins.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    if (count == 0) {
        ImGui::TextDisabled("No mods found. A mod is a folder in the mods folder with an optional mod.ini and a 'files' folder that "
                            "mirrors the disc.");
    } else {
        /* one row per mod, sized for the menu's panel: the switch, the name and a line of counts (a click shows the details below),
         * the order buttons */
        const float s = menu::ui_scale();
        const float fh = ImGui::GetFrameHeight();
        const float row_h = 62.0f * s;
        const float w = ImGui::GetContentRegionAvail().x;
        const float text_x = 42.0f * s + 14.0f * s;
        const float buttons_w = 2.0f * fh + 6.0f * s;
        int selected_position = -1;

        for (int i = 0; i < count; i++) {
            PortModUi m;

            if (!port_mods_ui_get(i, &m)) {
                break;
            }
            ImGui::PushID(i);
            ImGuiWindow* win = ImGui::GetCurrentWindow();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool is_sel = g_selected == m.name;
            char title[200], meta[300];

            if (i > 0) {
                win->DrawList->AddLine(p, ImVec2(p.x + w, p.y), menu::u32(menu::pal().line), std::max(1.0f, std::round(s)));
            }
            /* the name and counts: a selectable area */
            ImGui::SetCursorScreenPos(ImVec2(p.x - 6.0f * s, p.y + 3.0f * s));
            ImGui::PushStyleColor(ImGuiCol_Header, menu::pal().well);
            ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
            if (ImGui::Selectable("##row", is_sel, ImGuiSelectableFlags_AllowOverlap, ImVec2(w + 12.0f * s, row_h - 6.0f * s))) {
                g_selected = m.name;
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            if (g_selected == m.name) {
                selected_position = i;
            }
            snprintf(title, sizeof(title), "%d.  %s", i + 1, m.title);
            {
                /* "Version 1  ·  12 files  ·  34 edits": only what the mod has (the author and every count are in its details) */
                const int edits = m.data_edits + m.text_edits;
                std::string line;
                char part[64];

                const int counts[3] = { m.whole_files, m.records, edits };
                const char* const words[3] = { "file", "record", "edit" };

                for (int c = 0; c < 3; c++) {
                    if (counts[c] > 0) {
                        snprintf(part, sizeof(part), "%s%d %s%s", line.empty() ? "" : "  \xC2\xB7  ", counts[c], words[c], counts[c] == 1 ? "" : "s");
                        line += part;
                    }
                }
                snprintf(meta, sizeof(meta), "%s", line.empty() ? "No changes found" : line.c_str());
            }
            {
                const float right = p.x + w - buttons_w - 12.0f * s;
                ImFont* small = menu::font(menu::FONT_SMALL);
                const float fs = small->FontSize * ImGui::GetIO().FontGlobalScale;
                const ImVec2 t0(p.x + text_x, p.y + row_h * 0.5f - ImGui::GetFontSize() - 1.0f * s);
                const ImVec2 t1(p.x + text_x, p.y + row_h * 0.5f + 3.0f * s);

                ImGui::PushStyleColor(ImGuiCol_Text, m.enabled ? menu::pal().text : menu::pal().text2);
                ImGui::RenderTextEllipsis(win->DrawList, t0, ImVec2(right, t0.y + ImGui::GetFontSize()), right, right, title, nullptr, nullptr);
                ImGui::PopStyleColor();
                if (m.version[0] != '\0') {
                    /* the version on the name's line, after the name, when it fits (the counts below then fit too) */
                    char ver[64];
                    const float tw = ImGui::CalcTextSize(title).x;

                    snprintf(ver, sizeof(ver), "Version %s", m.version);
                    const ImVec2 vs = small->CalcTextSizeA(fs, 1e30f, 0.0f, ver);
                    const float vx = t0.x + tw + 10.0f * s;

                    if (vx + vs.x <= right) {
                        win->DrawList->AddText(small, fs, ImVec2(vx, t0.y + (ImGui::GetFontSize() - vs.y) * 0.5f), menu::u32(menu::pal().text2), ver);
                    }
                }
                ImGui::PushFont(small);
                ImGui::PushStyleColor(ImGuiCol_Text, m.refused > 0 ? level_color(2) : menu::pal().text2);
                if (m.refused > 0) {
                    snprintf(meta + strlen(meta), sizeof(meta) - strlen(meta), ",  %d refused", m.refused);
                }
                ImGui::RenderTextEllipsis(win->DrawList, t1, ImVec2(right, t1.y + fs), right, right, meta, nullptr, nullptr);
                ImGui::PopStyleColor();
                ImGui::PopFont();
            }
            /* the switch */
            {
                bool on = m.enabled != 0;

                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + (row_h - fh) * 0.5f));
                if (menu::toggle("##on", &on)) {
                    port_mods_ui_set_enabled(i, on ? 1 : 0);
                }
                tooltip(on ? "Loaded (turn off to leave it out). Changes are saved at once." : "Not loaded. Changes are saved at once.");
            }
            /* the order */
            ImGui::SetCursorScreenPos(ImVec2(p.x + w - buttons_w, p.y + (row_h - fh) * 0.5f));
            if (i == 0) {
                ImGui::BeginDisabled();
            }
            if (menu::icon_button("##up", menu::ICON_CHEVRON_UP)) {
                port_mods_ui_move(i, -1);
            }
            if (i == 0) {
                ImGui::EndDisabled();
            }
            tooltip("Load earlier (loses against the mods below it). Mods load from the top down; the order is saved at once.");
            ImGui::SameLine(0.0f, 6.0f * s);
            if (i == count - 1) {
                ImGui::BeginDisabled();
            }
            if (menu::icon_button("##down", menu::ICON_CHEVRON_DOWN)) {
                port_mods_ui_move(i, 1);
            }
            if (i == count - 1) {
                ImGui::EndDisabled();
            }
            tooltip("Load later (wins against the mods above it). Mods load from the top down; the order is saved at once.");
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row_h));
            ImGui::Dummy(ImVec2(w, 0.0f));
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row_h));
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(0.0f, 4.0f * s));

        if (selected_position < 0) {
            /* nothing (valid) selected: show the first mod with problems, else the first */
            selected_position = 0;
            for (int i = 0; i < count; i++) {
                PortModUi m;

                if (port_mods_ui_get(i, &m) && m.refused > 0) {
                    selected_position = i;
                    break;
                }
            }
            PortModUi first;

            if (port_mods_ui_get(selected_position, &first)) {
                g_selected = first.name;
            }
        }
        if (ImGui::Button("Reset load order")) {
            port_mods_ui_reset_order();
        }
        tooltip("Alphabetical order, as for mods that are not in the saved list");

        if (selected_position >= 0) {
            section("Selected mod");
            draw_mod_details(selected_position);
        }
    }

    {
        char line[512]; /* a message holds up to 480 characters (mod_msg) */

        if (port_mods_ui_conflict(0, line, sizeof(line))) {
            section("Conflicts");
            ImGui::PushTextWrapPos(0.0f);
            for (int i = 0; port_mods_ui_conflict(i, line, sizeof(line)); i++) {
                menu::bullet("%s", line);
            }
            ImGui::PopTextWrapPos();
        }
    }

    section("About mods");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("A mod only replaces data (models, pictures, textures, scripts, sounds); nothing in a mod is ever run. "
                        "mods/<name>/files mirrors the disc, and a folder named like an archive (Model/MONSTER.MRG/042.dat) replaces one "
                        "record of it.");
    ImGui::PopTextWrapPos();
}

} // namespace menu
