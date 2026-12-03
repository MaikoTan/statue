#pragma once

#include "capture/backend.hpp"

namespace statue::capture {

// 原生 KWin 6.8+ org.kde.KWin.ScreenShot2 D-Bus 截图后端
// 通过 pipe fd 直接接收原始像素流，无需外部进程与临时文件
class KWinScreenShot2Backend final : public ScreenshotBackend {
public:
    CapturedImage capture_workspace(bool include_cursor = false) override;
};

}  // namespace statue::capture
