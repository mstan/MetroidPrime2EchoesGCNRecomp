# SPDX-License-Identifier: MIT
# Build the pinned UI with the GameCube profile in a private source overlay.
# Common assets and vendored ImGui stay at the original submodule paths.
set(RUI_SRC "${CMAKE_CURRENT_BINARY_DIR}/gamecube-ui/src")
file(COPY "${ui}/src/" DESTINATION "${RUI_SRC}"
    PATTERN "launcher_system.h" EXCLUDE
    PATTERN "launcher_theme.h" EXCLUDE
    PATTERN "launcher_imgui.cpp" EXCLUDE)
list(APPEND _RUI_ACCEPTED_CONSOLE_IDS gamecube)

set(gamecube "${CMAKE_CURRENT_SOURCE_DIR}/launcher")
foreach(header IN ITEMS gamecube_profile.h gamecube_theme.h gamecube_background.hpp
                       gamecube_memory_cards.hpp gamecube_memory_card_ui.hpp)
    configure_file("${gamecube}/${header}" "${RUI_SRC}/consoles/gamecube/${header}" COPYONLY)
endforeach()

function(gamecube_read path)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ui}/src/${path}")
    file(READ "${ui}/src/${path}" source)
    set(source "${source}" PARENT_SCOPE)
endfunction()

function(gamecube_extend anchor addition)
    string(FIND "${source}" "${anchor}" position)
    if(position LESS 0)
        message(FATAL_ERROR "The pinned recomp-ui changed at: ${anchor}")
    endif()
    string(REPLACE "${anchor}" "${addition}\n${anchor}" updated "${source}")
    set(source "${updated}" PARENT_SCOPE)
endfunction()

gamecube_read(launcher_system.h)
gamecube_extend("#include \"consoles/ps2/ps2_profile.h\""
               "#include \"consoles/gamecube/gamecube_profile.h\"")
gamecube_extend("    if (launcher_console_is_ps2(name))"
               "    if (lps_streq_ci(name, \"gamecube\")) return &kSystemProfileGameCube;")
gamecube_extend("        if (lps_streq_ci(gi->platform, \"PLAYSTATION 2\"))"
               "        if (lps_streq_ci(gi->platform, \"NINTENDO GAMECUBE\")) return &kSystemProfileGameCube;")
file(GENERATE OUTPUT "${RUI_SRC}/launcher_system.h" CONTENT "${source}")

gamecube_read(common/launcher_theme.h)
gamecube_extend("static inline LauncherTheme launcher_theme_by_name(const char* name) {"
               "#include \"consoles/gamecube/gamecube_theme.h\"")
gamecube_extend("    if (name && (name[0]=='c' || name[0]=='C')"
               "    if (name && !strcmp(name, \"gamecube\")) return launcher_theme_gamecube();")
file(GENERATE OUTPUT "${RUI_SRC}/common/launcher_theme.h" CONTENT "${source}")

gamecube_read(common/backends/imgui/launcher_imgui.cpp)
gamecube_extend("#include \"consoles/ps2/ps2_background.hpp\""
               "#include \"consoles/gamecube/gamecube_background.hpp\"\n#include \"consoles/gamecube/gamecube_memory_cards.hpp\"")
gamecube_extend("void draw_memcard_slot(LauncherModel* m, const LauncherTheme& th, int slot) {"
               "#include \"consoles/gamecube/gamecube_memory_card_ui.hpp\"")
string(REPLACE "void draw_memcard_slot(LauncherModel* m, const LauncherTheme& th, int slot) {"
    "void draw_memcard_slot(LauncherModel* m, const LauncherTheme& th, int slot) {\n    if (is_gamecube_host(m)) { draw_gamecube_memcard(m, th, slot); return; }"
    source "${source}")
gamecube_extend("    if (th.background_style == 1) {"
               "    if (th.background_style == 2) {\n        draw_gamecube_background(bg, origin, size, ImGui::GetTime());\n        return;\n    }")
gamecube_extend("void draw_verdict_block(LauncherModel* m, const LauncherTheme& th, float availw) {"
    "bool is_gamecube_host(const LauncherModel* m) {\n    return m->profile && !strcmp(m->profile->id, \"gamecube\");\n}")
string(REPLACE "kv_row(\"Disc image\", pending ? dash : (v.iso_ok ? \"Matches\" : \"Mismatch\"),"
    "kv_row(is_gamecube_host(m) ? \"Disc header\" : \"Disc image\", pending ? dash : (v.iso_ok ? \"Matches\" : \"Mismatch\")," source "${source}")
string(REPLACE "v.verdict == 1   ? \"Disc verified\" :"
    "v.verdict == 1   ? (is_gamecube_host(m) ? \"Supported disc header\" : \"Disc verified\") :" source "${source}")
string(REPLACE "    if (!is_ps2_host(m)) {\n    if (ImGui::Button(install_label)) {"
    "    if (mods->install_archive && !is_ps2_host(m)) {\n    if (ImGui::Button(install_label)) {" source "${source}")
string(REPLACE "m->view == LNG_VIEW_DASHBOARD && !is_ps2_host(m)) {"
    "m->view == LNG_VIEW_DASHBOARD && !is_ps2_host(m) && !is_gamecube_host(m)) {" source "${source}")
string(REPLACE "        row_label(\"Deadzone\", th);\n        {"
    "        if (!is_gamecube_host(m) || m->has_deadzone_pct) {\n            row_label(\"Deadzone\", th);" source "${source}")
gamecube_extend("            // Pad capture release-gate:"
    [=[
            if (is_gamecube_host(m)) {
                for (int port = 0; port < launcher_model_visible_player_count(m); ++port) {
                    if (m->s.player_src[port] != 2) continue;
                    m->player_pad_id[port] = 0;
                    const char* name = "Controller (disconnected)";
                    for (int i = 0; i < g_pad_count; ++i) {
                        if (m->s.player_gamepad_instance[port] != g_pads[i].id + 1) continue;
                        m->player_pad_id[port] = g_pads[i].id;
                        name = g_pads[i].name;
                        break;
                    }
                    snprintf(m->player_pad_name[port], sizeof(m->player_pad_name[port]), "%s", name);
                }
            }
]=])
file(GENERATE OUTPUT "${RUI_SRC}/common/backends/imgui/launcher_imgui.cpp" CONTENT "${source}")
