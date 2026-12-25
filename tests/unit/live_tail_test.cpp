#include <gtest/gtest.h>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QListView>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <functional>

#include "config/ConfigManager.h"
#include "services/WorkflowManager.h"
#include "services/interfaces/workflow_interfaces.h"
#include "ui/controls/SettingsBinder.h"
#include "ui/controls/UiFont.h"
#include "ui/models/LiveCaptionModel.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/pages/LiveTranscriptWidget.h"

// 实时转录页的“正在说的话”、仅收听下的听写结果，以及挪到页面上的“自动监听”开关

namespace {

class Recorder : public IRecorder {
public:
    bool startListening() override { return true; }
    void stopListening() override {}
    bool isListening() const override { return false; }
    bool isPaused() const override { return false; }
    void pause() override {}
    void resume() override {}
    void updateConfig() override {}
    void cut() { emit utteranceReady(QByteArray(3200, 0), 16000); }
};

class Transcription : public ITranscription {
public:
    void transcribe(const QByteArray&, int, int, int) override { ++next; }
    std::optional<quint64> nextSequence() const override { return next; }
    void pending(quint64 seq, const QString& text) { emit transcriptionPending(seq, text, {}); }
    void translated(quint64 seq, const QString& source, const QString& result) { emit transcriptionTranslated(seq, source, result, {}); }
    void finished(const QString& text) { emit transcriptionFinished(true, text, text, {}); }
    quint64 next = 0;
};

class Sherpa : public ISherpaModel {
public:
    bool reloadModel(const AppConfig&) override { return false; }
    void loadModelAsync(const AppConfig&, bool) override {}
    bool isModelLoaded() const override { return true; }
    void pauseIdleTimer() override {}
    void resumeIdleTimer() override {}
};

// 接线与 LiveCaptionPipeline、MainWin 一致
struct Channel {
    AppConfig config;
    Recorder recorder;
    Transcription transcription;
    Sherpa sherpa;
    WorkflowManager workflow{ config };
    LiveCaptionModel caption;

