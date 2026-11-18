// SPDX-License-Identifier: MIT
#include "build_config.h"
#include "gamecube_input.hpp"
#include "recomp_launcher.h"
#include "sha256.h"
#include <SDL3/SDL.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL_main.h>
#endif

#include <array>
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
        }
    }

    bool save() const {
        const fs::path current = settings();
        fs::path pending = current;
        pending += "." + std::to_string(SDL_GetPerformanceCounter()) + ".tmp";
        std::ofstream file(pending);
        file << std::quoted(disc) << '\n' << std::quoted(bios) << '\n'
             << diagnostics << '\n' << fit_to_screen << '\n';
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

constexpr Mod mods_catalog[]{
    {widescreen_id, "Fit to screen",
     "Fill the game window and adjust each local player's camera as the window resizes.",
     &Profile::fit_to_screen},
    {diagnostics_id, "Gameplay Diagnostics",
     "Record CPU fallback and guest code-page misses in each game session.",
     &Profile::diagnostics},
};

int mod_count(void*) { return static_cast<int>(std::size(mods_catalog)); }

int mod_package(void* context, int index, RecompLauncherCModPackage* out) {
    if (index < 0 || index >= mod_count(context))
        return 0;
    const auto& mod = mods_catalog[index];
    copy(out->id, mod.id);
    copy(out->version, "1");
    copy(out->name, mod.name);
    copy(out->description, mod.description);
    out->enabled = static_cast<Profile*>(context)->*mod.enabled;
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
    return 1;
}

int set_mod(void* context, const char* package, int enabled) {
    if (!package)
        return 0;
    auto& profile = *static_cast<Profile*>(context);
    for (const auto& mod : mods_catalog) {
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

int launch_game(const Profile& profile, bool background, const std::string& debug_port) {
    const std::string bios = fs::u8path(profile.bios).parent_path().u8string();
    std::vector<const char*> arguments{python_path, runner_script, "play", "--work-root", work_root,
        "--profile", profile.directory.c_str(), "--disc", profile.disc.c_str(), "--bios", bios.c_str(),
        "--port", debug_port.c_str()};
    if (!profile.diagnostics)
        arguments.push_back("--no-diagnostics");
    if (!profile.fit_to_screen)
        arguments.push_back("--no-fit-to-screen");
    if (background)
        arguments.push_back("--background");
    arguments.push_back(nullptr);
    SDL_Process* process = SDL_CreateProcess(arguments.data(), false);
    if (!process)
        throw std::runtime_error(SDL_GetError());
    int code = 1;
    const bool exited = SDL_WaitProcess(process, true, &code);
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
    mods.feature_count = mod_count;
    mods.feature_get = mod_feature;
    mods.feature_enable = set_feature;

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
    const std::string initial_image = profile.disc;
    char chosen[4096]{};
    // Shared UI fallbacks also use the process directory for preference files.
    fs::current_path(fs::u8path(profile.directory));
    if (controller_profiles && !fs::exists("controllers.cfg") &&
        !gcnllr::gamecube_input::save("controllers.cfg", gcnllr::gamecube_input::defaults()))
        throw std::runtime_error("The default controller settings could not be saved.");
    recomp_launcher_set_window_hidden(background);
    const int result = recomp_launcher_run_window(title_name, &settings, &game, assets.c_str(),
                                                 initial_image.c_str(), chosen, sizeof(chosen));
    if (result == RECOMP_LAUNCHER_RESULT_QUIT)
        return 0;
    if (result != RECOMP_LAUNCHER_RESULT_LAUNCH)
        throw std::runtime_error("The shared launcher could not open.");
    if (persist_setup(&profile, chosen, settings.bios_path) != 0)
        throw std::runtime_error("The launcher profile could not be saved.");
    return launch_game(profile, background, debug_port);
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
