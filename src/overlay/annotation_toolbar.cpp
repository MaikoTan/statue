#include "overlay/annotation_toolbar.hpp"
#include "util/i18n.hpp"

#include <gtkmm/cssprovider.h>
#include <gtkmm/drawingarea.h>
#include <librsvg/rsvg.h>
#include <pangomm/fontdescription.h>
#include <pangomm/layout.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>

namespace statue::overlay {

namespace {

const char* kToolbarCss = R"css(
#statue-float-toolbar, #statue-sub-toolbar {
    background-color: rgba(24, 28, 36, 0.94);
    border: 1px solid rgba(255, 255, 255, 0.16);
    border-radius: 8px;
    padding: 4px 6px;
}
#statue-float-toolbar button, #statue-sub-toolbar button {
    min-width: 28px;
    min-height: 28px;
    padding: 3px;
    border-radius: 5px;
    color: #eef2f8;
    background: transparent;
    border: 1px solid transparent;
}
#statue-float-toolbar button:hover, #statue-sub-toolbar button:hover {
    background-color: rgba(255, 255, 255, 0.14);
}
#statue-float-toolbar button:checked, #statue-sub-toolbar button:checked {
    background-color: rgba(46, 168, 255, 0.85);
    color: #ffffff;
}
#statue-float-toolbar separator, #statue-sub-toolbar separator {
    background-color: rgba(255, 255, 255, 0.18);
    min-width: 1px;
    margin: 4px 3px;
}
#statue-sub-toolbar button.color-swatch {
    min-width: 22px;
    min-height: 22px;
    padding: 2px;
    border-radius: 5px;
}
#statue-sub-toolbar button.color-swatch-active {
    border: 2px solid #ffffff;
    background-color: rgba(255, 255, 255, 0.16);
}
)css";

constexpr std::array<model::ColorRGBA, 8> kPalette{{
    {1.00, 0.22, 0.22, 1.0},  // 红
    {1.00, 0.62, 0.10, 1.0},  // 橙
    {1.00, 0.83, 0.16, 1.0},  // 黄
    {0.18, 0.84, 0.45, 1.0},  // 绿
    {0.12, 0.56, 1.00, 1.0},  // 蓝
    {0.65, 0.37, 0.92, 1.0},  // 紫
    {0.96, 0.97, 0.99, 1.0},  // 白
    {0.12, 0.14, 0.18, 1.0},  // 黑
}};

enum class IconKind {
    Move,
    Rect,
    Ellipse,
    Arrow,
    Line,
    Pen,
    Highlight,
    Mosaic,
    Text,
    Undo,
    Redo,
    OCR,
    Pin,
    Save,
    Copy,
    Close,
    SizeSmall,
    SizeMedium,
    SizeLarge,
    StyleOutline,
    StyleFill,
};

const char* icon_filename(IconKind kind) {
    switch (kind) {
        case IconKind::Move: return "move.svg";
        case IconKind::Rect: return "rect.svg";
        case IconKind::Ellipse: return "ellipse.svg";
        case IconKind::Arrow: return "arrow.svg";
        case IconKind::Line: return "line.svg";
        case IconKind::Pen: return "pen.svg";
        case IconKind::Highlight: return "highlight.svg";
        case IconKind::Mosaic: return "mosaic.svg";
        case IconKind::Text: return "text.svg";
        case IconKind::Undo: return "undo.svg";
        case IconKind::Redo: return "redo.svg";
        case IconKind::OCR: return "ocr.svg";
        case IconKind::Pin: return "pin.svg";
        case IconKind::Save: return "save.svg";
        case IconKind::Copy: return "copy.svg";
        case IconKind::Close: return "close.svg";
        case IconKind::StyleOutline: return "style-outline.svg";
        case IconKind::StyleFill: return "style-fill.svg";
        default: return nullptr;
    }
}

