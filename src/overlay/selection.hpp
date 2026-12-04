#pragma once

#include "model/commands.hpp"
#include "overlay/annotation_toolbar.hpp"
#include "overlay/element_gizmo.hpp"
#include "services/snap.hpp"
#include "util/coords.hpp"

#include <cairomm/surface.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/entry.h>
#include <gtkmm/overlay.h>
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
        std::function<void(const Cairo::RefPtr<Cairo::ImageSurface>&)> on_snapshot_confirmed;
        // 成功截图后回传逻辑坐标选区，供 R 键恢复上一次区域使用
        std::function<void(util::RectI)> on_region_confirmed;
    };

    SelectionWindow(Cairo::RefPtr<Cairo::ImageSurface> snapshot,
                    double scale,
                    Callbacks callbacks,
                    std::vector<services::SnapTarget> window_targets = {},
                    std::optional<util::RectI> previous_region = std::nullopt);

    void load_history(const std::vector<Cairo::RefPtr<Cairo::ImageSurface>>& history);

private:
    void switch_snapshot(int dir);
    enum class DragMode {
        None,
        Creating,
        MovingSelection,
        Resizing,
        Drawing,
        EditingElement,
    };

    // 8 个控制点索引：0=NW, 1=N, 2=NE, 3=W, 4=E, 5=SW, 6=S, 7=SE
    int hit_handle(double x, double y) const noexcept;
    bool point_in_selection(double x, double y) const noexcept;
    void update_cursor_shape(double x, double y);

    void update_toolbar_position();
    void update_undo_redo_state();

    void start_text_input(double logical_x, double logical_y);
    void commit_text_input();
    void cancel_text_input();

    void on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height);

    Cairo::RefPtr<Cairo::ImageSurface> export_selection_surface() const;
    void finish_with(std::function<void(Cairo::RefPtr<Cairo::ImageSurface>, util::RectI)> cb,
                     bool close_window = true);
    void cancel_selection();

    Cairo::RefPtr<Cairo::ImageSurface> snapshot_;
    double scale_ = 1.0;
    Callbacks callbacks_;

    Gtk::Overlay root_overlay_;
    Gtk::DrawingArea area_;
    AnnotationToolbar* toolbar_ = nullptr;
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
    // 区域外按下时暂存的推定边（0=上, 1=右, 2=下, 3=左）：
    // 纯单击=把该边拉到鼠标处，发生位移=改判为重新建立选区
    bool edge_grab_pending_ = false;
    int edge_grab_index_ = 0;
    double cursor_x_ = 0.0;
    double cursor_y_ = 0.0;
    bool has_cursor_ = false;
    bool shift_held_ = false;
    bool eyedropper_active_ = false;

    // 就地编辑命令历史（所有命令坐标均相对于选区左上角物理像素）
    std::vector<model::DrawCommand> commands_;
    std::size_t cmd_cursor_ = 0;
    std::optional<model::DrawCommand> preview_cmd_;
    ElementGizmo gizmo_;

    // 历史全屏快照（`,` / `.` 在会话内回退/前进截图，避免因选区不理想而重新截图）
    std::vector<Cairo::RefPtr<Cairo::ImageSurface>> snapshots_;
    std::size_t snapshot_index_ = 0;

    // 吸附状态
    services::SnapService snap_;
    std::optional<services::SnapTarget> hover_snap_;
    std::optional<int> guide_x_;
    std::optional<int> guide_y_;
    bool snap_enabled_ = true;  // Tab 切换窗口/元素检测
    std::optional<util::RectI> previous_region_;  // R 键恢复的上一次成功选区
};

}  // namespace statue::overlay
