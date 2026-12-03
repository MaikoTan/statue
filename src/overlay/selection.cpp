#include "overlay/selection.hpp"

#include "capture/backend.hpp"
#include "overlay/layer_surface.hpp"

#include <gdk/gdkkeysyms.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollermotion.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>
#include <librsvg/rsvg.h>
#include <pangomm/fontdescription.h>
#include <pangomm/layout.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

namespace statue::overlay {

namespace {

// 浮动工具栏与二级属性栏深色半透明样式
const char* kToolbarCss = R"css(
#statue-float-toolbar, #statue-sub-toolbar {
    background-color: rgba(24, 28, 36, 0.94);
    border: 1px solid rgba(255, 255, 255, 0.16);
    border-radius: 8px;
    padding: 4px 6px;
}
#statue-float-toolbar button, #statue-sub-toolbar button {
    min-width: 28px;
    min-height: 28px;
    padding: 3px;
    border-radius: 5px;
    color: #eef2f8;
    background: transparent;
    border: 1px solid transparent;
}
#statue-float-toolbar button:hover, #statue-sub-toolbar button:hover {
    background-color: rgba(255, 255, 255, 0.14);
}
#statue-float-toolbar button:checked, #statue-sub-toolbar button:checked {
    background-color: rgba(46, 168, 255, 0.85);
    color: #ffffff;
}
#statue-float-toolbar separator, #statue-sub-toolbar separator {
    background-color: rgba(255, 255, 255, 0.18);
    min-width: 1px;
    margin: 4px 3px;
}
#statue-sub-toolbar button.color-swatch {
    min-width: 22px;
    min-height: 22px;
    padding: 2px;
    border-radius: 5px;
}
#statue-sub-toolbar button.color-swatch-active {
    border: 2px solid #ffffff;
    background-color: rgba(255, 255, 255, 0.16);
}
)css";

constexpr std::array<model::ColorRGBA, 8> kPalette{{
    {1.00, 0.22, 0.22, 1.0},  // 红
    {1.00, 0.62, 0.10, 1.0},  // 橙
    {1.00, 0.83, 0.16, 1.0},  // 黄
    {0.18, 0.84, 0.45, 1.0},  // 绿
    {0.12, 0.56, 1.00, 1.0},  // 蓝
    {0.65, 0.37, 0.92, 1.0},  // 紫
    {0.96, 0.97, 0.99, 1.0},  // 白
    {0.12, 0.14, 0.18, 1.0},  // 黑
}};

enum class IconKind {
    Move,
    Rect,
    Ellipse,
    Arrow,
    Line,
    Pen,
    Highlight,
    Mosaic,
    Text,
    Undo,
    Redo,
    OCR,
    Pin,
    Save,
    Copy,
    Close,
    SizeSmall,
    SizeMedium,
    SizeLarge,
    StyleOutline,
    StyleFill,
};

const char* icon_filename(IconKind kind) {
    switch (kind) {
        case IconKind::Move: return "move.svg";
        case IconKind::Rect: return "rect.svg";
        case IconKind::Ellipse: return "ellipse.svg";
        case IconKind::Arrow: return "arrow.svg";
        case IconKind::Line: return "line.svg";
        case IconKind::Pen: return "pen.svg";
        case IconKind::Highlight: return "highlight.svg";
        case IconKind::Mosaic: return "mosaic.svg";
        case IconKind::Text: return "text.svg";
        case IconKind::Undo: return "undo.svg";
        case IconKind::Redo: return "redo.svg";
        case IconKind::OCR: return "ocr.svg";
        case IconKind::Pin: return "pin.svg";
        case IconKind::Save: return "save.svg";
        case IconKind::Copy: return "copy.svg";
        case IconKind::Close: return "close.svg";
        case IconKind::StyleOutline: return "style-outline.svg";
        case IconKind::StyleFill: return "style-fill.svg";
        default: return nullptr;
    }
}

std::filesystem::path resolve_icon_path(const char* filename) {
    namespace fs = std::filesystem;
    if (!filename) {
        return {};
    }
#ifdef STATUE_INSTALL_ICON_DIR
    const fs::path installed = fs::path(STATUE_INSTALL_ICON_DIR) / filename;
    if (fs::exists(installed)) {
        return installed;
    }
#endif
#ifdef STATUE_SOURCE_ICON_DIR
    const fs::path src = fs::path(STATUE_SOURCE_ICON_DIR) / filename;
    if (fs::exists(src)) {
        return src;
    }
#endif
    return fs::path("assets/icons") / filename;
}

