// SPDX-License-Identifier: MIT
#include "build_config.h"
#include "controller_settings.h"
#include "gamecube_memory_cards.hpp"
#include "keyboard_mouse.hpp"
#include "recomp_launcher.h"
#include "sha256.h"
#if ECHOES_NETPLAY
#include "recomp_netplay_host.h"
#endif
#include <SDL3/SDL.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL_main.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "netplay_packet_bridge.hpp"

namespace {
namespace fs = std::filesystem;
namespace mk = gcnllr::keyboard_mouse;
constexpr char diagnostics_id[] = "echoes.gameplay-diagnostics";
constexpr char widescreen_id[] = "echoes.widescreen";
constexpr char supersampling_id[] = "echoes.supersampling";
constexpr char interpolation_id[] = "echoes.frame-interpolation";
constexpr char keyboard_mouse_id[] = "echoes.mouse-keyboard";
constexpr int default_presentation_rate = 60;
constexpr int default_supersampling = 2;

struct Choice {
    int value;
    const char* token;
    const char* label;
};
constexpr Choice aspect_choices[]{
    {0, "fit", "Fit to screen"}, {16, "16:9", "16:9"}, {21, "21:9", "21:9"}, {32, "32:9", "32:9"},
};
constexpr Choice multiplayer_aspect_choices[]{
    {4, "4:3", "4:3"}, {16, "16:9", "16:9"}, {21, "21:9", "21:9"}, {32, "32:9", "32:9"},
};
constexpr int default_multiplayer_aspect = 16;
constexpr Choice supersampling_choices[]{{2, "2", "2×"}, {3, "3", "3×"}, {4, "4", "4×"}};
constexpr Choice rate_choices[]{{30, "30", "30 fps"}, {60, "60", "60 fps"}, {120, "120", "120 fps"}};

void load_choice(std::istream& file, int& value, const Choice* begin, const Choice* end) {
    int saved;
    if (file >> saved && std::any_of(begin, end, [=](const Choice& choice) { return choice.value == saved; }))
        value = saved;
}

template <size_t Size>
void copy(char (&target)[Size], std::string_view text) {
    SDL_strlcpy(target, std::string(text).c_str(), Size);
}

struct Profile {
    std::string directory;
    std::string disc;
    std::string bios;
    bool diagnostics = true;
    bool widescreen = true;
    bool supersampling = true;
    bool interpolation = true;
    int interpolation_rate = default_presentation_rate;
    int supersampling_scale = default_supersampling;
    int widescreen_aspect = 0;
    int multiplayer_aspect = default_multiplayer_aspect;
    bool use_keyboard_mouse = true;
    mk::Settings keyboard_mouse;
    std::array<std::string, 2> card_paths;
    std::array<bool, 2> card_enabled{true, true};

    fs::path settings() const { return fs::u8path(directory) / "launcher.cfg"; }
    fs::path sensitivity_path() const { return fs::u8path(directory) / mk::sensitivity_file; }
    void refresh_sensitivity() {
        keyboard_mouse.sensitivity = mk::load_sensitivity(sensitivity_path(), keyboard_mouse.sensitivity);
    }

    void load() {
        std::ifstream file(settings());
        if (!file)
            return;
        std::string image_path, bios_path;
        bool record;
        if (file >> std::quoted(image_path) >> std::quoted(bios_path) >> record) {
            disc = image_path;
            bios = bios_path;
            diagnostics = record;
            bool fit;
            if (file >> fit)
                widescreen = fit;
            bool scale;
            if (file >> scale)
                supersampling = scale;
            bool smooth;
            if (file >> smooth)
                interpolation = smooth;
            load_choice(file, interpolation_rate, std::begin(rate_choices), std::end(rate_choices));
            load_choice(file, supersampling_scale, std::begin(supersampling_choices), std::end(supersampling_choices));
            load_choice(file, widescreen_aspect, std::begin(aspect_choices), std::end(aspect_choices));
            bool mouse;
            if (file >> mouse) {
                std::string bindings;
                std::getline(file, bindings);
                std::istringstream encoded(bindings);
                if (keyboard_mouse.load(encoded))
                    use_keyboard_mouse = mouse;
            }
            load_choice(file, multiplayer_aspect, std::begin(multiplayer_aspect_choices),
                        std::end(multiplayer_aspect_choices));
            for (size_t slot = 0; slot < card_paths.size(); ++slot) {
                bool enabled;
                std::string path;
                if (!(file >> enabled >> std::quoted(path)))
                    break;
                card_enabled[slot] = enabled;
                card_paths[slot] = std::move(path);
            }
        }
        refresh_sensitivity();
    }

