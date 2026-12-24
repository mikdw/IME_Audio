#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QSize>
#include <functional>

class QWidget;

// @brief 让窗口大小跟着界面字号走：字大了内容放不下时窗口被撑大，字号调回来就还原成用户原来的大小。
// 只有用户自己拖出来的大小才算数；内容撑大、程序调整的都不算。
class WindowFontFitter : public QObject
{
    Q_OBJECT
public:
    // 建立时窗口的大小就是默认字号下应有的大小；keepOnScreen 在撑大之后调用，把窗口收回屏幕内
    WindowFontFitter(QWidget* window, std::function<void()> keepOnScreen);

    // 字号变化、控件都改完尺寸之后调用。最大化或全屏时先记下，退出后再做
    void fit();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool fillsScreen() const;
    void remember(const QSize& fitted);

    QWidget* m_window;
    std::function<void()> m_keepOnScreen;
    QSize m_wanted;          // 用户想要的大小，内容放得下时窗口就该这么大
    QSize m_fitted;          // 最近一次由程序或内容决定的大小
    QSize m_wantedAtFit;     // 定下 m_fitted 时的 m_wanted：窗口被拖走又回到 m_fitted，就等于没拖过
    // macOS 缩放窗口时先逐帧发来大小变化，最后才报告已最大化：这一串变化不是用户拖的，要能退回去
    QElapsedTimer m_lastResize;
    QSize m_beforeResizes;   // 这一串变化开始前的 m_wanted
    bool m_pending = false;
};
