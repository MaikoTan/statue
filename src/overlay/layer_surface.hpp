#pragma once

#include <gtkmm/window.h>

#include <string>

namespace statue::overlay {

// layer-shell 层级
enum class Layer {
    Background,
    Bottom,
    Top,
    Overlay,
};

// layer-shell 键盘交互模式
enum class KeyboardMode {
    None,
    Exclusive,
    OnDemand,
};

// layer-shell 锚定配置，封装 gtk4-layer-shell C API
struct LayerConfig {
    std::string ns = "statue";
    bool anchor_top = true;
    bool anchor_bottom = true;
    bool anchor_left = true;
    bool anchor_right = true;
    int exclusive_zone = -1;
    int margin_top = 0;
    int margin_left = 0;
    KeyboardMode keyboard_mode = KeyboardMode::OnDemand;
};

// 为 Gtk::Window 初始化 layer-shell OVERLAY 层属性（必须在 realize/present 前调用）
void configure_overlay_window(Gtk::Window& window, const LayerConfig& config);

// 动态切换层级（如输入中文时临时切至 Top，避免 Overlay 遮挡 KWin IME 候选词窗口）
void set_overlay_layer(Gtk::Window& window, Layer layer);

// 动态切换键盘交互模式
void set_overlay_keyboard_mode(Gtk::Window& window, KeyboardMode mode);

// 动态设置窗口边距（用于浮动贴图定位）
void set_overlay_margins(Gtk::Window& window, int left, int top);

// 设置点击穿透（true 时鼠标事件完全透传到底层窗口）
void set_overlay_passthrough(Gtk::Window& window, bool passthrough);

}  // namespace statue::overlay