    bool save() const {
        const fs::path current = settings();
        fs::path pending = current;
        pending += "." + std::to_string(SDL_GetPerformanceCounter()) + ".tmp";
        std::ofstream file(pending);
        file << std::quoted(disc) << '\n' << std::quoted(bios) << '\n'
             << diagnostics << '\n' << widescreen << '\n' << supersampling << '\n'
             << interpolation << '\n' << interpolation_rate << '\n'
             << supersampling_scale << '\n' << widescreen_aspect << '\n'
             << use_keyboard_mouse << ' ';
        keyboard_mouse.write(file);
        file << '\n' << multiplayer_aspect << '\n';
        for (size_t slot = 0; slot < card_paths.size(); ++slot)
            file << card_enabled[slot] << ' ' << std::quoted(card_paths[slot]) << '\n';
        file.close();
        if (file && SDL_RenamePath(pending.u8string().c_str(), current.u8string().c_str()))
            return true;
        std::error_code error;
        fs::remove(pending, error);
        return false;
    }
};

bool input_hash(const fs::path& path, std::string_view expected, std::streamoff size) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() != size)
        return false;
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!file.seekg(0) || !file.read(reinterpret_cast<char*>(data.data()), size))
        return false;
    std::array<uint8_t, 32> hash;
    recompui_sha256_compute(data.data(), data.size(), hash.data());
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < hash.size(); ++i)
        if (expected[2 * i] != hex[hash[i] >> 4] || expected[2 * i + 1] != hex[hash[i] & 15])
            return false;
    return true;
}

int verify_bios(const char* path, RecompLauncherCBiosVerify* out) {
    if (!path || !*path) {
        copy(out->detail, "Choose your GameCube ipl.bin.");
        return 1;
    }
    const fs::path ipl = fs::u8path(path);
    const fs::path folder = ipl.parent_path();
    if (ipl.filename() != fs::path("ipl.bin") || !input_hash(ipl, ipl_sha256, 2097152)) {
        copy(out->detail, "Select the matching GameCube ipl.bin.");
    } else if (!input_hash(folder / "dsp_rom.bin", dsp_rom_sha256, 8192) ||
               !input_hash(folder / "dsp_coef.bin", dsp_coef_sha256, 4096)) {
        copy(out->detail, "Place the matching dsp_rom.bin and dsp_coef.bin next to ipl.bin.");
    } else {
        out->ok = 1;
        copy(out->detail, "GameCube firmware verified");
    }
    return 1;
}

int verify_disc(const char* path, RecompLauncherCDiscVerify* out) {
    std::ifstream file(fs::u8path(path), std::ios::binary | std::ios::ate);
    std::array<unsigned char, 32> header{};
    if (!file || file.tellg() != static_cast<std::streamoff>(disc_size) ||
        !file.seekg(0) || !file.read(reinterpret_cast<char*>(header.data()), header.size()) ||
        std::memcmp(header.data(), disc_id, 6) || header[6] != disc_number ||
        header[7] != disc_revision || std::memcmp(header.data() + 28, "\xc2\x33\x9f\x3d", 4)) {
        out->verdict = 3;
        return 1;
    }
    out->iso_ok = 1;
    out->netplay_ok = 1;
    out->verdict = 1;
    copy(out->serial, disc_id);
    copy(out->region, "USA");
    return 1;
}

int persist_setup(void* context, const char* disc, const char* bios) {
    auto& profile = *static_cast<Profile*>(context);
    Profile proposed = profile;
    proposed.disc = disc ? disc : "";
    proposed.bios = bios ? bios : "";
    if (!proposed.save())
        return 1;
    profile = std::move(proposed);
    return 0;
}

struct ModOption {
    const char* id;
    const char* label;
    const char* description;
    int Profile::*value;
    int default_value;
    const Choice* choices;
    size_t count;

    const Choice& selected(int selected_value) const {
        const auto end = choices + count;
        const auto found = std::find_if(choices, end, [=](const Choice& choice) {
            return choice.value == selected_value;
        });
        return found == end ? choices[0] : *found;
    }
};

