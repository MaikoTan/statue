#include <catch2/catch_test_macros.hpp>

#include "capture/backend.hpp"
#include "services/clipboard.hpp"
#include "util/pixel_format.hpp"

#include <cairomm/context.h>

#include <cstdint>
#include <vector>

TEST_CASE("RGBX8888 converts to Cairo ARGB32 (BGRA)", "[pixel_format]") {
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

TEST_CASE("crop_surface and PNG memory roundtrip preserve dimensions", "[capture][clipboard]") {
    auto surf = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, 16, 12);
    auto cr = Cairo::Context::create(surf);
    cr->set_source_rgba(0.2, 0.6, 0.9, 1.0);
    cr->paint();

    auto cropped = statue::capture::crop_surface(surf, statue::util::RectI{2, 3, 8, 6});
    REQUIRE(cropped);
    REQUIRE(cropped->get_width() == 8);
    REQUIRE(cropped->get_height() == 6);

    const auto png = statue::services::encode_surface_to_png(cropped);
    REQUIRE(png.size() > 8);

    auto decoded = statue::services::decode_png_to_surface(png);
    REQUIRE(decoded);
    REQUIRE(decoded->get_width() == 8);
    REQUIRE(decoded->get_height() == 6);
}
