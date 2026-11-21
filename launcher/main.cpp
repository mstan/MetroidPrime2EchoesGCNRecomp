// SPDX-License-Identifier: MIT
#include "build_config.h"
#include "gamecube_input.hpp"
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

#include <array>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
constexpr char diagnostics_id[] = "echoes.gameplay-diagnostics";
constexpr char widescreen_id[] = "echoes.widescreen";
constexpr char interpolation_id[] = "echoes.frame-interpolation";
constexpr char interpolation_rate_id[] = "target-fps";
constexpr std::array presentation_rates{30, 60, 120};
constexpr int default_presentation_rate = 60;

bool supported_presentation_rate(int rate) {
    for (int choice : presentation_rates)
        if (rate == choice)
            return true;
    return false;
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
    bool fit_to_screen = true;
    bool supersampling = false;
    bool interpolation = true;
    int interpolation_rate = default_presentation_rate;

    fs::path settings() const { return fs::u8path(directory) / "launcher.cfg"; }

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
                fit_to_screen = fit;
            bool scale;
            if (file >> scale)
                supersampling = scale;
            bool smooth;
            if (file >> smooth)
                interpolation = smooth;
            int rate;
            if ((file >> rate) && supported_presentation_rate(rate))
                interpolation_rate = rate;
        }
    }

    bool save() const {
        const fs::path current = settings();
        fs::path pending = current;
        pending += "." + std::to_string(SDL_GetPerformanceCounter()) + ".tmp";
        std::ofstream file(pending);
        file << std::quoted(disc) << '\n' << std::quoted(bios) << '\n'
             << diagnostics << '\n' << fit_to_screen << '\n' << supersampling << '\n'
             << interpolation << '\n' << interpolation_rate << '\n';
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

struct Mod {
    const char* id;
    const char* name;
    const char* description;
    bool Profile::*enabled;
};

const auto mods_catalog = [] {
    std::vector<Mod> mods{
        {widescreen_id, "Fit to screen",
         "Fill the game window and adjust each local player's camera as the window resizes.",
         &Profile::fit_to_screen},
        {diagnostics_id, "Gameplay Diagnostics",
         "Record CPU fallback and guest code-page misses in each game session.",
         &Profile::diagnostics},
    };
    if (efb_supersampling)
        mods.push_back({"echoes.supersampling", "2× supersampling",
            "Render at 1280×960 and average four samples per output pixel to smooth edges.",
            &Profile::supersampling});
    if (scanout_interpolation)
        mods.push_back({interpolation_id, "Frame interpolation",
            "Choose native 30 fps or generate in-between frames for 60 or 120 fps.",
            &Profile::interpolation});
    return mods;
}();

int mod_count(void*) { return static_cast<int>(mods_catalog.size()); }

int mod_package(void* context, int index, RecompLauncherCModPackage* out) {
    if (index < 0 || index >= mod_count(context))
        return 0;
    const auto& mod = mods_catalog[index];
    copy(out->id, mod.id);
    copy(out->version, "1");
    copy(out->name, mod.name);
    copy(out->description, mod.description);
    out->enabled = static_cast<Profile*>(context)->*mod.enabled;
    out->option_count = std::strcmp(mod.id, interpolation_id) == 0 ? 1 : 0;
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
    if (std::strcmp(mod.id, interpolation_id) == 0) {
        out->option_count = 1;
        out->channel = RECOMP_MOD_CHANNEL_EXPERIMENTAL;
    }
    return 1;
}

int interpolation_option(void* context, const char* package, int index, RecompLauncherCModOption* out) {
    if (!scanout_interpolation || !package || index != 0 || std::strcmp(package, interpolation_id))
        return 0;
    copy(out->id, interpolation_rate_id);
    copy(out->label, "Presentation rate");
    copy(out->description, "30 fps uses native frames. 60 and 120 fps add generated frames.");
    copy(out->value, std::to_string(static_cast<Profile*>(context)->interpolation_rate));
    copy(out->default_value, std::to_string(default_presentation_rate));
    out->type = RECOMP_MOD_OPTION_CHOICE;
    out->choice_count = static_cast<int>(presentation_rates.size());
    return 1;
}

int interpolation_choice(void*, const char* package, const char* option, int index,
                         RecompLauncherCModChoice* out) {
    if (!scanout_interpolation || !package || !option || std::strcmp(package, interpolation_id) ||
        std::strcmp(option, interpolation_rate_id) ||
        index < 0 || index >= static_cast<int>(presentation_rates.size()))
        return 0;
    const auto rate = std::to_string(presentation_rates[index]);
    copy(out->value, rate);
    copy(out->label, rate + " fps");
    return 1;
}

int set_interpolation_option(void* context, const char* package, const char* option, const char* value) {
    if (!scanout_interpolation || !package || !option || !value ||
        std::strcmp(package, interpolation_id) || std::strcmp(option, interpolation_rate_id))
        return 0;
    const char* end = value + std::strlen(value);
    int rate{};
    const auto parsed = std::from_chars(value, end, rate);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !supported_presentation_rate(rate))
        return 0;
    auto& profile = *static_cast<Profile*>(context);
    Profile proposed = profile;
    proposed.interpolation_rate = rate;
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

int launch_game(const Profile& profile, bool background, const std::string& debug_port,
                const RecompLauncherCNetplayLaunch* match = nullptr) {
    const std::string bios = fs::u8path(profile.bios).parent_path().u8string();
    const std::string interpolation_rate = std::to_string(profile.interpolation ? profile.interpolation_rate : 30);
    std::vector<const char*> arguments{python_path, runner_script, "play", "--work-root", work_root,
        "--profile", profile.directory.c_str(), "--disc", profile.disc.c_str(), "--bios", bios.c_str(),
        "--port", debug_port.c_str()};
    if (!profile.diagnostics)
        arguments.push_back("--no-diagnostics");
    if (!profile.fit_to_screen)
        arguments.push_back("--no-fit-to-screen");
    if (efb_supersampling) {
        arguments.push_back("--efb-scale");
        arguments.push_back(profile.supersampling ? "2" : "1");
    }
    if (scanout_interpolation) {
        arguments.push_back("--interpolation-fps");
        arguments.push_back(interpolation_rate.c_str());
    }
    if (background)
        arguments.push_back("--background");
    std::array<std::string, 4> match_values;
    if (match) {
        if (match->player_count < 2 || match->player_count > 4 || match->is_spectator ||
            match->host_spectates || match->transport_ice_hub || match->rollback ||
            match->local_slot < 0 || match->local_slot >= match->player_count)
            throw std::runtime_error("Echoes requires a seated delay-sync match.");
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
    }
    arguments.push_back(nullptr);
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
    mods.option_get = interpolation_option;
    mods.choice_get = interpolation_choice;
    mods.set_option = set_interpolation_option;
    mods.feature_count = mod_count;
    mods.feature_get = mod_feature;
    mods.feature_enable = set_feature;
    mods.feature_option_get = [](void* context, const char* package, const char* feature,
                                 int index, RecompLauncherCModOption* out) {
        return package && feature && !std::strcmp(package, feature)
            ? interpolation_option(context, package, index, out) : 0;
    };
    mods.feature_choice_get = [](void* context, const char* package, const char* feature,
                                 const char* option, int index, RecompLauncherCModChoice* out) {
        return package && feature && !std::strcmp(package, feature)
            ? interpolation_choice(context, package, option, index, out) : 0;
    };
    mods.feature_set_option = [](void* context, const char* package, const char* feature,
                                 const char* option, const char* value) {
        return package && feature && !std::strcmp(package, feature)
            ? set_interpolation_option(context, package, option, value) : 0;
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
    game.lock_device = 1;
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
    netplay.netplay_delay_sync_from_players = 2;
    netplay.fill_match_caps = [](void*, const RecompLauncherCSettings*, RNetLobbyMatchCaps* caps) {
        caps->rollback = 0;
        caps->input_prediction = 0;
    };
    if (recomp_netplay_host_init(&netplay))
        throw std::runtime_error("Recomp Net could not initialize.");
    const struct LobbyLifetime {
        ~LobbyLifetime() { recomp_netplay_host_shutdown(); }
    } lobby_lifetime;
    rnet_lobby_set_relay_host_pref(0);
    RecompLauncherCNetplayCallbacks callbacks = *recomp_netplay_host_callbacks();
    callbacks.rollback_set = nullptr;
    callbacks.input_prediction_set = nullptr;
    callbacks.relay_via_ice_set = nullptr;
    game.netplay_supported = 1;
    game.netplay = &callbacks;
#endif

    RecompLauncherCSettings settings{};
    settings.window_scale = 2;
    settings.enable_audio = 1;
    settings.volume = 100;
    settings.audio_freq = 48000;
    copy(settings.bios_path, profile.bios);
    const char* base = SDL_GetBasePath();
    if (!base)
        throw std::runtime_error(SDL_GetError());
    const std::string assets = (fs::u8path(base) / "assets").u8string();
    char chosen[4096]{};
    // Shared UI fallbacks also use the process directory for preference files.
    fs::current_path(fs::u8path(profile.directory));
    if (controller_profiles && !fs::exists("controllers.cfg") &&
        !gcnllr::gamecube_input::save("controllers.cfg", gcnllr::gamecube_input::defaults()))
        throw std::runtime_error("The default controller settings could not be saved.");
    recomp_launcher_set_window_hidden(background);
    while (true) {
        settings.netplay_launch = {};
        const int result = recomp_launcher_run_window(title_name, &settings, &game, assets.c_str(),
                                                       profile.disc.c_str(), chosen, sizeof(chosen));
        if (result == RECOMP_LAUNCHER_RESULT_QUIT)
            return 0;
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
