#include "FloatingWindow.h"
#include "config/ConfigManager.h"
#include "services/ForegroundWindow.h"
#include <QEvent>
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QWidget>
#include <algorithm>

namespace FloatingWindow {

namespace {
constexpr int kTopMargin = 12;
constexpr int kPanelGap = 6;

QRect screenOf(const QRect& anchor, const QList<QRect>& screens, const QRect& primary)
{
    for (const QRect& screen : screens) {
        if (screen.contains(anchor.center())) return screen;
    }
    return primary;
}

QPoint topCenter(const QSize& size, const QRect& primary)
{
    return QPoint(primary.left() + (primary.width() - size.width()) / 2, primary.top() + kTopMargin);
}

QSettings openSettings()
{
    // 和 ConfigManager 读写同一个 ini：QSettings 保留不认识的分组，互不覆盖
    return QSettings(ConfigManager::configFilePath(), QSettings::IniFormat);
}

class ForegroundKeeper : public QObject
{
public:
    using QObject::QObject;
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Show) ForegroundWindow::keepForegroundOnClick(static_cast<QWidget*>(watched)->winId());
        return false;
    }
};
}

void applyToolWindowFlags(QWidget* window)
{
    window->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                           | Qt::WindowDoesNotAcceptFocus);
    window->setAttribute(Qt::WA_TranslucentBackground);
    window->setAttribute(Qt::WA_ShowWithoutActivating);
    // macOS 上 Tool 窗口在应用失去焦点时会被系统隐藏，而录音时焦点在目标应用里
#ifdef Q_OS_MACOS
    window->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
}

void keepForegroundOnClick(QWidget* window)
{
    window->installEventFilter(new ForegroundKeeper(window));
}

void setAlwaysOnTop(QWidget* window, bool on)
{
    if (bool(window->windowFlags() & Qt::WindowStaysOnTopHint) == on) return;
    const bool wasVisible = window->isVisible();
    const QPoint where = window->pos();
    window->setWindowFlag(Qt::WindowStaysOnTopHint, on);
    if (wasVisible) {
        window->move(where);
        window->show();
        window->raise(); 
    }
}

QPoint place(const std::optional<QPoint>& saved, const QSize& size,
             const QList<QRect>& screens, const QRect& primary)
{
    if (!saved) return topCenter(size, primary);

    const QRect window(*saved, size);
    const QPoint center = window.center();
    const QRect* target = nullptr;
    qint64 bestOverlap = 0;
    for (const QRect& screen : screens) {
        if (screen.contains(center)) { target = &screen; break; }
        const QRect overlap = screen.intersected(window);
        const qint64 area = overlap.isValid() ? qint64(overlap.width()) * overlap.height() : 0;
        if (area > bestOverlap) { bestOverlap = area; target = &screen; }
    }
    if (!target) return topCenter(size, primary);   // 之前所在的屏幕已经拔掉，或分辨率变小后完全在屏外

    const int maxX = std::max(target->left(), target->right() - size.width() + 1);
    const int maxY = std::max(target->top(), target->bottom() - size.height() + 1);
    return QPoint(std::clamp(saved->x(), target->left(), maxX),
                  std::clamp(saved->y(), target->top(), maxY));
}

QPoint placeBelow(const QRect& anchor, const QSize& size,
                  const QList<QRect>& screens, const QRect& primary)
{
    const QRect target = screenOf(anchor, screens, primary);
    const int maxX = std::max(target.left(), target.right() - size.width() + 1);
    const int x = std::clamp(anchor.left(), target.left(), maxX);

    const int below = anchor.bottom() + 1 + kPanelGap;
    if (below + size.height() - 1 <= target.bottom()) return QPoint(x, below);

    const int above = anchor.top() - kPanelGap - size.height();
    if (above >= target.top()) return QPoint(x, above);

    return QPoint(x, std::max(target.top(), target.bottom() - size.height() + 1));
}

QSize roomBeside(const QRect& anchor, const QList<QRect>& screens, const QRect& primary)
{
    const QRect screen = screenOf(anchor, screens, primary);
    const int above = anchor.top() - kPanelGap - screen.top();
    const int below = screen.bottom() - anchor.bottom() - kPanelGap;
    return QSize(screen.width(), std::max(above, below));
}

QList<QRect> availableScreens()
{
    QList<QRect> screens;
    for (QScreen* screen : QGuiApplication::screens()) screens << screen->availableGeometry();
    return screens;
}

QRect primaryScreenArea()
{
    QScreen* primary = QGuiApplication::primaryScreen();
    return primary ? primary->availableGeometry() : QRect(0, 0, 1280, 720);
}

std::optional<QPoint> loadPosition(const QString& group)
{
    QSettings s = openSettings();
    s.beginGroup(group);
    if (!s.contains(QStringLiteral("x")) || !s.contains(QStringLiteral("y"))) return std::nullopt;
    return QPoint(s.value(QStringLiteral("x")).toInt(), s.value(QStringLiteral("y")).toInt());
}

void savePosition(const QString& group, const QPoint& pos)
{
    QSettings s = openSettings();
    s.beginGroup(group);
    s.setValue(QStringLiteral("x"), pos.x());
    s.setValue(QStringLiteral("y"), pos.y());
}

void clearPosition(const QString& group)
{
    QSettings s = openSettings();
    s.beginGroup(group);
    s.remove(QStringLiteral("x"));
    s.remove(QStringLiteral("y"));
}

std::optional<QSize> loadSize(const QString& group)
{
    QSettings s = openSettings();
    s.beginGroup(group);
    if (!s.contains(QStringLiteral("w")) || !s.contains(QStringLiteral("h"))) return std::nullopt;
    const QSize size(s.value(QStringLiteral("w")).toInt(), s.value(QStringLiteral("h")).toInt());
    if (size.width() <= 0 || size.height() <= 0) return std::nullopt;
    return size;
}

void saveSize(const QString& group, const QSize& size)
{
    QSettings s = openSettings();
    s.beginGroup(group);
    s.setValue(QStringLiteral("w"), size.width());
    s.setValue(QStringLiteral("h"), size.height());
}

void clearSize(const QString& group)
{
    QSettings s = openSettings();
    s.beginGroup(group);
    s.remove(QStringLiteral("w"));
    s.remove(QStringLiteral("h"));
}

void restore(QWidget* window, const QString& group)
{
    window->move(place(loadPosition(group), window->size(), availableScreens(), primaryScreenArea()));
}

}
