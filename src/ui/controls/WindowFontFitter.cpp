#include "WindowFontFitter.h"

#include <QCoreApplication>
#include <QResizeEvent>
#include <QTimer>
#include <QWidget>

namespace {
constexpr int kSameBurstMs = 250;    // 动画每帧隔十几毫秒，隔得更久就是另一次改大小
constexpr int kStateDelayMs = 1500;  // 进全屏的动画约一秒，状态在动画结束后才变
}

WindowFontFitter::WindowFontFitter(QWidget* window, std::function<void()> keepOnScreen)
    : QObject(window), m_window(window), m_keepOnScreen(std::move(keepOnScreen)), m_wanted(window->size()), m_fitted(window->size()), m_wantedAtFit(window->size())
{
    window->installEventFilter(this);
}

bool WindowFontFitter::fillsScreen() const
{
    return m_window->windowState() & (Qt::WindowMaximized | Qt::WindowFullScreen);
}

void WindowFontFitter::fit()
{
    if (fillsScreen()) {
        m_pending = true;
        return;
    }
    m_pending = false;
    // 布局一层套一层，每层处理完才通知外层：全部做完才知道窗口新的最小尺寸
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    m_window->resize(m_wanted);   // 小于内容所需的最小尺寸时，Qt 会自动取最小尺寸
    if (m_window->isVisible() && m_keepOnScreen) m_keepOnScreen();
    remember(m_window->size());
}

void WindowFontFitter::remember(const QSize& fitted)
{
    m_fitted = fitted;
    m_wantedAtFit = m_wanted;
}

bool WindowFontFitter::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize && !fillsScreen()) {
        const auto* e = static_cast<QResizeEvent*>(event);
        if (!e->spontaneous()) {
            remember(e->size());
        } else {
            const QSize before = m_wanted;
            // 宽高分开看：系统只压低了高度时，宽度仍按原来想要的算
            const auto wanted = [](int now, int fitted, int wantedAtFit) { return now == fitted ? wantedAtFit : now; };
            if (e->size().width() != e->oldSize().width())
                m_wanted.setWidth(wanted(e->size().width(), m_fitted.width(), m_wantedAtFit.width()));
            if (e->size().height() != e->oldSize().height())
                m_wanted.setHeight(wanted(e->size().height(), m_fitted.height(), m_wantedAtFit.height()));
            if (m_wanted != before) {
                if (!m_lastResize.isValid() || m_lastResize.elapsed() > kSameBurstMs) m_beforeResizes = before;
                m_lastResize.start();
            }
        }
    } else if (event->type() == QEvent::WindowStateChange) {
        if (fillsScreen()) {
            if (m_lastResize.isValid() && m_lastResize.elapsed() < kStateDelayMs) m_wanted = m_beforeResizes;
            m_lastResize.invalidate();
        } else if (m_pending) {
            // 等系统把窗口恢复成平常大小之后再调
            QTimer::singleShot(0, this, &WindowFontFitter::fit);
        }
    }
    return QObject::eventFilter(watched, event);
}
