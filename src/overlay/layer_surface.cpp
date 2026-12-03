#include "overlay/layer_surface.hpp"

#include <cairo.h>
#include <gdk/gdk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>

namespace statue::overlay {

namespace {

GtkLayerShellLayer to_gtk_layer(Layer layer) noexcept {
    switch (layer) {
        case Layer::Background:
            return GTK_LAYER_SHELL_LAYER_BACKGROUND;
        case Layer::Bottom:
            return GTK_LAYER_SHELL_LAYER_BOTTOM;
        case Layer::Top:
            return GTK_LAYER_SHELL_LAYER_TOP;
        case Layer::Overlay:
            return GTK_LAYER_SHELL_LAYER_OVERLAY;
    }
    return GTK_LAYER_SHELL_LAYER_OVERLAY;
}

GtkLayerShellKeyboardMode to_gtk_keyboard_mode(KeyboardMode mode) noexcept {
    switch (mode) {
        case KeyboardMode::None:
            return GTK_LAYER_SHELL_KEYBOARD_MODE_NONE;
        case KeyboardMode::Exclusive:
            return GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE;
        case KeyboardMode::OnDemand:
            return GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND;
    }
    return GTK_LAYER_SHELL_KEYBOARD_MODE_NONE;
}

}  // namespace

void configure_overlay_window(Gtk::Window& window, const LayerConfig& config) {
    GtkWindow* gtk_win = window.gobj();

    gtk_layer_init_for_window(gtk_win);
    gtk_layer_set_layer(gtk_win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(gtk_win, config.ns.c_str());
    gtk_layer_set_exclusive_zone(gtk_win, config.exclusive_zone);

    gtk_layer_set_anchor(gtk_win, GTK_LAYER_SHELL_EDGE_TOP, config.anchor_top);
    gtk_layer_set_anchor(gtk_win, GTK_LAYER_SHELL_EDGE_BOTTOM, config.anchor_bottom);
    gtk_layer_set_anchor(gtk_win, GTK_LAYER_SHELL_EDGE_LEFT, config.anchor_left);
    gtk_layer_set_anchor(gtk_win, GTK_LAYER_SHELL_EDGE_RIGHT, config.anchor_right);

    gtk_layer_set_margin(gtk_win, GTK_LAYER_SHELL_EDGE_TOP, config.margin_top);
    gtk_layer_set_margin(gtk_win, GTK_LAYER_SHELL_EDGE_LEFT, config.margin_left);
    gtk_layer_set_keyboard_mode(gtk_win, to_gtk_keyboard_mode(config.keyboard_mode));
}

void set_overlay_layer(Gtk::Window& window, Layer layer) {
    gtk_layer_set_layer(window.gobj(), to_gtk_layer(layer));
}

void set_overlay_keyboard_mode(Gtk::Window& window, KeyboardMode mode) {
    gtk_layer_set_keyboard_mode(window.gobj(), to_gtk_keyboard_mode(mode));
}

void set_overlay_margins(Gtk::Window& window, int left, int top) {
    GtkWindow* gtk_win = window.gobj();
    gtk_layer_set_margin(gtk_win, GTK_LAYER_SHELL_EDGE_LEFT, left);
    gtk_layer_set_margin(gtk_win, GTK_LAYER_SHELL_EDGE_TOP, top);
}

void set_overlay_passthrough(Gtk::Window& window, bool passthrough) {
    auto surface = window.get_surface();
    if (!surface) {
        return;
    }

    if (passthrough) {
        // 空 region 表示所有指针事件透传到底层窗口
        cairo_region_t* empty = cairo_region_create();
        gdk_surface_set_input_region(surface->gobj(), empty);
        cairo_region_destroy(empty);
    } else {
        // nullptr 恢复默认完整窗口输入区域
        gdk_surface_set_input_region(surface->gobj(), nullptr);
    }
}

}  // namespace statue::overlay
