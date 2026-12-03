#pragma once

#include "util/coords.hpp"

#include <cairomm/context.h>
#include <cairomm/surface.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace statue::capture {

// 捕获到的屏幕图像（已归一化为 Cairo ARGB32 小端 BGRA 格式）
struct CapturedImage {
    int width = 0;
    int height = 0;
    double scale = 1.0;
    std::vector<std::uint8_t> argb32_data;

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 &&
               argb32_data.size() >= static_cast<std::size_t>(width) * height * 4;
    }

    // 生成独立的 Cairo ImageSurface（拷贝像素以由 Cairo 管理生命周期）
    [[nodiscard]] Cairo::RefPtr<Cairo::ImageSurface> to_cairo_surface() const {
        auto surface = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, width, height);
        const int dst_stride = surface->get_stride();
        const int src_stride = width * 4;
        std::uint8_t* dst = surface->get_data();

        for (int y = 0; y < height; ++y) {
            std::memcpy(dst + static_cast<std::size_t>(y) * dst_stride,
                        argb32_data.data() + static_cast<std::size_t>(y) * src_stride,
                        static_cast<std::size_t>(src_stride));
        }
        surface->mark_dirty();
        return surface;
    }
};

// 从 Cairo ImageSurface 裁剪物理矩形区域生成新 Surface
[[nodiscard]] inline Cairo::RefPtr<Cairo::ImageSurface> crop_surface(
    const Cairo::RefPtr<Cairo::ImageSurface>& src,
    const util::RectI& phys_rect) {
    const auto bounds = phys_rect.clamped(src->get_width(), src->get_height());
    if (bounds.is_empty()) {
        return {};
    }

    auto dst = Cairo::ImageSurface::create(
        Cairo::Surface::Format::ARGB32, bounds.width, bounds.height);
    auto cr = Cairo::Context::create(dst);
    cr->set_operator(Cairo::Context::Operator::SOURCE);
    cr->set_source(src, -bounds.x, -bounds.y);
    cr->paint();
    return dst;
}

// 截图后端抽象接口（当前主力为 KWinScreenShot2Backend，未来可扩展 ext-image-copy-capture-v1）
class ScreenshotBackend {
public:
    virtual ~ScreenshotBackend() = default;

    // 捕获整个虚拟桌面快照
    virtual CapturedImage capture_workspace(bool include_cursor = false) = 0;
};

}  // namespace statue::capture
