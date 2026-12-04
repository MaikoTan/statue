#pragma once

#include "util/coords.hpp"

#include <cairomm/surface.h>

#include <optional>
#include <string>
#include <vector>

namespace statue::services {

enum class SnapSource {
    Window,
    ImageEdge,
    AtSpi,
};

struct SnapTarget {
    util::RectI rect;
    SnapSource source = SnapSource::ImageEdge;
    std::string label;
};

struct SnapResult {
    int x = 0;
    int y = 0;
    std::optional<int> guide_x;
    std::optional<int> guide_y;
};

// 吸附服务：结合窗口矩形与冻结快照上的局部强边缘检测
class SnapService {
public:
    void set_window_targets(std::vector<SnapTarget> targets);

    // 基于冻结快照在给定逻辑坐标周围做轻量射线边缘检测，返回局部强对比矩形
    [[nodiscard]] std::optional<SnapTarget> detect_edge_region_at(
        const Cairo::RefPtr<Cairo::ImageSurface>& snapshot,
        double scale,
        int logical_x,
        int logical_y) const;

    // 悬停命中：优先匹配窗口目标，其次匹配图像强边缘区域
    [[nodiscard]] std::optional<SnapTarget> hit_test(
        const Cairo::RefPtr<Cairo::ImageSurface>& snapshot,
        double scale,
        int logical_x,
        int logical_y) const;

    // 拖拽点吸附到窗口边缘（threshold 默认 10px）
    [[nodiscard]] SnapResult snap_point(int x, int y, int threshold = 10) const;

private:
    std::vector<SnapTarget> window_targets_;
};

// 实验性 AT-SPI 元素边界查询（默认关闭，仅在显式开启时尝试）
// desk_w/desk_h 为真实桌面逻辑尺寸，用于裁剪与过滤全屏容器；<=0 时回退到 AT-SPI root 尺寸
std::vector<SnapTarget> query_atspi_targets(bool enabled, int desk_w = 0, int desk_h = 0);

}  // namespace statue::services