constexpr ModOption widescreen_option{
    "aspect", "Aspect ratio", "Fit to screen follows the game window. Presets keep a fixed aspect ratio.",
    &Profile::widescreen_aspect, 0, aspect_choices, std::size(aspect_choices)};
constexpr ModOption multiplayer_aspect_option{
    "multiplayer-aspect", "Independent multiplayer aspect", "Choose the aspect of your own netplay view.",
    &Profile::multiplayer_aspect, default_multiplayer_aspect,
    multiplayer_aspect_choices, std::size(multiplayer_aspect_choices)};
constexpr ModOption supersampling_option{
    "scale", "Render scale", "Render at a higher resolution and downsample to smooth edges.",
    &Profile::supersampling_scale, default_supersampling, supersampling_choices, std::size(supersampling_choices)};
constexpr ModOption interpolation_option{
    "target-fps", "Presentation rate", "30 fps uses native frames. 60 and 120 fps add generated frames.",
    &Profile::interpolation_rate, default_presentation_rate, rate_choices, std::size(rate_choices)};

struct Mod {
    const char* id;
    const char* name;
    const char* description;
    bool Profile::*enabled;
    const ModOption* option = nullptr;
};

const auto mods_catalog = [] {
    std::vector<Mod> mods{
        {widescreen_id, "Widescreen",
         "Extend the game view horizontally. Choose Fit to screen or a fixed aspect ratio.",
         &Profile::widescreen, &widescreen_option},
        {diagnostics_id, "Gameplay Diagnostics",
         "Record frame timings and CPU diagnostics. Supported netplay builds also record synchronized inputs.",
         &Profile::diagnostics},
    };
    if (efb_supersampling)
        mods.push_back({supersampling_id, "Super Sampling",
            "Render at up to four times the original width and height to smooth edges.",
            &Profile::supersampling, &supersampling_option});
    if (scanout_interpolation)
        mods.push_back({interpolation_id, "Frame interpolation",
            "Choose native 30 fps or generate in-between frames for 60 or 120 fps.",
            &Profile::interpolation, &interpolation_option});
    if (keyboard_mouse_supported)
        mods.push_back({keyboard_mouse_id, "Mouse + Keyboard",
            "Click in gameplay to capture mouse aim. Press Escape for aim settings.",
            &Profile::use_keyboard_mouse});
    return mods;
}();

int mod_count(void*) { return static_cast<int>(mods_catalog.size()); }

bool is_mouse_mod(const char* package) {
    return keyboard_mouse_supported && package && !std::strcmp(package, keyboard_mouse_id);
}

int option_count(const Mod& mod) {
    if (ECHOES_NETPLAY && mod.option == &widescreen_option)
        return 2;
    return is_mouse_mod(mod.id) ? mk::ActionCount + 2 : mod.option ? 1 : 0;
}

int mod_package(void* context, int index, RecompLauncherCModPackage* out) {
    if (index < 0 || index >= mod_count(context))
        return 0;
    const auto& mod = mods_catalog[index];
    copy(out->id, mod.id);
    copy(out->version, "1");
    copy(out->name, mod.name);
    copy(out->description, mod.description);
    out->enabled = static_cast<Profile*>(context)->*mod.enabled;
    out->option_count = option_count(mod);
    return 1;
}

int mod_feature(void* context, int index, RecompLauncherCModFeature* out) {
    if (index < 0 || index >= mod_count(context))
        return 0;
    const auto& mod = mods_catalog[index];
    copy(out->id, mod.id);
    copy(out->package_id, mod.id);
    copy(out->package_version, "1");
    copy(out->package_name, mod.name);
    copy(out->name, mod.name);
    copy(out->description, mod.description);
    out->enabled = static_cast<Profile*>(context)->*mod.enabled;
    out->option_count = option_count(mod);
    if (std::strcmp(mod.id, interpolation_id) == 0)
        out->channel = RECOMP_MOD_CHANNEL_EXPERIMENTAL;
    return 1;
}

const ModOption* option_for(const char* package, const char* option = nullptr) {
    if (!package)
        return nullptr;
    if (ECHOES_NETPLAY && option && !std::strcmp(package, widescreen_id) &&
        !std::strcmp(option, multiplayer_aspect_option.id))
        return &multiplayer_aspect_option;
    const auto found = std::find_if(mods_catalog.begin(), mods_catalog.end(), [=](const Mod& mod) {
        return std::strcmp(package, mod.id) == 0;
    });
    return found == mods_catalog.end() ? nullptr : found->option;
}