    Channel()
    {
        config.continuousMode = true;
        workflow.initialize(&recorder, &transcription, &sherpa);
        workflow.setInjectEnabled(false);
        QObject::connect(&workflow, &WorkflowManager::utteranceAccepted, &caption,
                         [this](quint64 id, bool) { caption.onUtteranceReady(id); });
        QObject::connect(&workflow, &WorkflowManager::utteranceFinished, &caption,
                         [this](const QString& text, quint64 id) { caption.onTranscribed(id, text); });
        QObject::connect(&workflow, &WorkflowManager::utteranceSettled, &caption, &LiveCaptionModel::markRow);
        QObject::connect(&workflow, &WorkflowManager::stateChanged, &caption, [this](WorkflowState state) {
            if (state == WorkflowState::Idle) caption.dropLiveText();
        });
    }
    void speak(const QString& text)
    {
        caption.setSpeaking(true);
        caption.setPartial(caption.epoch(), text);
    }
    void wire(LiveTranscriptWidget& page)
    {
        QObject::connect(&workflow, &WorkflowManager::utterancePending, &page, &LiveTranscriptWidget::appendPending);
        QObject::connect(&workflow, &WorkflowManager::utteranceTranslated, &page, &LiveTranscriptWidget::completePending);
        QObject::connect(&workflow, &WorkflowManager::transcriptionResultReady, &page,
                         [&page](const QString& text) { page.appendUtterance(text); });
    }
};

QLabel* tail(LiveTranscriptWidget& page, const char* name = "live_tail") { return page.findChild<QLabel*>(name); }
TranscriptLineModel* rows(LiveTranscriptWidget& page, const char* list = "live_transcript_list")
{
    return static_cast<TranscriptLineModel*>(page.findChild<QListView*>(list)->model());
}

QListView* view(LiveTranscriptWidget& page, const char* name = "live_transcript_list")
{
    return page.findChild<QListView*>(name);
}

void settle()
{
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QCoreApplication::processEvents();
}

// 显示出来并灌到出滚动条；序号从 100 起，不和用例里的撞
void fill(LiveTranscriptWidget& page, LiveTranscriptWidget::Mode mode)
{
    page.setMode(mode);
    page.resize(700, 400);
    page.show();
    settle();
    for (int i = 0; i < 40; ++i) {
        page.appendListenResult(QString("their line %1").arg(i));
        page.appendUtterance(QString("my line %1").arg(i));
    }
    settle();
}

bool atEnd(QListView* list)
{
    settle();
    return list->verticalScrollBar()->value() == list->verticalScrollBar()->maximum();
}

void toEnd(QListView* list)
{
    list->scrollToBottom();
    settle();
    ASSERT_GT(list->verticalScrollBar()->maximum(), 100);
}

void readUp(QListView* list)
{
    toEnd(list);
    list->verticalScrollBar()->setValue(0);
}

int value(QListView* list)
{
    settle();
    return list->verticalScrollBar()->value();
}

const QString kLong = QStringLiteral("a long translation that wraps ").repeated(12);

// 在某一行的原文上双击，返回弹出的编辑框
QPlainTextEdit* editRow(LiveTranscriptWidget& page, int row)
{
    QListView* list = view(page);
    const QRect r = list->visualRect(list->model()->index(row, 0));
    for (int x = r.left() + 40; x < r.right(); x += 10) {
        const QPointF pos(x, r.top() + 12);
        QMouseEvent click(QEvent::MouseButtonDblClick, pos, list->viewport()->mapToGlobal(pos),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(list->viewport(), &click);
        if (auto* editor = list->viewport()->findChild<QPlainTextEdit*>()) return editor;
    }
    return nullptr;
}

void press(QWidget* target, int key)
{
    QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
    QCoreApplication::sendEvent(target, &event);
}

// 编辑框罩在这一行上
bool covers(QPlainTextEdit* editor, LiveTranscriptWidget& page, int row)
{
    settle();
    QListView* list = view(page);
    const QRect r = list->visualRect(list->model()->index(row, 0));
    return qAbs(editor->geometry().top() - r.top()) < 20 && list->viewport()->rect().intersects(r);
}

} // namespace

TEST(LiveListFollow, NewAndLateRowsFollowOnlyWhenTheListWasAtTheEnd)
{
    using Mode = LiveTranscriptWidget::Mode;
    for (const Mode mode : { Mode::ListenOnly, Mode::Dual }) {
        LiveTranscriptWidget page;
        fill(page, mode);
        QListView* theirs = view(page);
        QListView* mine = mode == Mode::Dual ? view(page, "live_listen_list") : theirs;
        SCOPED_TRACE(int(mode));
        quint64 seq = 0;
        const auto steps = [&](const auto& check) {
            page.appendListenPending(seq, "their pending");
            check(theirs);
            page.completeListenPending(seq, "their pending", kLong);
            check(theirs);
            page.completeListenPending(seq + 1, "their lost", "their lost translated");
            check(theirs);
            page.appendListenResult(QString("their result %1").arg(seq));
            check(theirs);
            page.appendPending(seq, "my pending");
            check(mine);
            page.completePending(seq, "my pending", kLong);
            check(mine);
            page.completePending(seq + 1, "my lost", "my lost translated");
            check(mine);
            page.appendUtterance("my utterance");
            check(mine);
            seq += 10;
        };
        toEnd(theirs);
        toEnd(mine);
        steps([](QListView* list) { EXPECT_TRUE(atEnd(list)) << list->model()->rowCount(); });
        readUp(mine);
        readUp(theirs);
        steps([](QListView* list) { EXPECT_EQ(value(list), 0) << list->model()->rowCount(); });
    }
}

// 停在末尾时，内容高度因为别的原因变了也算还在末尾：之后的新句子照样看得见
TEST(LiveListFollow, StaysAtTheEndWhenTheWindowTheFontOrTheLayoutChanges)
{
    using Mode = LiveTranscriptWidget::Mode;
    for (const Mode mode : { Mode::ListenOnly, Mode::Dual }) {
        LiveTranscriptWidget page;
        fill(page, mode);
        for (int i = 0; i < 10; ++i) {
            page.appendUtterance(kLong, kLong);
            page.completeListenPending(100 + i, kLong, kLong + "!");
        }
        const QList<QListView*> lists = mode == Mode::Dual ? QList<QListView*>{ view(page), view(page, "live_listen_list") }
                                                           : QList<QListView*>{ view(page) };
        for (QListView* list : lists) toEnd(list);
        auto* layout = page.findChild<QComboBox*>("live_layout_combo");
        ASSERT_TRUE(layout);
        const std::vector<std::pair<const char*, std::function<void()>>> changes = {
            { "lower", [&]() { page.resize(700, 300); } },
            { "narrower", [&]() { page.resize(560, 300); } },
            { "wider", [&]() { page.resize(900, 300); } },
            { "layout", [&]() { layout->setCurrentIndex(1 - layout->currentIndex()); } },
            { "layout back", [&]() { layout->setCurrentIndex(1 - layout->currentIndex()); } },
            { "font", [&]() { for (QListView* list : lists) { QFont f = list->font(); f.setPixelSize(24); list->setFont(f); } } },
            { "font back", [&]() { for (QListView* list : lists) { QFont f = list->font(); f.setPixelSize(12); list->setFont(f); } } },
        };
        for (const auto& [name, change] : changes) {
            SCOPED_TRACE(name);
            change();
            for (QListView* list : lists) EXPECT_TRUE(atEnd(list));
            page.appendUtterance("mine");
            page.appendListenResult("theirs");
            for (QListView* list : lists) EXPECT_TRUE(atEnd(list)) << "下一句";
        }
    }
}

// 切到别的标签页期间来的句子和译文，回来时按同样的规则处理
TEST(LiveListFollow, WhatArrivesWhileThePageIsHiddenFollowsTheSameRule)
{
    for (const bool reading : { false, true }) {
        SCOPED_TRACE(reading);
        LiveTranscriptWidget page;
        fill(page, LiveTranscriptWidget::Mode::ListenOnly);
        page.appendPending(0, "waiting for its translation");
        for (int i = 0; i < 40; ++i) page.appendListenResult(QString("later line %1").arg(i));
        QListView* list = view(page);
        toEnd(list);
        const QModelIndex row = list->model()->index(list->model()->rowCount() - 20, 0);
        if (reading) list->scrollTo(row, QAbstractItemView::PositionAtTop);
        settle();
        const int top = list->visualRect(row).top();
        page.hide();
        page.completePending(0, "waiting for its translation", kLong);
        page.appendListenResult("arrived while hidden");
        page.show();
        settle();
        if (reading) EXPECT_EQ(list->visualRect(row).top(), top);
        else EXPECT_TRUE(atEnd(list));
    }
}

TEST(LiveListFollow, SwitchingTheLayoutResizesTheRows)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    page.appendUtterance("original", "translation");
    QListView* list = view(page);
    auto* layout = page.findChild<QComboBox*>("live_layout_combo");
    const QModelIndex row = list->model()->index(list->model()->rowCount() - 1, 0);
    const auto height = [&](const char* mode) {
        layout->setCurrentIndex(layout->findData(mode));
        settle();
        return list->visualRect(row).height();
    };
    EXPECT_GT(height("stacked"), height("side"));
    EXPECT_GT(height("stacked"), height("side"));
}

