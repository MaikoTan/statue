#include <catch2/catch_test_macros.hpp>

#include "util/pixel_format.hpp"

#include <cstdint>
#include <vector>

TEST_CASE("RGBX8888 converts to Cairo ARGB32 (BGRA)", "[pixel_format]") {
    // 1x1 像素: R=0x11, G=0x22, B=0x33, X=0x00
    const std::vector<std::uint8_t> src{0x11, 0x22, 0x33, 0x00};
    const auto dst = statue::util::convert_to_cairo_argb32(
        src.data(), 1, 1, 4, static_cast<std::uint32_t>(statue::util::QtImageFormat::RGBX8888));

    REQUIRE(dst.size() == 4);
    REQUIRE(dst[0] == 0x33);  // B
    REQUIRE(dst[1] == 0x22);  // G
    REQUIRE(dst[2] == 0x11);  // R
    REQUIRE(dst[3] == 0xFF);  // A
}

TEST_CASE("RGBA8888 premultiplies alpha and swaps channels", "[pixel_format]") {
    // R=200, G=100, B=50, A=128 (~0.5)
    const std::vector<std::uint8_t> src{200, 100, 50, 128};
    const auto dst = statue::util::convert_to_cairo_argb32(
        src.data(), 1, 1, 4, static_cast<std::uint32_t>(statue::util::QtImageFormat::RGBA8888));

    REQUIRE(dst.size() == 4);
    REQUIRE(dst[0] == statue::util::premultiply_channel(50, 128));
    REQUIRE(dst[1] == statue::util::premultiply_channel(100, 128));
    REQUIRE(dst[2] == statue::util::premultiply_channel(200, 128));
    REQUIRE(dst[3] == 128);
}

TEST_CASE("ARGB32_Premultiplied copies rows respecting stride", "[pixel_format]") {
    // 1x2，每行带 4 字节 padding (stride=8)
    const std::vector<std::uint8_t> src{
        0x10, 0x20, 0x30, 0xFF, 0xAA, 0xAA, 0xAA, 0xAA,
        0x40, 0x50, 0x60, 0xFF, 0xBB, 0xBB, 0xBB, 0xBB,
    };
    const auto dst = statue::util::convert_to_cairo_argb32(
        src.data(),
        1,
        2,
        8,
        static_cast<std::uint32_t>(statue::util::QtImageFormat::ARGB32_Premultiplied));

    REQUIRE(dst == std::vector<std::uint8_t>{0x10, 0x20, 0x30, 0xFF, 0x40, 0x50, 0x60, 0xFF});
}
