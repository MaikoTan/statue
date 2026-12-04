#include "overlay/selection.hpp"

#include "capture/backend.hpp"
#include "overlay/layer_surface.hpp"
#include "services/clipboard.hpp"
#include "util/i18n.hpp"

#include <gdk/gdkkeysyms.h>
#include <glibmm/main.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollermotion.h>
#include <gtkmm/eventcontrollerscroll.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>

#include <cairomm/pattern.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace statue::overlay {

namespace {

// 点在矩形外部时，只比较到各边的外部距离，取最小者作为推定的调整目标边
// 返回边索引：0=上, 1=右, 2=下, 3=左
[[nodiscard]] int nearest_edge_outside(const util::RectI& r, double px, double py) noexcept {
    const int left = r.x;
    const int top = r.y;
    const int right = r.x + r.width;
    const int bottom = r.y + r.height;
    struct Candidate {
        int dist;
        int edge;
    };
    // dist 使用到该边所在直线的垂直/水平外部距离
    std::array<Candidate, 4> candidates{{
        {static_cast<int>(std::llround(std::abs(py - top))), 0},    // 上
        {static_cast<int>(std::llround(std::abs(px - right))), 1},  // 右
        {static_cast<int>(std::llround(std::abs(py - bottom))), 2}, // 下
        {static_cast<int>(std::llround(std::abs(px - left))), 3},   // 左
    }};
    const Candidate* best = &candidates[0];
    for (const auto& c : candidates) {
        if (c.dist < best->dist) {
            best = &c;
        }
    }
    return best->edge;
}

}  // namespace

