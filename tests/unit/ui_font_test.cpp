#include <gtest/gtest.h>
#include <QApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "ui/controls/AnimatedCheckbox.h"
#include "ui/controls/ExpandPanel.h"
#include "ui/controls/ShortcutEdit.h"
#include "ui/controls/UiFont.h"
#include "ui/controls/WheelGuard.h"
#include "ui/delegates/DictionaryProfileDelegate.h"
#include "ui/delegates/ModelInfoDelegate.h"
#include "ui/delegates/TermCardDelegate.h"
#include "ui/delegates/TranscriptLineDelegate.h"
#include "ui/pages/LiveTranscriptWidget.h"
#include "ui/controls/FloatingWindow.h"
#include "config/ConfigManager.h"
#include "font_test_fixture.h"
#include <QElapsedTimer>
#include <QTemporaryDir>

using uifont_test::UiFontTest;
using uifont_test::metricsAtCurrentSize;
using uifont_test::readTheme;

namespace {

const char* const kThemes[] = { "myblackstyle.qss", "mygraystyle.qss", "mywhitestyle.qss" };
// Windows / Linux 上这两个平台参数的取值；写死在这里，好在任一平台上验证它们的行为
constexpr int kWindowsBase = 9;

QString installedFamily()
{
    const QString current = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    const QStringList families = QFontDatabase::families();
    for (const QString& family : families) {
        if (!family.startsWith(QLatin1Char('.')) && family != current && QFontDatabase::isScalable(family)
            && QFontDatabase::writingSystems(family).contains(QFontDatabase::Latin))
            return family;
    }
    return {};
}

TEST_F(UiFontTest, WindowsDefaultsLeaveEveryThemeByteIdentical)
{
    for (const char* theme : kThemes) {
        const QString qss = readTheme(theme);
        ASSERT_TRUE(qss.contains(QStringLiteral("font: 9pt \"Microsoft YaHei\"")));
        EXPECT_EQ(UiFont::styleSheet(qss, QString(), kWindowsBase, kWindowsBase, QString()), qss) << theme;
    }
}

TEST_F(UiFontTest, MacDefaultsEnlargePointSizesButKeepPixelSizes)
{
    for (const char* theme : kThemes) {
        const QString out = UiFont::styleSheet(readTheme(theme), QString(), 12, 12, QStringLiteral("Sys"));
        EXPECT_TRUE(out.contains(QStringLiteral("font: 12pt \"Sys\""))) << theme;
        EXPECT_TRUE(out.contains(QStringLiteral("font: bold 10.6667pt \"Sys\""))) << theme;
        EXPECT_TRUE(out.contains(QStringLiteral("font-size: 13px"))) << theme;
        EXPECT_FALSE(out.contains(QStringLiteral("9pt"))) << theme;
        EXPECT_FALSE(out.contains(QStringLiteral("Microsoft YaHei"))) << theme;
    }
}

TEST_F(UiFontTest, ScalesFontSizesAndNothingElse)
{
    const QString qss = readTheme("mywhitestyle.qss");
    const QString out = UiFont::styleSheet(qss, QString(), 18, 12, QString());
    EXPECT_TRUE(out.contains(QStringLiteral("font: 18pt")));
    EXPECT_TRUE(out.contains(QStringLiteral("font-size: 16pt")));     // 分段按钮的 8pt
    EXPECT_TRUE(out.contains(QStringLiteral("font-size: 20px")));     // 13px * 1.5
    EXPECT_FALSE(out.contains(QStringLiteral("font-size: 13px")));
    // 把字号抹掉后，其余内容（padding、边框、宽高）应与原文一致
    static const QRegularExpression sizes(QStringLiteral(R"((font-size:\s*[\d.]+p[tx])|([\d.]+pt\b))"));
    EXPECT_EQ(QString(out).remove(sizes), QString(qss).remove(sizes));
}

TEST_F(UiFontTest, FamilyNameIsEscapedAndSurvivesQssParsing)
{
    const QString family = QStringLiteral("Od\"d\\Name");
    const QString out = UiFont::styleSheet(QStringLiteral("QLabel { font: 9pt \"Microsoft YaHei\"; }"),
                                           family, 9, 9, QString());
    EXPECT_EQ(out, QStringLiteral("QLabel { font: 9pt \"Od\\\"d\\\\Name\"; }"));
    QLabel label;
    label.setStyleSheet(out);
    label.ensurePolished();
    EXPECT_EQ(label.font().family(), family);
}

TEST_F(UiFontTest, UnknownFamilyFallsBackToDefault)
{
    UiFont::setCurrent(QStringLiteral("No Such Font 123"), kUiFontBaseSize);
    const QString qss = readTheme("myblackstyle.qss");
    EXPECT_FALSE(UiFont::styleSheet(qss).contains(QStringLiteral("No Such Font")));
    EXPECT_EQ(UiFont::styleSheet(qss),
              UiFont::styleSheet(qss, QString(), kUiFontBaseSize));
}

TEST_F(UiFontTest, WidgetsUnderTheThemeReportChosenSizeAndFamily)
{
    const QString family = installedFamily();
    ASSERT_FALSE(family.isEmpty());
    QLabel label(QStringLiteral("x"));
    QPushButton button(QStringLiteral("x"));
    for (const char* theme : kThemes) {
        apply(family, kUiFontMaxSize, theme);
        for (QWidget* w : std::initializer_list<QWidget*>{ &label, &button }) {
            w->ensurePolished();
            EXPECT_DOUBLE_EQ(w->font().pointSizeF(), kUiFontMaxSize * 1.0) << theme;
            EXPECT_EQ(w->font().family(), family) << theme;
        }
    }
    // 没选字体：mac 上应落到系统字体
    apply(QString(), kUiFontBaseSize);
    label.ensurePolished();
    EXPECT_DOUBLE_EQ(label.font().pointSizeF(), kUiFontBaseSize * 1.0);
#ifdef Q_OS_MACOS
    EXPECT_EQ(label.font().family(), QFontDatabase::systemFont(QFontDatabase::GeneralFont).family());
#endif
}

TEST_F(UiFontTest, ApplicationFontFollowsAndReturnsToTheOriginal)
{
    apply(QString(), kUiFontBaseSize);
    const QFont original = QApplication::font();
    const QString family = installedFamily();
    apply(family, kUiFontMaxSize);
    EXPECT_EQ(QApplication::font().family(), family);
    EXPECT_NEAR(QApplication::font().pointSizeF(), original.pointSizeF() * UiFont::scale(), 0.01);
    apply(QString(), kUiFontBaseSize);
    EXPECT_EQ(QApplication::font(), original);
}

TEST_F(UiFontTest, FixedSizesGrowAndReturn)
{
    QWidget box;
    UiFont::fixSize(&box, 100, 40);
    AnimatedCheckBox plain;
    AnimatedCheckBox labelled;
    labelled.setLabelText(QStringLiteral("Also type into the foreground window"));
    ShortcutEdit edit;
    QLabel local;
    UiFont::setStyleSheet(&local, QStringLiteral("font-size: 8pt;"));
    apply(QString(), kUiFontBaseSize);
    const QSize labelledBefore = labelled.size();
    const QString localBefore = local.styleSheet();

    apply(QString(), kUiFontMaxSize);
    const double s = UiFont::scale();
    EXPECT_EQ(box.minimumSize(), QSize(qRound(100 * s), qRound(40 * s)));
    EXPECT_EQ(box.maximumSize(), box.minimumSize());
    EXPECT_EQ(plain.width(), qRound(30 * s));
    EXPECT_GT(labelled.width(), labelledBefore.width());
    EXPECT_GE(labelled.width(), labelled.sizeHint().width());
    EXPECT_GE(labelled.height(), labelled.fontMetrics().height());
    EXPECT_EQ(edit.sizeHint().height(), qRound(30 * s));
    // 与默认字号下的样子比，不能和源文本比：mac 默认字号下磅值本来就换算过
    EXPECT_EQ(local.styleSheet(), UiFont::styleSheet(QStringLiteral("font-size: 8pt;"), {}, kUiFontMaxSize));
    EXPECT_NE(local.styleSheet(), localBefore);

    apply(QString(), kUiFontBaseSize);
    EXPECT_EQ(box.size(), QSize(100, 40));
    EXPECT_EQ(box.minimumSize(), QSize(100, 40));
    EXPECT_EQ(plain.size(), QSize(30, 30));
    EXPECT_EQ(labelled.size(), labelledBefore);

    // 小字号下框不缩小
    apply(QString(), kUiFontMinSize);
    EXPECT_EQ(box.size(), QSize(100, 40));
}

TEST_F(UiFontTest, ExpandPanelMinimumGrowsWithTheFontAndReturns)
{
    apply(QString(), kUiFontBaseSize);
    ExpandPanel panel;
    const QSize shadow = panel.minimumSize() - QSize(480, 300);
    EXPECT_EQ(shadow.width(), shadow.height());
    panel.setAttribute(Qt::WA_DontShowOnScreen);
    panel.show();
    panel.resize(panel.minimumSize());
    QApplication::processEvents();

    // 已经缩到最小的面板要被撑大，否则按钮会叠在一起
    apply(QString(), kUiFontMaxSize);
    const double s = UiFont::scale();
    const QSize expected = QSize(qRound(480 * s), qRound(300 * s)) + shadow;
    EXPECT_EQ(panel.minimumSize(), expected);
    EXPECT_EQ(panel.size(), expected);

    apply(QString(), kUiFontBaseSize);
    EXPECT_EQ(panel.minimumSize(), QSize(480, 300) + shadow);
    EXPECT_EQ(panel.size(), QSize(480, 300) + shadow);
}

// 用户拖出来的尺寸随字号等比变，调回来必须还是原来那个
TEST_F(UiFontTest, ExpandPanelKeepsTheUsersSizeAcrossFontChanges)
{
    apply(QString(), kUiFontBaseSize);
    ExpandPanel panel;
    panel.setAttribute(Qt::WA_DontShowOnScreen);
    panel.show();
    QApplication::processEvents();
    const QSize shadow = panel.minimumSize() - QSize(480, 300);
    // 测试用的离屏屏幕只有 800 宽，Windows / Linux 最多放大 1.56 倍，再宽就会被屏幕限住
    const QSize chosen = QSize(490, 340) + shadow;
    panel.resize(chosen);
    QApplication::processEvents();

    apply(QString(), kUiFontMaxSize);
    QApplication::processEvents();
    const double s = UiFont::scale();
    EXPECT_EQ(panel.size(), QSize(qRound(490 * s), qRound(340 * s)) + shadow);
    apply(QString(), kUiFontBaseSize);
    QApplication::processEvents();
    EXPECT_EQ(panel.size(), chosen);
}

// 横条贴着屏幕上沿、面板放大后，不能盖住横条，也不能超出屏幕
TEST_F(UiFontTest, EnlargedExpandPanelLeavesTheBarVisible)
{
    apply(QString(), kUiFontBaseSize);
    const QRect screen = FloatingWindow::primaryScreenArea();
    QWidget bar;
    bar.setAttribute(Qt::WA_DontShowOnScreen);
    bar.setGeometry(screen.left() + 20, screen.top(), 400, 48);
    bar.show();
    ExpandPanel panel;
    panel.setPages(new QWidget, new QWidget, new QWidget);
    panel.attachTo(&bar);
    panel.setAttribute(Qt::WA_DontShowOnScreen);
    panel.showPage(PanelState::Page::File);
    const QSize shadow = panel.minimumSize() - QSize(480, 300);
    const QSize chosen = QSize(490, screen.height() - 200) + shadow;
    panel.resize(chosen);
    QApplication::processEvents();
    const auto body = [&]() {
        return panel.geometry().adjusted(shadow.width() / 2, shadow.height() / 2, -shadow.width() / 2, -shadow.height() / 2);
    };
    ASSERT_FALSE(body().intersects(bar.geometry()));

    apply(QString(), kUiFontMaxSize);
    QApplication::processEvents();
    EXPECT_GT(panel.height(), chosen.height());
    EXPECT_FALSE(body().intersects(bar.geometry()));
    EXPECT_TRUE(screen.contains(body()));

    apply(QString(), kUiFontBaseSize);
    QApplication::processEvents();
    EXPECT_EQ(panel.size(), chosen);
}

// 横条在屏幕下沿时面板在它上方：面板变高后要往上挪，不能原地向下长、盖住横条
TEST_F(UiFontTest, ExpandPanelAboveTheBarMovesUpWhenItGrows)
{
    apply(QString(), kUiFontBaseSize);
    const QRect screen = FloatingWindow::primaryScreenArea();
    QWidget bar;
    bar.setAttribute(Qt::WA_DontShowOnScreen);
    bar.setGeometry(screen.left() + 20, screen.bottom() - 59, 400, 48);
    bar.show();
    ExpandPanel panel;
    panel.setPages(new QWidget, new QWidget, new QWidget);
    panel.attachTo(&bar);
    panel.setAttribute(Qt::WA_DontShowOnScreen);
    panel.showPage(PanelState::Page::File);
    QApplication::processEvents();
    const QSize shadow = panel.minimumSize() - QSize(480, 300);
    const auto body = [&]() {
        return panel.geometry().adjusted(shadow.width() / 2, shadow.height() / 2, -shadow.width() / 2, -shadow.height() / 2);
    };
    const QRect before = body();
    ASSERT_LT(before.bottom(), bar.y());
    apply(QString(), kUiFontMaxSize);
    QApplication::processEvents();
    EXPECT_GT(body().height(), before.height());
    EXPECT_LT(body().bottom(), bar.y());
    apply(QString(), kUiFontBaseSize);
    QApplication::processEvents();
    EXPECT_EQ(body(), before);
}

// 横条在哪块屏幕，就按哪块屏幕算
TEST_F(UiFontTest, RoomBesideTheBarFollowsItsScreen)
{
    const QRect big(0, 0, 1920, 1080), small(1920, 0, 1024, 700);
    const QSize onBig = FloatingWindow::roomBeside(QRect(100, 12, 400, 48), { big, small }, big);
    const QSize onSmall = FloatingWindow::roomBeside(QRect(2000, 12, 400, 48), { big, small }, big);
    EXPECT_EQ(onBig.width(), 1920);
    EXPECT_LE(onBig.height(), 1080 - 48);
    EXPECT_EQ(onSmall.width(), 1024);
    EXPECT_LE(onSmall.height(), 700 - 48);
    EXPECT_GT(onSmall.height(), 600);
}

// 算出来的地方要真放得下：横条在屏幕任何高度，按这个大小摆的面板都不碰它
TEST_F(UiFontTest, PanelAsTallAsTheRoomNeverCoversTheBar)
{
    const QRect screen(0, 30, 1440, 830);
    for (int y = screen.top(); y + 48 <= screen.bottom() + 1; y += 7) {
        const QRect bar(100, y, 400, 48);
        const QRect withGap = bar.adjusted(0, -6, 0, 6);
        const QSize room = FloatingWindow::roomBeside(bar, { screen }, screen);
        const QRect panel(FloatingWindow::placeBelow(bar, room, { screen }, screen), room);
        EXPECT_FALSE(panel.intersects(withGap)) << "bar y=" << y;
        EXPECT_TRUE(screen.contains(panel)) << "bar y=" << y;
        // 再高 1px 就要挤进间隙，说明没有白白缩小
        const QSize taller = room + QSize(0, 1);
        EXPECT_TRUE(QRect(FloatingWindow::placeBelow(bar, taller, { screen }, screen), taller).intersects(withGap)) << "bar y=" << y;
    }
}

// 高度正被屏幕压着时只拖宽度：压低后的高度不是用户选的，字号调回来要恢复
TEST_F(UiFontTest, DraggingThePanelWidthKeepsTheChosenHeight)
{
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath(QStringLiteral("t.ini")));
    apply(QString(), kUiFontBaseSize);
    {
        const QRect screen = FloatingWindow::primaryScreenArea();
        QWidget bar;
        bar.setAttribute(Qt::WA_DontShowOnScreen);
        bar.setGeometry(screen.left() + 20, screen.center().y() - 24, 400, 48);   // 上下都只剩小半屏
        bar.show();
        ExpandPanel panel;
        panel.setPages(new QWidget, new QWidget, new QWidget);
        const QSize shadow = panel.minimumSize() - QSize(480, 300);
        panel.attachTo(&bar);
        panel.setAttribute(Qt::WA_DontShowOnScreen);
        panel.showPage(PanelState::Page::File);
        const QSize chosen = QSize(490, 500) + shadow;
        panel.resize(chosen);
        QApplication::processEvents();
        bar.move(bar.x(), bar.y() - 5);   // 横条动了会重新定尺寸
        QApplication::processEvents();
        ASSERT_LT(screen.height() / 2, chosen.height());
        EXPECT_EQ(panel.size(), chosen) << "默认字号下放不下也按用户选的大小来";

        apply(QString(), kUiFontMaxSize);
        QApplication::processEvents();
        ASSERT_LT(panel.height() - shadow.height(), UiFont::px(500)) << "高度应当被压住，否则量不出这个问题";
        panel.resize(panel.width() + 30, panel.height());
        QApplication::processEvents();
        apply(QString(), kUiFontBaseSize);
        QApplication::processEvents();
        EXPECT_EQ(panel.height(), chosen.height());
        EXPECT_GT(panel.width(), chosen.width());
    }
    ConfigManager::setConfigFilePath(oldPath);
}

