#pragma once

#include <cairomm/surface.h>

#include <string>

namespace statue::services {

// 对指定图像执行离线 OCR（默认中英混排 chi_sim+eng），返回识别出的文本
std::string recognize_text_ocr(const Cairo::RefPtr<Cairo::ImageSurface>& surface,
                               const std::string& lang = "chi_sim+eng");

}  // namespace statue::services