TEST(LiveListFollow, NothingMovesTheRowBeingRead)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    page.appendPending(0, "waiting for its translation");
    const int pending = rows(page)->rowCount() - 1;
    for (int i = 0; i < 40; ++i) page.appendListenResult(QString("later line %1").arg(i));
    QListView* list = view(page);
    const QModelIndex reading = list->model()->index(pending + 12, 0);
    toEnd(list);
    list->scrollTo(reading, QAbstractItemView::PositionAtTop);
    list->verticalScrollBar()->setValue(list->verticalScrollBar()->value() + 5);   // 顶上那一行露出一部分
    settle();
    const int top = list->visualRect(reading).top();
    ASSERT_EQ(top, -5);

    page.completePending(0, "waiting for its translation", kLong);
    settle();
    EXPECT_EQ(list->visualRect(reading).top(), top) << "上面那句的译文";
    page.resize(700, 300);
    settle();
    EXPECT_EQ(list->visualRect(reading).top(), top) << "窗口变矮";
    page.setRecording(true);
    settle();
    EXPECT_EQ(list->visualRect(reading).top(), top) << "正在说的话占了两行";
    page.appendListenResult("new");
    settle();
    EXPECT_EQ(list->visualRect(reading).top(), top) << "新句子";
}

TEST(LiveListFollow, TranslationAfterAModeChangeStillFollowsTheRowsOwnList)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    page.appendPending(0, "my pending");   // 进左栏
    page.setMode(LiveTranscriptWidget::Mode::Dual);
    QListView* theirs = view(page);
    toEnd(theirs);
    page.completePending(0, "my pending", kLong);
    EXPECT_EQ(rows(page)->translationAt(rows(page)->rowCount() - 1), kLong.trimmed());
    EXPECT_TRUE(atEnd(theirs));
}

TEST(LiveListFollow, TheLiveAreaGrowingOrShrinkingKeepsTheEndOnlyIfItWasThere)
{
    using Mode = LiveTranscriptWidget::Mode;
    for (const Mode mode : { Mode::ListenOnly, Mode::Dual }) {
        LiveTranscriptWidget page;
        fill(page, mode);
        QListView* theirs = view(page);
        QListView* mine = view(page, mode == Mode::Dual ? "live_listen_list" : "live_transcript_list");
        SCOPED_TRACE(int(mode));
        toEnd(theirs);
        toEnd(mine);
        page.setRecording(true);
        EXPECT_TRUE(atEnd(theirs));
        EXPECT_TRUE(atEnd(mine));
        page.setRecording(false);
        EXPECT_TRUE(atEnd(theirs));
        EXPECT_TRUE(atEnd(mine));
        readUp(mine);
        readUp(theirs);
        page.setRecording(true);
        EXPECT_EQ(value(theirs), 0);
        EXPECT_EQ(value(mine), 0);
        page.setRecording(false);
        EXPECT_EQ(value(theirs), 0);
        EXPECT_EQ(value(mine), 0);
    }
}