SelectionWindow::SelectionWindow(Cairo::RefPtr<Cairo::ImageSurface> snapshot,
                                 double scale,
                                 Callbacks callbacks,
                                 std::vector<services::SnapTarget> window_targets,
                                 std::optional<util::RectI> previous_region,
                                 Cairo::RefPtr<Cairo::ImageSurface> cursor_snapshot)
    : snapshot_(std::move(snapshot))
    , cursor_snapshot_(std::move(cursor_snapshot))
    , scale_(scale > 0.0 ? scale : 1.0)
    , callbacks_(std::move(callbacks))
    , previous_region_(std::move(previous_region)) {
    window_targets_backup_ = window_targets;
    snap_.set_window_targets(std::move(window_targets));
    // 首张快照作为会话历史的起点，` ,` / `.` 可在此基础上回退/前进
    snapshots_.push_back(snapshot_);
    snapshot_index_ = 0;
    set_decorated(false);
    set_name("statue-selection");

    LayerConfig cfg;
    cfg.ns = "statue-selection";
    cfg.keyboard_mode = KeyboardMode::Exclusive;
    configure_overlay_window(*this, cfg);

    ensure_toolbar_css(get_display());

    area_.set_draw_func(sigc::mem_fun(*this, &SelectionWindow::on_draw));
    root_overlay_.set_child(area_);

    AnnotationToolbar::Callbacks tcb;
    tcb.on_tool_changed = [this]() {
        commit_text_input();
        if (gizmo_.has_selection()) {
            gizmo_.clear_selection();
            area_.queue_draw();
        }
        update_toolbar_position();
    };
    tcb.on_element_mode_changed = [this]() {
        commit_text_input();
        preview_cmd_.reset();
        if (!toolbar_->element_mode() && gizmo_.has_selection()) {
            gizmo_.clear_selection();
        }
        area_.queue_draw();
    };
    tcb.on_undo = [this]() {
        if (gizmo_.undo_edit(commands_)) {
            area_.queue_draw();
            return;
        }
        if (cmd_cursor_ > 0) {
            --cmd_cursor_;
            gizmo_.drop_history_from(cmd_cursor_);
            update_undo_redo_state();
            area_.queue_draw();
        }
    };
    tcb.on_redo = [this]() {
        if (gizmo_.redo_edit(commands_)) {
            area_.queue_draw();
            return;
        }
        if (cmd_cursor_ < commands_.size()) {
            ++cmd_cursor_;
            update_undo_redo_state();
            area_.queue_draw();
        }
    };
    tcb.on_ocr = [this]() {
        commit_text_input();
        finish_with(callbacks_.on_ocr, true);
    };
    tcb.on_pin = [this]() {
        commit_text_input();
        finish_with(callbacks_.on_pin, true);
    };
    tcb.on_save = [this]() {
        commit_text_input();
        finish_with(callbacks_.on_save, true);
    };
    tcb.on_copy = [this]() {
        commit_text_input();
        finish_with(callbacks_.on_copy, true);
    };
    tcb.on_close = [this]() { cancel_selection(); };
    tcb.on_request_eyedropper = [this]() {
        eyedropper_active_ = true;
        area_.set_cursor("crosshair");
    };

    toolbar_ = Gtk::make_managed<AnnotationToolbar>(true, std::move(tcb));
    toolbar_->set_visible(false);

    root_overlay_.signal_get_child_position().connect(
        [this](Gtk::Widget* widget, Gdk::Rectangle& alloc) -> bool {
            if (widget == toolbar_) {
                if (!toolbar_visible_ || selection_.is_empty()) {
                    alloc.set_x(0);
                    alloc.set_y(0);
                    alloc.set_width(1);
                    alloc.set_height(1);
                    return true;
                }
                int min_w = 0, nat_w = 0, min_h = 0, nat_h = 0;
                int ignore1 = 0, ignore2 = 0;
                toolbar_->measure(
                    Gtk::Orientation::HORIZONTAL, -1, min_w, nat_w, ignore1, ignore2);
                const int bar_w = std::max(min_w, nat_w);
                toolbar_->measure(
                    Gtk::Orientation::VERTICAL, bar_w, min_h, nat_h, ignore1, ignore2);
                const int bar_h = std::max(min_h, nat_h);

                const int screen_w = area_.get_width();
                const int screen_h = area_.get_height();
                if (screen_w <= 0 || screen_h <= 0) {
                    return false;
                }

                int x = selection_.x + selection_.width - bar_w;
                x = std::clamp(x, 8, std::max(8, screen_w - bar_w - 8));

                int y = selection_.y + selection_.height + 8;
                if (y + bar_h > screen_h - 8) {
                    const int above_y = selection_.y - bar_h - 8;
                    if (above_y >= 8) {
                        y = above_y;
                    } else {
                        y = std::clamp(selection_.y + selection_.height - bar_h - 8,
                                       8, std::max(8, screen_h - bar_h - 8));
                    }
                }

                alloc.set_x(x);
                alloc.set_y(y);
                alloc.set_width(bar_w);
                alloc.set_height(bar_h);
                return true;
            }
            if (active_text_entry_ && widget == active_text_entry_) {
                int min_w = 0, nat_w = 0, min_h = 0, nat_h = 0;
                int ignore1 = 0, ignore2 = 0;
                active_text_entry_->measure(
                    Gtk::Orientation::HORIZONTAL, -1, min_w, nat_w, ignore1, ignore2);
                const int ew = std::max(min_w, nat_w);
                active_text_entry_->measure(
                    Gtk::Orientation::VERTICAL, ew, min_h, nat_h, ignore1, ignore2);
                const int eh = std::max(min_h, nat_h);
                alloc.set_x(static_cast<int>(std::lround(text_entry_x_)));
                alloc.set_y(static_cast<int>(std::lround(text_entry_y_)));
                alloc.set_width(ew);
                alloc.set_height(eh);
                return true;
            }
            return false;
        },
        false);

    root_overlay_.add_overlay(*toolbar_);
    set_child(root_overlay_);

    // 鼠标拖拽：创建选区 / 移动选区 / 缩放控制点 / 绘制矢量注释
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_begin().connect([this](double x, double y) {
        drag_start_x_ = x;
        drag_start_y_ = y;
        if (eyedropper_active_) {
            drag_mode_ = DragMode::None;
            return;
        }

        const auto active_tool = toolbar_->active_tool();
        if (toolbar_->element_mode() && !selection_.is_empty()) {
            // 元素编辑模式：命中控制点/元素本体进行移动、缩放、旋转
            const model::Point2D cmd_pos{(x - selection_.x) * scale_,
                                         (y - selection_.y) * scale_};
            drag_mode_ = gizmo_.begin(commands_, cmd_cursor_, cmd_pos)
                             ? DragMode::EditingElement
                             : DragMode::None;
            area_.queue_draw();
            return;
        }
        if (active_tool == model::ToolType::Text && !selection_.is_empty() &&
            point_in_selection(x, y)) {
            drag_mode_ = DragMode::None;
            return;
        }

        if (active_tool.has_value() && !selection_.is_empty() && point_in_selection(x, y)) {
            cancel_text_input();
            drag_mode_ = DragMode::Drawing;
            model::DrawCommand cmd;
            cmd.type = *active_tool;
            cmd.color = toolbar_->active_color();
            cmd.line_width = toolbar_->line_width();
            cmd.mosaic_block_size = toolbar_->mosaic_block_size();
            cmd.filled = toolbar_->filled();
            cmd.line_dash = toolbar_->line_dash();
            cmd.arrow_style = toolbar_->arrow_style();
            cmd.mosaic_style = toolbar_->mosaic_style();
            cmd.mosaic_shape = toolbar_->mosaic_shape();
            cmd.mosaic_blur_radius = toolbar_->mosaic_blur_radius();
            cmd.mosaic_brush_radius = toolbar_->mosaic_brush_radius();
            cmd.start = {(x - selection_.x) * scale_, (y - selection_.y) * scale_};
            cmd.end = cmd.start;
            if (*active_tool == model::ToolType::Freehand ||
                (*active_tool == model::ToolType::Mosaic &&
                 cmd.mosaic_shape == model::MosaicShape::Brush)) {
                cmd.points.push_back(cmd.start);
            }
            preview_cmd_ = std::move(cmd);
            area_.queue_draw();
            return;
        }

        if (!selection_.is_empty() && hit_handle(x, y) < 0 && !point_in_selection(x, y)) {
            // 点击在区域外：暂存预定的最近边，等 drag_update 判定是单击（拉边）还是拖拽（重建选区）
            const int edge = nearest_edge_outside(selection_, x, y);
            edge_grab_pending_ = true;
            edge_grab_index_ = edge;
            drag_orig_selection_ = selection_;
            cursor_x_ = x;
            cursor_y_ = y;
            has_cursor_ = true;
            area_.queue_draw();
            return;
        }

        if (!selection_.is_empty()) {
            // 点在选区内：拖动选区；命中控制点则单独处理（命中控制点时上面的分支已提前返回）
            if (hit_handle(x, y) >= 0) {
                drag_mode_ = DragMode::Resizing;
                active_handle_ = hit_handle(x, y);
                drag_orig_selection_ = selection_;
                return;
            }
            drag_mode_ = DragMode::MovingSelection;
            drag_orig_selection_ = selection_;
            return;
        }

        cancel_text_input();
        commands_.clear();
        cmd_cursor_ = 0;
        update_undo_redo_state();

        drag_mode_ = DragMode::Creating;
        toolbar_visible_ = false;
        toolbar_->set_visible(false);
        selection_ = util::RectI{static_cast<int>(std::lround(x)),
                                 static_cast<int>(std::lround(y)),
                                 0,
                                 0};
        area_.queue_draw();
    });

    drag->signal_drag_update().connect([this](double offset_x, double offset_y) {
        const int max_w = area_.get_width();
        const int max_h = area_.get_height();

        if (edge_grab_pending_) {
            // 区域外按下后尚未产生位移：拖动超过阈值即改判为重新建立选区
            if (std::hypot(offset_x, offset_y) >= 4.0) {
                edge_grab_pending_ = false;
                cancel_text_input();
                commands_.clear();
                cmd_cursor_ = 0;
                update_undo_redo_state();
                drag_mode_ = DragMode::Creating;
                toolbar_visible_ = false;
                toolbar_->set_visible(false);
                selection_ = util::RectI{static_cast<int>(std::lround(drag_start_x_)),
                                         static_cast<int>(std::lround(drag_start_y_)),
                                         0,
                                         0};
                area_.queue_draw();
                return;
            }
        }
        if (drag_mode_ == DragMode::Creating) {
            int x1 = static_cast<int>(std::lround(drag_start_x_));
            int y1 = static_cast<int>(std::lround(drag_start_y_));
            int x2 = static_cast<int>(std::lround(drag_start_x_ + offset_x));
            int y2 = static_cast<int>(std::lround(drag_start_y_ + offset_y));
            if (snap_enabled_ && !shift_held_) {
                const auto snapped = snap_.snap_point(x2, y2, 10);
                x2 = snapped.x;
                y2 = snapped.y;
                guide_x_ = snapped.guide_x;
                guide_y_ = snapped.guide_y;
            } else {
                guide_x_.reset();
                guide_y_.reset();
            }
            selection_ = util::RectI::from_points(x1, y1, x2, y2).clamped(max_w, max_h);
        } else if (drag_mode_ == DragMode::MovingSelection) {
            int nx = drag_orig_selection_.x + static_cast<int>(std::lround(offset_x));
            int ny = drag_orig_selection_.y + static_cast<int>(std::lround(offset_y));
            nx = std::clamp(nx, 0, std::max(0, max_w - drag_orig_selection_.width));
            ny = std::clamp(ny, 0, std::max(0, max_h - drag_orig_selection_.height));
            selection_.x = nx;
            selection_.y = ny;
            selection_.width = drag_orig_selection_.width;
            selection_.height = drag_orig_selection_.height;
            update_toolbar_position();
        } else if (drag_mode_ == DragMode::Resizing) {
            int left = drag_orig_selection_.x;
            int top = drag_orig_selection_.y;
            int right = drag_orig_selection_.x + drag_orig_selection_.width;
            int bottom = drag_orig_selection_.y + drag_orig_selection_.height;
            const int dx = static_cast<int>(std::lround(offset_x));
            const int dy = static_cast<int>(std::lround(offset_y));

            if (active_handle_ == 0 || active_handle_ == 3 || active_handle_ == 5) {
                left += dx;
            }
            if (active_handle_ == 2 || active_handle_ == 4 || active_handle_ == 7) {
                right += dx;
            }
            if (active_handle_ == 0 || active_handle_ == 1 || active_handle_ == 2) {
                top += dy;
            }
            if (active_handle_ == 5 || active_handle_ == 6 || active_handle_ == 7) {
                bottom += dy;
            }
            selection_ = util::RectI::from_points(left, top, right, bottom).clamped(max_w, max_h);
            update_toolbar_position();
        } else if (drag_mode_ == DragMode::EditingElement && gizmo_.dragging()) {
            const double cur_x = drag_start_x_ + offset_x;
            const double cur_y = drag_start_y_ + offset_y;
            gizmo_.update(model::Point2D{(cur_x - selection_.x) * scale_,
                                         (cur_y - selection_.y) * scale_},
                          commands_);
        } else if (drag_mode_ == DragMode::Drawing && preview_cmd_) {
            const double cur_x =
                std::clamp(drag_start_x_ + offset_x,
                           static_cast<double>(selection_.x),
                           static_cast<double>(selection_.x + selection_.width));
            const double cur_y =
                std::clamp(drag_start_y_ + offset_y,
                           static_cast<double>(selection_.y),
                           static_cast<double>(selection_.y + selection_.height));
            const model::Point2D rel{(cur_x - selection_.x) * scale_,
                                     (cur_y - selection_.y) * scale_};
            preview_cmd_->end = rel;
            if (preview_cmd_->type == model::ToolType::Freehand ||
                (preview_cmd_->type == model::ToolType::Mosaic &&
                 preview_cmd_->mosaic_shape == model::MosaicShape::Brush)) {
                preview_cmd_->points.push_back(rel);
            }
        }

        cursor_x_ = drag_start_x_ + offset_x;
        cursor_y_ = drag_start_y_ + offset_y;
        area_.queue_draw();
    });

    drag->signal_drag_end().connect([this](double offset_x, double offset_y) {
        const DragMode finished = drag_mode_;
        drag_mode_ = DragMode::None;
        active_handle_ = -1;
        guide_x_.reset();
        guide_y_.reset();

        const bool edge_grab = edge_grab_pending_;
        const int edge_grab_edge = edge_grab_index_;
        edge_grab_pending_ = false;
        const int sw = area_.get_width();
        const int sh = area_.get_height();

        if (edge_grab) {
            // 区域外单击（无位移）：把预定的最近边拉到鼠标位置，保留原选区
            int cx = static_cast<int>(std::lround(drag_start_x_));
            int cy = static_cast<int>(std::lround(drag_start_y_));
            if (snap_enabled_ && snapshot_) {
                const auto snapped = snap_.snap_point(cx, cy, 10);
                cx = snapped.x;
                cy = snapped.y;
            }
            cx = std::clamp(cx, 0, sw);
            cy = std::clamp(cy, 0, sh);
            int left = drag_orig_selection_.x;
            int top = drag_orig_selection_.y;
            int right = drag_orig_selection_.x + drag_orig_selection_.width;
            int bottom = drag_orig_selection_.y + drag_orig_selection_.height;
            if (edge_grab_edge == 0) {
                top = cy;
            } else if (edge_grab_edge == 1) {
                right = cx;
            } else if (edge_grab_edge == 2) {
                bottom = cy;
            } else {
                left = cx;
            }
            selection_ = util::RectI::from_points(left, top, right, bottom).clamped(sw, sh);
            if (selection_.is_empty()) {
                selection_ = util::RectI{};
                toolbar_visible_ = false;
                toolbar_->set_visible(false);
            } else {
                toolbar_visible_ = true;
                toolbar_->set_visible(true);
                update_toolbar_position();
                cursor_x_ = selection_.x + selection_.width * 0.5;
                cursor_y_ = selection_.y + selection_.height * 0.5;
                has_cursor_ = true;
            }
            area_.queue_draw();
        } else if (finished == DragMode::Creating) {
            if (std::hypot(offset_x, offset_y) < 4.0 && hover_snap_.has_value()) {
                selection_ = hover_snap_->rect.clamped(area_.get_width(), area_.get_height());
            }
            if (!selection_.is_empty()) {
                toolbar_visible_ = true;
                toolbar_->set_visible(true);
                update_toolbar_position();
            }
        } else if (finished == DragMode::MovingSelection || finished == DragMode::Resizing) {
            if (!selection_.is_empty()) {
                toolbar_visible_ = true;
                toolbar_->set_visible(true);
                update_toolbar_position();
            }
        } else if (finished == DragMode::EditingElement) {
            gizmo_.end(commands_);
        } else if (finished == DragMode::Drawing && preview_cmd_) {
            if (cmd_cursor_ < commands_.size()) {
                commands_.erase(commands_.begin() + static_cast<std::ptrdiff_t>(cmd_cursor_),
                                commands_.end());
            }
            commands_.push_back(std::move(*preview_cmd_));
            cmd_cursor_ = commands_.size();
            preview_cmd_.reset();
            update_undo_redo_state();
        }
        area_.queue_draw();
    });
    area_.add_controller(drag);

    // 单击触发文字输入 / 双击确认 / 右键取消
    auto click = Gtk::GestureClick::create();
    click->set_button(0);
    click->signal_pressed().connect([this, click_raw = click.get()](int, double x, double y) {
        const guint btn = click_raw->get_current_button();
        if (eyedropper_active_ && btn == GDK_BUTTON_PRIMARY && snapshot_) {
            snapshot_->flush();
            const int px = std::clamp(static_cast<int>(std::lround(x * scale_)),
                                      0, snapshot_->get_width() - 1);
            const int py = std::clamp(static_cast<int>(std::lround(y * scale_)),
                                      0, snapshot_->get_height() - 1);
            const std::uint8_t* data = snapshot_->get_data();
            if (data) {
                const std::uint8_t* p = data + static_cast<std::size_t>(py) * snapshot_->get_stride() + px * 4;
                toolbar_->set_custom_color({p[2] / 255.0, p[1] / 255.0, p[0] / 255.0, 1.0});
            }
            eyedropper_active_ = false;
            update_cursor_shape(x, y);
            return;
        }
        if (btn == GDK_BUTTON_PRIMARY &&
            toolbar_->active_tool() == model::ToolType::Text && !selection_.is_empty() &&
            point_in_selection(x, y)) {
            start_text_input(x, y);
        }
    });
    click->signal_released().connect([this, click_raw = click.get()](int n_press, double x, double y) {
        const guint btn = click_raw->get_current_button();
        if (btn == GDK_BUTTON_SECONDARY) {
            // Snipaste 风格：已有选区时重置选区，否则中止截图
            if (!selection_.is_empty()) {
                selection_ = util::RectI{};
                toolbar_visible_ = false;
                toolbar_->set_visible(false);
                drag_mode_ = DragMode::None;
                hover_snap_.reset();
                area_.queue_draw();
            } else {
                cancel_selection();
            }
        } else if (btn == GDK_BUTTON_PRIMARY && n_press == 2 &&
                   !toolbar_->active_tool().has_value() && !selection_.is_empty() &&
                   point_in_selection(x, y)) {
            finish_with(callbacks_.on_copy);
        }
    });
    area_.add_controller(click);

    // 滚轮在编辑模式下调整画笔粗细（Snipaste 同）；无工具时缩放贴图之外不影响选区
    auto scroll = Gtk::EventControllerScroll::create();
    scroll->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
    scroll->signal_scroll().connect([this](double, double dy) -> bool {
        const auto active_tool = toolbar_->active_tool();
        if (active_tool.has_value() && drag_mode_ == DragMode::None) {
            toolbar_->adjust_size(dy < 0 ? 1 : -1);
            area_.queue_draw();
            return true;
        }
        return false;
    }, false);
    area_.add_controller(scroll);

    // 鼠标移动：更新吸附预览 & 光标形状
    auto motion = Gtk::EventControllerMotion::create();
    motion->signal_motion().connect([this](double x, double y) {
        cursor_x_ = x;
        cursor_y_ = y;
        has_cursor_ = true;
        if (snap_enabled_ && drag_mode_ == DragMode::None && selection_.is_empty() && !shift_held_) {
            hover_snap_ = snap_.hit_test(
                snapshot_, scale_, static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)));
        } else if (!snap_enabled_ || shift_held_) {
            hover_snap_.reset();
        }
        update_cursor_shape(x, y);
        area_.queue_draw();
    });
    area_.add_controller(motion);

    // 键盘快捷键
    auto key = Gtk::EventControllerKey::create();
    key->signal_key_pressed().connect(
        [this](guint keyval, guint, Gdk::ModifierType state) -> bool {
            if (active_text_entry_) {
                return false;
            }
            // Tab：在两种检测模式间循环：窗口 -> UI 元素(AT-SPI)
            if (keyval == GDK_KEY_Tab) {
                if (snap_source_mode_ == 0) {
                    snap_source_mode_ = 1;
                    const std::size_t count = query_atspi_targets();
                    snap_hint_ = count > 0
                                     ? std::string(_("Element detection")) + ": " +
                                           std::to_string(count) + _(" elements")
                                     : std::string(_("Element detection: no elements found"));
                } else {
                    snap_source_mode_ = 0;
                    snap_.set_window_targets(window_targets_backup_);
                    snap_hint_ = _("Window detection");
                }
                snap_enabled_ = (snap_source_mode_ != 2);
                if (!snap_enabled_) {
                    hover_snap_.reset();
                }
                // 提示短暂显示，顺带证明 Tab 已被处理（2.5s 后自动消失）
                Glib::signal_timeout().connect_once(
                    sigc::mem_fun(*this, &SelectionWindow::clear_snap_hint), 2500);
                area_.queue_draw();
                return true;
            }
            if (keyval == GDK_KEY_Shift_L || keyval == GDK_KEY_Shift_R) {
                shift_held_ = true;
                hover_snap_.reset();
                // 放大镜可见时，Shift 切换色值格式（HEX / RGB）
                if (magnifier_) {
                    magnifier_rgb_ = !magnifier_rgb_;
                }
                area_.queue_draw();
                return false;
            }
            // Alt 按住显示放大镜
            if (keyval == GDK_KEY_Alt_L || keyval == GDK_KEY_Alt_R) {
                magnifier_ = true;
                area_.queue_draw();
                return false;
            }
            // C：放大镜可见时复制当前色值
            if ((keyval == GDK_KEY_c || keyval == GDK_KEY_C) && magnifier_ && has_cursor_) {
                const bool ctrl = (state & Gdk::ModifierType::CONTROL_MASK) ==
                                  Gdk::ModifierType::CONTROL_MASK;
                if (!ctrl) {
                    services::copy_text_to_clipboard(cursor_color_text());
                    return true;
                }
            }
            // ` / ! / ~：显示或隐藏截到的鼠标指针
            if (keyval == GDK_KEY_grave || keyval == GDK_KEY_asciitilde ||
                keyval == GDK_KEY_exclam) {
                if (cursor_snapshot_) {
                    show_cursor_ = !show_cursor_;
                    area_.queue_draw();
                }
                return true;
            }
            // F5：刷新截图
            if (keyval == GDK_KEY_F5) {
                refresh_snapshot();
                return true;
            }
            if (keyval == GDK_KEY_Escape) {
                if (toolbar_->element_mode() && gizmo_.has_selection()) {
                    gizmo_.clear_selection();
                    area_.queue_draw();
                    return true;
                }
                cancel_selection();
                return true;
            }
            if (toolbar_->element_mode() && gizmo_.has_selection() &&
                (keyval == GDK_KEY_Delete || keyval == GDK_KEY_BackSpace)) {
                const auto idx = gizmo_.selected_index();
                if (idx && *idx < cmd_cursor_ && *idx < commands_.size()) {
                    commands_.erase(commands_.begin() + static_cast<std::ptrdiff_t>(*idx));
                    --cmd_cursor_;
                    gizmo_.clear_selection();
                    update_undo_redo_state();
                    area_.queue_draw();
                }
                return true;
            }
            const bool ctrl =
                (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
            const bool shift =
                (state & Gdk::ModifierType::SHIFT_MASK) == Gdk::ModifierType::SHIFT_MASK;
            const bool alt =
                (state & Gdk::ModifierType::ALT_MASK) == Gdk::ModifierType::ALT_MASK;

            // WASD 精细定位：未选中元素时移动光标/选区，元素模式下平移选中元素
            const auto command_modifiers = Gdk::ModifierType::CONTROL_MASK |
                Gdk::ModifierType::ALT_MASK | Gdk::ModifierType::SUPER_MASK |
                Gdk::ModifierType::META_MASK | Gdk::ModifierType::HYPER_MASK;
            const bool plain = (state & command_modifiers) == Gdk::ModifierType{};
            double nudge_x = 0.0;
            double nudge_y = 0.0;
            if (keyval == GDK_KEY_w || keyval == GDK_KEY_W) {
                nudge_y = -1.0;
            } else if (keyval == GDK_KEY_s || keyval == GDK_KEY_S) {
                nudge_y = 1.0;
            } else if (keyval == GDK_KEY_a || keyval == GDK_KEY_A) {
                nudge_x = -1.0;
            } else if (keyval == GDK_KEY_d || keyval == GDK_KEY_D) {
                nudge_x = 1.0;
            }
            if (plain && drag_mode_ == DragMode::None && (nudge_x != 0.0 || nudge_y != 0.0)) {
                // 步进：1px，Shift 加速到 10px
                const double step = shift ? 10.0 : 1.0;
                nudge_x *= step;
                nudge_y *= step;

                if (toolbar_->element_mode() && gizmo_.has_selection() &&
                    gizmo_.selected_index().has_value()) {
                    // 平移选中元素（命令坐标 = 物理像素）
                    const auto idx = *gizmo_.selected_index();
                    if (idx < commands_.size()) {
                        gizmo_.begin(commands_, cmd_cursor_, commands_[idx].start);
                        gizmo_.update(model::Point2D{commands_[idx].start.x + nudge_x,
                                                    commands_[idx].start.y + nudge_y},
                                      commands_);
                        gizmo_.end(commands_);
                    }
                } else if (!selection_.is_empty()) {
                    // 微调选区在冻结快照中的位置（光标跟随，方便继续框选/绘制）
                    selection_.x = std::clamp(selection_.x + static_cast<int>(nudge_x), 0,
                                              std::max(0, area_.get_width() - selection_.width));
                    selection_.y = std::clamp(selection_.y + static_cast<int>(nudge_y), 0,
                                              std::max(0, area_.get_height() - selection_.height));
                    cursor_x_ = selection_.x + selection_.width * 0.5;
                    cursor_y_ = selection_.y + selection_.height * 0.5;
                    has_cursor_ = true;
                    update_toolbar_position();
                } else {
                    // 尚未建立选区：移动准星光标
                    cursor_x_ = std::clamp(cursor_x_ + nudge_x, 0.0,
                                          static_cast<double>(area_.get_width()));
                    cursor_y_ = std::clamp(cursor_y_ + nudge_y, 0.0,
                                          static_cast<double>(area_.get_height()));
                    has_cursor_ = true;
                }
                area_.queue_draw();
                return true;
            }

            // 方向键：平移选区/光标；Ctrl+方向 扩大对应边界，Shift+方向 缩小对应边界
            int adx = 0;
            int ady = 0;
            if (keyval == GDK_KEY_Left) {
                adx = -1;
            } else if (keyval == GDK_KEY_Right) {
                adx = 1;
            } else if (keyval == GDK_KEY_Up) {
                ady = -1;
            } else if (keyval == GDK_KEY_Down) {
                ady = 1;
            }
            if ((adx != 0 || ady != 0) && !alt) {
                if (drag_mode_ != DragMode::None) {
                    return true;
                }
                const int sw = area_.get_width();
                const int sh = area_.get_height();
                if (!selection_.is_empty()) {
                    if (ctrl && !shift) {
                        // 扩大对应边界 1px
                        if (adx == -1) {
                            selection_.x -= 1;
                            selection_.width += 1;
                        } else if (adx == 1) {
                            selection_.width += 1;
                        }
                        if (ady == -1) {
                            selection_.y -= 1;
                            selection_.height += 1;
                        } else if (ady == 1) {
                            selection_.height += 1;
                        }
                        selection_ = selection_.clamped(sw, sh);
                    } else if (shift && !ctrl) {
                        // 缩小对应边界 1px
                        if (adx == -1) {
                            selection_.x += 1;
                            selection_.width -= 1;
                        } else if (adx == 1) {
                            selection_.width -= 1;
                        }
                        if (ady == -1) {
                            selection_.y += 1;
                            selection_.height -= 1;
                        } else if (ady == 1) {
                            selection_.height -= 1;
                        }
                        if (selection_.width <= 0 || selection_.height <= 0) {
                            selection_ = util::RectI{};
                        }
                    } else if (!ctrl && !shift) {
                        selection_.x = std::clamp(selection_.x + adx, 0,
                                                  std::max(0, sw - selection_.width));
                        selection_.y = std::clamp(selection_.y + ady, 0,
                                                  std::max(0, sh - selection_.height));
                    }
                    if (!selection_.is_empty()) {
                        cursor_x_ = selection_.x + selection_.width * 0.5;
                        cursor_y_ = selection_.y + selection_.height * 0.5;
                        has_cursor_ = true;
                        update_toolbar_position();
                    }
                } else if (!ctrl && !shift) {
                    cursor_x_ = std::clamp(cursor_x_ + adx, 0.0, static_cast<double>(sw));
                    cursor_y_ = std::clamp(cursor_y_ + ady, 0.0, static_cast<double>(sh));
                    has_cursor_ = true;
                }
                area_.queue_draw();
                return true;
            }

            // R：恢复上一次成功截图时的区域
            if (plain && drag_mode_ == DragMode::None && (keyval == GDK_KEY_r || keyval == GDK_KEY_R)) {
                if (previous_region_ && !previous_region_->is_empty()) {
                    selection_ =
                        previous_region_->clamped(area_.get_width(), area_.get_height());
                    if (!selection_.is_empty()) {
                        toolbar_visible_ = true;
                        toolbar_->set_visible(true);
                        update_toolbar_position();
                        area_.queue_draw();
                    }
                }
                return true;
            }

            // Ctrl+A：截图区域设为全屏
            if (ctrl && (keyval == GDK_KEY_a || keyval == GDK_KEY_A)) {
                const int sw = area_.get_width();
                const int sh = area_.get_height();
                if (sw > 0 && sh > 0) {
                    selection_ = util::RectI{0, 0, sw, sh};
                    toolbar_visible_ = true;
                    toolbar_->set_visible(true);
                    update_toolbar_position();
                    area_.queue_draw();
                }
                return true;
            }

            // 空格：显示/隐藏标注工具条
            if (keyval == GDK_KEY_space && !ctrl && !alt) {
                if (!selection_.is_empty()) {
                    toolbar_visible_ = !toolbar_visible_;
                    toolbar_->set_visible(toolbar_visible_);
                    if (toolbar_visible_) {
                        update_toolbar_position();
                    }
                    area_.queue_draw();
                }
                return true;
            }

            // Snipaste 风格：`,` 上一张历史截图，`.` 下一张
            if (plain && drag_mode_ == DragMode::None &&
                (keyval == GDK_KEY_period || keyval == GDK_KEY_comma)) {
                switch_snapshot(keyval == GDK_KEY_period ? 1 : -1);
                return true;
            }

            // `[` / `]`：编辑模式下调整画笔粗细（Snipaste 同）
            if (keyval == GDK_KEY_bracketleft || keyval == GDK_KEY_bracketright) {
                const auto active_tool = toolbar_->active_tool();
                if (active_tool.has_value() && drag_mode_ == DragMode::None) {
                    toolbar_->adjust_size(keyval == GDK_KEY_bracketleft ? -1 : 1);
                    area_.queue_draw();
                    return true;
                }
            }
            if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
                if (gizmo_.undo_edit(commands_)) {
                    area_.queue_draw();
                    return true;
                }
                if (shift) {
                    // Ctrl+Shift+Z：移除所有标注（不可恢复）
                    commands_.clear();
                    cmd_cursor_ = 0;
                    preview_cmd_.reset();
                    gizmo_.clear_selection();
                } else {
                    if (cmd_cursor_ > 0) {
                        --cmd_cursor_;
                        gizmo_.drop_history_from(cmd_cursor_);
                    }
                }
                update_undo_redo_state();
                area_.queue_draw();
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_y || keyval == GDK_KEY_Y)) {
                if (gizmo_.redo_edit(commands_)) {
                    area_.queue_draw();
                    return true;
                }
                if (cmd_cursor_ < commands_.size()) {
                    ++cmd_cursor_;
                    update_undo_redo_state();
                    area_.queue_draw();
                }
                return true;
            }
            if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
                (ctrl && (keyval == GDK_KEY_c || keyval == GDK_KEY_C))) {
                if (!selection_.is_empty()) {
                    finish_with(callbacks_.on_copy);
                    return true;
                }
            }
            if (ctrl && (keyval == GDK_KEY_s || keyval == GDK_KEY_S)) {
                if (!selection_.is_empty()) {
                    finish_with(callbacks_.on_save);
                    return true;
                }
            }
            // Ctrl+T：直接将截图贴到屏幕
            if (ctrl && (keyval == GDK_KEY_t || keyval == GDK_KEY_T)) {
                if (!selection_.is_empty()) {
                    finish_with(callbacks_.on_pin);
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
            if (keyval == GDK_KEY_Alt_L || keyval == GDK_KEY_Alt_R) {
                magnifier_ = false;
                area_.queue_draw();
            }
        },
        false);
    add_controller(key);
}

