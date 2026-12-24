#include "HoldRecordingBadge.h"
#include "UiFont.h"

#include <QCursor>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
// 窗口比胶囊四周多留一圈，给圆点光晕、投影和上浮位移腾地方，避免被窗口边缘裁掉
constexpr int kWidth = 132;
constexpr int kHeight = 40;
constexpr qreal kPillH = 24.0;
constexpr qreal kDot = 6.0;                  // 麦克风圆点半径
constexpr qreal kRise = 6.0;                 // 淡入时自下而上浮起的距离（像素）
constexpr int kGap = 14;                     // 胶囊底边与指针的距离
constexpr int kFadeInMs = 240;
constexpr int kFadeOutMs = 200;
constexpr int kBreathMs = 1600;              // 圆点呼吸周期：慢一些显得柔和
constexpr int kTickMs = 16;                  // ~60 fps：浮标很小，重绘便宜
constexpr qreal kFollow = 0.22;              // 每帧向目标靠近的比例：跟手又不僵硬

// 淡紫配色：浅底深字，压在浅色或深色窗口上都看得清
const QColor kPillFill(243, 238, 255, 240);
const QColor kPillBorder(196, 181, 253);
const QColor kAccent(167, 139, 250);
const QColor kText(91, 70, 168);

qreal easeOutCubic(qreal x) { const qreal u = 1.0 - x; return 1.0 - u * u * u; }
qreal easeInCubic(qreal x) { return x * x * x; }
}

HoldRecordingBadge::HoldRecordingBadge(QWidget* parent)
    : QWidget(parent)
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                   | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    UiFont::fixSize(this, kWidth, kHeight);

    m_tick.setInterval(kTickMs);
    m_tick.setTimerType(Qt::PreciseTimer);
    connect(&m_tick, &QTimer::timeout, this, &HoldRecordingBadge::onTick);
}

void HoldRecordingBadge::begin(const QPoint& anchor)
{
    // 淡出途中又按下：从当前透明度接着淡入，不闪一下；位置也从当前位置接着缓动
    const bool wasVisible = isVisible();
    m_startLevel = wasVisible ? level() : 0.0;
    m_ending = false;
    if (!wasVisible) {
        m_pos = targetFor(anchor);
        move(m_pos.toPoint());
    }
    m_clock.start();
    m_animClock.start();
    m_tick.start();
    show();
    raise();
}

void HoldRecordingBadge::end()
{
    if (!isVisible() || m_ending) return;
    m_startLevel = level();
    m_ending = true;
    m_animClock.start();
    if (!m_tick.isActive()) m_tick.start();
}

void HoldRecordingBadge::onTick()
{
    if (m_ending && m_animClock.elapsed() >= kFadeOutMs) {
        m_tick.stop();
        m_ending = false;
        hide();
        return;
    }
    // 录音期间缓动跟随指针：每帧只走剩余距离的一部分，起步快、收尾慢，不会生硬地跳到新位置
    if (!m_ending) {
        m_pos += (targetFor(QCursor::pos()) - m_pos) * kFollow;
        const QPoint p = m_pos.toPoint();
        if (p != pos()) move(p);
    }
    update();
}

qreal HoldRecordingBadge::level() const
{
    if (!m_animClock.isValid()) return 0.0;
    const qreal ms = qreal(m_animClock.elapsed());
    // 淡入先快后慢，淡出先慢后快：两头都没有突变
    if (m_ending) return m_startLevel * (1.0 - easeInCubic(std::min(ms / kFadeOutMs, 1.0)));
    return m_startLevel + (1.0 - m_startLevel) * easeOutCubic(std::min(ms / kFadeInMs, 1.0));
}

int HoldRecordingBadge::elapsedSeconds() const
{
    return m_clock.isValid() ? int(m_clock.elapsed() / 1000) : 0;
}

