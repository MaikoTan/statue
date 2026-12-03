#include "overlay/selection.hpp"

#include "capture/backend.hpp"
#include "overlay/layer_surface.hpp"

#include <gdk/gdkkeysyms.h>
#include <gtkmm/eventcontrollermotion.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>

namespace statue::overlay {

SelectionWindow::SelectionWindow(Cairo::RefPtr<Cairo::ImageSurface> snapshot,
                                 double scale,
                                 ConfirmCallback on_confirm,
                                 CancelCallback on_cancel,
                                 std::vector<services::SnapTarget> window_targets)
    : snapshot_(std::move(snapshot))
    , scale_(scale > 0.0 ? scale : 1.0)
    , on_confirm_(std::move(on_confirm))
    , on_cancel_(std::move(on_cancel)) {
    snap_.set_window_targets(std::move(window_targets));
    set_decorated(false);
    set_name("statue-selection");

    LayerConfig cfg;
    cfg.ns = "statue-selection";
    cfg.keyboard_mode = KeyboardMode::Exclusive;
    configure_overlay_window(*this, cfg);

    area_.set_draw_func(sigc::mem_fun(*this, &SelectionWindow::on_draw));
    set_child(area_);

    // 鼠标拖拽选区
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_begin().connect([this](double x, double y) {
        dragging_ = true;
        drag_start_x_ = x;
        drag_start_y_ = y;
        selection_ = util::RectI{static_cast<int>(std::lround(x)),
                                 static_cast<int>(std::lround(y)),
                                 0,
                                 0};
        area_.queue_draw();
    });
    drag->signal_drag_update().connect([this](double offset_x, double offset_y) {
        if (!dragging_) {
            return;
        }
        int x1 = static_cast<int>(std::lround(drag_start_x_));
        int y1 = static_cast<int>(std::lround(drag_start_y_));
        int x2 = static_cast<int>(std::lround(drag_start_x_ + offset_x));
        int y2 = static_cast<int>(std::lround(drag_start_y_ + offset_y));
        if (!shift_held_) {
            const auto snapped = snap_.snap_point(x2, y2, 10);
            x2 = snapped.x;
            y2 = snapped.y;
            guide_x_ = snapped.guide_x;
            guide_y_ = snapped.guide_y;
        } else {
            guide_x_.reset();
            guide_y_.reset();
        }
        selection_ = util::RectI::from_points(x1, y1, x2, y2);
        cursor_x_ = drag_start_x_ + offset_x;
        cursor_y_ = drag_start_y_ + offset_y;
        area_.queue_draw();
    });
    drag->signal_drag_end().connect([this](double offset_x, double offset_y) {
        if (!dragging_) {
            return;
        }
        dragging_ = false;
        guide_x_.reset();
        guide_y_.reset();
        // 如果只是轻点（未拖动），且悬停命中自动吸附区块，则直接选中该区块
        if (std::hypot(offset_x, offset_y) < 4.0 && hover_snap_.has_value()) {
            selection_ = hover_snap_->rect;
            area_.queue_draw();
            return;
        }
        int x1 = static_cast<int>(std::lround(drag_start_x_));
        int y1 = static_cast<int>(std::lround(drag_start_y_));
        int x2 = static_cast<int>(std::lround(drag_start_x_ + offset_x));
        int y2 = static_cast<int>(std::lround(drag_start_y_ + offset_y));
        if (!shift_held_) {
            const auto snapped = snap_.snap_point(x2, y2, 10);
            x2 = snapped.x;
            y2 = snapped.y;
        }
        selection_ = util::RectI::from_points(x1, y1, x2, y2);
        area_.queue_draw();
    });
    area_.add_controller(drag);

    // 双击左键确认 / 右键取消
    auto click = Gtk::GestureClick::create();
    click->set_button(0);
    click->signal_released().connect([this, click_raw = click.get()](int n_press, double, double) {
        const guint btn = click_raw->get_current_button();
        if (btn == GDK_BUTTON_SECONDARY) {
            cancel_selection();
        } else if (btn == GDK_BUTTON_PRIMARY && n_press == 2 && !selection_.is_empty()) {
            confirm_selection();
        }
    });
    area_.add_controller(click);

    // 鼠标移动用于十字准星与自动吸附命中预览
    auto motion = Gtk::EventControllerMotion::create();
    motion->signal_motion().connect([this](double x, double y) {
        cursor_x_ = x;
        cursor_y_ = y;
        has_cursor_ = true;
        if (!dragging_ && selection_.is_empty() && !shift_held_) {
            hover_snap_ = snap_.hit_test(
                snapshot_, scale_, static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)));
        } else if (shift_held_) {
            hover_snap_.reset();
        }
        area_.queue_draw();
    });
    area_.add_controller(motion);

    // 键盘快捷键：Esc 取消，Enter/Ctrl+C 确认，Shift 临时禁用吸附
    auto key = Gtk::EventControllerKey::create();
    key->signal_key_pressed().connect(
        [this](guint keyval, guint, Gdk::ModifierType state) -> bool {
            if (keyval == GDK_KEY_Shift_L || keyval == GDK_KEY_Shift_R) {
                shift_held_ = true;
                hover_snap_.reset();
                area_.queue_draw();
                return false;
            }
            if (keyval == GDK_KEY_Escape) {
                cancel_selection();
                return true;
            }
            const bool ctrl = (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
            if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
                (ctrl && (keyval == GDK_KEY_c || keyval == GDK_KEY_C))) {
                if (!selection_.is_empty()) {
                    confirm_selection();
                    return true;
                }
            }
            return false;
        },
        false);
    key->signal_key_released().connect(
        [this](guint keyval, guint, Gdk::ModifierType) {
            if (keyval == GDK_KEY_Shift_L || keyval == GDK_KEY_Shift_R) {
                shift_held_ = false;
            }
        },
        false);
    add_controller(key);
}