void SelectionWindow::update_toolbar_position() {
    if (!toolbar_visible_ || selection_.is_empty()) {
        return;
    }
    root_overlay_.queue_allocate();
}

void SelectionWindow::update_undo_redo_state() {
    if (toolbar_) {
        toolbar_->set_undo_redo_sensitive(cmd_cursor_ > 0, cmd_cursor_ < commands_.size());
    }
}

int SelectionWindow::hit_handle(double x, double y) const noexcept {
    if (selection_.is_empty()) {
        return -1;
    }
    const double pts[8][2] = {
        {static_cast<double>(selection_.x), static_cast<double>(selection_.y)},
        {selection_.x + selection_.width * 0.5, static_cast<double>(selection_.y)},
        {static_cast<double>(selection_.x + selection_.width), static_cast<double>(selection_.y)},
        {static_cast<double>(selection_.x), selection_.y + selection_.height * 0.5},
        {static_cast<double>(selection_.x + selection_.width), selection_.y + selection_.height * 0.5},
        {static_cast<double>(selection_.x), static_cast<double>(selection_.y + selection_.height)},
        {selection_.x + selection_.width * 0.5, static_cast<double>(selection_.y + selection_.height)},
        {static_cast<double>(selection_.x + selection_.width), static_cast<double>(selection_.y + selection_.height)},
    };
    for (int i = 0; i < 8; ++i) {
        if (std::abs(x - pts[i][0]) <= 8.0 && std::abs(y - pts[i][1]) <= 8.0) {
            return i;
        }
    }
    return -1;
}

