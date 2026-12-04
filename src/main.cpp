#include "app/daemon.hpp"
#include "capture/kwin_screenshot2.hpp"
#include "overlay/layer_surface.hpp"
#include "overlay/pin.hpp"
#include "overlay/selection.hpp"
#include "services/clipboard.hpp"
#include "services/kwin_windows.hpp"
#include "services/memory.hpp"
#include "services/ocr.hpp"
#include "util/i18n.hpp"

#include <gdk/gdkkeysyms.h>
#include <giomm/init.h>
#include <glibmm/dispatcher.h>
#include <gtkmm/application.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/label.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/textview.h>
#include <gtkmm/window.h>

#include <csignal>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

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

// OCR 识别结果浮窗：先以「正在识别」占位，识别完成后就地更新文本，支持再次复制，按 Esc 关闭
class OcrResultWindow : public Gtk::Window {
public:
    OcrResultWindow() {
        set_title(_("OCR Result"));
        set_default_size(460, 260);

        auto* root = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
        root->set_margin(12);

        status_ = Gtk::make_managed<Gtk::Label>(_("Recognizing..."));
        status_->set_halign(Gtk::Align::START);
        root->append(*status_);

        auto* scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
        scroll->set_expand(true);
        view_ = Gtk::make_managed<Gtk::TextView>();
        view_->set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
        view_->set_editable(false);
        scroll->set_child(*view_);
        root->append(*scroll);

        auto* actions = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        actions->set_halign(Gtk::Align::END);

        auto* copy_btn = Gtk::make_managed<Gtk::Button>(_("Copy Text"));
        copy_btn->signal_clicked().connect([this]() {
            const std::string content = view_->get_buffer()->get_text();
            if (!content.empty() && statue::services::copy_text_to_clipboard(content)) {
                status_->set_text(_("Copied to clipboard"));
            }
        });
        actions->append(*copy_btn);

        auto* close_btn = Gtk::make_managed<Gtk::Button>(_("Close"));
        close_btn->set_tooltip_text("Esc");
        close_btn->signal_clicked().connect([this]() { close(); });
        actions->append(*close_btn);

        root->append(*actions);
        set_child(*root);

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

    // 识别结束后在主线程更新结果
    void set_result(const std::string& status, const std::string& text) {
        status_->set_text(status);
        view_->get_buffer()->set_text(text);
    }

private:
    Gtk::Label* status_ = nullptr;
    Gtk::TextView* view_ = nullptr;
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
              << "  statue toggle-passthrough          Toggle click-through of pinned windows (daemon)\n"
              << "  statue close-pins                  Close all pinned windows (daemon)\n"
              << "  statue history                     List session/cached screenshot history\n"
              << "  statue pin-history <ID>            Pin an image from history\n"
              << "  statue overlay-test                Launch layer-shell overlay test window\n";
}

// 后台异步执行 OCR 并弹出结果窗口，避免阻塞 GTK 主循环
void run_ocr_async(Gtk::Application& app,
                   Cairo::RefPtr<Cairo::ImageSurface> exported,
                   int* exit_code = nullptr) {
    auto* ocr_win = Gtk::make_managed<OcrResultWindow>();
    app.add_window(*ocr_win);
    ocr_win->present();

    struct OcrOutcome {
        std::mutex mu;
        std::string text;
        std::string error;
    };
    auto outcome = std::make_shared<OcrOutcome>();
    auto dispatcher = std::make_shared<Glib::Dispatcher>();
    dispatcher->connect(sigc::track_obj(
        [outcome, ocr_win, exit_code]() {
            std::string text;
            std::string error;
            {
                std::lock_guard<std::mutex> lock(outcome->mu);
                text = outcome->text;
                error = outcome->error;
            }
            std::string status;
            if (!error.empty()) {
                status = std::string(_("OCR failed: ")) + error;
                std::cerr << "OCR failed: " << error << "\n";
                if (exit_code) {
                    *exit_code = 1;
                }
            } else if (text.empty()) {
                status = _("No text recognized");
                std::cerr << "OCR recognized no text\n";
            } else if (!statue::services::copy_text_to_clipboard(text)) {
                status = _("Recognized, but failed to copy to clipboard");
                std::cout << text << "\n";
            } else {
                status = _("Recognized and copied to clipboard");
                std::cout << "OCR copied:\n" << text << "\n";
            }
            ocr_win->set_result(status, text);
        },
        *ocr_win));

    std::thread([exported = std::move(exported), outcome, dispatcher]() {
        std::string text;
        std::string error;
        try {
            text = statue::services::recognize_text_ocr(exported);
        } catch (const std::exception& e) {
            error = e.what();
        } catch (...) {
            error = "unknown error";
        }
        {
            std::lock_guard<std::mutex> lock(outcome->mu);
            outcome->text = std::move(text);
            outcome->error = std::move(error);
        }
        dispatcher->emit();
    }).detach();
}

// 为贴图管理器绑定右键菜单/工具栏中的 OCR 回调
void wire_pin_callbacks(Gtk::Application& app,
                        statue::overlay::PinManager& pin_manager,
                        int* exit_code = nullptr) {
    statue::overlay::PinManager::Callbacks cb;
    cb.on_ocr = [&app, exit_code](Cairo::RefPtr<Cairo::ImageSurface> surf) {
        run_ocr_async(app, std::move(surf), exit_code);
    };
    pin_manager.set_callbacks(std::move(cb));
}

void start_capture_flow(Gtk::Application& app,
                        statue::overlay::PinManager& pin_manager,
                        statue::services::MemoryStack& memory,
                        std::optional<std::string> output_path,
                        bool quick_mode,
                        bool ocr_only,
                        int* exit_code = nullptr,
                        std::vector<Cairo::RefPtr<Cairo::ImageSurface>>* history = nullptr,
                        std::optional<statue::util::RectI>* last_region = nullptr) {
    // 在截图前查询 KWin 当前可见窗口列表（按 Z 轴从顶到底排序）
    auto window_targets = statue::services::query_kwin_window_targets();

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

    // 交互式截图时额外捕获一份含鼠标指针的快照，供 ` 键切换显示指针
    const bool interactive = !quick_mode && !ocr_only;
    Cairo::RefPtr<Cairo::ImageSurface> cursor_surface;
    if (interactive) {
        try {
            auto cursor_shot = backend.capture_workspace(true);
            if (cursor_shot.valid() && cursor_shot.width == surface->get_width() &&
                cursor_shot.height == surface->get_height()) {
                cursor_surface = cursor_shot.to_cairo_surface();
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "cursor capture failed: %s\n", e.what());
        }
    }

    auto record_to_memory = [&memory](const Cairo::RefPtr<Cairo::ImageSurface>& surf,
                                      const std::vector<std::uint8_t>& png) {
        memory.push(png, surf->get_width(), surf->get_height());
    };

    auto run_ocr = [&app, exit_code](Cairo::RefPtr<Cairo::ImageSurface> exported) {
        run_ocr_async(app, std::move(exported), exit_code);
    };

    statue::overlay::SelectionWindow::Callbacks cb;
    cb.on_copy = [output_path, quick_mode, ocr_only, exit_code, record_to_memory, run_ocr](
                     Cairo::RefPtr<Cairo::ImageSurface> exported, statue::util::RectI) {
        if (ocr_only) {
            run_ocr(std::move(exported));
            return;
        }
        auto png = statue::services::encode_surface_to_png(exported);
        record_to_memory(exported, png);
        if (quick_mode && output_path.has_value()) {
            exported->write_to_png(*output_path);
            std::cout << "Saved " << exported->get_width() << "x" << exported->get_height()
                      << " to " << *output_path << "\n";
            return;
        }
        if (!statue::services::copy_png_to_clipboard(png)) {
            std::cerr << "Failed to copy PNG to clipboard\n";
            if (exit_code) {
                *exit_code = 1;
            }
        }
    };
    cb.on_save = [output_path, record_to_memory](
                     Cairo::RefPtr<Cairo::ImageSurface> exported, statue::util::RectI) {
        auto png = statue::services::encode_surface_to_png(exported);
        record_to_memory(exported, png);
        const std::string target = output_path.value_or("/tmp/statue_capture.png");
        exported->write_to_png(target);
        std::cout << "Saved to " << target << "\n";
    };
    cb.on_pin = [&app, &pin_manager, scale, record_to_memory](
                    Cairo::RefPtr<Cairo::ImageSurface> exported, statue::util::RectI rect) {
        auto png = statue::services::encode_surface_to_png(exported);
        record_to_memory(exported, png);
        const int px = static_cast<int>(rect.x / scale);
        const int py = static_cast<int>(rect.y / scale);
        if (auto* pin = pin_manager.create_pin(
                std::move(exported), std::move(png), scale, px, py)) {
            app.add_window(*pin);
        }
    };
    cb.on_ocr = [run_ocr](Cairo::RefPtr<Cairo::ImageSurface> exported, statue::util::RectI) {
        run_ocr(std::move(exported));
    };

    if (history) {
        cb.on_snapshot_confirmed = [history](const auto& snapshot) {            constexpr std::size_t budget = 64ULL * 1024 * 1024;
            const auto bytes = [](const auto& image) {
                return static_cast<std::size_t>(image->get_stride()) * image->get_height();
            };
            if (bytes(snapshot) > budget ||
                (!history->empty() && history->back() == snapshot)) {
                return;
            }
            history->push_back(snapshot);
            std::size_t total = 0;
            for (const auto& image : *history) {
                total += bytes(image);
            }
            while (total > budget || history->size() > 8) {
                total -= bytes(history->front());
                history->erase(history->begin());
            }
        };
    }
    if (last_region) {
        cb.on_region_confirmed = [last_region](statue::util::RectI rect) {
            if (!rect.is_empty()) {
                *last_region = rect;
            }
        };
    }
    std::optional<statue::util::RectI> previous_region;
    if (last_region) {
        previous_region = *last_region;
    }
    // F5 刷新：重新捕获整屏（含可选鼠标指针版本）并重建窗口目标
    cb.on_refresh = [interactive]()
        -> std::optional<statue::overlay::SelectionRefresh> {
        statue::capture::KWinScreenShot2Backend fresh_backend;
        try {
            auto fresh = fresh_backend.capture_workspace(false);
            if (!fresh.valid()) {
                return std::nullopt;
            }
            statue::overlay::SelectionRefresh result;
            result.surface = fresh.to_cairo_surface();
            result.scale = fresh.scale;
            result.window_targets = statue::services::query_kwin_window_targets();
            if (interactive) {
                try {
                    auto fresh_cursor = fresh_backend.capture_workspace(true);
                    if (fresh_cursor.valid() &&
                        fresh_cursor.width == fresh.width &&
                        fresh_cursor.height == fresh.height) {
                        result.cursor_surface = fresh_cursor.to_cairo_surface();
                    }
                } catch (const std::exception&) {
                }
            }
            return result;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "refresh capture failed: %s\n", e.what());
            return std::nullopt;
        }
    };
    auto* win = Gtk::make_managed<statue::overlay::SelectionWindow>(
        std::move(surface), scale, std::move(cb), std::move(window_targets),
        std::move(previous_region), std::move(cursor_surface));
    if (history) {
        win->load_history(*history);
    }
    app.add_window(*win);
    win->present();
}

