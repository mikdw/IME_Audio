#include "inforbar.h"
#include "inforbarmanager.h"
#include "painttool.h"
#include "ui/controls/UiFont.h"
#include <QCursor>
#include <QFontMetricsF>
#include <QPainterPath>
#include <QTextLayout>
#include <QtMath>
#include <algorithm>

namespace {
constexpr int kMaxWidth = 440;
constexpr int kMinWidth = 200;
constexpr int kMinHeight = 40;
constexpr int kVerticalPadding = 11;   // 含阴影留白；单行时仍是原来的 40 高
constexpr int kRightPadding = 20;
constexpr int kParentMargin = 24;      // 与 InforBarManager 的边距一致
}

QList<InforBar*> InforBar::s_live;
int InforBar::s_briefMs = InforBar::kBriefMs;
int InforBar::s_importantMs = InforBar::kImportantMs;

InforBar::~InforBar()
{
    s_live.removeOne(this);
}

int InforBar::durationFor(InforBarType type)
{
    return type == Error || type == Warning ? s_importantMs : s_briefMs;
}

void InforBar::setDurationsForTest(int briefMs, int importantMs)
{
    s_briefMs = briefMs;
    s_importantMs = importantMs;
}

InforBar* InforBar::newInforBar(const QString& title, const QString& content,
                                InforBarType type, InforBarPosition position, QWidget* parent)
{
    for (InforBar* bar : std::as_const(s_live)) {
        if (bar->parentWidget() != parent || bar->m_type != type || bar->m_position != position
            || bar->m_title != title || bar->m_content != content) continue;
        bar->restartTimer();
        if (bar->isVisible()) {
            bar->raise();
        } else {
            // 父窗口藏着：先不计时，显示时自然开始，否则没人看到就消失了
            // 这时也不能 raise：它会打乱子控件顺序，而显示时的叠放次序正是按这个顺序来的
            bar->m_timer->stop();
        }
        return bar;
    }
    InforBar* inforBar = new InforBar(title, content, type, position, Qt::Horizontal, durationFor(type), true, parent);
    inforBar->show();
    inforBar->raise();
    return inforBar;
}


void InforBar::initUI()
{
    setStyleSheet("background: transparent;");
    setColor(QColor("#ffffff"));

    switch (m_type) {
    case Info:
        setIcon(QIcon(QStringLiteral(":/info")));
        setColor(QColor(230, 244, 255));
        break;

    case Success:
        setIcon(QIcon(QStringLiteral(":/info_success")));
        setColor(QColor(246, 255, 237));
        break;

    case Warning:
        setIcon(QIcon(QStringLiteral(":/info_warning")));
        setColor(QColor(255, 251, 230));
        break;

    case Error:
        setIcon(QIcon(QStringLiteral(":/info_error")));
        setColor(QColor(255, 241, 240));
        break;
    }
    // 关掉就销毁，否则每条提示都一直挂在主窗口上
    setAttribute(Qt::WA_DeleteOnClose);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &InforBar::__fadeOut);
    s_live.append(this);
    relayout();
}


void InforBar::initAnimation()
{
    m_opacity_animation = new QPropertyAnimation(this, "opacity", this);
    m_opacity_animation->setObjectName("opacity_animation");
    m_opacity_animation->setDuration(400);
    m_opacity_animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_opacity_animation, &QPropertyAnimation::finished, this, [=]() {
        if (m_condition == InforCondition::Hide)
            close();
    });


}

void InforBar::initEffect()
{

}


void InforBar::showEvent(QShowEvent* event)
{
    Q_UNUSED(event)
    relayout();
    restartTimer();

    if (m_position != InforBarPosition::I_NONE)
    {
        if (InforBarManager* manager = InforBarManager::make(m_position)) manager->add(this);
    }
    if (!this->parentWidget())
    {
        __fadeIn();
    }
}

