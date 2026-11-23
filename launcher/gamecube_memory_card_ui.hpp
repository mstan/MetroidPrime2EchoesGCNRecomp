// SPDX-License-Identifier: MIT
#pragma once

static void draw_gamecube_memcard(LauncherModel* m, const LauncherTheme& th, int slot) {
    namespace cards = ::echoes::cards;
    namespace fs = std::filesystem;
    struct CardView {
        unsigned generation = 0;
        std::string path, status, error;
        cards::Usage usage;
    };
    static CardView views[2];
    auto& view = views[slot];
    const char* path = m->s.memcard_path[slot];
    if (view.generation != cards::ui_generation() || view.path != path) {
        view = {};
        view.generation = cards::ui_generation();
        view.path = path;
        try {
            view.usage = cards::inspect(fs::u8path(path));
            view.status = std::to_string(view.usage.used) + " / " + std::to_string(view.usage.capacity) +
                " blocks used";
            if (!view.usage.formatted)
                view.status = "Unformatted card";
        } catch (const std::exception&) {
            view.status = "Missing or invalid card";
        }
    }

    ImGui::PushID(slot);
    ImGui::TextUnformatted(slot == 0 ? "Memory Card A" : "Memory Card B");
    bool enabled = m->s.memcard_enabled[slot] != 0;
    ImGui::BeginDisabled(m->in_session);
    if (ImGui::Checkbox(ui_text("Enabled"), &enabled))
        launcher_model_toggle_memcard(m, slot);
    const auto name = fs::u8path(path).filename().u8string();
    ImGui::TextWrapped("%s", name.empty() ? "No card selected" : name.c_str());
    if (ImGui::IsItemHovered() && *path)
        ImGui::SetTooltip("%s", path);
    ImGui::TextColored(col(th.text_muted), "%s", view.status.c_str());
    if (view.usage.capacity && view.usage.formatted) {
        const float used = float(view.usage.used) / float(view.usage.capacity);
        ImGui::ProgressBar(used, ImVec2(-FLT_MIN, px(8.0f)), "");
    }

    const auto finish = [m, slot](const char* picked, bool create) {
        if (!picked)
            return;
        auto& result = views[slot];
        try {
            auto destination = fs::u8path(picked);
            if (create) {
                if (!destination.has_extension())
                    destination += ".raw";
                if (destination.u8string().size() >= sizeof(m->s.memcard_path[slot]))
                    throw std::runtime_error("The memory-card path is too long.");
                cards::create(destination, slot);
            } else {
                destination = cards::import_file(destination, fs::current_path() / "cards", slot);
            }
            const auto path_text = destination.u8string();
            if (path_text.size() >= sizeof(m->s.memcard_path[slot]))
                throw std::runtime_error("The memory-card path is too long.");
            launcher_model_set_memcard_path(m, slot, path_text.c_str());
            m->s.memcard_enabled[slot] = 1;
            result.error.clear();
        } catch (const std::exception& error) {
            result.error = error.what();
        }
    };
    const float button_width = (ImGui::GetContentRegionAvail().x - px(th.spacing_sm)) * .5f;
    if (ImGui::Button(ui_text("Import"), ImVec2(button_width, px(32.0f)))) {
        ui_pick_file(m, "Import GameCube memory card or save", {"*.raw", "*.gcp", "*.gci"},
                     "GameCube card or save (.raw .gcp .gci)",
                     [finish](const char* file) { finish(file, false); });
    }
    ImGui::SameLine(0, px(th.spacing_sm));
    if (ImGui::Button(ui_text("New"), ImVec2(button_width, px(32.0f)))) {
        ui_pick_save_file(m, "Create GameCube memory card", {"*.raw"}, "GameCube card (.raw)",
                          [finish](const char* file) { finish(file, true); });
    }
    ImGui::EndDisabled();
    if (!view.error.empty())
        ImGui::TextWrapped("%s", view.error.c_str());
    ImGui::PopID();
}