std::filesystem::path resolve_icon_path(const char* filename) {
    namespace fs = std::filesystem;
    if (!filename) {
        return {};
    }
#ifdef STATUE_INSTALL_ICON_DIR
    const fs::path installed = fs::path(STATUE_INSTALL_ICON_DIR) / filename;
    if (fs::exists(installed)) {
        return installed;
    }
#endif
#ifdef STATUE_SOURCE_ICON_DIR
    const fs::path src = fs::path(STATUE_SOURCE_ICON_DIR) / filename;
    if (fs::exists(src)) {
        return src;
    }
#endif
    return fs::path("assets/icons") / filename;
}

Gtk::DrawingArea* make_icon(IconKind kind) {
    auto* icon = Gtk::make_managed<Gtk::DrawingArea>();
    icon->set_content_width(18);
    icon->set_content_height(18);
    icon->set_halign(Gtk::Align::CENTER);
    icon->set_valign(Gtk::Align::CENTER);

    const std::filesystem::path svg_path = resolve_icon_path(icon_filename(kind));
    icon->set_draw_func([kind, svg_path](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        if (kind == IconKind::SizeSmall || kind == IconKind::SizeMedium ||
            kind == IconKind::SizeLarge) {
            const double cx = w * 0.5;
            const double cy = h * 0.5;
            const double r =
                (kind == IconKind::SizeSmall) ? 2.2 : (kind == IconKind::SizeMedium ? 4.0 : 6.0);
            cr->set_source_rgba(0.94, 0.96, 1.0, 1.0);
            cr->arc(cx, cy, r, 0.0, 2.0 * M_PI);
            cr->fill();
            return;
        }

        if (svg_path.empty()) {
            return;
        }
        GError* err = nullptr;
        RsvgHandle* handle = rsvg_handle_new_from_file(svg_path.c_str(), &err);
        if (err) {
            g_error_free(err);
        }
        if (!handle) {
            return;
        }

        const int scale_factor = 2;
        auto mask = Cairo::ImageSurface::create(
            Cairo::Surface::Format::ARGB32, w * scale_factor, h * scale_factor);
        auto mcr = Cairo::Context::create(mask);
        RsvgRectangle viewport{0.0, 0.0, static_cast<double>(w * scale_factor),
                               static_cast<double>(h * scale_factor)};
        rsvg_handle_render_document(handle, mcr->cobj(), &viewport, nullptr);
        g_object_unref(handle);

        if (kind == IconKind::Copy) {
            cr->set_source_rgba(0.32, 0.90, 0.50, 1.0);
        } else if (kind == IconKind::Close) {
            cr->set_source_rgba(1.0, 0.45, 0.45, 1.0);
        } else {
            cr->set_source_rgba(0.94, 0.96, 1.0, 1.0);
        }

        cr->save();
        cr->scale(1.0 / scale_factor, 1.0 / scale_factor);
        cr->mask(mask, 0.0, 0.0);
        cr->restore();
    });
    return icon;
}

