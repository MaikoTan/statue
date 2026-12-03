#include "overlay/selection.hpp"

#include "capture/backend.hpp"
#include "overlay/layer_surface.hpp"
#include "util/i18n.hpp"

#include <gdk/gdkkeysyms.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollermotion.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace statue::overlay {

SelectionWindow::SelectionWindow(Cairo::RefPtr<Cairo::ImageSurface> snapshot,
                                 double scale,
                                 Callbacks callbacks,
                                 std::vector<services::SnapTarget> window_targets)
    : snapshot_(std::move(snapshot))
    , scale_(scale > 0.0 ? scale : 1.0)
    , callbacks_(std::move(callbacks)) {
    snap_.set_window_targets(std::move(window_targets));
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

        if (!selection_.is_empty()) {
            const int h = hit_handle(x, y);
            if (h >= 0) {
                drag_mode_ = DragMode::Resizing;
                active_handle_ = h;
                drag_orig_selection_ = selection_;
                return;
            }
            if (point_in_selection(x, y)) {
                drag_mode_ = DragMode::MovingSelection;
                drag_orig_selection_ = selection_;
                return;
            }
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

        if (drag_mode_ == DragMode::Creating) {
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

        if (finished == DragMode::Creating) {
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
            cancel_selection();
        } else if (btn == GDK_BUTTON_PRIMARY && n_press == 2 &&
                   !toolbar_->active_tool().has_value() && !selection_.is_empty() &&
                   point_in_selection(x, y)) {
            finish_with(callbacks_.on_copy);
        }
    });
    area_.add_controller(click);

    // 鼠标移动：更新吸附预览 & 光标形状
    auto motion = Gtk::EventControllerMotion::create();
    motion->signal_motion().connect([this](double x, double y) {
        cursor_x_ = x;
        cursor_y_ = y;
        has_cursor_ = true;
        if (drag_mode_ == DragMode::None && selection_.is_empty() && !shift_held_) {
            hover_snap_ = snap_.hit_test(
                snapshot_, scale_, static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)));
        } else if (shift_held_) {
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
            if (keyval == GDK_KEY_Shift_L || keyval == GDK_KEY_Shift_R) {
                shift_held_ = true;
                hover_snap_.reset();
                area_.queue_draw();
                return false;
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

            if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
                if (gizmo_.undo_edit(commands_)) {
                    area_.queue_draw();
                    return true;
                }
                if (shift) {
                    if (cmd_cursor_ < commands_.size()) {
                        ++cmd_cursor_;
                    }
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
    cr->set_source(snapshot_, 0.0, 0.0);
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
            cr->set_source_rgba(0.18, 0.72, 1.0, 0.95);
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
}

Cairo::RefPtr<Cairo::ImageSurface> SelectionWindow::export_selection_surface() const {
    const auto phys = util::logical_rect_to_physical(selection_, scale_);
    auto cropped = capture::crop_surface(snapshot_, phys);
    if (!cropped) {
        return {};
    }

    auto cr = Cairo::Context::create(cropped);
    cr->set_operator(Cairo::Context::Operator::OVER);
    for (std::size_t i = 0; i < cmd_cursor_; ++i) {
        render_draw_command(cr, snapshot_, commands_[i], phys.x, phys.y, 0.0, 0.0);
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
    if (result && cb) {
        try {
            cb(std::move(result), phys);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "selection callback failed: %s\n", e.what());
        }
    }
    if (close_window) {
        snapshot_.reset();
        close();
    }
}

void SelectionWindow::cancel_selection() {
    cancel_text_input();
    auto cancel_cb = callbacks_.on_cancel;
    snapshot_.reset();
    close();
    if (cancel_cb) {
        cancel_cb();
    }
}

}  // namespace statue::overlay
