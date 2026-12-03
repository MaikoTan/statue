#include "capture/kwin_screenshot2.hpp"
#include "overlay/layer_surface.hpp"
#include "overlay/selection.hpp"
#include "services/clipboard.hpp"

#include <gdk/gdkkeysyms.h>
#include <giomm/init.h>
#include <gtkmm/application.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/window.h>

#include <iostream>
#include <optional>
#include <string>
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
              << "  statue --help                    Show this help message\n"
              << "  statue --version                 Show version\n"
              << "  statue capture [-o FILE]         Capture screen, select region, copy or save PNG\n"
              << "  statue capture-full [-o FILE]    Capture full workspace without UI\n"
              << "  statue overlay-test              Launch layer-shell overlay test window\n";
}

int run_capture_full(std::optional<std::string> output_path) {
    Gio::init();
    statue::capture::KWinScreenShot2Backend backend;
    statue::capture::CapturedImage shot;
    try {
        shot = backend.capture_workspace(false);
    } catch (const std::exception& e) {
        std::cerr << "Failed to capture workspace: " << e.what() << "\n";
        return 1;
    }

    auto surface = shot.to_cairo_surface();
    if (output_path.has_value()) {
        surface->write_to_png(*output_path);
        std::cout << "Saved full workspace " << shot.width << "x" << shot.height
                  << " (scale=" << shot.scale << ") to " << *output_path << "\n";
    } else {
        auto png = statue::services::encode_surface_to_png(surface);
        if (!statue::services::copy_png_to_clipboard(png)) {
            std::cerr << "Failed to copy PNG to clipboard\n";
            return 1;
        }
        std::cout << "Copied full workspace " << shot.width << "x" << shot.height
                  << " (" << png.size() << " bytes) to clipboard\n";
    }
    return 0;
}

int run_capture(std::optional<std::string> output_path, int, char* argv[]) {
    Gio::init();
    statue::capture::KWinScreenShot2Backend backend;
    statue::capture::CapturedImage shot;
    try {
        shot = backend.capture_workspace(false);
    } catch (const std::exception& e) {
        std::cerr << "Failed to capture workspace: " << e.what() << "\n";
        return 1;
    }

    auto surface = shot.to_cairo_surface();
    const double scale = shot.scale;
    // 像素已拷贝至 Cairo surface，立即释放原始缓冲
    shot.argb32_data.clear();
    shot.argb32_data.shrink_to_fit();

    int exit_code = 0;
    auto app = Gtk::Application::create("org.statue.App");
    app->signal_activate().connect([&]() {
        auto* win = Gtk::make_managed<statue::overlay::SelectionWindow>(
            surface,
            scale,
            [&](Cairo::RefPtr<Cairo::ImageSurface> cropped, statue::util::RectI rect) {
                if (output_path.has_value()) {
                    cropped->write_to_png(*output_path);
                    std::cout << "Saved " << rect.width << "x" << rect.height
                              << " to " << *output_path << "\n";
                } else {
                    auto png = statue::services::encode_surface_to_png(cropped);
                    if (statue::services::copy_png_to_clipboard(png)) {
                        std::cout << "Copied " << rect.width << "x" << rect.height
                                  << " (" << png.size() << " bytes) to clipboard\n";
                    } else {
                        std::cerr << "Failed to copy PNG to clipboard (is wl-copy available?)\n";
                        exit_code = 1;
                    }
                }
            },
            []() {
                // 用户取消选区
            });
        app->add_window(*win);
        win->present();
    });

    // 传入精简参数避免 Gtk::Application 拒绝自定义 CLI flags
    int dummy_argc = 1;
    char* dummy_argv[] = {argv[0], nullptr};
    const int app_rc = app->run(dummy_argc, dummy_argv);
    return exit_code != 0 ? exit_code : app_rc;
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
        if (arg1 == "capture") {
            std::optional<std::string> output_path;
            for (int i = 2; i < argc; ++i) {
                const std::string_view opt = argv[i];
                if ((opt == "-o" || opt == "--output") && i + 1 < argc) {
                    output_path = argv[++i];
                } else {
                    std::cerr << "Unknown capture option: " << opt << "\n";
                    return 2;
                }
            }
            return run_capture(std::move(output_path), argc, argv);
        }
        if (arg1 == "capture-full") {
            std::optional<std::string> output_path;
            for (int i = 2; i < argc; ++i) {
                const std::string_view opt = argv[i];
                if ((opt == "-o" || opt == "--output") && i + 1 < argc) {
                    output_path = argv[++i];
                } else {
                    std::cerr << "Unknown capture-full option: " << opt << "\n";
                    return 2;
                }
            }
            return run_capture_full(std::move(output_path));
        }
        if (arg1 == "overlay-test") {
            auto app = Gtk::Application::create("org.statue.App");
            app->signal_activate().connect([&app]() {
                auto* win = Gtk::make_managed<OverlayTestWindow>();
                app->add_window(*win);
                win->present();
            });
            int dummy_argc = 1;
            char* dummy_argv[] = {argv[0], nullptr};
            return app->run(dummy_argc, dummy_argv);
        }
    }

    print_help();
    return 0;
}