int mod_option(void* context, const char* package, int index, RecompLauncherCModOption* out) {
    if (is_mouse_mod(package)) {
        if (index < 0 || index >= mk::ActionCount + 2)
            return 0;
        const auto& settings = static_cast<Profile*>(context)->keyboard_mouse;
        if (index >= 2) {
            const auto& action = mk::actions[index - 2];
            copy(out->id, action.id);
            copy(out->label, action.label);
            copy(out->group, action.group);
            copy(out->value, mk::encode_bindings(settings.bindings[index - 2]));
            copy(out->default_value, mk::encode_bindings(action.initial));
            out->type = RECOMP_MOD_OPTION_BINDING;
        } else if (index == 0) {
            copy(out->id, "sensitivity");
            copy(out->label, "Aim sensitivity");
            copy(out->group, "Mouse aim");
            copy(out->value, std::to_string(settings.sensitivity));
            copy(out->default_value, std::to_string(mk::default_sensitivity));
            out->type = RECOMP_MOD_OPTION_INTEGER;
            out->min_value = mk::min_sensitivity;
            out->max_value = mk::max_sensitivity;
            out->step = 1;
        } else {
            copy(out->id, "invert-y");
            copy(out->label, "Invert vertical aim");
            copy(out->group, "Mouse aim");
            copy(out->value, settings.invert_y ? "true" : "false");
            copy(out->default_value, "false");
            out->type = RECOMP_MOD_OPTION_BOOLEAN;
        }
        return 1;
    }
    const auto* spec = option_for(package);
    if (ECHOES_NETPLAY && index == 1 && spec == &widescreen_option)
        spec = &multiplayer_aspect_option;
    else if (index != 0)
        return 0;
    if (!spec)
        return 0;
    copy(out->id, spec->id);
    copy(out->label, spec->label);
    copy(out->description, spec->description);
    copy(out->value, spec->selected(static_cast<Profile*>(context)->*spec->value).token);
    copy(out->default_value, spec->selected(spec->default_value).token);
    out->type = RECOMP_MOD_OPTION_CHOICE;
    out->choice_count = static_cast<int>(spec->count);
    return 1;
}

int mod_choice(void*, const char* package, const char* option, int index,
               RecompLauncherCModChoice* out) {
    const auto* spec = option_for(package, option);
    if (!spec || !option || std::strcmp(option, spec->id) ||
        index < 0 || static_cast<size_t>(index) >= spec->count)
        return 0;
    copy(out->value, spec->choices[index].token);
    copy(out->label, spec->choices[index].label);
    return 1;
}

int set_mod_option(void* context, const char* package, const char* option, const char* value) {
    if (is_mouse_mod(package) && option && value) {
        auto& profile = *static_cast<Profile*>(context);
        Profile proposed = profile;
        auto& settings = proposed.keyboard_mouse;
        const std::string_view id(option), token(value);
        if (id == "sensitivity") {
            const char* end = token.data() + token.size();
            int percent;
            const auto parsed = std::from_chars(token.data(), end, percent);
            if (parsed.ec != std::errc{} || parsed.ptr != end ||
                !mk::save_sensitivity(profile.sensitivity_path(), percent))
                return 0;
            profile.keyboard_mouse.sensitivity = percent;
            return 1;
        } else if (id == "invert-y") {
            if (token != "true" && token != "false")
                return 0;
            settings.invert_y = token == "true";
        } else {
            const auto action = std::find_if(mk::actions.begin(), mk::actions.end(),
                [=](const mk::ActionInfo& item) { return id == item.id; });
            if (action == mk::actions.end() ||
                !mk::parse_bindings(token, settings.bindings[action - mk::actions.begin()]))
                return 0;
        }
        if (!proposed.save())
            return 0;
        profile = std::move(proposed);
        return 1;
    }
    const auto* spec = option_for(package, option);
    if (!spec || !option || !value || std::strcmp(option, spec->id))
        return 0;
    const auto end = spec->choices + spec->count;
    const auto choice = std::find_if(spec->choices, end, [=](const Choice& choice) {
        return std::strcmp(value, choice.token) == 0;
    });
    if (choice == end)
        return 0;
    auto& profile = *static_cast<Profile*>(context);
    Profile proposed = profile;
    proposed.*spec->value = choice->value;
    if (!proposed.save())
        return 0;
    profile = std::move(proposed);
    return 1;
}