void render_mosaic(const Cairo::RefPtr<Cairo::Context>& cr,
                   const Cairo::RefPtr<Cairo::ImageSurface>& base_surface,
                   const model::DrawCommand& cmd,
                   double sample_ox,
                   double sample_oy,
                   double draw_ox,
                   double draw_oy) {
    if (!base_surface) {
        return;
    }
    const int img_w = base_surface->get_width();
    const int img_h = base_surface->get_height();
    const int stride = base_surface->get_stride();
    const std::uint8_t* data = base_surface->get_data();
    if (!data) {
        return;
    }

    const int rel_left = static_cast<int>(std::floor(std::min(cmd.start.x, cmd.end.x)));
    const int rel_top = static_cast<int>(std::floor(std::min(cmd.start.y, cmd.end.y)));
    const int rel_right = static_cast<int>(std::ceil(std::max(cmd.start.x, cmd.end.x)));
    const int rel_bottom = static_cast<int>(std::ceil(std::max(cmd.start.y, cmd.end.y)));

    const int left = std::clamp(static_cast<int>(std::lround(sample_ox)) + rel_left, 0, img_w);
    const int top = std::clamp(static_cast<int>(std::lround(sample_oy)) + rel_top, 0, img_h);
    const int right = std::clamp(static_cast<int>(std::lround(sample_ox)) + rel_right, 0, img_w);
    const int bottom = std::clamp(static_cast<int>(std::lround(sample_oy)) + rel_bottom, 0, img_h);
    const int block = std::max(4, cmd.mosaic_block_size);
    const double delta_x = draw_ox - sample_ox;
    const double delta_y = draw_oy - sample_oy;

    for (int by = top; by < bottom; by += block) {
        const int bh = std::min(block, bottom - by);
        for (int bx = left; bx < right; bx += block) {
            const int bw = std::min(block, right - bx);
            std::uint64_t sum_b = 0, sum_g = 0, sum_r = 0, count = 0;
            for (int py = by; py < by + bh; ++py) {
                const std::uint8_t* row = data + static_cast<std::size_t>(py) * stride;
                for (int px = bx; px < bx + bw; ++px) {
                    const int i = px * 4;
                    sum_b += row[i + 0];
                    sum_g += row[i + 1];
                    sum_r += row[i + 2];
                    ++count;
                }
            }
            if (count > 0) {
                cr->set_source_rgba(static_cast<double>(sum_r) / (255.0 * count),
                                    static_cast<double>(sum_g) / (255.0 * count),
                                    static_cast<double>(sum_b) / (255.0 * count),
                                    1.0);
                cr->rectangle(bx + delta_x, by + delta_y, bw, bh);
                cr->fill();
            }
        }
    }
}

}  // namespace