void InforBar::hideEvent(QHideEvent* event)
{
    QFrame::hideEvent(event);
    // 藏起来时收不到 leaveEvent，不补上计时会一直留着
    if (!m_hovered) return;
    m_hovered = false;
    if (!m_closed) restartTimer();
}

void InforBar::enterEvent(QEnterEvent* event)
{
    QFrame::enterEvent(event);
    m_hovered = true;
    restartTimer();
}

void InforBar::leaveEvent(QEvent* event)
{
    QFrame::leaveEvent(event);
    m_hovered = false;
    restartTimer();
}

void InforBar::restartTimer()
{
    m_condition = InforCondition::Show;
    if (m_opacity_animation->state() == QAbstractAnimation::Running) m_opacity_animation->stop();
    setOpacity(1.0);
    if (m_hovered || m_duration < 0) m_timer->stop();
    else m_timer->start(m_duration);
}


void InforBar::paintEvent(QPaintEvent*)
{
    qreal dpr = devicePixelRatioF();
    QSize targetDeviceSize = size() * dpr;

    if (m_cache.isNull() || m_cache.size() != targetDeviceSize) {
        m_cache = QPixmap(targetDeviceSize);
        m_cache.setDevicePixelRatio(dpr);

        m_cache.fill(Qt::transparent);
        QPainter cachePainter(&m_cache);
        cachePainter.setRenderHints(QPainter::Antialiasing);
        cachePainter.setPen(Qt::NoPen);

        QRect infoRect = rect().adjusted(5, 5, -5, -5);
        QPainterPath path;
        path.addRect(rect());
        QPainterPath path2;
        path2.addRoundedRect(infoRect, 10, 10);

        cachePainter.setOpacity(1.0); // 缓存绘制时不应用透明度
        PaintTool::paintShadow(cachePainter, width(), height(), QColor(0, 0, 0, 22), path - path2);
        cachePainter.setBrush(m_color);
        cachePainter.drawRoundedRect(infoRect, 10, 10);

        QTextLayout layout;
        const qreal textHeight = layoutText(layout, width() - textLeft() - kRightPadding);
        const qreal top = (height() - textHeight) / 2;
        if (!m_icon.isNull() && layout.lineCount() > 0) {
            QPixmap pixmap = m_icon.pixmap(QSize(m_icoSize, m_icoSize));
            // 图标对齐第一行
            const int centre = qRound(top + layout.lineAt(0).height() / 2);
            cachePainter.drawPixmap(m_margin, centre - m_icoSize / 2, pixmap);
        }
        cachePainter.setPen(Qt::black);
        layout.draw(&cachePainter, QPointF(textLeft(), top));
    }
    QPainter painter(this);
    painter.setOpacity(m_opacity);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.drawPixmap(0, 0, m_cache);
   
    
}

void InforBar::closeEvent(QCloseEvent* event)
{
    Q_UNUSED(event)
    m_closed = true;
    m_timer->stop();
    s_live.removeOne(this);
    emit closeSignal();
}


void InforBar::__fadeOut()
{
    // 提示条滑到不动的指针下面时收不到 enter 事件，到点了再看一眼
    if (QApplication::widgetAt(QCursor::pos()) == this) {
        restartTimer();
        return;
    }
    if (m_isClosable)
    {
        m_condition = InforCondition::Hide;
        m_opacity_animation->setStartValue(1.0);
        m_opacity_animation->setEndValue(0.0);
        m_opacity_animation->start();
    }
}

void InforBar::__fadeIn()
{
    m_condition = InforCondition::Show;
    m_opacity_animation->setStartValue(0.0);
    m_opacity_animation->setEndValue(1.0);
    m_opacity_animation->start();
}


// 量宽和绘制必须用同一个字体，否则文字会超出气泡
QFont InforBar::textFont() const
{
    QFont font = QApplication::font();
    font.setPointSizeF(UiFont::pt(10));
    return font;
}

