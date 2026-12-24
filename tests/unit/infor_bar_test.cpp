#include <gtest/gtest.h>

#include <QApplication>
#include <QEnterEvent>
#include <QPointer>

#include "ui/controls/UiFont.h"
#include "ui/infobar/inforbar.h"
#include "ui/infobar/inforposmanager.h"
#include "../support/pump_until.h"

namespace {

constexpr int kMargin = 24;
constexpr int kSpacing = 16;

class InforBarTest : public ::testing::Test {
protected:
    void SetUp() override {
        InforBarManager::registerManager<BottomRightInfoBarManager>(I_BOTTOM_RIGHT);
        oldSize = UiFont::pointSize();
        window.resize(800, 600);
        window.show();
    }
    void TearDown() override {
        InforBar::setDurationsForTest(InforBar::kBriefMs, InforBar::kImportantMs);
        UiFont::setCurrent({}, oldSize);
    }

    InforBar* error(const QString& text) { return InforBar::error("", text, I_BOTTOM_RIGHT, &window); }
    int barCount() const { return int(window.findChildren<InforBar*>().size()); }

    // 右下角叠放：第一条贴底，之后依次往上
    bool stacked(const QList<InforBar*>& bars) const {
        int bottom = window.height() - kMargin;
        for (const InforBar* bar : bars) {
            if (bar->pos() != QPoint(window.width() - bar->width() - kMargin, bottom - bar->height())) return false;
            bottom -= bar->height() + kSpacing;
        }
        return true;
    }

    QWidget window;
    int oldSize = 0;
};

bool allLinesInside(const InforBar& bar) {
    const QRectF inner = QRectF(bar.rect()).adjusted(5, 5, -5, -5);   // 阴影以内的气泡
    for (const QRectF& line : bar.lineRects())
        if (!inner.contains(line)) return false;
    return true;
}

const QString kLong = QStringLiteral(
    "语音识别失败\n服务器返回了一段很长的错误说明，需要换行才能读完整：请检查网络连接与密钥是否正确，然后重新开始录音。\n"
    "/Users/someone/Library/Application Support/ImeAudio/sherpa/models/a-very-long-directory-name-without-any-spaces-at-all/model.int8.onnx");

void enter(QWidget* w) {
    QEnterEvent event(QPointF(1, 1), QPointF(1, 1), QPointF(1, 1));
    QApplication::sendEvent(w, &event);
}

void leave(QWidget* w) {
    QEvent event(QEvent::Leave);
    QApplication::sendEvent(w, &event);
}

} // namespace

TEST_F(InforBarTest, ErrorsAndWarningsStayLonger) {
    EXPECT_EQ(InforBar::info("", "i", I_BOTTOM_RIGHT, &window)->duration(), 1000);
    EXPECT_EQ(InforBar::success("", "s", I_BOTTOM_RIGHT, &window)->duration(), 1000);
    EXPECT_EQ(InforBar::warning("", "w", I_BOTTOM_RIGHT, &window)->duration(), 8000);
    EXPECT_EQ(error("e")->duration(), 8000);
}

TEST_F(InforBarTest, BarDisappearsAfterItsOwnDurationAndIsDestroyed) {
    InforBar::setDurationsForTest(50, 1500);
    QPointer<InforBar> brief = InforBar::info("", "brief", I_BOTTOM_RIGHT, &window);
    QPointer<InforBar> important = error("important");
    ASSERT_TRUE(pumpUntil([&] { return brief.isNull(); }, 1200));
    ASSERT_FALSE(important.isNull());
    EXPECT_TRUE(pumpUntil([&] { return important.isNull(); }, 4000));
}

TEST_F(InforBarTest, HoverKeepsItAndLeavingRestartsTheTime) {
    InforBar::setDurationsForTest(50, 300);
    QPointer<InforBar> bar = error("hover me");
    enter(bar);
    pumpUntil([] { return false; }, 1000);
    ASSERT_FALSE(bar.isNull());
    leave(bar);
    pumpUntil([] { return false; }, 150);
    ASSERT_FALSE(bar.isNull());   // 重新计时，不是立刻消失
    EXPECT_TRUE(pumpUntil([&] { return bar.isNull(); }, 3000));
}

TEST_F(InforBarTest, HoverDuringFadeOutBringsItBack) {
    InforBar::setDurationsForTest(50, 50);
    QPointer<InforBar> bar = error("fading");
    ASSERT_TRUE(pumpUntil([&] { return bar && bar->property("opacity").toReal() < 0.9; }, 2000, 5));
    enter(bar);
    EXPECT_EQ(bar->property("opacity").toReal(), 1.0);
    pumpUntil([] { return false; }, 700);
    EXPECT_FALSE(bar.isNull());
}

