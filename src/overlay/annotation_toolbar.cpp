#include "overlay/annotation_toolbar.hpp"

#include "model/geometry.hpp"
#include "model/mosaic.hpp"
#include "util/i18n.hpp"

#include <gtkmm/cssprovider.h>
#include <gtkmm/gesturedrag.h>
#include <librsvg/rsvg.h>
#include <pangomm/fontdescription.h>
#include <pangomm/layout.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace statue::overlay {

namespace {

const char* kToolbarCss = R"css(
/* 贴图/编辑窗口自身不画底，避免展开工具栏后露出窗口默认底色 */
window#statue-pin, window#statue-editor {
    background-color: transparent;
}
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
#statue-sub-toolbar scale {
    min-width: 78px;
    padding: 0 4px;
}
#statue-sub-toolbar label.size-readout {
    color: #cbd5e1;
    font-size: 11px;
    min-width: 32px;
}
#statue-color-popover contents {
    background-color: rgba(24, 28, 36, 0.96);
    border: 1px solid rgba(255, 255, 255, 0.16);
    color: #eef2f8;
}
#statue-color-popover button {
    min-width: 28px;
    min-height: 28px;
    padding: 3px;
    border-radius: 5px;
    background: transparent;
    border: 1px solid rgba(255, 255, 255, 0.16);
}
#statue-color-popover button:hover {
    background-color: rgba(255, 255, 255, 0.14);
}
)css";

// 默认红色及常见高频颜色
constexpr std::array<model::ColorRGBA, 6> kPalette{{
    {0.94, 0.27, 0.27, 1.0},  // 红 (默认)
    {0.98, 0.65, 0.15, 1.0},  // 橙
    {0.18, 0.80, 0.44, 1.0},  // 绿
    {0.20, 0.56, 0.98, 1.0},  // 蓝
    {0.96, 0.97, 0.99, 1.0},  // 白
    {0.12, 0.14, 0.18, 1.0},  // 黑
}};

enum class IconKind {
    Move,
    Select,
    Rect,
    Ellipse,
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
    StyleOutline,
    StyleFill,
    Eyedropper,
};

const char* icon_filename(IconKind kind) {
    switch (kind) {
        case IconKind::Move: return "move.svg";
        case IconKind::Select: return "select.svg";
        case IconKind::Rect: return "rect.svg";
        case IconKind::Ellipse: return "ellipse.svg";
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
        case IconKind::Eyedropper: return "eyedropper.svg";
    }
    return nullptr;
}

