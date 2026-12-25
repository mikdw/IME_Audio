#include <gtest/gtest.h>

#include <QAction>
#include <QCheckBox>
#include <QImage>
#include <QListView>
#include <QMenu>
#include <QPushButton>
#include <QStyleOptionViewItem>
#include <QTemporaryDir>
#include <QTime>

#include "app/PendingSwitch.h"
#include "services/AutoModeRules.h"
#include "ui/delegates/TranscriptLineDelegate.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/pages/LiveTranscriptWidget.h"

// 自动识别语言模式的界面：语言菜单、胶囊按钮、每行的语言标签，以及主窗口用的几个判断

namespace {

struct Page {
    LiveTranscriptWidget live;
    QStringList sources, pairs;

    Page()
    {
        QObject::connect(&live, &LiveTranscriptWidget::sourceLanguageChosen, &live,
                         [this](const QString& key) { sources << key; });
        QObject::connect(&live, &LiveTranscriptWidget::autoLanguageChosen, &live,
                         [this](const QString& pair) { pairs << pair; });
        live.resize(900, 500);
        live.setSourceChoices({ { "中文", "Chinese" }, { "英语", "English" } }, "Chinese");
        live.setTranslationEnabled(true);
        live.setLanguagePair("中文", "英语");
    }
    QPushButton* button(const char* name) { return live.findChild<QPushButton*>(name); }
    static QAction* byData(const QMenu& menu, const QString& data)
    {
        for (QAction* a : menu.actions())
            if (a->data().toString() == data) return a;
        return nullptr;
    }
    static QStringList checked(const QMenu& menu)
    {
        QStringList out;
        for (QAction* a : menu.actions())
            if (a->isChecked()) out << a->data().toString();
        return out;
    }
};

AppConfig usableConfig()
{
    AppConfig c;
    c.backend = AsrBackendKind::Sherpa;
    c.polish.engine = AiEngine::Ollama;
    return c;
}

}

TEST(AutoLanguageMenu, ThreePairsSitAboveTheLanguagesInOneExclusiveGroup)
{
    Page p;
    QMenu menu;
    p.live.fillSourceMenu(menu);
    const QList<QAction*> actions = menu.actions();
    ASSERT_EQ(actions.size(), 7);   // 小标题、三个组合、分隔线、两种语言
    EXPECT_FALSE(actions[0]->isEnabled());
    EXPECT_EQ(actions[1]->data().toString(), "en");
    EXPECT_EQ(actions[2]->data().toString(), "tl");
    EXPECT_EQ(actions[3]->data().toString(), "hi");
    EXPECT_TRUE(actions[1]->text().contains("English"));
    EXPECT_TRUE(actions[2]->text().contains("Filipino"));
    EXPECT_TRUE(actions[3]->text().contains("Hindi"));
    EXPECT_TRUE(actions[4]->isSeparator());
    EXPECT_EQ(Page::checked(menu), QStringList{ "Chinese" });

    Page::byData(menu, "tl")->trigger();
    EXPECT_EQ(Page::checked(menu), QStringList{ "tl" });
    EXPECT_EQ(p.pairs, QStringList{ "tl" });
    EXPECT_TRUE(p.sources.isEmpty());
}

TEST(AutoLanguageMenu, CurrentPairIsTheOnlyCheckedItemAndALanguageCanStillBeChosen)
{
    Page p;
    p.live.setAutoLanguage("hi");
    QMenu menu;
    p.live.fillSourceMenu(menu);
    EXPECT_EQ(Page::checked(menu), QStringList{ "hi" });
    // 选原来的那种语言也要发出来，主窗口靠它退出自动模式
    Page::byData(menu, "Chinese")->trigger();
    EXPECT_EQ(p.sources, QStringList{ "Chinese" });
}

TEST(AutoLanguagePill, ShowsThePairAndDirectionThenRestoresTheManualChoice)
{
    Page p;
    const QString source = p.button("lang_source")->text();
    const QString target = p.button("lang_target")->text();
    const QString tip = p.button("lang_source")->toolTip();
    auto* autoListen = p.live.autoListenCheckBox();
    autoListen->setChecked(false);

    p.live.setAutoLanguage("tl");
    EXPECT_TRUE(p.button("lang_source")->text().startsWith("ZH + Filipino")) << p.button("lang_source")->text().toStdString();
    EXPECT_TRUE(p.button("lang_target")->text().contains("ZH"));
    EXPECT_FALSE(p.button("lang_target")->isEnabled());
    EXPECT_FALSE(p.button("lang_swap")->isEnabled());
    EXPECT_NE(p.button("lang_source")->toolTip(), tip);
    EXPECT_FALSE(autoListen->isEnabled());

    // 翻译开关在自动模式下变化、录音开始结束，都不能让这两个按钮又能点
    p.live.setTranslationEnabled(false);
    p.live.setTranslationEnabled(true);
    p.live.setRecording(true);
    p.live.setRecording(false);
    EXPECT_FALSE(p.button("lang_target")->isEnabled());
    EXPECT_FALSE(p.button("lang_swap")->isEnabled());
    EXPECT_FALSE(autoListen->isEnabled());

    p.live.setAutoLanguage({});
    EXPECT_EQ(p.button("lang_source")->text(), source);
    EXPECT_EQ(p.button("lang_target")->text(), target);
    EXPECT_EQ(p.button("lang_source")->toolTip(), tip);
    EXPECT_TRUE(p.button("lang_target")->isEnabled());
    EXPECT_TRUE(p.button("lang_swap")->isEnabled());
    EXPECT_TRUE(autoListen->isEnabled());
    EXPECT_FALSE(autoListen->isChecked());
}

