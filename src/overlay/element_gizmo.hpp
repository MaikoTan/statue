#pragma once

#include "model/commands.hpp"
#include "model/geometry.hpp"

#include <cairomm/context.h>

#include <cstddef>
#include <optional>
#include <vector>

namespace statue::overlay {

// 元素选择/编辑控制器：负责命中检测、拖拽移动、角点缩放、旋转，
// 并绘制选中框与控制点。所有坐标均使用“命令坐标”（与 DrawCommand 一致）。
class ElementGizmo {
public:
    enum class Handle { None = -1, NW = 0, NE = 1, SE = 2, SW = 3, Rotate = 8 };
    enum class Mode { None, Move, Scale, Rotate };

    // units_per_pixel：一个屏幕像素对应的命令坐标单位数（用于把屏幕像素容差换算到命令坐标）
    void set_view_scale(double units_per_pixel) {
        view_scale_ = units_per_pixel > 0.0 ? units_per_pixel : 1.0;
    }

    [[nodiscard]] bool has_selection() const noexcept { return selected_.has_value(); }
    [[nodiscard]] std::optional<std::size_t> selected_index() const noexcept { return selected_; }
    [[nodiscard]] bool dragging() const noexcept { return mode_ != Mode::None; }
    void clear_selection();

    // 命中测试：返回最上层（最后绘制的有效命令）被命中的索引
    std::optional<std::size_t> hit_test(const std::vector<model::DrawCommand>& cmds,
                                        std::size_t cursor,
                                        model::Point2D p) const;

    // 开始拖拽：优先命中已选中元素的手柄，其次命中元素本体（移动），最后重新选中
    // 返回是否进入拖拽状态
    bool begin(const std::vector<model::DrawCommand>& cmds, std::size_t cursor, model::Point2D p);
    // 拖拽更新：直接改写 commands 中当前选中元素
    void update(model::Point2D p, std::vector<model::DrawCommand>& cmds);
    // 结束拖拽并记录一次编辑历史
    void end(std::vector<model::DrawCommand>& cmds);

    // 编辑撤销/重做：返回是否消费该请求
    bool undo_edit(std::vector<model::DrawCommand>& cmds);
    bool redo_edit(std::vector<model::DrawCommand>& cmds);
    // 命令游标回退时丢弃失效的编辑历史与选中状态
    void drop_history_from(std::size_t cursor);

    // 绘制选中框、角点与旋转手柄（cr 已映射到命令坐标空间）
    void draw(const Cairo::RefPtr<Cairo::Context>& cr, const model::DrawCommand& cmd) const;

    // 根据位置返回鼠标指针名称
    const char* cursor_at(const model::DrawCommand& cmd, model::Point2D p) const;

private:
    struct Frame {
        model::Point2D corners[4]{};  // 世界坐标，顺序 NW, NE, SE, SW
        model::Point2D top_mid{};
        model::Point2D rotate{};
    };

    [[nodiscard]] double tol() const noexcept { return 8.0 * view_scale_; }
    [[nodiscard]] Frame frame_for(const model::DrawCommand& cmd) const;
    [[nodiscard]] Handle handle_at(const model::DrawCommand& cmd, model::Point2D p) const;

    std::optional<std::size_t> selected_;
    double view_scale_ = 1.0;

    Mode mode_ = Mode::None;
    Handle active_handle_ = Handle::None;
    model::DrawCommand drag_orig_{};
    model::Point2D drag_start_{};
    model::Point2D anchor_{};        // 缩放锚点（对角，世界坐标）
    model::Point2D start_handle_{};  // 拖拽开始时手柄位置（世界坐标）
    double start_angle_ = 0.0;       // 旋转起始角

    struct EditRecord {
        std::size_t index = 0;
        model::DrawCommand before{};
        model::DrawCommand after{};
    };
    std::vector<EditRecord> undo_;
    std::vector<EditRecord> redo_;
};

}  // namespace statue::overlay