std::filesystem::path detail_resolve_icon_path(const char* filename) {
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

void apply_line_dash(const Cairo::RefPtr<Cairo::Context>& cr, model::LineDash dash, double lw) {
    const double u = std::max(2.0, lw);
    switch (dash) {
        case model::LineDash::Solid:
            cr->unset_dash();
            break;
        case model::LineDash::Dashed:
            cr->set_dash(std::vector<double>{u * 3.0, u * 2.0}, 0.0);
            break;
        case model::LineDash::DashDot:
            cr->set_dash(std::vector<double>{u * 3.5, u * 1.5, u * 0.8, u * 1.5}, 0.0);
            break;
        case model::LineDash::Dotted:
            cr->set_dash(std::vector<double>{u * 0.6, u * 1.8}, 0.0);
            break;
    }
}

void draw_arrow_head(const Cairo::RefPtr<Cairo::Context>& cr,
                     double tip_x,
                     double tip_y,
                     double angle,
                     double lw,
                     bool open_style) {
    const double head_len = std::max(12.0, lw * 4.2);
    const double head_angle = 0.45;
    const double p1x = tip_x - head_len * std::cos(angle - head_angle);
    const double p1y = tip_y - head_len * std::sin(angle - head_angle);
    const double p2x = tip_x - head_len * std::cos(angle + head_angle);
    const double p2y = tip_y - head_len * std::sin(angle + head_angle);

    cr->save();
    cr->unset_dash();
    if (open_style) {
        cr->set_line_width(lw);
        cr->set_line_cap(Cairo::Context::LineCap::ROUND);
        cr->set_line_join(Cairo::Context::LineJoin::ROUND);
        cr->move_to(p1x, p1y);
        cr->line_to(tip_x, tip_y);
        cr->line_to(p2x, p2y);
        cr->stroke();
    } else {
        cr->move_to(tip_x, tip_y);
        cr->line_to(p1x, p1y);
        cr->line_to(p2x, p2y);
        cr->close_path();
        cr->fill();
    }
    cr->restore();
}

Gtk::DrawingArea* make_mosaic_style_preview(model::MosaicStyle style) {
    auto* area = Gtk::make_managed<Gtk::DrawingArea>();
    area->set_content_width(20);
    area->set_content_height(16);
    area->set_halign(Gtk::Align::CENTER);
    area->set_valign(Gtk::Align::CENTER);
    area->set_draw_func([style](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        if (style == model::MosaicStyle::Pixelate) {
            // 棋盘格：明暗交替的方块
            const int cell = 4;
            for (int y = 0; y < h; y += cell) {
                for (int x = 0; x < w; x += cell) {
                    const bool dark = ((x / cell) + (y / cell)) % 2 == 0;
                    cr->set_source_rgba(0.94, 0.96, 1.0, dark ? 0.95 : 0.45);
                    cr->rectangle(x, y, cell, cell);
                    cr->fill();
                }
            }
        } else {
            // 高斯模糊：柔和渐变球
            const double cx = w * 0.5;
            const double cy = h * 0.5;
            auto grad = Cairo::RadialGradient::create(cx, cy, 0.5, cx, cy, w * 0.45);
            grad->add_color_stop_rgba(0.0, 0.94, 0.96, 1.0, 1.0);
            grad->add_color_stop_rgba(1.0, 0.94, 0.96, 1.0, 0.25);
            cr->set_source(grad);
            cr->arc(cx, cy, w * 0.45, 0.0, 2.0 * M_PI);
            cr->fill();
        }
    });
    return area;
}

Gtk::DrawingArea* make_mosaic_shape_preview(model::MosaicShape shape) {
    auto* area = Gtk::make_managed<Gtk::DrawingArea>();
    area->set_content_width(20);
    area->set_content_height(16);
    area->set_halign(Gtk::Align::CENTER);
    area->set_valign(Gtk::Align::CENTER);
    area->set_draw_func([shape](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        cr->set_source_rgba(0.94, 0.96, 1.0, 0.9);
        switch (shape) {
            case model::MosaicShape::Rect:
                cr->set_line_width(1.6);
                cr->rectangle(1.5, 2.5, w - 3.0, h - 5.0);
                cr->stroke();
                break;
            case model::MosaicShape::Ellipse:
                cr->set_line_width(1.6);
                cr->arc(w * 0.5, h * 0.5, (w - 4.0) * 0.5, 0.0, 2.0 * M_PI);
                cr->stroke();
                break;
            case model::MosaicShape::Brush:
                cr->set_line_width(3.0);
                cr->set_line_cap(Cairo::Context::LineCap::ROUND);
                cr->move_to(3.0, h - 4.0);
                cr->line_to(w - 4.0, 4.0);
                cr->stroke();
                break;
        }
    });
    return area;
}

Gtk::DrawingArea* make_dash_preview(model::LineDash dash) {
    auto* area = Gtk::make_managed<Gtk::DrawingArea>();
    area->set_content_width(20);
    area->set_content_height(16);
    area->set_halign(Gtk::Align::CENTER);
    area->set_valign(Gtk::Align::CENTER);
    area->set_draw_func([dash](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        cr->set_source_rgba(0.94, 0.96, 1.0, 1.0);
        cr->set_line_width(2.0);
        cr->set_line_cap(Cairo::Context::LineCap::ROUND);
        switch (dash) {
            case model::LineDash::Solid:
                cr->unset_dash();
                break;
            case model::LineDash::Dashed:
                cr->set_dash(std::vector<double>{4.5, 3.0}, 0.0);
                break;
            case model::LineDash::DashDot:
                cr->set_dash(std::vector<double>{5.5, 2.2, 1.4, 2.2}, 0.0);
                break;
            case model::LineDash::Dotted:
                cr->set_dash(std::vector<double>{1.2, 2.8}, 0.0);
                break;
        }
        cr->move_to(2.0, h * 0.5);
        cr->line_to(w - 2.0, h * 0.5);
        cr->stroke();
    });
    return area;
}

Gtk::DrawingArea* make_arrow_preview(model::ArrowStyle style) {
    auto* area = Gtk::make_managed<Gtk::DrawingArea>();
    area->set_content_width(20);
    area->set_content_height(16);
    area->set_halign(Gtk::Align::CENTER);
    area->set_valign(Gtk::Align::CENTER);
    area->set_draw_func([style](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        const double cy = h * 0.5;
        const double sx = (style == model::ArrowStyle::Double) ? 5.5 : 2.5;
        const double ex = (style == model::ArrowStyle::None)
                              ? (w - 2.5)
                              : (style == model::ArrowStyle::Open ? w - 3.0 : w - 5.5);

        cr->set_source_rgba(0.94, 0.96, 1.0, 1.0);
        cr->set_line_width(1.8);
        cr->set_line_cap(Cairo::Context::LineCap::ROUND);
        cr->move_to(sx, cy);
        cr->line_to(ex, cy);
        cr->stroke();

        if (style == model::ArrowStyle::Single || style == model::ArrowStyle::Double) {
            cr->move_to(w - 2.0, cy);
            cr->line_to(w - 7.0, cy - 3.5);
            cr->line_to(w - 7.0, cy + 3.5);
            cr->close_path();
            cr->fill();
        }
        if (style == model::ArrowStyle::Double) {
            cr->move_to(2.0, cy);
            cr->line_to(7.0, cy - 3.5);
            cr->line_to(7.0, cy + 3.5);
            cr->close_path();
            cr->fill();
        }
        if (style == model::ArrowStyle::Open) {
            cr->move_to(w - 7.0, cy - 3.8);
            cr->line_to(w - 2.2, cy);
            cr->line_to(w - 7.0, cy + 3.8);
            cr->stroke();
        }
    });
    return area;
}

void hsv_to_rgb(double h, double s, double v, double& r, double& g, double& b) {
    h = std::fmod(std::fmod(h, 360.0) + 360.0, 360.0);
    const double c = v * s;
    const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = v - c;
    double r1 = 0.0, g1 = 0.0, b1 = 0.0;
    if (h < 60.0) {
        r1 = c; g1 = x;
    } else if (h < 120.0) {
        r1 = x; g1 = c;
    } else if (h < 180.0) {
        g1 = c; b1 = x;
    } else if (h < 240.0) {
        g1 = x; b1 = c;
    } else if (h < 300.0) {
        r1 = x; b1 = c;
    } else {
        r1 = c; b1 = x;
    }
    r = r1 + m;
    g = g1 + m;
    b = b1 + m;
}

void rgb_to_hsv(double r, double g, double b, double& h, double& s, double& v) {
    const double cmax = std::max({r, g, b});
    const double cmin = std::min({r, g, b});
    const double delta = cmax - cmin;
    v = cmax;
    s = (cmax > 1e-6) ? (delta / cmax) : 0.0;
    if (delta < 1e-6) {
        h = 0.0;
        return;
    }
    if (cmax == r) {
        h = 60.0 * std::fmod((g - b) / delta, 6.0);
    } else if (cmax == g) {
        h = 60.0 * ((b - r) / delta + 2.0);
    } else {
        h = 60.0 * ((r - g) / delta + 4.0);
    }
    if (h < 0.0) {
        h += 360.0;
    }
}

void render_mosaic(const Cairo::RefPtr<Cairo::Context>& cr,
                   const Cairo::RefPtr<Cairo::ImageSurface>& base_surface,
                   const model::DrawCommand& cmd,
                   double sample_ox,
                   double sample_oy,
                   double draw_ox,
                   double draw_oy) {
    // 委托共享实现，支持像素化/模糊样式与矩形/椭圆/画笔形状
    model::mosaic::render_effect(cr, base_surface, cmd, sample_ox, sample_oy, draw_ox, draw_oy);
}

}  // namespace

