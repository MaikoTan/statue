#pragma once

#include <string>
#include <vector>

namespace statue::model {

enum class ToolType {
    Rect,
    Ellipse,
    Line,
    Arrow,
    Freehand,
    Text,
    Highlight,
    Mosaic,
};

// 线条虚线样式
enum class LineDash {
    Solid,
    Dashed,
    DashDot,
    Dotted,
};

// 线段箭头样式
enum class ArrowStyle {
    None,
    Single,
    Double,
    Open,
};

// 马赛克/模糊处理样式
enum class MosaicStyle {
    Pixelate,  // 像素化（方块马赛克）
    Blur,      // 高斯近似模糊
};

// 马赛克作用形状
enum class MosaicShape {
    Rect,   // 拖拽矩形
    Ellipse,// 拖拽椭圆
    Brush,  // 画笔涂抹
};

struct ColorRGBA {
    double r = 1.0;
    double g = 0.22;
    double b = 0.22;
    double a = 1.0;
};

struct Point2D {
    double x = 0.0;
    double y = 0.0;
};

// 矢量注释命令（所有绘制均记录为不可变原图之上的命令，支持无损撤销/重做）
struct DrawCommand {
    ToolType type = ToolType::Rect;
    ColorRGBA color{};
    double line_width = 3.0;
    Point2D start{};
    Point2D end{};
    std::vector<Point2D> points;
    std::string text;
    double font_size = 18.0;
    int mosaic_block_size = 12;
    bool filled = false;
    LineDash line_dash = LineDash::Solid;
    ArrowStyle arrow_style = ArrowStyle::None;
    MosaicStyle mosaic_style = MosaicStyle::Pixelate;
    MosaicShape mosaic_shape = MosaicShape::Rect;
    double mosaic_blur_radius = 6.0;
    double mosaic_brush_radius = 12.0;
    double rotation = 0.0;  // 绕包围盒中心的旋转角（弧度）
};

}  // namespace statue::model
