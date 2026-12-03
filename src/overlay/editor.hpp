#pragma once

#include "model/commands.hpp"
#include "model/document.hpp"
#include "overlay/annotation_toolbar.hpp"

#include <cairomm/surface.h>
#include <gtkmm/box.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/entry.h>
#include <gtkmm/overlay.h>
#include <gtkmm/window.h>

#include <functional>
#include <optional>

namespace statue::overlay {

// 就地编辑窗口（用于贴图右键「标注编辑」）：复用统一的 Fluent 图标工具栏与二级属性栏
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
    void on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height);
    void start_text_input(double doc_x, double doc_y);
    void commit_text_input();
    void cancel_text_input();
    void update_undo_redo_state();

    model::ScreenshotDocument doc_;
    double scale_ = 1.0;
    Callbacks callbacks_;

    bool drawing_ = false;
    std::optional<model::DrawCommand> preview_cmd_;

    Gtk::Box root_box_{Gtk::Orientation::VERTICAL, 6};
    Gtk::Overlay canvas_overlay_;
    Gtk::DrawingArea canvas_;
    Gtk::Entry* active_text_entry_ = nullptr;
    double text_entry_x_ = 0.0;
    double text_entry_y_ = 0.0;
    model::Point2D text_anchor_{};

    AnnotationToolbar* toolbar_ = nullptr;
};

}  // namespace statue::overlay