// 大字号下拖出来的尺寸按默认字号换算后存盘；换主题不改字号，尺寸一像素都不能动
TEST_F(UiFontTest, ExpandPanelSavesTheSizeForTheDefaultFont)
{
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath(QStringLiteral("t.ini")));
    apply(QString(), kUiFontMaxSize);
    {
        ExpandPanel panel;
        panel.setAttribute(Qt::WA_DontShowOnScreen);
        panel.show();
        QApplication::processEvents();
        const QSize dragged = panel.minimumSize() + QSize(7, 11);
        panel.resize(dragged);
        QApplication::processEvents();
        apply(QString(), kUiFontMaxSize, "mywhitestyle.qss");
        EXPECT_EQ(panel.size(), dragged);

        QElapsedTimer timer;
        timer.start();
        while (!FloatingWindow::loadSize(QStringLiteral("ExpandPanel")) && timer.elapsed() < 3000)
            QApplication::processEvents(QEventLoop::AllEvents, 20);
        const auto saved = FloatingWindow::loadSize(QStringLiteral("ExpandPanel"));
        ASSERT_TRUE(saved);
        apply(QString(), kUiFontBaseSize);
        EXPECT_EQ(panel.size(), *saved);
        EXPECT_LT(saved->width(), dragged.width());
    }
    ConfigManager::setConfigFilePath(oldPath);
}

