#pragma once

#include "model/commands.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace statue::model {

// 轴对齐矩形（命令局部坐标或已旋转后的世界坐标）
struct RectF {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;

    [[nodiscard]] bool empty() const noexcept { return w <= 0.0 || h <= 0.0; }
    [[nodiscard]] double cx() const noexcept { return x + w * 0.5; }
    [[nodiscard]] double cy() const noexcept { return y + h * 0.5; }
    [[nodiscard]] bool contains(double px, double py) const noexcept {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

inline RectF from_points(double x1, double y1, double x2, double y2) {
    return RectF{std::min(x1, x2), std::min(y1, y2), std::abs(x2 - x1), std::abs(y2 - y1)};
}

inline RectF inflate(const RectF& r, double pad) {
    return RectF{r.x - pad, r.y - pad, r.w + 2.0 * pad, r.h + 2.0 * pad};
}

// 文字宽度近似：CJK 及全角字符按 1em，其余按 0.55em 估算（无需每帧做 Pango 量测）
inline double estimate_text_width(const std::string& text, double font_size) {
    double em = 0.0;
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t len = 1;
        bool wide = false;
        if (c < 0x80) {
            len = 1;
        } else if ((c >> 5) == 0x6) {
            len = 2;
            wide = true;
        } else if ((c >> 4) == 0xE) {
            len = 3;
            wide = true;  // 常见 CJK 位于三字节区
        } else {
            len = 4;
            wide = true;
        }
        em += wide ? 1.0 : 0.55;
        i += len;
    }
    return em * font_size;
}

// 命令在自身局部坐标系（未应用旋转）下的包围盒，含线宽/箭头/笔刷外扩
inline RectF command_bbox(const DrawCommand& cmd) {
    switch (cmd.type) {
        case ToolType::Text: {
            // start 为基线左端；向上取一个字高的空间
            const double w = estimate_text_width(cmd.text, cmd.font_size);
            const double h = cmd.font_size * 1.3;
            return RectF{cmd.start.x, cmd.start.y - cmd.font_size, w, h};
        }
        case ToolType::Freehand: {
            if (cmd.points.empty()) {
                return from_points(cmd.start.x, cmd.start.y, cmd.end.x, cmd.end.y);
            }
            double min_x = cmd.points[0].x, max_x = cmd.points[0].x;
            double min_y = cmd.points[0].y, max_y = cmd.points[0].y;
            for (const auto& p : cmd.points) {
                min_x = std::min(min_x, p.x);
                max_x = std::max(max_x, p.x);
                min_y = std::min(min_y, p.y);
                max_y = std::max(max_y, p.y);
            }
            return inflate(from_points(min_x, min_y, max_x, max_y), cmd.line_width * 0.5);
        }
        case ToolType::Mosaic: {
            if (cmd.mosaic_shape == MosaicShape::Brush) {
                if (cmd.points.empty()) {
                    return from_points(cmd.start.x, cmd.start.y, cmd.end.x, cmd.end.y);
                }
                double min_x = cmd.points[0].x, max_x = cmd.points[0].x;
                double min_y = cmd.points[0].y, max_y = cmd.points[0].y;
                for (const auto& p : cmd.points) {
                    min_x = std::min(min_x, p.x);
                    max_x = std::max(max_x, p.x);
                    min_y = std::min(min_y, p.y);
                    max_y = std::max(max_y, p.y);
                }
                return inflate(from_points(min_x, min_y, max_x, max_y), cmd.mosaic_brush_radius);
            }
            return from_points(cmd.start.x, cmd.start.y, cmd.end.x, cmd.end.y);
        }
        case ToolType::Line:
        case ToolType::Arrow: {
            RectF r = from_points(cmd.start.x, cmd.start.y, cmd.end.x, cmd.end.y);
            const double head = std::max(12.0, cmd.line_width * 4.2);
            return inflate(r, std::max(cmd.line_width * 0.5, head * 0.5));
        }
        default:
            return from_points(cmd.start.x, cmd.start.y, cmd.end.x, cmd.end.y);
    }
}

inline Point2D rotate_about(Point2D p, Point2D c, double angle) {
    if (angle == 0.0) {
        return p;
    }
    const double s = std::sin(angle);
    const double co = std::cos(angle);
    const double dx = p.x - c.x;
    const double dy = p.y - c.y;
    return Point2D{c.x + dx * co - dy * s, c.y + dx * s + dy * co};
}

// 命令的世界包围盒（旋转后的轴对齐包围盒）
inline RectF transformed_bounds(const DrawCommand& cmd) {
    const RectF b = command_bbox(cmd);
    if (cmd.rotation == 0.0) {
        return b;
    }
    const Point2D c{b.cx(), b.cy()};
    const Point2D corners[4] = {{b.x, b.y}, {b.x + b.w, b.y}, {b.x + b.w, b.y + b.h}, {b.x, b.y + b.h}};
    double min_x = 1e18, max_x = -1e18, min_y = 1e18, max_y = -1e18;
    for (const auto& p : corners) {
        const Point2D q = rotate_about(p, c, cmd.rotation);
        min_x = std::min(min_x, q.x);
        max_x = std::max(max_x, q.x);
        min_y = std::min(min_y, q.y);
        max_y = std::max(max_y, q.y);
    }
    return RectF{min_x, min_y, max_x - min_x, max_y - min_y};
}

// 世界坐标 -> 命令局部坐标（逆旋转）
inline Point2D world_to_local(const DrawCommand& cmd, Point2D p) {
    if (cmd.rotation == 0.0) {
        return p;
    }
    const RectF b = command_bbox(cmd);
    return rotate_about(p, Point2D{b.cx(), b.cy()}, -cmd.rotation);
}

// 命令局部坐标 -> 世界坐标（正旋转）
inline Point2D local_to_world(const DrawCommand& cmd, Point2D p) {
    if (cmd.rotation == 0.0) {
        return p;
    }
    const RectF b = command_bbox(cmd);
    return rotate_about(p, Point2D{b.cx(), b.cy()}, cmd.rotation);
}

inline double distance_to_segment(Point2D p, Point2D a, Point2D b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    if (len2 <= 1e-9) {
        return std::hypot(p.x - a.x, p.y - a.y);
    }
    double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2;
    t = std::clamp(t, 0.0, 1.0);
    const double qx = a.x + t * dx;
    const double qy = a.y + t * dy;
    return std::hypot(p.x - qx, p.y - qy);
}

// 命中测试：p 为世界坐标，tolerance 为世界单位容差
inline bool command_hit_test(const DrawCommand& cmd, Point2D p, double tolerance) {
    const Point2D lp = world_to_local(cmd, p);
    const RectF b = command_bbox(cmd);

    switch (cmd.type) {
        case ToolType::Line:
        case ToolType::Arrow:
            return distance_to_segment(lp, cmd.start, cmd.end) <= tolerance + cmd.line_width * 0.5;
        case ToolType::Freehand:
            for (std::size_t i = 1; i < cmd.points.size(); ++i) {
                if (distance_to_segment(lp, cmd.points[i - 1], cmd.points[i]) <=
                    tolerance + cmd.line_width * 0.5) {
                    return true;
                }
            }
            return false;
        case ToolType::Mosaic:
            if (cmd.mosaic_shape == MosaicShape::Brush) {
                for (std::size_t i = 1; i < cmd.points.size(); ++i) {
                    if (distance_to_segment(lp, cmd.points[i - 1], cmd.points[i]) <=
                        tolerance + cmd.mosaic_brush_radius) {
                        return true;
                    }
                }
                return false;
            }
            break;
        case ToolType::Ellipse: {
            if (b.w <= 1e-6 || b.h <= 1e-6) {
                return false;
            }
            const double nx = (lp.x - b.cx()) / (b.w * 0.5);
            const double ny = (lp.y - b.cy()) / (b.h * 0.5);
            const double pad = tolerance / std::max(1.0, std::min(b.w, b.h) * 0.5);
            return nx * nx + ny * ny <= (1.0 + pad) * (1.0 + pad);
        }
        default:
            break;
    }
    return inflate(b, tolerance).contains(lp.x, lp.y);
}

}  // namespace statue::model
