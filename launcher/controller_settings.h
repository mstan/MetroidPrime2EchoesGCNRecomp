// SPDX-License-Identifier: MIT
#pragma once

#include "gamecube_input.hpp"
#include "recomp_launcher.h"

#include <string_view>

namespace echoes::controllers {
namespace input = gcnllr::gamecube_input;

inline std::string_view guid(std::string_view key) {
    return key.substr(0, key.find(':'));
}

inline int encode_pad(input::Binding binding) {
    switch (binding.kind) {
    case input::Kind::Button: return RECOMP_LAUNCHER_PAD_BUTTON(binding.code);
    case input::Kind::PositiveAxis: return RECOMP_LAUNCHER_PAD_AXIS(binding.code, true);
    case input::Kind::NegativeAxis: return RECOMP_LAUNCHER_PAD_AXIS(binding.code, false);
    default: return 0;
    }
}

inline input::Binding decode_pad(int value) {
    if (RECOMP_LAUNCHER_PAD_IS_BUTTON(value))
        return {input::Kind::Button, RECOMP_LAUNCHER_PAD_BUTTON_CODE(value)};
    if (RECOMP_LAUNCHER_PAD_IS_AXIS(value))
        return {RECOMP_LAUNCHER_PAD_AXIS_POSITIVE(value) ? input::Kind::PositiveAxis
                                                       : input::Kind::NegativeAxis,
                RECOMP_LAUNCHER_PAD_AXIS_CODE(value)};
    return {};
}

inline void read(RecompLauncherCSettings& settings, const input::Profile& profile,
                 const std::vector<input::Device>& devices) {
    static_assert(input::ControlCount <= RECOMP_LAUNCHER_MAX_BINDINGS);
    for (size_t i = 0; i < profile.size(); ++i) {
        const auto& port = profile[i];
        if (port.device == "keyboard") {
            settings.player_src[i] = 1;
        } else if (!port.device.empty()) {
            settings.player_src[i] = 2;
            auto& saved_guid = settings.player_gamepad_guid[i];
            const auto model = guid(port.device);
            SDL_snprintf(saved_guid, sizeof(saved_guid), "%.*s", static_cast<int>(model.size()), model.data());
            const auto pad = std::find_if(devices.begin(), devices.end(),
                [&](const input::Device& device) { return device.key == port.device; });
            if (pad != devices.end())
                settings.player_gamepad_instance[i] = pad->id + 1;
        }
        for (size_t b = 0; b < port.keyboard.size(); ++b) {
            settings.player_key_bind[i][b] = port.keyboard[b].code;
            settings.player_pad_bind[i][b] = encode_pad(port.gamepad[b]);
        }
    }
}

inline void apply(input::Profile& profile, const RecompLauncherCSettings& settings,
                  const std::vector<input::Device>& devices) {
    for (size_t i = 0; i < profile.size(); ++i) {
        auto& port = profile[i];
        for (size_t b = 0; b < port.keyboard.size(); ++b) {
            const int key = settings.player_key_bind[i][b];
            port.keyboard[b] = key ? input::Binding{input::Kind::Key, key} : input::Binding{};
            port.gamepad[b] = decode_pad(settings.player_pad_bind[i][b]);
        }

        const std::string_view selected_guid = settings.player_gamepad_guid[i];
        if (settings.player_src[i] != 2) {
            port.device = settings.player_src[i] == 1 ? "keyboard" : "";
            port.name.clear();
            continue;
        }
        const auto pad = std::find_if(devices.begin(), devices.end(), [&](const input::Device& device) {
            return settings.player_gamepad_instance[i] == device.id + 1 && guid(device.key) == selected_guid;
        });
        if (pad != devices.end()) {
            port.device = pad->key;
            port.name = pad->name;
        } else if (guid(port.device) != selected_guid) {
            port.device = selected_guid;
            port.name.clear();
        } else if (port.device == selected_guid && !selected_guid.empty()) {
            // The device was disconnected when selected. Resolve it only
            // when its GUID names exactly one connected controller.
            const auto matches = [&](const input::Device& device) { return guid(device.key) == selected_guid; };
            const auto same_model = std::find_if(devices.begin(), devices.end(), matches);
            if (same_model != devices.end() &&
                std::find_if(same_model + 1, devices.end(), matches) == devices.end()) {
                port.device = same_model->key;
                port.name = same_model->name;
            }
        }
    }
}
}  // namespace echoes::controllers