// 键名写全放不下时只留符号，最后的按键不能被截掉
TEST_F(UiFontTest, ShortcutCaptionsFitAtEverySize)
{
    for (int size : { kUiFontMinSize, kUiFontBaseSize, 15, kUiFontMaxSize }) {
        apply(QString(), size);
        for (const char* combo : { "Ctrl+Shift+Space", "Ctrl+Shift+Alt+Space", "Ctrl+Shift+Alt+Meta+F12" }) {
            for (int width : { 260, 230 }) {   // 主窗口默认宽度、最小宽度下输入框大约这么宽
                ShortcutEdit edit;
                edit.setClearable(true);
                edit.setShortCut(QString(combo));
                edit.resize(UiFont::px(width), UiFont::px(30));
                const ShortcutEdit::CaptionLayout layout = edit.captionLayout();
                ASSERT_GE(layout.captions.size(), 3) << combo;
                EXPECT_EQ(layout.captions.last(), QString(combo).section('+', -1));
                EXPECT_LE(8 + edit.captionsWidth(layout), edit.width() - 8 - 18 - 6) << combo << " at " << size << " in " << width;
            }
        }
    }
    apply(QString(), kUiFontBaseSize);
    // 录制中后面还要画一个加号和省略号，也得算进去
    ShortcutEdit recording;
    recording.setClearable(true);
    recording.show();
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(20, 10), recording.mapToGlobal(QPointF(20, 10)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&recording, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(20, 10), recording.mapToGlobal(QPointF(20, 10)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&recording, &release);
    ASSERT_TRUE(recording.isRecording());
    QKeyEvent shift(QEvent::KeyPress, Qt::Key_Shift, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
    QApplication::sendEvent(&recording, &shift);
    ShortcutEdit::CaptionLayout held = recording.captionLayout();
    ASSERT_EQ(held.captions.size(), 4);
    held.spacing = UiFont::px(14);
    // 宽度恰好够四个键帽、不够后面的加号和省略号：必须再收紧一级
    recording.resize(8 + recording.captionsWidth(held) + 8 + 4, UiFont::px(30));
    const ShortcutEdit::CaptionLayout tight = recording.captionLayout();
    EXPECT_LE(8 + recording.captionsWidth(tight) + 14 + 22, recording.width() - 8);

    // 去掉加号还差一点：再收窄键帽
    ShortcutEdit narrow;
    narrow.setClearable(true);
    narrow.setShortCut(QStringLiteral("Ctrl+Shift+Alt+Meta+F12"));
    narrow.resize(200, 30);
    ShortcutEdit::CaptionLayout wide = narrow.captionLayout();
    ASSERT_FALSE(wide.showPlus);
    wide.spacing = 3;
    wide.padding = 8;
    narrow.resize(8 + narrow.captionsWidth(wide) + 6 + 18 + 8, 30);
    EXPECT_EQ(narrow.captionLayout().padding, 8);
    EXPECT_EQ(narrow.captionLayout().spacing, 3);
    narrow.resize(narrow.width() - 5, 30);
    const ShortcutEdit::CaptionLayout squeezed = narrow.captionLayout();
    EXPECT_LE(8 + narrow.captionsWidth(squeezed), narrow.width() - 8 - 18 - 6);

    // 画出来的和算出来的要一致：键帽后面到清除按钮之间只能有底色
    ShortcutEdit drawn;
    drawn.setClearable(true);
    drawn.setShortCut(QStringLiteral("Ctrl+Shift+Alt+Meta+F12"));
    drawn.resize(narrow.size());
    const ShortcutEdit::CaptionLayout packed = drawn.captionLayout();
    ASSERT_FALSE(packed.showPlus);
    const QImage image = drawn.grab().toImage().convertToFormat(QImage::Format_RGB32);
    const qreal ratio = image.devicePixelRatio();
    const auto pixel = [&](int x) { return image.pixel(qRound(x * ratio), qRound(15 * ratio)); };
    const int end = 8 + drawn.captionsWidth(packed);
    EXPECT_NE(pixel(end - 4), pixel(end + 1)) << "最后一个键帽应当正好画到这里";
    for (int x = end + 1; x < drawn.width() - 8 - 18 - 1; ++x) EXPECT_EQ(pixel(x), pixel(end + 1)) << x;

    ShortcutEdit roomy;
    roomy.setShortCut(QStringLiteral("Ctrl+Space"));
    roomy.resize(400, 30);
    EXPECT_TRUE(roomy.captionLayout().showPlus);
#ifdef Q_OS_MACOS
    EXPECT_EQ(roomy.captionLayout().captions.first(), QStringLiteral("⌘ Cmd"));
#endif
}

// 主题 QSS 给按钮写了 min-height，控件第一次抛光时会盖掉固定高度：
// 重启（先应用字号、后显示）和当场切换（先显示、后应用）必须得到同样的尺寸
TEST_F(UiFontTest, FixedHeightIsTheSameAfterRestartAndLiveChange)
{
    const auto heights = [](int size, bool restart) {
        qApp->setStyleSheet(QString());
        if (!restart) apply(QString(), kUiFontBaseSize);
        QWidget host;
        auto* layout = new QVBoxLayout(&host);
        auto* button = new QPushButton(QStringLiteral("x"));
        auto* edit = new QLineEdit;
        UiFont::fixHeight(button, 30);
        UiFont::fixHeight(edit, 32);
        layout->addWidget(button);
        layout->addWidget(edit);
        if (!restart) {
            host.show();
            QApplication::processEvents();
        }
        apply(QString(), size);
        host.show();
        QApplication::processEvents();
        return QSize(button->height(), edit->height());
    };
    for (int size : { kUiFontBaseSize, kUiFontMaxSize }) {
        const double s = double(size) / kUiFontBaseSize;
        const QSize expected(qRound(30 * s), qRound(32 * s));
        EXPECT_EQ(heights(size, true), expected) << size;
        EXPECT_EQ(heights(size, false), expected) << size;
    }
}

TEST_F(UiFontTest, WheelNeverChangesGuardedControlsAndScrollsThePageInstead)
{
    QWidget host;
    auto* layout = new QVBoxLayout(&host);
    auto* spin = new QSpinBox;
    auto* combo = new QComboBox;
    auto* other = new QPushButton(QStringLiteral("x"));
    combo->addItems({ "a", "b", "c" });
    combo->setCurrentIndex(1);
    spin->setValue(50);
    for (QWidget* w : std::initializer_list<QWidget*>{ spin, combo, other }) layout->addWidget(w);
    new WheelGuard(spin);
    new WheelGuard(combo);
    host.show();
    host.activateWindow();
    other->setFocus();
    QApplication::processEvents();

    const auto wheel = [](QWidget* target) {
        const QPointF pos = target->rect().center();
        QWheelEvent e(pos, target->mapToGlobal(pos), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
        QApplication::sendEvent(target, &e);
        QApplication::processEvents();
        return e.isAccepted();
    };
    // 指针实际落在数字框里的输入框上，事件是从那里冒泡上来的
    wheel(spin->findChild<QLineEdit*>());
    wheel(spin);
    EXPECT_FALSE(wheel(combo));   // 不收下，外层的滚动区域才滚得动
    EXPECT_EQ(spin->value(), 50);
    EXPECT_EQ(combo->currentIndex(), 1);
    // 滚轮也不能把焦点带过来
    EXPECT_FALSE(spin->focusPolicy() & (Qt::WheelFocus & ~Qt::StrongFocus));
    EXPECT_FALSE(combo->focusPolicy() & (Qt::WheelFocus & ~Qt::StrongFocus));

    // 点过、有焦点时也一样：字号一变整个界面都变，不能靠滚轮误触
    spin->setFocus();
    wheel(spin);
    EXPECT_EQ(spin->value(), 50);
}

TEST_F(UiFontTest, ChangedIsSentOnRefresh)
{
    int count = 0;
    QObject context;
    QObject::connect(UiFont::notifier(), &UiFont::Notifier::changed, &context, [&count]() { ++count; });
    UiFont::refresh();
    EXPECT_EQ(count, 1);
}

TEST_F(UiFontTest, DelegateRowsAreUnchangedByDefaultAndFitTextAtMaxSize)
{
    QStyleOptionViewItem option;
    const QModelIndex none;
    DictionaryProfileDelegate profile;
    TermCardDelegate term;
    ModelInfoDelegate model;
    QListView view;
    TranscriptLineDelegate line(&view);

    EXPECT_EQ(profile.sizeHint(option, none).height(), 54);
    EXPECT_EQ(term.sizeHint(option, none).height(), 52);
    EXPECT_EQ(model.sizeHint(option, none).height(), 58);
    EXPECT_EQ(line.sizeHint(option, none).height(), 28);

    UiFont::setCurrent(QString(), kUiFontMaxSize);
    // 行高整体按倍数放大，版面比例和默认字号下一致
    const double s = UiFont::scale();
    EXPECT_EQ(profile.sizeHint(option, none).height(), qRound(54 * s));
    EXPECT_EQ(term.sizeHint(option, none).height(), qRound(44 * s) + 8);
    EXPECT_EQ(model.sizeHint(option, none).height(), qRound(58 * s));
    const QFontMetrics fm = metricsAtCurrentSize();
    const QFontMetrics bold = metricsAtCurrentSize(true);
    // 词典行两行字，上下各 3 像素内边距
    EXPECT_GE(profile.sizeHint(option, none).height(), bold.height() + 2 + fm.height() + 6);
    // 词条卡片双击编辑时放的是输入框：文字加 QSS 内边距、边框与编辑器边距
    EXPECT_GE(term.sizeHint(option, none).height() - 8, fm.height() + 3 * 2 + 2 + 4 * 2);
    // 模型行：名称与语言两行
    EXPECT_GE(model.sizeHint(option, none).height(), bold.height() + fm.height() + 2);
    EXPECT_GE(line.sizeHint(option, none).height(), fm.height() + 2 * 5);
    // 时间戳列要放得下完整时间
    const QRect row(0, 0, 600, 40);
    line.setShowTime(true);
    EXPECT_GE(line.sideRect(row, false, none).left() - 2 * 8, fm.horizontalAdvance(QStringLiteral("00:00:00")));
}

TEST_F(UiFontTest, LiveTranscriptRemeasuresTextWhenTheFontChanges)
{
    apply(QString(), kUiFontBaseSize);
    LiveTranscriptWidget live;
    live.setLanguagePair(QStringLiteral("Chinese, Cantonese and every dialect"), QStringLiteral("English"));
    auto* source = live.findChild<QPushButton*>(QStringLiteral("lang_source"));
    auto* copy = live.findChild<QPushButton*>(QStringLiteral("live_copy_button"));
    ASSERT_TRUE(source && copy);
    EXPECT_EQ(source->width(), 140);
    const int copyBefore = copy->minimumWidth();
    const QString copyText = copy->text();
    const QString sourceText = source->text();

    live.resize(1400, 600);   // 顶栏够宽时按钮按倍数放宽
    apply(QString(), kUiFontMaxSize);
    EXPECT_EQ(source->width(), qRound(140 * UiFont::scale()));
    EXPECT_LE(source->fontMetrics().horizontalAdvance(source->text()), source->width() - 20);
    EXPECT_GT(copy->minimumWidth(), copyBefore);
    EXPECT_EQ(copy->text(), copyText);   // 量宽时临时填的文字要换回来

    // 小字号下按钮不缩小，语言名要按新字号重新省略，能显示得更多
    apply(QString(), kUiFontMinSize);
    EXPECT_EQ(source->width(), 140);
    EXPECT_GT(source->text().size(), sourceText.size());

    // 顶栏放不下时收窄语言按钮，不盖住右侧的复制按钮。逐步缩窄到第一次收窄为止，和字体的实际宽度无关
    apply(QString(), kUiFontMaxSize);
    live.show();
    for (int width = 1400; width > 400 && source->width() >= qRound(140 * UiFont::scale()); width -= 20) {
        live.resize(width, 600);
        QApplication::processEvents();
    }
    EXPECT_LT(source->width(), qRound(140 * UiFont::scale()));
    EXPECT_GE(source->width(), 100);
    EXPECT_LT(source->parentWidget()->geometry().right(), copy->geometry().left());
    live.hide();

    apply(QString(), kUiFontBaseSize);
    EXPECT_EQ(source->text(), sourceText);
    EXPECT_EQ(copy->minimumWidth(), copyBefore);
}

}  // namespace