bool SelectionWindow::point_in_selection(double x, double y) const noexcept {
    return x >= selection_.x && x <= selection_.x + selection_.width &&
           y >= selection_.y && y <= selection_.y + selection_.height;
}

void SelectionWindow::update_cursor_shape(double x, double y) {
    if (selection_.is_empty()) {
        area_.set_cursor("crosshair");
        return;
    }
    if (toolbar_->element_mode() && !gizmo_.dragging()) {
        if (gizmo_.has_selection()) {
            const auto idx = gizmo_.selected_index();
            if (idx && *idx < commands_.size()) {
                const model::Point2D p{(x - selection_.x) * scale_,
                                       (y - selection_.y) * scale_};
                area_.set_cursor(gizmo_.cursor_at(commands_[*idx], p));
                return;
            }
        }
        const model::Point2D p{(x - selection_.x) * scale_, (y - selection_.y) * scale_};
        if (gizmo_.hit_test(commands_, cmd_cursor_, p)) {
            area_.set_cursor("pointer");
            return;
        }
        area_.set_cursor("default");
        return;
    }
    if (toolbar_->active_tool().has_value() && point_in_selection(x, y)) {
        area_.set_cursor("crosshair");
        return;
    }
    const int h = hit_handle(x, y);
    if (h >= 0) {
        static constexpr const char* kHandleCursors[8] = {
            "nwse-resize", "ns-resize", "nesw-resize",
            "ew-resize",                 "ew-resize",
            "nesw-resize", "ns-resize", "nwse-resize",
        };
        area_.set_cursor(kHandleCursors[h]);
        return;
    }
    if (point_in_selection(x, y)) {
        area_.set_cursor("grab");
        return;
    }
    area_.set_cursor("crosshair");
}