void SelectionWindow::on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height) {
    if (!snapshot_) {
        return;
    }

    // 1. 绘制冻结底图（按 scale 缩放到逻辑坐标系）
    cr->save();
    cr->scale(1.0 / scale_, 1.0 / scale_);
    cr->set_source(snapshot_, 0.0, 0.0);
    cr->paint();
    cr->restore();

    // 2. 绘制选区外暗色遮罩
    cr->set_source_rgba(0.0, 0.0, 0.0, 0.42);
    if (selection_.is_empty()) {
        cr->rectangle(0, 0, width, height);
        cr->fill();

        // 悬停自动吸附预览框
        if (hover_snap_.has_value() && !hover_snap_->rect.is_empty()) {
            const auto h = hover_snap_->rect.clamped(width, height);
            cr->save();
            cr->set_source_rgba(1.0, 0.65, 0.15, 0.90);
            cr->set_line_width(2.0);
            cr->set_dash(std::vector<double>{6.0, 4.0}, 0.0);
            cr->rectangle(h.x + 1.0, h.y + 1.0, h.width - 2.0, h.height - 2.0);
            cr->stroke();
            cr->restore();
        }
    } else {
        const auto s = selection_.clamped(width, height);
        // 上、下、左、右四块遮罩，选区内保持原图亮度
        cr->rectangle(0, 0, width, s.y);
        cr->rectangle(0, s.y + s.height, width, height - (s.y + s.height));
        cr->rectangle(0, s.y, s.x, s.height);
        cr->rectangle(s.x + s.width, s.y, width - (s.x + s.width), s.height);
        cr->fill();

        // 3. 选区边框
        cr->set_source_rgba(0.18, 0.72, 1.0, 0.95);
        cr->set_line_width(2.0);
        cr->rectangle(s.x + 0.5, s.y + 0.5, s.width - 1.0, s.height - 1.0);
        cr->stroke();

        // 8 个控制点
        const double pts[8][2] = {
            {static_cast<double>(s.x), static_cast<double>(s.y)},
            {s.x + s.width * 0.5, static_cast<double>(s.y)},
            {static_cast<double>(s.x + s.width), static_cast<double>(s.y)},
            {static_cast<double>(s.x), s.y + s.height * 0.5},
            {static_cast<double>(s.x + s.width), s.y + s.height * 0.5},
            {static_cast<double>(s.x), static_cast<double>(s.y + s.height)},
            {s.x + s.width * 0.5, static_cast<double>(s.y + s.height)},
            {static_cast<double>(s.x + s.width), static_cast<double>(s.y + s.height)},
        };
        for (const auto& p : pts) {
            cr->rectangle(p[0] - 3.5, p[1] - 3.5, 7.0, 7.0);
            cr->set_source_rgba(1.0, 1.0, 1.0, 1.0);
            cr->fill_preserve();
            cr->set_source_rgba(0.18, 0.72, 1.0, 1.0);
            cr->set_line_width(1.2);
            cr->stroke();
        }

        // 4. 尺寸 HUD 标签（显示物理像素宽高）
        const auto phys = util::logical_rect_to_physical(s, scale_);
        char label[64];
        std::snprintf(label, sizeof(label), "%d x %d  (Enter/DoubleClick)", phys.width, phys.height);

        const double hud_x = static_cast<double>(s.x);
        const double hud_y = (s.y >= 28) ? (s.y - 26.0) : (s.y + 6.0);
        cr->select_font_face("Sans", Cairo::ToyFontFace::Slant::NORMAL, Cairo::ToyFontFace::Weight::BOLD);
        cr->set_font_size(12.0);
        Cairo::TextExtents ext;
        cr->get_text_extents(label, ext);

        cr->set_source_rgba(0.08, 0.10, 0.14, 0.85);
        cr->rectangle(hud_x, hud_y, ext.width + 14.0, 22.0);
        cr->fill();

        cr->set_source_rgba(0.95, 0.97, 1.0, 1.0);
        cr->move_to(hud_x + 7.0, hud_y + 15.0);
        cr->show_text(label);
    }

    // 5. 未拖拽时绘制轻量十字准星，拖拽吸附时绘制磁力辅助线
    if (guide_x_.has_value()) {
        cr->set_source_rgba(1.0, 0.65, 0.15, 0.85);
        cr->set_line_width(1.2);
        cr->move_to(*guide_x_, 0);
        cr->line_to(*guide_x_, height);
        cr->stroke();
    }
    if (guide_y_.has_value()) {
        cr->set_source_rgba(1.0, 0.65, 0.15, 0.85);
        cr->set_line_width(1.2);
        cr->move_to(0, *guide_y_);
        cr->line_to(width, *guide_y_);
        cr->stroke();
    }
    if (has_cursor_ && (dragging_ || selection_.is_empty())) {
        cr->set_source_rgba(0.18, 0.72, 1.0, 0.45);
        cr->set_line_width(1.0);
        cr->move_to(cursor_x_, 0);
        cr->line_to(cursor_x_, height);
        cr->move_to(0, cursor_y_);
        cr->line_to(width, cursor_y_);
        cr->stroke();
    }
}

void SelectionWindow::confirm_selection() {
    if (!snapshot_ || selection_.is_empty()) {
        return;
    }
    const auto phys = util::logical_rect_to_physical(selection_, scale_);
    auto cropped = capture::crop_surface(snapshot_, phys);
    // 先释放整屏快照再回调，降低峰值内存
    snapshot_.reset();
    close();
    if (cropped && on_confirm_) {
        on_confirm_(std::move(cropped), phys);
    }
}

void SelectionWindow::cancel_selection() {
    snapshot_.reset();
    close();
    if (on_cancel_) {
        on_cancel_();
    }
}

}  // namespace statue::overlay