std::string resolve_icon_path(const char* filename) {
    return detail_resolve_icon_path(filename).string();
}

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

    // 绕包围盒中心旋转（马赛克按几何坐标绘制/取样，不支持旋转）
    const auto bbox = model::command_bbox(cmd);
    const bool apply_rotation =
        cmd.rotation != 0.0 && cmd.type != model::ToolType::Mosaic;
    if (apply_rotation) {
        const double ccx = ox + bbox.cx();
        const double ccy = oy + bbox.cy();
        cr->save();
        cr->translate(ccx, ccy);
        cr->rotate(cmd.rotation);
        cr->translate(-ccx, -ccy);
    }

    switch (cmd.type) {
        case model::ToolType::Rect:
            cr->save();
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->rectangle(x1, y1, w, h);
            if (cmd.filled) {
                cr->fill();
            } else {
                cr->set_line_width(cmd.line_width);
                apply_line_dash(cr, cmd.line_dash, cmd.line_width);
                cr->stroke();
            }
            cr->restore();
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
                    cr->save();
                    cr->set_line_width(cmd.line_width);
                    apply_line_dash(cr, cmd.line_dash, cmd.line_width);
                    cr->stroke();
                    cr->restore();
                }
            }
            break;

        case model::ToolType::Line:
        case model::ToolType::Arrow: {
            const model::ArrowStyle arrow =
                (cmd.type == model::ToolType::Arrow && cmd.arrow_style == model::ArrowStyle::None)
                    ? model::ArrowStyle::Single
                    : cmd.arrow_style;
            const double dx = ex - sx;
            const double dy = ey - sy;
            const double len = std::hypot(dx, dy);
            if (len < 1.0) {
                break;
            }
            const double angle = std::atan2(dy, dx);
            const double head_len = std::max(12.0, cmd.line_width * 4.2);
            const double trim = (arrow == model::ArrowStyle::Single ||
                                 arrow == model::ArrowStyle::Double)
                                    ? (head_len * 0.65)
                                    : 0.0;
            const double line_sx =
                (arrow == model::ArrowStyle::Double) ? (sx + std::cos(angle) * trim) : sx;
            const double line_sy =
                (arrow == model::ArrowStyle::Double) ? (sy + std::sin(angle) * trim) : sy;
            const double line_ex =
                (arrow == model::ArrowStyle::Single || arrow == model::ArrowStyle::Double)
                    ? (ex - std::cos(angle) * trim)
                    : ex;
            const double line_ey =
                (arrow == model::ArrowStyle::Single || arrow == model::ArrowStyle::Double)
                    ? (ey - std::sin(angle) * trim)
                    : ey;

            cr->save();
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->set_line_width(cmd.line_width);
            cr->set_line_cap(Cairo::Context::LineCap::ROUND);
            apply_line_dash(cr, cmd.line_dash, cmd.line_width);
            cr->move_to(line_sx, line_sy);
            cr->line_to(line_ex, line_ey);
            cr->stroke();
            cr->restore();

            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            if (arrow == model::ArrowStyle::Single) {
                draw_arrow_head(cr, ex, ey, angle, cmd.line_width, false);
            } else if (arrow == model::ArrowStyle::Open) {
                draw_arrow_head(cr, ex, ey, angle, cmd.line_width, true);
            } else if (arrow == model::ArrowStyle::Double) {
                draw_arrow_head(cr, ex, ey, angle, cmd.line_width, false);
                draw_arrow_head(cr, sx, sy, angle + M_PI, cmd.line_width, false);
            }
            break;
        }

        case model::ToolType::Freehand:
            if (cmd.points.size() >= 2) {
                cr->save();
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->set_line_width(cmd.line_width);
                cr->set_line_cap(Cairo::Context::LineCap::ROUND);
                cr->set_line_join(Cairo::Context::LineJoin::ROUND);
                apply_line_dash(cr, cmd.line_dash, cmd.line_width);
                cr->move_to(ox + cmd.points[0].x, oy + cmd.points[0].y);
                for (std::size_t i = 1; i < cmd.points.size(); ++i) {
                    cr->line_to(ox + cmd.points[i].x, oy + cmd.points[i].y);
                }
                cr->stroke();
                cr->restore();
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

    if (apply_rotation) {
        cr->restore();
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

    sync_hsv_from_active_color();
    update_sub_toolbar_visibility();
}

void AnnotationToolbar::set_element_mode(bool enabled) {
    if (element_mode_ == enabled) {
        return;
    }
    if (element_btn_) {
        element_btn_->set_active(enabled);
    } else {
        element_mode_ = enabled;
        update_sub_toolbar_visibility();
    }
}

double AnnotationToolbar::line_width() const noexcept {
    return size_value_;
}

double AnnotationToolbar::font_size() const noexcept {
    return 10.0 + size_value_ * 1.5;
}

int AnnotationToolbar::mosaic_block_size() const noexcept {
    return std::max(4, static_cast<int>(std::lround(size_value_ * 2.0)));
}
void AnnotationToolbar::set_undo_redo_sensitive(bool can_undo, bool can_redo) {
    if (undo_btn_) {
        undo_btn_->set_sensitive(can_undo);
    }
    if (redo_btn_) {
        redo_btn_->set_sensitive(can_redo);
    }
}

void AnnotationToolbar::set_custom_color(const model::ColorRGBA& color) {
    active_color_ = color;
    for (auto* btn : color_btns_) {
        btn->remove_css_class("color-swatch-active");
    }
    custom_color_btn_.add_css_class("color-swatch-active");
    sync_hsv_from_active_color();
    custom_swatch_.queue_draw();
}

void AnnotationToolbar::adjust_size(int steps) {
    const double next = std::clamp(size_value_ + steps, 1.0, 24.0);
    if (next == size_value_) {
        return;
    }
    size_value_ = next;
    if (size_scale_.get_value() != size_value_) {
        size_scale_.set_value(size_value_);
    }
    update_size_label();
}

void AnnotationToolbar::update_size_label() {
    char buf[16];
    if (active_tool_ == model::ToolType::Text) {
        std::snprintf(buf, sizeof(buf), "%dpx", static_cast<int>(std::lround(font_size())));
    } else if (active_tool_ == model::ToolType::Mosaic) {
        if (active_mosaic_style_ == model::MosaicStyle::Blur) {
            std::snprintf(buf, sizeof(buf), "%dpx", static_cast<int>(std::lround(size_value_)));
        } else if (active_mosaic_shape_ == model::MosaicShape::Brush) {
            std::snprintf(buf, sizeof(buf), "r%d", static_cast<int>(std::lround(mosaic_brush_radius())));
        } else {
            std::snprintf(buf, sizeof(buf), "%dpx", mosaic_block_size());
        }
    } else {
        std::snprintf(buf, sizeof(buf), "%dpx", static_cast<int>(std::lround(line_width())));
    }
    size_label_.set_text(buf);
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
                if (element_btn_ && element_btn_->get_active()) {
                    element_btn_->set_active(false);
                }
                active_tool_.reset();
                update_sub_toolbar_visibility();
                if (callbacks_.on_tool_changed) {
                    callbacks_.on_tool_changed();
                }
            }
        });
        group_head_ = move_btn;
        toolbar_.append(*move_btn);

        // 元素选择/编辑模式：与绘制工具互斥，拖动/缩放/旋转已添加的标注元素
        element_btn_ = Gtk::make_managed<Gtk::ToggleButton>();
        element_btn_->set_child(*make_icon(IconKind::Select));
        element_btn_->set_tooltip_text(_("Select / Edit elements"));
        element_btn_->signal_toggled().connect([this]() {
            element_mode_ = element_btn_->get_active();
            if (element_mode_) {
                active_tool_.reset();
            } else if (last_tool_.has_value()) {
                active_tool_ = last_tool_;
            }
            update_sub_toolbar_visibility();
            if (callbacks_.on_element_mode_changed) {
                callbacks_.on_element_mode_changed();
            }
        });
        toolbar_.append(*element_btn_);
        toolbar_.append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));
    }

    struct ToolDef {
        IconKind icon;
        const char* tip;
        model::ToolType type;
    };
    const std::array<ToolDef, 7> tools{{
        {IconKind::Rect, "Rectangle", model::ToolType::Rect},
        {IconKind::Ellipse, "Ellipse", model::ToolType::Ellipse},
        {IconKind::Line, "Line & Arrow", model::ToolType::Line},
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
            last_tool_ = t.type;
        } else {
            btn->set_group(*group_head_);
        }
        btn->signal_toggled().connect([this, btn, type = t.type]() {
            if (btn->get_active()) {
                if (element_btn_ && element_btn_->get_active()) {
                    element_btn_->set_active(false);
                }
                active_tool_ = type;
                last_tool_ = type;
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

    // 1. 粗细 / 字号 / 马赛克块大小滑块
    size_scale_.set_range(1.0, 24.0);
    size_scale_.set_increments(1.0, 4.0);
    size_scale_.set_value(size_value_);
    size_scale_.set_draw_value(false);
    size_scale_.set_tooltip_text(_("Size / Thickness"));
    size_scale_.signal_value_changed().connect([this]() {
        size_value_ = std::clamp(std::round(size_scale_.get_value()), 1.0, 24.0);
        update_size_label();
    });
    size_label_.add_css_class("size-readout");
    update_size_label();
    sub_toolbar_.append(size_scale_);
    sub_toolbar_.append(size_label_);

    // 2. 虚线样式（实线 / 虚线 / 点画线 / 点线）
    sub_toolbar_.append(dash_sep_);    struct DashDef {
        model::LineDash dash;
        const char* tip;
    };
    const std::array<DashDef, 4> dashes{{
        {model::LineDash::Solid, "Solid"},
        {model::LineDash::Dashed, "Dashed"},
        {model::LineDash::DashDot, "Dash-dot"},
        {model::LineDash::Dotted, "Dotted"},
    }};
    Gtk::ToggleButton* first_dash_btn = nullptr;
    for (const auto& d : dashes) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_dash_preview(d.dash));
        btn->set_tooltip_text(_(d.tip));
        if (!first_dash_btn) {
            first_dash_btn = btn;
            btn->set_active(true);
        } else {
            btn->set_group(*first_dash_btn);
        }
        btn->signal_toggled().connect([this, btn, dash = d.dash]() {
            if (btn->get_active()) {
                active_line_dash_ = dash;
            }
        });
        dash_box_.append(*btn);
    }
    sub_toolbar_.append(dash_box_);

    // 3. 箭头样式（无 / 单向 / 双向 / 开放）
    sub_toolbar_.append(arrow_sep_);
    struct ArrowDef {
        model::ArrowStyle style;
        const char* tip;
    };
    const std::array<ArrowDef, 4> arrows{{
        {model::ArrowStyle::None, "Plain line"},
        {model::ArrowStyle::Single, "Arrow"},
        {model::ArrowStyle::Double, "Double arrow"},
        {model::ArrowStyle::Open, "Open arrow"},
    }};
    Gtk::ToggleButton* first_arrow_btn = nullptr;
    for (const auto& a : arrows) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_arrow_preview(a.style));
        btn->set_tooltip_text(_(a.tip));
        if (!first_arrow_btn) {
            first_arrow_btn = btn;
            btn->set_active(true);
        } else {
            btn->set_group(*first_arrow_btn);
        }
        btn->signal_toggled().connect([this, btn, style = a.style]() {
            if (btn->get_active()) {
                active_arrow_style_ = style;
            }
        });
        arrow_box_.append(*btn);
    }
    sub_toolbar_.append(arrow_box_);

    // 4. 矩形/椭圆填充模式
    sub_toolbar_.append(style_sep_);    auto* outline_btn = Gtk::make_managed<Gtk::ToggleButton>();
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

    // 4.5 马赛克样式（像素化 / 模糊）与作用形状（矩形 / 椭圆 / 画笔）
    sub_toolbar_.append(mosaic_sep_);
    Gtk::ToggleButton* first_mosaic_style_btn = nullptr;
    struct MosaicStyleDef {
        model::MosaicStyle style;
        const char* tip;
    };
    const std::array<MosaicStyleDef, 2> mosaic_styles{{
        {model::MosaicStyle::Pixelate, "Pixelate"},
        {model::MosaicStyle::Blur, "Blur"},
    }};
    for (const auto& s : mosaic_styles) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_mosaic_style_preview(s.style));
        btn->set_tooltip_text(_(s.tip));
        if (!first_mosaic_style_btn) {
            first_mosaic_style_btn = btn;
            btn->set_active(true);
        } else {
            btn->set_group(*first_mosaic_style_btn);
        }
        btn->signal_toggled().connect([this, btn, style = s.style]() {
            if (btn->get_active()) {
                active_mosaic_style_ = style;
            }
        });
        mosaic_style_box_.append(*btn);
    }
    sub_toolbar_.append(mosaic_style_box_);

    Gtk::ToggleButton* first_mosaic_shape_btn = nullptr;
    struct MosaicShapeDef {
        model::MosaicShape shape;
        const char* tip;
    };
    const std::array<MosaicShapeDef, 3> mosaic_shapes{{
        {model::MosaicShape::Rect, "Mosaic rectangle"},
        {model::MosaicShape::Ellipse, "Mosaic ellipse"},
        {model::MosaicShape::Brush, "Mosaic brush"},
    }};
    for (const auto& s : mosaic_shapes) {
        auto* btn = Gtk::make_managed<Gtk::ToggleButton>();
        btn->set_child(*make_mosaic_shape_preview(s.shape));
        btn->set_tooltip_text(_(s.tip));
        if (!first_mosaic_shape_btn) {
            first_mosaic_shape_btn = btn;
            btn->set_active(true);
        } else {
            btn->set_group(*first_mosaic_shape_btn);
        }
        btn->signal_toggled().connect([this, btn, shape = s.shape]() {
            if (btn->get_active()) {
                active_mosaic_shape_ = shape;
            }
        });
        mosaic_shape_box_.append(*btn);
    }
    sub_toolbar_.append(mosaic_shape_box_);

    // 5. 常用色板 + 自定义 HSV 选色弹窗
    sub_toolbar_.append(color_sep_);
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
            for (std::size_t k = 0; k < color_btns_.size(); ++k) {
                if (k == i) {
                    color_btns_[k]->add_css_class("color-swatch-active");
                } else {
                    color_btns_[k]->remove_css_class("color-swatch-active");
                }
            }
            custom_color_btn_.remove_css_class("color-swatch-active");
            sync_hsv_from_active_color();
            custom_swatch_.queue_draw();
        });
        color_btns_.push_back(btn);
        color_box_.append(*btn);
    }

    setup_color_picker_popover();
    color_box_.append(custom_color_btn_);
    sub_toolbar_.append(color_box_);
}

