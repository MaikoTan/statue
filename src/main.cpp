#include "overlay/layer_surface.hpp"

#include <gdk/gdkkeysyms.h>
#include <gtkmm/application.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/window.h>

#include <iostream>
#include <string_view>

namespace {

// M1 骨架验证窗口：透明全屏 layer-shell overlay，按 Esc 退出
class OverlayTestWindow : public Gtk::Window {
public:
    OverlayTestWindow() {
        set_decorated(false);
        set_name("statue-overlay-test");

        statue::overlay::LayerConfig cfg;
        cfg.ns = "statue-overlay-test";
        cfg.keyboard_mode = statue::overlay::KeyboardMode::Exclusive;
        statue::overlay::configure_overlay_window(*this, cfg);

        area_.set_draw_func([](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
            // 清空为半透明暗色遮罩以验证 Wayland alpha 混合
            cr->set_operator(Cairo::Context::Operator::SOURCE);
            cr->set_source_rgba(0.05, 0.07, 0.12, 0.35);
            cr->paint();

            cr->set_operator(Cairo::Context::Operator::OVER);
            cr->set_source_rgba(0.25, 0.72, 1.0, 0.9);
            cr->set_line_width(2.0);
            cr->rectangle(40, 40, w - 80, h - 80);
            cr->stroke();
        });
        set_child(area_);

        auto key = Gtk::EventControllerKey::create();
        key->signal_key_pressed().connect(
            [this](guint keyval, guint, Gdk::ModifierType) -> bool {
                if (keyval == GDK_KEY_Escape) {
                    close();
                    return true;
                }
                return false;
            },
            false);
        add_controller(key);
    }

private:
    Gtk::DrawingArea area_;
};

void print_help() {
    std::cout << "statue 0.1.0 - Wayland/KWin Snipaste-like screenshot & pin tool\n"
              << "Usage:\n"
              << "  statue --help          Show this help message\n"
              << "  statue --version       Show version\n"
              << "  statue overlay-test    Launch layer-shell overlay test window (Esc to exit)\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc > 1) {
        const std::string_view arg1 = argv[1];
        if (arg1 == "--version" || arg1 == "-v") {
            std::cout << "statue 0.1.0\n";
            return 0;
        }
        if (arg1 == "--help" || arg1 == "-h") {
            print_help();
            return 0;
        }
        if (arg1 == "overlay-test") {
            auto app = Gtk::Application::create("org.statue.App");
            app->signal_activate().connect([&app]() {
                auto* win = Gtk::make_managed<OverlayTestWindow>();
                app->add_window(*win);
                win->present();
            });
            return app->run(1, argv);
        }
    }

    print_help();
    return 0;
}
