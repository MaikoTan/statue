#include "app/daemon.hpp"
#include "capture/kwin_screenshot2.hpp"
#include "overlay/editor.hpp"
#include "overlay/layer_surface.hpp"
#include "overlay/pin.hpp"
#include "overlay/selection.hpp"
#include "services/clipboard.hpp"
#include "services/memory.hpp"
#include "services/ocr.hpp"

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
              << "  statue --help                      Show this help message\n"
              << "  statue --version                   Show version\n"
              << "  statue daemon                      Run background daemon (D-Bus org.statue.Daemon)\n"
              << "  statue capture [-o FILE] [--quick] Capture screen, select, edit, copy/save/pin\n"
              << "  statue ocr                         Capture region and copy recognized text\n"
              << "  statue capture-full [-o FILE]      Capture full workspace without UI\n"
              << "  statue pin-clipboard               Pin image from clipboard on top\n"
              << "  statue toggle-pins                 Toggle visibility of all pinned windows (daemon)\n"
              << "  statue close-pins                  Close all pinned windows (daemon)\n"
              << "  statue history                     List session/cached screenshot history\n"
              << "  statue pin-history <ID>            Pin an image from history\n"
              << "  statue overlay-test                Launch layer-shell overlay test window\n";
}

void start_capture_flow(Gtk::Application& app,
                        statue::overlay::PinManager& pin_manager,
                        statue::services::MemoryStack& memory,
                        std::optional<std::string> output_path,
                        bool quick_mode,
                        bool ocr_only,
                        int* exit_code = nullptr) {
    statue::capture::KWinScreenShot2Backend backend;
    statue::capture::CapturedImage shot;
    try {
        shot = backend.capture_workspace(false);
    } catch (const std::exception& e) {
        std::cerr << "Failed to capture workspace: " << e.what() << "\n";
        if (exit_code) {
            *exit_code = 1;
        }
        return;
    }

    auto surface = shot.to_cairo_surface();
    const double scale = shot.scale;
    shot.argb32_data.clear();
    shot.argb32_data.shrink_to_fit();

    auto* win = Gtk::make_managed<statue::overlay::SelectionWindow>(
        surface,
        scale,
        [&app, &pin_manager, &memory, output_path, quick_mode, ocr_only, scale, exit_code](
            Cairo::RefPtr<Cairo::ImageSurface> cropped, statue::util::RectI rect) {
            auto record_to_memory = [&](const Cairo::RefPtr<Cairo::ImageSurface>& surf,
                                        const std::vector<std::uint8_t>& png) {
                memory.push(png, surf->get_width(), surf->get_height());
            };

            if (ocr_only) {
                try {
                    const auto text = statue::services::recognize_text_ocr(cropped);
                    if (!text.empty()) {
                        statue::services::copy_text_to_clipboard(text);
                        std::cout << text << "\n";
                    } else {
                        std::cerr << "OCR recognized no text\n";
                    }
                } catch (const std::exception& e) {
                    std::cerr << "OCR failed: " << e.what() << "\n";
                    if (exit_code) {
                        *exit_code = 1;
                    }
                }
                return;
            }

            if (quick_mode) {
                auto png = statue::services::encode_surface_to_png(cropped);
                record_to_memory(cropped, png);
                if (output_path.has_value()) {
                    cropped->write_to_png(*output_path);
                    std::cout << "Saved " << cropped->get_width() << "x" << cropped->get_height()
                              << " to " << *output_path << "\n";
                } else if (!statue::services::copy_png_to_clipboard(png)) {
                    std::cerr << "Failed to copy PNG to clipboard\n";
                    if (exit_code) {
                        *exit_code = 1;
                    }
                }
                return;
            }

            statue::overlay::EditorWindow::Callbacks cb;
            cb.on_copy = [&, record_to_memory](Cairo::RefPtr<Cairo::ImageSurface> exported) {
                auto png = statue::services::encode_surface_to_png(exported);
                record_to_memory(exported, png);
                if (!statue::services::copy_png_to_clipboard(png)) {
                    std::cerr << "Failed to copy PNG to clipboard\n";
                    if (exit_code) {
                        *exit_code = 1;
                    }
                }
            };
            cb.on_save = [&, output_path, record_to_memory](Cairo::RefPtr<Cairo::ImageSurface> exported) {
                auto png = statue::services::encode_surface_to_png(exported);
                record_to_memory(exported, png);
                const std::string target = output_path.value_or("/tmp/statue_capture.png");
                exported->write_to_png(target);
                std::cout << "Saved to " << target << "\n";
            };
            cb.on_pin = [&, rect, scale, record_to_memory](Cairo::RefPtr<Cairo::ImageSurface> exported) {
                auto png = statue::services::encode_surface_to_png(exported);
                record_to_memory(exported, png);
                const int px = static_cast<int>(rect.x / scale);
                const int py = static_cast<int>(rect.y / scale);
                if (auto* pin = pin_manager.create_pin(
                        std::move(exported), std::move(png), scale, px, py)) {
                    app.add_window(*pin);
                }
            };
            cb.on_ocr = [](Cairo::RefPtr<Cairo::ImageSurface> exported) {
                try {
                    const auto text = statue::services::recognize_text_ocr(exported);
                    if (!text.empty()) {
                        statue::services::copy_text_to_clipboard(text);
                        std::cout << "OCR copied:\n" << text << "\n";
                    } else {
                        std::cerr << "OCR recognized no text\n";
                    }
                } catch (const std::exception& e) {
                    std::cerr << "OCR failed: " << e.what() << "\n";
                }
            };

            auto* editor = Gtk::make_managed<statue::overlay::EditorWindow>(
                std::move(cropped), scale, std::move(cb));
            app.add_window(*editor);
            editor->present();
        });
    app.add_window(*win);
    win->present();
}

