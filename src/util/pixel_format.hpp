#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace statue::util {

// Qt QImage::Format 常用枚举值（与 Qt 6 qimage.h 保持一致）
enum class QtImageFormat : std::uint32_t {
    RGB32 = 4,                  // 小端内存序: B, G, R, 0xFF
    ARGB32 = 5,                 // 小端内存序: B, G, R, A (非预乘)
    ARGB32_Premultiplied = 6,   // 小端内存序: B, G, R, A (预乘，与 Cairo ARGB32 一致)
    RGBX8888 = 16,              // 字节序: R, G, B, 0xFF
    RGBA8888 = 17,              // 字节序: R, G, B, A (非预乘)
    RGBA8888_Premultiplied = 18 // 字节序: R, G, B, A (预乘)
};

// 将单个非预乘通道值按 alpha 预乘
[[nodiscard]] inline std::uint8_t premultiply_channel(std::uint8_t c, std::uint8_t a) noexcept {
    return static_cast<std::uint8_t>((static_cast<std::uint16_t>(c) * a + 127) / 255);
}

// 将 KWin ScreenShot2 返回的原始像素缓冲区转换为 Cairo ARGB32（小端 BGRA 预乘）
// 输出缓冲区 stride 固定为 width * 4
inline std::vector<std::uint8_t> convert_to_cairo_argb32(
    const std::uint8_t* src,
    int width,
    int height,
    int src_stride,
    std::uint32_t qt_format) {
    if (!src || width <= 0 || height <= 0 || src_stride < width * 4) {
        throw std::invalid_argument("Invalid source image buffer parameters");
    }

    const int dst_stride = width * 4;
    std::vector<std::uint8_t> dst(static_cast<std::size_t>(dst_stride) * height);

    const auto fmt = static_cast<QtImageFormat>(qt_format);

    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = src + static_cast<std::size_t>(y) * src_stride;
        std::uint8_t* out = dst.data() + static_cast<std::size_t>(y) * dst_stride;

        switch (fmt) {
            case QtImageFormat::ARGB32_Premultiplied:
                // 与小端 Cairo ARGB32 内存布局完全一致
                std::memcpy(out, row, static_cast<std::size_t>(dst_stride));
                break;

            case QtImageFormat::RGB32:
                for (int x = 0; x < width; ++x) {
                    const int i = x * 4;
                    out[i + 0] = row[i + 0];  // B
                    out[i + 1] = row[i + 1];  // G
                    out[i + 2] = row[i + 2];  // R
                    out[i + 3] = 0xFF;        // A
                }
                break;

            case QtImageFormat::ARGB32:
                for (int x = 0; x < width; ++x) {
                    const int i = x * 4;
                    const std::uint8_t a = row[i + 3];
                    out[i + 0] = premultiply_channel(row[i + 0], a);
                    out[i + 1] = premultiply_channel(row[i + 1], a);
                    out[i + 2] = premultiply_channel(row[i + 2], a);
                    out[i + 3] = a;
                }
                break;

            case QtImageFormat::RGBX8888:
                // KWin 6.8.1 实测常用格式 (format=16): R, G, B, X -> B, G, R, 0xFF
                for (int x = 0; x < width; ++x) {
                    const int i = x * 4;
                    out[i + 0] = row[i + 2];  // B
                    out[i + 1] = row[i + 1];  // G
                    out[i + 2] = row[i + 0];  // R
                    out[i + 3] = 0xFF;        // A
                }
                break;

            case QtImageFormat::RGBA8888:
                for (int x = 0; x < width; ++x) {
                    const int i = x * 4;
                    const std::uint8_t a = row[i + 3];
                    out[i + 0] = premultiply_channel(row[i + 2], a);  // B
                    out[i + 1] = premultiply_channel(row[i + 1], a);  // G
                    out[i + 2] = premultiply_channel(row[i + 0], a);  // R
                    out[i + 3] = a;
                }
                break;

            case QtImageFormat::RGBA8888_Premultiplied:
                for (int x = 0; x < width; ++x) {
                    const int i = x * 4;
                    out[i + 0] = row[i + 2];  // B
                    out[i + 1] = row[i + 1];  // G
                    out[i + 2] = row[i + 0];  // R
                    out[i + 3] = row[i + 3];  // A
                }
                break;

            default:
                throw std::runtime_error("Unsupported QImage::Format from KWin ScreenShot2: " +
                                         std::to_string(qt_format));
        }
    }

    return dst;
}

}  // namespace statue::util