// 使用 librsvg 渲染 SVG 矢量图标并精确居中，单色遮罩着色以适配深色工具栏
Gtk::DrawingArea* make_icon(IconKind kind) {
    auto* icon = Gtk::make_managed<Gtk::DrawingArea>();
    icon->set_content_width(18);
    icon->set_content_height(18);
    icon->set_halign(Gtk::Align::CENTER);
    icon->set_valign(Gtk::Align::CENTER);

    const std::filesystem::path svg_path = resolve_icon_path(icon_filename(kind));
    icon->set_draw_func([kind, svg_path](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        if (kind == IconKind::SizeSmall || kind == IconKind::SizeMedium ||
            kind == IconKind::SizeLarge) {
            const double cx = w * 0.5;
            const double cy = h * 0.5;
            const double r =
                (kind == IconKind::SizeSmall) ? 2.2 : (kind == IconKind::SizeMedium ? 4.0 : 6.0);
            cr->set_source_rgba(0.94, 0.96, 1.0, 1.0);
            cr->arc(cx, cy, r, 0.0, 2.0 * M_PI);
            cr->fill();
            return;
        }

        if (svg_path.empty()) {
            return;
        }
        GError* err = nullptr;
        RsvgHandle* handle = rsvg_handle_new_from_file(svg_path.c_str(), &err);
        if (err) {
            g_error_free(err);
        }
        if (!handle) {
            return;
        }

        // 先以 2x 分辨率渲染到透明临时 surface 作为 alpha 遮罩
        const int scale_factor = 2;
        auto mask = Cairo::ImageSurface::create(
            Cairo::Surface::Format::ARGB32, w * scale_factor, h * scale_factor);
        auto mcr = Cairo::Context::create(mask);
        RsvgRectangle viewport{0.0, 0.0, static_cast<double>(w * scale_factor),
                               static_cast<double>(h * scale_factor)};
        rsvg_handle_render_document(handle, mcr->cobj(), &viewport, nullptr);
        g_object_unref(handle);

        if (kind == IconKind::Copy) {
            cr->set_source_rgba(0.32, 0.90, 0.50, 1.0);
        } else if (kind == IconKind::Close) {
            cr->set_source_rgba(1.0, 0.45, 0.45, 1.0);
        } else {
            cr->set_source_rgba(0.94, 0.96, 1.0, 1.0);
        }

        cr->save();
        cr->scale(1.0 / scale_factor, 1.0 / scale_factor);
        cr->mask(mask, 0.0, 0.0);
        cr->restore();
    });
    return icon;
}

double line_width_for_level(int level) {
    switch (level) {
        case 0: return 2.0;
        case 2: return 7.0;
        default: return 4.0;
    }
}

double font_size_for_level(int level) {
    switch (level) {
        case 0: return 14.0;
        case 2: return 28.0;
        default: return 20.0;
    }
}

