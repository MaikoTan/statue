#include "overlay/editor.hpp"

#include "overlay/layer_surface.hpp"
#include "util/i18n.hpp"

#include <gdk/gdkkeysyms.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>

#include <algorithm>
#include <cmath>

namespace statue::overlay {

EditorWindow::EditorWindow(Cairo::RefPtr<Cairo::ImageSurface> image,
                           double scale,
                           Callbacks callbacks)
    : doc_(std::move(image))
    , scale_(scale > 0.0 ? scale : 1.0)
    , callbacks_(std::move(callbacks)) {
    set_decorated(false);
    set_name("statue-editor");

    LayerConfig cfg;
    cfg.ns = "statue-editor";
    cfg.anchor_top = false;
    cfg.anchor_bottom = false;
    cfg.anchor_left = false;
    cfg.anchor_right = false;
    cfg.keyboard_mode = KeyboardMode::OnDemand;
    configure_overlay_window(*this, cfg);

    ensure_toolbar_css(get_display());

    const int logical_w = std::max(1, static_cast<int>(std::lround(doc_.width() / scale_)));
    const int logical_h = std::max(1, static_cast<int>(std::lround(doc_.height() / scale_)));
    canvas_.set_content_width(logical_w);
    canvas_.set_content_height(logical_h);
    canvas_.set_halign(Gtk::Align::CENTER);
    canvas_.set_draw_func(sigc::mem_fun(*this, &EditorWindow::on_draw));

    canvas_overlay_.set_child(canvas_);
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
    tcb.on_tool_changed = [this]() { commit_text_input(); };
    tcb.on_undo = [this]() {
        if (doc_.undo()) {
            update_undo_redo_state();
            canvas_.queue_draw();
        }
    };
    tcb.on_redo = [this]() {
        if (doc_.redo()) {
            update_undo_redo_state();
            canvas_.queue_draw();
        }
    };
    tcb.on_ocr = [this]() {
        commit_text_input();
        auto exported = doc_.export_surface();
        auto cb = callbacks_.on_ocr;
        if (cb) {
            cb(std::move(exported));
        }
        close();
    };
    tcb.on_pin = [this]() {
        commit_text_input();
        auto exported = doc_.export_surface();
        auto cb = callbacks_.on_pin;
        if (cb) {
            cb(std::move(exported));
        }
        close();
    };
    tcb.on_save = [this]() {
        commit_text_input();
        auto exported = doc_.export_surface();
        auto cb = callbacks_.on_save;
        if (cb) {
            cb(std::move(exported));
        }
        close();
    };
    tcb.on_copy = [this]() {
        commit_text_input();
        auto exported = doc_.export_surface();
        auto cb = callbacks_.on_copy;
        if (cb) {
            cb(std::move(exported));
        }
        close();
    };
    tcb.on_close = [this]() {
        cancel_text_input();
        auto cb = callbacks_.on_cancel;
        close();
        if (cb) {
            cb();
        }
    };

    toolbar_ = Gtk::make_managed<AnnotationToolbar>(false, std::move(tcb));
    toolbar_->set_halign(Gtk::Align::END);

    root_box_.set_margin(8);
    root_box_.append(canvas_overlay_);
    root_box_.append(*toolbar_);
    set_child(root_box_);

    // 画布拖拽：绘制矢量标注
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_begin().connect([this](double x, double y) {
        const auto tool = toolbar_->active_tool();
        if (!tool.has_value() || *tool == model::ToolType::Text) {
            return;
        }
        cancel_text_input();
        drawing_ = true;
        model::DrawCommand cmd;
        cmd.type = *tool;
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
        cmd.start = {x * scale_, y * scale_};
        cmd.end = cmd.start;
        if (*tool == model::ToolType::Freehand ||
            (*tool == model::ToolType::Mosaic &&
             cmd.mosaic_shape == model::MosaicShape::Brush)) {
            cmd.points.push_back(cmd.start);
        }
        preview_cmd_ = std::move(cmd);
        canvas_.queue_draw();
    });
    drag->signal_drag_update().connect([this, drag_raw = drag.get()](double dx, double dy) {
        if (!drawing_ || !preview_cmd_) {
            return;
        }
        double sx = 0.0, sy = 0.0;
        drag_raw->get_start_point(sx, sy);
        const model::Point2D cur{(sx + dx) * scale_, (sy + dy) * scale_};
        preview_cmd_->end = cur;
        if (preview_cmd_->type == model::ToolType::Freehand) {
            preview_cmd_->points.push_back(cur);
        }
        canvas_.queue_draw();
    });
    drag->signal_drag_end().connect([this](double, double) {
        if (drawing_ && preview_cmd_) {
            doc_.push_command(std::move(*preview_cmd_));
            preview_cmd_.reset();
            drawing_ = false;
            update_undo_redo_state();
            canvas_.queue_draw();
        }
    });
    canvas_.add_controller(drag);

    // 文字工具点击输入
    auto click = Gtk::GestureClick::create();
    click->set_button(GDK_BUTTON_PRIMARY);
    click->signal_pressed().connect([this](int, double x, double y) {
        if (toolbar_->active_tool() == model::ToolType::Text) {
            start_text_input(x, y);
        }
    });
    canvas_.add_controller(click);

    // 快捷键：Ctrl+Z/Y 撤销重做，Ctrl+C/Enter 完成，Esc 取消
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

            if (keyval == GDK_KEY_Escape) {
                auto cb = callbacks_.on_cancel;
                close();
                if (cb) {
                    cb();
                }
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
                const bool changed = shift ? doc_.redo() : doc_.undo();
                if (changed) {
                    update_undo_redo_state();
                    canvas_.queue_draw();
                }
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_y || keyval == GDK_KEY_Y)) {
                if (doc_.redo()) {
                    update_undo_redo_state();
                    canvas_.queue_draw();
                }
                return true;
            }
            if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
                (ctrl && (keyval == GDK_KEY_c || keyval == GDK_KEY_C))) {
                commit_text_input();
                auto exported = doc_.export_surface();
                auto cb = callbacks_.on_copy;
                if (cb) {
                    cb(std::move(exported));
                }
                close();
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_s || keyval == GDK_KEY_S)) {
                commit_text_input();
                auto exported = doc_.export_surface();
                auto cb = callbacks_.on_save;
                if (cb) {
                    cb(std::move(exported));
                }
                close();
                return true;
            }
            return false;
        },
        false);
    add_controller(key);
}

