// SPDX-License-Identifier: MIT
#include "gamecube_memory_cards.hpp"
#include "gcnllr/card_format.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace echoes::cards {
namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

constexpr unsigned block_size = GCN_CARD_BLOCK_SIZE;
constexpr unsigned system_blocks = GCN_CARD_SYSTEM_BLOCKS;
constexpr unsigned default_blocks = GCN_CARD_STANDARD_BLOCKS;
constexpr unsigned max_blocks = 2048;
constexpr unsigned directory_check = 0x1ffc;
constexpr unsigned header_check = 0x1fc;
constexpr unsigned entry_size = 0x40;
constexpr uint16_t chain_end = 0xffff;
unsigned generation = 0;

unsigned word(const uint8_t* bytes) {
    return unsigned(bytes[0]) * 256 + bytes[1];
}

void put(uint8_t* bytes, unsigned value) {
    bytes[0] = static_cast<uint8_t>(value >> 8);
    bytes[1] = static_cast<uint8_t>(value);
}

bool checked(const uint8_t* area, unsigned length, const uint8_t* stored) {
    uint8_t checksum[4];
    gcn_card_seal(area, length, checksum);
    return std::equal(std::begin(checksum), std::end(checksum), stored);
}

bool valid_size(uintmax_t length) {
    return length >= 64 * block_size && length <= max_blocks * block_size &&
           !(length & (length - 1));
}

Usage inspect_header(const Bytes& bytes, unsigned blocks) {
    const auto* data = bytes.data();
    const unsigned capacity = blocks - system_blocks;
    if (std::all_of(bytes.begin(), bytes.end(), [](auto byte) { return byte == 0xff; }))
        return {0, capacity, false};
    if (word(data + 0x22) != blocks / 16 || !checked(data, header_check, data + header_check))
        throw std::runtime_error("The card header is invalid or has the wrong size.");

    const auto* directory = data + block_size;
    if (!checked(directory, directory_check, directory + directory_check) &&
        !checked(directory + block_size, directory_check, directory + block_size + directory_check))
        throw std::runtime_error("Both copies of the card directory are invalid.");

    const auto* first = data + block_size * 3;
    const auto* second = first + block_size;
    const auto valid_bat = [capacity](const uint8_t* bat) {
        return checked(bat + 4, block_size - 4, bat) && word(bat + 6) <= capacity;
    };
    const bool first_ok = valid_bat(first);
    const bool second_ok = valid_bat(second);
    if (!first_ok && !second_ok)
        throw std::runtime_error("Both copies of the card allocation table are invalid.");
    const auto generation = static_cast<uint16_t>(word(second + 4) - word(first + 4));
    const auto* active = second_ok && (!first_ok || (generation && generation < 0x8000))
        ? second : first;
    return {capacity - word(active + 6), capacity, true};
}

Bytes read(const fs::path& path, size_t size) {
    std::ifstream input(path, std::ios::binary);
    Bytes data(size);
    if (!input.read(reinterpret_cast<char*>(data.data()), size))
        throw std::runtime_error("The memory card could not be read.");
    return data;
}

Bytes blank_card(unsigned blocks, unsigned slot) {
    Bytes bytes(blocks * block_size);
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const uint64_t ticks = static_cast<uint64_t>(seconds - 946684800) * 40500000;
    std::random_device random;
    std::array<uint8_t, 12> serial;
    for (auto& byte : serial)
        byte = static_cast<uint8_t>(random());
    gcn_card_format_blank(bytes.data(), blocks, slot, serial.data(), ticks);
    return bytes;
}

void write_new(const fs::path& path, const Bytes& data) {
    // Exclusive creation protects an existing card even if a picker or a
    // second launcher chose the same path.
#ifdef _WIN32
    auto* file = _wfopen(path.c_str(), L"wbx");
#else
    auto* file = std::fopen(path.c_str(), "wbx");
#endif
    if (!file)
        throw std::runtime_error("The card could not be created. Choose an unused file name.");
    const bool written = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    if (std::fclose(file) == 0 && written)
        return;
    std::error_code error;
    fs::remove(path, error);
    throw std::runtime_error("The card could not be written.");
}

Bytes import_save(const fs::path& path, uintmax_t length, unsigned slot) {
    if (length < entry_size + block_size || length > entry_size + (max_blocks - system_blocks) * block_size ||
        (length - entry_size) % block_size)
        throw std::runtime_error("This is not a supported GameCube card image or GCI save.");
    const auto save = read(path, static_cast<size_t>(length));
    const unsigned count = word(save.data() + 0x38);
    if (count != (length - entry_size) / block_size || word(save.data()) == chain_end ||
        word(save.data()) == 0)
        throw std::runtime_error("The GCI file has an invalid block count or game ID.");
    unsigned blocks = default_blocks;
    while (blocks - system_blocks < count)
        blocks *= 2;
    auto card = blank_card(blocks, slot);
    auto* directory = card.data() + block_size;
    std::copy_n(save.data(), entry_size, directory);
    put(directory + 0x36, system_blocks);
    gcn_card_seal(directory, directory_check, directory + directory_check);
    std::copy_n(directory, block_size, directory + block_size);

    auto* allocation = card.data() + 3 * block_size;
    put(allocation + 6, blocks - system_blocks - count);
    put(allocation + 8, system_blocks + count - 1);
    for (unsigned entry = 0; entry < count; ++entry)
        put(allocation + 10 + 2 * entry, entry + 1 == count ? chain_end : system_blocks + entry + 1);
    gcn_card_seal(allocation + 4, block_size - 4, allocation);
    std::copy_n(allocation, block_size, allocation + block_size);
    std::copy(save.begin() + entry_size, save.end(), card.begin() + system_blocks * block_size);
    return card;
}
} // namespace

Usage inspect(const std::filesystem::path& path) {
    const auto length = fs::file_size(path);
    if (!valid_size(length))
        throw std::runtime_error("This file is not a supported GameCube memory card image.");
    return inspect_header(read(path, system_blocks * block_size), static_cast<unsigned>(length / block_size));
}

void create(const std::filesystem::path& path, unsigned slot) {
    write_new(path, blank_card(default_blocks, slot));
}

void ensure(const std::filesystem::path& path, unsigned slot) {
    if (!fs::exists(path))
        create(path, slot);
}

std::filesystem::path import_file(const std::filesystem::path& source,
                                  const std::filesystem::path& directory, unsigned slot) {
    const auto length = fs::file_size(source);
    Bytes card;
    if (valid_size(length)) {
        card = read(source, static_cast<size_t>(length));
        inspect_header(card, static_cast<unsigned>(length / block_size));
    } else {
        card = import_save(source, length, slot);
    }
    fs::create_directories(directory);
    const auto name = source.stem();
    for (unsigned attempt = 1; ; ++attempt) {
        auto leaf = name;
        if (attempt > 1)
            leaf += "-" + std::to_string(attempt);
        leaf += ".raw";
        auto destination = directory / leaf;
        if (fs::exists(destination))
            continue;
        write_new(destination, card);
        return destination;
    }
}

void begin_ui() { ++generation; }
unsigned ui_generation() { return generation; }
} // namespace echoes::cards