void AnnotationToolbar::setup_color_picker_popover() {
    custom_swatch_.set_content_width(16);
    custom_swatch_.set_content_height(16);
    custom_swatch_.set_halign(Gtk::Align::CENTER);
    custom_swatch_.set_valign(Gtk::Align::CENTER);
    custom_swatch_.set_draw_func([this](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        // 绘制当前色块与细彩虹边，表明支持自定义选色
        cr->set_source_rgba(active_color_.r, active_color_.g, active_color_.b, 1.0);
        cr->arc(w * 0.5, h * 0.5, 5.5, 0.0, 2.0 * M_PI);
        cr->fill();
        cr->set_source_rgba(1.0, 1.0, 1.0, 0.85);
        cr->set_line_width(1.2);
        cr->arc(w * 0.5, h * 0.5, 6.2, 0.0, 2.0 * M_PI);
        cr->stroke();
    });

    custom_color_btn_.add_css_class("color-swatch");
    custom_color_btn_.set_child(custom_swatch_);
    custom_color_btn_.set_tooltip_text(_("Custom color"));
    custom_color_btn_.set_popover(color_popover_);
    color_popover_.set_name("statue-color-popover");

    auto* pop_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
    pop_box->set_margin(8);

    auto* picker_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);

    // SV 平面（横轴饱和度 S，纵轴明度 V）
    sv_area_.set_content_width(150);
    sv_area_.set_content_height(130);
    sv_area_.set_draw_func([this](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        double hr = 1.0, hg = 0.0, hb = 0.0;
        hsv_to_rgb(hue_, 1.0, 1.0, hr, hg, hb);

        auto sat_grad = Cairo::LinearGradient::create(0, 0, w, 0);
        sat_grad->add_color_stop_rgba(0.0, 1.0, 1.0, 1.0, 1.0);
        sat_grad->add_color_stop_rgba(1.0, hr, hg, hb, 1.0);
        cr->set_source(sat_grad);
        cr->rectangle(0, 0, w, h);
        cr->fill();

        auto val_grad = Cairo::LinearGradient::create(0, 0, 0, h);
        val_grad->add_color_stop_rgba(0.0, 0.0, 0.0, 0.0, 0.0);
        val_grad->add_color_stop_rgba(1.0, 0.0, 0.0, 0.0, 1.0);
        cr->set_source(val_grad);
        cr->rectangle(0, 0, w, h);
        cr->fill();

        const double cx = sat_ * w;
        const double cy = (1.0 - val_) * h;
        cr->set_source_rgba(1.0, 1.0, 1.0, 0.95);
        cr->set_line_width(1.6);
        cr->arc(cx, cy, 5.0, 0.0, 2.0 * M_PI);
        cr->stroke();
        cr->set_source_rgba(0.0, 0.0, 0.0, 0.85);
        cr->set_line_width(1.0);
        cr->arc(cx, cy, 3.8, 0.0, 2.0 * M_PI);
        cr->stroke();
    });

    auto sv_drag = Gtk::GestureDrag::create();
    auto update_sv = [this](double x, double y) {
        const int w = std::max(1, sv_area_.get_width());
        const int h = std::max(1, sv_area_.get_height());
        sat_ = std::clamp(x / w, 0.0, 1.0);
        val_ = std::clamp(1.0 - y / h, 0.0, 1.0);
        apply_hsv_to_active_color();
    };
    sv_drag->signal_drag_begin().connect([update_sv](double x, double y) { update_sv(x, y); });
    sv_drag->signal_drag_update().connect(
        [update_sv, drag_raw = sv_drag.get()](double dx, double dy) {
            double sx = 0.0, sy = 0.0;
            drag_raw->get_start_point(sx, sy);
            update_sv(sx + dx, sy + dy);
        });
    sv_area_.add_controller(sv_drag);
    picker_row->append(sv_area_);

    // Hue 色相条
    hue_area_.set_content_width(18);
    hue_area_.set_content_height(130);
    hue_area_.set_draw_func([this](const Cairo::RefPtr<Cairo::Context>& cr, int w, int h) {
        auto grad = Cairo::LinearGradient::create(0, 0, 0, h);
        grad->add_color_stop_rgba(0.0 / 6.0, 1.0, 0.0, 0.0, 1.0);
        grad->add_color_stop_rgba(1.0 / 6.0, 1.0, 1.0, 0.0, 1.0);
        grad->add_color_stop_rgba(2.0 / 6.0, 0.0, 1.0, 0.0, 1.0);
        grad->add_color_stop_rgba(3.0 / 6.0, 0.0, 1.0, 1.0, 1.0);
        grad->add_color_stop_rgba(4.0 / 6.0, 0.0, 0.0, 1.0, 1.0);
        grad->add_color_stop_rgba(5.0 / 6.0, 1.0, 0.0, 1.0, 1.0);
        grad->add_color_stop_rgba(6.0 / 6.0, 1.0, 0.0, 0.0, 1.0);
        cr->set_source(grad);
        cr->rectangle(0, 0, w, h);
        cr->fill();

        const double cy = (hue_ / 360.0) * h;
        cr->set_source_rgba(1.0, 1.0, 1.0, 0.95);
        cr->set_line_width(2.0);
        cr->rectangle(1.0, cy - 2.0, w - 2.0, 4.0);
        cr->stroke();
    });

    auto hue_drag = Gtk::GestureDrag::create();
    auto update_hue = [this](double y) {
        const int h = std::max(1, hue_area_.get_height());
        hue_ = std::clamp(y / h, 0.0, 1.0) * 360.0;
        apply_hsv_to_active_color();
    };
    hue_drag->signal_drag_begin().connect([update_hue](double, double y) { update_hue(y); });
    hue_drag->signal_drag_update().connect(
        [update_hue, drag_raw = hue_drag.get()](double, double dy) {
            double sx = 0.0, sy = 0.0;
            drag_raw->get_start_point(sx, sy);
            update_hue(sy + dy);
        });
    hue_area_.add_controller(hue_drag);
    picker_row->append(hue_area_);
    pop_box->append(*picker_row);

    // Hex 输入与可选取色器按钮
    auto* bottom_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
    hex_entry_.set_width_chars(8);
    hex_entry_.set_max_length(7);
    hex_entry_.signal_activate().connect([this]() {
        std::string s = hex_entry_.get_text();
        if (!s.empty() && s[0] == '#') {
            s.erase(0, 1);
        }
        if (s.size() == 6 &&
            std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) {
            const int r = std::stoi(s.substr(0, 2), nullptr, 16);
            const int g = std::stoi(s.substr(2, 2), nullptr, 16);
            const int b = std::stoi(s.substr(4, 2), nullptr, 16);
            set_custom_color({r / 255.0, g / 255.0, b / 255.0, 1.0});
        }
    });
    bottom_row->append(hex_entry_);

    if (callbacks_.on_request_eyedropper) {
        auto* pick_btn = Gtk::make_managed<Gtk::Button>();
        pick_btn->set_child(*make_icon(IconKind::Eyedropper));
        pick_btn->set_tooltip_text(_("Pick color from screen"));
        pick_btn->signal_clicked().connect([this]() {
            color_popover_.popdown();
            if (callbacks_.on_request_eyedropper) {
                callbacks_.on_request_eyedropper();
            }
        });
        bottom_row->append(*pick_btn);
    }

    pop_box->append(*bottom_row);
    color_popover_.set_child(*pop_box);
}

