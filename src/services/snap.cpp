#include "services/snap.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace statue::services {

namespace {

inline int pixel_luma(const std::uint8_t* data, int stride, int x, int y) noexcept {
    const std::uint8_t* p = data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
    // Cairo ARGB32 小端序: B, G, R, A
    return (static_cast<int>(p[2]) * 30 + static_cast<int>(p[1]) * 59 + static_cast<int>(p[0]) * 11) / 100;
}

// 从起点沿方向 (dx, dy) 发射射线寻找强亮度梯度边界
int scan_edge(const std::uint8_t* data,
              int w,
              int h,
              int stride,
              int start_x,
              int start_y,
              int dx,
              int dy,
              int max_steps,
              int grad_threshold) noexcept {
    int x = start_x;
    int y = start_y;
    int prev = pixel_luma(data, stride, x, y);

    for (int step = 1; step <= max_steps; ++step) {
        x += dx;
        y += dy;
        if (x < 0 || x >= w || y < 0 || y >= h) {
            return (dx != 0) ? std::clamp(x - dx, 0, w - 1) : std::clamp(y - dy, 0, h - 1);
        }
        const int cur = pixel_luma(data, stride, x, y);
        if (std::abs(cur - prev) >= grad_threshold) {
            return (dx != 0) ? x : y;
        }
        prev = cur;
    }
    return (dx != 0) ? std::clamp(x, 0, w - 1) : std::clamp(y, 0, h - 1);
}

}  // namespace

void SnapService::set_window_targets(std::vector<SnapTarget> targets) {
    window_targets_ = std::move(targets);
}

std::optional<SnapTarget> SnapService::detect_edge_region_at(
    const Cairo::RefPtr<Cairo::ImageSurface>& snapshot,
    double scale,
    int logical_x,
    int logical_y) const {
    if (!snapshot) {
        return std::nullopt;
    }

    const int w = snapshot->get_width();
    const int h = snapshot->get_height();
    const int stride = snapshot->get_stride();
    const std::uint8_t* data = snapshot->get_data();
    if (!data || w <= 4 || h <= 4) {
        return std::nullopt;
    }

    const int px = std::clamp(util::logical_to_physical(logical_x, scale), 1, w - 2);
    const int py = std::clamp(util::logical_to_physical(logical_y, scale), 1, h - 2);
    constexpr int kMaxScan = 1400;
    constexpr int kGradThreshold = 26;

    const int left = scan_edge(data, w, h, stride, px, py, -1, 0, kMaxScan, kGradThreshold);
    const int right = scan_edge(data, w, h, stride, px, py, 1, 0, kMaxScan, kGradThreshold);
    const int top = scan_edge(data, w, h, stride, px, py, 0, -1, kMaxScan, kGradThreshold);
    const int bottom = scan_edge(data, w, h, stride, px, py, 0, 1, kMaxScan, kGradThreshold);

    const int lx1 = static_cast<int>(std::floor(util::physical_to_logical(left, scale)));
    const int ly1 = static_cast<int>(std::floor(util::physical_to_logical(top, scale)));
    const int lx2 = static_cast<int>(std::ceil(util::physical_to_logical(right, scale)));
    const int ly2 = static_cast<int>(std::ceil(util::physical_to_logical(bottom, scale)));

    const auto rect = util::RectI::from_points(lx1, ly1, lx2, ly2);
    if (rect.width < 16 || rect.height < 16) {
        return std::nullopt;
    }
    return SnapTarget{rect, SnapSource::ImageEdge, "edge"};
}

std::optional<SnapTarget> SnapService::hit_test(
    const Cairo::RefPtr<Cairo::ImageSurface>& snapshot,
    double scale,
    int logical_x,
    int logical_y) const {
    for (const auto& t : window_targets_) {
        const auto& r = t.rect;
        if (logical_x >= r.x && logical_x <= r.x + r.width &&
            logical_y >= r.y && logical_y <= r.y + r.height) {
            return t;
        }
    }
    return detect_edge_region_at(snapshot, scale, logical_x, logical_y);
}

SnapResult SnapService::snap_point(int x, int y, int threshold) const {
    SnapResult res{x, y, std::nullopt, std::nullopt};
    int best_dx = threshold + 1;
    int best_dy = threshold + 1;

    for (const auto& t : window_targets_) {
        const int xs[2] = {t.rect.x, t.rect.x + t.rect.width};
        for (int tx : xs) {
            const int d = std::abs(x - tx);
            if (d < best_dx) {
                best_dx = d;
                res.x = tx;
                res.guide_x = tx;
            }
        }
        const int ys[2] = {t.rect.y, t.rect.y + t.rect.height};
        for (int ty : ys) {
            const int d = std::abs(y - ty);
            if (d < best_dy) {
                best_dy = d;
                res.y = ty;
                res.guide_y = ty;
            }
        }
    }
    return res;
}

std::vector<SnapTarget> query_atspi_targets(bool enabled) {
    if (!enabled) {
        return {};
    }
    // AT-SPI 实验开关保留扩展位（Wayland 下仅覆盖部分 GTK/Qt 应用，默认不开启）
    return {};
}

}  // namespace statue::services