void SelectionWindow::start_text_input(double logical_x, double logical_y) {
    commit_text_input();
    // 临时降至 Top 层，避免全屏 Overlay 遮挡 KWin/fcitx5 IME 候选词窗口
    set_overlay_layer(*this, Layer::Top);
    text_anchor_rel_ = {(logical_x - selection_.x) * scale_,
                        (logical_y - selection_.y) * scale_};

    active_text_entry_ = Gtk::make_managed<Gtk::Entry>();
    active_text_entry_->set_placeholder_text(_("Enter text"));
    active_text_entry_->set_width_chars(16);
    text_entry_x_ = logical_x;
    text_entry_y_ = logical_y;
    root_overlay_.add_overlay(*active_text_entry_);

    active_text_entry_->signal_activate().connect([this]() { commit_text_input(); });

    auto key = Gtk::EventControllerKey::create();
    key->signal_key_pressed().connect(
        [this](guint keyval, guint, Gdk::ModifierType) -> bool {
            if (keyval == GDK_KEY_Escape) {
                cancel_text_input();
                return true;
            }
            return false;
        },
        false);
    active_text_entry_->add_controller(key);
    active_text_entry_->grab_focus();
}

void SelectionWindow::commit_text_input() {
    if (!active_text_entry_) {
        return;
    }
    const std::string text = active_text_entry_->get_text();
    root_overlay_.remove_overlay(*active_text_entry_);
    active_text_entry_ = nullptr;
    set_overlay_layer(*this, Layer::Overlay);

    if (!text.empty()) {
        model::DrawCommand cmd;
        cmd.type = model::ToolType::Text;
        cmd.color = toolbar_->active_color();
        cmd.start = text_anchor_rel_;
        cmd.text = text;
        cmd.font_size = toolbar_->font_size() * scale_;
        if (cmd_cursor_ < commands_.size()) {
            commands_.erase(commands_.begin() + static_cast<std::ptrdiff_t>(cmd_cursor_),
                            commands_.end());
        }
        commands_.push_back(std::move(cmd));
        cmd_cursor_ = commands_.size();
        update_undo_redo_state();
        area_.queue_draw();
    }
}

