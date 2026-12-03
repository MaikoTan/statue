#include <catch2/catch_test_macros.hpp>

#include "util/coords.hpp"

using statue::util::RectI;

TEST_CASE("RectI::from_points normalizes reverse drag", "[coords]") {
    const auto r = RectI::from_points(300, 400, 100, 150);
    REQUIRE(r.x == 100);
    REQUIRE(r.y == 150);
    REQUIRE(r.width == 200);
    REQUIRE(r.height == 250);
    REQUIRE_FALSE(r.is_empty());
}

TEST_CASE("RectI::clamped bounds check", "[coords]") {
    const RectI r{-20, 10, 200, 300};
    const auto c = r.clamped(150, 250);
    REQUIRE(c.x == 0);
    REQUIRE(c.y == 10);
    REQUIRE(c.width == 150);
    REQUIRE(c.height == 240);
}

TEST_CASE("logical_rect_to_physical scales coordinates", "[coords]") {
    const RectI logical{10, 20, 100, 50};
    const auto phys = statue::util::logical_rect_to_physical(logical, 1.5);
    REQUIRE(phys.x == 15);
    REQUIRE(phys.y == 30);
    REQUIRE(phys.width == 150);
    REQUIRE(phys.height == 75);
}
