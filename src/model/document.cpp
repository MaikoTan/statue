#include "model/document.hpp"

#include <pangomm/fontdescription.h>
#include <pangomm/layout.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace statue::model {

namespace {

void apply_line_dash(const Cairo::RefPtr<Cairo::Context>& cr, LineDash dash, double lw) {
    const double u = std::max(2.0, lw);
    switch (dash) {
        case LineDash::Solid:
            cr->unset_dash();
            break;
        case LineDash::Dashed:
            cr->set_dash(std::vector<double>{u * 3.0, u * 2.0}, 0.0);
            break;
        case LineDash::DashDot:
            cr->set_dash(std::vector<double>{u * 3.5, u * 1.5, u * 0.8, u * 1.5}, 0.0);
            break;
        case LineDash::Dotted:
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

}  // namespace

ScreenshotDocument::ScreenshotDocument(Cairo::RefPtr<Cairo::ImageSurface> original)
    : original_(std::move(original)) {
    if (!original_) {
        throw std::invalid_argument("ScreenshotDocument requires a valid original surface");
    }
}

int ScreenshotDocument::width() const noexcept {
    return original_->get_width();
}

int ScreenshotDocument::height() const noexcept {
    return original_->get_height();
}

void ScreenshotDocument::push_command(DrawCommand cmd) {
    if (cursor_ < commands_.size()) {
        commands_.erase(commands_.begin() + static_cast<std::ptrdiff_t>(cursor_), commands_.end());
    }
    commands_.push_back(std::move(cmd));
    cursor_ = commands_.size();
}

bool ScreenshotDocument::undo() noexcept {
    if (!can_undo()) {
        return false;
    }
    --cursor_;
    return true;
}

bool ScreenshotDocument::redo() noexcept {
    if (!can_redo()) {
        return false;
    }
    ++cursor_;
    return true;
}

void ScreenshotDocument::render_to(const Cairo::RefPtr<Cairo::Context>& cr,
                                   const DrawCommand* preview) const {
    cr->save();
    cr->set_operator(Cairo::Context::Operator::SOURCE);
    cr->set_source(original_, 0.0, 0.0);
    cr->paint();
    cr->restore();

    cr->save();
    cr->set_operator(Cairo::Context::Operator::OVER);
    for (std::size_t i = 0; i < cursor_; ++i) {
        render_command(cr, commands_[i]);
    }
    if (preview) {
        render_command(cr, *preview);
    }
    cr->restore();
}

Cairo::RefPtr<Cairo::ImageSurface> ScreenshotDocument::export_surface() const {
    auto out = Cairo::ImageSurface::create(
        Cairo::Surface::Format::ARGB32, original_->get_width(), original_->get_height());
    auto cr = Cairo::Context::create(out);
    render_to(cr);
    return out;
}

void ScreenshotDocument::render_command(const Cairo::RefPtr<Cairo::Context>& cr,
                                        const DrawCommand& cmd) const {
    const double x1 = std::min(cmd.start.x, cmd.end.x);
    const double y1 = std::min(cmd.start.y, cmd.end.y);
    const double x2 = std::max(cmd.start.x, cmd.end.x);
    const double y2 = std::max(cmd.start.y, cmd.end.y);
    const double w = x2 - x1;
    const double h = y2 - y1;

    switch (cmd.type) {
        case ToolType::Rect:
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

        case ToolType::Ellipse: {
            if (w <= 0.5 || h <= 0.5) {
                break;
            }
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
            break;
        }

        case ToolType::Line:
        case ToolType::Arrow: {
            const ArrowStyle arrow = (cmd.type == ToolType::Arrow && cmd.arrow_style == ArrowStyle::None)
                                         ? ArrowStyle::Single
                                         : cmd.arrow_style;
            const double dx = cmd.end.x - cmd.start.x;
            const double dy = cmd.end.y - cmd.start.y;
            const double len = std::hypot(dx, dy);
            if (len < 1.0) {
                break;
            }
            const double angle = std::atan2(dy, dx);
            const double head_len = std::max(12.0, cmd.line_width * 4.2);
            const double trim = (arrow == ArrowStyle::Single || arrow == ArrowStyle::Double)
                                    ? (head_len * 0.65)
                                    : 0.0;
            const double sx = (arrow == ArrowStyle::Double)
                                  ? (cmd.start.x + std::cos(angle) * trim)
                                  : cmd.start.x;
            const double sy = (arrow == ArrowStyle::Double)
                                  ? (cmd.start.y + std::sin(angle) * trim)
                                  : cmd.start.y;
            const double ex = (arrow == ArrowStyle::Single || arrow == ArrowStyle::Double)
                                  ? (cmd.end.x - std::cos(angle) * trim)
                                  : cmd.end.x;
            const double ey = (arrow == ArrowStyle::Single || arrow == ArrowStyle::Double)
                                  ? (cmd.end.y - std::sin(angle) * trim)
                                  : cmd.end.y;

            cr->save();
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            cr->set_line_width(cmd.line_width);
            cr->set_line_cap(Cairo::Context::LineCap::ROUND);
            apply_line_dash(cr, cmd.line_dash, cmd.line_width);
            cr->move_to(sx, sy);
            cr->line_to(ex, ey);
            cr->stroke();
            cr->restore();

            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
            if (arrow == ArrowStyle::Single) {
                draw_arrow_head(cr, cmd.end.x, cmd.end.y, angle, cmd.line_width, false);
            } else if (arrow == ArrowStyle::Open) {
                draw_arrow_head(cr, cmd.end.x, cmd.end.y, angle, cmd.line_width, true);
            } else if (arrow == ArrowStyle::Double) {
                draw_arrow_head(cr, cmd.end.x, cmd.end.y, angle, cmd.line_width, false);
                draw_arrow_head(cr, cmd.start.x, cmd.start.y, angle + M_PI, cmd.line_width, false);
            }
            break;
        }

        case ToolType::Freehand:
            if (cmd.points.size() >= 2) {
                cr->save();
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->set_line_width(cmd.line_width);
                cr->set_line_cap(Cairo::Context::LineCap::ROUND);
                cr->set_line_join(Cairo::Context::LineJoin::ROUND);
                apply_line_dash(cr, cmd.line_dash, cmd.line_width);
                cr->move_to(cmd.points[0].x, cmd.points[0].y);
                for (std::size_t i = 1; i < cmd.points.size(); ++i) {
                    cr->line_to(cmd.points[i].x, cmd.points[i].y);
                }
                cr->stroke();
                cr->restore();
            }
            break;

        case ToolType::Highlight:
            cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, 0.35);
            cr->rectangle(x1, y1, w, h);
            cr->fill();
            break;

        case ToolType::Mosaic:
            render_mosaic(cr, cmd);
            break;

        case ToolType::Text:
            if (!cmd.text.empty()) {
                cr->save();
                cr->set_source_rgba(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                cr->move_to(cmd.start.x, cmd.start.y);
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

void ScreenshotDocument::render_mosaic(const Cairo::RefPtr<Cairo::Context>& cr,
                                       const DrawCommand& cmd) const {
    const int img_w = original_->get_width();
    const int img_h = original_->get_height();
    const int stride = original_->get_stride();
    const std::uint8_t* data = original_->get_data();
    if (!data || img_w <= 0 || img_h <= 0) {
        return;
    }

    const int left = std::clamp(static_cast<int>(std::floor(std::min(cmd.start.x, cmd.end.x))), 0, img_w);
    const int top = std::clamp(static_cast<int>(std::floor(std::min(cmd.start.y, cmd.end.y))), 0, img_h);
    const int right = std::clamp(static_cast<int>(std::ceil(std::max(cmd.start.x, cmd.end.x))), 0, img_w);
    const int bottom = std::clamp(static_cast<int>(std::ceil(std::max(cmd.start.y, cmd.end.y))), 0, img_h);
    const int block = std::max(4, cmd.mosaic_block_size);

    for (int by = top; by < bottom; by += block) {
        const int bh = std::min(block, bottom - by);
        for (int bx = left; bx < right; bx += block) {
            const int bw = std::min(block, right - bx);
            std::uint64_t sum_b = 0;
            std::uint64_t sum_g = 0;
            std::uint64_t sum_r = 0;
            std::uint64_t count = 0;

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
                const double r = static_cast<double>(sum_r) / (255.0 * count);
                const double g = static_cast<double>(sum_g) / (255.0 * count);
                const double b = static_cast<double>(sum_b) / (255.0 * count);
                cr->set_source_rgba(r, g, b, 1.0);
                cr->rectangle(bx, by, bw, bh);
                cr->fill();
            }
        }
    }
}

}  // namespace statue::model