void AnnotationToolbar::sync_hsv_from_active_color() {
    if (updating_color_ui_) {
        return;
    }
    updating_color_ui_ = true;
    rgb_to_hsv(active_color_.r, active_color_.g, active_color_.b, hue_, sat_, val_);
    char hex[16];
    std::snprintf(hex, sizeof(hex), "#%02X%02X%02X",
                  static_cast<int>(std::lround(active_color_.r * 255.0)),
                  static_cast<int>(std::lround(active_color_.g * 255.0)),
                  static_cast<int>(std::lround(active_color_.b * 255.0)));
    hex_entry_.set_text(hex);
    sv_area_.queue_draw();
    hue_area_.queue_draw();
    updating_color_ui_ = false;
}

void AnnotationToolbar::apply_hsv_to_active_color() {
    if (updating_color_ui_) {
        return;
    }
    updating_color_ui_ = true;
    double r = 0.0, g = 0.0, b = 0.0;
    hsv_to_rgb(hue_, sat_, val_, r, g, b);
    active_color_ = {r, g, b, 1.0};
    for (auto* btn : color_btns_) {
        btn->remove_css_class("color-swatch-active");
    }
    custom_color_btn_.add_css_class("color-swatch-active");

    char hex[16];
    std::snprintf(hex, sizeof(hex), "#%02X%02X%02X",
                  static_cast<int>(std::lround(r * 255.0)),
                  static_cast<int>(std::lround(g * 255.0)),
                  static_cast<int>(std::lround(b * 255.0)));
    hex_entry_.set_text(hex);
    sv_area_.queue_draw();
    hue_area_.queue_draw();
    custom_swatch_.queue_draw();
    updating_color_ui_ = false;
}

