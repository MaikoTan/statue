#pragma once

#include "model/commands.hpp"
#include "overlay/annotation_toolbar.hpp"
#include "overlay/element_gizmo.hpp"

#include <cairomm/surface.h>
#include <giomm/menu.h>
#include <giomm/simpleactiongroup.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/entry.h>
#include <gtkmm/overlay.h>
#include <gtkmm/popover.h>
#include <gtkmm/window.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace statue::overlay {

class PinManager;

// 置顶贴图窗口（每个贴图对应一个独立 layer-shell OVERLAY surface，支持原地标注工具栏）
class PinWindow : public Gtk::Window {
public:
    PinWindow(std::uint64_t id,
              std::vector<std::uint8_t> png_bytes,
              Cairo::RefPtr<Cairo::ImageSurface> surface,
              double base_scale,
              int init_x,
              int init_y,
              PinManager* manager);
    ~PinWindow() override;

    [[nodiscard]] std::uint64_t id() const noexcept { return id_; }
    [[nodiscard]] std::size_t decoded_bytes() const noexcept;
    [[nodiscard]] std::chrono::steady_clock::time_point last_used() const noexcept {
        return last_used_;
    }

    // 释放解码后的 Cairo surface 以节省内存（保留压缩 PNG 字节以便按需恢复）
    void evict_decoded_surface();
    void replace_surface(Cairo::RefPtr<Cairo::ImageSurface> surface,
                         std::vector<std::uint8_t> png_bytes = {});
    void set_passthrough(bool enabled);
    [[nodiscard]] bool passthrough() const noexcept { return passthrough_; }
    void set_annotating(bool enabled);
    [[nodiscard]] bool annotating() const noexcept { return annotating_; }
    // 高亮（Ctrl+A 选中所有可见贴图时使用）
    void set_highlighted(bool highlighted);
    [[nodiscard]] bool highlighted() const noexcept { return highlighted_; }
    // 相对移动贴图位置（供方向键微调与多选整体移动使用）
    void move_by(int dx, int dy);

private:
    Cairo::RefPtr<Cairo::ImageSurface> ensure_surface();
    Cairo::RefPtr<Cairo::ImageSurface> export_annotated_surface();
    void bake_annotations_and_close_toolbar();
    // 图像变换：1=顺时针旋转90°, 2=逆时针旋转90°, 3=水平翻转, 4=垂直翻转, 5=灰度, 6=反色
    void transform_image(int op);
    void replace_from_clipboard();
    void setup_context_menu();
    void save_to_file_dialog(Cairo::RefPtr<Cairo::ImageSurface> custom_surface = {});
    void on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height);
    void update_size();
    void update_undo_redo_state();
    void start_text_input(double widget_x, double widget_y);
    void commit_text_input();
    void cancel_text_input();

    std::uint64_t id_;
    std::vector<std::uint8_t> png_bytes_;
    Cairo::RefPtr<Cairo::ImageSurface> surface_;
    double base_scale_ = 1.0;
    int img_width_ = 0;
    int img_height_ = 0;

    int pos_x_ = 80;
    int pos_y_ = 80;
    double pos_x_d_ = 80.0;
    double pos_y_d_ = 80.0;
    double mouse_x_ = 0.0;
    double mouse_y_ = 0.0;
    bool has_mouse_ = false;
    double zoom_ = 1.0;
    double opacity_ = 1.0;
    bool passthrough_ = false;
    bool annotating_ = false;
    bool drawing_ = false;
    bool eyedropper_active_ = false;
    bool highlighted_ = false;
    std::chrono::steady_clock::time_point last_used_;

    PinManager* manager_ = nullptr;
    Gtk::Box root_box_{Gtk::Orientation::VERTICAL, 6};
    Gtk::Overlay canvas_overlay_;
    Gtk::DrawingArea area_;
    AnnotationToolbar* toolbar_ = nullptr;
    Gtk::Entry* active_text_entry_ = nullptr;
    double text_entry_x_ = 0.0;
    double text_entry_y_ = 0.0;
    model::Point2D text_anchor_{};

    std::vector<model::DrawCommand> commands_;
    std::size_t cmd_cursor_ = 0;
    std::optional<model::DrawCommand> preview_cmd_;
    ElementGizmo gizmo_;

    Gtk::Popover context_menu_;
    Glib::RefPtr<Gio::SimpleActionGroup> action_group_;
};

// 贴图管理器：维护所有活跃贴图，并执行 128 MiB 解码缓存 LRU 淘汰
class PinManager {
public:
    struct Callbacks {
        std::function<void(Cairo::RefPtr<Cairo::ImageSurface>)> on_ocr;
    };

    explicit PinManager(std::size_t max_decoded_bytes = 128ULL * 1024 * 1024);

    void set_callbacks(Callbacks callbacks) { callbacks_ = std::move(callbacks); }
    [[nodiscard]] const Callbacks& callbacks() const noexcept { return callbacks_; }

    PinWindow* create_pin(Cairo::RefPtr<Cairo::ImageSurface> surface,
                          std::vector<std::uint8_t> png_bytes,
                          double scale,
                          int x = 100,
                          int y = 100);

    void remove_pin(std::uint64_t id);
    void toggle_visibility();
    void toggle_passthrough();
    void close_all();
    void enforce_lru(std::uint64_t keep_id = 0);

    // 多选：高亮所有可见贴图（Ctrl+A），整体移动（方向键），关闭高亮贴图（Delete）
    void set_all_highlighted(bool highlighted);
    void move_highlighted(int dx, int dy);
    void close_highlighted();
    [[nodiscard]] bool any_highlighted() const noexcept;

    [[nodiscard]] std::size_t active_count() const noexcept { return pins_.size(); }
    [[nodiscard]] std::size_t total_decoded_bytes() const noexcept;

private:
    std::size_t max_decoded_bytes_;
    std::uint64_t next_id_ = 1;
    bool visible_ = true;
    Callbacks callbacks_;
    std::vector<std::unique_ptr<PinWindow>> pins_;
};

}  // namespace statue::overlay
