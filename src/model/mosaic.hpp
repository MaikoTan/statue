#pragma once

#include "model/commands.hpp"

#include <cairomm/context.h>
#include <cairomm/surface.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace statue::model::mosaic {

namespace detail {

// 对 ARGB32 缓冲区做一次可分离的箱式模糊（水平 + 垂直），重复多次逼近高斯分布
inline void box_blur(std::vector<std::uint8_t>& buf,
                     int w,
                     int h,
                     int radius,
                     int passes = 3) {
    if (w <= 0 || h <= 0 || radius < 1) {
        return;
    }
    const int r = std::min(radius, std::max(1, std::min(w, h) / 2));
    std::vector<std::uint8_t> tmp(buf.size());

    for (int pass = 0; pass < passes; ++pass) {
        // 水平方向
        for (int y = 0; y < h; ++y) {
            const std::uint8_t* row = buf.data() + static_cast<std::size_t>(y) * w * 4;
            std::uint8_t* trow = tmp.data() + static_cast<std::size_t>(y) * w * 4;
            for (int x = 0; x < w; ++x) {
                int sum[4] = {0, 0, 0, 0};
                int count = 0;
                for (int k = -r; k <= r; ++k) {
                    const int sx = std::clamp(x + k, 0, w - 1);
                    const int i = sx * 4;
                    sum[0] += row[i + 0];
                    sum[1] += row[i + 1];
                    sum[2] += row[i + 2];
                    sum[3] += row[i + 3];
                    ++count;
                }
                const int o = x * 4;
                trow[o + 0] = static_cast<std::uint8_t>(sum[0] / count);
                trow[o + 1] = static_cast<std::uint8_t>(sum[1] / count);
                trow[o + 2] = static_cast<std::uint8_t>(sum[2] / count);
                trow[o + 3] = static_cast<std::uint8_t>(sum[3] / count);
            }
        }
        buf.swap(tmp);

        // 垂直方向
        for (int y = 0; y < h; ++y) {
            std::uint8_t* trow = tmp.data() + static_cast<std::size_t>(y) * w * 4;
            for (int x = 0; x < w; ++x) {
                int sum[4] = {0, 0, 0, 0};
                int count = 0;
                for (int k = -r; k <= r; ++k) {
                    const int sy = std::clamp(y + k, 0, h - 1);
                    const std::uint8_t* srow = buf.data() + static_cast<std::size_t>(sy) * w * 4;
                    const int i = x * 4;
                    sum[0] += srow[i + 0];
                    sum[1] += srow[i + 1];
                    sum[2] += srow[i + 2];
                    sum[3] += srow[i + 3];
                    ++count;
                }
                const int o = x * 4;
                trow[o + 0] = static_cast<std::uint8_t>(sum[0] / count);
                trow[o + 1] = static_cast<std::uint8_t>(sum[1] / count);
                trow[o + 2] = static_cast<std::uint8_t>(sum[2] / count);
                trow[o + 3] = static_cast<std::uint8_t>(sum[3] / count);
            }
        }
        buf.swap(tmp);
    }
}

inline void pixelate(std::vector<std::uint8_t>& buf, int w, int h, int block) {
    if (w <= 0 || h <= 0) {
        return;
    }
    const int bs = std::max(2, block);
    std::vector<std::uint8_t> out(buf.size());
    for (int by = 0; by < h; by += bs) {
        const int bh = std::min(bs, h - by);
        for (int bx = 0; bx < w; bx += bs) {
            const int bw = std::min(bs, w - bx);
            std::uint64_t sum[4] = {0, 0, 0, 0};
            std::uint64_t count = 0;
            for (int py = by; py < by + bh; ++py) {
                for (int px = bx; px < bx + bw; ++px) {
                    const int i = (py * w + px) * 4;
                    sum[0] += buf[i + 0];
                    sum[1] += buf[i + 1];
                    sum[2] += buf[i + 2];
                    sum[3] += buf[i + 3];
                    ++count;
                }
            }
            if (count == 0) {
                continue;
            }
            for (int py = by; py < by + bh; ++py) {
                for (int px = bx; px < bx + bw; ++px) {
                    const int i = (py * w + px) * 4;
                    out[i + 0] = static_cast<std::uint8_t>(sum[0] / count);
                    out[i + 1] = static_cast<std::uint8_t>(sum[1] / count);
                    out[i + 2] = static_cast<std::uint8_t>(sum[2] / count);
                    out[i + 3] = static_cast<std::uint8_t>(sum[3] / count);
                }
            }
        }
    }
    buf.swap(out);
}

}  // namespace detail