int mosaic_size_for_level(int level) {
    switch (level) {
        case 0: return 8;
        case 2: return 22;
        default: return 14;
    }
}

}  // namespace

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

    auto css = Gtk::CssProvider::create();
    css->load_from_string(kToolbarCss);
    Gtk::StyleContext::add_provider_for_display(
        get_display(), css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    area_.set_draw_func(sigc::mem_fun(*this, &SelectionWindow::on_draw));
    root_overlay_.set_child(area_);

    setup_toolbar();
    setup_sub_toolbar();
    toolbar_.set_halign(Gtk::Align::END);
    sub_toolbar_.set_halign(Gtk::Align::END);
    toolbar_container_.append(toolbar_);
    toolbar_container_.append(sub_toolbar_);
    toolbar_container_.set_visible(false);
    sub_toolbar_.set_visible(false);

    root_overlay_.signal_get_child_position().connect(
        [this](Gtk::Widget* widget, Gdk::Rectangle& alloc) -> bool {
            if (widget == &toolbar_container_) {
                if (!toolbar_visible_ || selection_.is_empty()) {
                    alloc.set_x(0);
                    alloc.set_y(0);
                    alloc.set_width(1);
                    alloc.set_height(1);
                    return true;
                }
                int min_w = 0, nat_w = 0, min_h = 0, nat_h = 0;
                int ignore1 = 0, ignore2 = 0;
                toolbar_container_.measure(
                    Gtk::Orientation::HORIZONTAL, -1, min_w, nat_w, ignore1, ignore2);
                const int bar_w = std::max(min_w, nat_w);
                toolbar_container_.measure(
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

    root_overlay_.add_overlay(toolbar_container_);
    set_child(root_overlay_);

    // 鼠标拖拽：创建选区 / 移动选区 / 缩放控制点 / 绘制矢量注释
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_begin().connect([this](double x, double y) {
        drag_start_x_ = x;
        drag_start_y_ = y;

        // 文字工具不走拖拽
        if (active_tool_ == model::ToolType::Text && !selection_.is_empty() &&
            point_in_selection(x, y)) {
            drag_mode_ = DragMode::None;
            return;
        }

        // 若处于某绘图工具模式且起点在选区内 -> 绘制注释
        if (active_tool_.has_value() && !selection_.is_empty() && point_in_selection(x, y)) {
            cancel_text_input();
            drag_mode_ = DragMode::Drawing;
            model::DrawCommand cmd;
            cmd.type = *active_tool_;
            cmd.color = active_color_;
            cmd.line_width = line_width_for_level(size_level_);
            cmd.mosaic_block_size = mosaic_size_for_level(size_level_);
            cmd.filled = active_filled_;
            cmd.start = {(x - selection_.x) * scale_, (y - selection_.y) * scale_};
            cmd.end = cmd.start;
            if (*active_tool_ == model::ToolType::Freehand) {
                cmd.points.push_back(cmd.start);
            }
            preview_cmd_ = std::move(cmd);
            area_.queue_draw();
            return;
        }

        // 检查是否命中 8 个控制点 -> 调整选区大小
        if (!selection_.is_empty()) {
            const int h = hit_handle(x, y);
            if (h >= 0) {
                drag_mode_ = DragMode::Resizing;
                active_handle_ = h;
                drag_orig_selection_ = selection_;
                return;
            }
            // 命中选区内部且非绘图工具 -> 直接拖拽移动整个选区
            if (point_in_selection(x, y)) {
                drag_mode_ = DragMode::MovingSelection;
                drag_orig_selection_ = selection_;
                return;
            }
        }

        // 否则在选区外重新框选（同时清空旧注释）
        cancel_text_input();
        commands_.clear();
        cmd_cursor_ = 0;
        update_undo_redo_state();

        drag_mode_ = DragMode::Creating;
        toolbar_visible_ = false;
        toolbar_container_.set_visible(false);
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
            if (preview_cmd_->type == model::ToolType::Freehand) {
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
                toolbar_container_.set_visible(true);
                update_toolbar_position();
            }
        } else if (finished == DragMode::MovingSelection || finished == DragMode::Resizing) {
            if (!selection_.is_empty()) {
                toolbar_visible_ = true;
                toolbar_container_.set_visible(true);
                update_toolbar_position();
            }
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
        if (click_raw->get_current_button() == GDK_BUTTON_PRIMARY &&
            active_tool_ == model::ToolType::Text && !selection_.is_empty() &&
            point_in_selection(x, y)) {
            start_text_input(x, y);
        }
    });
    click->signal_released().connect([this, click_raw = click.get()](int n_press, double x, double y) {
        const guint btn = click_raw->get_current_button();
        if (btn == GDK_BUTTON_SECONDARY) {
            cancel_selection();
        } else if (btn == GDK_BUTTON_PRIMARY && n_press == 2 && !active_tool_.has_value() &&
                   !selection_.is_empty() && point_in_selection(x, y)) {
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
                cancel_selection();
                return true;
            }
            const bool ctrl =
                (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
            const bool shift =
                (state & Gdk::ModifierType::SHIFT_MASK) == Gdk::ModifierType::SHIFT_MASK;

            if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
                if (shift) {
                    if (cmd_cursor_ < commands_.size()) {
                        ++cmd_cursor_;
                    }
                } else {
                    if (cmd_cursor_ > 0) {
                        --cmd_cursor_;
                    }
                }
                update_undo_redo_state();
                area_.queue_draw();
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_y || keyval == GDK_KEY_Y)) {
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

void SelectionWindow::setup_toolbar() {
    toolbar_.set_name("statue-float-toolbar");

    move_btn_ = Gtk::make_managed<Gtk::ToggleButton>();
    move_btn_->set_child(*make_icon(IconKind::Move));
    move_btn_->set_tooltip_text("移动 / 调整选区");
    move_btn_->set_active(true);
    move_btn_->signal_toggled().connect([this]() {
        if (move_btn_->get_active()) {
            commit_text_input();
            active_tool_.reset();
            update_sub_toolbar_visibility();
        }
    });
    toolbar_.append(*move_btn_);

    toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    struct ToolDef {
        IconKind icon;
        const char* tip;
        model::ToolType type;
    };
    const std::array<ToolDef, 8> tools{{
        {IconKind::Rect, "矩形", model::ToolType::Rect},
        {IconKind::Ellipse, "椭圆", model::ToolType::Ellipse},
        {IconKind::Arrow, "箭头", model::ToolType::Arrow},
        {IconKind::Line, "直线", model::ToolType::Line},
        {IconKind::Pen, "画笔", model::ToolType::Freehand},
        {IconKind::Highlight, "高亮", model::ToolType::Highlight},
        {IconKind::Mosaic, "马赛克", model::ToolType::Mosaic},
        {IconKind::Text, "文字 (支持中文输入法)", model::ToolType::Text},
    }};

    for (const auto& t : tools) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_icon(t.icon));
        btn->set_tooltip_text(t.tip);
        btn->set_group(*move_btn_);
        btn->signal_toggled().connect([this, btn, type = t.type]() {
            if (btn->get_active()) {
                commit_text_input();
                active_tool_ = type;
                update_sub_toolbar_visibility();
            }
        });
        toolbar_.append(*btn);
    }

    toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    undo_btn_ = Gtk::make_managed<Gtk::Button>();
    undo_btn_->set_child(*make_icon(IconKind::Undo));
    undo_btn_->set_tooltip_text("撤销 (Ctrl+Z)");
    undo_btn_->signal_clicked().connect([this]() {
        if (cmd_cursor_ > 0) {
            --cmd_cursor_;
            update_undo_redo_state();
            area_.queue_draw();
        }
    });
    toolbar_.append(*undo_btn_);

    redo_btn_ = Gtk::make_managed<Gtk::Button>();
    redo_btn_->set_child(*make_icon(IconKind::Redo));
    redo_btn_->set_tooltip_text("重做 (Ctrl+Y)");
    redo_btn_->signal_clicked().connect([this]() {
        if (cmd_cursor_ < commands_.size()) {
            ++cmd_cursor_;
            update_undo_redo_state();
            area_.queue_draw();
        }
    });
    toolbar_.append(*redo_btn_);
    update_undo_redo_state();

    toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    auto* ocr_btn = Gtk::make_managed<Gtk::Button>();
    ocr_btn->set_child(*make_icon(IconKind::OCR));
    ocr_btn->set_tooltip_text("文字识别 (OCR)");
    ocr_btn->signal_clicked().connect([this]() {
        commit_text_input();
        finish_with(callbacks_.on_ocr, true);
    });
    toolbar_.append(*ocr_btn);

    auto* pin_btn = Gtk::make_managed<Gtk::Button>();
    pin_btn->set_child(*make_icon(IconKind::Pin));
    pin_btn->set_tooltip_text("置顶贴图");
    pin_btn->signal_clicked().connect([this]() {
        commit_text_input();
        finish_with(callbacks_.on_pin, true);
    });
    toolbar_.append(*pin_btn);

    auto* save_btn = Gtk::make_managed<Gtk::Button>();
    save_btn->set_child(*make_icon(IconKind::Save));
    save_btn->set_tooltip_text("保存文件 (Ctrl+S)");
    save_btn->signal_clicked().connect([this]() {
        commit_text_input();
        finish_with(callbacks_.on_save, true);
    });
    toolbar_.append(*save_btn);

    auto* close_btn = Gtk::make_managed<Gtk::Button>();
    close_btn->set_child(*make_icon(IconKind::Close));
    close_btn->set_tooltip_text("取消 (Esc)");
    close_btn->signal_clicked().connect([this]() {
        cancel_selection();
    });
    toolbar_.append(*close_btn);

    auto* copy_btn = Gtk::make_managed<Gtk::Button>();
    copy_btn->set_child(*make_icon(IconKind::Copy));
    copy_btn->set_tooltip_text("完成并复制到剪贴板 (Enter)");
    copy_btn->signal_clicked().connect([this]() {
        commit_text_input();
        finish_with(callbacks_.on_copy, true);
    });
    toolbar_.append(*copy_btn);
}

void SelectionWindow::setup_sub_toolbar() {
    sub_toolbar_.set_name("statue-sub-toolbar");

    // 1. 粗细 / 字号 / 马赛克块大小 3 档
    const std::array<std::pair<IconKind, const char*>, 3> sizes{{
        {IconKind::SizeSmall, "细 / 小"},
        {IconKind::SizeMedium, "中"},
        {IconKind::SizeLarge, "粗 / 大"},
    }};
    Gtk::ToggleButton* first_size_btn = nullptr;
    for (int i = 0; i < 3; ++i) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_icon(sizes[i].first));
        btn->set_tooltip_text(sizes[i].second);
        if (!first_size_btn) {
            first_size_btn = btn;
        } else {
            btn->set_group(*first_size_btn);
        }
        if (i == size_level_) {
            btn->set_active(true);
        }
        btn->signal_toggled().connect([this, btn, lvl = i]() {
            if (btn->get_active()) {
                size_level_ = lvl;
            }
        });
        sub_toolbar_.append(*btn);
    }

    // 2. 样式切换（空心描边 / 实心填充，用于矩形与椭圆）
    sub_toolbar_.append(style_sep_);
    auto* outline_btn = Gtk::make_managed<Gtk::ToggleButton>();
    outline_btn->set_child(*make_icon(IconKind::StyleOutline));
    outline_btn->set_tooltip_text("空心描边");
    outline_btn->set_active(true);
    outline_btn->signal_toggled().connect([this, outline_btn]() {
        if (outline_btn->get_active()) {
            active_filled_ = false;
        }
    });

    auto* fill_btn = Gtk::make_managed<Gtk::ToggleButton>();
    fill_btn->set_child(*make_icon(IconKind::StyleFill));
    fill_btn->set_tooltip_text("实心填充");
    fill_btn->set_group(*outline_btn);
    fill_btn->signal_toggled().connect([this, fill_btn]() {
        if (fill_btn->get_active()) {
            active_filled_ = true;
        }
    });

    style_box_.append(*outline_btn);
    style_box_.append(*fill_btn);
    sub_toolbar_.append(style_box_);

    // 3. 8 色调色板
    sub_toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));
    for (std::size_t i = 0; i < kPalette.size(); ++i) {
        auto* btn = Gtk::make_managed<Gtk::Button>();
        btn->add_css_class("color-swatch");
        if (i == active_color_idx_) {
            btn->add_css_class("color-swatch-active");
        }
        auto* swatch = Gtk::make_managed<Gtk::DrawingArea>();
        swatch->set_content_width(14);
        swatch->set_content_height(14);
        swatch->set_halign(Gtk::Align::CENTER);
        swatch->set_valign(Gtk::Align::CENTER);
        const auto c = kPalette[i];
        swatch->set_draw_func([c](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
            cr->set_source_rgba(c.r, c.g, c.b, 1.0);
            cr->rectangle(1.0, 1.0, w - 2.0, h - 2.0);
            cr->fill();
        });
        btn->set_child(*swatch);
        btn->signal_clicked().connect([this, i]() {
            active_color_idx_ = i;
            active_color_ = kPalette[i];
            for (std::size_t j = 0; j < color_btns_.size(); ++j) {
                if (j == i) {
                    color_btns_[j]->add_css_class("color-swatch-active");
                } else {
                    color_btns_[j]->remove_css_class("color-swatch-active");
                }
            }
        });
        color_btns_.push_back(btn);
        color_box_.append(*btn);
    }
    sub_toolbar_.append(color_box_);
}

void SelectionWindow::update_sub_toolbar_visibility() {
    if (!active_tool_.has_value()) {
        sub_toolbar_.set_visible(false);
        update_toolbar_position();
        return;
    }

    const bool show_style =
        (*active_tool_ == model::ToolType::Rect || *active_tool_ == model::ToolType::Ellipse);
    style_sep_.set_visible(show_style);
    style_box_.set_visible(show_style);

    const bool show_colors = (*active_tool_ != model::ToolType::Mosaic);
    color_box_.set_visible(show_colors);

    sub_toolbar_.set_visible(true);
    update_toolbar_position();
}

void SelectionWindow::update_toolbar_position() {
    if (!toolbar_visible_ || selection_.is_empty()) {
        return;
    }
    root_overlay_.queue_allocate();
}

void SelectionWindow::update_undo_redo_state() {
    if (undo_btn_) {
        undo_btn_->set_sensitive(cmd_cursor_ > 0);
    }
    if (redo_btn_) {
        redo_btn_->set_sensitive(cmd_cursor_ < commands_.size());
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
    if (active_tool_.has_value() && point_in_selection(x, y)) {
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
    text_anchor_rel_ = {(logical_x - selection_.x) * scale_,
                        (logical_y - selection_.y) * scale_};

    active_text_entry_ = Gtk::make_managed<Gtk::Entry>();
    active_text_entry_->set_placeholder_text("输入文字 (Enter)");
    active_text_entry_->set_width_chars(16);
    text_entry_x_ = logical_x;
    text_entry_y_ = logical_y;
    root_overlay_.add_overlay(*active_text_entry_);

    active_text_entry_->signal_activate().connect([this]() {
        commit_text_input();
    });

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

    if (!text.empty()) {
        model::DrawCommand cmd;
        cmd.type = model::ToolType::Text;
        cmd.color = active_color_;
        cmd.start = text_anchor_rel_;
        cmd.text = text;
        cmd.font_size = font_size_for_level(size_level_) * scale_;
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
            render_command_in_selection(cr, commands_[i], ox, oy, ox, oy);
        }
        if (preview_cmd_) {
            render_command_in_selection(cr, *preview_cmd_, ox, oy, ox, oy);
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

void SelectionWindow::render_command_in_selection(const Cairo::RefPtr<Cairo::Context>& cr,
                                                  const model::DrawCommand& cmd,
                                                  double sample_ox,
                                                  double sample_oy,
                                                  double ox,
                                                  double oy) const {
    const double sx = ox + cmd.start.x;
    const double sy = oy + cmd.start.y;
    const double ex = ox + cmd.end.x;
    const double ey = oy + cmd.end.y;
    const double x1 = std::min(sx, ex);
    const double y1 = std::min(sy, ey);
    const double w = std::abs(ex - sx);
    const double h = std::abs(ey - sy);

    switch (cmd.type) {
        case model::ToolType::Rect:
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->rectangle(x1, y1, w, h);
            if (cmd.filled) {
                cr->fill();
            } else {
                cr->set_line_width(cmd.line_width);
                cr->stroke();
            }
            break;

        case model::ToolType::Ellipse:
            if (w > 0.5 && h > 0.5) {
                cr->save();
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->translate(x1 + w * 0.5, y1 + h * 0.5);
                cr->scale(w * 0.5, h * 0.5);
                cr->arc(0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
                cr->restore();
                if (cmd.filled) {
                    cr->fill();
                } else {
                    cr->set_line_width(cmd.line_width);
                    cr->stroke();
                }
            }
            break;

        case model::ToolType::Line:
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->set_line_width(cmd.line_width);
            cr->set_line_cap(Cairo::Context::LineCap::ROUND);
            cr->move_to(sx, sy);
            cr->line_to(ex, ey);
            cr->stroke();
            break;

        case model::ToolType::Arrow: {
            const double dx = ex - sx;
            const double dy = ey - sy;
            const double len = std::hypot(dx, dy);
            if (len < 1.0) {
                break;
            }
            const double angle = std::atan2(dy, dx);
            const double head_len = std::max(12.0, cmd.line_width * 4.2);
            const double head_angle = 0.45;
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->set_line_width(cmd.line_width);
            cr->set_line_cap(Cairo::Context::LineCap::ROUND);
            cr->move_to(sx, sy);
            cr->line_to(ex - std::cos(angle) * (head_len * 0.65),
                        ey - std::sin(angle) * (head_len * 0.65));
            cr->stroke();

            cr->move_to(ex, ey);
            cr->line_to(ex - head_len * std::cos(angle - head_angle),
                        ey - head_len * std::sin(angle - head_angle));
            cr->line_to(ex - head_len * std::cos(angle + head_angle),
                        ey - head_len * std::sin(angle + head_angle));
            cr->close_path();
            cr->fill();
            break;
        }

        case model::ToolType::Freehand:
            if (cmd.points.size() >= 2) {
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->set_line_width(cmd.line_width);
                cr->set_line_cap(Cairo::Context::LineCap::ROUND);
                cr->set_line_join(Cairo::Context::LineJoin::ROUND);
                cr->move_to(ox + cmd.points[0].x, oy + cmd.points[0].y);
                for (std::size_t i = 1; i < cmd.points.size(); ++i) {
                    cr->line_to(ox + cmd.points[i].x, oy + cmd.points[i].y);
                }
                cr->stroke();
            }
            break;

        case model::ToolType::Highlight:
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, 0.35);
            cr->rectangle(x1, y1, w, h);
            cr->fill();
            break;

        case model::ToolType::Mosaic:
            render_mosaic_in_selection(cr, cmd, sample_ox, sample_oy, ox, oy);
            break;

        case model::ToolType::Text:
            if (!cmd.text.empty()) {
                cr->save();
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->move_to(sx, sy);
                auto layout = Pango::Layout::create(cr);
                Pango::FontDescription font;
                font.set_family("Sans");
                font.set_absolute_size(cmd.font_size * PANGO_SCALE);
                layout->set_font_description(font);
                layout->set_text(cmd.text);
                layout->show_in_cairo_context(cr);
                cr->restore();
            }
            break;
    }
}

void SelectionWindow::render_mosaic_in_selection(const Cairo::RefPtr<Cairo::Context>& cr,
                                                 const model::DrawCommand& cmd,
                                                 double sample_ox,
                                                 double sample_oy,
                                                 double draw_ox,
                                                 double draw_oy) const {
    const int img_w = snapshot_->get_width();
    const int img_h = snapshot_->get_height();
    const int stride = snapshot_->get_stride();
    const std::uint8_t* data = snapshot_->get_data();
    if (!data) {
        return;
    }

    const int rel_left = static_cast<int>(std::floor(std::min(cmd.start.x, cmd.end.x)));
    const int rel_top = static_cast<int>(std::floor(std::min(cmd.start.y, cmd.end.y)));
    const int rel_right = static_cast<int>(std::ceil(std::max(cmd.start.x, cmd.end.x)));
    const int rel_bottom = static_cast<int>(std::ceil(std::max(cmd.start.y, cmd.end.y)));

    const int left = std::clamp(static_cast<int>(std::lround(sample_ox)) + rel_left, 0, img_w);
    const int top = std::clamp(static_cast<int>(std::lround(sample_oy)) + rel_top, 0, img_h);
    const int right = std::clamp(static_cast<int>(std::lround(sample_ox)) + rel_right, 0, img_w);
    const int bottom = std::clamp(static_cast<int>(std::lround(sample_oy)) + rel_bottom, 0, img_h);
    const int block = std::max(4, cmd.mosaic_block_size);
    const double delta_x = draw_ox - sample_ox;
    const double delta_y = draw_oy - sample_oy;

    for (int by = top; by < bottom; by += block) {
        const int bh = std::min(block, bottom - by);
        for (int bx = left; bx < right; bx += block) {
            const int bw = std::min(block, right - bx);
            std::uint64_t sum_b = 0, sum_g = 0, sum_r = 0, count = 0;
            for (int py = by; py < by + bh; ++py) {
                const std::uint8_t* row = data + static_cast<std::size_t>(py) * stride;
                for (int px = bx; px < bx + bw; ++px) {
                    const int i = px * 4;
                    sum_b += row[i + 0];
                    sum_g += row[i + 1];
                    sum_r += row[i + 2];
                    ++count;
                }
            }
            if (count > 0) {
                cr->set_source_rgba(static_cast<double>(sum_r) / (255.0 * count),
                                    static_cast<double>(sum_g) / (255.0 * count),
                                    static_cast<double>(sum_b) / (255.0 * count),
                                    1.0);
                cr->rectangle(bx + delta_x, by + delta_y, bw, bh);
                cr->fill();
            }
        }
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
        render_command_in_selection(cr, commands_[i], phys.x, phys.y, 0.0, 0.0);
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
    // 先触发回调（可能创建新窗口保持 GtkApplication 存活/展示结果），再关闭本 overlay，
    // 否则关闭最后一个窗口会使应用立即退出，后续回调创建的结果窗口不会被显示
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
