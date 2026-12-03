#include "overlay/pin.hpp"

#include "overlay/layer_surface.hpp"
#include "services/clipboard.hpp"

#include <gdk/gdkkeysyms.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollerscroll.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>

#include <algorithm>
#include <cmath>

namespace statue::overlay {

PinWindow::PinWindow(std::uint64_t id,
                     std::vector<std::uint8_t> png_bytes,
                     Cairo::RefPtr<Cairo::ImageSurface> surface,
                     double base_scale,
                     int init_x,
                     int init_y,
                     PinManager* manager)
    : id_(id)
    , png_bytes_(std::move(png_bytes))
    , surface_(std::move(surface))
    , base_scale_(base_scale > 0.0 ? base_scale : 1.0)
    , pos_x_(init_x)
    , pos_y_(init_y)
    , last_used_(std::chrono::steady_clock::now())
    , manager_(manager) {
    if (surface_) {
        img_width_ = surface_->get_width();
        img_height_ = surface_->get_height();
    }

    set_decorated(false);
    set_name("statue-pin");

    LayerConfig cfg;
    cfg.ns = "statue-pin-" + std::to_string(id_);
    cfg.anchor_top = true;
    cfg.anchor_left = true;
    cfg.anchor_bottom = false;
    cfg.anchor_right = false;
    cfg.exclusive_zone = -1;
    cfg.margin_left = pos_x_;
    cfg.margin_top = pos_y_;
    cfg.keyboard_mode = KeyboardMode::OnDemand;
    configure_overlay_window(*this, cfg);

    update_size();
    area_.set_draw_func(sigc::mem_fun(*this, &PinWindow::on_draw));
    set_child(area_);

    // 左键拖拽移动贴图位置
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_begin().connect([this](double, double) {
        drag_origin_x_ = pos_x_;
        drag_origin_y_ = pos_y_;
    });
    drag->signal_drag_update().connect([this](double dx, double dy) {
        pos_x_ = drag_origin_x_ + static_cast<int>(std::lround(dx));
        pos_y_ = drag_origin_y_ + static_cast<int>(std::lround(dy));
        set_overlay_margins(*this, pos_x_, pos_y_);
    });
    area_.add_controller(drag);

    // 滚轮缩放；按住 Ctrl + 滚轮调节透明度
    auto scroll = Gtk::EventControllerScroll::create();
    scroll->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
    scroll->signal_scroll().connect(
        [this, scroll_raw = scroll.get()](double, double dy) -> bool {
            const auto state = scroll_raw->get_current_event_state();
            const bool ctrl =
                (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
            if (ctrl) {
                opacity_ = std::clamp(opacity_ - dy * 0.08, 0.15, 1.0);
                area_.queue_draw();
            } else {
                const double factor = (dy < 0) ? 1.1 : (1.0 / 1.1);
                zoom_ = std::clamp(zoom_ * factor, 0.2, 5.0);
                update_size();
                area_.queue_draw();
            }
            return true;
        },
        false);
    area_.add_controller(scroll);

    // 中键单击关闭贴图
    auto click = Gtk::GestureClick::create();
    click->set_button(GDK_BUTTON_MIDDLE);
    click->signal_pressed().connect([this](int, double, double) {
        if (manager_) {
            manager_->remove_pin(id_);
        } else {
            close();
        }
    });
    area_.add_controller(click);

    // 快捷键：Esc 关闭，Ctrl+C 复制，P 切换点击穿透
    auto key = Gtk::EventControllerKey::create();
    key->signal_key_pressed().connect(
        [this](guint keyval, guint, Gdk::ModifierType state) -> bool {
            const bool ctrl =
                (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
            if (keyval == GDK_KEY_Escape) {
                if (manager_) {
                    manager_->remove_pin(id_);
                } else {
                    close();
                }
                return true;
            }
            if (ctrl && (keyval == GDK_KEY_c || keyval == GDK_KEY_C)) {
                services::copy_png_to_clipboard(png_bytes_);
                return true;
            }
            if (keyval == GDK_KEY_p || keyval == GDK_KEY_P) {
                set_passthrough(!passthrough_);
                return true;
            }
            return false;
        },
        false);
    add_controller(key);
}

std::size_t PinWindow::decoded_bytes() const noexcept {
    if (!surface_) {
        return 0;
    }
    return static_cast<std::size_t>(surface_->get_stride()) * surface_->get_height();
}

void PinWindow::evict_decoded_surface() {
    surface_.reset();
}

void PinWindow::set_passthrough(bool enabled) {
    passthrough_ = enabled;
    set_overlay_passthrough(*this, enabled);
    set_overlay_keyboard_mode(*this, enabled ? KeyboardMode::None : KeyboardMode::OnDemand);
}

Cairo::RefPtr<Cairo::ImageSurface> PinWindow::ensure_surface() {
    last_used_ = std::chrono::steady_clock::now();
    if (!surface_ && !png_bytes_.empty()) {
        surface_ = services::decode_png_to_surface(png_bytes_);
        if (surface_) {
            img_width_ = surface_->get_width();
            img_height_ = surface_->get_height();
        }
        if (manager_) {
            manager_->enforce_lru(id_);
        }
    }
    return surface_;
}

void PinWindow::update_size() {
    const int w = std::max(24, static_cast<int>(std::lround((img_width_ / base_scale_) * zoom_)));
    const int h = std::max(24, static_cast<int>(std::lround((img_height_ / base_scale_) * zoom_)));
    area_.set_content_width(w);
    area_.set_content_height(h);
    set_default_size(w, h);
}

void PinWindow::on_draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height) {
    auto surf = ensure_surface();
    if (!surf) {
        return;
    }

    cr->save();
    cr->set_operator(Cairo::Context::Operator::SOURCE);
    cr->scale(zoom_ / base_scale_, zoom_ / base_scale_);
    cr->set_source(surf, 0.0, 0.0);
    cr->paint_with_alpha(opacity_);
    cr->restore();

    // 细边框提示置顶贴图边界
    cr->set_source_rgba(0.25, 0.72, 1.0, 0.85 * opacity_);
    cr->set_line_width(1.5);
    cr->rectangle(0.75, 0.75, width - 1.5, height - 1.5);
    cr->stroke();
}

PinManager::PinManager(std::size_t max_decoded_bytes)
    : max_decoded_bytes_(max_decoded_bytes) {}

PinWindow* PinManager::create_pin(Cairo::RefPtr<Cairo::ImageSurface> surface,
                                  std::vector<std::uint8_t> png_bytes,
                                  double scale,
                                  int x,
                                  int y) {
    if (png_bytes.empty() && surface) {
        png_bytes = services::encode_surface_to_png(surface);
    }
    if (!surface && !png_bytes.empty()) {
        surface = services::decode_png_to_surface(png_bytes);
    }
    if (!surface) {
        return nullptr;
    }

    const std::uint64_t id = next_id_++;
    auto pin = std::make_unique<PinWindow>(
        id, std::move(png_bytes), std::move(surface), scale, x, y, this);
    PinWindow* raw = pin.get();
    pins_.push_back(std::move(pin));
    enforce_lru(id);
    if (visible_) {
        raw->present();
    }
    return raw;
}

void PinManager::remove_pin(std::uint64_t id) {
    auto it = std::find_if(pins_.begin(), pins_.end(), [id](const auto& p) {
        return p->id() == id;
    });
    if (it != pins_.end()) {
        (*it)->close();
        pins_.erase(it);
    }
}

void PinManager::toggle_visibility() {
    visible_ = !visible_;
    for (auto& p : pins_) {
        if (visible_) {
            p->present();
        } else {
            p->hide();
        }
    }
}

void PinManager::close_all() {
    for (auto& p : pins_) {
        p->close();
    }
    pins_.clear();
}

std::size_t PinManager::total_decoded_bytes() const noexcept {
    std::size_t sum = 0;
    for (const auto& p : pins_) {
        sum += p->decoded_bytes();
    }
    return sum;
}

void PinManager::enforce_lru(std::uint64_t keep_id) {
    while (total_decoded_bytes() > max_decoded_bytes_) {
        PinWindow* victim = nullptr;
        for (const auto& p : pins_) {
            if (p->id() == keep_id || p->decoded_bytes() == 0) {
                continue;
            }
            if (!victim || p->last_used() < victim->last_used()) {
                victim = p.get();
            }
        }
        if (!victim) {
            break;
        }
        victim->evict_decoded_surface();
    }
}

}  // namespace statue::overlay