QString HoldRecordingBadge::timerText() const
{
    const int s = elapsedSeconds();
    return tr("Recording · %1").arg(QStringLiteral("%1:%2")
        .arg(s / 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0')));
}

QPointF HoldRecordingBadge::targetFor(const QPoint& anchor) const
{
    QScreen* screen = QGuiApplication::screenAt(anchor);
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect area = screen->availableGeometry();

    // 胶囊居中落在指针正上方；上方放不下（指针贴着屏幕顶）就改放到指针下方，避开光标本身
    const qreal pillH = UiFont::px(int(kPillH));
    const qreal margin = (height() - pillH) / 2.0;
    qreal top = anchor.y() - kGap - pillH - margin;
    if (top < area.top()) top = anchor.y() + 22 - margin;
    qreal left = anchor.x() - width() / 2.0;
    left = std::clamp(left, qreal(area.left()), qreal(area.right() - width() + 1));
    top = std::clamp(top, qreal(area.top()), qreal(area.bottom() - height() + 1));
    return { left, top };
}

void HoldRecordingBadge::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);

    const qreal lv = std::clamp(level(), 0.0, 1.0);
    const qreal t = m_clock.isValid() ? qreal(m_clock.elapsed()) : 0.0;
    p.setOpacity(lv);

    // 文字决定胶囊宽度：翻译长短不同，胶囊随之伸缩，始终水平居中
    QFont f = font();
    f.setPointSizeF(UiFont::pt(8.5));
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    const QString text = timerText();
    const QFontMetricsF fm(f);
    const qreal textW = fm.horizontalAdvance(text);
    const qreal padL = 7.0 + kDot * 2 + 6.0;
    const qreal pillH = UiFont::px(int(kPillH));
    const qreal pillW = std::min(qreal(width() - 6), padL + textW + 11.0);

    // 进出场：淡入时由下往上浮起并从 0.94 放大到 1；淡出时反向。没有回弹，观感更柔和
    p.translate(width() / 2.0, height() / 2.0 + (1.0 - lv) * kRise);
    const qreal scale = 0.94 + 0.06 * lv;
    p.scale(scale, scale);

    const QRectF pill(-pillW / 2.0, -pillH / 2.0, pillW, pillH);
    // 柔和投影：两层半透明圆角矩形叠出来，不用模糊滤镜，每帧开销很小
    p.setPen(Qt::NoPen);
    for (int i = 2; i >= 1; --i) {
        p.setBrush(QColor(80, 60, 140, 14 * i));
        p.drawRoundedRect(pill.translated(0, 1.5).adjusted(-i, -i + 1, i, i), pillH / 2 + i, pillH / 2 + i);
    }
    p.setPen(QPen(kPillBorder, 1));
    p.setBrush(kPillFill);
    p.drawRoundedRect(pill, pillH / 2, pillH / 2);

    // 麦克风圆点：余弦呼吸驱动光晕的大小和浓淡，表示"正在收音"
    const QPointF dot(pill.left() + 7.0 + kDot, 0);
    const qreal breath = 0.5 - 0.5 * std::cos(t / kBreathMs * 2.0 * std::numbers::pi);   // 0~1 平滑往复
    QColor halo = kAccent;
    halo.setAlphaF(0.16 + 0.16 * breath);
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    const qreal haloR = kDot + 1.5 + 2.5 * breath;
    p.drawEllipse(dot, haloR, haloR);
    p.setBrush(kAccent);
    p.drawEllipse(dot, kDot, kDot);

    // 白色麦克风线条，按圆点大小缩放
    p.save();
    p.translate(dot);
    p.scale(kDot / 24.0, kDot / 24.0);
    p.setPen(QPen(Qt::white, 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(-6, -15, 12, 19), 6, 6);
    QPainterPath arc;
    arc.moveTo(-11, -3);
    arc.arcTo(QRectF(-11, -12, 22, 22), 180, 180);   // 向下凸的半圆
    p.drawPath(arc);
    p.drawLine(QPointF(0, 10), QPointF(0, 15));
    p.restore();

    p.setPen(kText);
    p.drawText(QRectF(pill.left() + padL, pill.top(), textW + 2, pillH), Qt::AlignVCenter | Qt::AlignLeft, text);
}
