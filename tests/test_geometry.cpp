#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "model/geometry.hpp"

#include <cmath>

using namespace statue::model;

namespace {

bool near(double a, double b, double eps = 1e-6) {
    return std::fabs(a - b) < eps;
}

}  // namespace

TEST_CASE("command_bbox covers shape geometry", "[model][geometry]") {
    DrawCommand rect;
    rect.type = ToolType::Rect;
    rect.start = {10, 20};
    rect.end = {50, 60};
    const RectF b = command_bbox(rect);
    REQUIRE(near(b.x, 10.0));
    REQUIRE(near(b.y, 20.0));
    REQUIRE(near(b.w, 40.0));
    REQUIRE(near(b.h, 40.0));

    // 逆向拖拽也应得到同样的包围盒
    rect.start = {50, 60};
    rect.end = {10, 20};
    const RectF b2 = command_bbox(rect);
    REQUIRE(near(b2.x, 10.0));
    REQUIRE(near(b2.y, 20.0));
}

TEST_CASE("command_bbox inflates for freehand line width", "[model][geometry]") {
    DrawCommand pen;
    pen.type = ToolType::Freehand;
    pen.line_width = 6.0;
    pen.points = {{0, 0}, {10, 10}, {20, 4}};
    const RectF b = command_bbox(pen);
    REQUIRE(near(b.x, -3.0));
    REQUIRE(near(b.y, -3.0));
    REQUIRE(near(b.w, 26.0));
    REQUIRE(near(b.h, 16.0));
}

TEST_CASE("command_bbox for text estimates width above baseline", "[model][geometry]") {
    DrawCommand text;
    text.type = ToolType::Text;
    text.start = {5, 100};  // 基线位置
    text.text = "hi";
    text.font_size = 20.0;
    const RectF b = command_bbox(text);
    REQUIRE(near(b.y, 80.0));
    REQUIRE(b.h > 0.0);
    REQUIRE(b.w > 0.0);
    // 纯 ASCII 宽度应明显小于两倍字号
    REQUIRE(b.w < 40.0);
}

TEST_CASE("rotation transforms world/local coordinates consistently", "[model][geometry]") {
    DrawCommand cmd;
    cmd.type = ToolType::Rect;
    cmd.start = {0, 0};
    cmd.end = {100, 50};
    cmd.rotation = M_PI / 2.0;  // 90 度

    const Point2D center{50.0, 25.0};
    // 中心点旋转后不变
    const Point2D c_world = local_to_world(cmd, center);
    REQUIRE(near(c_world.x, center.x));
    REQUIRE(near(c_world.y, center.y));

    // 左上角应绕中心旋转 90 度：(0,0) 关于 (50,25) 旋转后落在 (75,-25)
    const Point2D tl = local_to_world(cmd, {0.0, 0.0});
    REQUIRE(near(tl.x, 75.0));
    REQUIRE(near(tl.y, -25.0));

    // 逆变换应回到原点
    const Point2D back = world_to_local(cmd, tl);
    REQUIRE(near(back.x, 0.0));
    REQUIRE(near(back.y, 0.0));

    // 旋转后的世界包围盒：宽高互换（100x50 -> 50x100 的 AABB）
    const RectF wb = transformed_bounds(cmd);
    REQUIRE(near(wb.w, 50.0));
    REQUIRE(near(wb.h, 100.0));
}

TEST_CASE("command_hit_test works for rect and line", "[model][geometry]") {
    DrawCommand rect;
    rect.type = ToolType::Rect;
    rect.start = {0, 0};
    rect.end = {100, 100};
    REQUIRE(command_hit_test(rect, {50, 50}, 2.0));
    REQUIRE(command_hit_test(rect, {-1, 50}, 2.0));   // 容差内
    REQUIRE_FALSE(command_hit_test(rect, {-10, 50}, 2.0));

    DrawCommand line;
    line.type = ToolType::Line;
    line.line_width = 2.0;
    line.start = {0, 0};
    line.end = {100, 0};
    REQUIRE(command_hit_test(line, {50, 1}, 2.0));
    REQUIRE_FALSE(command_hit_test(line, {50, 20}, 2.0));

    // 旋转后的线段命中：绕 (50,0) 旋转 90 度后线段变为竖直 x=50, y∈[-50,50]
    line.rotation = M_PI / 2.0;
    REQUIRE(command_hit_test(line, {50, 20}, 2.0));
    REQUIRE_FALSE(command_hit_test(line, {70, 0}, 2.0));
}

TEST_CASE("command_hit_test ellipse inside and outside", "[model][geometry]") {
    DrawCommand ell;
    ell.type = ToolType::Ellipse;
    ell.start = {0, 0};
    ell.end = {100, 60};
    REQUIRE(command_hit_test(ell, {50, 30}, 1.0));
    REQUIRE_FALSE(command_hit_test(ell, {5, 5}, 1.0));
}