void SelectionWindow::cancel_text_input() {
    if (!active_text_entry_) {
        return;
    }
    root_overlay_.remove_overlay(*active_text_entry_);
    active_text_entry_ = nullptr;
    set_overlay_layer(*this, Layer::Overlay);
}

void SelectionWindow::on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height) {
    if (!snapshot_) {
        return;
    }

    // 1. 绘制冻结底图
    cr->save();
    cr->scale(1.0 / scale_, 1.0 / scale_);
    cr->set_source(display_surface(), 0.0, 0.0);
    cr->paint();
    cr->restore();

    // 2. 绘制遮罩与吸附高亮
    cr->set_source_rgba(0.0, 0.0, 0.0, 0.42);
    if (selection_.is_empty()) {
        cr->rectangle(0, 0, width, height);
        cr->fill();

        if (hover_snap_.has_value() && !hover_snap_->rect.is_empty()) {
            const auto h = hover_snap_->rect.clamped(width, height);
            cr->save();
            // 元素级目标用橙色区分，便于确认 Tab 已切到 AT-SPI 检测
            if (hover_snap_->source == services::SnapSource::AtSpi) {
                cr->set_source_rgba(1.0, 0.62, 0.15, 0.95);
            } else {
                cr->set_source_rgba(0.18, 0.72, 1.0, 0.95);
            }
            cr->set_line_width(2.5);
            cr->rectangle(h.x + 1.0, h.y + 1.0, h.width - 2.0, h.height - 2.0);
            cr->stroke();

            if (!hover_snap_->label.empty()) {
                char tag[128];
                std::snprintf(tag, sizeof(tag), "%s (%dx%d)",
                              hover_snap_->label.c_str(), h.width, h.height);
                cr->select_font_face("Sans", Cairo::ToyFontFace::Slant::NORMAL,
                                     Cairo::ToyFontFace::Weight::BOLD);
                cr->set_font_size(12.0);
                Cairo::TextExtents ext;
                cr->get_text_extents(tag, ext);
                const double tx = h.x;
                const double ty = (h.y >= 26) ? (h.y - 24.0) : (h.y + 4.0);
                cr->set_source_rgba(0.08, 0.10, 0.14, 0.85);
                cr->rectangle(tx, ty, ext.width + 14.0, 22.0);
                cr->fill();
                cr->set_source_rgba(0.95, 0.97, 1.0, 1.0);
                cr->move_to(tx + 7.0, ty + 15.0);
                cr->show_text(tag);
            }
            cr->restore();
        }
    } else {
        const auto s = selection_.clamped(width, height);
        cr->rectangle(0, 0, width, s.y);
        cr->rectangle(0, s.y + s.height, width, height - (s.y + s.height));
        cr->rectangle(0, s.y, s.x, s.height);
        cr->rectangle(s.x + s.width, s.y, width - (s.x + s.width), s.height);
        cr->fill();

        // 在选区内渲染所有已提交与预览中的矢量注释
        cr->save();
        cr->rectangle(s.x, s.y, s.width, s.height);
        cr->clip();
        cr->scale(1.0 / scale_, 1.0 / scale_);
        const double ox = s.x * scale_;
        const double oy = s.y * scale_;
        for (std::size_t i = 0; i < cmd_cursor_; ++i) {
            render_draw_command(cr, snapshot_, commands_[i], ox, oy, ox, oy);
        }
        if (preview_cmd_) {
            render_draw_command(cr, snapshot_, *preview_cmd_, ox, oy, ox, oy);
        }
        // 元素编辑模式：绘制选中框与控制点（cr 已缩放 1/scale_，命令坐标 = 物理像素）
        if (toolbar_->element_mode() && gizmo_.has_selection()) {
            const auto idx = gizmo_.selected_index();
            if (idx && *idx < cmd_cursor_ && *idx < commands_.size()) {
                gizmo_.set_view_scale(scale_);
                gizmo_.draw(cr, commands_[*idx]);
            }
        }
        cr->restore();

        // 选区边框 + 8 控制点
        cr->set_source_rgba(0.18, 0.72, 1.0, 0.95);
        cr->set_line_width(2.0);
        cr->rectangle(s.x + 0.5, s.y + 0.5, s.width - 1.0, s.height - 1.0);
        cr->stroke();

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

        // 尺寸 HUD
        const auto phys = util::logical_rect_to_physical(s, scale_);
        char label[64];
        std::snprintf(label, sizeof(label), "%d x %d", phys.width, phys.height);
        const double hud_x = static_cast<double>(s.x);
        const double hud_y = (s.y >= 26) ? (s.y - 24.0) : (s.y + 6.0);
        cr->select_font_face("Sans", Cairo::ToyFontFace::Slant::NORMAL,
                             Cairo::ToyFontFace::Weight::BOLD);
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

    // 磁力辅助线与准星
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
    if (has_cursor_ && (drag_mode_ == DragMode::Creating || selection_.is_empty())) {
        cr->set_source_rgba(0.18, 0.72, 1.0, 0.45);
        cr->set_line_width(1.0);
        cr->move_to(cursor_x_, 0);
        cr->line_to(cursor_x_, height);
        cr->move_to(0, cursor_y_);
        cr->line_to(width, cursor_y_);
        cr->stroke();
    }

    // 放大镜（Alt 按住）：显示鼠标附近的放大像素与颜色值
    if (magnifier_ && has_cursor_) {
        draw_magnifier(cr, width, height);
    }

    // Tab 模式提示（窗口/元素检测，元素模式附带目标数量）
    if (!snap_hint_.empty()) {
        cr->select_font_face("Sans", Cairo::ToyFontFace::Slant::NORMAL,
                             Cairo::ToyFontFace::Weight::BOLD);
        cr->set_font_size(13.0);
        Cairo::TextExtents ext;
        cr->get_text_extents(snap_hint_, ext);
        const double hint_x = (width - ext.width) / 2.0 - 12.0;
        const double hint_y = 12.0;
        cr->set_source_rgba(0.08, 0.10, 0.14, 0.88);
        cr->rectangle(hint_x, hint_y, ext.width + 24.0, 28.0);
        cr->fill();
        cr->set_source_rgba(0.95, 0.97, 1.0, 1.0);
        cr->move_to(hint_x + 12.0, hint_y + 19.0);
        cr->show_text(snap_hint_);
    }
}

const Cairo::RefPtr<Cairo::ImageSurface>& SelectionWindow::display_surface() const {
    if (show_cursor_ && cursor_snapshot_) {
        return cursor_snapshot_;
    }
    return snapshot_;
}

bool SelectionWindow::sample_cursor_color(double& r, double& g, double& b) const {
    if (!snapshot_ || !has_cursor_) {
        return false;
    }
    snapshot_->flush();
    const int px = std::clamp(static_cast<int>(std::lround(cursor_x_ * scale_)), 0,
                              snapshot_->get_width() - 1);
    const int py = std::clamp(static_cast<int>(std::lround(cursor_y_ * scale_)), 0,
                              snapshot_->get_height() - 1);
    const std::uint8_t* data = snapshot_->get_data();
    if (!data) {
        return false;
    }
    const std::uint8_t* p =
        data + static_cast<std::size_t>(py) * snapshot_->get_stride() + px * 4;
    // ARGB32 小端内存序为 BGRA
    b = p[0] / 255.0;
    g = p[1] / 255.0;
    r = p[2] / 255.0;
    return true;
}

std::string SelectionWindow::cursor_color_text() const {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    if (!sample_cursor_color(r, g, b)) {
        return {};
    }
    const int ri = static_cast<int>(std::lround(r * 255.0));
    const int gi = static_cast<int>(std::lround(g * 255.0));
    const int bi = static_cast<int>(std::lround(b * 255.0));
    char buf[32];
    if (magnifier_rgb_) {
        std::snprintf(buf, sizeof(buf), "rgb(%d, %d, %d)", ri, gi, bi);
    } else {
        std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", ri, gi, bi);
    }
    return buf;
}

void SelectionWindow::draw_magnifier(const Cairo::RefPtr<Cairo::Context>& cr, int width,
                                     int height) {
    if (!snapshot_) {
        return;
    }
    const int cpx = std::clamp(static_cast<int>(std::lround(cursor_x_ * scale_)), 0,
                               snapshot_->get_width() - 1);
    const int cpy = std::clamp(static_cast<int>(std::lround(cursor_y_ * scale_)), 0,
                               snapshot_->get_height() - 1);

    const int sample = 8;  // 物理像素半径，共 17x17
    const double panel = 132.0;
    const double zoom = panel / static_cast<double>(2 * sample + 1);
    const double box_h = panel + 26.0;

    // 面板位置：默认光标右下方，靠近边缘时翻到另一侧
    double px = cursor_x_ + 20.0;
    double py = cursor_y_ + 20.0;
    if (px + panel + 8 > width) {
        px = cursor_x_ - panel - 20.0;
    }
    if (py + box_h + 8 > height) {
        py = cursor_y_ - box_h - 20.0;
    }
    px = std::clamp(px, 8.0, std::max(8.0, width - panel - 8.0));
    py = std::clamp(py, 8.0, std::max(8.0, height - box_h - 8.0));

    // 背景
    cr->set_source_rgba(0.08, 0.10, 0.14, 0.94);
    cr->rectangle(px - 3.0, py - 3.0, panel + 6.0, box_h + 6.0);
    cr->fill();

    // 放大像素（最近邻）
    cr->save();
    cr->rectangle(px, py, panel, panel);
    cr->clip();
    cr->translate(px + panel * 0.5, py + panel * 0.5);
    cr->scale(zoom, zoom);
    cr->translate(-(static_cast<double>(cpx) + 0.5), -(static_cast<double>(cpy) + 0.5));
    auto pattern = Cairo::SurfacePattern::create(snapshot_);
    pattern->set_filter(Cairo::SurfacePattern::Filter::NEAREST);
    cr->set_source(pattern);
    cr->paint();
    cr->restore();

    // 边框
    cr->set_source_rgba(0.18, 0.72, 1.0, 0.95);
    cr->set_line_width(1.5);
    cr->rectangle(px + 0.5, py + 0.5, panel - 1.0, panel - 1.0);
    cr->stroke();

    // 中心十字，标记当前采样的像素
    cr->set_source_rgba(1.0, 0.25, 0.25, 0.9);
    cr->set_line_width(1.0);
    cr->move_to(px + panel * 0.5, py);
    cr->line_to(px + panel * 0.5, py + panel);
    cr->move_to(px, py + panel * 0.5);
    cr->line_to(px + panel, py + panel * 0.5);
    cr->stroke();

    // 色值文本
    cr->set_source_rgba(0.95, 0.97, 1.0, 1.0);
    cr->select_font_face("Sans", Cairo::ToyFontFace::Slant::NORMAL,
                         Cairo::ToyFontFace::Weight::BOLD);
    cr->set_font_size(12.0);
    cr->move_to(px + 8.0, py + panel + 18.0);
    cr->show_text(cursor_color_text());
}

std::size_t SelectionWindow::query_atspi_targets() {
    // AT-SPI 元素边界查询：阻塞式遍历可达树，作为 Tab 的实验性检测模式
    // 用快照的真实逻辑尺寸裁剪，避免 AT-SPI root extents 过期导致右侧/底部元素被误裁
    int desk_w = 0;
    int desk_h = 0;
    if (snapshot_ && scale_ > 0.0) {
        desk_w = static_cast<int>(snapshot_->get_width() / scale_);
        desk_h = static_cast<int>(snapshot_->get_height() / scale_);
    }
    auto targets = services::query_atspi_targets(true, desk_w, desk_h);
    // 自身排除：查询结果里可能包含本 overlay 窗口
    targets.erase(std::remove_if(targets.begin(), targets.end(),
                                 [](const services::SnapTarget& t) {
                                     return t.label == "statue-selection";
                                 }),
                  targets.end());
    const std::size_t count = targets.size();
    snap_.set_window_targets(std::move(targets));
    return count;
}

void SelectionWindow::clear_snap_hint() {
    snap_hint_.clear();
    area_.queue_draw();
}

void SelectionWindow::refresh_snapshot() {
    if (!callbacks_.on_refresh) {
        return;
    }
    auto refreshed = callbacks_.on_refresh();
    if (refreshed.has_value()) {
        apply_refresh(std::move(*refreshed));
    }
}

void SelectionWindow::apply_refresh(SelectionRefresh refresh) {
    if (!refresh.surface) {
        return;
    }
    cancel_text_input();
    snapshot_ = std::move(refresh.surface);
    cursor_snapshot_ = std::move(refresh.cursor_surface);
    show_cursor_ = false;
    if (refresh.scale > 0.0) {
        scale_ = refresh.scale;
    }
    snap_.set_window_targets(std::move(refresh.window_targets));

    // 用新快照替换历史中的当前帧
    if (snapshots_.empty()) {
        snapshots_.push_back(snapshot_);
        snapshot_index_ = 0;
    } else if (snapshot_index_ < snapshots_.size()) {
        snapshots_[snapshot_index_] = snapshot_;
    }

    // 旧选区/标注的坐标基于旧快照，刷新后全部重置
    commands_.clear();
    cmd_cursor_ = 0;
    preview_cmd_.reset();
    gizmo_ = ElementGizmo{};
    selection_ = util::RectI{};
    drag_mode_ = DragMode::None;
    edge_grab_pending_ = false;
    hover_snap_.reset();
    guide_x_.reset();
    guide_y_.reset();
    toolbar_visible_ = false;
    toolbar_->set_visible(false);
    update_undo_redo_state();
    area_.queue_draw();
}

Cairo::RefPtr<Cairo::ImageSurface> SelectionWindow::export_selection_surface() const {
    const auto phys = util::logical_rect_to_physical(selection_, scale_);
    const auto& src = display_surface();
    auto cropped = capture::crop_surface(src, phys);
    if (!cropped) {
        return {};
    }

    auto cr = Cairo::Context::create(cropped);
    cr->set_operator(Cairo::Context::Operator::OVER);
    for (std::size_t i = 0; i < cmd_cursor_; ++i) {
        render_draw_command(cr, src, commands_[i], phys.x, phys.y, 0.0, 0.0);
    }
    return cropped;
}

void SelectionWindow::finish_with(
    std::function<void(Cairo::RefPtr<Cairo::ImageSurface>, util::RectI)> cb,
    bool close_window) {
    if (!snapshot_ || selection_.is_empty()) {
        return;
    }
    const auto phys = util::logical_rect_to_physical(selection_, scale_);
    auto result = export_selection_surface();
    const bool exported = static_cast<bool>(result);
    if (result && cb) {
        try {
            cb(std::move(result), phys);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "selection callback failed: %s\n", e.what());
        }
    }
    if (close_window) {
        if (exported && callbacks_.on_snapshot_confirmed) {
            callbacks_.on_snapshot_confirmed(snapshot_);
        }
        if (exported && callbacks_.on_region_confirmed) {
            callbacks_.on_region_confirmed(selection_);
        }
        snapshot_.reset();
        snapshots_.clear();
        close();
    }
}