void ensure_toolbar_css(const Glib::RefPtr<Gdk::Display>& display) {
    if (!display) {
        return;
    }
    static bool initialized = false;
    if (initialized) {
        return;
    }
    initialized = true;
    auto css = Gtk::CssProvider::create();
    css->load_from_string(kToolbarCss);
    Gtk::StyleContext::add_provider_for_display(
        display, css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

void render_draw_command(const Cairo::RefPtr<Cairo::Context>& cr,
                         const Cairo::RefPtr<Cairo::ImageSurface>& base_surface,
                         const model::DrawCommand& cmd,
                         double sample_ox,
                         double sample_oy,
                         double ox,
                         double oy) {
    const double sx = ox + cmd.start.x;
    const double sy = oy + cmd.start.y;
    const double ex = ox + cmd.end.x;
    const double ey = oy + cmd.end.y;
    const double x1 = std::min(sx, ex);
    const double y1 = std::min(sy, ey);
    const double w = std::abs(ex - sx);
    const double h = std::abs(ey - sy);

    switch (cmd.type) {
        case model::ToolType::Rect:
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->rectangle(x1, y1, w, h);
            if (cmd.filled) {
                cr->fill();
            } else {
                cr->set_line_width(cmd.line_width);
                cr->stroke();
            }
            break;

        case model::ToolType::Ellipse:
            if (w > 0.5 && h > 0.5) {
                cr->save();
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->translate(x1 + w * 0.5, y1 + h * 0.5);
                cr->scale(w * 0.5, h * 0.5);
                cr->arc(0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
                cr->restore();
                if (cmd.filled) {
                    cr->fill();
                } else {
                    cr->set_line_width(cmd.line_width);
                    cr->stroke();
                }
            }
            break;

        case model::ToolType::Line:
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->set_line_width(cmd.line_width);
            cr->set_line_cap(Cairo::Context::LineCap::ROUND);
            cr->move_to(sx, sy);
            cr->line_to(ex, ey);
            cr->stroke();
            break;

        case model::ToolType::Arrow: {
            const double dx = ex - sx;
            const double dy = ey - sy;
            const double len = std::hypot(dx, dy);
            if (len < 1.0) {
                break;
            }
            const double angle = std::atan2(dy, dx);
            const double head_len = std::max(12.0, cmd.line_width * 4.2);
            const double head_angle = 0.45;
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->set_line_width(cmd.line_width);
            cr->set_line_cap(Cairo::Context::LineCap::ROUND);
            cr->move_to(sx, sy);
            cr->line_to(ex - std::cos(angle) * (head_len * 0.65),
                        ey - std::sin(angle) * (head_len * 0.65));
            cr->stroke();

            cr->move_to(ex, ey);
            cr->line_to(ex - head_len * std::cos(angle - head_angle),
                        ey - head_len * std::sin(angle - head_angle));
            cr->line_to(ex - head_len * std::cos(angle + head_angle),
                        ey - head_len * std::sin(angle + head_angle));
            cr->close_path();
            cr->fill();
            break;
        }

        case model::ToolType::Freehand:
            if (cmd.points.size() >= 2) {
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->set_line_width(cmd.line_width);
                cr->set_line_cap(Cairo::Context::LineCap::ROUND);
                cr->set_line_join(Cairo::Context::LineJoin::ROUND);
                cr->move_to(ox + cmd.points[0].x, oy + cmd.points[0].y);
                for (std::size_t i = 1; i < cmd.points.size(); ++i) {
                    cr->line_to(ox + cmd.points[i].x, oy + cmd.points[i].y);
                }
                cr->stroke();
            }
            break;

        case model::ToolType::Highlight:
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, 0.35);
            cr->rectangle(x1, y1, w, h);
            cr->fill();
            break;

        case model::ToolType::Mosaic:
            render_mosaic(cr, base_surface, cmd, sample_ox, sample_oy, ox, oy);
            break;

        case model::ToolType::Text:
            if (!cmd.text.empty()) {
                cr->save();
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->move_to(sx, sy);
                auto layout = Pango::Layout::create(cr);
                Pango::FontDescription font;
                font.set_family("Sans");
                font.set_absolute_size(cmd.font_size * PANGO_SCALE);
                layout->set_font_description(font);
                layout->set_text(cmd.text);
                layout->show_in_cairo_context(cr);
                cr->restore();
            }
            break;
    }
}

AnnotationToolbar::AnnotationToolbar(bool include_move_tool, Callbacks callbacks)
    : Gtk::Box(Gtk::Orientation::VERTICAL, 4)
    , callbacks_(std::move(callbacks)) {
    setup_main_toolbar(include_move_tool);
    setup_sub_toolbar();

    toolbar_.set_halign(Gtk::Align::END);
    sub_toolbar_.set_halign(Gtk::Align::END);
    append(toolbar_);
    append(sub_toolbar_);

    update_sub_toolbar_visibility();
}

double AnnotationToolbar::line_width() const noexcept {
    switch (size_level_) {
        case 0: return 2.0;
        case 2: return 7.0;
        default: return 4.0;
    }
}

double AnnotationToolbar::font_size() const noexcept {
    switch (size_level_) {
        case 0: return 14.0;
        case 2: return 28.0;
        default: return 20.0;
    }
}

int AnnotationToolbar::mosaic_block_size() const noexcept {
    switch (size_level_) {
        case 0: return 8;
        case 2: return 22;
        default: return 14;
    }
}

void AnnotationToolbar::set_undo_redo_sensitive(bool can_undo, bool can_redo) {
    if (undo_btn_) {
        undo_btn_->set_sensitive(can_undo);
    }
    if (redo_btn_) {
        redo_btn_->set_sensitive(can_redo);
    }
}

void AnnotationToolbar::setup_main_toolbar(bool include_move_tool) {
    toolbar_.set_name("statue-float-toolbar");

    if (include_move_tool) {
        auto* move_btn = Gtk::make_managed<Gtk::ToggleButton>();
        move_btn->set_child(*make_icon(IconKind::Move));
        move_btn->set_tooltip_text(_("Move / Adjust selection"));
        move_btn->set_active(true);
        move_btn->signal_toggled().connect([this, move_btn]() {
            if (move_btn->get_active()) {
                active_tool_.reset();
                update_sub_toolbar_visibility();
                if (callbacks_.on_tool_changed) {
                    callbacks_.on_tool_changed();
                }
            }
        });
        group_head_ = move_btn;
        toolbar_.append(*move_btn);
        toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));
    }

    struct ToolDef {
        IconKind icon;
        const char* tip;
        model::ToolType type;
    };
    const std::array<ToolDef, 8> tools{{
        {IconKind::Rect, "Rectangle", model::ToolType::Rect},
        {IconKind::Ellipse, "Ellipse", model::ToolType::Ellipse},
        {IconKind::Arrow, "Arrow", model::ToolType::Arrow},
        {IconKind::Line, "Line", model::ToolType::Line},
        {IconKind::Pen, "Pen", model::ToolType::Freehand},
        {IconKind::Highlight, "Highlight", model::ToolType::Highlight},
        {IconKind::Mosaic, "Mosaic", model::ToolType::Mosaic},
        {IconKind::Text, "Text", model::ToolType::Text},
    }};

    for (std::size_t i = 0; i < tools.size(); ++i) {
        const auto& t = tools[i];
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_icon(t.icon));
        btn->set_tooltip_text(_(t.tip));
        if (!group_head_) {
            group_head_ = btn;
            btn->set_active(true);
            active_tool_ = t.type;
        } else {
            btn->set_group(*group_head_);
        }
        btn->signal_toggled().connect([this, btn, type = t.type]() {
            if (btn->get_active()) {
                active_tool_ = type;
                update_sub_toolbar_visibility();
                if (callbacks_.on_tool_changed) {
                    callbacks_.on_tool_changed();
                }
            }
        });
        toolbar_.append(*btn);
    }

    toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    undo_btn_ = Gtk::make_managed<Gtk::Button>();
    undo_btn_->set_child(*make_icon(IconKind::Undo));
    undo_btn_->set_tooltip_text(_("Undo (Ctrl+Z)"));
    undo_btn_->signal_clicked().connect([this]() {
        if (callbacks_.on_undo) {
            callbacks_.on_undo();
        }
    });
    toolbar_.append(*undo_btn_);

    redo_btn_ = Gtk::make_managed<Gtk::Button>();
    redo_btn_->set_child(*make_icon(IconKind::Redo));
    redo_btn_->set_tooltip_text(_("Redo (Ctrl+Y)"));
    redo_btn_->signal_clicked().connect([this]() {
        if (callbacks_.on_redo) {
            callbacks_.on_redo();
        }
    });
    toolbar_.append(*redo_btn_);
    set_undo_redo_sensitive(false, false);

    toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    auto* ocr_btn = Gtk::make_managed<Gtk::Button>();
    ocr_btn->set_child(*make_icon(IconKind::OCR));
    ocr_btn->set_tooltip_text(_("OCR"));
    ocr_btn->signal_clicked().connect([this]() {
        if (callbacks_.on_ocr) {
            callbacks_.on_ocr();
        }
    });
    toolbar_.append(*ocr_btn);

    auto* pin_btn = Gtk::make_managed<Gtk::Button>();
    pin_btn->set_child(*make_icon(IconKind::Pin));
    pin_btn->set_tooltip_text(_("Pin / Apply to pin"));
    pin_btn->signal_clicked().connect([this]() {
        if (callbacks_.on_pin) {
            callbacks_.on_pin();
        }
    });
    toolbar_.append(*pin_btn);

    auto* save_btn = Gtk::make_managed<Gtk::Button>();
    save_btn->set_child(*make_icon(IconKind::Save));
    save_btn->set_tooltip_text(_("Save (Ctrl+S)"));
    save_btn->signal_clicked().connect([this]() {
        if (callbacks_.on_save) {
            callbacks_.on_save();
        }
    });
    toolbar_.append(*save_btn);

    auto* close_btn = Gtk::make_managed<Gtk::Button>();
    close_btn->set_child(*make_icon(IconKind::Close));
    close_btn->set_tooltip_text(_("Cancel (Esc)"));
    close_btn->signal_clicked().connect([this]() {
        if (callbacks_.on_close) {
            callbacks_.on_close();
        }
    });
    toolbar_.append(*close_btn);

    auto* copy_btn = Gtk::make_managed<Gtk::Button>();
    copy_btn->set_child(*make_icon(IconKind::Copy));
    copy_btn->set_tooltip_text(_("Copy to clipboard (Enter)"));
    copy_btn->signal_clicked().connect([this]() {
        if (callbacks_.on_copy) {
            callbacks_.on_copy();
        }
    });
    toolbar_.append(*copy_btn);
}

