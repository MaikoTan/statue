#pragma once

#include "services/snap.hpp"

#include <vector>

namespace statue::services {

// 通过 KWin Wayland _kde_plasma_window_management 协议查询当前可见窗口几何矩形
// 返回列表按 Z 轴从顶到底排序（最前方的窗口优先命中吸附）
std::vector<SnapTarget> query_kwin_window_targets();

}  // namespace statue::services
