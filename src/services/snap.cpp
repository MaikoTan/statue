#include "services/snap.hpp"

#include <atspi/atspi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace statue::services {

namespace {

// AT-SPI 树遍历：返回所有可见元素的屏幕坐标矩形
// 以 root 为根做有限深度 DFS；每个节点都要经过 get_extents 取值
std::vector<SnapTarget> collect_atspi_tree(int max_depth, int max_nodes) {
    std::vector<SnapTarget> out;
    if (max_depth <= 0 || max_nodes <= 0) {
        return out;
    }

    struct Pending {
        AtspiAccessible* node;
        int depth;
    };
    std::vector<Pending> stack;
    if (AtspiAccessible* desktop = atspi_get_desktop(0)) {
        stack.push_back({desktop, 0});
    }

    int visited = 0;
    while (!stack.empty() && visited < max_nodes) {
        const Pending cur = stack.back();
        stack.pop_back();

        GError* err = nullptr;
        const AtspiRole role = atspi_accessible_get_role(cur.node, &err);
        if (ATSPI_IS_ACCESSIBLE(cur.node) && role != ATSPI_ROLE_INVALID) {
            const gint children = atspi_accessible_get_child_count(cur.node, nullptr);
            // 元素级检测：叶子控件（按钮/输入框等）才是真正有用的目标，
            // 因此不再要求 children > 0；桌面根与 application 节点只是容器，跳过。
            if (cur.depth > 0 && role != ATSPI_ROLE_APPLICATION) {
                AtspiComponent* comp = ATSPI_COMPONENT(cur.node);
                if (comp) {
                    AtspiRect* rect = atspi_component_get_extents(comp, ATSPI_COORD_TYPE_SCREEN, nullptr);
                    if (rect && rect->width > 4 && rect->height > 4) {
                        char* name = atspi_accessible_get_name(cur.node, nullptr);
                        out.push_back(SnapTarget{
                            util::RectI{static_cast<int>(rect->x),
                                        static_cast<int>(rect->y),
                                        static_cast<int>(rect->width),
                                        static_cast<int>(rect->height)},
                            SnapSource::AtSpi,
                            name ? name : "",
                        });
                        g_free(name);
                    }
                    g_free(rect);
                }
            }
            // 继续下钻：Wayland 下部分 Qt/GTK 应用可达，不可达时为空
            if (cur.depth < max_depth) {
                for (gint i = 0; i < children; ++i) {
                    GError* cerr = nullptr;
                    AtspiAccessible* child = atspi_accessible_get_child_at_index(cur.node, i, &cerr);
                    if (child && ATSPI_IS_ACCESSIBLE(child)) {
                        stack.push_back({child, cur.depth + 1});
                    } else if (cerr) {
                        g_error_free(cerr);
                    }
                }
            }
        } else if (err) {
            g_error_free(err);
        }
        ++visited;
    }
    return out;
}

// 裁剪到桌面范围内，避免异常坐标（Wayland 下 atspi 可能返回巨大值）
void clamp_to_desktop(std::vector<SnapTarget>& targets, int desk_w, int desk_h) {
    if (desk_w <= 0 || desk_h <= 0) {
        targets.clear();
        return;
    }
    // 起点在桌面外的元素直接丢弃；裁剪后退化为零尺寸的也无吸附价值
    targets.erase(std::remove_if(targets.begin(), targets.end(),
                                 [desk_w, desk_h](const SnapTarget& t) {
                                     return t.rect.x > desk_w || t.rect.y > desk_h;
                                 }),
                  targets.end());
    for (auto& t : targets) {
        t.rect = t.rect.clamped(desk_w, desk_h);
    }
    targets.erase(std::remove_if(targets.begin(), targets.end(),
                                 [](const SnapTarget& t) { return t.rect.is_empty(); }),
                  targets.end());
    // 覆盖近乎整个桌面的容器（桌面框架、最大化窗口）会让 hover 永远命中它，
    // 元素级检测里直接丢弃，只保留更具体的子控件
    targets.erase(std::remove_if(targets.begin(), targets.end(),
                                 [desk_w, desk_h](const SnapTarget& t) {
                                     return t.rect.width >= desk_w * 98 / 100 &&
                                            t.rect.height >= desk_h * 98 / 100;
                                 }),
                  targets.end());
}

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
    // 同名/嵌套目标会同时命中，选取面积最小者（最深、最具体的元素）
    const SnapTarget* best = nullptr;
    for (const auto& t : window_targets_) {
        const auto& r = t.rect;
        if (logical_x >= r.x && logical_x <= r.x + r.width &&
            logical_y >= r.y && logical_y <= r.y + r.height) {
            if (!best || r.width * r.height < best->rect.width * best->rect.height) {
                best = &t;
            }
        }
    }
    if (best) {
        return *best;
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

std::vector<SnapTarget> query_atspi_targets(bool enabled, int desk_w, int desk_h) {
    if (!enabled) {
        return {};
    }
    // 无会话总线时 atspi 内部会尝试 autostart registryd，在沙箱/CI 下会直接 abort。
    // 这里显式检查 AT-SPI 总线地址与 DBUS_SESSION_BUS_ADDRESS 后再初始化。
    if (!g_getenv("ATSPI_BUS_ADDRESS") && !g_getenv("DBUS_SESSION_BUS_ADDRESS")) {
        return {};
    }
    const int rc = atspi_init();
    if (rc < 0) {
        return {};
    }
    auto targets = collect_atspi_tree(12, 20000);
    // 根节点的 extents 在部分环境下是过期的（本机实测返回 1024x768，实际 1920x1080），
    // 因此优先使用调用方传入的真实桌面尺寸，缺失时才回退到 root 组件坐标
    if (desk_w <= 0 || desk_h <= 0) {
        if (AtspiAccessible* root = atspi_get_desktop(0)) {
            GError* err = nullptr;
            AtspiComponent* comp = ATSPI_COMPONENT(root);
            AtspiRect* rect = comp ? atspi_component_get_extents(comp, ATSPI_COORD_TYPE_SCREEN, &err)
                                   : nullptr;
            if (err) {
                g_error_free(err);
            }
            if (rect) {
                desk_w = static_cast<int>(rect->width);
                desk_h = static_cast<int>(rect->height);
                g_free(rect);
            }
        }
    }
    clamp_to_desktop(targets, desk_w, desk_h);
    return targets;
}

}  // namespace statue::services
