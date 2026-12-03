#pragma once

#include "model/commands.hpp"
#include "model/document.hpp"

#include <cairomm/surface.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/entry.h>
#include <gtkmm/fixed.h>
#include <gtkmm/overlay.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/window.h>

#include <functional>
#include <optional>
#include <vector>

namespace statue::overlay {

// 就地编辑窗口：承载截图画布、矢量标注工具栏与内联 IME 文字输入
class EditorWindow : public Gtk::Window {
public:
    using ActionCallback = std::function<void(Cairo::RefPtr<Cairo::ImageSurface> exported)>;
    using CancelCallback = std::function<void()>;

    struct Callbacks {
        ActionCallback on_copy;
        ActionCallback on_save;
        ActionCallback on_pin;
        ActionCallback on_ocr;
        CancelCallback on_cancel;
    };

    EditorWindow(Cairo::RefPtr<Cairo::ImageSurface> image,
                 double scale,
                 Callbacks callbacks);

private:
    void setup_toolbar(Gtk::Box& bar);
    void on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height);
    void start_text_input(double doc_x, double doc_y);
    void commit_text_input();
    void cancel_text_input();
    void update_undo_redo_state();

    model::ScreenshotDocument doc_;
    double scale_ = 1.0;
    Callbacks callbacks_;

    model::ToolType active_tool_ = model::ToolType::Rect;
    model::ColorRGBA active_color_{1.0, 0.22, 0.22, 1.0};
    double active_line_width_ = 3.0;

    bool drawing_ = false;
    std::optional<model::DrawCommand> preview_cmd_;

    Gtk::Box root_box_{Gtk::Orientation::VERTICAL, 6};
    Gtk::Overlay canvas_overlay_;
    Gtk::DrawingArea canvas_;
    Gtk::Fixed text_layer_;
    Gtk::Entry* active_text_entry_ = nullptr;
    model::Point2D text_anchor_{};

    Gtk::Box toolbar_{Gtk::Orientation::HORIZONTAL, 4};
    std::vector<Gtk::ToggleButton*> tool_buttons_;
    Gtk::Button* undo_btn_ = nullptr;
    Gtk::Button* redo_btn_ = nullptr;
};

}  // namespace statue::overlay
