#pragma once

#include "model/commands.hpp"
#include "services/snap.hpp"
#include "util/coords.hpp"

#include <cairomm/surface.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/entry.h>
#include <gtkmm/overlay.h>
#include <gtkmm/separator.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/window.h>

#include <functional>
#include <optional>
#include <vector>

namespace statue::overlay {

// 冻结快照上的 Snipaste 一体化框选与就地编辑 overlay
// 支持：KWin 窗口吸附、图像边缘吸附、拖拽移动/缩放选区、选区外图标化浮动工具栏与属性栏、就地矢量标注
class SelectionWindow : public Gtk::Window {
public:
    struct Callbacks {
        std::function<void(Cairo::RefPtr<Cairo::ImageSurface> result, util::RectI phys_rect)> on_copy;
        std::function<void(Cairo::RefPtr<Cairo::ImageSurface> result, util::RectI phys_rect)> on_save;
        std::function<void(Cairo::RefPtr<Cairo::ImageSurface> result, util::RectI phys_rect)> on_pin;
        std::function<void(Cairo::RefPtr<Cairo::ImageSurface> result, util::RectI phys_rect)> on_ocr;
        std::function<void()> on_cancel;
    };

    SelectionWindow(Cairo::RefPtr<Cairo::ImageSurface> snapshot,
                    double scale,
                    Callbacks callbacks,
                    std::vector<services::SnapTarget> window_targets = {});

private:
    enum class DragMode {
        None,
        Creating,
        MovingSelection,
        Resizing,
        Drawing,
    };

    // 8 个控制点索引：0=NW, 1=N, 2=NE, 3=W, 4=E, 5=SW, 6=S, 7=SE
    int hit_handle(double x, double y) const noexcept;
    bool point_in_selection(double x, double y) const noexcept;
    void update_cursor_shape(double x, double y);

    void setup_toolbar();
    void setup_sub_toolbar();
    void update_sub_toolbar_visibility();
    void update_toolbar_position();
    void update_undo_redo_state();

    void start_text_input(double logical_x, double logical_y);
    void commit_text_input();
    void cancel_text_input();

    void on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height);
    void render_command_in_selection(const Cairo::RefPtr<Cairo::Context>& cr,
                                     const model::DrawCommand& cmd,
                                     double sample_ox,
                                     double sample_oy,
                                     double draw_ox,
                                     double draw_oy) const;
    void render_mosaic_in_selection(const Cairo::RefPtr<Cairo::Context>& cr,
                                    const model::DrawCommand& cmd,
                                    double sample_ox,
                                    double sample_oy,
                                    double draw_ox,
                                    double draw_oy) const;

    Cairo::RefPtr<Cairo::ImageSurface> export_selection_surface() const;
    void finish_with(std::function<void(Cairo::RefPtr<Cairo::ImageSurface>, util::RectI)> cb,
                     bool close_window = true);
    void cancel_selection();

    Cairo::RefPtr<Cairo::ImageSurface> snapshot_;
    double scale_ = 1.0;
    Callbacks callbacks_;

    Gtk::Overlay root_overlay_;
    Gtk::DrawingArea area_;

    // 选区外浮动工具栏容器（主工具栏 + 二级属性栏）
    Gtk::Box toolbar_container_{Gtk::Orientation::VERTICAL, 4};
    Gtk::Box toolbar_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Box sub_toolbar_{Gtk::Orientation::HORIZONTAL, 4};
    Gtk::Box color_box_{Gtk::Orientation::HORIZONTAL, 3};
    Gtk::Box style_box_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Separator style_sep_{Gtk::Orientation::VERTICAL};

    Gtk::ToggleButton* move_btn_ = nullptr;
    Gtk::Button* undo_btn_ = nullptr;
    Gtk::Button* redo_btn_ = nullptr;
    std::vector<Gtk::Button*> color_btns_;
    bool toolbar_visible_ = false;

    // 内联文字输入框（支持中文 IME）
    Gtk::Entry* active_text_entry_ = nullptr;
    double text_entry_x_ = 0.0;
    double text_entry_y_ = 0.0;
    model::Point2D text_anchor_rel_{};  // 相对于选区左上角的物理坐标

    // 选区与拖拽状态（逻辑坐标）
    util::RectI selection_;
    util::RectI drag_orig_selection_;
    DragMode drag_mode_ = DragMode::None;
    int active_handle_ = -1;
    double drag_start_x_ = 0.0;
    double drag_start_y_ = 0.0;
    double cursor_x_ = 0.0;
    double cursor_y_ = 0.0;
    bool has_cursor_ = false;
    bool shift_held_ = false;

    // 就地编辑状态与工具属性（所有命令坐标均相对于选区左上角物理像素）
    std::optional<model::ToolType> active_tool_;  // nullopt 表示移动/调整选区模式
    model::ColorRGBA active_color_{1.0, 0.22, 0.22, 1.0};
    int size_level_ = 1;            // 0=细/小, 1=中, 2=粗/大
    bool active_filled_ = false;    // 矩形/椭圆是否实心填充
    std::size_t active_color_idx_ = 0;

    std::vector<model::DrawCommand> commands_;
    std::size_t cmd_cursor_ = 0;
    std::optional<model::DrawCommand> preview_cmd_;

    // 吸附状态
    services::SnapService snap_;
    std::optional<services::SnapTarget> hover_snap_;
    std::optional<int> guide_x_;
    std::optional<int> guide_y_;
};

}  // namespace statue::overlay
