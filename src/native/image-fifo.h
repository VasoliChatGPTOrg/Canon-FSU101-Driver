#pragma once
#include "controller.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>

namespace fsu101 {

// Select the complete controller transfer once. Windows may complete the
// associated bulk IN in multiple reads without another control request.
template<class Select, class Read>
std::uint32_t read_memory(std::uint32_t address, std::span<std::uint8_t> pixels, Select select, Read read)
{
    if (pixels.empty())
        return 0;
    if (pixels.size() > std::numeric_limits<std::uint32_t>::max())
        return 87; // ERROR_INVALID_PARAMETER
    auto size = static_cast<std::uint32_t>(pixels.size());
    auto header = memory_header(address, size);
    if (auto error = select(memory_select(false), header))
        return error;
    while (!pixels.empty()) {
        auto block = pixels.first(std::min<std::size_t>(pixels.size(), 64 * 1024));
        std::uint32_t received = 0;
        if (auto error = read(block, received))
            return error;
        if (!received || received > block.size())
            return 13; // ERROR_INVALID_DATA
        pixels = pixels.subspan(received);
    }
    return 0;
}

inline bool orient_gray_rows(std::span<std::uint8_t> pixels, std::size_t stride)
{
    if (!stride || pixels.size() % stride)
        return false;
    while (!pixels.empty()) {
        auto row = pixels.first(stride);
        std::reverse(row.begin(), row.end());
        pixels = pixels.subspan(stride);
    }
    return true;
}
}