TEST(AutoLanguagePill, EachPairHasItsOwnName)
{
    Page p;
    p.live.setAutoLanguage("en");
    EXPECT_TRUE(p.button("lang_source")->text().startsWith("ZH + English"));
    p.live.setAutoLanguage("hi");
    EXPECT_TRUE(p.button("lang_source")->text().startsWith("ZH + Hindi"));
}

TEST(AutoLanguagePill, ShowsDownloadProgressUntilTheModelsAreReady)
{
    Page p;
    p.live.setAutoLanguage("tl");
    const QString pair = p.button("lang_source")->text();
    for (const int percent : { 0, 45, 100 }) {
        p.live.setAutoDownloadProgress(percent);
        const QString text = p.button("lang_source")->text();
        EXPECT_TRUE(text.contains(QString("%1%").arg(percent))) << text.toStdString();
        EXPECT_FALSE(text.contains(QChar(0x2026))) << text.toStdString();   // 按钮放得下，没被省略
    }
    p.live.setAutoDownloadProgress(-1);
    EXPECT_EQ(p.button("lang_source")->text(), pair);
}

TEST(AutoLanguagePill, LeavingWithTranslationOffKeepsTheTargetDisabled)
{
    Page p;
    p.live.setTranslationEnabled(false);
    p.live.setAutoLanguage("en");
    p.live.setAutoLanguage({});
    EXPECT_FALSE(p.button("lang_target")->isEnabled());
    EXPECT_FALSE(p.button("lang_swap")->isEnabled());
}

TEST(LanguageTag, PendingAndCompletedRowsKeepTheLanguage)
{
    Page p;
    p.live.setMode(LiveTranscriptWidget::Mode::ListenOnly);
    p.live.appendPending(1, "kumusta", "tl");
    p.live.completePending(1, "kumusta", "你好", "tl");
    // 原文那一行没了（稿子清空过）时补一行，语言不能丢
    p.live.completePending(2, "hello", "你好", "en");
    TranscriptLineModel* m = p.live.activeModel();
    ASSERT_EQ(m->rowCount(), 2);
    EXPECT_EQ(m->index(0).data(TranscriptLineModel::LanguageRole).toString(), "tl");
    EXPECT_EQ(m->index(1).data(TranscriptLineModel::LanguageRole).toString(), "en");
}

TEST(LanguageTag, SavedWithTheTimeAndReadBack)
{
    TranscriptLineModel m;
    m.add("kumusta [zh]", QTime(10, 1, 2), "你好", {}, "tl");
    m.add("plain", QTime(10, 1, 3));
    EXPECT_EQ(m.serialize(), "[10:01:02 tl] kumusta [zh]\n>> 你好\n[10:01:03] plain");
    EXPECT_EQ(m.allText(true), "[10:01:02 tl] kumusta [zh]\n[10:01:03] plain");
    EXPECT_EQ(m.allText(false), "kumusta [zh]\nplain");
    // 标签说的是原文，译文不带
    EXPECT_EQ(m.allTranslationText(true), "[10:01:02] 你好");

    TranscriptLineModel back;
    back.restore(m.serialize());
    ASSERT_EQ(back.rowCount(), 2);
    EXPECT_EQ(back.index(0).data(TranscriptLineModel::LanguageRole).toString(), "tl");
    EXPECT_EQ(back.textAt(0), "kumusta [zh]");
    EXPECT_EQ(back.translationAt(0), "你好");
    EXPECT_TRUE(back.index(1).data(TranscriptLineModel::LanguageRole).toString().isEmpty());
    EXPECT_EQ(back.serialize(), m.serialize());
}

