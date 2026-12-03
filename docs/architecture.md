# Statue 架构与实现设计

## 1. 设计目标

- **第一支持环境**：NixOS (unstable) + KDE Plasma / KWin Wayland（实测基线 KWin 6.8.1）。
- **核心能力**：自由框选、窗口/边缘自动吸附、就地编辑（矩形/椭圆/自由线/直线/箭头/文字/高亮/马赛克）、贴图置顶（支持点击穿透与剪贴板来源）、会话记忆栈（内存 + 轻量磁盘缓存）、框选 OCR。
- **资源目标**：单进程低内存常驻（空闲 RSS < 80 MiB），无临时文件写盘截图开销。

## 2. 本机协议实测基线

| 能力 | 本机实测状态 | 选用方案 |
|------|-------------|----------|
| 屏幕捕获 | `ext-image-copy-capture-v1` / `wlr-screencopy` 未实现；`org.kde.KWin.ScreenShot2` 原生可用且无需 `.desktop` 授权 | **直连 `org.kde.KWin.ScreenShot2` + `pipe()`** |
| 覆盖层/置顶 | `wlr-layer-shell-unstable-v1` (`overlay` 层) 原生支持 | **`gtk4-layer-shell` C API** |
| 窗口几何 | `wlr-foreign-toplevel-management` 未实现；`_kde_plasma_window_management` 原生可用 | **Plasma Window Management + 像素边缘检测** |
| 控件级边界 | Wayland 无通用协议 | **AT-SPI 实验开关（默认关闭）** |
| 全局快捷键 | `org.freedesktop.portal.GlobalShortcuts` 可用 | **Portal + CLI 子命令兜底** |

## 3. 原生截图与数据流

```text
触发 (GlobalShortcuts / `statue capture`)
  │
  ├─► 1. 创建 pipe(r_fd, w_fd)，异步线程立刻读取 r_fd
  ├─► 2. Gio::DBus 调用 org.kde.KWin.ScreenShot2.CaptureWorkspace(
  │        { "native-resolution": true, "include-cursor": false, "hide-caller-windows": true },
  │        w_fd)
  ├─► 3. 收到 (width, height, stride, format, scale) 与完整像素流
  ├─► 4. pixel_format 转换为 Cairo::ImageSurface (ARGB32)
  ├─► 5. 打开全屏透明 layer-shell overlay 绘制冻结快照作为底图
  ├─► 6. 框选 + 吸附预览 → 确认选区 → 裁剪出局部 Surface 并释放整屏底图
  └─► 7. 进入就地编辑 / 复制 / OCR / 贴图 / 写入记忆栈
```

## 4. 模块职责

### 4.1 `capture/`
- `ScreenshotBackend`：纯虚接口，隔离截图实现与上层交互，预留未来 `ext-image-copy-capture-v1` 后端扩展。
- `KWinScreenShot2Backend`：实现 `CaptureWorkspace` / `CaptureArea` / `CaptureActiveScreen`，负责 pipe 并发读取与 `QImage::Format` 转换。

### 4.2 `overlay/`
- `layer_surface`：封装 `gtk4-layer-shell`（初始化、layer=`OVERLAY`、`exclusive_zone=-1`、`keyboard_mode` 切换、`wl_surface_set_input_region` 穿透）。
- `selection`：承载冻结底图、鼠标框选、尺寸/取色 HUD、吸附磁力线预览。
- `editor`：`Gtk::DrawingArea` + 浮动工具栏，支持内联 GTK 文本输入框以完整支持 fcitx5/ibus 中文 IME。
- `pin`：每个贴图对应独立 overlay surface，支持拖拽、滚轮缩放、透明度调节、点击穿透切换与 128 MiB 解码缓存 LRU。

### 4.3 `model/`
- `ScreenshotDocument`：持有不可变原图 `Cairo::ImageSurface`、矢量 `DrawCommand` 列表及撤销/重做游标。
- `DrawCommand`：统一描述 `Rect`、`Ellipse`、`Line`、`Arrow`、`Freehand`、`Text`、`Highlight`、`Mosaic`。马赛克仅记录区域与块大小，渲染/导出时实时采样原图，支持无损撤销。

### 4.4 `services/`
- `snap`：整合 Plasma 窗口矩形（P0）与快照强边缘检测（P1）。
- `atspi`：可选实验模块（默认关闭），通过 `org.a11y.Bus` 获取部分 GTK/Qt 控件边界。
- `ocr`：对裁剪图做 2x 放大/灰度预处理后调用 `tesseract ... stdout -l chi_sim+eng --psm 6`。
- `clipboard`：优先 `Gdk::Clipboard` 读写 `image/png` 与文本，`wl-copy`/`wl-paste` 兜底。
- `memory`：会话内最近 30 张 PNG 缓冲 + `~/.cache/statue/` 缩略图与 `index.json`（256 MiB LRU）。

## 5. 里程碑规划

- **M1 骨架**：`flake.nix`、`CMakeLists.txt`、gtkmm4 + `gtk4-layer-shell` 空 overlay 与输入穿透验证。
- **M2 原生截图闭环**：`KWinScreenShot2Backend` + 冻结快照框选 + 裁剪导出/剪贴板。
- **M3 就地编辑**：矢量命令模型 + 全套标注工具（含中文 IME、马赛克、箭头）+ 撤销重做。
- **M4 贴图置顶**：独立贴图 overlay、拖拽/缩放/穿透、剪贴板读图贴图、LRU 内存限制。
- **M5 吸附/OCR/记忆栈/快捷键**：Plasma 窗口吸附、边缘吸附、AT-SPI 实验开关、Tesseract OCR、会话磁盘缓存、GlobalShortcuts。
- **M6 打磨**：多显示器缩放验证、`nix flake check`、`nix build` 与 RSS 内存实测。