int set_mod(void* context, const char* package, int enabled) {
    if (!package)
        return 0;
    auto& profile = *static_cast<Profile*>(context);
    for (int i = 0; i < mod_count(context); ++i) {
        const auto& mod = mods_catalog[i];
        if (std::strcmp(package, mod.id))
            continue;
        Profile proposed = profile;
        proposed.*mod.enabled = enabled != 0;
        if (!proposed.save())
            return 0;
        profile = std::move(proposed);
        return 1;
    }
    return 0;
}

int set_feature(void* context, const char* package, const char* feature, int enabled) {
    return feature && package && !std::strcmp(feature, package) && set_mod(context, package, enabled);
}

struct RunnerPaths {
    std::string python;
    std::string script;
    std::string work;
};

RunnerPaths runner_paths() {
    RunnerPaths paths;
    const char* directory = SDL_GetBasePath();
    if (!directory)
        throw std::runtime_error(SDL_GetError());
    const auto base = fs::u8path(directory);
    if (!ECHOES_PORTABLE_BUNDLE && !fs::is_regular_file(base / "echoes-build.json"))
        return {python_path, runner_script, work_root};
#ifdef _WIN32
    paths.python = (base / "python" / "pythonw.exe").u8string();
#else
    paths.python = (base / "python" / "bin" / "python3").u8string();
#endif
    paths.script = (base / "tools" / "echoes.py").u8string();
    paths.work = base.u8string();
    if (!fs::is_regular_file(base / "echoes-build.json") ||
        !fs::is_regular_file(fs::u8path(paths.python)) ||
        !fs::is_regular_file(fs::u8path(paths.script)))
        throw std::runtime_error("The game build is incomplete. Extract the complete ZIP before playing.");
    return paths;
}