TEST(LanguageTag, EveryLanguageSurvivesSavingAndLoading)
{
    for (const char* code : { "zh", "en", "tl", "hi" }) {
        TranscriptLineModel m, back;
        m.add("text", QTime(10, 1, 2), {}, {}, code);
        back.restore(m.serialize());
        ASSERT_EQ(back.rowCount(), 1) << code;
        EXPECT_EQ(back.index(0).data(TranscriptLineModel::LanguageRole).toString(), code);
        EXPECT_EQ(back.textAt(0), "text") << code;
    }
}

TEST(LanguageTag, OldTranscriptsWithBracketsAreNotMistakenForATag)
{
    TranscriptLineModel m;
    m.restore("[10:00:00] [zh] 原文里的方括号\n[10:00:01 xx] 不认识的标记\n[zh] 没有时间\n[10:00:02] hi] 半个");
    ASSERT_EQ(m.rowCount(), 4);
    EXPECT_EQ(m.textAt(0), "[zh] 原文里的方括号");
    EXPECT_EQ(m.textAt(1), "[10:00:01 xx] 不认识的标记");
    EXPECT_EQ(m.textAt(2), "[zh] 没有时间");
    EXPECT_EQ(m.textAt(3), "hi] 半个");
    for (int i = 0; i < m.rowCount(); ++i)
        EXPECT_TRUE(m.index(i).data(TranscriptLineModel::LanguageRole).toString().isEmpty()) << i;
}

TEST(LanguageTag, TheTagNarrowsTheOriginalAndCountsInTheRowHeight)
{
    for (const bool compact : { false, true }) {
        for (const bool stacked : { false, true }) {
            if (compact && !stacked) continue;
            TranscriptLineModel m;
            m.add("x", QTime(1, 0, 0), "y");
            m.add("x", QTime(1, 0, 1), "y", {}, "tl");
            QListView view;
            view.resize(360, 600);
            view.setModel(&m);
            TranscriptLineDelegate d(&view);
            d.setStacked(stacked);
            if (compact) d.setCompact(view.palette());
            const QRect row(0, 0, view.viewport()->width(), 400);
            const QRect plain = d.sideRect(row, false, m.index(0));
            const QRect tagged = d.sideRect(row, false, m.index(1));
            EXPECT_GT(tagged.left(), plain.left()) << compact << stacked;
            EXPECT_EQ(tagged.right(), plain.right()) << compact << stacked;

            // 让出标签的位置后，总有某个长度的文字要多折一行，行高得跟着长
            int taller = 0;
            for (int n = 1; n <= 120; ++n) {
                m.setText(0, QString(n, QChar(0x5B57)));
                m.setText(1, QString(n, QChar(0x5B57)));
                const int without = d.sizeHint({}, m.index(0)).height();
                const int with = d.sizeHint({}, m.index(1)).height();
                ASSERT_GE(with, without) << n;
                if (with > without) ++taller;
            }
            EXPECT_GT(taller, 0) << compact << stacked;
        }
    }
}

TEST(LanguageTag, TheTagIsPaintedAndDiffersByLanguage)
{
    TranscriptLineModel m;
    m.add("hello world", QTime(1, 0, 0), "你好");
    m.add("hello world", QTime(1, 0, 0), "你好", {}, "en");
    m.add("hello world", QTime(1, 0, 0), "你好", {}, "tl");
    m.add("hello world", QTime(1, 0, 0), "你好", {}, "hi");
    m.add("hello world", QTime(1, 0, 0), "你好", {}, "zh");
    QListView view;
    view.resize(400, 200);
    view.setModel(&m);
    TranscriptLineDelegate d(&view);
    d.setStacked(true);
    const auto render = [&](int row) {
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, view.viewport()->width(), d.sizeHint({}, m.index(row)).height());
        opt.palette = view.palette();
        QImage image(opt.rect.size(), QImage::Format_ARGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setFont(view.font());
        d.paint(&painter, opt, m.index(row));
        return image;
    };
    EXPECT_EQ(d.sideRect(QRect(0, 0, 400, 60), false, m.index(0)).left(), 24);   // 选行栏右边，没有让位
    // 只看原文左边让出来的那一条：没有语言时是空的，有语言时画着标签，各语言不同
    const int from = 24, width = d.sideRect(QRect(0, 0, 400, 60), false, m.index(1)).left() - from;
    ASSERT_GT(width, 0);
    const auto tag = [&](int row) { const QImage i = render(row); return i.copy(from, 0, width, i.height()); };
    QImage blank = tag(1);
    blank.fill(Qt::white);
    QList<QImage> seen;
    for (int row = 1; row <= 4; ++row) {
        const QImage image = tag(row);
        EXPECT_NE(image, blank) << row;
        for (const QImage& other : std::as_const(seen)) EXPECT_NE(image, other) << row;
        seen << image;
    }
}

