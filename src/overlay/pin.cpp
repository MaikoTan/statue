#include "overlay/pin.hpp"

#include "overlay/layer_surface.hpp"
#include "services/clipboard.hpp"
#include "util/i18n.hpp"

#include <gdk/gdkkeysyms.h>
#include <giomm/file.h>
#include <giomm/fileicon.h>
#include <giomm/liststore.h>
#include <giomm/themedicon.h>
#include <glibmm/main.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollermotion.h>
#include <gtkmm/eventcontrollerscroll.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/filefilter.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>
#include <librsvg/rsvg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace statue::overlay {

namespace {

using SurfaceRef = Cairo::RefPtr<Cairo::ImageSurface>;

// 旋转 90°：clockwise=true 顺时针，否则逆时针；宽高互换
SurfaceRef rotate_surface_90(const SurfaceRef& src, bool clockwise) {
    src->flush();
    const int w = src->get_width();
    const int h = src->get_height();
    const int ow = h;
    const int oh = w;
    auto dst = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, ow, oh);
    const auto* s = src->get_data();
    const int ss = src->get_stride();
    auto* d = dst->get_data();
    const int ds = dst->get_stride();
    for (int y = 0; y < oh; ++y) {
        for (int x = 0; x < ow; ++x) {
            const int sx = clockwise ? y : (w - 1 - y);
            const int sy = clockwise ? (h - 1 - x) : x;
            std::memcpy(d + static_cast<std::size_t>(y) * ds + x * 4,
                        s + static_cast<std::size_t>(sy) * ss + sx * 4, 4);
        }
    }
    dst->mark_dirty();
    return dst;
}

// 翻转：horizontal=true 水平翻转，否则垂直翻转
SurfaceRef flip_surface(const SurfaceRef& src, bool horizontal) {
    src->flush();
    const int w = src->get_width();
    const int h = src->get_height();
    auto dst = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, w, h);
    const auto* s = src->get_data();
    const int ss = src->get_stride();
    auto* d = dst->get_data();
    const int ds = dst->get_stride();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int sx = horizontal ? (w - 1 - x) : x;
            const int sy = horizontal ? y : (h - 1 - y);
            std::memcpy(d + static_cast<std::size_t>(y) * ds + x * 4,
                        s + static_cast<std::size_t>(sy) * ss + sx * 4, 4);
        }
    }
    dst->mark_dirty();
    return dst;
}

// 灰度 / 反色（ARGB32 小端字节序 BGRA；不透明图像下逐通道处理即可）
SurfaceRef map_pixels(const SurfaceRef& src, bool grayscale, bool invert) {
    src->flush();
    const int w = src->get_width();
    const int h = src->get_height();
    auto dst = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, w, h);
    const auto* s = src->get_data();
    const int ss = src->get_stride();
    auto* d = dst->get_data();
    const int ds = dst->get_stride();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t off_s = static_cast<std::size_t>(y) * ss + x * 4;
            const std::size_t off_d = static_cast<std::size_t>(y) * ds + x * 4;
            std::uint8_t b = s[off_s + 0];
            std::uint8_t g = s[off_s + 1];
            std::uint8_t r = s[off_s + 2];
            const std::uint8_t a = s[off_s + 3];
            if (grayscale) {
                const auto v = static_cast<std::uint8_t>(
                    std::lround(0.299 * r + 0.587 * g + 0.114 * b));
                r = g = b = v;
            }
            if (invert) {
                r = static_cast<std::uint8_t>(255 - r);
                g = static_cast<std::uint8_t>(255 - g);
                b = static_cast<std::uint8_t>(255 - b);
            }
            d[off_d + 0] = b;
            d[off_d + 1] = g;
            d[off_d + 2] = r;
            d[off_d + 3] = a;
        }
    }
    dst->mark_dirty();
    return dst;
}

}  // namespace

