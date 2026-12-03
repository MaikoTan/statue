# Statue

NixOS / Wayland（KWin 6.8.1 优先）下的类 Snipaste 轻量级截图与贴图工具，常驻后台、低内存、单进程 C++20 实现。不考虑 X11。

## 技术栈与协议边界

- **语言与构建**：C++20、CMake、Nix Flakes（`nix develop` / `nix build` / `nix flake check`）。
- **UI 与覆盖层**：`gtkmm4` + `gtk4-layer-shell`（C API 封装）+ Cairo / Pango（中文输入走 GTK/IME）。
- **原生截图**：直连 KWin D-Bus `org.kde.KWin.ScreenShot2`（`/org/kde/KWin/ScreenShot2`）+ `pipe()` 原始像素流，**不依赖 Spectacle，不落盘临时文件**。通过 `ScreenshotBackend` 抽象保留未来接入 `ext-image-copy-capture-v1` 的能力。
- **贴图置顶**：每个贴图一个 `wlr-layer-shell-unstable-v1` `OVERLAY` surface，`exclusive_zone = -1`，支持 `wl_surface_set_input_region` 点击穿透与 128 MiB 解码缓存 LRU。
- **窗口与元素吸附**：
  - P0 窗口级：`_kde_plasma_window_management`（KWin 原生支持，`foreign-toplevel-management` 在本机 KWin 6.8.1 未实现）。
  - P1 像素级：冻结快照上的强边缘检测。
  - P2 实验性：AT-SPI 控件树读取，**默认关闭**，不作为通用能力承诺。
- **剪贴板**：优先 `Gdk::Clipboard` 读写 `image/png`，`wl-copy` / `wl-paste` 作兼容兜底。
- **OCR**：调用 `tesseract` 子进程（`chi_sim+eng`），语言数据由 Nix flake 显式提供并注入 `TESSDATA_PREFIX`。
- **全局快捷键**：`org.freedesktop.portal.GlobalShortcuts`，同时提供 `statue capture` / `statue pin-clipboard` CLI 兜底。

## 关键实现约束

1. **避免 Pipe 死锁**：调用 `org.kde.KWin.ScreenShot2` 时，必须在 D-Bus 调用发出前启动异步/后台线程读取 pipe 读端，否则 4K 整屏像素（> 64 KiB）会写满管道阻塞双方。
2. **避免自我捕获**：调用 `ScreenShot2` 时传 `hide-caller-windows = true`，并在收到整屏快照后再显示选区 overlay。
3. **像素格式转换**：KWin `ScreenShot2` 返回原始像素流（如 `format=16` 对应 `QImage::Format_RGBX8888`），需正确转换为 `CAIRO_FORMAT_ARGB32`（小端内存序 BGRA）并处理 `stride`。
4. **多输出缩放**：统一在 `src/util/coords.hpp` 中维护逻辑坐标、物理像素与 `scale` 映射。
5. **记忆栈**：进程内保留最近 30 张截图 PNG 字节；磁盘轻量缓存写 `~/.cache/statue/`（缩略图 + `index.json`，上限 256 MiB LRU）。

## 目录结构

```text
src/
├─ main.cpp                 # 常驻进程、CLI 入口与装配
├─ app/                     # 全局快捷键 portal、应用状态机
├─ capture/                 # ScreenshotBackend 抽象与 KWinScreenShot2Backend
├─ overlay/                 # layer-shell 封装、框选、就地编辑、贴图管理
├─ model/                   # 不可变原图 + 矢量 DrawCommand + 撤销游标
├─ services/                # 吸附(Plasma/边缘/AT-SPI)、OCR、剪贴板、记忆栈
└─ util/                    # 坐标缩放转换、QImage->Cairo 像素转换
tests/                      # Catch2/doctest 单元测试
docs/architecture.md        # 详细架构与协议设计
```

## 开发与验证约定

- **代码注释**：使用**中文**；标识符、文件名与 Conventional Commits 提交信息使用英文。
- **依赖管理**：所有工具链与运行时依赖通过 `flake.nix` 管理，禁止全局安装。
- **构建与测试**：
  - `nix develop -c cmake -S . -B build`
  - `nix develop -c cmake --build build`
  - `nix develop -c ctest --test-dir build --output-on-failure`
  - `nix flake check` 与 `nix build`