int run_daemon(char* argv[]) {
    auto app = Gtk::Application::create("org.statue.Daemon");
    statue::overlay::PinManager pin_manager;
    statue::services::MemoryStack memory;
    // 会话级历史全屏快照：跨截图窗口保留，供 `,` / `.` 回退重选
    std::vector<Cairo::RefPtr<Cairo::ImageSurface>> capture_history;
    // 会话级最近一次成功截图区域（逻辑坐标），供 R 键恢复
    std::optional<statue::util::RectI> last_region;
    std::unique_ptr<statue::app::DaemonDbusService> dbus_svc;

    app->signal_activate().connect([&]() {
        app->hold();
        wire_pin_callbacks(*app, pin_manager);
        statue::app::DaemonHandlers handlers;
        handlers.on_capture = [&]() {
            start_capture_flow(*app, pin_manager, memory, std::nullopt, false, false, nullptr,
                               &capture_history, &last_region);
        };
        handlers.on_ocr_capture = [&]() {
            start_capture_flow(*app, pin_manager, memory, std::nullopt, false, true, nullptr,
                               &capture_history, &last_region);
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
        handlers.on_toggle_passthrough = [&]() { pin_manager.toggle_passthrough(); };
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
    statue::util::init_i18n();
    // 忽略 SIGPIPE：OCR/剪贴板子进程提前退出时写入管道会触发 EPIPE，
    // 默认处置会直接终止进程（表现为点击按钮后闪退），改为按错误返回值处理
    std::signal(SIGPIPE, SIG_IGN);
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
                wire_pin_callbacks(*app, pin_manager, &exit_code);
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
                wire_pin_callbacks(*app, pin_manager);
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
        if (arg1 == "toggle-passthrough") {
            Gio::init();
            if (!statue::app::try_invoke_daemon("TogglePassthrough")) {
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
                wire_pin_callbacks(*app, pin_manager);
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