void SelectionWindow::load_history(
    const std::vector<Cairo::RefPtr<Cairo::ImageSurface>>& history) {
    if (history.empty()) {
        return;
    }
    // 构造时 snapshots_ = [本窗口当前快照]，需把旧快照按时间正序插到它前面，
    // 使下标越大越新：末尾始终是当前快照。
    auto position = snapshots_.begin();
    for (const auto& frame : history) {
        if (frame && frame->get_width() == snapshot_->get_width() &&
            frame->get_height() == snapshot_->get_height()) {
            position = snapshots_.insert(position, frame) + 1;
        }
    }
    snapshot_index_ = snapshots_.size() - 1;
}

void SelectionWindow::switch_snapshot(int dir) {
    if (snapshots_.size() < 2 || dir == 0) {
        return;
    }
    const std::size_t next =
        static_cast<std::size_t>(std::clamp(static_cast<long long>(snapshot_index_) + dir,
                                           0LL, static_cast<long long>(snapshots_.size() - 1)));
    if (next == snapshot_index_) {
        return;  // 已到边界
    }
    snapshot_index_ = next;
    snapshot_ = snapshots_[snapshot_index_];

    // 换图后重置标注与选区：旧选区/命令的坐标相对于旧快照，没有意义
    cancel_text_input();
    commands_.clear();
    cmd_cursor_ = 0;
    preview_cmd_.reset();
    gizmo_ = ElementGizmo{};
    snap_.set_window_targets({});
    guide_x_.reset();
    guide_y_.reset();
    update_undo_redo_state();
    selection_ = util::RectI{0, 0, 0, 0};
    toolbar_visible_ = false;
    toolbar_->set_visible(false);
    drag_mode_ = DragMode::None;
    hover_snap_.reset();
    area_.queue_draw();
}

void SelectionWindow::cancel_selection() {
    cancel_text_input();
    auto cancel_cb = callbacks_.on_cancel;
    snapshot_.reset();
    snapshots_.clear();
    close();
    if (cancel_cb) {
        cancel_cb();
    }
}

}  // namespace statue::overlay
