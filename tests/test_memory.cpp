#include <catch2/catch_test_macros.hpp>

#include "services/memory.hpp"

#include <filesystem>
#include <vector>

TEST_CASE("MemoryStack persists items and enforces disk budget", "[memory]") {
    const auto dir = std::filesystem::temp_directory_path() / "statue_test_memory";
    std::filesystem::remove_all(dir);

    {
        statue::services::MemoryStack stack(dir, 5, 100);
        const std::vector<std::uint8_t> d1(60, 0x11);
        const std::vector<std::uint8_t> d2(60, 0x22);

        const auto i1 = stack.push(d1, 10, 10);
        const auto i2 = stack.push(d2, 20, 20);

        // 总磁盘预算 100 字节，推入两张 60 字节图片应淘汰最旧的 i1
        REQUIRE(stack.items().size() == 1);
        REQUIRE(stack.items().front().id == i2.id);
        REQUIRE_FALSE(stack.load_png(i1.id).has_value());
        REQUIRE(stack.load_png(i2.id) == d2);
    }

    // 重建实例应从 index.json 恢复
    {
        statue::services::MemoryStack reloaded(dir, 5, 100);
        REQUIRE(reloaded.items().size() == 1);
        REQUIRE(reloaded.items().front().width == 20);
    }

    std::filesystem::remove_all(dir);
}