TEST(LiveTail, PaintsTheLastTwoLinesAndFollowsTheFont)
{
    LiveTranscriptWidget page;
    page.resize(700, 400);
    page.show();
    page.setRecording(true);
    settle();
    QLabel* live = tail(page);
    const auto paint = [live](const QStringList& lines) {
        live->setText(lines.join(QChar::LineSeparator));
        return live->grab().toImage();
    };
    const QImage last = paint({ "three three", "four" });
    EXPECT_EQ(paint({ "one", "two two", "three three", "four" }), last);
    EXPECT_NE(paint({ "one", "two two" }), last);

    for (const int pixels : { 30, 12 }) {
        QFont font = live->font();
        font.setPixelSize(pixels);
        live->setFont(font);
        settle();
        EXPECT_EQ(live->height(), 2 * live->fontMetrics().lineSpacing() + 12) << pixels;
    }
}

TEST(LiveTail, ModeChangeRedistributesTheTextAtOnceAndTheirsComesFirst)
{
    Channel mic, other;
    LiveTranscriptWidget page;
    page.setCaptionModels(&mic.caption, &other.caption);
    page.setMode(LiveTranscriptWidget::Mode::ListenOnly);
    mic.speak("mine");
    other.speak("theirs");
    EXPECT_EQ(tail(page)->text(), "theirs mine");
    page.setMode(LiveTranscriptWidget::Mode::Dual);
    EXPECT_EQ(tail(page)->text(), "theirs");
    EXPECT_EQ(tail(page, "live_mine_tail")->text(), "mine");
    page.setMode(LiveTranscriptWidget::Mode::ListenOnly);
    EXPECT_EQ(tail(page)->text(), "theirs mine");
    EXPECT_TRUE(tail(page, "live_mine_tail")->isHidden());
}

TEST(LiveBarLayout, ALanguageChangeAloneMovesThePillWhereItBelongs)
{
    UiFont::setCurrent(QString(), kUiFontMaxSize);
    const QFont oldFont = QApplication::font();
    QFont font = oldFont;
    font.setPixelSize(kUiFontMaxSize);
    QApplication::setFont(font);
    const auto pillOf = [](LiveTranscriptWidget& page) { return page.findChild<QFrame*>("lang_pill")->geometry(); };
    int differing = 0;
    for (int width = 600; width <= 1500; width += 20) {
        LiveTranscriptWidget changed, fresh;
        const auto open = [width](LiveTranscriptWidget& page, const QString& name) {
            page.setLanguagePair(name, name);
            page.resize(width, 400);
            page.show();
            settle();
        };
        open(changed, "A");
        open(fresh, "Portuguese");
        const QRect shortNames = pillOf(changed);
        changed.setLanguagePair("Portuguese", "Portuguese");
        settle();
        EXPECT_EQ(pillOf(changed), pillOf(fresh)) << width;
        if (shortNames != pillOf(fresh)) ++differing;
    }
    EXPECT_GT(differing, 0) << "没有哪个宽度受语言名影响，上面什么也没测到";
    QApplication::setFont(oldFont);
    UiFont::setCurrent(QString(), kUiFontBaseSize);
    UiFont::refresh();
}

TEST(LiveVoiceState, FollowsTheRowWhenTheModeChangesDuringPlayback)
{
    LiveTranscriptWidget page;
    page.setMode(LiveTranscriptWidget::Mode::Dual);
    page.appendPending(0, "my sentence");
    page.setVoiceState(0, VoiceState::Playing);
    page.setMode(LiveTranscriptWidget::Mode::Single);
    page.setVoiceState(0, VoiceState::Done);
    EXPECT_EQ(rows(page, "live_listen_list")->index(0).data(TranscriptLineModel::VoiceRole).toInt(), int(VoiceState::Done));
}

TEST(LiveEdit, StaysOnItsRowWhenAnEarlierSentenceIsInsertedAbove)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    page.appendPending(5, "fifth");
    QListView* list = view(page);
    toEnd(list);
    QPlainTextEdit* editor = editRow(page, list->model()->rowCount() - 1);
    ASSERT_TRUE(editor);
    ASSERT_EQ(editor->toPlainText(), "fifth");
    editor->setPlainText("fifth, edited");

    page.appendPending(4, "fourth");   // 晚到的原文按序号插在前面
    const int count = list->model()->rowCount();
    ASSERT_EQ(rows(page)->textAt(count - 2), "fourth");
    EXPECT_TRUE(covers(editor, page, count - 1));
    page.appendListenResult("their next");
    EXPECT_TRUE(covers(editor, page, count - 1));
    page.setRecording(true);
    EXPECT_TRUE(covers(editor, page, count - 1));
    page.setRecording(false);
    EXPECT_TRUE(covers(editor, page, count - 1));

    for (int i = 0; i < 5; ++i) page.appendListenResult(QString("more %1").arg(i));
    // 新句子和“正在说的话”都不能把没改完的内容提交掉
    EXPECT_EQ(rows(page)->textAt(count - 1), "fifth");
    EXPECT_FALSE(atEnd(list));

    press(editor, Qt::Key_Return);
    EXPECT_EQ(rows(page)->textAt(count - 2), "fourth");
    EXPECT_EQ(rows(page)->textAt(count - 1), "fifth, edited");
    EXPECT_TRUE(atEnd(list)) << "开始编辑时停在末尾，改完接着跟随";
}