int launch_game(const Profile& profile, bool background, const std::string& debug_port,
                const RecompLauncherCNetplayLaunch* match = nullptr) {
    const auto runner = runner_paths();
    const std::string bios = fs::u8path(profile.bios).parent_path().u8string();
    const std::string interpolation_rate = std::to_string(profile.interpolation ? profile.interpolation_rate : 30);
    std::vector<const char*> arguments{runner.python.c_str(), runner.script.c_str(), "play", "--work-root", runner.work.c_str(),
        "--profile", profile.directory.c_str(), "--disc", profile.disc.c_str(), "--bios", bios.c_str(),
        "--port", debug_port.c_str()};
    if (!profile.diagnostics)
        arguments.push_back("--no-diagnostics");
    if (!profile.widescreen) {
        arguments.push_back("--no-fit-to-screen");
    } else {
        arguments.push_back("--widescreen-aspect");
        arguments.push_back(widescreen_option.selected(profile.widescreen_aspect).token);
    }
    const auto scale = std::to_string(profile.supersampling ? profile.supersampling_scale : 1);
    if (efb_supersampling) {
        arguments.push_back("--efb-scale");
        arguments.push_back(scale.c_str());
    }
    if (scanout_interpolation) {
        arguments.push_back("--interpolation-fps");
        arguments.push_back(interpolation_rate.c_str());
    }
    if (background)
        arguments.push_back("--background");
    std::string mouse_settings;
    if (keyboard_mouse_supported && profile.use_keyboard_mouse) {
        std::ostringstream encoded;
        profile.keyboard_mouse.write(encoded);
        mouse_settings = encoded.str();
        arguments.push_back("--keyboard-mouse");
        arguments.push_back(mouse_settings.c_str());
    }
    std::array<std::string, 4> match_values;
    std::array<std::string, 3> packet_pipe_values;
#if defined(_WIN32) && ECHOES_NETPLAY && ECHOES_PACKET_PIPE
    std::unique_ptr<echoes::netplay::PacketBridge> packet_bridge;
#endif
    if (match) {
        if (match->player_count < 2 || match->player_count > 4 || match->is_spectator ||
            match->host_spectates || (match->rollback && !ECHOES_LOCAL_ROLLBACK) ||
            match->local_slot < 0 || match->local_slot >= match->player_count)
            throw std::runtime_error("This Echoes build cannot run the selected match configuration.");
        match_values[0] = std::to_string(match->session_id);
        match_values[1] = std::to_string(match->local_slot);
        match_values[2] = std::to_string(match->input_delay);
        for (int i = 0; i < match->player_count; ++i) {
            const int port = match->slot_port_valid ? match->slot_port[i] : i;
            if (port < 0 || port > 3)
                throw std::runtime_error("The match contains an invalid GameCube controller seat.");
            match_values[3].push_back(static_cast<char>('0' + port));
        }
        arguments.push_back("--netplay");
        for (const auto& value : match_values)
            arguments.push_back(value.c_str());
        arguments.push_back(match->bind_hostport);
        arguments.push_back(match->peer_hostport);
        arguments.push_back("--netplay-aspect");
        arguments.push_back(multiplayer_aspect_option.selected(profile.multiplayer_aspect).token);
        if(ECHOES_LOCAL_ROLLBACK) {
            arguments.push_back("--netplay-mode");
            arguments.push_back(match->rollback?"local":"delay");
        }
        if(match->transport_ice_hub) {
#if defined(_WIN32) && ECHOES_NETPLAY && ECHOES_PACKET_PIPE
            packet_bridge=std::move(echoes::netplay::prepared_bridge);
            if(!packet_bridge || !packet_bridge->matches(*match))
                throw std::runtime_error("The established game connection was not retained for launch.");
            packet_pipe_values=packet_bridge->create_pipe();
            arguments.push_back("--netplay-pipe");
            for(const auto& value:packet_pipe_values)arguments.push_back(value.c_str());
#else
            throw std::runtime_error("This Echoes build cannot hand an ICE connection to its game runtime.");
#endif
        }
    } else {
        arguments.push_back("--cards");
        for (size_t slot = 0; slot < profile.card_paths.size(); ++slot)
            arguments.push_back(profile.card_enabled[slot] ? profile.card_paths[slot].c_str() : "-");
    }
    arguments.push_back(nullptr);
#if defined(_WIN32) && ECHOES_NETPLAY && ECHOES_PACKET_PIPE
    if(packet_bridge)return packet_bridge->run(arguments);
#endif
    SDL_Process* process = SDL_CreateProcess(arguments.data(), false);
    if (!process)
        throw std::runtime_error(SDL_GetError());
    int code = 1;
    bool exited;
#if ECHOES_NETPLAY
    if (match) {
        rnet_lobby_host_relay_release_port();
        while (!(exited = SDL_WaitProcess(process, false, &code))) {
            rnet_lobby_pump();
            SDL_Delay(10);
        }
    } else
#endif
        exited = SDL_WaitProcess(process, true, &code);
    SDL_DestroyProcess(process);
    if (!exited || code != 0)
        throw std::runtime_error("The game could not start or exited with an error. See play-error.log in the profile directory.");
    return 0;
}

