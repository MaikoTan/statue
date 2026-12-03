#include "overlay/element_gizmo.hpp"

#include <algorithm>
#include <cmath>

namespace statue::overlay {

namespace {

using model::DrawCommand;
using model::Point2D;

Point2D rotate_vec(Point2D v, double angle) {
    if (angle == 0.0) {
        return v;
    }
    const double s = std::sin(angle);
    const double c = std::cos(angle);
    return Point2D{v.x * c - v.y * s, v.x * s + v.y * c};
}

void translate_geometry(DrawCommand& cmd, double dx, double dy) {
    cmd.start.x += dx;
    cmd.start.y += dy;
    cmd.end.x += dx;
    cmd.end.y += dy;
    for (auto& p : cmd.points) {
        p.x += dx;
        p.y += dy;
    }
}

// 围绕给定点做均匀缩放：几何坐标与线宽/字号/马赛克半径一并缩放
void scale_geometry(DrawCommand& cmd, Point2D c, double f) {
    auto map = [&](Point2D p) {
        return Point2D{c.x + (p.x - c.x) * f, c.y + (p.y - c.y) * f};
    };
    cmd.start = map(cmd.start);
    cmd.end = map(cmd.end);
    for (auto& p : cmd.points) {
        p = map(p);
    }
    cmd.line_width = std::clamp(cmd.line_width * f, 0.5, 400.0);
    cmd.font_size = std::clamp(cmd.font_size * f, 6.0, 500.0);
    cmd.mosaic_blur_radius = std::clamp(cmd.mosaic_blur_radius * f, 1.0, 200.0);
    cmd.mosaic_brush_radius = std::clamp(cmd.mosaic_brush_radius * f, 2.0, 400.0);
    cmd.mosaic_block_size =
        std::clamp(static_cast<int>(std::lround(cmd.mosaic_block_size * f)), 2, 200);
}

bool same_geometry(const DrawCommand& a, const DrawCommand& b) {
    if (a.rotation != b.rotation || a.start.x != b.start.x || a.start.y != b.start.y ||
        a.end.x != b.end.x || a.end.y != b.end.y || a.points.size() != b.points.size() ||
        a.line_width != b.line_width) {
        return false;
    }
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        if (a.points[i].x != b.points[i].x || a.points[i].y != b.points[i].y) {
            return false;
        }
    }
    return true;
}

}  // namespace

void ElementGizmo::clear_selection() {
    selected_.reset();
    mode_ = Mode::None;
    active_handle_ = Handle::None;
}

std::optional<std::size_t> ElementGizmo::hit_test(const std::vector<DrawCommand>& cmds,
                                                  std::size_t cursor,
                                                  Point2D p) const {
    const double t = tol();
    for (std::size_t i = cursor; i > 0; --i) {
        const std::size_t idx = i - 1;
        if (idx >= cmds.size()) {
            continue;
        }
        if (model::command_hit_test(cmds[idx], p, t)) {
            return idx;
        }
    }
    return std::nullopt;
}

ElementGizmo::Frame ElementGizmo::frame_for(const DrawCommand& cmd) const {
    const auto b = model::command_bbox(cmd);
    const Point2D c{b.cx(), b.cy()};
    const Point2D local[4] = {
        {b.x, b.y},
        {b.x + b.w, b.y},
        {b.x + b.w, b.y + b.h},
        {b.x, b.y + b.h},
    };
    Frame f;
    for (int i = 0; i < 4; ++i) {
        f.corners[i] = model::rotate_about(local[i], c, cmd.rotation);
    }
    f.top_mid = model::rotate_about(Point2D{b.cx(), b.y}, c, cmd.rotation);
    const Point2D up = rotate_vec(Point2D{0.0, -1.0}, cmd.rotation);
    const double offset = 22.0 * view_scale_;
    f.rotate = Point2D{f.top_mid.x + up.x * offset, f.top_mid.y + up.y * offset};
    return f;
}

