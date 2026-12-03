#pragma once

#include <cairomm/surface.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/window.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace statue::overlay {

class PinManager;

// 置顶贴图窗口（每个贴图对应一个独立 layer-shell OVERLAY surface）
class PinWindow : public Gtk::Window {
public:
    PinWindow(std::uint64_t id,
              std::vector<std::uint8_t> png_bytes,
              Cairo::RefPtr<Cairo::ImageSurface> surface,
              double base_scale,
              int init_x,
              int init_y,
              PinManager* manager);

    [[nodiscard]] std::uint64_t id() const noexcept { return id_; }
    [[nodiscard]] std::size_t decoded_bytes() const noexcept;
    [[nodiscard]] std::chrono::steady_clock::time_point last_used() const noexcept {
        return last_used_;
    }

    // 释放解码后的 Cairo surface 以节省内存（保留压缩 PNG 字节以便按需恢复）
    void evict_decoded_surface();
    void set_passthrough(bool enabled);
    [[nodiscard]] bool passthrough() const noexcept { return passthrough_; }

private:
    Cairo::RefPtr<Cairo::ImageSurface> ensure_surface();
    void on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height);
    void update_size();

    std::uint64_t id_;
    std::vector<std::uint8_t> png_bytes_;
    Cairo::RefPtr<Cairo::ImageSurface> surface_;
    double base_scale_ = 1.0;
    int img_width_ = 0;
    int img_height_ = 0;

    int pos_x_ = 80;
    int pos_y_ = 80;
    int drag_origin_x_ = 0;
    int drag_origin_y_ = 0;
    double zoom_ = 1.0;
    double opacity_ = 1.0;
    bool passthrough_ = false;
    std::chrono::steady_clock::time_point last_used_;

    PinManager* manager_ = nullptr;
    Gtk::DrawingArea area_;
};

// 贴图管理器：维护所有活跃贴图，并执行 128 MiB 解码缓存 LRU 淘汰
class PinManager {
public:
    explicit PinManager(std::size_t max_decoded_bytes = 128ULL * 1024 * 1024);

    PinWindow* create_pin(Cairo::RefPtr<Cairo::ImageSurface> surface,
                          std::vector<std::uint8_t> png_bytes,
                          double scale,
                          int x = 100,
                          int y = 100);

    void remove_pin(std::uint64_t id);
    void toggle_visibility();
    void close_all();
    void enforce_lru(std::uint64_t keep_id = 0);

    [[nodiscard]] std::size_t active_count() const noexcept { return pins_.size(); }
    [[nodiscard]] std::size_t total_decoded_bytes() const noexcept;

private:
    std::size_t max_decoded_bytes_;
    std::uint64_t next_id_ = 1;
    bool visible_ = true;
    std::vector<std::unique_ptr<PinWindow>> pins_;
};

}  // namespace statue::overlay
