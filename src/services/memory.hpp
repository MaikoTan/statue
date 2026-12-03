#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace statue::services {

struct MemoryItem {
    std::string id;
    std::int64_t timestamp = 0;
    int width = 0;
    int height = 0;
    std::size_t bytes = 0;
    std::string file_path;
};

// 会话记忆栈 + 轻量磁盘缓存（~/.cache/statue/）
class MemoryStack {
public:
    explicit MemoryStack(std::filesystem::path cache_dir = default_cache_dir(),
                         std::size_t max_session_items = 30,
                         std::size_t max_disk_bytes = 256ULL * 1024 * 1024);

    static std::filesystem::path default_cache_dir();

    // 记录一张新截图（同时保留会话内最近记录并写入轻量磁盘缓存）
    MemoryItem push(const std::vector<std::uint8_t>& png_bytes, int width, int height);

    [[nodiscard]] const std::vector<MemoryItem>& items() const noexcept { return items_; }

    // 读取历史记录的 PNG 字节（优先命中会话内内存，否则从磁盘读取）
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> load_png(const std::string& id) const;

    void clear();

private:
    void load_index();
    void save_index() const;
    void enforce_disk_budget();

    std::filesystem::path cache_dir_;
    std::filesystem::path images_dir_;
    std::filesystem::path index_path_;
    std::size_t max_session_items_;
    std::size_t max_disk_bytes_;

    std::vector<MemoryItem> items_;
    // 会话内热缓存（最近若干张直接驻留内存）
    struct CachedPng {
        std::string id;
        std::vector<std::uint8_t> png;
    };
    std::vector<CachedPng> session_cache_;
};

}  // namespace statue::services