TEST_F(InforBarTest, NewLineStartsANewLine) {
    InforBar* bar = error("title\ncause");
    ASSERT_EQ(bar->lineRects().size(), 2);
    EXPECT_GT(bar->lineRects()[1].top(), bar->lineRects()[0].top());
    EXPECT_TRUE(allLinesInside(*bar));
}

TEST_F(InforBarTest, SingleLineKeepsTheOldHeight) {
    UiFont::setCurrent({}, 9);
    EXPECT_EQ(error("short")->height(), 40);
}

TEST_F(InforBarTest, LongTextWrapsAndStaysInside) {
    for (int size : { 9, 18 }) {
        UiFont::setCurrent({}, size);
        InforBar* bar = error(kLong + QString::number(size));
        EXPECT_LE(bar->width(), std::min(UiFont::px(440), window.width())) << size;
        EXPECT_GT(bar->lineRects().size(), 3) << size;
        EXPECT_GT(bar->height(), 3 * bar->lineRects().first().height()) << size;
        EXPECT_TRUE(allLinesInside(*bar)) << size;
    }
}

TEST_F(InforBarTest, NeverWiderThanANarrowParentAndFollowsResize) {
    InforBar* bar = error(kLong);
    const int wide = bar->width();
    window.resize(260, 600);
    ASSERT_TRUE(pumpUntil([&] { return bar->width() <= window.width() && bar->width() < wide; }, 2000));
    EXPECT_TRUE(allLinesInside(*bar));
    EXPECT_TRUE(pumpUntil([&] { return stacked({ bar }); }, 2000));
    window.resize(800, 600);
    EXPECT_TRUE(pumpUntil([&] { return bar->width() == wide && stacked({ bar }); }, 2000));
}

TEST_F(InforBarTest, StacksDifferentHeightsAndClosesTheMiddleOne) {
    InforBar* first = error("one");
    InforBar* middle = error(kLong);
    InforBar* last = error("three\nlines\nhere");
    ASSERT_NE(first->height(), middle->height());
    ASSERT_TRUE(pumpUntil([&] { return stacked({ first, middle, last }); }, 2000));
    middle->close();
    EXPECT_TRUE(pumpUntil([&] { return stacked({ first, last }); }, 2000));
    first->close();
    EXPECT_TRUE(pumpUntil([&] { return stacked({ last }); }, 2000));
}

TEST_F(InforBarTest, BarsCreatedWhileParentIsHiddenStackWhenShown) {
    window.hide();
    InforBar* first = error("hidden one");
    InforBar* second = error("hidden two\nsecond line");
    EXPECT_EQ(error("hidden one"), first);
    window.show();
    EXPECT_TRUE(pumpUntil([&] { return stacked({ first, second }); }, 2000));
    window.hide();
    window.show();
    EXPECT_TRUE(pumpUntil([&] { return stacked({ first, second }); }, 2000));
    EXPECT_EQ(barCount(), 2);
}

TEST_F(InforBarTest, DestroyedWithParentLeavesNothingBehind) {
    auto* other = new QWidget;
    other->resize(400, 300);
    other->show();
    InforBar::error("", "a", I_BOTTOM_RIGHT, other);
    InforBar::error("", "b", I_BOTTOM_RIGHT, other);
    delete other;
    QApplication::processEvents();
    EXPECT_FALSE(InforBarManager::make(I_BOTTOM_RIGHT)->m_inforBars.contains(other));
}

TEST_F(InforBarTest, DeletingOneBarRestacksTheRest) {
    InforBar* first = error("x");
    InforBar* second = error("y");
    delete first;
    EXPECT_TRUE(pumpUntil([&] { return stacked({ second }); }, 2000));
}

TEST_F(InforBarTest, RepeatedMessageRestartsInsteadOfPiling) {
    InforBar::setDurationsForTest(50, 600);
    QPointer<InforBar> bar = error("same");
    pumpUntil([] { return false; }, 400);
    ASSERT_FALSE(bar.isNull());
    EXPECT_EQ(error("same"), bar.data());
    EXPECT_EQ(barCount(), 1);
    pumpUntil([] { return false; }, 700);   // 不重新计时的话 600+400 ms 时已经关掉
    EXPECT_FALSE(bar.isNull());
    EXPECT_NE(error("different"), bar.data());
    EXPECT_NE(InforBar::warning("", "same", I_BOTTOM_RIGHT, &window), bar.data());
    EXPECT_EQ(barCount(), 3);
}

TEST_F(InforBarTest, SameMessageAfterClosingShowsAgain) {
    InforBar* first = error("again");
    first->close();
    InforBar* second = error("again");
    EXPECT_NE(first, second);
}