ElementGizmo::Handle ElementGizmo::handle_at(const DrawCommand& cmd, Point2D p) const {
    const Frame f = frame_for(cmd);
    const double t = tol();
    for (int i = 0; i < 4; ++i) {
        if (std::hypot(p.x - f.corners[i].x, p.y - f.corners[i].y) <= t) {
            return static_cast<Handle>(i);
        }
    }
    if (cmd.type != model::ToolType::Mosaic &&
        std::hypot(p.x - f.rotate.x, p.y - f.rotate.y) <= t) {
        return Handle::Rotate;
    }
    return Handle::None;
}

bool ElementGizmo::begin(const std::vector<DrawCommand>& cmds, std::size_t cursor, Point2D p) {
    mode_ = Mode::None;
    active_handle_ = Handle::None;

    // 1. 已选中元素的控制点
    if (selected_.has_value() && *selected_ < cursor && *selected_ < cmds.size()) {
        const DrawCommand& cmd = cmds[*selected_];
        const Handle h = handle_at(cmd, p);
        if (h != Handle::None) {
            drag_orig_ = cmd;
            drag_start_ = p;
            active_handle_ = h;
            const auto b = model::command_bbox(cmd);
            const Point2D c{b.cx(), b.cy()};
            if (h == Handle::Rotate) {
                mode_ = Mode::Rotate;
                start_angle_ = std::atan2(p.y - c.y, p.x - c.x);
            } else {
                mode_ = Mode::Scale;
                const Frame f = frame_for(cmd);
                const int idx = static_cast<int>(h);
                start_handle_ = f.corners[idx];
                anchor_ = f.corners[(idx + 2) % 4];
            }
            return true;
        }
    }

    // 2. 命中元素本体 → 移动
    if (auto hit = hit_test(cmds, cursor, p); hit.has_value()) {
        selected_ = hit;
        drag_orig_ = cmds[*hit];
        drag_start_ = p;
        mode_ = Mode::Move;
        return true;
    }

    // 3. 未命中 → 取消选中
    selected_.reset();
    return false;
}

void ElementGizmo::update(Point2D p, std::vector<DrawCommand>& cmds) {
    if (!selected_.has_value() || *selected_ >= cmds.size() || mode_ == Mode::None) {
        return;
    }
    DrawCommand& cmd = cmds[*selected_];
    cmd = drag_orig_;

    switch (mode_) {
        case Mode::Move: {
            const Point2D d = rotate_vec(
                Point2D{p.x - drag_start_.x, p.y - drag_start_.y}, -drag_orig_.rotation);
            translate_geometry(cmd, d.x, d.y);
            break;
        }
        case Mode::Scale: {
            const auto b = model::command_bbox(drag_orig_);
            const Point2D c{b.cx(), b.cy()};
            const double denom =
                std::hypot(start_handle_.x - anchor_.x, start_handle_.y - anchor_.y);
            const double numer = std::hypot(p.x - anchor_.x, p.y - anchor_.y);
            double f = denom > 1e-6 ? numer / denom : 1.0;
            f = std::clamp(f, 0.05, 50.0);
            scale_geometry(cmd, c, f);
            // 锚点补偿：缩放后把对角手柄平移回原位
            const Point2D anchor_after{c.x + (anchor_.x - c.x) * f, c.y + (anchor_.y - c.y) * f};
            const Point2D d = rotate_vec(
                Point2D{anchor_.x - anchor_after.x, anchor_.y - anchor_after.y},
                -drag_orig_.rotation);
            translate_geometry(cmd, d.x, d.y);
            break;
        }
        case Mode::Rotate: {
            const auto b = model::command_bbox(drag_orig_);
            const Point2D c{b.cx(), b.cy()};
            const double a1 = std::atan2(p.y - c.y, p.x - c.x);
            cmd.rotation = drag_orig_.rotation + (a1 - start_angle_);
            break;
        }
        case Mode::None:
            break;
    }
}