void EditorWindow::on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int, int) {
    cr->save();
    cr->scale(1.0 / scale_, 1.0 / scale_);
    doc_.render_to(cr, preview_cmd_ ? &*preview_cmd_ : nullptr);
    cr->restore();
}

void EditorWindow::start_text_input(double doc_x, double doc_y) {
    commit_text_input();
    text_anchor_ = {doc_x * scale_, doc_y * scale_};
    text_entry_x_ = doc_x;
    text_entry_y_ = doc_y;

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

void EditorWindow::commit_text_input() {
    if (!active_text_entry_) {
        return;
    }
    const std::string text = active_text_entry_->get_text();
    canvas_overlay_.remove_overlay(*active_text_entry_);
    active_text_entry_ = nullptr;

    if (!text.empty()) {
        model::DrawCommand cmd;
        cmd.type = model::ToolType::Text;
        cmd.color = toolbar_->active_color();
        cmd.start = text_anchor_;
        cmd.text = text;
        cmd.font_size = toolbar_->font_size() * scale_;
        doc_.push_command(std::move(cmd));
        update_undo_redo_state();
        canvas_.queue_draw();
    }
}

void EditorWindow::cancel_text_input() {
    if (!active_text_entry_) {
        return;
    }
    canvas_overlay_.remove_overlay(*active_text_entry_);
    active_text_entry_ = nullptr;
}

void EditorWindow::update_undo_redo_state() {
    if (toolbar_) {
        toolbar_->set_undo_redo_sensitive(doc_.can_undo(), doc_.can_redo());
    }
}

}  // namespace statue::overlay