void AnnotationToolbar::setup_sub_toolbar() {
    sub_toolbar_.set_name("statue-sub-toolbar");

    const std::array<std::pair<IconKind, const char*>, 3> sizes{{
        {IconKind::SizeSmall, "Thin / Small"},
        {IconKind::SizeMedium, "Medium"},
        {IconKind::SizeLarge, "Thick / Large"},
    }};
    Gtk::ToggleButton* first_size_btn = nullptr;
    for (int i = 0; i < 3; ++i) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_icon(sizes[i].first));
        btn->set_tooltip_text(_(sizes[i].second));
        if (!first_size_btn) {
            first_size_btn = btn;
        } else {
            btn->set_group(*first_size_btn);
        }
        if (i == size_level_) {
            btn->set_active(true);
        }
        btn->signal_toggled().connect([this, btn, lvl = i]() {
            if (btn->get_active()) {
                size_level_ = lvl;
            }
        });
        sub_toolbar_.append(*btn);
    }

    sub_toolbar_.append(style_sep_);
    auto* outline_btn = Gtk::make_managed<Gtk::ToggleButton>();
    outline_btn->set_child(*make_icon(IconKind::StyleOutline));
    outline_btn->set_tooltip_text(_("Outline"));
    outline_btn->set_active(true);
    outline_btn->signal_toggled().connect([this, outline_btn]() {
        if (outline_btn->get_active()) {
            active_filled_ = false;
        }
    });

    auto* fill_btn = Gtk::make_managed<Gtk::ToggleButton>();
    fill_btn->set_child(*make_icon(IconKind::StyleFill));
    fill_btn->set_tooltip_text(_("Fill"));
    fill_btn->set_group(*outline_btn);
    fill_btn->signal_toggled().connect([this, fill_btn]() {
        if (fill_btn->get_active()) {
            active_filled_ = true;
        }
    });

    style_box_.append(*outline_btn);
    style_box_.append(*fill_btn);
    sub_toolbar_.append(style_box_);

    sub_toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));
    for (std::size_t i = 0; i < kPalette.size(); ++i) {
        auto* btn = Gtk::make_managed<Gtk::Button>();
        btn->add_css_class("color-swatch");
        if (i == active_color_idx_) {
            btn->add_css_class("color-swatch-active");
        }
        auto* swatch = Gtk::make_managed<Gtk::DrawingArea>();
        swatch->set_content_width(14);
        swatch->set_content_height(14);
        swatch->set_halign(Gtk::Align::CENTER);
        swatch->set_valign(Gtk::Align::CENTER);
        const auto c = kPalette[i];
        swatch->set_draw_func([c](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
            cr->set_source_rgba(c.r, c.g, c.b, 1.0);
            cr->rectangle(1.0, 1.0, w - 2.0, h - 2.0);
            cr->fill();
        });
        btn->set_child(*swatch);
        btn->signal_clicked().connect([this, i]() {
            active_color_idx_ = i;
            active_color_ = kPalette[i];
            for (std::size_t j = 0; j < color_btns_.size(); ++j) {
                if (j == i) {
                    color_btns_[j]->add_css_class("color-swatch-active");
                } else {
                    color_btns_[j]->remove_css_class("color-swatch-active");
                }
            }
        });
        color_btns_.push_back(btn);
        color_box_.append(*btn);
    }
    sub_toolbar_.append(color_box_);
}

void AnnotationToolbar::update_sub_toolbar_visibility() {
    if (!active_tool_.has_value()) {
        sub_toolbar_.set_visible(false);
        return;
    }

    const bool show_style =
        (*active_tool_ == model::ToolType::Rect || *active_tool_ == model::ToolType::Ellipse);
    style_sep_.set_visible(show_style);
    style_box_.set_visible(show_style);

    const bool show_colors = (*active_tool_ != model::ToolType::Mosaic);
    color_box_.set_visible(show_colors);

    sub_toolbar_.set_visible(true);
}

}  // namespace statue::overlay