int run_launcher(int argc, char** argv, bool& background, std::string& profile_directory) {
    std::string initial_disc, initial_bios, debug_port = "0";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--background") {
            background = true;
            continue;
        }
        if (i + 1 >= argc)
            throw std::runtime_error("Missing launcher option value.");
        const char* value = argv[++i];
        if (arg == "--profile") profile_directory = value;
        else if (arg == "--disc") initial_disc = value;
        else if (arg == "--bios") initial_bios = value;
        else if (arg == "--port") debug_port = value;
        else throw std::runtime_error("Unknown launcher option.");
    }
    if (profile_directory.empty()) {
        char* pref = SDL_GetPrefPath("Recomp", "Metroid Prime 2 Echoes");
        if (!pref)
            throw std::runtime_error(SDL_GetError());
        profile_directory = pref;
        SDL_free(pref);
    }
    Profile profile;
    profile_directory = fs::absolute(fs::u8path(profile_directory)).u8string();
    profile.directory = profile_directory;
    fs::create_directories(fs::u8path(profile.directory));
    profile.load();
    if (!initial_disc.empty()) profile.disc = fs::absolute(fs::u8path(initial_disc)).u8string();
    if (!initial_bios.empty()) profile.bios = fs::absolute(fs::u8path(initial_bios)).u8string();
    if (profile.bios.size() >= sizeof(RecompLauncherCSettings{}.bios_path))
        throw std::runtime_error("The firmware path is too long.");

    RecompLauncherCModProvider mods{};
    mods.ctx = &profile;
    mods.package_count = mod_count;
    mods.package_get = mod_package;
    mods.set_enabled = set_mod;
    mods.option_get = mod_option;
    mods.choice_get = mod_choice;
    mods.set_option = set_mod_option;
    mods.feature_count = mod_count;
    mods.feature_get = mod_feature;
    mods.feature_enable = set_feature;
    mods.feature_option_get = [](void* context, const char* package, const char* feature,
                                 int index, RecompLauncherCModOption* out) {
        return package && feature && !std::strcmp(package, feature)
            ? mod_option(context, package, index, out) : 0;
    };
    mods.feature_choice_get = [](void* context, const char* package, const char* feature,
                                 const char* option, int index, RecompLauncherCModChoice* out) {
        return package && feature && !std::strcmp(package, feature)
            ? mod_choice(context, package, option, index, out) : 0;
    };
    mods.feature_set_option = [](void* context, const char* package, const char* feature,
                                 const char* option, const char* value) {
        return package && feature && !std::strcmp(package, feature)
            ? set_mod_option(context, package, option, value) : 0;
    };

    const std::string config = (fs::u8path(profile.directory) / "ui.ini").u8string();
    const std::string binds = (fs::u8path(profile.directory) / "keybinds.ini").u8string();
    RecompLauncherCGameInfo game{};
    game.name = title_name;
    game.platform = "NINTENDO GAMECUBE";
    game.theme = "gamecube";
    game.region = "USA";
    game.rom_noun = "disc image";
    game.has_bios = 1;
    game.bios_name = "GameCube IPL";
    const char* const bios_patterns[]{"*.bin"};
    game.bios_patterns = bios_patterns;
    game.num_bios_patterns = 1;
    game.bios_filter_desc = "GameCube IPL (ipl.bin)";
    game.disc_verify = verify_disc;
    game.bios_verify = verify_bios;
    game.host_persists_paths = 1;
    game.persist_setup = persist_setup;
    game.persist_setup_ctx = &profile;
    game.config_path = config.c_str();
    game.keybinds_path = binds.c_str();
    game.num_players = 4;
    game.lock_device = !controller_profiles;
    game.settings_bindings = controller_profiles;
    game.mods = &mods;
#if ECHOES_NETPLAY
    RecompNetplayHostHooks netplay{};
    netplay.game_name = title_name;
    netplay.game_version = netplay_version;
    netplay.content_fingerprint = disc_sha256;
    netplay.default_lobby_name = "Echoes Multiplayer";
    netplay.platform = "gamecube";
    netplay.input_player = 0;
    netplay.netplay_max_players = 4;
    netplay.netplay_delay_sync_from_players = ECHOES_LOCAL_ROLLBACK?0:2;
    netplay.fill_match_caps = [](void*, const RecompLauncherCSettings*, RNetLobbyMatchCaps* caps) {
        if(!ECHOES_LOCAL_ROLLBACK)caps->rollback=0;
        caps->input_prediction=caps->rollback?8:0;
    };
    if (recomp_netplay_host_init(&netplay))
        throw std::runtime_error("Recomp Net could not initialize.");
    const struct LobbyLifetime {
        ~LobbyLifetime() {
#if defined(_WIN32) && ECHOES_PACKET_PIPE
            echoes::netplay::prepared_bridge.reset();
#endif
            recomp_netplay_host_shutdown();
        }
    } lobby_lifetime;
    rnet_lobby_set_relay_host_pref(ECHOES_PACKET_PIPE?1:0);
    if(ECHOES_PACKET_PIPE)rnet_lobby_set_relay_via_ice(1);
    RecompLauncherCNetplayCallbacks callbacks = *recomp_netplay_host_callbacks();
    if(!ECHOES_LOCAL_ROLLBACK)callbacks.rollback_set=nullptr;
    callbacks.input_prediction_set = nullptr;
    if(!ECHOES_PACKET_PIPE)callbacks.relay_via_ice_set=nullptr;
#if defined(_WIN32) && ECHOES_PACKET_PIPE
    echoes::netplay::original_callbacks=callbacks;
    callbacks.fill_launch=echoes::netplay::prepare_launch;
#endif
    game.netplay_supported = 1;
    game.netplay = &callbacks;
