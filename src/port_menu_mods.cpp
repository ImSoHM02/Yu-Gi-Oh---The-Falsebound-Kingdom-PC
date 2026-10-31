/*
 * The Mods tab of the settings menu: the mods found in the mods folder in load order, enable and disable, move up and down,
 * the problems the scan found (refused files, warnings), the conflicts between mods, and the actions (apply, rescan, open the
 * folder). The mod loader itself is port_mods.c; this file only shows it and writes the order and the enabled state to the
 * settings (mods.order, mods.disabled). See port/docs/mods.md and port/docs/settings-menu.md, "Mods".
 */
#include <cstdio>
#include <cstring>
#include <string>

#include <imgui.h>

#include "port_menu_internal.hpp"
#include "port_mods.h"
#include "port_settings.h"

namespace menu {

namespace {

std::string g_selected; /* folder name of the mod whose details are shown */

ImVec4 level_color(int level)
{
    if (level >= 2) {
        return ImVec4(1.0f, 0.45f, 0.40f, 1.0f);
    }
    if (level == 1) {
        return ImVec4(1.0f, 0.82f, 0.35f, 1.0f);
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
    ImGui::TextColored(accent(), "%s", m.title);
    if (m.version[0] != '\0') {
        ImGui::SameLine();
        ImGui::TextDisabled("version %s", m.version);
    }
    if (m.author[0] != '\0') {
        ImGui::TextDisabled("by %s", m.author);
    }
    if (m.description[0] != '\0') {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextWrapped("%s", m.description);
        ImGui::PopTextWrapPos();
    }
    ImGui::TextDisabled("Folder: %s", m.path);
    if (m.requires_line[0] != '\0') {
        ImGui::TextDisabled("Requires: %s", m.requires_line);
    }
    ImGui::TextDisabled("%d whole-file override(s), %d record override(s), %d table edit(s) and %d text edit(s) found; %d of its changes win over other mods.",
                        m.whole_files, m.records, m.data_edits, m.text_edits, m.winning);
    if (m.messages > 0) {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        for (int i = 0; i < m.messages; i++) {
            int level = 0;

            if (port_mods_ui_message(position, i, &level, line, sizeof(line))) {
                ImGui::PushStyleColor(ImGuiCol_Text, level_color(level));
                ImGui::TextWrapped("%s%s", level >= 2 ? "Refused: " : (level == 1 ? "Warning: " : ""), line);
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
        ImGui::TextColored(accent(), "Mods are off for this run (--no-mods or PORT_MODS=0): the game runs as on the disc.");
    }
    setting_bool("mods.enabled");
    ImGui::TextDisabled("Folder: %s", port_mods_ui_dir());
    tooltip("Set with --mods-dir, PORT_MODS_DIR or mods.dir in yugioh_fk.ini; read when the game starts. Empty: a 'mods' folder next "
            "to the executable.");
    if (ImGui::Button("Open mods folder")) {
        if (!port_mods_ui_open_folder()) {
            toast("Could not open the mods folder in the file manager");
        }
    }
    tooltip("Shows the folder in your file manager (created if it does not exist). Put one folder per mod in it.");
    ImGui::SameLine();
    if (ImGui::Button("Rescan")) {
        port_mods_ui_rescan();
        toast("Found %d mod(s) in the mods folder", port_mods_ui_count());
    }
    tooltip("Reads the folder again for new, removed or changed mods. Apply to use what it finds.");

    if (have_live) {
        ImGui::TextDisabled("Loaded this run: %d of %d mod(s), %d whole-file and %d record override(s), %d table and %d text edit(s), %d conflict(s).",
                            live.active_mods, live.mods, live.whole_files, live.records, live.data_edits, live.text_edits, live.conflicts);
    } else {
        ImGui::TextDisabled("No mods loaded this run.");
    }

    const bool pending = port_mods_ui_pending() != 0;

    if (pending) {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(accent(), "The list below differs from what is loaded.");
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
    ImGui::TextDisabled("Mods are loaded from the top down; where two mods change the same file or record, the one lower in the list "
                        "wins. Changes are saved at once.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    if (count == 0) {
        ImGui::TextDisabled("No mods found. A mod is a folder in the mods folder with an optional mod.ini and a 'files' folder that "
                            "mirrors the disc (port/docs/mods.md).");
    } else if (ImGui::BeginTable("mods", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 2.2f);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 2.0f);
        ImGui::TableSetupColumn("Mod", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Author", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Files", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.2f);
        ImGui::TableSetupColumn("Records", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.2f);
        ImGui::TableSetupColumn("Data", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.2f);
        ImGui::TableSetupColumn("Order", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.6f);
        ImGui::TableHeadersRow();

        int selected_position = -1;

        for (int i = 0; i < count; i++) {
            PortModUi m;

            if (!port_mods_ui_get(i, &m)) {
                break;
            }
            ImGui::PushID(i);
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);
            {
                bool on = m.enabled != 0;

                if (ImGui::Checkbox("##on", &on)) {
                    port_mods_ui_set_enabled(i, on ? 1 : 0);
                }
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::TextDisabled("%d", i + 1);

            ImGui::TableSetColumnIndex(2);
            {
                char label[200];
                bool is_sel = g_selected == m.name;

                snprintf(label, sizeof(label), "%s%s%s##row", m.title, m.version[0] != '\0' ? "  " : "", m.version);
                if (!m.enabled) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                }
                if (ImGui::Selectable(label, is_sel)) {
                    g_selected = m.name;
                    is_sel = true;
                }
                if (!m.enabled) {
                    ImGui::PopStyleColor();
                }
                if (m.refused > 0) {
                    ImGui::SameLine();
                    ImGui::TextColored(level_color(2), "(%d refused)", m.refused);
                }
                if (is_sel) {
                    selected_position = i;
                }
            }
            ImGui::TableSetColumnIndex(3);
            ImGui::TextDisabled("%s", m.author);
            ImGui::TableSetColumnIndex(4);
            ImGui::Text("%d", m.whole_files);
            ImGui::TableSetColumnIndex(5);
            ImGui::Text("%d", m.records);
            ImGui::TableSetColumnIndex(6);
            ImGui::Text("%d", m.data_edits + m.text_edits);

            ImGui::TableSetColumnIndex(7);
            if (i == 0) {
                ImGui::BeginDisabled();
            }
            if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
                port_mods_ui_move(i, -1);
            }
            if (i == 0) {
                ImGui::EndDisabled();
            }
            tooltip("Load earlier (loses against the mods below it)");
            ImGui::SameLine();
            if (i == count - 1) {
                ImGui::BeginDisabled();
            }
            if (ImGui::ArrowButton("##down", ImGuiDir_Down)) {
                port_mods_ui_move(i, 1);
            }
            if (i == count - 1) {
                ImGui::EndDisabled();
            }
            tooltip("Load later (wins against the mods above it)");
            ImGui::PopID();
        }
        ImGui::EndTable();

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
        if (ImGui::SmallButton("Reset load order")) {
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
                ImGui::BulletText("%s", line);
            }
            ImGui::PopTextWrapPos();
        }
    }

    section("About mods");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("A mod only replaces data (models, pictures, textures, scripts, sounds); nothing in a mod is ever run. "
                        "mods/<name>/files mirrors the disc, and a folder named like an archive (Model/MONSTER.MRG/042.dat) replaces one "
                        "record of it. PORT_TRACE_MODS (Developer tab) prints every file a mod serves.");
    ImGui::PopTextWrapPos();
}

} // namespace menu
