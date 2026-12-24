#include "UiFont.h"

#include <QApplication>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QRegularExpression>
#include <QWidget>
#include <algorithm>

namespace UiFont {
namespace {

// 主题 QSS 与代码里的磅值都是照这个字号写的
constexpr double kStyleSheetPointSize = 9.0;

constexpr char kWidthProperty[] = "uiFontDesignWidth";
constexpr char kHeightProperty[] = "uiFontDesignHeight";
constexpr char kStyleProperty[] = "uiFontStyleSheet";

QString s_family;
int s_pointSize = kUiFontBaseSize;

// 第一次用到时记下系统给的应用字体：之后都在它的基础上换算，默认设置下原样还回去
const QFont& originalAppFont()
{
    static const QFont font = QApplication::font();
    return font;
}

// 把正则命中的数字乘上 factor；asInt 用于像素值（QSS 只认整数像素）
QString scaleNumbers(const QString& qss, const QRegularExpression& pattern, double factor, bool asInt)
{
    QString out;
    qsizetype last = 0;
    for (auto it = pattern.globalMatch(qss); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const double value = match.captured(1).toDouble() * factor;
        out += QStringView(qss).mid(last, match.capturedStart(1) - last);
        out += asInt ? QString::number(std::max(1, qRound(value))) : QString::number(value, 'g', 6);
        last = match.capturedEnd(1);
    }
    out += QStringView(qss).mid(last);
    return out;
}

void applyFixedSize(QWidget* widget)
{
    const QVariant width = widget->property(kWidthProperty);
    const QVariant height = widget->property(kHeightProperty);
    if (width.isValid()) widget->setFixedWidth(px(width.toInt()));
    if (height.isValid()) widget->setFixedHeight(px(height.toInt()));
}

// 控件换父窗口（页面在主窗口和横条面板之间搬动）时会重新抛光，主题 QSS 的 min-height 又盖掉固定高度，抛光完补设一次
class FixedSizeKeeper : public QObject
{
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::StyleChange) applyFixedSize(static_cast<QWidget*>(watched));
        return false;
    }
};

void setDesignSize(QWidget* widget, const char* property, int designPx)
{
    static FixedSizeKeeper keeper;
    widget->setProperty(property, designPx);
    widget->installEventFilter(&keeper);
}

}  // namespace

void setCurrent(const QString& family, int pointSize)
{
    originalAppFont();
    s_family = !family.isEmpty() && QFontDatabase::hasFamily(family) ? family : QString();
    s_pointSize = std::clamp(pointSize, kUiFontMinSize, kUiFontMaxSize);
}

int pointSize() { return s_pointSize; }

double scale() { return double(s_pointSize) / kUiFontBaseSize; }

int px(int designPx) { return qRound(designPx * std::max(1.0, scale())); }

qreal pt(qreal windowsPt) { return windowsPt * s_pointSize / kStyleSheetPointSize; }

QString platformDefaultFamily()
{
#ifdef Q_OS_MACOS
    // mac 上没有 Microsoft YaHei，让 Qt 找替代字体既慢又不可控，直接用系统字体
    return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
#else
    return {};
#endif
}

QString styleSheet(const QString& qss)
{
    return styleSheet(qss, s_family, s_pointSize);
}

QString styleSheet(const QString& qss, const QString& family, int pointSize, int baseSize,
                   const QString& defaultFamily)
{
    static const QRegularExpression points(QStringLiteral(R"((?<![\w.#])(\d+(?:\.\d+)?)pt\b)"));
    static const QRegularExpression pixels(QStringLiteral(R"(font-size:\s*(\d+(?:\.\d+)?)px\b)"));

    QString out = qss;
    // 倍数为 1 时不碰原文，Windows / Linux 默认设置下输出与输入逐字节一致
    if (pointSize != int(kStyleSheetPointSize)) out = scaleNumbers(out, points, pointSize / kStyleSheetPointSize, false);
    if (pointSize != baseSize) out = scaleNumbers(out, pixels, double(pointSize) / baseSize, true);

    QString replacement = family.isEmpty() ? defaultFamily : family;
    if (!replacement.isEmpty()) {
        replacement.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('"'), QLatin1String("\\\""));
        out.replace(QLatin1String("\"Microsoft YaHei\""), QLatin1Char('"') + replacement + QLatin1Char('"'));
    }
    return out;
}

void fixWidth(QWidget* widget, int designPx)
{
    setDesignSize(widget, kWidthProperty, designPx);
    applyFixedSize(widget);
}

void fixHeight(QWidget* widget, int designPx)
{
    setDesignSize(widget, kHeightProperty, designPx);
    applyFixedSize(widget);
}

void fixSize(QWidget* widget, int designWidth, int designHeight)
{
    setDesignSize(widget, kWidthProperty, designWidth);
    setDesignSize(widget, kHeightProperty, designHeight);
    applyFixedSize(widget);
}

void setStyleSheet(QWidget* widget, const QString& qss)
{
    widget->setProperty(kStyleProperty, qss);
    widget->setStyleSheet(styleSheet(qss));
}

Notifier* notifier()
{
    static Notifier instance;
    return &instance;
}

void refresh()
{
    // 没被 QSS 覆盖的地方（浮层、自绘弹窗）跟应用字体走
    QFont font = originalAppFont();
    if (s_pointSize != kUiFontBaseSize) {
        if (font.pointSizeF() > 0) font.setPointSizeF(font.pointSizeF() * scale());
        else font.setPixelSize(std::max(1, qRound(font.pixelSize() * scale())));
    }
    if (!s_family.isEmpty()) font.setFamilies({ s_family });
    if (QApplication::font() != font) QApplication::setFont(font);

    const QWidgetList widgets = QApplication::allWidgets();
    for (QWidget* widget : widgets) {
        // 主题 QSS 的 min-height 在控件第一次抛光时生效，会盖掉固定高度：还没显示过的页面先抛光再设，
        // 否则重启后和当场切换的尺寸不一样
        if (widget->property(kWidthProperty).isValid() || widget->property(kHeightProperty).isValid()) widget->ensurePolished();
        applyFixedSize(widget);
        const QVariant qss = widget->property(kStyleProperty);
        if (qss.isValid()) widget->setStyleSheet(styleSheet(qss.toString()));
    }
    emit notifier()->changed();
}

}  // namespace UiFont
