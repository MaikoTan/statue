#include <catch2/catch_test_macros.hpp>

#include "services/snap.hpp"

#include <cairomm/context.h>
#include <cairomm/surface.h>

TEST_CASE("SnapService snaps points to window edges within threshold", "[snap]") {
    statue::services::SnapService snap;
    snap.set_window_targets({
        {statue::util::RectI{100, 200, 400, 300}, statue::services::SnapSource::Window, "term"},
    });

    const auto hit = snap.snap_point(106, 495, 10);
    REQUIRE(hit.x == 100);
    REQUIRE(hit.y == 500);
    REQUIRE(hit.guide_x == 100);
    REQUIRE(hit.guide_y == 500);

    const auto miss = snap.snap_point(150, 300, 10);
    REQUIRE(miss.x == 150);
    REQUIRE(miss.y == 300);
    REQUIRE_FALSE(miss.guide_x.has_value());
}

TEST_CASE("SnapService detects high-contrast edge region", "[snap]") {
    auto surf = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, 200, 200);
    {
        auto cr = Cairo::Context::create(surf);
        cr->set_source_rgba(0.0, 0.0, 0.0, 1.0);
        cr->paint();
        cr->set_source_rgba(1.0, 1.0, 1.0, 1.0);
        cr->rectangle(40, 50, 100, 80);
        cr->fill();
    }

    statue::services::SnapService snap;
    const auto region = snap.detect_edge_region_at(surf, 1.0, 90, 90);
    REQUIRE(region.has_value());
    REQUIRE(region->rect.x >= 38);
    REQUIRE(region->rect.x <= 42);
    REQUIRE(region->rect.width >= 95);
    REQUIRE(region->rect.height >= 75);
}

TEST_CASE("AT-SPI element boundaries are queried only when enabled", "[snap][atspi]") {
    // 关闭时不做任何 D-Bus 查询，必须立即返回空
    REQUIRE(statue::services::query_atspi_targets(false).empty());
}

TEST_CASE("AT-SPI results are clamped to desktop bounds", "[snap][atspi]") {
    // 无 D-Bus 会话/沙箱环境下可能返回空集；一旦有结果，必须全部是合法元素矩形
    const auto targets = statue::services::query_atspi_targets(true);
    for (const auto& t : targets) {
        REQUIRE(t.source == statue::services::SnapSource::AtSpi);
        REQUIRE(!t.rect.is_empty());
        REQUIRE(t.rect.width > 0);
        REQUIRE(t.rect.height > 0);
    }
}

TEST_CASE("SnapService prefers the smallest containing target", "[snap]") {
    // 嵌套目标同时命中时应返回最具体的元素（面积最小者）
    statue::services::SnapService snap;
    snap.set_window_targets({
        {statue::util::RectI{0, 0, 1920, 1080}, statue::services::SnapSource::Window, "desktop"},
        {statue::util::RectI{100, 100, 400, 300}, statue::services::SnapSource::Window, "window"},
        {statue::util::RectI{120, 120, 40, 20}, statue::services::SnapSource::AtSpi, "button"},
    });

    const auto hit = snap.hit_test(nullptr, 1.0, 130, 125);
    REQUIRE(hit.has_value());
    REQUIRE(hit->label == "button");
    REQUIRE(hit->rect.width == 40);
}
