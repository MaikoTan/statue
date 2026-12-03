#include "services/memory.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace statue::services {

MemoryStack::MemoryStack(std::filesystem::path cache_dir,
                         std::size_t max_session_items,
                         std::size_t max_disk_bytes)
    : cache_dir_(std::move(cache_dir))
    , images_dir_(cache_dir_ / "images")
    , index_path_(cache_dir_ / "index.json")
    , max_session_items_(max_session_items)
    , max_disk_bytes_(max_disk_bytes) {
    std::error_code ec;
    std::filesystem::create_directories(images_dir_, ec);
    load_index();
}

std::filesystem::path MemoryStack::default_cache_dir() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) {
        return std::filesystem::path(xdg) / "statue";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".cache" / "statue";
    }
    return std::filesystem::temp_directory_path() / "statue-cache";
}

MemoryItem MemoryStack::push(const std::vector<std::uint8_t>& png_bytes, int width, int height) {
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

    std::ostringstream id_ss;
    id_ss << ms << "_" << items_.size();

    MemoryItem item;
    item.id = id_ss.str();
    item.timestamp = ms;
    item.width = width;
    item.height = height;
    item.bytes = png_bytes.size();

    const auto img_file = images_dir_ / (item.id + ".png");
    item.file_path = img_file.string();

    {
        std::ofstream ofs(img_file, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(png_bytes.data()),
                  static_cast<std::streamsize>(png_bytes.size()));
    }

    items_.insert(items_.begin(), item);
    session_cache_.insert(session_cache_.begin(), CachedPng{item.id, png_bytes});
    if (session_cache_.size() > max_session_items_) {
        session_cache_.resize(max_session_items_);
    }

    enforce_disk_budget();
    save_index();
    return item;
}

std::optional<std::vector<std::uint8_t>> MemoryStack::load_png(const std::string& id) const {
    for (const auto& c : session_cache_) {
        if (c.id == id) {
            return c.png;
        }
    }

    for (const auto& item : items_) {
        if (item.id == id && std::filesystem::exists(item.file_path)) {
            std::ifstream ifs(item.file_path, std::ios::binary | std::ios::ate);
            if (!ifs) {
                return std::nullopt;
            }
            const auto sz = ifs.tellg();
            ifs.seekg(0);
            std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
            ifs.read(reinterpret_cast<char*>(buf.data()), sz);
            return buf;
        }
    }
    return std::nullopt;
}

void MemoryStack::clear() {
    items_.clear();
    session_cache_.clear();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(images_dir_, ec)) {
        std::filesystem::remove(entry.path(), ec);
    }
    save_index();
}

void MemoryStack::load_index() {
    items_.clear();
    if (!std::filesystem::exists(index_path_)) {
        return;
    }
    try {
        std::ifstream ifs(index_path_);
        nlohmann::json j;
        ifs >> j;
        if (!j.is_array()) {
            return;
        }
        for (const auto& el : j) {
            MemoryItem item;
            item.id = el.value("id", "");
            item.timestamp = el.value("timestamp", 0LL);
            item.width = el.value("width", 0);
            item.height = el.value("height", 0);
            item.bytes = el.value("bytes", 0ULL);
            item.file_path = el.value("file_path", "");
            if (!item.id.empty() && std::filesystem::exists(item.file_path)) {
                items_.push_back(std::move(item));
            }
        }
    } catch (...) {
        items_.clear();
    }
}

void MemoryStack::save_index() const {
    nlohmann::json j = nlohmann::json::array();
    for (const auto& item : items_) {
        j.push_back({
            {"id", item.id},
            {"timestamp", item.timestamp},
            {"width", item.width},
            {"height", item.height},
            {"bytes", item.bytes},
            {"file_path", item.file_path},
        });
    }
    std::ofstream ofs(index_path_);
    ofs << j.dump(2);
}

void MemoryStack::enforce_disk_budget() {
    std::size_t total = 0;
    for (const auto& it : items_) {
        total += it.bytes;
    }
    std::error_code ec;
    while (total > max_disk_bytes_ && !items_.empty()) {
        const auto oldest_id = items_.back().id;
        const auto oldest_bytes = items_.back().bytes;
        const auto oldest_path = items_.back().file_path;
        total -= std::min(total, oldest_bytes);
        std::filesystem::remove(oldest_path, ec);
        items_.pop_back();
        std::erase_if(session_cache_,
                      [&oldest_id](const CachedPng& c) { return c.id == oldest_id; });
    }
}

}  // namespace statue::services
