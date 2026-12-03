#pragma once

#include "services/snap.hpp"
#include "util/coords.hpp"

#include <cairomm/surface.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/window.h>

#include <functional>
#include <optional>

namespace statue::overlay {

// 冻结快照上的自由框选 overlay 窗口
class SelectionWindow : public Gtk::Window {
public:
    using ConfirmCallback =
        std::function<void(Cairo::RefPtr<Cairo::ImageSurface> cropped, util::RectI phys_rect)>;
    using CancelCallback = std::function<void()>;

    SelectionWindow(Cairo::RefPtr<Cairo::ImageSurface> snapshot,
                    double scale,
                    ConfirmCallback on_confirm,
                    CancelCallback on_cancel = nullptr,
                    std::vector<services::SnapTarget> window_targets = {});

private:
    void on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height);
    void confirm_selection();
    void cancel_selection();

    Cairo::RefPtr<Cairo::ImageSurface> snapshot_;
    double scale_ = 1.0;
    ConfirmCallback on_confirm_;
    CancelCallback on_cancel_;

    Gtk::DrawingArea area_;

    // 逻辑坐标下的选区状态
    bool dragging_ = false;
    double drag_start_x_ = 0.0;
    double drag_start_y_ = 0.0;
    double cursor_x_ = 0.0;
    double cursor_y_ = 0.0;
    bool has_cursor_ = false;
    bool shift_held_ = false;
    util::RectI selection_;

    services::SnapService snap_;
    std::optional<services::SnapTarget> hover_snap_;
    std::optional<int> guide_x_;
    std::optional<int> guide_y_;
};

}  // namespace statue::overlay
