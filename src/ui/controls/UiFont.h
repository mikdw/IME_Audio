#pragma once
#include <QObject>
#include <QString>

#include "config/AppConfig.h"

class QWidget;

// @brief 界面字体与字号的唯一来源：改写主题 QSS、缩放写死的版面尺寸、设置应用字体。
// 版面尺寸都是按 12 像素的文字设计的（默认字号下 scale() == 1，数值与改动前一致）。
namespace UiFont {

// 记录当前设置：字号夹到允许范围；本机没装的字体按默认处理
void setCurrent(const QString& family, int pointSize);
int pointSize();

double scale();
// 装文字的框、行高、列宽：只放大不缩小，小字号下仍用原设计尺寸
int px(int designPx);
// 写死的磅值是照 Windows（默认 9pt）写的，按当前字号换算
qreal pt(qreal windowsPt);

// 没选字体时 QSS 里的 "Microsoft YaHei" 换成什么；空串表示保持不动（Windows / Linux）
QString platformDefaultFamily();
QString styleSheet(const QString& qss);
// 纯函数版本：平台相关的两项可以传入，便于在任一平台上验证另一平台的结果
QString styleSheet(const QString& qss, const QString& family, int pointSize,
                   int baseSize = kUiFontBaseSize, const QString& defaultFamily = platformDefaultFamily());

// 固定尺寸并记住设计值，字号变化时由 refresh() 重新换算
void fixWidth(QWidget* widget, int designPx);
void fixHeight(QWidget* widget, int designPx);
void fixSize(QWidget* widget, int designWidth, int designHeight);
// 控件自带的 QSS 里有字号时用它代替 QWidget::setStyleSheet，保留原文供以后重新换算
void setStyleSheet(QWidget* widget, const QString& qss);

class Notifier : public QObject
{
    Q_OBJECT
signals:
    void changed();
};
// 按文字量出尺寸的页面接这个信号重新量
Notifier* notifier();

// 设置应用字体、重放记住的尺寸与样式，然后发 changed()
void refresh();

}  // namespace UiFont