QString InforBar::fullText() const
{
    if (m_title.isEmpty()) return m_content;
    return m_content.isEmpty() ? m_title : m_title + QStringLiteral("  ") + m_content;
}

qreal InforBar::textLeft() const
{
    return m_icon.isNull() ? m_margin : m_margin + m_icoSize + m_iconSpacing;
}

qreal InforBar::layoutText(QTextLayout& layout, qreal width, qreal* naturalWidth) const
{
    layout.setText(m_text);
    layout.setFont(textFont());
    QTextOption option;
    // 报错里常带很长的路径和链接，没有空格可断时也要能换行
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);

    qreal height = 0;
    qreal widest = 0;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(width);
        line.setPosition(QPointF(0, height));
        height += line.height();
        widest = std::max(widest, line.naturalTextWidth());
    }
    layout.endLayout();
    if (naturalWidth) *naturalWidth = widest;
    return height;
}

// 只留下 maxHeight 里放得下的行，最后一行末尾用省略号；至少留一行
void InforBar::trimText(qreal width, qreal maxHeight)
{
    QTextLayout layout;
    layoutText(layout, width);
    int last = 0;
    while (last + 1 < layout.lineCount() && layout.lineAt(last + 1).rect().bottom() <= maxHeight) ++last;
    if (last + 1 >= layout.lineCount()) return;
    const int start = layout.lineAt(last).textStart();
    QString rest = m_text.mid(start);
    rest.replace(QChar::LineSeparator, QLatin1Char(' '));
    m_text = m_text.left(start) + QFontMetricsF(textFont()).elidedText(rest, Qt::ElideRight, width - 2);
}

QList<QRectF> InforBar::lineRects() const
{
    QTextLayout layout;
    const qreal textHeight = layoutText(layout, width() - textLeft() - kRightPadding);
    const QPointF origin(textLeft(), (height() - textHeight) / 2);
    QList<QRectF> rects;
    for (int i = 0; i < layout.lineCount(); ++i)
        rects << layout.lineAt(i).naturalTextRect().translated(origin);
    return rects;
}

void InforBar::relayout()
{
    m_text = fullText();
    m_text.replace(QLatin1Char('\n'), QChar::LineSeparator);

    const QWidget* parent = parentWidget();
    int limit = UiFont::px(kMaxWidth);
    int widest = limit;
    if (parent) {
        // 两侧尽量留边；父窗口太窄时宁可不留边，也不能比它宽
        widest = std::max(parent->width() - 2 * kParentMargin, std::min(parent->width(), kMinWidth));
        limit = std::min(limit, widest);
    }

    const auto measure = [this](int maxWidth) {
        const qreal padding = textLeft() + kRightPadding;
        QTextLayout layout;
        qreal natural = 0;
        const qreal textHeight = layoutText(layout, maxWidth - padding, &natural);
        const int width = std::clamp(qCeil(natural + padding) + 1, std::min(kMinWidth, maxWidth), maxWidth);
        return QSize(width, std::max(UiFont::px(kMinHeight), qCeil(textHeight) + 2 * kVerticalPadding));
    };
    QSize size = measure(limit);
    if (parent) {
        // 文字太长、按常规宽度会高出父窗口时先加宽，还放不下就截短：开头必须看得到
        const int maxHeight = parent->height() - 2 * kParentMargin;
        if (size.height() > maxHeight && widest > limit) size = measure(widest);
        if (size.height() > maxHeight) {
            trimText(size.width() - textLeft() - kRightPadding, maxHeight - 2 * kVerticalPadding);
            size = measure(size.width());
        }
    }
    resize(size);
    m_cache = QPixmap();
    update();
}


void InforBar::setColor(const QColor color)
{
    m_color = color;
    m_cache = QPixmap();
    update();
}


void InforBar::setIcon(const QIcon icon)
{
    m_icon = icon;
    m_cache = QPixmap();
    update();
}