// 渲染马赛克/模糊效果：支持像素化与高斯近似模糊两种样式，
// 以及矩形、椭圆、画笔三种作用形状。sample_* 为取样原图的偏移，draw_* 为绘制目标偏移。
inline void render_effect(const Cairo::RefPtr<Cairo::Context>& cr,
                          const Cairo::RefPtr<Cairo::ImageSurface>& base,
                          const DrawCommand& cmd,
                          double sample_ox,
                          double sample_oy,
                          double draw_ox,
                          double draw_oy) {
    if (!cr || !base) {
        return;
    }
    const int img_w = base->get_width();
    const int img_h = base->get_height();
    const int stride = base->get_stride();
    const std::uint8_t* src = base->get_data();
    if (!src || img_w <= 0 || img_h <= 0) {
        return;
    }

    // 1. 计算作用区域包围盒（源图像素坐标：命令坐标为相对值，需叠加取样偏移）
    const double sx = sample_ox;
    const double sy = sample_oy;
    double min_x = 0.0, min_y = 0.0, max_x = 0.0, max_y = 0.0;
    if (cmd.mosaic_shape == MosaicShape::Brush && !cmd.points.empty()) {
        min_x = max_x = cmd.points[0].x + sx;
        min_y = max_y = cmd.points[0].y + sy;
        for (const auto& p : cmd.points) {
            min_x = std::min(min_x, p.x + sx);
            max_x = std::max(max_x, p.x + sx);
            min_y = std::min(min_y, p.y + sy);
            max_y = std::max(max_y, p.y + sy);
        }
    } else {
        min_x = std::min(cmd.start.x, cmd.end.x) + sx;
        max_x = std::max(cmd.start.x, cmd.end.x) + sx;
        min_y = std::min(cmd.start.y, cmd.end.y) + sy;
        max_y = std::max(cmd.start.y, cmd.end.y) + sy;
    }

    const bool blur = (cmd.mosaic_style == MosaicStyle::Blur);
    const int blur_radius = std::max(1, static_cast<int>(std::lround(cmd.mosaic_blur_radius)));
    const int brush_radius = std::max(2, static_cast<int>(std::lround(cmd.mosaic_brush_radius)));

    // 模糊需要向外取样余量；画笔需要笔刷半径余量
    int margin = 0;
    if (blur) {
        margin = blur_radius * 3 + 2;
    } else if (cmd.mosaic_shape == MosaicShape::Brush) {
        margin = brush_radius + 2;
    } else {
        margin = std::max(2, cmd.mosaic_block_size);
    }

    const int left = std::clamp(static_cast<int>(std::floor(min_x)) - margin, 0, img_w);
    const int top = std::clamp(static_cast<int>(std::floor(min_y)) - margin, 0, img_h);
    const int right = std::clamp(static_cast<int>(std::ceil(max_x)) + margin, 0, img_w);
    const int bottom = std::clamp(static_cast<int>(std::ceil(max_y)) + margin, 0, img_h);
    const int rw = right - left;
    const int rh = bottom - top;
    if (rw <= 0 || rh <= 0) {
        return;
    }

    // 2. 复制区域像素
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(rw) * rh * 4);
    for (int y = 0; y < rh; ++y) {
        const std::uint8_t* srow = src + static_cast<std::size_t>(top + y) * stride;
        std::uint8_t* drow = pixels.data() + static_cast<std::size_t>(y) * rw * 4;
        std::copy(srow + static_cast<std::size_t>(left) * 4,
                  srow + static_cast<std::size_t>(left + rw) * 4,
                  drow);
    }

    // 3. 应用效果
    if (blur) {
        detail::box_blur(pixels, rw, rh, blur_radius);
    } else {
        detail::pixelate(pixels, rw, rh, cmd.mosaic_block_size);
    }

    // 4. 构建遮罩（作用形状）
    auto mask = Cairo::ImageSurface::create(Cairo::Surface::Format::A8, rw, rh);
    auto mcr = Cairo::Context::create(mask);
    mcr->set_operator(Cairo::Context::Operator::SOURCE);
    mcr->set_source_rgba(1.0, 1.0, 1.0, 1.0);
    switch (cmd.mosaic_shape) {
        case MosaicShape::Rect:
            mcr->rectangle(min_x - left, min_y - top, max_x - min_x, max_y - min_y);
            mcr->fill();
            break;
        case MosaicShape::Ellipse: {
            const double cx = (min_x + max_x) * 0.5 - left;
            const double cy = (min_y + max_y) * 0.5 - top;
            const double rx = (max_x - min_x) * 0.5;
            const double ry = (max_y - min_y) * 0.5;
            mcr->save();
            mcr->translate(cx, cy);
            mcr->scale(std::max(rx, 0.5), std::max(ry, 0.5));
            mcr->arc(0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
            mcr->restore();
            mcr->fill();
            break;
        }
        case MosaicShape::Brush: {
            mcr->set_line_width(static_cast<double>(brush_radius) * 2.0);
            mcr->set_line_cap(Cairo::Context::LineCap::ROUND);
            mcr->set_line_join(Cairo::Context::LineJoin::ROUND);
            bool first = true;
            for (const auto& p : cmd.points) {
                const double px = p.x + sx - left;
                const double py = p.y + sy - top;
                if (first) {
                    mcr->move_to(px, py);
                    first = false;
                } else {
                    mcr->line_to(px, py);
                }
            }
            if (!cmd.points.empty()) {
                mcr->stroke();
            }
            break;
        }
    }

    // 5. 合成到目标位置：先在临时 surface 上用遮罩裁出作用区域，再以 OVER 叠加
    auto region = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, rw, rh);
    {
        auto data = region->get_data();
        for (int y = 0; y < rh; ++y) {
            std::copy(pixels.begin() + static_cast<std::ptrdiff_t>(y) * rw * 4,
                      pixels.begin() + static_cast<std::ptrdiff_t>(y + 1) * rw * 4,
                      data + static_cast<std::ptrdiff_t>(y) * region->get_stride());
        }
        region->mark_dirty();
    }

    auto layer = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, rw, rh);
    {
        auto lcr = Cairo::Context::create(layer);
        lcr->set_operator(Cairo::Context::Operator::SOURCE);
        lcr->set_source(region, 0.0, 0.0);
        lcr->paint();
        lcr->set_operator(Cairo::Context::Operator::DEST_IN);
        lcr->set_source(mask, 0.0, 0.0);
        lcr->paint();
    }

    cr->save();
    cr->set_operator(Cairo::Context::Operator::OVER);
    cr->set_source(layer, left + (draw_ox - sample_ox), top + (draw_oy - sample_oy));
    cr->paint();
    cr->restore();
}

}  // namespace statue::model::mosaic
