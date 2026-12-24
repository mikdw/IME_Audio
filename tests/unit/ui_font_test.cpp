#include <gtest/gtest.h>
#include <QApplication>
#include <QFile>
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

namespace {

const char* const kThemes[] = { "myblackstyle.qss", "mygraystyle.qss", "mywhitestyle.qss" };
// Windows / Linux 上这两个平台参数的取值；写死在这里，好在任一平台上验证它们的行为
constexpr int kWindowsBase = 9;

QString readTheme(const char* name)
{
    QFile file(QStringLiteral(IME_AUDIO_RESOURCES_DIR "/style/") + QLatin1String(name));
    EXPECT_TRUE(file.open(QFile::ReadOnly)) << name;
    return QString::fromUtf8(file.readAll());
}

// 测试会改全局的字号、应用字体和样式表，结束时必须原样还回去，否则影响同一进程里的其它测试
class UiFontTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        oldStyleSheet = qApp->styleSheet();
        oldFont = QApplication::font();
        UiFont::setCurrent(QString(), kUiFontBaseSize);
    }
    void TearDown() override
    {
        UiFont::setCurrent(QString(), kUiFontBaseSize);
        qApp->setStyleSheet(oldStyleSheet);
        UiFont::refresh();
        QApplication::setFont(oldFont);
    }
    // 和 MainWin 的应用顺序一致：先样式表，再 refresh
    static void apply(const QString& family, int size, const char* theme = "myblackstyle.qss")
    {
        UiFont::setCurrent(family, size);
        qApp->setStyleSheet(UiFont::styleSheet(readTheme(theme)));
        UiFont::refresh();
    }
    QString oldStyleSheet;
    QFont oldFont;
};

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

// 版面按"默认字号 = 12 像素文字"设计；直接用像素字号量，结果与测试平台的 DPI 无关
QFontMetrics metricsAtCurrentSize(bool bold = false)
{
    QFont font = QApplication::font();
    font.setPixelSize(qRound(12 * UiFont::scale()));
    font.setBold(bold);
    return QFontMetrics(font);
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
    const QSize chosen = QSize(500, 340) + shadow;
    panel.resize(chosen);
    QApplication::processEvents();

    apply(QString(), kUiFontMaxSize);
    QApplication::processEvents();
    const double s = UiFont::scale();
    EXPECT_EQ(panel.size(), QSize(qRound(500 * s), qRound(340 * s)) + shadow);
    apply(QString(), kUiFontBaseSize);
    QApplication::processEvents();
    EXPECT_EQ(panel.size(), chosen);
}

// 键名写全放不下时只留符号，最后的按键不能被截掉
TEST_F(UiFontTest, ShortcutCaptionsFitAtEverySize)
{
    for (int size : { kUiFontMinSize, kUiFontBaseSize, 15, kUiFontMaxSize }) {
        apply(QString(), size);
        for (const char* combo : { "Ctrl+Shift+Space", "Ctrl+Shift+Alt+Space", "Ctrl+Shift+Alt+Meta+F12" }) {
            ShortcutEdit edit;
            edit.setClearable(true);
            edit.setShortCut(QString(combo));
            edit.resize(UiFont::px(260), UiFont::px(30));
            const QStringList caps = edit.visibleCaptions();
            ASSERT_GE(caps.size(), 3) << combo;
#ifdef Q_OS_MACOS
            // 其它平台的修饰键没有单字符写法，四个修饰键时仍可能放不下
            EXPECT_LE(8 + edit.captionsWidth(caps), edit.width() - 8 - 18 - 6) << combo << " at " << size;
#endif
            EXPECT_EQ(caps.last(), QString(combo).section('+', -1));
        }
    }
    apply(QString(), kUiFontBaseSize);
    ShortcutEdit roomy;
    roomy.setShortCut(QStringLiteral("Ctrl+Space"));
    roomy.resize(400, 30);
#ifdef Q_OS_MACOS
    EXPECT_EQ(roomy.visibleCaptions().first(), QStringLiteral("⌘ Cmd"));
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

TEST_F(UiFontTest, WheelChangesGuardedControlsOnlyWhenFocused)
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
    };
    // 指针实际落在数字框里的输入框上，事件是从那里冒泡上来的
    wheel(spin->findChild<QLineEdit*>());
    wheel(spin);
    wheel(combo);
    EXPECT_EQ(spin->value(), 50);
    EXPECT_EQ(combo->currentIndex(), 1);

    spin->setFocus();
    if (!spin->hasFocus()) GTEST_SKIP() << "this platform does not give focus to test windows";
    wheel(spin);
    EXPECT_NE(spin->value(), 50);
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
