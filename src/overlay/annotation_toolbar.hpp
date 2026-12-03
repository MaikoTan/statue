#pragma once

#include "model/commands.hpp"

#include <cairomm/context.h>
#include <cairomm/surface.h>
#include <gdkmm/display.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/separator.h>
#include <gtkmm/togglebutton.h>

#include <functional>
#include <optional>
#include <vector>

namespace statue::overlay {

// 为指定 Display 注册统一的浮动工具栏与二级属性栏 CSS
void ensure_toolbar_css(const Glib::RefPtr<Gdk::Display>& display);

// 统一渲染单条矢量标注命令（截图选区与贴图编辑共用）
void render_draw_command(const Cairo::RefPtr<Cairo::Context>& cr,
                         const Cairo::RefPtr<Cairo::ImageSurface>& base_surface,
                         const model::DrawCommand& cmd,
                         double sample_ox,
                         double sample_oy,
                         double draw_ox,
                         double draw_oy);

// 统一图标化浮动工具栏 + 二级属性栏（截图框选与贴图编辑共用）
class AnnotationToolbar : public Gtk::Box {
public:
    struct Callbacks {
        std::function<void()> on_tool_changed;
        std::function<void()> on_undo;
        std::function<void()> on_redo;
        std::function<void()> on_ocr;
        std::function<void()> on_pin;
        std::function<void()> on_save;
        std::function<void()> on_copy;
        std::function<void()> on_close;
    };

    AnnotationToolbar(bool include_move_tool, Callbacks callbacks);

    [[nodiscard]] std::optional<model::ToolType> active_tool() const noexcept { return active_tool_; }
    [[nodiscard]] model::ColorRGBA active_color() const noexcept { return active_color_; }
    [[nodiscard]] double line_width() const noexcept;
    [[nodiscard]] double font_size() const noexcept;
    [[nodiscard]] int mosaic_block_size() const noexcept;
    [[nodiscard]] bool filled() const noexcept { return active_filled_; }

    void set_undo_redo_sensitive(bool can_undo, bool can_redo);

private:
    void setup_main_toolbar(bool include_move_tool);
    void setup_sub_toolbar();
    void update_sub_toolbar_visibility();

    Callbacks callbacks_;

    Gtk::Box toolbar_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Box sub_toolbar_{Gtk::Orientation::HORIZONTAL, 4};
    Gtk::Box color_box_{Gtk::Orientation::HORIZONTAL, 3};
    Gtk::Box style_box_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Separator style_sep_{Gtk::Orientation::VERTICAL};

    Gtk::ToggleButton* group_head_ = nullptr;
    Gtk::Button* undo_btn_ = nullptr;
    Gtk::Button* redo_btn_ = nullptr;
    std::vector<Gtk::Button*> color_btns_;

    std::optional<model::ToolType> active_tool_;
    model::ColorRGBA active_color_{1.0, 0.22, 0.22, 1.0};
    int size_level_ = 1;
    bool active_filled_ = false;
    std::size_t active_color_idx_ = 0;
};

}  // namespace statue::overlay