PinWindow::PinWindow(std::uint64_t id,
                     std::vector<std::uint8_t> png_bytes,
                     Cairo::RefPtr<Cairo::ImageSurface> surface,
                     double base_scale,
                     int init_x,
                     int init_y,
                     PinManager* manager)
    : id_(id)
    , png_bytes_(std::move(png_bytes))
    , surface_(std::move(surface))
    , base_scale_(base_scale > 0.0 ? base_scale : 1.0)
    , pos_x_(init_x)
    , pos_y_(init_y)
    , pos_x_d_(static_cast<double>(init_x))
    , pos_y_d_(static_cast<double>(init_y))
    , last_used_(std::chrono::steady_clock::now())
    , manager_(manager) {
    if (surface_) {
        img_width_ = surface_->get_width();
        img_height_ = surface_->get_height();
    }

    set_decorated(false);
    set_name("statue-pin");

    LayerConfig cfg;
    cfg.ns = "statue-pin-" + std::to_string(id_);
    cfg.anchor_top = true;
    cfg.anchor_left = true;
    cfg.anchor_bottom = false;
    cfg.anchor_right = false;
    cfg.exclusive_zone = -1;
    cfg.margin_left = pos_x_;
    cfg.margin_top = pos_y_;
    cfg.keyboard_mode = KeyboardMode::OnDemand;
    configure_overlay_window(*this, cfg);

    ensure_toolbar_css(get_display());

    area_.set_halign(Gtk::Align::START);
    area_.set_valign(Gtk::Align::START);
    area_.set_draw_func(sigc::mem_fun(*this, &PinWindow::on_draw));

    canvas_overlay_.set_halign(Gtk::Align::START);
    canvas_overlay_.set_valign(Gtk::Align::START);
    canvas_overlay_.set_child(area_);
    canvas_overlay_.signal_get_child_position().connect(
        [this](Gtk::Widget* widget, Gdk::Rectangle& alloc) -> bool {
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

    AnnotationToolbar::Callbacks tcb;
    tcb.on_tool_changed = [this]() {
        commit_text_input();
        if (gizmo_.has_selection()) {
            gizmo_.clear_selection();
            area_.queue_draw();
        }
        area_.set_cursor(
            (annotating_ && toolbar_->active_tool().has_value()) ? "crosshair" : "default");
        update_size();
    };
    tcb.on_element_mode_changed = [this]() {
        commit_text_input();
        preview_cmd_.reset();
        if (!toolbar_->element_mode() && gizmo_.has_selection()) {
            gizmo_.clear_selection();
        }
        area_.set_cursor(toolbar_->element_mode() ? "default" : "default");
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
        if (manager_ && manager_->callbacks().on_ocr) {
            if (auto exported = export_annotated_surface()) {
                manager_->callbacks().on_ocr(std::move(exported));
            }
        }
    };
    tcb.on_pin = [this]() { bake_annotations_and_close_toolbar(); };
    tcb.on_save = [this]() {
        commit_text_input();
        auto exported = export_annotated_surface();
        bake_annotations_and_close_toolbar();
        save_to_file_dialog(std::move(exported));
    };
    tcb.on_copy = [this]() {
        commit_text_input();
        auto exported = export_annotated_surface();
        if (exported) {
            auto png = services::encode_surface_to_png(exported);
            services::copy_png_to_clipboard(png);
            replace_surface(std::move(exported), std::move(png));
        }
        commands_.clear();
        cmd_cursor_ = 0;
        update_undo_redo_state();
        annotating_ = false;
        toolbar_->set_visible(false);
        area_.set_cursor("default");
        update_size();
    };
    tcb.on_close = [this]() { bake_annotations_and_close_toolbar(); };
    tcb.on_request_eyedropper = [this]() {
        eyedropper_active_ = true;
        area_.set_cursor("crosshair");
    };

    toolbar_ = Gtk::make_managed<AnnotationToolbar>(true, std::move(tcb));
    toolbar_->set_halign(Gtk::Align::START);
    toolbar_->set_visible(false);

    root_box_.append(canvas_overlay_);
    root_box_.append(*toolbar_);
    set_child(root_box_);

    update_size();
    setup_context_menu();

    // 记录鼠标在贴图内的局部坐标，供滚轮以鼠标为中心缩放
    auto motion = Gtk::EventControllerMotion::create();
    motion->signal_motion().connect([this](double x, double y) {
        mouse_x_ = x;
        mouse_y_ = y;
        has_mouse_ = true;
        // 元素编辑模式下按悬停位置切换指针形状
        if (annotating_ && toolbar_->element_mode() && !gizmo_.dragging()) {
            const double inv_scale = base_scale_ / zoom_;
            const model::Point2D p{x * inv_scale, y * inv_scale};
            const char* name = "default";
            if (gizmo_.has_selection()) {
                const auto idx = gizmo_.selected_index();
                if (idx && *idx < commands_.size()) {
                    name = gizmo_.cursor_at(commands_[*idx], p);
                }
            } else if (gizmo_.hit_test(commands_, cmd_cursor_, p)) {
                name = "pointer";
            }
            area_.set_cursor(name);
        }
    });
    area_.add_controller(motion);

    // 左键拖拽：处于标注工具模式时绘制标注，否则移动贴图位置（增量累加避免闪烁）
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_begin().connect([this](double x, double y) {
        // 开始拖动/标注时清除其它贴图的高亮（保持单一活跃贴图）
        if (!annotating_ && manager_ && manager_->any_highlighted()) {
            manager_->set_all_highlighted(false);
        }
        if (eyedropper_active_) {
            drawing_ = false;
            return;
        }
        if (annotating_ && toolbar_->element_mode()) {
            // 元素编辑模式：命中手柄/元素本体进行移动、缩放、旋转
            const double inv_scale = base_scale_ / zoom_;
            drawing_ = gizmo_.begin(
                commands_, cmd_cursor_,
                model::Point2D{x * inv_scale, y * inv_scale});
            area_.queue_draw();
            return;
        }
        if (annotating_ && toolbar_->active_tool().has_value()) {
            const auto tool = *toolbar_->active_tool();
            if (tool == model::ToolType::Text) {
                drawing_ = false;
                return;
            }
            cancel_text_input();
            drawing_ = true;
            const double inv_scale = base_scale_ / zoom_;
            model::DrawCommand cmd;
            cmd.type = tool;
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
            cmd.start = {std::clamp(x * inv_scale, 0.0, static_cast<double>(img_width_)),
                         std::clamp(y * inv_scale, 0.0, static_cast<double>(img_height_))};
            cmd.end = cmd.start;
            if (tool == model::ToolType::Freehand ||
                (tool == model::ToolType::Mosaic &&
                 cmd.mosaic_shape == model::MosaicShape::Brush)) {
                cmd.points.push_back(cmd.start);
            }
            preview_cmd_ = std::move(cmd);
            area_.queue_draw();
            return;
        }

        drawing_ = false;
        pos_x_d_ = static_cast<double>(pos_x_);
        pos_y_d_ = static_cast<double>(pos_y_);
    });
    drag->signal_drag_update().connect([this, drag_raw = drag.get()](double dx, double dy) {
        if (annotating_ && toolbar_->element_mode() && gizmo_.dragging()) {
            double sx = 0.0, sy = 0.0;
            drag_raw->get_start_point(sx, sy);
            const double inv_scale = base_scale_ / zoom_;
            gizmo_.update(model::Point2D{(sx + dx) * inv_scale, (sy + dy) * inv_scale},
                          commands_);
            area_.queue_draw();
            return;
        }
        if (drawing_ && preview_cmd_) {
            double sx = 0.0, sy = 0.0;
            drag_raw->get_start_point(sx, sy);
            const double inv_scale = base_scale_ / zoom_;
            const model::Point2D cur{
                std::clamp((sx + dx) * inv_scale, 0.0, static_cast<double>(img_width_)),
                std::clamp((sy + dy) * inv_scale, 0.0, static_cast<double>(img_height_))};
            preview_cmd_->end = cur;
            if (preview_cmd_->type == model::ToolType::Freehand ||
                (preview_cmd_->type == model::ToolType::Mosaic &&
                 preview_cmd_->mosaic_shape == model::MosaicShape::Brush)) {
                preview_cmd_->points.push_back(cur);
            }
            area_.queue_draw();
            return;
        }

        pos_x_d_ += dx;
        pos_y_d_ += dy;
        const int nx = static_cast<int>(std::lround(pos_x_d_));
        const int ny = static_cast<int>(std::lround(pos_y_d_));
        if (nx != pos_x_ || ny != pos_y_) {
            pos_x_ = nx;
            pos_y_ = ny;
            set_overlay_margins(*this, pos_x_, pos_y_);
        }
    });
    drag->signal_drag_end().connect([this](double, double) {
        if (annotating_ && toolbar_->element_mode() && gizmo_.dragging()) {
            gizmo_.end(commands_);
            area_.queue_draw();
            return;
        }
        if (drawing_ && preview_cmd_) {
            if (cmd_cursor_ < commands_.size()) {
                commands_.erase(commands_.begin() + static_cast<std::ptrdiff_t>(cmd_cursor_),
                                commands_.end());
            }
            commands_.push_back(std::move(*preview_cmd_));
            cmd_cursor_ = commands_.size();
            preview_cmd_.reset();
            drawing_ = false;
            update_undo_redo_state();
            area_.queue_draw();
        }
    });
    area_.add_controller(drag);

    // 滚轮以鼠标位置为中心缩放；按住 Ctrl + 滚轮调节透明度
    auto scroll = Gtk::EventControllerScroll::create();
    scroll->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
    scroll->signal_scroll().connect(
        [this, scroll_raw = scroll.get()](double, double dy) -> bool {
            const auto state = scroll_raw->get_current_event_state();
            const bool ctrl =
                (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
            if (annotating_ && toolbar_->active_tool().has_value() && !drawing_ &&
                !gizmo_.dragging()) {
                // 编辑模式下滚轮调整画笔粗细（Snipaste 同）
                toolbar_->adjust_size(dy < 0 ? 1 : -1);
                area_.queue_draw();
                return true;
            }
            if (ctrl) {
                opacity_ = std::clamp(opacity_ - dy * 0.08, 0.15, 1.0);
                area_.queue_draw();
            } else {
                const double old_w = std::max(1.0, (img_width_ / base_scale_) * zoom_);
                const double old_h = std::max(1.0, (img_height_ / base_scale_) * zoom_);
                const double factor = (dy < 0) ? 1.1 : (1.0 / 1.1);
                const double new_zoom = std::clamp(zoom_ * factor, 0.2, 5.0);
                if (std::abs(new_zoom - zoom_) < 1e-6) {
                    return true;
                }
                const double new_w = std::max(24.0, (img_width_ / base_scale_) * new_zoom);
                const double new_h = std::max(24.0, (img_height_ / base_scale_) * new_zoom);

                const double anchor_x = has_mouse_ ? mouse_x_ : (old_w * 0.5);
                const double anchor_y = has_mouse_ ? mouse_y_ : (old_h * 0.5);
                pos_x_d_ -= anchor_x * (new_w - old_w) / old_w;
                pos_y_d_ -= anchor_y * (new_h - old_h) / old_h;
                if (has_mouse_) {
                    mouse_x_ *= new_w / old_w;
                    mouse_y_ *= new_h / old_h;
                }

                pos_x_ = static_cast<int>(std::lround(pos_x_d_));
                pos_y_ = static_cast<int>(std::lround(pos_y_d_));
                zoom_ = new_zoom;
                set_overlay_margins(*this, pos_x_, pos_y_);
                update_size();
                area_.queue_draw();
            }
            return true;
        },
        false);
    area_.add_controller(scroll);

    // 左键文字输入、中键关闭、右键弹出操作菜单
    auto click = Gtk::GestureClick::create();
    click->set_button(0);
    click->signal_pressed().connect([this, click_raw = click.get()](int, double x, double y) {
        const guint btn = click_raw->get_current_button();
        if (eyedropper_active_ && btn == GDK_BUTTON_PRIMARY) {
            if (auto surf = ensure_surface()) {
                surf->flush();
                const double inv_scale = base_scale_ / zoom_;
                const int px = std::clamp(static_cast<int>(std::lround(x * inv_scale)),
                                          0, surf->get_width() - 1);
                const int py = std::clamp(static_cast<int>(std::lround(y * inv_scale)),
                                          0, surf->get_height() - 1);
                const std::uint8_t* data = surf->get_data();
                if (data) {
                    const std::uint8_t* p = data + static_cast<std::size_t>(py) * surf->get_stride() + px * 4;
                    toolbar_->set_custom_color({p[2] / 255.0, p[1] / 255.0, p[0] / 255.0, 1.0});
                }
            }
            eyedropper_active_ = false;
            area_.set_cursor(
                (annotating_ && toolbar_->active_tool().has_value()) ? "crosshair" : "default");
            return;
        }
        if (btn == GDK_BUTTON_PRIMARY && annotating_ &&
            toolbar_->element_mode()) {
            // 元素编辑模式下左键点击仅用于选择（拖拽由 gesture drag 处理）
            return;
        }
        if (btn == GDK_BUTTON_PRIMARY && annotating_ &&
            toolbar_->active_tool() == model::ToolType::Text) {
            start_text_input(x, y);
        } else if (btn == GDK_BUTTON_MIDDLE) {
            if (manager_) {
                manager_->remove_pin(id_);
            } else {
                close();
            }
        } else if (btn == GDK_BUTTON_SECONDARY) {
            Gdk::Rectangle rect(static_cast<int>(std::lround(x)),
                               static_cast<int>(std::lround(y)),
                               1, 1);
            context_menu_.set_pointing_to(rect);
            context_menu_.popup();
        }
    });
    area_.add_controller(click);

    // 快捷键：标注模式下 Esc 退出工具栏，否则销毁；Ctrl+Z/Y 撤销重做；Ctrl+C 复制；P 穿透
    auto key = Gtk::EventControllerKey::create();
    key->signal_key_pressed().connect(
        [this](guint keyval, guint, Gdk::ModifierType state) -> bool {
            if (active_text_entry_) {
                return false;
            }
            const bool ctrl =
                (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
            const bool shift =
                (state & Gdk::ModifierType::SHIFT_MASK) == Gdk::ModifierType::SHIFT_MASK;

            // WASD 精细定位：元素模式下平移选中标注，否则微调贴图位置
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
            if (plain && !drawing_ && !gizmo_.dragging() && (nudge_x != 0.0 || nudge_y != 0.0)) {
                const double step = shift ? 10.0 : 1.0;
                if (annotating_ && toolbar_->element_mode() && gizmo_.has_selection() &&
                    gizmo_.selected_index().has_value()) {
                    // 平移选中标注元素（命令坐标 = 图像像素）
                    const auto idx = *gizmo_.selected_index();
                    if (idx < commands_.size()) {
                        gizmo_.begin(commands_, cmd_cursor_, commands_[idx].start);
                        gizmo_.update(model::Point2D{commands_[idx].start.x + nudge_x * step,
                                                     commands_[idx].start.y + nudge_y * step},
                                      commands_);
                        gizmo_.end(commands_);
                    }
                } else {
                    // 微调贴图在屏幕上的位置；若处于多选高亮状态则整体移动
                    const int ddx = static_cast<int>(nudge_x * step);
                    const int ddy = static_cast<int>(nudge_y * step);
                    if (manager_ && manager_->any_highlighted()) {
                        manager_->move_highlighted(ddx, ddy);
                    } else {
                        move_by(ddx, ddy);
                    }
                }
                area_.queue_draw();
                return true;
            }

            // 数字 1-6：图像变换（旋转/翻转/灰度/反色），仅非标注态
            if (!annotating_ && plain && !shift && keyval >= GDK_KEY_1 && keyval <= GDK_KEY_6) {
                transform_image(static_cast<int>(keyval - GDK_KEY_0));
                return true;
            }
            // 空格：显示/隐藏标注工具条
            if (keyval == GDK_KEY_space && !ctrl) {
                set_annotating(!annotating_);
                return true;
            }
            // 方向键：非编辑态微调贴图位置 1px
            if (plain && !annotating_ && !drawing_ && !gizmo_.dragging()) {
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
                if (adx != 0 || ady != 0) {
                    if (manager_ && manager_->any_highlighted()) {
                        manager_->move_highlighted(adx, ady);
                    } else {
                        move_by(adx, ady);
                    }
                    area_.queue_draw();
                    return true;
                }
            }

            // `[` / `]`：编辑模式下调整画笔粗细（Snipaste 同）
            if (keyval == GDK_KEY_bracketleft || keyval == GDK_KEY_bracketright) {
                if (annotating_ && toolbar_->active_tool().has_value() && !drawing_ &&
                    !gizmo_.dragging()) {
                    toolbar_->adjust_size(keyval == GDK_KEY_bracketleft ? -1 : 1);
                    area_.queue_draw();
                    return true;
                }
            }

            // Ctrl+A：选中（高亮）所有可见贴图；方向键整体移动，Delete 关闭
            if (ctrl && !annotating_ && (keyval == GDK_KEY_a || keyval == GDK_KEY_A)) {
                if (manager_) {
                    manager_->set_all_highlighted(true);
                } else {
                    set_highlighted(true);
                }
                return true;
            }
            // Delete：关闭所有高亮贴图
            if (!annotating_ && manager_ && manager_->any_highlighted() &&
                (keyval == GDK_KEY_Delete || keyval == GDK_KEY_BackSpace)) {
                manager_->close_highlighted();
                return true;
            }

            if (keyval == GDK_KEY_Escape) {
                if (!annotating_ && manager_ && manager_->any_highlighted()) {
                    // 多选态下 Esc 先清除高亮
                    manager_->set_all_highlighted(false);
                    return true;
                }
                if (shift) {
                    // Shift+Esc：直接销毁贴图
                    if (manager_) {
                        manager_->remove_pin(id_);
                    } else {
                        close();
                    }
                    return true;
                }
                if (annotating_ && toolbar_->element_mode() && gizmo_.has_selection()) {
                    gizmo_.clear_selection();
                    area_.queue_draw();
                    return true;
                }
                if (annotating_) {
                    bake_annotations_and_close_toolbar();
                    return true;
                }
                if (manager_) {
                    manager_->remove_pin(id_);
                } else {
                    close();
                }
                return true;
            }
            if (annotating_ && toolbar_->element_mode() &&
                (keyval == GDK_KEY_Delete || keyval == GDK_KEY_BackSpace) &&
                gizmo_.has_selection()) {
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
            if (annotating_ && ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
                if (gizmo_.undo_edit(commands_)) {
                    area_.queue_draw();
                    return true;
                }
                if (shift) {
                    // Ctrl+Shift+Z：移除所有标注（不可恢复）
                    commands_.clear();
                    cmd_cursor_ = 0;
                    gizmo_.clear_selection();
                } else {
                    if (cmd_cursor_ < commands_.size()) {
                        ++cmd_cursor_;
                    }
                }
                update_undo_redo_state();
                area_.queue_draw();
                return true;
            }
            if (annotating_ && ctrl && (keyval == GDK_KEY_y || keyval == GDK_KEY_Y)) {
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
            if (ctrl && (keyval == GDK_KEY_c || keyval == GDK_KEY_C)) {
                if (annotating_) {
                    commit_text_input();
                    auto exported = export_annotated_surface();
                    if (exported) {
                        auto png = services::encode_surface_to_png(exported);
                        services::copy_png_to_clipboard(png);
                        replace_surface(std::move(exported), std::move(png));
                    }
                    commands_.clear();
                    cmd_cursor_ = 0;
                    update_undo_redo_state();
                    annotating_ = false;
                    toolbar_->set_visible(false);
                    area_.set_cursor("default");
                    update_size();
                } else {
                    if (png_bytes_.empty()) {
                        if (auto surf = ensure_surface()) {
                            png_bytes_ = services::encode_surface_to_png(surf);
                        }
                    }
                    services::copy_png_to_clipboard(png_bytes_);
                }
                return true;
            }
            // Ctrl+W / Ctrl+S：关闭 / 保存贴图
            if (ctrl && (keyval == GDK_KEY_w || keyval == GDK_KEY_W)) {
                if (annotating_) {
                    bake_annotations_and_close_toolbar();
                }
                if (manager_) {
                    manager_->remove_pin(id_);
                } else {
                    close();
                }
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_s || keyval == GDK_KEY_S)) {
                if (annotating_) {
                    bake_annotations_and_close_toolbar();
                }
                save_to_file_dialog();
                return true;
            }
            // Ctrl+V：以剪贴板内容替换贴图
            if (ctrl && (keyval == GDK_KEY_v || keyval == GDK_KEY_V)) {
                if (annotating_) {
                    cancel_text_input();
                }
                replace_from_clipboard();
                return true;
            }
            if (keyval == GDK_KEY_p || keyval == GDK_KEY_P) {
                if (!annotating_) {
                    set_passthrough(!passthrough_);
                    return true;
                }
            }
            return false;
        },
        false);
    add_controller(key);
}

PinWindow::~PinWindow() {
    context_menu_.unparent();
}

void PinWindow::setup_context_menu() {
    // 自定义右键菜单：GtkPopoverMenu 对 GMenuItem 的 icon 属性支持不稳定，
    // 这里直接构造带图标按钮的 Popover，保证图标一定显示。
    auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
    box->set_margin(4);

    struct ItemDef {
        const char* label;
        const char* icon_file;
        const char* accel;
        std::function<void()> action;
        bool separator_before = false;
    };
    const std::vector<ItemDef> items = {
        {_("Annotate"), "menu-annotate.svg", "Space",
         [this]() { set_annotating(!annotating_); }},
        {_("Recognize Text"), "menu-ocr.svg", nullptr,
         [this]() {
             if (manager_ && manager_->callbacks().on_ocr) {
                 if (auto surf = export_annotated_surface()) {
                     manager_->callbacks().on_ocr(std::move(surf));
                 }
             }
         }},
        {_("Copy Image"), "menu-copy.svg", "Ctrl+C",
         [this]() {
             if (annotating_) {
                 commit_text_input();
                 if (auto exported = export_annotated_surface()) {
                     auto png = services::encode_surface_to_png(exported);
                     services::copy_png_to_clipboard(png);
                     return;
                 }
             }
             if (png_bytes_.empty()) {
                 if (auto surf = ensure_surface()) {
                     png_bytes_ = services::encode_surface_to_png(surf);
                 }
             }
             services::copy_png_to_clipboard(png_bytes_);
         },
         true},
        {_("Save As..."), "menu-save.svg", "Ctrl+S", [this]() { save_to_file_dialog(); }},
        {_("Replace from Clipboard"), "menu-paste.svg", "Ctrl+V",
         [this]() { replace_from_clipboard(); }},
        {_("Clear Annotations"), "menu-clear.svg", "Ctrl+Shift+Z",
         [this]() {
             if (annotating_) {
                 commit_text_input();
             }
             commands_.clear();
             cmd_cursor_ = 0;
             gizmo_.clear_selection();
             preview_cmd_.reset();
             update_undo_redo_state();
             area_.queue_draw();
         }},
        {_("Rotate Clockwise"), "menu-rotate-cw.svg", "1",
         [this]() { transform_image(1); }, true},
        {_("Rotate Counterclockwise"), "menu-rotate-ccw.svg", "2",
         [this]() { transform_image(2); }},
        {_("Flip Horizontal"), "menu-flip-h.svg", "3",
         [this]() { transform_image(3); }},
        {_("Flip Vertical"), "menu-flip-v.svg", "4",
         [this]() { transform_image(4); }},
        {_("Grayscale"), "menu-grayscale.svg", "5",
         [this]() { transform_image(5); }},
        {_("Invert Colors"), "menu-invert.svg", "6",
         [this]() { transform_image(6); }},
        {_("Click-through"), "menu-passthrough.svg", "P",
         [this]() { set_passthrough(!passthrough_); }, true},
        {_("Hide Pin"), "menu-hide.svg", nullptr,
         [this]() { hide(); }},
        {_("Close Pin"), "menu-close.svg", "Esc",
         [this]() {
             if (manager_) {
                 manager_->remove_pin(id_);
             } else {
                 close();
             }
         }},
    };

    for (const auto& def : items) {
        if (def.separator_before) {
            box->append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::HORIZONTAL));
        }

        auto* btn = Gtk::make_managed<Gtk::Button>();
        auto* row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        row->set_margin_start(4);
        row->set_margin_end(4);

        // 使用项目自带 SVG 绘制图标，完全不依赖系统图标主题
        auto* icon = Gtk::make_managed<Gtk::DrawingArea>();
        icon->set_content_width(16);
        icon->set_content_height(16);
        icon->set_halign(Gtk::Align::CENTER);
        icon->set_valign(Gtk::Align::CENTER);
        const std::string icon_path = resolve_icon_path(def.icon_file);
        // 图标作为 alpha mask 渲染，颜色取自控件前景色，自动适配深色/浅色主题
        icon->set_draw_func([this, icon, icon_path](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
            if (icon_path.empty()) {
                return;
            }
            GError* err = nullptr;
            RsvgHandle* handle = rsvg_handle_new_from_file(icon_path.c_str(), &err);
            if (err) {
                g_error_free(err);
            }
            if (!handle) {
                return;
            }

            const int scale_factor = 2;
            auto mask = Cairo::ImageSurface::create(
                Cairo::Surface::Format::ARGB32, w * scale_factor, h * scale_factor);
            auto mcr = Cairo::Context::create(mask);
            RsvgRectangle viewport{0.0, 0.0, static_cast<double>(w * scale_factor),
                                   static_cast<double>(h * scale_factor)};
            rsvg_handle_render_document(handle, mcr->cobj(), &viewport, nullptr);
            g_object_unref(handle);

            const Gdk::RGBA fg = icon->get_color();
            cr->save();
            cr->set_source_rgba(fg.get_red(), fg.get_green(), fg.get_blue(), fg.get_alpha());
            cr->scale(1.0 / scale_factor, 1.0 / scale_factor);
            cr->mask(mask, 0.0, 0.0);
            cr->restore();
        });
        row->append(*icon);

        auto* label_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 12);
        label_box->set_hexpand(true);
        auto* label = Gtk::make_managed<Gtk::Label>(def.label);
        label->set_halign(Gtk::Align::START);
        label->set_hexpand(true);
        label_box->append(*label);
        if (def.accel) {
            auto* accel_label = Gtk::make_managed<Gtk::Label>(def.accel);
            accel_label->add_css_class("dim-label");
            accel_label->set_halign(Gtk::Align::END);
            accel_label->set_hexpand(false);
            label_box->append(*accel_label);
        }
        row->append(*label_box);
        btn->set_child(*row);
        btn->set_css_classes({"flat"});
        btn->signal_clicked().connect([this, action = def.action]() {
            context_menu_.popdown();
            action();
        });
        box->append(*btn);
    }

    context_menu_.set_child(*box);
    context_menu_.set_parent(area_);
    context_menu_.set_has_arrow(false);
}

void PinWindow::set_annotating(bool enabled) {
    if (enabled == annotating_) {
        return;
    }
    if (enabled) {
        annotating_ = true;
        toolbar_->set_visible(true);
        area_.set_cursor(toolbar_->active_tool().has_value() ? "crosshair" : "default");
        update_size();
    } else {
        bake_annotations_and_close_toolbar();
    }
}

void PinWindow::bake_annotations_and_close_toolbar() {
    commit_text_input();
    if (cmd_cursor_ > 0) {
        if (auto exported = export_annotated_surface()) {
            replace_surface(std::move(exported));
        }
    }
    commands_.clear();
    cmd_cursor_ = 0;
    gizmo_.clear_selection();
    preview_cmd_.reset();
    drawing_ = false;
    update_undo_redo_state();
    annotating_ = false;
    if (toolbar_) {
        toolbar_->set_visible(false);
    }
    area_.set_cursor("default");
    update_size();
    area_.queue_draw();
}

Cairo::RefPtr<Cairo::ImageSurface> PinWindow::export_annotated_surface() {
    auto surf = ensure_surface();
    if (!surf) {
        return {};
    }
    if (cmd_cursor_ == 0) {
        return surf;
    }
    auto out = Cairo::ImageSurface::create(
        Cairo::Surface::Format::ARGB32, surf->get_width(), surf->get_height());
    auto cr = Cairo::Context::create(out);
    cr->set_operator(Cairo::Context::Operator::SOURCE);
    cr->set_source(surf, 0.0, 0.0);
    cr->paint();
    cr->set_operator(Cairo::Context::Operator::OVER);
    for (std::size_t i = 0; i < cmd_cursor_; ++i) {
        render_draw_command(cr, surf, commands_[i], 0.0, 0.0, 0.0, 0.0);
    }
    return out;
}

void PinWindow::save_to_file_dialog(Cairo::RefPtr<Cairo::ImageSurface> custom_surface) {
    auto surf = custom_surface ? std::move(custom_surface) : export_annotated_surface();
    if (!surf) {
        return;
    }
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title(_("Save as PNG"));
    dialog->set_initial_name("statue_pin_" + std::to_string(id_) + ".png");

    auto filter = Gtk::FileFilter::create();
    filter->set_name(_("PNG Images (*.png)"));
    filter->add_mime_type("image/png");
    auto filters = Gio::ListStore<Gtk::FileFilter>::create();
    filters->append(filter);
    dialog->set_filters(filters);

    dialog->save(*this, [dialog, surf](const Glib::RefPtr<Gio::AsyncResult>& res) {
        try {
            auto file = dialog->save_finish(res);
            if (file) {
                const std::string path = file->get_path();
                if (!path.empty()) {
                    surf->write_to_png(path);
                }
            }
        } catch (const Glib::Error&) {
            // 用户取消保存对话框时忽略
        }
    });
}

void PinWindow::transform_image(int op) {
    // 变换前先把标注烘焙进图像并退出标注态，避免命令坐标与旋转后的坐标系错位
    if (annotating_) {
        bake_annotations_and_close_toolbar();
    }
    auto src = ensure_surface();
    if (!src) {
        return;
    }
    switch (op) {
        case 1:
            replace_surface(rotate_surface_90(src, true));
            break;
        case 2:
            replace_surface(rotate_surface_90(src, false));
            break;
        case 3:
            replace_surface(flip_surface(src, true));
            break;
        case 4:
            replace_surface(flip_surface(src, false));
            break;
        case 5:
            replace_surface(map_pixels(src, true, false));
            break;
        case 6:
            replace_surface(map_pixels(src, false, true));
            break;
        default:
            break;
    }
}

void PinWindow::replace_from_clipboard() {
    auto png = services::read_png_from_clipboard();
    if (!png.has_value()) {
        return;
    }
    auto surf = services::decode_png_to_surface(*png);
    if (!surf) {
        return;
    }
    if (annotating_) {
        bake_annotations_and_close_toolbar();
    }
    replace_surface(std::move(surf), std::move(*png));
}

void PinWindow::replace_surface(Cairo::RefPtr<Cairo::ImageSurface> surface,
                                std::vector<std::uint8_t> png_bytes) {
    if (!surface) {
        return;
    }
    surface_ = std::move(surface);
    png_bytes_ = png_bytes.empty() ? services::encode_surface_to_png(surface_) : std::move(png_bytes);
    img_width_ = surface_->get_width();
    img_height_ = surface_->get_height();
    last_used_ = std::chrono::steady_clock::now();
    if (manager_) {
        manager_->enforce_lru(id_);
    }
    update_size();
    area_.queue_draw();
}

std::size_t PinWindow::decoded_bytes() const noexcept {
    if (!surface_) {
        return 0;
    }
    return static_cast<std::size_t>(surface_->get_stride()) * surface_->get_height();
}

void PinWindow::evict_decoded_surface() {
    surface_.reset();
}

void PinWindow::set_passthrough(bool enabled) {
    passthrough_ = enabled;
    set_overlay_passthrough(*this, enabled);
    set_overlay_keyboard_mode(*this, enabled ? KeyboardMode::None : KeyboardMode::OnDemand);
    area_.queue_draw();
}

void PinWindow::set_highlighted(bool highlighted) {
    if (highlighted_ == highlighted) {
        return;
    }
    highlighted_ = highlighted;
    area_.queue_draw();
}

void PinWindow::move_by(int dx, int dy) {
    if (dx == 0 && dy == 0) {
        return;
    }
    pos_x_ += dx;
    pos_y_ += dy;
    pos_x_d_ = static_cast<double>(pos_x_);
    pos_y_d_ = static_cast<double>(pos_y_);
    set_overlay_margins(*this, pos_x_, pos_y_);
    area_.queue_draw();
}

Cairo::RefPtr<Cairo::ImageSurface> PinWindow::ensure_surface() {
    last_used_ = std::chrono::steady_clock::now();
    if (!surface_ && !png_bytes_.empty()) {
        surface_ = services::decode_png_to_surface(png_bytes_);
        if (surface_) {
            img_width_ = surface_->get_width();
            img_height_ = surface_->get_height();
        }
        if (manager_) {
            manager_->enforce_lru(id_);
        }
    }
    return surface_;
}

void PinWindow::update_size() {
    const int w = std::max(24, static_cast<int>(std::lround((img_width_ / base_scale_) * zoom_)));
    const int h = std::max(24, static_cast<int>(std::lround((img_height_ / base_scale_) * zoom_)));
    area_.set_content_width(w);
    area_.set_content_height(h);

    if (annotating_ && toolbar_ && toolbar_->get_visible()) {
        int min_w = 0, nat_w = 0, min_h = 0, nat_h = 0;
        int ignore1 = 0, ignore2 = 0;
        toolbar_->measure(Gtk::Orientation::HORIZONTAL, -1, min_w, nat_w, ignore1, ignore2);
        const int tb_w = std::max(min_w, nat_w);
        toolbar_->measure(Gtk::Orientation::VERTICAL, tb_w, min_h, nat_h, ignore1, ignore2);
        const int tb_h = std::max(min_h, nat_h);
        set_default_size(std::max(w, tb_w), h + 6 + tb_h);
    } else {
        set_default_size(w, h);
    }
}

void PinWindow::update_undo_redo_state() {
    if (toolbar_) {
        toolbar_->set_undo_redo_sensitive(cmd_cursor_ > 0, cmd_cursor_ < commands_.size());
    }
}

void PinWindow::start_text_input(double widget_x, double widget_y) {
    commit_text_input();
    // 临时降至 Top 层，避免 Overlay 贴图遮挡 KWin/fcitx5 IME 候选词窗口
    set_overlay_layer(*this, Layer::Top);
    const double inv_scale = base_scale_ / zoom_;
    text_anchor_ = {std::clamp(widget_x * inv_scale, 0.0, static_cast<double>(img_width_)),
                    std::clamp(widget_y * inv_scale, 0.0, static_cast<double>(img_height_))};
    text_entry_x_ = widget_x;
    text_entry_y_ = widget_y;

    active_text_entry_ = Gtk::make_managed<Gtk::Entry>();
    active_text_entry_->set_placeholder_text(_("Enter text"));
    active_text_entry_->set_width_chars(16);
    canvas_overlay_.add_overlay(*active_text_entry_);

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

void PinWindow::commit_text_input() {
    if (!active_text_entry_) {
        return;
    }
    const std::string text = active_text_entry_->get_text();
    canvas_overlay_.remove_overlay(*active_text_entry_);
    active_text_entry_ = nullptr;
    set_overlay_layer(*this, Layer::Overlay);

    if (!text.empty()) {
        model::DrawCommand cmd;
        cmd.type = model::ToolType::Text;
        cmd.color = toolbar_->active_color();
        cmd.start = text_anchor_;
        cmd.text = text;
        cmd.font_size = toolbar_->font_size() * (base_scale_ / zoom_);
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

void PinWindow::cancel_text_input() {
    if (!active_text_entry_) {
        return;
    }
    canvas_overlay_.remove_overlay(*active_text_entry_);
    active_text_entry_ = nullptr;
    set_overlay_layer(*this, Layer::Overlay);
}

void PinWindow::on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height) {
    auto surf = ensure_surface();
    if (!surf) {
        return;
    }

    cr->save();
    cr->set_operator(Cairo::Context::Operator::SOURCE);
    cr->scale(zoom_ / base_scale_, zoom_ / base_scale_);
    cr->set_source(surf, 0.0, 0.0);
    cr->paint_with_alpha(opacity_);
    cr->restore();

    if (cmd_cursor_ > 0 || preview_cmd_) {
        cr->save();
        cr->rectangle(0, 0, width, height);
        cr->clip();
        cr->scale(zoom_ / base_scale_, zoom_ / base_scale_);
        for (std::size_t i = 0; i < cmd_cursor_; ++i) {
            render_draw_command(cr, surf, commands_[i], 0.0, 0.0, 0.0, 0.0);
        }
        if (preview_cmd_) {
            render_draw_command(cr, surf, *preview_cmd_, 0.0, 0.0, 0.0, 0.0);
        }
        // 元素编辑模式：绘制选中框与控制点
        if (annotating_ && toolbar_->element_mode() && gizmo_.has_selection()) {
            const auto idx = gizmo_.selected_index();
            if (idx && *idx < cmd_cursor_ && *idx < commands_.size()) {
                gizmo_.set_view_scale(base_scale_ / zoom_);
                gizmo_.draw(cr, commands_[*idx]);
            }
        }
        cr->restore();
    }

    // 多选高亮：加粗强调边框，覆盖普通边框色
    if (highlighted_) {
        cr->set_source_rgba(1.0, 0.55, 0.18, opacity_);
        cr->set_line_width(2.5);
        cr->rectangle(1.25, 1.25, width - 2.5, height - 2.5);
        cr->stroke();
    }
    // 细边框提示置顶贴图边界（穿透模式下改为虚线琥珀色提示）
    if (passthrough_) {
        cr->save();
        cr->set_source_rgba(1.0, 0.72, 0.18, 0.75 * opacity_);
        cr->set_line_width(1.5);
        cr->set_dash(std::vector<double>{5.0, 4.0}, 0.0);
        cr->rectangle(0.75, 0.75, width - 1.5, height - 1.5);
        cr->stroke();
        cr->restore();
    } else {
        cr->set_source_rgba(0.25, 0.72, 1.0, 0.85 * opacity_);
        cr->set_line_width(1.5);
        cr->rectangle(0.75, 0.75, width - 1.5, height - 1.5);
        cr->stroke();
    }
}

PinManager::PinManager(std::size_t max_decoded_bytes)
    : max_decoded_bytes_(max_decoded_bytes) {}

PinWindow* PinManager::create_pin(Cairo::RefPtr<Cairo::ImageSurface> surface,
                                  std::vector<std::uint8_t> png_bytes,
                                  double scale,
                                  int x,
                                  int y) {
    if (png_bytes.empty() && surface) {
        png_bytes = services::encode_surface_to_png(surface);
    }
    if (!surface && !png_bytes.empty()) {
        surface = services::decode_png_to_surface(png_bytes);
    }
    if (!surface) {
        return nullptr;
    }

    const std::uint64_t id = next_id_++;
    auto pin = std::make_unique<PinWindow>(
        id, std::move(png_bytes), std::move(surface), scale, x, y, this);
    PinWindow* raw = pin.get();
    pins_.push_back(std::move(pin));
    enforce_lru(id);
    if (visible_) {
        raw->present();
    }
    return raw;
}

void PinManager::remove_pin(std::uint64_t id) {
    auto it = std::find_if(pins_.begin(), pins_.end(), [id](const auto& p) {
        return p->id() == id;
    });
    if (it != pins_.end()) {
        (*it)->close();
        pins_.erase(it);
    }
}

void PinManager::toggle_visibility() {
    visible_ = !visible_;
    for (auto& p : pins_) {
        if (visible_) {
            p->present();
        } else {
            p->hide();
        }
    }
}

void PinManager::toggle_passthrough() {
    bool any_passthrough = false;
    for (const auto& p : pins_) {
        if (p->passthrough()) {
            any_passthrough = true;
            break;
        }
    }
    const bool target = !any_passthrough;
    for (auto& p : pins_) {
        p->set_passthrough(target);
        if (!target && visible_) {
            p->present();
        }
        p->queue_draw();
    }
}

void PinManager::close_all() {
    for (auto& p : pins_) {
        p->close();
    }
    pins_.clear();
}

void PinManager::set_all_highlighted(bool highlighted) {
    for (auto& p : pins_) {
        p->set_highlighted(highlighted);
    }
}

bool PinManager::any_highlighted() const noexcept {
    return std::any_of(pins_.begin(), pins_.end(),
                       [](const auto& p) { return p->highlighted(); });
}

void PinManager::move_highlighted(int dx, int dy) {
    for (auto& p : pins_) {
        if (p->highlighted()) {
            p->move_by(dx, dy);
        }
    }
}

void PinManager::close_highlighted() {
    // 延迟到空闲期销毁：调用方可能正处于某个贴图（含 self）的按键处理栈中，
    // 同步删除会造成 use-after-free
    Glib::signal_idle().connect_once([this]() {
        pins_.erase(std::remove_if(pins_.begin(), pins_.end(),
                                   [](const auto& p) {
                                       if (!p->highlighted()) {
                                           return false;
                                       }
                                       p->close();
                                       return true;
                                   }),
                    pins_.end());
    });
}

std::size_t PinManager::total_decoded_bytes() const noexcept {
    std::size_t sum = 0;
    for (const auto& p : pins_) {
        sum += p->decoded_bytes();
    }
    return sum;
}

void PinManager::enforce_lru(std::uint64_t keep_id) {
    while (total_decoded_bytes() > max_decoded_bytes_) {
        PinWindow* victim = nullptr;
        for (const auto& p : pins_) {
            if (p->id() == keep_id || p->decoded_bytes() == 0) {
                continue;
            }
            if (!victim || p->last_used() < victim->last_used()) {
                victim = p.get();
            }
        }
        if (!victim) {
            break;
        }
        victim->evict_decoded_surface();
    }
}

}  // namespace statue::overlay