// 点别处结束编辑：当场滚走的话，这一下会点到别的行上；但下一句来了要接着跟随
TEST(LiveEdit, EndingItByClickingElsewhereDoesNotScrollButKeepsFollowing)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    QListView* list = view(page);
    toEnd(list);
    const int row = list->model()->rowCount() - 1;
    QPlainTextEdit* editor = editRow(page, row);
    ASSERT_TRUE(editor);
    editor->setPlainText("edited");
    for (int i = 0; i < 10; ++i) page.appendListenResult(QString("more %1").arg(i));
    const int before = value(list);
    QFocusEvent out(QEvent::FocusOut, Qt::MouseFocusReason);
    QCoreApplication::sendEvent(editor, &out);
    EXPECT_EQ(rows(page)->textAt(row), "edited");
    EXPECT_EQ(value(list), before);
    EXPECT_FALSE(atEnd(list));
    page.appendListenResult("next");
    EXPECT_TRUE(atEnd(list));
}

// 自己滚回末尾之后又跟随了一阵才开始编辑：新句子来了，编辑的那一行不动
TEST(LiveEdit, TheRowBeingEditedStaysPutAfterFollowingTheEnd)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    QListView* list = view(page);
    readUp(list);
    toEnd(list);
    for (int i = 0; i < 20; ++i) page.appendListenResult(QString("followed %1").arg(i));
    ASSERT_TRUE(atEnd(list));
    const int row = list->model()->rowCount() - 3;
    QPlainTextEdit* editor = editRow(page, row);
    ASSERT_TRUE(editor);
    const QRect before = editor->geometry();
    for (int i = 0; i < 10; ++i) page.appendListenResult(QString("more %1").arg(i));
    settle();
    EXPECT_EQ(editor->geometry(), before);
    EXPECT_TRUE(covers(editor, page, row));
}

TEST(LiveEdit, AWindowThatGrewToTheEndCountsAsTheEndWhenEditingStarts)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    QListView* list = view(page);
    toEnd(list);
    list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum() - 40);
    page.resize(700, 500);
    ASSERT_TRUE(atEnd(list));
    QPlainTextEdit* editor = editRow(page, list->model()->rowCount() - 1);
    ASSERT_TRUE(editor);
    for (int i = 0; i < 10; ++i) page.appendListenResult(QString("more %1").arg(i));
    EXPECT_FALSE(atEnd(list));
    press(editor, Qt::Key_Return);
    EXPECT_TRUE(atEnd(list));
}

TEST(LiveEdit, ScrollingAwayCommitsItAndStopsFollowing)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    QListView* list = view(page);
    toEnd(list);
    const int row = list->model()->rowCount() - 1;
    QPlainTextEdit* editor = editRow(page, row);
    ASSERT_TRUE(editor);
    editor->setPlainText("edited");
    list->verticalScrollBar()->setValue(0);
    EXPECT_EQ(rows(page)->textAt(row), "edited");
    page.appendListenResult("next");
    EXPECT_EQ(value(list), 0);
}

TEST(LiveEdit, InTheMiddleOfTheListTheInsertMovesTheEditorWithItsRow)
{
    LiveTranscriptWidget page;
    page.setMode(LiveTranscriptWidget::Mode::ListenOnly);
    page.resize(700, 400);
    page.show();
    // 只有末尾连着的几句都在等译文时，晚到的原文才会插到中间
    for (int i = 5; i < 35; ++i) page.appendPending(i, QString("line %1").arg(i));
    settle();
    view(page)->verticalScrollBar()->setValue(0);
    QPlainTextEdit* editor = editRow(page, 0);
    ASSERT_TRUE(editor);
    page.appendPending(4, "fourth");
    EXPECT_TRUE(covers(editor, page, 1));
    editor->setPlainText("edited");
    press(editor, Qt::Key_Return);
    EXPECT_EQ(rows(page)->textAt(0), "fourth");
    EXPECT_EQ(rows(page)->textAt(1), "edited");
    EXPECT_EQ(view(page)->visualRect(view(page)->model()->index(1, 0)).top(), 0) << "眼前那一行原地不动";
    EXPECT_FALSE(atEnd(view(page))) << "开始编辑时就没停在末尾";
}

