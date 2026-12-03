#include <catch2/catch_test_macros.hpp>

#include "model/document.hpp"

#include <cairomm/context.h>
#include <cairomm/surface.h>

#include <cstdint>

TEST_CASE("ScreenshotDocument undo/redo and branch truncation", "[model]") {
    auto base = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, 32, 32);
    statue::model::ScreenshotDocument doc(base);

    REQUIRE_FALSE(doc.can_undo());
    REQUIRE_FALSE(doc.can_redo());

    statue::model::DrawCommand c1;
    c1.type = statue::model::ToolType::Rect;
    c1.start = {2, 2};
    c1.end = {20, 20};
    doc.push_command(c1);

    statue::model::DrawCommand c2;
    c2.type = statue::model::ToolType::Arrow;
    c2.start = {4, 4};
    c2.end = {24, 24};
    doc.push_command(c2);

    REQUIRE(doc.command_count() == 2);
    REQUIRE(doc.can_undo());

    REQUIRE(doc.undo());
    REQUIRE(doc.command_count() == 1);
    REQUIRE(doc.can_redo());

    // 撤销后推入新命令应截断 redo 分支
    statue::model::DrawCommand c3;
    c3.type = statue::model::ToolType::Line;
    doc.push_command(c3);
    REQUIRE(doc.command_count() == 2);
    REQUIRE_FALSE(doc.can_redo());
}

TEST_CASE("Mosaic export modifies pixels without mutating original surface", "[model]") {
    auto base = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, 16, 16);
    {
        auto cr = Cairo::Context::create(base);
        // 左半边纯红，右半边纯蓝
        cr->set_source_rgba(1.0, 0.0, 0.0, 1.0);
        cr->rectangle(0, 0, 8, 16);
        cr->fill();
        cr->set_source_rgba(0.0, 0.0, 1.0, 1.0);
        cr->rectangle(8, 0, 8, 16);
        cr->fill();
    }

    statue::model::ScreenshotDocument doc(base);
    statue::model::DrawCommand mosaic;
    mosaic.type = statue::model::ToolType::Mosaic;
    mosaic.start = {0, 0};
    mosaic.end = {16, 16};
    mosaic.mosaic_block_size = 16;
    doc.push_command(mosaic);

    auto exported = doc.export_surface();
    REQUIRE(exported);

    // 原图左像素仍为纯红 (BGRA: 0, 0, 255, 255)
    const std::uint8_t* orig_px = base->get_data();
    REQUIRE(orig_px[2] == 255);
    REQUIRE(orig_px[0] == 0);

    // 导出图马赛克混合后红蓝通道均应大于 100
    const std::uint8_t* exp_px = exported->get_data();
    REQUIRE(exp_px[0] > 100);
    REQUIRE(exp_px[2] > 100);
}
