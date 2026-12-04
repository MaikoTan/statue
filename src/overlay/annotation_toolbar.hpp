#pragma once

#include "model/commands.hpp"

#include <cairomm/context.h>
#include <cairomm/surface.h>
#include <gdkmm/display.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/entry.h>
#include <gtkmm/label.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
#include <gtkmm/scale.h>
#include <gtkmm/separator.h>
#include <gtkmm/togglebutton.h>

#include <functional>
#include <optional>
#include <vector>

namespace statue::overlay {

// 为指定 Display 注册统一的浮动工具栏与二级属性栏 CSS
void ensure_toolbar_css(const Glib::RefPtr<Gdk::Display>& display);

// 解析图标文件路径：优先安装目录，其次源码目录（开发构建）
std::string resolve_icon_path(const char* filename);

// 统一渲染单条矢量标注命令（截图选区与贴图编辑共用）
void render_draw_command(const Cairo::RefPtr<Cairo::Context>& cr,
                         const Cairo::RefPtr<Cairo::ImageSurface>& base_surface,
                         const model::DrawCommand& cmd,
                         double sample_ox,
                         double sample_oy,
                         double draw_ox,
                         double draw_oy);

// 统一图标化浮动工具栏 + 二级属性栏（截图框选与贴图编辑共用）
class AnnotationToolbar : public Gtk::Box {
public:
    struct Callbacks {
        std::function<void()> on_tool_changed;
        std::function<void()> on_undo;
        std::function<void()> on_redo;
        std::function<void()> on_ocr;
        std::function<void()> on_pin;
        std::function<void()> on_save;
        std::function<void()> on_copy;
        std::function<void()> on_close;
        std::function<void()> on_request_eyedropper;
        std::function<void()> on_element_mode_changed;
    };

    AnnotationToolbar(bool include_move_tool, Callbacks callbacks);

    [[nodiscard]] std::optional<model::ToolType> active_tool() const noexcept { return active_tool_; }
    // 元素选择/编辑模式（与绘制工具互斥：切到绘制工具会自动关闭）
    [[nodiscard]] bool element_mode() const noexcept { return element_mode_; }
    void set_element_mode(bool enabled);
    [[nodiscard]] model::ColorRGBA active_color() const noexcept { return active_color_; }
    [[nodiscard]] double line_width() const noexcept;
    [[nodiscard]] double font_size() const noexcept;
    [[nodiscard]] int mosaic_block_size() const noexcept;
    [[nodiscard]] bool filled() const noexcept { return active_filled_; }
    [[nodiscard]] model::LineDash line_dash() const noexcept { return active_line_dash_; }
    [[nodiscard]] model::ArrowStyle arrow_style() const noexcept { return active_arrow_style_; }
    [[nodiscard]] model::MosaicStyle mosaic_style() const noexcept { return active_mosaic_style_; }
    [[nodiscard]] model::MosaicShape mosaic_shape() const noexcept { return active_mosaic_shape_; }
    // 模糊强度：数值越大越模糊（像素化模式下为方块尺寸）
    [[nodiscard]] double mosaic_blur_radius() const noexcept { return size_value_; }
    // 画笔形状下的笔刷半径
    [[nodiscard]] double mosaic_brush_radius() const noexcept { return std::max(4.0, size_value_ * 2.0); }

    void set_undo_redo_sensitive(bool can_undo, bool can_redo);
    void set_custom_color(const model::ColorRGBA& color);
    // 相对调整粗细/字号/马赛克块大小（供滚轮与 `[` `]` 快捷键复用，正值变粗）
    void adjust_size(int steps);

private:
    void setup_main_toolbar(bool include_move_tool);
    void setup_sub_toolbar();
    void setup_color_picker_popover();
    void update_sub_toolbar_visibility();
    void update_size_label();
    void sync_hsv_from_active_color();
    void apply_hsv_to_active_color();

    Callbacks callbacks_;

    Gtk::Box toolbar_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Box sub_toolbar_{Gtk::Orientation::HORIZONTAL, 4};

    // 尺寸滑块
    Gtk::Scale size_scale_{Gtk::Orientation::HORIZONTAL};
    Gtk::Label size_label_;

    // 线型、箭头样式与填充样式容器
    Gtk::Separator dash_sep_{Gtk::Orientation::VERTICAL};
    Gtk::Box dash_box_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Separator arrow_sep_{Gtk::Orientation::VERTICAL};
    Gtk::Box arrow_box_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Separator style_sep_{Gtk::Orientation::VERTICAL};
    Gtk::Box style_box_{Gtk::Orientation::HORIZONTAL, 2};

    // 马赛克样式（像素化 / 模糊）与作用形状（矩形 / 椭圆 / 画笔）
    Gtk::Separator mosaic_sep_{Gtk::Orientation::VERTICAL};
    Gtk::Box mosaic_style_box_{Gtk::Orientation::HORIZONTAL, 2};
    Gtk::Box mosaic_shape_box_{Gtk::Orientation::HORIZONTAL, 2};

    // 颜色选择与自定义 HSV 选色弹窗
    Gtk::Separator color_sep_{Gtk::Orientation::VERTICAL};
    Gtk::Box color_box_{Gtk::Orientation::HORIZONTAL, 3};
    Gtk::MenuButton custom_color_btn_;
    Gtk::DrawingArea custom_swatch_;
    Gtk::Popover color_popover_;
    Gtk::DrawingArea sv_area_;
    Gtk::DrawingArea hue_area_;
    Gtk::Entry hex_entry_;
    bool updating_color_ui_ = false;

    Gtk::ToggleButton* group_head_ = nullptr;
    Gtk::ToggleButton* element_btn_ = nullptr;
    Gtk::Button* undo_btn_ = nullptr;
    Gtk::Button* redo_btn_ = nullptr;
    std::vector<Gtk::Button*> color_btns_;

    std::optional<model::ToolType> active_tool_;
    // 元素模式下暂存的绘制工具（退出元素模式时恢复）
    std::optional<model::ToolType> last_tool_;
    bool element_mode_ = false;
    model::ColorRGBA active_color_{0.94, 0.27, 0.27, 1.0};
    double size_value_ = 4.0;
    bool active_filled_ = false;
    model::LineDash active_line_dash_ = model::LineDash::Solid;
    model::ArrowStyle active_arrow_style_ = model::ArrowStyle::None;
    model::MosaicStyle active_mosaic_style_ = model::MosaicStyle::Pixelate;
    model::MosaicShape active_mosaic_shape_ = model::MosaicShape::Rect;
    std::size_t active_color_idx_ = 0;

    // HSV 状态（0..360, 0..1, 0..1）
    double hue_ = 0.0;
    double sat_ = 0.71;
    double val_ = 0.94;
};

}  // namespace statue::overlay
