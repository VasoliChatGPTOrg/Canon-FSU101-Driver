#include "../src/native/image-fifo.h"
#include <cassert>
#include <vector>

int main()
{
    // Header and size observed during optical reference acquisition.
    std::vector<std::uint8_t> pixels(1890000);
    const std::array<std::uint8_t,8> edge_header{0,0,0,0x10,0xd0,0xd6,0x1c,0};
    unsigned selections = 0, offset = 0;
    auto select = [&](fsu101::VendorControl request, const auto& header) {
        assert(request.type == 0x40 && request.request == 0x82 && request.value == 0x82 && request.index == 0);
        assert(header == edge_header);
        ++selections;
        return 0u;
    };
    auto read = [&](std::span<std::uint8_t> block, std::uint32_t& count) {
        assert(block.size() <= 65536 && block.size() <= pixels.size()-offset);
        count = std::min<unsigned>(static_cast<unsigned>(block.size()), 2047u);
        for (unsigned i = 0; i < count; ++i)
            block[i] = static_cast<std::uint8_t>(offset++);
        return 0u;
    };
    assert(fsu101::read_memory(0x10000000, pixels, select, read) == 0);
    assert(selections == 1 && offset == pixels.size());
    for (unsigned i = 0; i < pixels.size(); ++i)
        assert(pixels[i] == static_cast<std::uint8_t>(i));
    auto ok = [](auto, auto&) { return 0u; };
    assert(fsu101::read_memory(0x10000000, pixels, ok, [](auto, auto&) { return 0u; }) == 13);
    assert(fsu101::read_memory(0x10000000, pixels, ok, [](auto b, auto& n) { n = b.size()+1; return 0u; }) == 13);
    assert(fsu101::read_memory(0x10000000, pixels, ok, [](auto, auto&) { return 121u; }) == 121);
    assert(fsu101::read_memory(0x10000000, pixels, [](auto, auto&) { return 5u; }, read) == 5);
    assert(fsu101::read_memory(0x10000000, {}, select, read) == 0 && selections == 1);
    std::array<std::uint8_t,6> rows{0,17,42,11,89,7};
    assert(!fsu101::orient_gray_rows(rows, 4) && !fsu101::orient_gray_rows(rows, 0));
    assert(fsu101::orient_gray_rows(rows, 3));
    assert((rows == std::array<std::uint8_t,6>{42,17,0,7,89,11}));
}
