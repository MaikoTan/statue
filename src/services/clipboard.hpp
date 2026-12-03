#pragma once

#include <cairomm/surface.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace statue::services {

// 将 Cairo ImageSurface 编码为内存中的 PNG 字节流
std::vector<std::uint8_t> encode_surface_to_png(const Cairo::RefPtr<Cairo::ImageSurface>& surface);

// 从内存中的 PNG 字节流解码为 Cairo ImageSurface
Cairo::RefPtr<Cairo::ImageSurface> decode_png_to_surface(const std::vector<std::uint8_t>& png_bytes);

// 将 PNG 字节流写入系统剪贴板（使用 wl-copy 保证进程退出后仍保留）
bool copy_png_to_clipboard(const std::vector<std::uint8_t>& png_bytes);

// 将纯文本写入系统剪贴板
bool copy_text_to_clipboard(const std::string& text);

// 从系统剪贴板读取 PNG 图片字节流
std::optional<std::vector<std::uint8_t>> read_png_from_clipboard();

}  // namespace statue::services