void AnnotationToolbar::update_sub_toolbar_visibility() {
    const bool has_tool = active_tool_.has_value();
    sub_toolbar_.set_visible(has_tool);
    if (!has_tool) {
        return;
    }
    const auto t = *active_tool_;
    const bool is_mosaic = (t == model::ToolType::Mosaic);
    const bool show_dash = (t == model::ToolType::Rect || t == model::ToolType::Ellipse ||
                            t == model::ToolType::Line || t == model::ToolType::Freehand);
    const bool show_arrow = (t == model::ToolType::Line);
    const bool show_fill = (t == model::ToolType::Rect || t == model::ToolType::Ellipse);
    const bool show_color = (t != model::ToolType::Mosaic);

    dash_sep_.set_visible(show_dash);
    dash_box_.set_visible(show_dash);
    arrow_sep_.set_visible(show_arrow);
    arrow_box_.set_visible(show_arrow);
    style_sep_.set_visible(show_fill);
    style_box_.set_visible(show_fill);
    mosaic_sep_.set_visible(is_mosaic);
    mosaic_style_box_.set_visible(is_mosaic);
    mosaic_shape_box_.set_visible(is_mosaic);
    color_sep_.set_visible(show_color);
    color_box_.set_visible(show_color);
    update_size_label();
}

}  // namespace statue::overlay
