#pragma once

#include <algorithm>
#include <cmath>

namespace statue::util {

// 通用整型矩形
struct RectI {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool is_empty() const noexcept {
        return width <= 0 || height <= 0;
    }

    // 由任意两点构造归一化矩形（支持反向拖拽）
    [[nodiscard]] static RectI from_points(int x1, int y1, int x2, int y2) noexcept {
        const int left = std::min(x1, x2);
        const int top = std::min(y1, y2);
        const int right = std::max(x1, x2);
        const int bottom = std::max(y1, y2);
        return RectI{left, top, right - left, bottom - top};
    }

    // 将矩形裁剪到边界范围内
    [[nodiscard]] RectI clamped(int max_w, int max_h) const noexcept {
        if (is_empty() || max_w <= 0 || max_h <= 0) {
            return {};
        }
        const int left = std::clamp(x, 0, max_w);
        const int top = std::clamp(y, 0, max_h);
        const int right = std::clamp(x + width, 0, max_w);
        const int bottom = std::clamp(y + height, 0, max_h);
        return RectI{left, top, std::max(0, right - left), std::max(0, bottom - top)};
    }
};

// 逻辑坐标与物理像素坐标转换
[[nodiscard]] inline int logical_to_physical(double logical, double scale) noexcept {
    return static_cast<int>(std::llround(logical * scale));
}

[[nodiscard]] inline double physical_to_logical(int physical, double scale) noexcept {
    if (scale <= 0.0) {
        return static_cast<double>(physical);
    }
    return static_cast<double>(physical) / scale;
}

[[nodiscard]] inline RectI logical_rect_to_physical(const RectI& logical, double scale) noexcept {
    const int x1 = logical_to_physical(logical.x, scale);
    const int y1 = logical_to_physical(logical.y, scale);
    const int x2 = logical_to_physical(logical.x + logical.width, scale);
    const int y2 = logical_to_physical(logical.y + logical.height, scale);
    return RectI{x1, y1, std::max(0, x2 - x1), std::max(0, y2 - y1)};
}

}  // namespace statue::util
