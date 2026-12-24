#pragma once

#include <QPointF>
#include <QRect>
#include <QSize>
#include <algorithm>
#include <cmath>

// @brief 实时字幕在屏幕上的位置：一个 (x, y) 比例坐标，纯几何、不依赖任何控件，
// 悬浮窗、设置页的缩略图、屏幕预览共用同一套算法，三处才不会错位。
//
// x：卡片在「左右各留 kSideMargin 后能移动的范围」里的比例：0 贴左、0.5 居中、1 贴右，与卡片宽度无关。
//    这样缩略图里画得比真实卡片大，两边的左/中/右仍然一一对应，中间位置也不会有拖不到的死区。
// y：同理，卡片在「上下各留 kEdgeMargin 后能移动的范围」里的比例：0 贴上沿、0.5 居中、1 贴下沿，与卡片高度无关。
//    缩略图把手比真实字幕高得多，如果记「贴边那条线」，拖到正中时真实字幕会偏高半个高度差；按范围比例则任何大小下都居中。
//    y = 0 / 1 时字幕变高，上沿 / 下沿不动（卡片不抖）；0 到 1 之间字幕变高，卡片按比例上下挪动，0.5 时向两边对称长。
// x = 0 / 0.5 / 1、y = 0 / 1 正好就是原来的 左/中/右 × 上/下 六个预设，与卡片大小无关。
namespace CaptionPlacement {

inline constexpr int kSideMargin = 48;   // 卡片靠左/右时离屏幕边（右侧还要给悬停按钮留位置）
inline constexpr int kEdgeMargin = 25;   // 卡片贴上/下时离屏幕边
inline constexpr double kDefaultX = 0.5;
inline constexpr double kDefaultY = 1.0;

inline QPointF defaultPlacement() { return QPointF(kDefaultX, kDefaultY); }

inline QPointF clamped(const QPointF& p)
{
    return QPointF(std::clamp(p.x(), 0.0, 1.0), std::clamp(p.y(), 0.0, 1.0));
}

inline bool atTop(const QPointF& p) { return p.y() < 0.5; }

// 老版本的六个预设（align：0 左 / 1 中 / 2 右）换成比例坐标
inline QPointF fromPreset(bool top, int align)
{
    return QPointF(std::clamp(align, 0, 2) / 2.0, top ? 0.0 : 1.0);
}

// 卡片在屏幕上的矩形（屏幕坐标）。geo 是屏幕可用区域，card 是卡片大小
inline QRect cardRect(const QRect& geo, const QSize& card, const QPointF& placement)
{
    const QPointF p = clamped(placement);
    const int minLeft = geo.left() + kSideMargin;
    const int maxLeft = std::max(minLeft, geo.right() + 1 - kSideMargin - card.width());
    const int left = int(std::lround(minLeft + p.x() * (maxLeft - minLeft)));

    const int minTop = geo.top() + kEdgeMargin;
    const int maxTop = std::max(minTop, geo.bottom() + 1 - kEdgeMargin - card.height());
    const int top = int(std::lround(minTop + p.y() * (maxTop - minTop)));
    return QRect(QPoint(left, top), card);
}

// 同 cardRect，但不取整：动画中卡片大小每帧都在变，落点取整会让窗口位置来回差 1px，卡片看上去在抖
inline QRectF cardRectF(const QRect& geo, const QSizeF& card, const QPointF& placement)
{
    const QPointF p = clamped(placement);
    const double minLeft = geo.left() + kSideMargin;
    const double maxLeft = std::max(minLeft, geo.right() + 1.0 - kSideMargin - card.width());
    const double minTop = geo.top() + kEdgeMargin;
    const double maxTop = std::max(minTop, geo.bottom() + 1.0 - kEdgeMargin - card.height());
    return QRectF(minLeft + p.x() * (maxLeft - minLeft), minTop + p.y() * (maxTop - minTop), card.width(), card.height());
}

// 反过来：卡片中心落在屏幕坐标 center 时对应的比例坐标（拖动时用）
inline QPointF fromCardCenter(const QRect& geo, const QSize& card, const QPointF& center)
{
    const double minLeft = geo.left() + kSideMargin;
    const double maxLeft = std::max(minLeft, geo.right() + 1.0 - kSideMargin - card.width());
    const double slack = maxLeft - minLeft;
    const double x = slack > 0 ? (center.x() - card.width() / 2.0 - minLeft) / slack : 0.5;
    const double minTop = geo.top() + kEdgeMargin;
    const double maxTop = std::max(minTop, geo.bottom() + 1.0 - kEdgeMargin - card.height());
    const double slackY = maxTop - minTop;
    const double y = slackY > 0 ? (center.y() - card.height() / 2.0 - minTop) / slackY : 0.5;
    return clamped(QPointF(x, y));
}

// 指令条放在卡片上方还是下方：优先 preferBelow 那一侧，那一侧放不下而另一侧放得下才换边，免得夹回屏幕内时盖住卡片
inline bool anchorBelow(const QRect& geo, const QRect& anchor, int height, int gap, bool preferBelow)
{
    const bool fitsBelow = anchor.bottom() + gap + height <= geo.bottom();
    const bool fitsAbove = anchor.top() - gap - height >= geo.top();
    if (preferBelow) return fitsBelow || !fitsAbove;
    return !fitsAbove && fitsBelow;
}

// 老版本拖动记下的绝对锚点（卡片中线 × 贴边那条线）换成比例坐标；用一个常见大小的卡片估算中心
inline QPointF fromLegacyAnchor(const QRect& geo, bool wasAtTop, const QPoint& anchor)
{
    const QSize nominal(220, 60);
    const double cy = wasAtTop ? anchor.y() + nominal.height() / 2.0 : anchor.y() - nominal.height() / 2.0;
    return fromCardCenter(geo, nominal, QPointF(anchor.x(), cy));
}

// 拖动时的磁吸：横向靠近 左/中/右、竖向靠近 上/中/下 就吸过去。
enum class SnapX { None, Left, Center, Right };
enum class SnapY { None, Top, Middle, Bottom };
struct SnapResult {
    QPointF placement;
    SnapX x = SnapX::None;
    SnapY y = SnapY::None;
};

inline SnapResult snap(const QRect& geo, const QSize& card, const QPointF& placement, double tolerancePx)
{
    SnapResult r;
    r.placement = clamped(placement);
    const QRect rect = cardRect(geo, card, r.placement);

    const double dLeft = std::abs(rect.left() - (geo.left() + kSideMargin));
    const double dRight = std::abs((rect.right() + 1) - (geo.right() + 1 - kSideMargin));
    const double dCenterX = std::abs(rect.center().x() + 0.5 - (geo.left() + geo.width() / 2.0));
    double best = tolerancePx;
    if (dLeft <= best) { best = dLeft; r.x = SnapX::Left; }
    if (dRight < best) { best = dRight; r.x = SnapX::Right; }
    if (dCenterX < best) { best = dCenterX; r.x = SnapX::Center; }

    const double dTop = std::abs(rect.top() - (geo.top() + kEdgeMargin));
    const double dBottom = std::abs((rect.bottom() + 1) - (geo.bottom() + 1 - kEdgeMargin));
    const double dMiddle = std::abs(rect.center().y() + 0.5 - (geo.top() + geo.height() / 2.0));
    best = tolerancePx;
    if (dTop <= best) { best = dTop; r.y = SnapY::Top; }
    if (dBottom < best) { best = dBottom; r.y = SnapY::Bottom; }
    if (dMiddle < best) { best = dMiddle; r.y = SnapY::Middle; }

    switch (r.x) {
    case SnapX::Left: r.placement.setX(0.0); break;
    case SnapX::Center: r.placement.setX(0.5); break;
    case SnapX::Right: r.placement.setX(1.0); break;
    case SnapX::None: break;
    }
    switch (r.y) {
    case SnapY::Top: r.placement.setY(0.0); break;
    case SnapY::Bottom: r.placement.setY(1.0); break;
    case SnapY::Middle: r.placement.setY(0.5); break;
    case SnapY::None: break;
    }
    return r;
}

}  // namespace CaptionPlacement
