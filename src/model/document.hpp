#pragma once

#include "model/commands.hpp"

#include <cairomm/context.h>
#include <cairomm/surface.h>

#include <cstddef>
#include <vector>

namespace statue::model {

// 截图编辑文档模型：不可变原图 + 矢量命令列表 + 撤销游标
class ScreenshotDocument {
public:
    explicit ScreenshotDocument(Cairo::RefPtr<Cairo::ImageSurface> original);

    [[nodiscard]] int width() const noexcept;
    [[nodiscard]] int height() const noexcept;
    [[nodiscard]] const Cairo::RefPtr<Cairo::ImageSurface>& original() const noexcept {
        return original_;
    }

    // 推入新命令（会自动截断游标之后的 redo 历史）
    void push_command(DrawCommand cmd);

    [[nodiscard]] bool can_undo() const noexcept { return cursor_ > 0; }
    [[nodiscard]] bool can_redo() const noexcept { return cursor_ < commands_.size(); }
    bool undo() noexcept;
    bool redo() noexcept;

    [[nodiscard]] std::size_t command_count() const noexcept { return cursor_; }

    // 将原图与当前有效命令绘制到目标 Cairo Context
    void render_to(const Cairo::RefPtr<Cairo::Context>& cr,
                   const DrawCommand* preview = nullptr) const;

    // 合成并导出完整位图
    [[nodiscard]] Cairo::RefPtr<Cairo::ImageSurface> export_surface() const;

private:
    void render_command(const Cairo::RefPtr<Cairo::Context>& cr, const DrawCommand& cmd) const;
    void render_mosaic(const Cairo::RefPtr<Cairo::Context>& cr, const DrawCommand& cmd) const;

    Cairo::RefPtr<Cairo::ImageSurface> original_;
    std::vector<DrawCommand> commands_;
    std::size_t cursor_ = 0;
};

}  // namespace statue::model
