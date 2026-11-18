// SPDX-License-Identifier: MIT
namespace gc_input = gcnllr::gamecube_input;

std::string gamecube_binding_label(gc_input::Binding binding) {
    using gc_input::Kind;
    if (binding.kind == Kind::Key) {
        const char* name = SDL_GetScancodeName(static_cast<SDL_Scancode>(binding.code));
        return name && *name ? name : "Key";
    }
    if (binding.kind == Kind::Button) {
        constexpr const char* common[] = {"South face button", "East face button",
            "West face button", "North face button", "Back", "Guide", "Start",
            "Left stick click", "Right stick click", "Left bumper", "Right bumper",
            "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right"};
        if (binding.code < static_cast<int>(std::size(common)))
            return common[binding.code];
        const char* name = SDL_GetGamepadStringForButton(static_cast<SDL_GamepadButton>(binding.code));
        return name ? name : "Button";
    }
    if (binding.kind == Kind::NegativeAxis || binding.kind == Kind::PositiveAxis) {
        constexpr const char* directions[][2] = {
            {"Left stick left", "Left stick right"},
            {"Left stick up", "Left stick down"},
            {"Right stick left", "Right stick right"},
            {"Right stick up", "Right stick down"},
        };
        if (binding.code < static_cast<int>(std::size(directions)))
            return directions[binding.code][binding.kind == Kind::PositiveAxis];
        if (binding.code == SDL_GAMEPAD_AXIS_LEFT_TRIGGER)
            return "Left trigger";
        if (binding.code == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
            return "Right trigger";
        return binding.kind == Kind::PositiveAxis ? "Positive axis" : "Negative axis";
    }
    return "Unbound";
}

bool gamecube_remap(const char* label, gc_input::Binding& binding, bool keyboard) {
    using gc_input::Kind;
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::BeginCombo(label, gamecube_binding_label(binding).c_str()))
        return false;
    bool changed = false;
    const auto option = [&](Kind kind, int code) {
        const bool selected = binding.kind == kind && binding.code == code;
        if (ImGui::Selectable(gamecube_binding_label({kind, code}).c_str(), selected)) {
            binding = {kind, code};
            changed = true;
        }
        if (selected)
            ImGui::SetItemDefaultFocus();
    };
    option(Kind::None, 0);
    if (keyboard) {
        for (int scancode = 1; scancode < SDL_SCANCODE_COUNT; ++scancode) {
            const char* name = SDL_GetScancodeName(static_cast<SDL_Scancode>(scancode));
            if (name && *name)
                option(Kind::Key, scancode);
        }
    } else {
        for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button)
            option(Kind::Button, button);
        for (int axis = 0; axis < SDL_GAMEPAD_AXIS_COUNT; ++axis) {
            option(Kind::PositiveAxis, axis);
            if (axis < SDL_GAMEPAD_AXIS_LEFT_TRIGGER)
                option(Kind::NegativeAxis, axis);
        }
    }
    ImGui::EndCombo();
    return changed;
}

void draw_gamecube_controller_menu(const LauncherTheme& th) {
    if (!controller_profiles)
        return;
    static gc_input::Profile profile = gc_input::defaults();
    static bool loaded = gc_input::load("controllers.cfg", profile);
    static bool save_failed = false;
    static uint64_t next_poll = 0;
    static std::vector<gc_input::Device> devices;
    const uint64_t now = SDL_GetTicks();
    if (now >= next_poll) {
        next_poll = now + 250;
        devices = gc_input::connected_devices();
    }
    if (!loaded) {
        ImGui::TextWrapped("Controller settings could not be read.");
        return;
    }
    bool changed = false;
    if (ImGui::BeginTabBar("GameCube controller ports")) {
        for (size_t i = 0; i < profile.size(); ++i) {
            const std::string tab = "Port " + std::to_string(i + 1);
            if (!ImGui::BeginTabItem(tab.c_str()))
                continue;
            auto& port = profile[i];
            const bool keyboard = port.device == "keyboard";
            const auto live = std::find_if(devices.begin(), devices.end(),
                [&](const gc_input::Device& device) { return device.key == port.device; });
            const std::string source = keyboard ? "Keyboard" : port.device.empty() ? "Unassigned" :
                live != devices.end() ? port.name : port.name + " (disconnected)";
            ImGui::SetNextItemWidth(px(320));
            if (ImGui::BeginCombo("Input device", source.c_str())) {
                const auto assign = [&](const std::string& key, const std::string& name, bool ambiguous) {
                    const bool assigned = !key.empty() &&
                        std::any_of(profile.begin(), profile.end(), [&](const gc_input::Port& other) {
                            return &other != &port && other.device == key;
                        });
                    if (ImGui::Selectable(name.c_str(), port.device == key,
                                          assigned || ambiguous ? ImGuiSelectableFlags_Disabled : 0)) {
                        port.device = key;
                        port.name = name;
                        changed = true;
                    }
                };
                assign("", "Unassigned", false);
                assign("keyboard", "Keyboard", false);
                for (size_t n = 0; n < devices.size(); ++n) {
                    const auto& device = devices[n];
                    const auto same_name = [&](const gc_input::Device& other) { return other.name == device.name; };
                    const bool repeated_name = std::count_if(devices.begin(), devices.end(), same_name) > 1;
                    const auto serial_tie = std::count_if(devices.begin(), devices.end(),
                        [&](const gc_input::Device& other) { return other.key == device.key; }) > 1;
                    std::string label = device.name;
                    if (repeated_name)
                        label += " (" + std::to_string(1 + std::count_if(devices.begin(), devices.begin() + n, same_name)) + ")";
                    ImGui::PushID(static_cast<int>(device.id));
                    assign(device.key, label, serial_tie);
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (!port.device.empty()) {
                const bool editing_keyboard = port.device == "keyboard";
                auto& map = editing_keyboard ? port.keyboard : port.gamepad;
                ImGui::SameLine();
                if (ImGui::Button("Reset bindings")) {
                    map = editing_keyboard ? gc_input::keyboard_defaults() : gc_input::gamepad_defaults();
                    changed = true;
                }
                if (ImGui::BeginTable("controller bindings", 2, ImGuiTableFlags_BordersInnerV)) {
                    for (size_t k = 0; k < map.size(); ++k) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(gc_input::labels[k]);
                        ImGui::TableSetColumnIndex(1);
                        ImGui::PushID(static_cast<int>(k));
                        changed |= gamecube_remap("##mapping", map[k], editing_keyboard);
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (changed || save_failed)
        save_failed = !gc_input::save("controllers.cfg", profile);
    if (save_failed)
        ImGui::TextColored(col(th.warn), "Controller settings could not be saved.");
}