TEST(LiveEdit, IsGivenUpWhenTheTranscriptIsCleared)
{
    LiveTranscriptWidget page;
    fill(page, LiveTranscriptWidget::Mode::ListenOnly);
    toEnd(view(page));
    QPlainTextEdit* editor = editRow(page, rows(page)->rowCount() - 1);
    ASSERT_TRUE(editor);
    editor->setPlainText("must not survive");
    rows(page)->clear();
    page.appendUtterance("new line");
    press(editor, Qt::Key_Return);
    EXPECT_EQ(rows(page)->textAt(0), "new line");
}

TEST(LiveCaptionLiveText, KeepsEveryUnfinishedSentenceInOrderUntilItBecomesARow)
{
    LiveCaptionModel model;
    model.setSpeaking(true);
    model.setPartial(model.epoch(), "first");
    model.onUtteranceReady(1);
    model.setPartial(model.epoch(), "second");
    model.onUtteranceReady(2);
    model.setPartial(model.epoch(), "third");
    // 悬浮字幕只留当前这句，页面上识别得再慢也一句不丢
    EXPECT_EQ(model.plainText(), "third");
    EXPECT_EQ(model.liveText(), "first second third");

    model.setPartial(0, "first words");   // 流式解码落后于切句
    EXPECT_EQ(model.liveText(), "first words second third");
    model.markRow(1);
    EXPECT_EQ(model.liveText(), "second third");
    model.markRow(2);
    EXPECT_EQ(model.liveText(), "third");
    model.dropLiveText();
    EXPECT_TRUE(model.liveText().isEmpty());
}

TEST(LiveCaptionLiveText, NoiseBeforeSpeechIsNotShownAndClearEmptiesIt)
{
    LiveCaptionModel model;
    model.setPartial(model.epoch(), "noise");
    EXPECT_TRUE(model.liveText().isEmpty());
    model.setSpeaking(true);
    EXPECT_EQ(model.liveText(), "noise");
    model.clear();
    EXPECT_TRUE(model.liveText().isEmpty());
}

TEST(LiveTail, ShowsSpeechAtOnceAndTheRowReplacesItWithoutShowingItTwice)
{
    Channel mic;
    LiveTranscriptWidget page;
    mic.wire(page);
    page.setCaptionModels(&mic.caption, nullptr);
    mic.workflow.start();
    page.setRecording(true);
    EXPECT_FALSE(tail(page)->isHidden());

    mic.speak("hello there");
    EXPECT_EQ(tail(page)->text(), "hello there");
    EXPECT_EQ(rows(page)->rowCount(), 0);
    // 还没进稿子：复制、导出、保存都拿不到它
    EXPECT_TRUE(rows(page)->serialize().isEmpty());
    EXPECT_TRUE(rows(page)->allText(false).isEmpty());

    mic.recorder.cut();
    mic.speak("next one");
    EXPECT_EQ(tail(page)->text(), "hello there next one");

    mic.transcription.pending(0, "Hello there.");   // 要翻译：原文一出来就是一行
    ASSERT_EQ(rows(page)->rowCount(), 1);
    EXPECT_EQ(tail(page)->text(), "next one");
    mic.transcription.translated(0, "Hello there.", "你好");
    mic.transcription.finished("你好");
    EXPECT_EQ(tail(page)->text(), "next one");

    mic.workflow.stop();
    page.setRecording(false);
    EXPECT_TRUE(tail(page)->isHidden());
    EXPECT_TRUE(tail(page)->text().isEmpty());
}

TEST(LiveTail, WithoutTranslationTheSentenceStaysUntilTheResultRow)
{
    Channel mic;
    LiveTranscriptWidget page;
    mic.wire(page);
    page.setCaptionModels(&mic.caption, nullptr);
    mic.workflow.start();
    page.setRecording(true);
    mic.speak("plain words");
    mic.recorder.cut();
    EXPECT_EQ(tail(page)->text(), "plain words");
    mic.transcription.finished("Plain words.");
    ASSERT_EQ(rows(page)->rowCount(), 1);
    EXPECT_TRUE(tail(page)->text().isEmpty());
    EXPECT_FALSE(tail(page)->isHidden()) << "录音中一直占位，列表不忽高忽低";
}

TEST(LiveTail, SentenceHeldAsIncompleteStaysVisibleUntilItIsDelivered)
{
    Channel mic;
    mic.config.polish.translateEnabled = false;
    mic.config.audio.silenceTimeoutMs = 100;
    mic.workflow.setCompletionScorer([](const QString&) { return 0.05f; });
    LiveTranscriptWidget page;
    mic.wire(page);
    page.setCaptionModels(&mic.caption, nullptr);
    mic.workflow.start();
    page.setRecording(true);
    mic.speak("and then we");
    mic.recorder.cut();
    mic.transcription.finished("And then we");
    ASSERT_EQ(rows(page)->rowCount(), 0);
    EXPECT_EQ(tail(page)->text(), "And then we");
    mic.workflow.stop();
    ASSERT_EQ(rows(page)->rowCount(), 1);
    EXPECT_TRUE(tail(page)->text().isEmpty());
}