TEST(AutoModeRules, BlocksWhatWouldLeaveSentencesUntranslated)
{
    AppConfig c = usableConfig();
    EXPECT_TRUE(AutoModeRules::blocker(c, true).isEmpty());
    EXPECT_FALSE(AutoModeRules::blocker(c, false).isEmpty());
    c.polish.engine = AiEngine::Local;
    EXPECT_FALSE(AutoModeRules::blocker(c, true).isEmpty());
    c.polish.engine = AiEngine::Gemini;   // 没填 Key
    EXPECT_FALSE(AutoModeRules::blocker(c, true).isEmpty());
    c = usableConfig();
    c.backend = AsrBackendKind::Groq;
    EXPECT_FALSE(AutoModeRules::blocker(c, true).isEmpty());
}

TEST(AutoModeRules, ModelsCaptionAndRecordingDeviceFollowThePairOnlyWhileActive)
{
    AppConfig c = usableConfig();
    c.sherpa.languageModel = "English";
    EXPECT_EQ(AutoModeRules::recognitionRepos(c, "manual/model"), QStringList{ "manual/model" });
    EXPECT_EQ(AutoModeRules::captionLanguage(c), "English");
    EXPECT_EQ(AutoModeRules::recordingOverride(c, {}, "BlackHole"), "");

    c.sherpa.autoLanguage = "tl";
    EXPECT_EQ(AutoModeRules::recognitionRepos(c, "manual/model").size(), 2);
    EXPECT_FALSE(AutoModeRules::recognitionRepos(c, "manual/model").contains("manual/model"));
    EXPECT_EQ(AutoModeRules::captionLanguage(c), "");
    EXPECT_EQ(AutoModeRules::recordingOverride(c, {}, "BlackHole"), "BlackHole");
    EXPECT_EQ(AutoModeRules::recordingOverride(c, "Mic", "BlackHole"), "Mic");
    EXPECT_EQ(AutoModeRules::recordingOverride(c, {}, {}), "");

    c.sherpa.autoLanguage = "hi";
    EXPECT_EQ(AutoModeRules::captionLanguage(c), "");

    c.sherpa.autoLanguage = "en";
    EXPECT_EQ(AutoModeRules::recognitionRepos(c, "manual/model").size(), 1);
    EXPECT_EQ(AutoModeRules::captionLanguage(c), "Chinese");
    // 手动选的语言一直没被改
    EXPECT_EQ(c.sherpa.languageModel, "English");
}

TEST(AutoModeRules, DownloadPercentIsWeightedBySize)
{
    EXPECT_EQ(AutoModeRules::downloadPercent({}), -1);
    EXPECT_EQ(AutoModeRules::downloadPercent({ { 300, 0 } }), 0);
    EXPECT_EQ(AutoModeRules::downloadPercent({ { 300, 50 }, { 100, 100 } }), 62);
}

TEST(PendingSwitch, ResumesOnlyWhatWasStillRecording)
{
    // 录音中切换：做完接着录
    PendingSwitch s;
    s.request([] {}, false, true);
    EXPECT_TRUE(s.pending());
    PendingSwitch::Todo todo = s.take();
    EXPECT_TRUE(todo.resume);
    EXPECT_FALSE(todo.interrupted);
    EXPECT_FALSE(s.pending());

    // 用户已经按了停止，还在等最后几句：之后换什么、换几次都不能又录起来，也不用提示
    s.request([] {}, true, true);
    s.request([] {}, true, true);
    todo = s.take();
    EXPECT_FALSE(todo.resume);
    EXPECT_FALSE(todo.interrupted);

    // 退出自动模式：停下来并告诉用户，不自动改录别的设备
    s.request([] {}, false, false);
    todo = s.take();
    EXPECT_FALSE(todo.resume);
    EXPECT_TRUE(todo.interrupted);

    // 等待期间改了主意：按最后一次做，录音原本在进行这一点不丢
    QString done;
    s.request([&] { done = "first"; }, false, false);
    s.request([&] { done = "second"; }, true, true);
    todo = s.take();
    todo.apply();
    EXPECT_EQ(done, "second");
    EXPECT_TRUE(todo.resume);
}

// 先换语言，等最后几句时又按停止：切换照做，但不能又录起来
TEST(PendingSwitch, StoppingWhileWaitingCancelsTheResume)
{
    PendingSwitch s;
    s.request([] {}, false, true);
    s.userStopped();
    s.request([] {}, true, true);   // 之后再换一次也一样
    PendingSwitch::Todo todo = s.take();
    EXPECT_TRUE(static_cast<bool>(todo.apply));
    EXPECT_FALSE(todo.resume);
    EXPECT_FALSE(todo.interrupted);

    // 平常的停止不影响下一次
    s.userStopped();
    s.request([] {}, false, true);
    EXPECT_TRUE(s.take().resume);
}
