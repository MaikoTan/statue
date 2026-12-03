#include "overlay/editor.hpp"

#include "overlay/layer_surface.hpp"

#include <gdk/gdkkeysyms.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>

#include <algorithm>
#include <array>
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

    // 编辑窗使用 OVERLAY + OnDemand，确保按钮和内联中文 IME 输入正常
    LayerConfig cfg;
    cfg.ns = "statue-editor";
    cfg.anchor_top = false;
    cfg.anchor_bottom = false;
    cfg.anchor_left = false;
    cfg.anchor_right = false;
    cfg.keyboard_mode = KeyboardMode::OnDemand;
    configure_overlay_window(*this, cfg);

    const int logical_w = std::max(1, static_cast<int>(std::lround(doc_.width() / scale_)));
    const int logical_h = std::max(1, static_cast<int>(std::lround(doc_.height() / scale_)));
    canvas_.set_content_width(logical_w);
    canvas_.set_content_height(logical_h);
    canvas_.set_draw_func(sigc::mem_fun(*this, &EditorWindow::on_draw));

    canvas_overlay_.set_child(canvas_);
    text_layer_.set_can_target(false);
    canvas_overlay_.add_overlay(text_layer_);

    setup_toolbar(toolbar_);

    root_box_.set_margin(8);
    root_box_.append(canvas_overlay_);
    root_box_.append(toolbar_);
    set_child(root_box_);

    // 画布拖拽：绘制矩形/椭圆/直线/箭头/自由线/高亮/马赛克
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_begin().connect([this](double x, double y) {
        if (active_tool_ == model::ToolType::Text) {
            return;
        }
        cancel_text_input();
        drawing_ = true;
        model::DrawCommand cmd;
        cmd.type = active_tool_;
        cmd.color = active_color_;
        cmd.line_width = active_line_width_;
        cmd.start = {x * scale_, y * scale_};
        cmd.end = cmd.start;
        if (active_tool_ == model::ToolType::Freehand) {
            cmd.points.push_back(cmd.start);
        }
        preview_cmd_ = std::move(cmd);
        canvas_.queue_draw();
    });
    drag->signal_drag_update().connect([this](double dx, double dy) {
        if (!drawing_ || !preview_cmd_) {
            return;
        }
        const model::Point2D cur{
            preview_cmd_->start.x + dx * scale_,
            preview_cmd_->start.y + dy * scale_,
        };
        preview_cmd_->end = cur;
        if (preview_cmd_->type == model::ToolType::Freehand) {
            preview_cmd_->points.push_back(cur);
        }
        canvas_.queue_draw();
    });
    drag->signal_drag_end().connect([this](double dx, double dy) {
        if (!drawing_ || !preview_cmd_) {
            return;
        }
        drawing_ = false;
        preview_cmd_->end = {
            preview_cmd_->start.x + dx * scale_,
            preview_cmd_->start.y + dy * scale_,
        };
        if (preview_cmd_->type == model::ToolType::Freehand) {
            preview_cmd_->points.push_back(preview_cmd_->end);
        }
        doc_.push_command(std::move(*preview_cmd_));
        preview_cmd_.reset();
        update_undo_redo_state();
        canvas_.queue_draw();
    });
    canvas_.add_controller(drag);

    // 文字工具点击放置内联输入框
    auto click = Gtk::GestureClick::create();
    click->set_button(GDK_BUTTON_PRIMARY);
    click->signal_pressed().connect([this](int, double x, double y) {
        if (active_tool_ == model::ToolType::Text) {
            start_text_input(x, y);
        }
    });
    canvas_.add_controller(click);

    // 快捷键：Ctrl+Z / Ctrl+Y / Ctrl+C / Ctrl+S / Esc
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
                close();
                if (callbacks_.on_cancel) {
                    callbacks_.on_cancel();
                }
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
                if (shift ? doc_.redo() : doc_.undo()) {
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
            if (ctrl && (keyval == GDK_KEY_c || keyval == GDK_KEY_C)) {
                auto exported = doc_.export_surface();
                close();
                if (callbacks_.on_copy) {
                    callbacks_.on_copy(std::move(exported));
                }
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_s || keyval == GDK_KEY_S)) {
                auto exported = doc_.export_surface();
                close();
                if (callbacks_.on_save) {
                    callbacks_.on_save(std::move(exported));
                }
                return true;
            }
            return false;
        },
        false);
    add_controller(key);
}