TEST(LiveTail, EmptyResultRemovesTheSentence)
{
    Channel mic;
    LiveTranscriptWidget page;
    mic.wire(page);
    page.setCaptionModels(&mic.caption, nullptr);
    mic.workflow.start();
    page.setRecording(true);
    mic.speak("uh");
    mic.recorder.cut();
    mic.transcription.finished({});
    EXPECT_TRUE(tail(page)->text().isEmpty());
    EXPECT_EQ(rows(page)->rowCount(), 0);
}

TEST(LiveTail, DualPutsEachChannelInItsOwnPaneAndSinglePaneShowsWhicheverRuns)
{
    Channel mic, other;
    LiveTranscriptWidget page;
    page.setCaptionModels(&mic.caption, &other.caption);
    page.setRecording(true);
    page.setMode(LiveTranscriptWidget::Mode::Dual);
    mic.speak("mine");
    other.speak("theirs");
    EXPECT_EQ(tail(page)->text(), "theirs");
    EXPECT_EQ(tail(page, "live_mine_tail")->text(), "mine");
    EXPECT_EQ(page.activeModel(), rows(page));

    page.setMode(LiveTranscriptWidget::Mode::ListenOnly);
    mic.caption.clear();
    EXPECT_EQ(tail(page)->text(), "theirs");
    other.caption.clear();
    mic.speak("mine again");
    EXPECT_EQ(tail(page)->text(), "mine again");
    EXPECT_EQ(page.activeModel(), rows(page));
}

TEST(ListenOnlyDictation, ResultsLandOnTheVisibleListAndDoNotCollideWithListenSentences)
{
    LiveTranscriptWidget page;
    page.setMode(LiveTranscriptWidget::Mode::ListenOnly);
    // 两条通道的序号都从 0 开始
    page.appendListenPending(0, "their sentence");
    page.appendPending(0, "my sentence");
    TranscriptLineModel* model = rows(page);
    ASSERT_EQ(model->rowCount(), 2);
    EXPECT_EQ(rows(page, "live_listen_list")->rowCount(), 0);

    page.completePending(0, "my sentence", "我的译文");
    page.setVoiceState(0, VoiceState::Done);
    page.completeListenPending(0, "their sentence", "对方译文");
    ASSERT_EQ(model->rowCount(), 2);
    EXPECT_EQ(model->translationAt(0), "对方译文");
    EXPECT_EQ(model->translationAt(1), "我的译文");
    EXPECT_EQ(model->index(0).data(TranscriptLineModel::VoiceRole).toInt(), int(VoiceState::None));
    EXPECT_EQ(model->index(1).data(TranscriptLineModel::VoiceRole).toInt(), int(VoiceState::Done));

    page.appendUtterance("plain dictation");
    EXPECT_EQ(model->rowCount(), 3);
}

TEST(ListenOnlyDictation, TranslationArrivingAfterTheModeChangedCompletesTheOriginalRow)
{
    LiveTranscriptWidget page;
    page.setMode(LiveTranscriptWidget::Mode::ListenOnly);
    page.appendPending(0, "my sentence");
    page.setMode(LiveTranscriptWidget::Mode::Dual);
    page.completePending(0, "my sentence", "译文");
    EXPECT_EQ(rows(page)->translationAt(0), "译文");
    EXPECT_EQ(rows(page, "live_listen_list")->rowCount(), 0);
}

TEST(AutoListenSetting, OnByDefaultOnlyWhenNothingIsStored)
{
    QTemporaryDir dir;
    const QString old = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("t.ini"));
    EXPECT_TRUE(AppConfig().continuousMode.load());
    {
        ConfigManager fresh;
        fresh.load();
        EXPECT_TRUE(fresh.config().continuousMode.load());
    }
    QSettings(dir.filePath("t.ini"), QSettings::IniFormat).setValue("continuousMode", false);
    {
        ConfigManager stored;
        stored.load();
        EXPECT_FALSE(stored.config().continuousMode.load());
    }
    ConfigManager::setConfigFilePath(old);
}

TEST(AutoListenSetting, PageSwitchWritesTheSharedSettingAndIsLockedWhileRecording)
{
    LiveTranscriptWidget page;
    QCheckBox* box = page.autoListenCheckBox();
    AppConfig config;
    SettingsBinder binder(config);
    binder.bind(box, [](const AppConfig& c) { return c.continuousMode.load(); },
                [](AppConfig& c, bool v) { c.continuousMode = v; },
                { SettingsBinder::Apply::Instant, SettingsBinder::Recorder, true });
    binder.loadAll();
    EXPECT_TRUE(box->isChecked());
    box->setChecked(false);
    EXPECT_FALSE(config.continuousMode.load());

    // 听写：设置锁先到，页面状态随后（与 MainWin::onStateChanged 同序）
    binder.setDictating(true);
    page.setRecording(true);
    EXPECT_FALSE(box->isEnabled());
    // 只有“听对方”还在录：设置锁解开了，开关仍要锁着
    binder.setDictating(false);
    page.setRecording(true);
    EXPECT_FALSE(box->isEnabled());
    page.setRecording(false);
    EXPECT_TRUE(box->isEnabled());
}

