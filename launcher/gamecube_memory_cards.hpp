// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>

namespace echoes::cards {

struct Usage {
    unsigned used = 0;
    unsigned capacity = 0;
    bool formatted = false;
};

// Throw a user-facing error for invalid inputs and failed writes.
Usage inspect(const std::filesystem::path& path);
void create(const std::filesystem::path& path, unsigned slot);
void ensure(const std::filesystem::path& path, unsigned slot);
std::filesystem::path import_file(const std::filesystem::path& source,
                                  const std::filesystem::path& directory, unsigned slot);
void begin_ui();
unsigned ui_generation();

} // namespace echoes::cards
