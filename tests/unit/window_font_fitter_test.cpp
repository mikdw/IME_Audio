#include <gtest/gtest.h>

#include <QApplication>
#include <QEventLoop>
#include <QMainWindow>
#include <QTimer>
#include <QWindow>

#include "ui/controls/WindowFontFitter.h"

// 字号调大时窗口被内容撑大，调回来要还原成用户原来的大小。
// 用一个能改最小尺寸的中心控件代替真实界面：换字号对窗口来说就是内容的最小尺寸变了。

namespace {

class WindowFontFitterTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        content = new QWidget;
        window.setCentralWidget(content);
        window.resize(400, 300);
        fitter = new WindowFontFitter(&window, [this]() { ++keptOnScreen; });
    }
    void font(const QSize& needed)
    {
        content->setMinimumSize(needed);
        fitter->fit();
        QApplication::processEvents();
    }
    // 从系统窗口那边改大小，和用户拖边框走同一条路
    void drag(const QSize& size)
    {
        window.windowHandle()->resize(size);
        QApplication::processEvents();
    }
    void show()
    {
        window.show();
        QApplication::processEvents();
    }

    QMainWindow window;
    QWidget* content = nullptr;
    WindowFontFitter* fitter = nullptr;
    int keptOnScreen = 0;
};

void waitMs(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

const QSize kSmall(100, 100), kLarge(600, 350);

}  // namespace

TEST_F(WindowFontFitterTest, GrowsAndReturns)
{
    show();
    font(kLarge);
    EXPECT_EQ(window.size(), kLarge);
    EXPECT_GT(keptOnScreen, 0);
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(400, 300));
}

// 大字号下切到更高的页面，窗口被内容再撑大一点，这不是用户拖的
TEST_F(WindowFontFitterTest, ContentGrowthIsNotTheUsersSize)
{
    show();
    font(kLarge);
    content->setMinimumSize(kLarge + QSize(0, 40));
    QApplication::processEvents();
    ASSERT_EQ(window.size(), kLarge + QSize(0, 40));
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(400, 300));
}

// 重启时字号已经是大的：窗口第一次显示就被撑大，之后调小要回到默认大小
TEST_F(WindowFontFitterTest, StartedWithALargeFont)
{
    content->setMinimumSize(kLarge);
    show();
    ASSERT_EQ(window.size(), kLarge);
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(400, 300));
}

TEST_F(WindowFontFitterTest, SizeDraggedByTheUserIsKept)
{
    show();
    drag(QSize(500, 320));
    font(kLarge);
    EXPECT_EQ(window.size(), kLarge);
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(500, 320));

    font(kLarge);
    drag(QSize(700, 420));
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(700, 420));
}

// 只拖了高度：宽度仍然还原
TEST_F(WindowFontFitterTest, EachDirectionIsRememberedSeparately)
{
    show();
    font(kLarge);
    drag(QSize(kLarge.width(), 500));
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(400, 500));
}

TEST_F(WindowFontFitterTest, FontChangedWhileMaximised)
{
    show();
    for (const bool full : { false, true }) {
        font(kLarge);
        if (full) window.showFullScreen();
        else window.showMaximized();
        QApplication::processEvents();
        const QSize filled = window.size();
        font(kSmall);
        EXPECT_EQ(window.size(), filled);   // 占满屏幕时不去动它
        window.showNormal();
        QApplication::processEvents();
        EXPECT_EQ(window.size(), QSize(400, 300));
    }
}

TEST_F(WindowFontFitterTest, MaximisingAloneChangesNothing)
{
    show();
    font(kLarge);
    window.showMaximized();
    QApplication::processEvents();
    window.showNormal();
    QApplication::processEvents();
    EXPECT_EQ(window.size(), kLarge);
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(400, 300));
}

// macOS 点缩放按钮：先逐帧变大，最后才报告已最大化。中间这些大小不是用户拖的
TEST_F(WindowFontFitterTest, ZoomAnimationIsNotTheUsersSize)
{
    show();
    drag(QSize(420, 310));   // 用户自己先拖了一次，隔一会儿才点缩放
    waitMs(400);
    for (const QSize& frame : { QSize(450, 330), QSize(560, 390), QSize(700, 460) }) drag(frame);
    window.showMaximized();
    QApplication::processEvents();
    font(kLarge);
    window.showNormal();
    QApplication::processEvents();
    EXPECT_EQ(window.size(), kLarge);
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(420, 310));
}

// 贴边工具把窗口拉大、又还原成原来的大小：等于没动过
TEST_F(WindowFontFitterTest, TiledAndRestoredIsTheOldSize)
{
    show();
    drag(QSize(900, 700));
    drag(QSize(400, 300));
    font(kLarge);
    EXPECT_EQ(window.size(), kLarge);
    drag(QSize(900, kLarge.height()));
    drag(kLarge);
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(400, 300));
}

TEST_F(WindowFontFitterTest, StartedWithALargeFontAndFilledTheScreen)
{
    content->setMinimumSize(kLarge);
    show();
    for (const bool full : { false, true }) {
        if (full) window.showFullScreen();
        else window.showMaximized();
        QApplication::processEvents();
        window.showNormal();
        QApplication::processEvents();
        EXPECT_EQ(window.size(), kLarge);
    }
    font(kSmall);
    EXPECT_EQ(window.size(), QSize(400, 300));
}