int run_daemon(char* argv[]) {
    auto app = Gtk::Application::create("org.statue.Daemon");
    statue::overlay::PinManager pin_manager;
    statue::services::MemoryStack memory;
    std::unique_ptr<statue::app::DaemonDbusService> dbus_svc;

    app->signal_activate().connect([&]() {
        app->hold();
        statue::app::DaemonHandlers handlers;
        handlers.on_capture = [&]() {
            start_capture_flow(*app, pin_manager, memory, std::nullopt, false, false);
        };
        handlers.on_ocr_capture = [&]() {
            start_capture_flow(*app, pin_manager, memory, std::nullopt, false, true);
        };
        handlers.on_pin_clipboard = [&]() {
            auto png = statue::services::read_png_from_clipboard();
            if (!png.has_value()) {
                return;
            }
            auto surf = statue::services::decode_png_to_surface(*png);
            if (!surf) {
                return;
            }
            if (auto* pin = pin_manager.create_pin(
                    std::move(surf), std::move(*png), 1.0, 120, 120)) {
                app->add_window(*pin);
            }
        };
        handlers.on_toggle_pins = [&]() { pin_manager.toggle_visibility(); };
        handlers.on_close_all_pins = [&]() { pin_manager.close_all(); };

        dbus_svc = std::make_unique<statue::app::DaemonDbusService>(std::move(handlers));
        std::cout << "statue daemon listening on org.statue.Daemon\n";
    });

    int dummy_argc = 1;
    char* dummy_argv[] = {argv[0], nullptr};
    return app->run(dummy_argc, dummy_argv);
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
        if (arg1 == "daemon") {
            return run_daemon(argv);
        }
        if (arg1 == "capture" || arg1 == "ocr") {
            const bool ocr_only = (arg1 == "ocr");
            std::optional<std::string> output_path;
            bool quick_mode = false;
            for (int i = 2; i < argc; ++i) {
                const std::string_view opt = argv[i];
                if (!ocr_only && (opt == "-o" || opt == "--output") && i + 1 < argc) {
                    output_path = argv[++i];
                } else if (!ocr_only && opt == "--quick") {
                    quick_mode = true;
                } else {
                    std::cerr << "Unknown option: " << opt << "\n";
                    return 2;
                }
            }

            Gio::init();
            if (!output_path.has_value() && !quick_mode) {
                if (statue::app::try_invoke_daemon(ocr_only ? "OcrCapture" : "Capture")) {
                    return 0;
                }
            }

            int exit_code = 0;
            auto app = Gtk::Application::create("org.statue.App");
            statue::overlay::PinManager pin_manager;
            statue::services::MemoryStack memory;
            app->signal_activate().connect([&]() {
                start_capture_flow(
                    *app, pin_manager, memory, output_path, quick_mode, ocr_only, &exit_code);
            });
            int dummy_argc = 1;
            char* dummy_argv[] = {argv[0], nullptr};
            const int rc = app->run(dummy_argc, dummy_argv);
            return exit_code != 0 ? exit_code : rc;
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
        if (arg1 == "pin-clipboard") {
            Gio::init();
            if (statue::app::try_invoke_daemon("PinClipboard")) {
                return 0;
            }
            auto png = statue::services::read_png_from_clipboard();
            if (!png.has_value()) {
                std::cerr << "No PNG image found in clipboard\n";
                return 1;
            }
            auto surf = statue::services::decode_png_to_surface(*png);
            if (!surf) {
                std::cerr << "Failed to decode clipboard PNG\n";
                return 1;
            }
            auto app = Gtk::Application::create("org.statue.App");
            statue::overlay::PinManager pin_manager;
            app->signal_activate().connect([&]() {
                if (auto* pin = pin_manager.create_pin(
                        std::move(surf), std::move(*png), 1.0, 120, 120)) {
                    app->add_window(*pin);
                }
            });
            int dummy_argc = 1;
            char* dummy_argv[] = {argv[0], nullptr};
            return app->run(dummy_argc, dummy_argv);
        }
        if (arg1 == "toggle-pins") {
            Gio::init();
            if (!statue::app::try_invoke_daemon("TogglePins")) {
                std::cerr << "statue daemon is not running\n";
                return 1;
            }
            return 0;
        }
        if (arg1 == "close-pins") {
            Gio::init();
            if (!statue::app::try_invoke_daemon("CloseAllPins")) {
                std::cerr << "statue daemon is not running\n";
                return 1;
            }
            return 0;
        }
        if (arg1 == "history") {
            statue::services::MemoryStack memory;
            for (const auto& item : memory.items()) {
                std::cout << item.id << "  " << item.width << "x" << item.height
                          << "  " << item.bytes << "B  " << item.file_path << "\n";
            }
            return 0;
        }
        if (arg1 == "pin-history" && argc >= 3) {
            statue::services::MemoryStack memory;
            auto png = memory.load_png(argv[2]);
            if (!png.has_value()) {
                std::cerr << "History item not found: " << argv[2] << "\n";
                return 1;
            }
            auto surf = statue::services::decode_png_to_surface(*png);
            if (!surf) {
                std::cerr << "Failed to decode history PNG\n";
                return 1;
            }
            auto app = Gtk::Application::create("org.statue.App");
            statue::overlay::PinManager pin_manager;
            app->signal_activate().connect([&]() {
                if (auto* pin = pin_manager.create_pin(
                        std::move(surf), std::move(*png), 1.0, 120, 120)) {
                    app->add_window(*pin);
                }
            });
            int dummy_argc = 1;
            char* dummy_argv[] = {argv[0], nullptr};
            return app->run(dummy_argc, dummy_argv);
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
