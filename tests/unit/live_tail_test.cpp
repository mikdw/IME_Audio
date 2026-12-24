#include <gtest/gtest.h>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QListView>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>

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
    void pending(quint64 seq, const QString& text) { emit transcriptionPending(seq, text); }
    void translated(quint64 seq, const QString& source, const QString& result) { emit transcriptionTranslated(seq, source, result); }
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

} // namespace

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