void ElementGizmo::end(std::vector<DrawCommand>& cmds) {
    if (mode_ == Mode::None) {
        return;
    }
    if (selected_.has_value() && *selected_ < cmds.size()) {
        const DrawCommand& after = cmds[*selected_];
        if (!same_geometry(drag_orig_, after)) {
            undo_.push_back(EditRecord{*selected_, drag_orig_, after});
            redo_.clear();
        }
    }
    mode_ = Mode::None;
    active_handle_ = Handle::None;
}

bool ElementGizmo::undo_edit(std::vector<DrawCommand>& cmds) {
    if (undo_.empty()) {
        return false;
    }
    EditRecord rec = undo_.back();
    undo_.pop_back();
    if (rec.index < cmds.size()) {
        cmds[rec.index] = rec.before;
        selected_ = rec.index;
    }
    redo_.push_back(rec);
    return true;
}

bool ElementGizmo::redo_edit(std::vector<DrawCommand>& cmds) {
    if (redo_.empty()) {
        return false;
    }
    EditRecord rec = redo_.back();
    redo_.pop_back();
    if (rec.index < cmds.size()) {
        cmds[rec.index] = rec.after;
        selected_ = rec.index;
    }
    undo_.push_back(rec);
    return true;
}

void ElementGizmo::drop_history_from(std::size_t cursor) {
    undo_.erase(std::remove_if(undo_.begin(), undo_.end(),
                               [cursor](const EditRecord& r) { return r.index >= cursor; }),
                undo_.end());
    redo_.clear();
    if (selected_.has_value() && *selected_ >= cursor) {
        selected_.reset();
    }
    if (mode_ != Mode::None) {
        mode_ = Mode::None;
    }
}

void ElementGizmo::draw(const Cairo::RefPtr<Cairo::Context>& cr, const DrawCommand& cmd) const {
    const Frame f = frame_for(cmd);
    const double s = view_scale_;

    cr->save();
    cr->set_source_rgba(0.18, 0.72, 1.0, 0.95);
    cr->set_line_width(1.5 * s);

    // 选中框
    cr->move_to(f.corners[0].x, f.corners[0].y);
    for (int i = 1; i < 4; ++i) {
        cr->line_to(f.corners[i].x, f.corners[i].y);
    }
    cr->close_path();
    cr->stroke();

    // 旋转手柄连线与圆点
    if (cmd.type != model::ToolType::Mosaic) {
        cr->move_to(f.top_mid.x, f.top_mid.y);
        cr->line_to(f.rotate.x, f.rotate.y);
        cr->stroke();

        cr->arc(f.rotate.x, f.rotate.y, 4.5 * s, 0.0, 2.0 * M_PI);
        cr->set_source_rgba(1.0, 1.0, 1.0, 1.0);
        cr->fill_preserve();
        cr->set_source_rgba(0.18, 0.72, 1.0, 1.0);
        cr->stroke();
    }

    // 四角控制点
    const double hs = 4.0 * s;
    for (const auto& corner : f.corners) {
        cr->rectangle(corner.x - hs, corner.y - hs, hs * 2.0, hs * 2.0);
        cr->set_source_rgba(1.0, 1.0, 1.0, 1.0);
        cr->fill_preserve();
        cr->set_source_rgba(0.18, 0.72, 1.0, 1.0);
        cr->stroke();
    }
    cr->restore();
}

const char* ElementGizmo::cursor_at(const DrawCommand& cmd, Point2D p) const {
    switch (handle_at(cmd, p)) {
        case Handle::NW:
        case Handle::SE:
            return "nwse-resize";
        case Handle::NE:
        case Handle::SW:
            return "nesw-resize";
        case Handle::Rotate:
            return "crosshair";
        case Handle::None:
            break;
    }
    if (model::command_hit_test(cmd, p, tol())) {
        return "grab";
    }
    return "default";
}

}  // namespace statue::overlay