TEST(LiveBarLayout, NothingOverlapsFromThePanelMinimumToWideWindowsAtAnyFontSize)
{
    // 按钮宽度由主题样式决定，要带着真实样式表量
    const QString oldStyle = qApp->styleSheet();
    QFile theme(QStringLiteral(IME_AUDIO_RESOURCES_DIR "/style/mywhitestyle.qss"));
    ASSERT_TRUE(theme.open(QFile::ReadOnly));
    const QString qss = QString::fromUtf8(theme.readAll());
    for (const int point : { kUiFontMinSize, kUiFontBaseSize, kUiFontMaxSize }) {
        UiFont::setCurrent(QString(), point);
        const QFont oldFont = QApplication::font();
        QFont font = oldFont;
        font.setPixelSize(point);
        QApplication::setFont(font);
        qApp->setStyleSheet(UiFont::styleSheet(qss));
        // 放在没有布局的父窗口里：和展开面板一样，页面可以被压到比自己的最小宽度还窄
        QWidget host;
        host.resize(2000, 600);
        LiveTranscriptWidget page(&host);
        page.setLanguagePair("English", "English");
        page.setMode(LiveTranscriptWidget::Mode::ListenOnly);
        page.setListenDevices({ "A rather long virtual audio device name (16 channels)" }, {});
        page.setRecording(true);  // 录音中“正在说的话”那一块才露出来
        host.show();
        UiFont::refresh();
        // 展开面板最小 480 设计像素宽，两侧还有阴影和页框
        for (const int design : { 476, 560, 580, 600, 620, 640, 660, 700, 740, 820, 1200, 560, 476 }) {
            page.resize(UiFont::px(design), UiFont::px(300));  // 展开面板的最小高度
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            QCoreApplication::processEvents();
            EXPECT_EQ(page.width(), UiFont::px(design));
            // 重排以后页面自己的最小宽度要放得进面板，否则里面的控件会被压得叠在一起
            EXPECT_LE(page.minimumSizeHint().width(), UiFont::px(design)) << point << "pt " << design;
            auto* pill = page.findChild<QFrame*>("lang_pill");
            // 顶栏挤的时候胶囊应当换行，而不是把语言名省略成“…”
            for (const char* name : { "lang_source", "lang_target" })
                EXPECT_FALSE(page.findChild<QPushButton*>(name)->text().contains(QChar(0x2026)))
                    << point << "pt width " << design << " " << name;
            QList<QWidget*> bar{ pill, page.autoListenCheckBox() };
            for (auto* button : page.findChildren<QPushButton*>(Qt::FindDirectChildrenOnly)) bar << button;
            for (auto* box : page.findChildren<QCheckBox*>(Qt::FindDirectChildrenOnly))
                if (box != page.autoListenCheckBox()) bar << box;
            // “正在说的话”要整个落在它那一栏里：被摆到栏外面就等于没显示
            auto* tail = page.findChild<QLabel*>("live_tail");
            EXPECT_FALSE(tail->isHidden());
            EXPECT_TRUE(tail->parentWidget()->rect().contains(tail->geometry()))
                << point << "pt width " << design << ": tail y " << tail->y() << " h " << tail->height()
                << " pane " << tail->parentWidget()->height();
            auto* list = page.findChild<QListView*>("live_transcript_list");
            const QRect listRect(list->mapTo(&page, QPoint()), list->size());
            for (auto* combo : page.findChildren<QComboBox*>(Qt::FindDirectChildrenOnly)) bar << combo;
            for (int i = 0; i < bar.size(); ++i) {
                if (bar[i]->isHidden()) continue;
                const QRect a = bar[i]->geometry();
                const QString where = QString("%1pt width %2: %3 %4").arg(point).arg(page.width())
                                          .arg(bar[i]->metaObject()->className()).arg(i);
                EXPECT_TRUE(page.rect().contains(a)) << where.toStdString();
                EXPECT_FALSE(a.intersects(listRect)) << where.toStdString();
                for (int j = i + 1; j < bar.size(); ++j) {
                    if (!bar[j]->isHidden())
                        EXPECT_FALSE(a.intersects(bar[j]->geometry())) << where.toStdString() << " and " << j;
                }
            }
        }
        QApplication::setFont(oldFont);
    }
    UiFont::setCurrent(QString(), kUiFontBaseSize);
    qApp->setStyleSheet(oldStyle);
    UiFont::refresh();
}