void EditorWindow::setup_toolbar(Gtk::Box& bar) {
    struct ToolDef {
        const char* label;
        model::ToolType type;
    };
    const std::array<ToolDef, 8> tools{{
        {"Rect", model::ToolType::Rect},
        {"Ellipse", model::ToolType::Ellipse},
        {"Arrow", model::ToolType::Arrow},
        {"Line", model::ToolType::Line},
        {"Pen", model::ToolType::Freehand},
        {"Highlight", model::ToolType::Highlight},
        {"Mosaic", model::ToolType::Mosaic},
        {"Text", model::ToolType::Text},
    }};

    Gtk::ToggleButton* first_group = nullptr;
    for (const auto& t : tools) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>(t.label);
        if (!first_group) {
            first_group = btn;
            btn->set_active(true);
        } else {
            btn->set_group(*first_group);
        }
        btn->signal_toggled().connect([this, btn, type = t.type]() {
            if (btn->get_active()) {
                commit_text_input();
                active_tool_ = type;
            }
        });
        tool_buttons_.push_back(btn);
        bar.append(*btn);
    }

    // 颜色循环按钮
    auto* color_btn = Gtk::make_managed<Gtk::Button>("Color");
    color_btn->signal_clicked().connect([this]() {
        static constexpr std::array<model::ColorRGBA, 5> palette{{
            {1.0, 0.22, 0.22, 1.0},
            {0.15, 0.65, 1.0, 1.0},
            {0.20, 0.82, 0.35, 1.0},
            {1.0, 0.85, 0.15, 1.0},
            {0.10, 0.10, 0.10, 1.0},
        }};
        static std::size_t idx = 0;
        idx = (idx + 1) % palette.size();
        active_color_ = palette[idx];
    });
    bar.append(*color_btn);

    undo_btn_ = Gtk::make_managed<Gtk::Button>("Undo");
    undo_btn_->signal_clicked().connect([this]() {
        if (doc_.undo()) {
            update_undo_redo_state();
            canvas_.queue_draw();
        }
    });
    bar.append(*undo_btn_);

    redo_btn_ = Gtk::make_managed<Gtk::Button>("Redo");
    redo_btn_->signal_clicked().connect([this]() {
        if (doc_.redo()) {
            update_undo_redo_state();
            canvas_.queue_draw();
        }
    });
    bar.append(*redo_btn_);
    update_undo_redo_state();

    if (callbacks_.on_ocr) {
        auto* ocr_btn = Gtk::make_managed<Gtk::Button>("OCR");
        ocr_btn->signal_clicked().connect([this]() {
            commit_text_input();
            auto exported = doc_.export_surface();
            callbacks_.on_ocr(std::move(exported));
        });
        bar.append(*ocr_btn);
    }

    if (callbacks_.on_pin) {
        auto* pin_btn = Gtk::make_managed<Gtk::Button>("Pin");
        pin_btn->signal_clicked().connect([this]() {
            commit_text_input();
            auto exported = doc_.export_surface();
            close();
            callbacks_.on_pin(std::move(exported));
        });
        bar.append(*pin_btn);
    }

    auto* save_btn = Gtk::make_managed<Gtk::Button>("Save");
    save_btn->signal_clicked().connect([this]() {
        commit_text_input();
        auto exported = doc_.export_surface();
        close();
        if (callbacks_.on_save) {
            callbacks_.on_save(std::move(exported));
        }
    });
    bar.append(*save_btn);

    auto* copy_btn = Gtk::make_managed<Gtk::Button>("Copy");
    copy_btn->signal_clicked().connect([this]() {
        commit_text_input();
        auto exported = doc_.export_surface();
        close();
        if (callbacks_.on_copy) {
            callbacks_.on_copy(std::move(exported));
        }
    });
    bar.append(*copy_btn);

    auto* close_btn = Gtk::make_managed<Gtk::Button>("Close");
    close_btn->signal_clicked().connect([this]() {
        cancel_text_input();
        close();
        if (callbacks_.on_cancel) {
            callbacks_.on_cancel();
        }
    });
    bar.append(*close_btn);
}

void EditorWindow::on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int, int) {
    cr->save();
    cr->scale(1.0 / scale_, 1.0 / scale_);
    doc_.render_to(cr, preview_cmd_ ? &(*preview_cmd_) : nullptr);
    cr->restore();
}

void EditorWindow::start_text_input(double logical_x, double logical_y) {
    commit_text_input();
    text_anchor_ = {logical_x * scale_, logical_y * scale_};

    text_layer_.set_can_target(true);
    active_text_entry_ = Gtk::make_managed<Gtk::Entry>();
    active_text_entry_->set_placeholder_text("输入文字 (Enter 确认)");
    active_text_entry_->set_width_chars(16);
    text_layer_.put(*active_text_entry_, logical_x, logical_y);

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

void EditorWindow::commit_text_input() {
    if (!active_text_entry_) {
        return;
    }
    const std::string text = active_text_entry_->get_text();
    text_layer_.remove(*active_text_entry_);
    active_text_entry_ = nullptr;
    text_layer_.set_can_target(false);

    if (!text.empty()) {
        model::DrawCommand cmd;
        cmd.type = model::ToolType::Text;
        cmd.color = active_color_;
        cmd.start = text_anchor_;
        cmd.text = text;
        cmd.font_size = 20.0 * scale_;
        doc_.push_command(std::move(cmd));
        update_undo_redo_state();
        canvas_.queue_draw();
    }
}

void EditorWindow::cancel_text_input() {
    if (!active_text_entry_) {
        return;
    }
    text_layer_.remove(*active_text_entry_);
    active_text_entry_ = nullptr;
    text_layer_.set_can_target(false);
}

void EditorWindow::update_undo_redo_state() {
    if (undo_btn_) {
        undo_btn_->set_sensitive(doc_.can_undo());
    }
    if (redo_btn_) {
        redo_btn_->set_sensitive(doc_.can_redo());
    }
}

}  // namespace statue::overlay