#endif

    RecompLauncherCSettings settings{};
    settings.window_scale = 2;
    settings.enable_audio = 1;
    settings.volume = 100;
    settings.audio_freq = 48000;
    copy(settings.bios_path, profile.bios);
    for (size_t slot = 0; slot < profile.card_paths.size(); ++slot) {
        if (profile.card_paths[slot].empty()) {
            const auto path = fs::u8path(profile.directory) / (slot == 0 ? "MemoryCardA.raw" : "MemoryCardB.raw");
            echoes::cards::ensure(path, static_cast<unsigned>(slot));
            profile.card_paths[slot] = path.u8string();
        }
        if (profile.card_paths[slot].size() >= sizeof(settings.memcard_path[slot]))
            throw std::runtime_error("The memory-card path is too long.");
        copy(settings.memcard_path[slot], profile.card_paths[slot]);
    }
    const char* base = SDL_GetBasePath();
    if (!base)
        throw std::runtime_error(SDL_GetError());
    const std::string assets = (fs::u8path(base) / "assets").u8string();
    char chosen[4096]{};
    // Shared UI fallbacks also use the process directory for preference files.
    fs::current_path(fs::u8path(profile.directory));
    auto pads = gcnllr::gamecube_input::defaults();
    RecompLauncherCSettings defaults = settings;
    if (controller_profiles) {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
            throw std::runtime_error(SDL_GetError());
        // Keep SDL instance IDs valid until we consume the shared picker's result.
        recomp_launcher_set_preserve_sdl(1);
        if (fs::exists("controllers.cfg") && !gcnllr::gamecube_input::load("controllers.cfg", pads))
            throw std::runtime_error("The controller settings could not be read.");
        echoes::controllers::read(defaults, gcnllr::gamecube_input::defaults(), {});
        echoes::controllers::read(settings, pads, gcnllr::gamecube_input::connected_devices());
        game.default_settings = &defaults;
    }
    recomp_launcher_set_window_hidden(background);
    while (true) {
        settings.netplay_launch = {};
        for (size_t slot = 0; slot < profile.card_enabled.size(); ++slot)
            settings.memcard_enabled[slot] = profile.card_enabled[slot] ? 1 : -1;
        echoes::cards::begin_ui();
        const int result = recomp_launcher_run_window(title_name, &settings, &game, assets.c_str(),
                                                       profile.disc.c_str(), chosen, sizeof(chosen));
        if (controller_profiles &&
            (result == RECOMP_LAUNCHER_RESULT_QUIT || result == RECOMP_LAUNCHER_RESULT_LAUNCH)) {
            echoes::controllers::apply(pads, settings, gcnllr::gamecube_input::connected_devices());
            if (!gcnllr::gamecube_input::save("controllers.cfg", pads))
                throw std::runtime_error("The controller settings could not be saved.");
        }
        if (result == RECOMP_LAUNCHER_RESULT_QUIT || result == RECOMP_LAUNCHER_RESULT_LAUNCH) {
            for (size_t slot = 0; slot < profile.card_paths.size(); ++slot) {
                profile.card_paths[slot] = settings.memcard_path[slot];
                profile.card_enabled[slot] = settings.memcard_enabled[slot] > 0;
            }
        }
        if (result == RECOMP_LAUNCHER_RESULT_QUIT) {
            if (!profile.save())
                throw std::runtime_error("The launcher profile could not be saved.");
            return 0;
        }
        if (result != RECOMP_LAUNCHER_RESULT_LAUNCH)
            throw std::runtime_error("The shared launcher could not open.");
        if (persist_setup(&profile, chosen, settings.bios_path) != 0)
            throw std::runtime_error("The launcher profile could not be saved.");
#if ECHOES_NETPLAY
        if (settings.netplay_launch.enabled) {
            try {
                launch_game(profile, background, debug_port, &settings.netplay_launch);
            } catch (const std::exception& error) {
                std::ofstream(fs::u8path(profile.directory) / "launcher-error.log") << error.what() << '\n';
                recomp_netplay_host_set_runtime_error(error.what());
            }
            recomp_netplay_host_begin_soft_return(&game, 1);
            profile.refresh_sensitivity();
            continue;
        }
#endif
        return launch_game(profile, background, debug_port);
    }
}
}  // namespace

int main(int argc, char** argv) {
    bool background = false;
    std::string directory;
    try {
        return run_launcher(argc, argv, background, directory);
    } catch (const std::exception& error) {
        if (!directory.empty())
            std::ofstream(fs::u8path(directory) / "launcher-error.log") << error.what() << '\n';
        if (!background)
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_name, error.what(), nullptr);
        return 1;
    }
}

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return SDL_RunApp(0, nullptr, main, nullptr);
}
#endif
