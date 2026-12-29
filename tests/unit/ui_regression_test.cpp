#include <gtest/gtest.h>
#include <QApplication>
#include <QClipboard>
#include <QCheckBox>
#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QEnterEvent>
#include <QComboBox>
#include <QLineEdit>
#include <QListView>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPainter>
#include <QPushButton>
#include <QWheelEvent>
#include <QRegion>
#include <QThread>
#include <QSettings>
#include <QPointer>
#include <QFile>
#include <QXmlStreamReader>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QTemporaryDir>
#include <QHelpEvent>
#include <QToolTip>
#include <qpa/qwindowsysteminterface.h>

#include "../support/pump_until.h"
#include "config/ConfigManager.h"
#include "services/WorkflowManager.h"
#include "services/interfaces/workflow_interfaces.h"
#include "ui/controls/FloatingWindow.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/controls/ExpandPanel.h"
#include "ui/controls/LiveOverlay.h"
#include "ui/controls/ToolIcon.h"
#include "ui/controls/UiFont.h"
#include "ui/format/CaptionPlacement.h"
#include "ui/delegates/TranscriptLineDelegate.h"
#include "ui/models/LiveCaptionModel.h"
#include "ui/controls/HoverMenuButton.h"
#include "ui/pages/LiveTranscriptWidget.h"
#include "../support/native_desktop.h"

// 界面 / 配置回归：不连真机，用合成鼠标事件和临时 ini 验证本轮改动的行为。
// QApplication 由 support/widget_app_environment.cpp 提供。

namespace {

// 不引入 Qt6::Test，只数信号发了几次
struct SignalCount {
    int n = 0;
    template <typename Obj, typename Sig>
    SignalCount(Obj* o, Sig sig) { QObject::connect(o, sig, o, [this]() { ++n; }); }
    int count() const { return n; }
};

void pump(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
}

void mouse(QWidget* w, QEvent::Type type, const QPointF& pos, Qt::MouseButton button = Qt::LeftButton,
           Qt::KeyboardModifiers mods = {}, const QPointF& globalOverride = QPointF(-1, -1)) {
    const QPointF global = globalOverride.x() >= 0 ? globalOverride : QPointF(w->mapToGlobal(pos.toPoint()));
    const Qt::MouseButtons buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : button;
    QMouseEvent e(type, pos, global, button, buttons, mods);
    QApplication::sendEvent(w, &e);
}

void click(QWidget* w, const QPointF& pos, Qt::KeyboardModifiers mods = {}) {
    mouse(w, QEvent::MouseButtonPress, pos, Qt::LeftButton, mods);
    mouse(w, QEvent::MouseButtonRelease, pos, Qt::LeftButton, mods);
}

// ---------- 配置 ----------
struct TempConfig {
    QTemporaryDir dir;
    QString old = ConfigManager::configFilePath();
    TempConfig() { ConfigManager::setConfigFilePath(dir.filePath("t.ini")); }
    ~TempConfig() { ConfigManager::setConfigFilePath(old); }
    QString path() const { return dir.filePath("t.ini"); }
};

} // namespace

TEST(ConfigMigration, OldSingleModelBelongsToTheEngineThatWasSelected) {
    TempConfig tc;
    {
        QSettings s(tc.path(), QSettings::IniFormat);
        s.beginGroup("gemini");
        s.setValue("aiEngineIndex", 1);
        s.setValue("apiUrl", "http://localhost:11434");
        s.setValue("apiKey", "kk");
        s.setValue("model", "qwen3:8b");
    }
    ConfigManager m;
    ASSERT_TRUE(m.load());
    const PolishConfig& p = m.config().polish;
    EXPECT_EQ(p.engines.value(AiEngine::OpenAi).model, "qwen3:8b");
    EXPECT_EQ(p.engines.value(AiEngine::OpenAi).url, "http://localhost:11434");
    EXPECT_EQ(p.engines.value(AiEngine::OpenAi).key, "kk");
    EXPECT_EQ(p.current().model, "qwen3:8b");
    EXPECT_FALSE(p.engines.contains(AiEngine::Ollama));   // 没选过的引擎不凭空得到值
}

TEST(ConfigPersistence, OpenWebUiKeyUrlAndModelSurviveWhileAnotherEngineIsSelected) {
    TempConfig tc;
    {
        ConfigManager w;
        ASSERT_TRUE(w.load());
        PolishConfig& p = w.config().polish;
        p.engine = AiEngine::OpenWebUi;
        p.editCurrent().url = "https://127.0.0.1:8081";
        p.editCurrent().key = "owui-key";
        p.editCurrent().model = "llama3";
        w.save();
        p.engine = AiEngine::Gemini;   // 用户之后又切回别的引擎再退出
        p.editCurrent().url.clear();
        p.editCurrent().key = "gem-key";
        p.editCurrent().model = "gemini-2.5-flash";
        w.save();
    }
    ConfigManager r;
    ASSERT_TRUE(r.load());
    const PolishConfig& p = r.config().polish;
    EXPECT_EQ(p.engines.value(AiEngine::OpenWebUi).key, "owui-key");
    EXPECT_EQ(p.engines.value(AiEngine::OpenWebUi).url, "https://127.0.0.1:8081");
    EXPECT_EQ(p.engines.value(AiEngine::OpenWebUi).model, "llama3");
}

TEST(ConfigMigration, OldCaptionPresetKeysBecomeAPlacementAndAreDropped) {
    TempConfig tc;
    {
        QSettings s(tc.path(), QSettings::IniFormat);
        s.setValue("liveCaptionAtTop", true);
        s.setValue("liveCaptionAlign", 2);
    }
    ConfigManager m;
    ASSERT_TRUE(m.load());
    EXPECT_DOUBLE_EQ(m.config().liveCaptionX, 1.0);   // 右
    EXPECT_DOUBLE_EQ(m.config().liveCaptionY, 0.0);   // 上
    ASSERT_TRUE(m.save());
    QSettings s(tc.path(), QSettings::IniFormat);
    EXPECT_FALSE(s.contains("liveCaptionAtTop"));
    EXPECT_FALSE(s.contains("liveCaptionAlign"));
    EXPECT_DOUBLE_EQ(s.value("liveCaptionX").toDouble(), 1.0);
    EXPECT_DOUBLE_EQ(s.value("liveCaptionY").toDouble(), 0.0);
}

TEST(ConfigMigration, NewCaptionPlacementWinsOverLeftoverOldKeysAndIsClamped) {
    TempConfig tc;
    {
        QSettings s(tc.path(), QSettings::IniFormat);
        s.setValue("liveCaptionAtTop", true);
        s.setValue("liveCaptionAlign", 0);
        s.setValue("liveCaptionX", 0.3);
        s.setValue("liveCaptionY", 7.0);
    }
    ConfigManager m;
    ASSERT_TRUE(m.load());
    EXPECT_DOUBLE_EQ(m.config().liveCaptionX, 0.3);
    EXPECT_DOUBLE_EQ(m.config().liveCaptionY, 1.0);   // 越界收回 [0,1]
}

// 老版本的整份配置：载入再保存后，其它键一个都不能丢、不能变；其它模块（悬浮窗位置等）写进同一文件的分组也要原样留着
TEST(ConfigMigration, LoadAndSaveAnOldFileKeepsEveryOtherKeyAndOtherModulesGroups) {
    TempConfig tc;
    const QStringList keys = { "hotkey", "backend", "groqKey", "geminiKey", "gladiaKey", "replaceRules", "injectToForeground",
                               "audio/voiceThreshold", "audio/silenceTimeoutMs", "audio/maxSegmentMs", "audio/deviceName",
                               "sherpa/languageModel", "sherpa/localModelRepoId", "sherpa/threads", "sherpa/useGpu",
                               "gemini/apiKey", "gemini/apiUrl", "gemini/prompt", "gemini/vocab", "terms/path",
                               "ControlBar/pos", "SomeFutureModule/answer" };
    {
        QSettings s(tc.path(), QSettings::IniFormat);
        s.setValue("hotkey", "Ctrl+Shift+Space");
        s.setValue("backend", 2);
        s.setValue("groqKey", "gsk_secret");
        s.setValue("geminiKey", "gem_secret");
        s.setValue("gladiaKey", "gla_secret");
        s.setValue("replaceRules", "a=b\nc=d");
        s.setValue("injectToForeground", false);
        s.setValue("liveCaptionAtTop", true);   // 旧键
        s.setValue("liveCaptionAlign", 0);
        s.setValue("triggerMode", 1);           // 已删除功能留下的旧键：不要求保留，但不能影响其它键
        s.setValue("audio/voiceThreshold", 650);
        s.setValue("audio/silenceTimeoutMs", 900);
        s.setValue("audio/maxSegmentMs", 12345);
        s.setValue("audio/deviceName", "Mic (USB)");
        s.setValue("sherpa/languageModel", "zh-en");
        s.setValue("sherpa/localModelRepoId", "repo/x");
        s.setValue("sherpa/threads", 6);
        s.setValue("sherpa/useGpu", true);
        s.setValue("gemini/apiKey", "k");
        s.setValue("gemini/apiUrl", "http://localhost:11434");
        s.setValue("gemini/prompt", "多行\n提示词");
        s.setValue("gemini/vocab", "词表");
        s.setValue("terms/path", "C:/t.json");
        s.setValue("ControlBar/pos", QPoint(12, 34));
        s.setValue("SomeFutureModule/answer", 42);
    }
    QMap<QString, QVariant> before;
    {
        QSettings s(tc.path(), QSettings::IniFormat);
        for (const QString& k : keys) before[k] = s.value(k);
    }
    ConfigManager m;
    ASSERT_TRUE(m.load());
    ASSERT_TRUE(m.save());
    ASSERT_TRUE(m.save());   // 连续保存不能再变
    QSettings s(tc.path(), QSettings::IniFormat);
    for (const QString& k : keys) EXPECT_EQ(s.value(k), before[k]) << k.toStdString();
    EXPECT_FALSE(s.contains("liveCaptionAtTop"));
    EXPECT_DOUBLE_EQ(s.value("liveCaptionX").toDouble(), 0.0);   // 旧的「左 × 上」
    EXPECT_DOUBLE_EQ(s.value("liveCaptionY").toDouble(), 0.0);
    // 再载入一次，值与第一次一致
    ConfigManager m2;
    ASSERT_TRUE(m2.load());
    EXPECT_EQ(m2.config().groqKey, "gsk_secret");
    EXPECT_EQ(m2.config().audio.maxSegmentMs, 12345);
    EXPECT_EQ(m2.config().sherpa.threads, 6);
    EXPECT_FALSE(m2.config().injectToForeground);
}

TEST(ConfigMigration, CaptionPlacementSurvivesAnyDragPrecisely) {
    TempConfig tc;
    ConfigManager m;
    m.load();
    for (const double x : { 0.0, 0.123456789012, 0.3333333333333333, 0.5, 1.0 / 3.0 * 2.0, 1.0 }) {
        m.config().liveCaptionX = x;
        m.config().liveCaptionY = 1.0 - x;
        ASSERT_TRUE(m.save());
        ConfigManager r;
        ASSERT_TRUE(r.load());
        EXPECT_DOUBLE_EQ(r.config().liveCaptionX, x);
        EXPECT_DOUBLE_EQ(r.config().liveCaptionY, 1.0 - x);
    }
}

TEST(ConfigMigration, NoCaptionKeysMeansBottomCenter) {
    TempConfig tc;
    ConfigManager m;
    m.load();
    EXPECT_DOUBLE_EQ(m.config().liveCaptionX, 0.5);
    EXPECT_DOUBLE_EQ(m.config().liveCaptionY, 1.0);
}

TEST(ConfigMigration, LeftoverGeminiModelIsNotHandedToOllama) {
    TempConfig tc;
    {
        QSettings s(tc.path(), QSettings::IniFormat);
        s.beginGroup("gemini");
        s.setValue("aiEngineIndex", 1);
        s.setValue("model", "gemini-3.1-flash");
    }
    ConfigManager m;
    ASSERT_TRUE(m.load());
    EXPECT_TRUE(m.config().polish.engines.value(AiEngine::OpenAi).model.isEmpty());
    EXPECT_TRUE(m.config().polish.current().model.isEmpty());
}

TEST(ConfigMigration, GeminiEngineKeepsItsGeminiModel) {
    TempConfig tc;
    {
        QSettings s(tc.path(), QSettings::IniFormat);
        s.beginGroup("gemini");
        s.setValue("aiEngineIndex", 0);
        s.setValue("model", "gemini-3.1-flash");
    }
    ConfigManager m;
    ASSERT_TRUE(m.load());
    EXPECT_EQ(m.config().polish.current().model, "gemini-3.1-flash");
    EXPECT_EQ(m.config().polish.engines.value(AiEngine::Gemini).model, "gemini-3.1-flash");
}

TEST(ConfigMigration, PerEngineValuesSurviveSwitchingEnginesAndRestart) {
    TempConfig tc;
    {
        ConfigManager w;
        PolishConfig& p = w.config().polish;
        p.engine = AiEngine::Gemini; p.editCurrent().key = "gkey"; p.editCurrent().url = ""; p.editCurrent().model = "gemini-x";
        ASSERT_TRUE(w.save());
        p.engine = AiEngine::OpenAi; p.editCurrent().key = ""; p.editCurrent().url = "http://localhost:11434"; p.editCurrent().model = "hy-mt"; p.editCurrent().translateModel = "idx";
        ASSERT_TRUE(w.save());
        p.engine = AiEngine::Ollama; p.editCurrent().key = "okey"; p.editCurrent().url = "https://api.example.com/v1"; p.editCurrent().model = "gpt"; p.editCurrent().translateModel = "gpt-mt";
        ASSERT_TRUE(w.save());
    }
    ConfigManager r;
    ASSERT_TRUE(r.load());
    const PolishConfig& p = r.config().polish;
    EXPECT_EQ(p.engine, AiEngine::Ollama);
    EXPECT_EQ(p.engines.value(AiEngine::Gemini).key, "gkey");
    EXPECT_EQ(p.engines.value(AiEngine::OpenAi).url, "http://localhost:11434");
    EXPECT_EQ(p.engines.value(AiEngine::Ollama).key, "okey");
    EXPECT_EQ(p.engines.value(AiEngine::Gemini).model, "gemini-x");
    EXPECT_EQ(p.engines.value(AiEngine::OpenAi).model, "hy-mt");
    EXPECT_EQ(p.engines.value(AiEngine::Ollama).model, "gpt");
    EXPECT_EQ(p.engines.value(AiEngine::OpenAi).translateModel, "idx");
    EXPECT_EQ(p.engines.value(AiEngine::Ollama).translateModel, "gpt-mt");
}

// ---------- 工作流：先显示原文的信号能一路转发到界面 ----------
namespace {
class StubRecorder : public IRecorder {
public:
    bool startListening() override { return true; }
    void stopListening() override {}
    bool isListening() const override { return false; }
    bool isPaused() const override { return false; }
    void pause() override {}
    void resume() override {}
    void updateConfig() override {}
};
class StubTranscription : public ITranscription {
public:
    void transcribe(const QByteArray&, int, int, int) override {}
    void pending(quint64 s, const QString& t) { emit transcriptionPending(s, t, {}); }
    void translated(quint64 s, const QString& a, const QString& b) { emit transcriptionTranslated(s, a, b, {}); }
    void finished(const QString& t) { emit transcriptionFinished(true, t, t, {}); }
};
class StubSherpa : public ISherpaModel {
public:
    bool reloadModel(const AppConfig&) override { return false; }
    void loadModelAsync(const AppConfig&, bool) override {}
    bool isModelLoaded() const override { return true; }
    void pauseIdleTimer() override {}
    void resumeIdleTimer() override {}
};
} // namespace

TEST(UtterancePairing, PendingTranslatedThenResultArriveInOrderAndLiveRowIsNotDuplicated) {
    AppConfig cfg;
    StubRecorder rec; StubTranscription tr; StubSherpa sh;
    WorkflowManager wf(cfg);
    wf.initialize(&rec, &tr, &sh);
    wf.setInjectEnabled(false);

    LiveTranscriptWidget live;
    QStringList order;
    // 与 MainWin 里的接线保持一致
    QString shownText; bool shownValid = false;
    QObject::connect(&wf, &WorkflowManager::utterancePending, &live, [&](quint64 s, const QString& t) {
        order << "pending"; live.appendPending(s, t); });
    QObject::connect(&wf, &WorkflowManager::utteranceTranslated, &live, [&](quint64 s, const QString& src, const QString& f) {
        order << "translated"; live.completePending(s, src, f); shownText = f; shownValid = true; });
    QObject::connect(&wf, &WorkflowManager::transcriptionResultReady, &live, [&](const QString& t) {
        order << "result";
        const bool already = shownValid && shownText == t;
        shownValid = false; shownText.clear();
        if (!already) live.appendUtterance(t);
    });

    auto* list = live.findChild<QListView*>("live_transcript_list");
    ASSERT_NE(list, nullptr);

    // 1) 翻译成功
    tr.pending(1, "Hola"); tr.translated(1, "Hola", "你好"); tr.finished("你好");
    // 2) 翻译失败回退：最终文字等于原文
    tr.pending(2, "Adios"); tr.translated(2, "Adios", "Adios"); tr.finished("Adios");
    // 3) 没开翻译的句子：不发 pending / translated
    tr.finished("plain");

    EXPECT_EQ(order, (QStringList{"pending","translated","result","pending","translated","result","result"}));
    ASSERT_EQ(list->model()->rowCount(), 3);   // 每句恰好一行，没有重复也没有漏
    EXPECT_EQ(list->model()->index(0, 0).data().toString(), "Hola");
    EXPECT_EQ(list->model()->index(1, 0).data().toString(), "Adios");
    EXPECT_EQ(list->model()->index(2, 0).data().toString(), "plain");
}

// 识别序号从 0 开始：第一句曾因 0 被当成"没有序号"而补不上译文，结果到达时又追加一行相同的
TEST(UtterancePairing, FirstSentenceWithSequenceZeroIsCompletedInPlace) {
    LiveTranscriptWidget live;
    auto* list = live.findChild<QListView*>("live_transcript_list");
    ASSERT_NE(list, nullptr);
    live.appendPending(0, "Hola");
    live.appendPending(1, "Adios");
    live.completePending(0, "Hola", "你好");
    ASSERT_EQ(list->model()->rowCount(), 2);       // 没有多出一行
    EXPECT_EQ(list->model()->index(0, 0).data().toString(), "Hola");
    EXPECT_EQ(list->model()->index(0, 0).data(TranscriptLineModel::TranslationRole).toString(), "你好");
    live.completePending(1, "Adios", "再见");
    EXPECT_EQ(list->model()->rowCount(), 2);
}

TEST(UtterancePairing, SlowTranslationDoesNotLoseOrReorderLaterSentences) {
    LiveTranscriptWidget live;
    auto* list = live.findChild<QListView*>("live_transcript_list");
    ASSERT_NE(list, nullptr);
    live.appendPending(1, "one");
    live.appendPending(2, "two");     // 第 1 句译文还没回来，第 2 句的原文已经显示
    live.appendPending(3, "three");
    ASSERT_EQ(list->model()->rowCount(), 3);
    live.completePending(1, "one", "一");
    live.completePending(2, "two", "二");
    live.completePending(3, "three", "");   // 翻译失败：右栏留空，原文保留
    EXPECT_EQ(list->model()->rowCount(), 3);
    EXPECT_EQ(list->model()->index(2, 0).data().toString(), "three");
}

// ---------- 实时转录页：选择像文件管理器 ----------
namespace {
struct LiveFixture {
    LiveTranscriptWidget live;
    QListView* list = nullptr;
    LiveFixture() {
        live.resize(900, 520);
        live.show();
        list = live.findChild<QListView*>("live_transcript_list");
        for (int i = 0; i < 4; ++i) live.appendUtterance(QString("sentence %1").arg(i), QString("译文 %1").arg(i));
        pump(80);
    }
    QPoint textPoint(int row, bool translation = false) const {
        auto* d = static_cast<TranscriptLineDelegate*>(list->itemDelegate());
        const QModelIndex idx = list->model()->index(row, 0);
        return d->sideRect(list->visualRect(idx), translation, idx).center();
    }
    QList<int> selected() const {
        QList<int> rows;
        for (const QModelIndex& i : list->selectionModel()->selectedIndexes()) rows << i.row();
        std::sort(rows.begin(), rows.end());
        return rows;
    }
    QPoint blank() const { return QPoint(list->viewport()->width() / 2, list->viewport()->height() - 5); }
};
} // namespace

TEST(LiveTranscriptLayout, StackedPutsTheTranslationBelowTheOriginal) {
    LiveFixture f;
    auto* combo = f.live.findChild<QComboBox*>("live_layout_combo");
    ASSERT_NE(combo, nullptr);
    EXPECT_LT(f.textPoint(0).x(), f.textPoint(0, true).x());
    combo->setCurrentIndex(combo->findData(QStringLiteral("stacked")));
    pump(80);
    EXPECT_EQ(f.textPoint(0).x(), f.textPoint(0, true).x());
    EXPECT_LT(f.textPoint(0).y(), f.textPoint(0, true).y());
    auto* d = static_cast<TranscriptLineDelegate*>(f.list->itemDelegate());
    const QModelIndex idx = f.list->model()->index(0, 0);
    const QRect row = f.list->visualRect(idx);
    EXPECT_EQ(d->hitTest(row, f.textPoint(0), idx), TranscriptLineDelegate::Hit::Original);
    EXPECT_EQ(d->hitTest(row, f.textPoint(0, true), idx), TranscriptLineDelegate::Hit::Translation);
}

TEST(LiveTranscriptLayout, VoiceStateLandsOnTheSentenceItBelongsTo) {
    LiveTranscriptWidget live;
    live.appendPending(5, "one");
    live.completePending(5, "one", "一");
    live.completePending(6, "two", "二");   // 没有待补的行，走直接追加
    live.setVoiceState(6, VoiceState::Playing);
    auto* list = live.findChild<QListView*>("live_transcript_list");
    auto* m = list->model();
    EXPECT_EQ(m->index(0, 0).data(TranscriptLineModel::VoiceRole).toInt(), int(VoiceState::None));
    EXPECT_EQ(m->index(1, 0).data(TranscriptLineModel::VoiceRole).toInt(), int(VoiceState::Playing));
}

TEST(LiveTranscriptLayout, SpeakPanelIsHiddenUntilOpenedAndEmitsTrimmedText) {
    LiveFixture f;
    auto* handle = f.live.findChild<QAbstractButton*>("live_speak_handle");
    auto* panel = f.live.findChild<QWidget*>("live_speak_panel");
    auto* edit = f.live.findChild<QLineEdit*>("live_speak_edit");
    ASSERT_TRUE(handle && panel && edit);
    EXPECT_FALSE(panel->isVisible());
    handle->click();
    pumpUntil([&] { return panel->height() > 20; }, 1000);
    EXPECT_TRUE(panel->isVisible());
    QStringList spoken;
    QStringList targets;
    QObject::connect(&f.live, &LiveTranscriptWidget::speakRequested,
                     [&](const QString& t, const QString& key) { spoken << t; targets << key; });
    f.live.setTargetChoices({ { "Hindi", "hi" } }, "hi");
    auto* target = f.live.findChild<QComboBox*>("live_speak_target");
    ASSERT_TRUE(target);
    EXPECT_EQ(target->currentData().toString(), QStringLiteral("hi"));   // 默认译成对方的语言
    edit->setText("   ");
    emit edit->returnPressed();
    edit->setText("  hello  ");
    emit edit->returnPressed();
    EXPECT_EQ(spoken, QStringList{ "hello" });
    EXPECT_EQ(targets, QStringList{ "hi" });
    f.live.editThenSpeak(2);
    EXPECT_EQ(edit->text(), QStringLiteral("译文 2"));
    // 填进来的已经是译文，不能再翻一次
    EXPECT_TRUE(target->currentData().toString().isEmpty());
    EXPECT_EQ(spoken, QStringList{ "hello" });   // 只填入，等用户改完回车
    handle->click();
    pumpUntil([&] { return !panel->isVisible(); }, 1000);
    EXPECT_FALSE(panel->isVisible());
}


TEST(LiveSelection, ClickOnTextSelectsOnlyThatRowLikeAFileManager) {
    LiveFixture f;
    ASSERT_NE(f.list, nullptr);
    click(f.list->viewport(), f.textPoint(0));
    EXPECT_EQ(f.selected(), (QList<int>{0}));
    click(f.list->viewport(), f.textPoint(2, true));   // 点译文一侧同样选中整行
    EXPECT_EQ(f.selected(), (QList<int>{2}));
}

TEST(LiveSelection, CtrlTogglesShiftExtendsAndPlainClickCollapses) {
    LiveFixture f;
    click(f.list->viewport(), f.textPoint(1));
    click(f.list->viewport(), f.textPoint(3), Qt::ControlModifier);
    EXPECT_EQ(f.selected(), (QList<int>{1, 3}));
    click(f.list->viewport(), f.textPoint(3), Qt::ControlModifier);   // 再点一次取消
    EXPECT_EQ(f.selected(), (QList<int>{1}));
    // Shift 范围选择：合成鼠标事件在纯 QListView 上也不生效（Qt 读的是真实键盘状态），无法在这里验证；
    // 页面没有改写这条路径（单击一律交给 QListView 默认处理）
    click(f.list->viewport(), f.textPoint(2));          // 点已选中的行：收成只选它
    EXPECT_EQ(f.selected(), (QList<int>{2}));
}

TEST(LiveSelection, ClickingBlankSpaceClears) {
    LiveFixture f;
    click(f.list->viewport(), f.textPoint(1));
    ASSERT_EQ(f.selected().size(), 1);
    click(f.list->viewport(), f.blank());
    EXPECT_TRUE(f.selected().isEmpty());
}

TEST(LiveSelection, DoubleClickOnTextOpensTheEditor) {
    LiveFixture f;
    const QPoint p = f.textPoint(1);
    mouse(f.list->viewport(), QEvent::MouseButtonPress, p);
    mouse(f.list->viewport(), QEvent::MouseButtonRelease, p);
    mouse(f.list->viewport(), QEvent::MouseButtonDblClick, p);
    pump(30);
    EXPECT_NE(f.list->viewport()->findChild<QPlainTextEdit*>(), nullptr);
}

namespace {
HoverMenuButton* copyButtonOf(LiveTranscriptWidget& live) { return live.findChild<HoverMenuButton*>("live_copy_button"); }
QAction* actionStartingWith(HoverMenuButton* b, const QString& prefix) {
    for (QAction* a : b->menuActions()) if (a->text().startsWith(prefix)) return a;
    return nullptr;
}
} // namespace

TEST(LiveSelection, CopyButtonCopiesOriginalAndMenuCopiesTranslationOnlyForSelectedRows) {
    LiveFixture f;
    SignalCount spy(&f.live, &LiveTranscriptWidget::copied);
    click(f.list->viewport(), f.textPoint(1));
    click(f.list->viewport(), f.textPoint(2), Qt::ControlModifier);
    auto* copy = copyButtonOf(f.live);
    ASSERT_NE(copy, nullptr);
    copy->click();   // 点按钮本身 = 复制原文
    EXPECT_EQ(QApplication::clipboard()->text(), "sentence 1\nsentence 2");
    QAction* tr = actionStartingWith(copy, "Copy Translation");
    if (!tr) tr = actionStartingWith(copy, "复制译文");
    ASSERT_NE(tr, nullptr);
    tr->trigger();
    EXPECT_EQ(QApplication::clipboard()->text(), "译文 1\n译文 2");
    EXPECT_EQ(spy.count(), 2);
}

TEST(LiveTranscriptLayout, CopyButtonNameAndMenuItemsFollowTheSelection) {
    LiveFixture f;
    auto* copy = copyButtonOf(f.live);
    ASSERT_NE(copy, nullptr);
    EXPECT_FALSE(copy->text().contains("("));   // 没选中：只写「复制」，菜单项里写「全部」
    const QString first = copy->menuActions().at(0)->text();
    EXPECT_TRUE(first.contains("All") || first.contains("全部")) << first.toStdString();
    const int widthBefore = copy->width();

    click(f.list->viewport(), f.textPoint(0));
    click(f.list->viewport(), f.textPoint(2), Qt::ControlModifier);
    pump(30);
    EXPECT_TRUE(copy->text().contains("(2)")) << copy->text().toStdString();
    EXPECT_TRUE(copy->menuActions().at(0)->text().contains("(2)"));
    EXPECT_TRUE(copy->menuActions().at(1)->text().contains("(2)"));
    EXPECT_EQ(copy->width(), widthBefore);      // 数量变化不让右侧按钮跟着挪
}

TEST(LiveTranscriptLayout, TranslationMenuItemIsDisabledUntilThereIsATranslation) {
    LiveTranscriptWidget live;
    live.resize(900, 520);
    live.show();
    live.appendUtterance("only original");
    pump(60);
    auto* copy = copyButtonOf(live);
    ASSERT_NE(copy, nullptr);
    EXPECT_TRUE(copy->isEnabled());
    EXPECT_TRUE(copy->menuActions().at(0)->isEnabled());
    EXPECT_FALSE(copy->menuActions().at(1)->isEnabled());
    live.appendUtterance("two", "译文");
    pump(60);
    EXPECT_TRUE(copy->menuActions().at(1)->isEnabled());
}

TEST(HoverMenuButtonTest, HoverOpensThePopupAfterTheDelayAndLeavingClosesIt) {
    if (QScreen* s = QGuiApplication::screenAt(QCursor::pos())) QCursor::setPos(s->geometry().topLeft() + QPoint(2, 2));
    LiveFixture f;
    auto* copy = copyButtonOf(f.live);
    ASSERT_NE(copy, nullptr);
    SignalCount shown(copy, &HoverMenuButton::popupShown);
    EXPECT_FALSE(copy->popupVisible());
    QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(copy->mapToGlobal(QPoint(5, 5))));
    QApplication::sendEvent(copy, &enter);
    pump(HoverMenuButton::kOpenDelayMs / 3);
    EXPECT_FALSE(copy->popupVisible());                 // 还没到延迟，划过按钮不弹
    pumpUntil([&] { return shown.count() > 0; }, 1000);
    EXPECT_EQ(shown.count(), 1);
    // 真实光标停在窗口外，弹出后会被轮询收起
    pumpUntil([&] { return !copy->popupVisible(); }, 2000);
    EXPECT_FALSE(copy->popupVisible());
}

TEST(HoverMenuButtonTest, ClickingTheButtonHidesThePopup) {
    LiveFixture f;
    auto* copy = copyButtonOf(f.live);
    copy->showPopup();
    ASSERT_TRUE(copy->popupVisible());
    copy->click();
    EXPECT_FALSE(copy->popupVisible());
}

TEST(LiveTranscriptLayout, ToolbarHasMarginsAndPillStaysBetweenTheSideGroups) {
    if (!nativeDesktopTests()) GTEST_SKIP() << "像素布局依赖真实平台字体度量，仅 IMEAUDIO_TEST_NATIVE=1 时运行";
    for (int width : { 900, 820 }) {
        LiveFixture f;
        f.live.resize(width, 520);
        pump(80);
        auto* pill = f.live.findChild<QFrame*>("lang_pill");
        auto* copy = copyButtonOf(f.live);
        ASSERT_TRUE(pill && copy);
        const QPushButton* start = nullptr;
        const QPushButton* clear = nullptr;
        for (QPushButton* b : f.live.findChildren<QPushButton*>()) {
            if (b->text() == "Start" || b->text() == "开始") start = b;
            if (b->text() == "Clear" || b->text() == "清空") clear = b;
        }
        ASSERT_TRUE(start && clear);
        EXPECT_GE(start->geometry().left(), 12) << width;                       // 开始不贴边
        EXPECT_LE(clear->geometry().right(), f.live.width() - 12) << width;     // 清空也不贴边
        const QRect pillRect(pill->mapTo(&f.live, QPoint(0, 0)), pill->size());
        for (QWidget* w : f.live.findChildren<QWidget*>()) {
            const bool side = w == start || w == clear || w == copy || w->objectName() == "timestamp";
            if (!side || !w->isVisible()) continue;
            EXPECT_FALSE(QRect(w->mapTo(&f.live, QPoint(0, 0)), w->size()).intersects(pillRect))
                << w->objectName().toStdString() << " at width " << width;
        }
        for (QCheckBox* c : f.live.findChildren<QCheckBox*>()) {
            if (!c->isVisible()) continue;   // 时间戳复选框也在左组里
            EXPECT_FALSE(QRect(c->mapTo(&f.live, QPoint(0, 0)), c->size()).intersects(pillRect)) << width;
        }
    }
}

// ---------- 悬浮窗 ----------
namespace {
struct OverlayFixture {
    TempConfig cfg;
    LiveOverlay ov;
    LiveCaptionModel caption;
    OverlayFixture() {
        // 真实鼠标停在悬浮窗上会让系统送来真实的进入/离开事件，盖掉测试合成的悬停状态：
        // 「悬停前按钮不可点」会因真实进入而误触发，「悬停后点隐藏」又会被真实离开清掉悬停。
        // 悬浮窗出现在鼠标所在屏幕的底部居中，所以先把鼠标停到该屏幕左上角，离窗口最远
        if (QScreen* s = QGuiApplication::screenAt(QCursor::pos())) QCursor::setPos(s->geometry().topLeft() + QPoint(2, 2));
        pump(50);
        ov.setCaptionModel(&caption);
        ov.setListening();
        ov.showOnScreen();
        pumpUntil([this] { return ov.isVisible() && ov.isSettled(); }, 2000);   // 等入场动画和窗口尺寸落定
    }
    void hover() {
        QEnterEvent e(QPointF(ov.cardRect().center()), QPointF(ov.cardRect().center()), QPointF(ov.mapToGlobal(ov.cardRect().center().toPoint())));
        QApplication::sendEvent(&ov, &e);
        pumpUntil([this] { return ov.buttonOpacity() >= 0.99; }, 1000);   // 按钮淡入
    }
};
} // namespace

TEST(OverlayButtons, CardStaysCenteredAndClickingItDoesNotPause) {
    OverlayFixture f;
    // 窗口左右边对齐到 8 的倍数，窗口本身不一定居中；卡片要居中的是屏幕
    const QScreen* screen = f.ov.screen();
    ASSERT_NE(screen, nullptr);
    EXPECT_NEAR(f.ov.mapToGlobal(f.ov.cardRect().center().toPoint()).x(), screen->availableGeometry().center().x() + 0.5, 1.5);
    SignalCount spy(&f.ov, &LiveOverlay::pauseClicked);
    click(&f.ov, f.ov.cardRect().center());
    EXPECT_EQ(spy.count(), 0);
}

TEST(OverlayButtons, ButtonsAreInertUntilHovered) {
    OverlayFixture f;
    SignalCount hidden(&f.ov, &LiveOverlay::hiddenByUser);
    click(&f.ov, f.ov.hideButtonRect().center());   // 还没悬停：点在空白上，什么也不该发生
    EXPECT_EQ(hidden.count(), 0);
    EXPECT_TRUE(f.ov.isVisible());
}

TEST(OverlayButtons, HideThenOnlyTrayRestoreBringsItBack) {
    OverlayFixture f;
    f.hover();
    SignalCount hidden(&f.ov, &LiveOverlay::hiddenByUser);
    click(&f.ov, f.ov.hideButtonRect().center());
    EXPECT_EQ(hidden.count(), 1);
    EXPECT_FALSE(f.ov.isVisible());
    EXPECT_TRUE(f.ov.userHidden());
    f.ov.showOnScreen();                    // 说话触发的显示被拦住
    EXPECT_FALSE(f.ov.isVisible());
    f.ov.restoreFromUserHide();
    f.ov.showOnScreen();
    EXPECT_TRUE(f.ov.isVisible());
}

TEST(OverlayButtons, HideButtonCanBeDisabledWhenThereIsNoTray) {
    OverlayFixture f;
    f.ov.setHideButtonEnabled(false);
    f.hover();
    SignalCount hidden(&f.ov, &LiveOverlay::hiddenByUser);
    click(&f.ov, f.ov.hideButtonRect().center());
    EXPECT_EQ(hidden.count(), 0);
    EXPECT_TRUE(f.ov.isVisible());
}

// 折行之后「最宽那一行」每加一个词都会变，卡片宽度若跟着它走，左右两边就一伸一缩地抖；折行后宽度必须固定
TEST(OverlayButtons, CardWidthStaysFixedOnceTheCaptionWraps) {
    OverlayFixture f;
    f.caption.setSpeaking(true);
    const QStringList words = QString("In the beginning God created the heaven and the earth And the earth was without form and void and darkness was upon the face of the deep And the Spirit of God moved upon the face of the waters").split(' ');
    QString text;
    double singleLineH = 0;
    QList<double> wrappedWidths;
    for (const QString& w : words) {
        text += w + QLatin1Char(' ');
        f.caption.setPartial(f.caption.epoch(), text);
        pumpUntil([&] { return f.ov.isSettled(); }, 2000);
        const QRectF c = f.ov.cardRect();
        if (singleLineH == 0) singleLineH = c.height();
        if (c.height() > singleLineH + 5) wrappedWidths << c.width();
    }
    ASSERT_GT(wrappedWidths.size(), 10);
    const auto mm = std::minmax_element(wrappedWidths.begin(), wrappedWidths.end());
    EXPECT_LT(*mm.second - *mm.first, 1.5);
}

// 字一个一个加、卡片逐帧变宽时，窗口自己不能跟着每帧挪：move 立刻生效而重绘晚一拍，
// 每挪 1px 就有一帧整张卡片错开 1px，看上去是轻微抖动。窗口只允许在装不下卡片、需要变宽时才动
TEST(OverlayButtons, WindowOnlyMovesWhenItHasToGrowWhileLettersAreTypedOneByOne) {
    for (const double px : { 0.5, 0.349, 0.0 }) {
        OverlayFixture f;
        f.ov.setPlacement(QPointF(px, 1.0));
        pumpUntil([&] { return f.ov.isSettled(); }, 2000);
        f.caption.setSpeaking(true);
        const QString all = QStringLiteral("In the beginning God created the heaven and the earth");
        QString text;
        int i = 0, moves = 0, resizes = 0;
        int lastX = f.ov.x(), lastW = f.ov.width();
        QElapsedTimer t;
        t.start();
        qint64 next = 0;
        while (t.elapsed() < 3000) {
            if (t.elapsed() >= next && i < all.size()) {
                text += all[i++];
                f.caption.setPartial(f.caption.epoch(), text);
                next = t.elapsed() + 70;
            }
            pump(2);
            if (f.ov.x() != lastX) { ++moves; lastX = f.ov.x(); }
            if (f.ov.width() != lastW) { ++resizes; lastW = f.ov.width(); }
        }
        EXPECT_LE(moves, resizes + 2) << "placement x = " << px;
    }
}

// 字幕变长、卡片逐帧长大时，窗口位置只能取整，落点取整会让卡片中心在相邻两帧间来回差 1px，看上去在抖。
// 卡片绝对位置必须是单调平滑的：中心位移不许反向
TEST(OverlayButtons, CardCenterNeverJittersWhileTheCaptionGrows) {
    for (const double px : { 0.5, 0.349 }) {
        OverlayFixture f;
        f.ov.setPlacement(QPointF(px, 0.0));
        pumpUntil([&] { return f.ov.isSettled(); }, 2000);
        f.caption.setSpeaking(true);
        QString text;
        QList<double> centers;
        QElapsedTimer t;
        t.start();
        int words = 0;
        qint64 nextWord = 0;
        while (t.elapsed() < 2500) {
            if (t.elapsed() >= nextWord && words < 24) {
                text += QStringLiteral("word%1 ").arg(words++);
                f.caption.setPartial(f.caption.epoch(), text);
                nextWord = t.elapsed() + 120;
            }
            pump(4);
            const QRectF c = f.ov.cardRect();
            centers << f.ov.mapToGlobal(QPoint(0, 0)).x() + c.center().x();
        }
        int reversals = 0;
        double last = 0;
        for (int i = 1; i < centers.size(); ++i) {
            const double d = centers[i] - centers[i - 1];
            if (std::abs(d) <= 0.5) continue;
            if (last != 0 && (d > 0) != (last > 0)) ++reversals;
            last = d;
        }
        EXPECT_EQ(reversals, 0) << "placement x = " << px;
    }
}

TEST(OverlayButtons, LayoutIsHorizontalOnThePillAndVerticalOnATallCaptionCard) {
    OverlayFixture f;
    EXPECT_FALSE(f.ov.buttonsAreVertical());
    EXPECT_NEAR(f.ov.hideButtonRect().center().y(), f.ov.dragButtonRect().center().y(), 0.5);
    EXPECT_GT(f.ov.dragButtonRect().left(), f.ov.hideButtonRect().right());

    f.caption.setSpeaking(true);
    f.caption.setPartial(f.caption.epoch(), "This is a fairly long caption sentence that has to wrap onto a second line of the card for sure yes.");
    pumpUntil([&] { return f.ov.isSettled(); }, 2000);
    EXPECT_TRUE(f.ov.buttonsAreVertical());
    EXPECT_NEAR(f.ov.hideButtonRect().center().x(), f.ov.dragButtonRect().center().x(), 0.5);
    EXPECT_GT(f.ov.dragButtonRect().top(), f.ov.hideButtonRect().bottom());
}

TEST(OverlayButtons, OnlyCardAndButtonsReceiveMouse) {
    OverlayFixture f;
    f.hover();
    const QRegion m = f.ov.mask();
    EXPECT_TRUE(m.contains(f.ov.cardRect().center().toPoint()));
    EXPECT_TRUE(m.contains(f.ov.hideButtonRect().center().toPoint()));
    EXPECT_TRUE(m.contains(f.ov.dragButtonRect().center().toPoint()));
    EXPECT_FALSE(m.contains(QPoint(3, f.ov.height() / 2)));   // 左侧留白不挡下面的窗口
}

TEST(OverlayButtons, DragMovesTheWindowReportsThePlacementAndDoubleClickResets) {
    OverlayFixture f;
    f.hover();
    SignalCount changed(&f.ov, &LiveOverlay::placementChanged);
    const QPoint before = f.ov.pos();
    const QPointF grab = f.ov.dragButtonRect().center();
    const QPointF g0 = f.ov.mapToGlobal(grab.toPoint());
    mouse(&f.ov, QEvent::MouseButtonPress, grab, Qt::LeftButton, {}, g0);
    mouse(&f.ov, QEvent::MouseMove, grab, Qt::LeftButton, {}, g0 + QPointF(-120, -60));
    EXPECT_EQ(changed.count(), 0) << "拖的过程中不写配置，松手才发";
    mouse(&f.ov, QEvent::MouseButtonRelease, grab, Qt::LeftButton, {}, g0 + QPointF(-120, -60));
    EXPECT_NEAR(f.ov.pos().x(), before.x() - 120, 2);
    EXPECT_NEAR(f.ov.pos().y(), before.y() - 60, 2);
    ASSERT_EQ(changed.count(), 1);
    const QPointF dragged = f.ov.placement();
    EXPECT_LT(dragged.x(), 0.5);
    EXPECT_LT(dragged.y(), 1.0);

    // 窗口随字幕变大后，卡片仍按同一个位置比例落位（这时在屏幕下半，贴下沿）。
    // 纵向是按移动范围比例的，只有 y=1 时下沿才不动；0<y<1 时下沿会随卡片变高挪动 (1-y)*增量，
    // 屏幕越小 y 离 1 越远，挪得越多，所以不能断言下沿固定，要和公式算出的落点比
    ASSERT_FALSE(f.ov.atTop());
    f.caption.setSpeaking(true);
    f.caption.setPartial(f.caption.epoch(), "A longer caption so the card grows a lot more than before to wrap to several lines of text here.");
    pumpUntil([&] { return f.ov.isSettled(); }, 2000);
    const QRect geo = f.ov.screen()->availableGeometry();
    const QRect expected = CaptionPlacement::cardRect(geo, f.ov.targetCardSize().toSize(), f.ov.placement());
    EXPECT_NEAR(f.ov.y() + f.ov.height() - 30, expected.bottom() + 1, 2);
    const QRect real = f.ov.cardRect().toAlignedRect().translated(f.ov.pos());
    EXPECT_NEAR(real.x(), expected.x(), 3);

    f.hover();
    const QPointF g1 = f.ov.mapToGlobal(f.ov.dragButtonRect().center().toPoint());
    mouse(&f.ov, QEvent::MouseButtonDblClick, f.ov.dragButtonRect().center(), Qt::LeftButton, {}, g1);
    EXPECT_EQ(changed.count(), 2);
    EXPECT_EQ(f.ov.placement(), CaptionPlacement::defaultPlacement());
}

TEST(OverlayButtons, UpperPlacementPinsTheTopEdgeWhileTheCardGrows) {
    OverlayFixture f;
    f.ov.setPlacement(QPointF(0.5, 0.0));
    pump(100);
    ASSERT_TRUE(f.ov.atTop());
    const int topLine = f.ov.y() + 30;
    f.caption.setSpeaking(true);
    f.caption.setPartial(f.caption.epoch(), "A longer caption so the card grows a lot more than before to wrap to several lines of text here.");
    pumpUntil([&] { return f.ov.isSettled(); }, 2000);
    EXPECT_NEAR(f.ov.y() + 30, topLine, 2);
}

TEST(OverlayButtons, DraggingAcrossTheMidlineFlipsWhichEdgeIsPinned) {
    OverlayFixture f;
    f.hover();
    const QPointF grab = f.ov.dragButtonRect().center();
    const QPointF g0 = f.ov.mapToGlobal(grab.toPoint());
    const QRect geo = f.ov.screen()->availableGeometry();
    mouse(&f.ov, QEvent::MouseButtonPress, grab, Qt::LeftButton, {}, g0);
    mouse(&f.ov, QEvent::MouseMove, grab, Qt::LeftButton, {}, QPointF(g0.x(), geo.top() + 100));   // 拖到屏幕上部
    mouse(&f.ov, QEvent::MouseButtonRelease, grab, Qt::LeftButton, {}, QPointF(g0.x(), geo.top() + 100));
    EXPECT_TRUE(f.ov.atTop());
    EXPECT_LT(f.ov.placement().y(), 0.5);
}

// ---------- 悬浮窗：拖边角放大、完整历史 ----------
namespace {
// 从卡片内侧的一点按下、拖出 delta 再松手
void dragCard(LiveOverlay& ov, const QPointF& from, const QPointF& delta, bool release = true) {
    const QPointF g0 = ov.mapToGlobal(from);
    mouse(&ov, QEvent::MouseButtonPress, from, Qt::LeftButton, {}, g0);
    mouse(&ov, QEvent::MouseMove, ov.mapFromGlobal(g0 + delta), Qt::LeftButton, {}, g0 + delta);
    if (release) mouse(&ov, QEvent::MouseButtonRelease, ov.mapFromGlobal(g0 + delta), Qt::LeftButton, {}, g0 + delta);
}
QRectF globalCard(const LiveOverlay& ov) { return ov.cardRect().translated(ov.pos()); }

struct HistoryFixture : OverlayFixture {
    TranscriptLineModel model;
    explicit HistoryFixture(int rows = 40, const QSize& size = QSize(420, 320)) {
        for (int i = 0; i < rows; ++i) model.add(QStringLiteral("sentence number %1 said by somebody").arg(i), QTime(10, 0), QStringLiteral("译文 %1").arg(i));
        ov.setHistoryModel(&model);
        ov.setUserSize(size);
        pump(60);
    }
    QListView* list() { return ov.findChild<QListView*>(QStringLiteral("overlay_history_list")); }
    QScrollBar* bar() { return list()->verticalScrollBar(); }
    // 视口顶上那一行和它顶边的位置
    QPair<QString, int> top() {
        const QModelIndex i = list()->indexAt(QPoint(list()->viewport()->width() / 2, 0));
        return { i.data().toString(), list()->visualRect(i).top() };
    }
    bool atBottom() { return bar()->value() >= bar()->maximum(); }
    double cardBottomGap() { return ov.cardRect().bottom() - list()->geometry().bottom(); }
};
} // namespace

TEST(OverlayResize, DraggingAnEdgeKeepsTheOppositeEdgeAndReportsSizeAndPlacement) {
    struct Case { const char* name; double fx, fy; QPointF delta; };
    // 依次拖左、右、上、下边（卡片摆在屏幕正中，四个方向都有余量）
    for (const Case& c : { Case{ "left", 0.0, 0.5, { -60, 0 } }, Case{ "right", 1.0, 0.5, { 60, 0 } },
                           Case{ "top", 0.5, 0.0, { 0, -50 } }, Case{ "bottom", 0.5, 1.0, { 0, 50 } },
                           Case{ "top-left", 0.0, 0.0, { -60, -50 } }, Case{ "bottom-right", 1.0, 1.0, { 60, 50 } } }) {
        SCOPED_TRACE(c.name);
        OverlayFixture f;
        f.ov.setPlacement(QPointF(0.5, 0.5));
        f.ov.setUserSize(QSize(400, 300));
        pump(60);
        f.hover();
        SignalCount sized(&f.ov, &LiveOverlay::userSizeChanged);
        SignalCount placed(&f.ov, &LiveOverlay::placementChanged);
        const QRectF before = globalCard(f.ov);
        const QRectF card = f.ov.cardRect();
        const QPointF grab(card.left() + 2 + c.fx * (card.width() - 4), card.top() + 2 + c.fy * (card.height() - 4));
        dragCard(f.ov, grab, c.delta, false);
        const QRectF mid = globalCard(f.ov);
        EXPECT_NEAR(mid.width(), 400 + std::abs(c.delta.x()), 1) << "拖的过程中不做动画，直接跟手";
        EXPECT_NEAR(mid.height(), 300 + std::abs(c.delta.y()), 1);
        if (c.delta.x() < 0) EXPECT_NEAR(mid.right(), before.right(), 1.0);
        else EXPECT_NEAR(mid.left(), before.left(), 1.0);
        if (c.delta.y() < 0) EXPECT_NEAR(mid.bottom(), before.bottom(), 1.0);
        else if (c.delta.y() > 0) EXPECT_NEAR(mid.top(), before.top(), 1.0);
        EXPECT_EQ(sized.count(), 0) << "松手才存";
        const QPointF g = f.ov.mapToGlobal(grab) ;
        mouse(&f.ov, QEvent::MouseButtonRelease, grab, Qt::LeftButton, {}, g);
        ASSERT_EQ(sized.count(), 1);
        ASSERT_EQ(placed.count(), 1);
        EXPECT_EQ(f.ov.userSize(), mid.size().toSize());
        pump(80);   // 松手后窗口收紧、按位置比例重新落位，卡片不能挪
        const QRectF after = globalCard(f.ov);
        EXPECT_NEAR(after.left(), mid.left(), 1.0);
        EXPECT_NEAR(after.top(), mid.top(), 1.0);
        EXPECT_NEAR(after.width(), mid.width(), 0.5);
        const QRect geo = f.ov.screen()->availableGeometry();
        const QPointF expected = CaptionPlacement::fromCardCenter(geo, f.ov.userSize(), mid.center());
        EXPECT_NEAR(f.ov.placement().x(), expected.x(), 0.01);
        EXPECT_NEAR(f.ov.placement().y(), expected.y(), 0.01);
    }
}

TEST(OverlayResize, TheSmallCardCanBeEnlargedByDraggingASingleEdge) {
    OverlayFixture f;
    f.hover();
    const QRectF pill = globalCard(f.ov);
    dragCard(f.ov, QPointF(f.ov.cardRect().center().x(), f.ov.cardRect().bottom() - 30 * 0.7 - 15), QPointF(0, -200));   // 胶囊缩小画着时内侧的上边
    ASSERT_FALSE(f.ov.isEnlarged()) << "按在胶囊中间不是拖边";
    const double s = 0.7;
    const QPointF topEdge(f.ov.cardRect().center().x(), f.ov.cardRect().center().y() - f.ov.cardRect().height() * s / 2 + 2);
    dragCard(f.ov, topEdge, QPointF(0, -220));
    ASSERT_TRUE(f.ov.isEnlarged());
    EXPECT_EQ(f.ov.userSize().height(), 42 + 220);   // 胶囊画出来只有 0.7 倍高
    EXPECT_GE(f.ov.userSize().width(), LiveOverlay::kMinEnlargedW);
    EXPECT_NEAR(globalCard(f.ov).bottom(), pill.center().y() + 21, 1.0);
}

TEST(OverlayResize, ShrinkingBelowTheMinimumSnapsBackToTheAutomaticCard) {
    OverlayFixture f;
    f.ov.setUserSize(QSize(420, 320));
    pump(60);
    f.hover();
    SignalCount sized(&f.ov, &LiveOverlay::userSizeChanged);
    SignalCount placed(&f.ov, &LiveOverlay::placementChanged);
    const QRectF c = f.ov.cardRect();
    dragCard(f.ov, QPointF(c.left() + 2, c.center().y()), QPointF(150, 0));   // 270 < 320
    EXPECT_FALSE(f.ov.isEnlarged());
    EXPECT_EQ(f.ov.userSize(), QSize());
    EXPECT_EQ(sized.count(), 1);
    EXPECT_EQ(placed.count(), 0) << "弹回时位置不改";
    EXPECT_NEAR(f.ov.cardRect().width(), 120, 0.5);
    EXPECT_NEAR(f.ov.cardRect().height(), 60, 0.5);
}

TEST(OverlayResize, ClickingAnEdgeWithoutDraggingChangesNothing) {
    OverlayFixture f;
    f.ov.setUserSize(QSize(420, 320));
    pump(60);
    f.hover();
    SignalCount sized(&f.ov, &LiveOverlay::userSizeChanged);
    const QRectF before = globalCard(f.ov);
    click(&f.ov, QPointF(f.ov.cardRect().left() + 2, f.ov.cardRect().center().y()));
    EXPECT_EQ(sized.count(), 0);
    EXPECT_EQ(globalCard(f.ov), before);
}

TEST(OverlayResize, DoubleClickOnTheGripOrAnEdgeReturnsToTheAutomaticSize) {
    for (const bool onGrip : { true, false }) {
        OverlayFixture f;
        f.ov.setUserSize(QSize(420, 320));
        pump(60);
        f.hover();
        SignalCount sized(&f.ov, &LiveOverlay::userSizeChanged);
        const QPointF at = onGrip ? f.ov.dragButtonRect().center()
                                  : QPointF(f.ov.cardRect().left() + 2, f.ov.cardRect().center().y());
        mouse(&f.ov, QEvent::MouseButtonDblClick, at, Qt::LeftButton, {}, f.ov.mapToGlobal(at));
        EXPECT_FALSE(f.ov.isEnlarged()) << onGrip;
        EXPECT_EQ(sized.count(), 1) << onGrip;
    }
}

TEST(OverlayResize, SavedSizeIsRestoredAndClampedToTheScreen) {
    TempConfig cfg;
    FloatingWindow::saveSize(QStringLiteral("LiveOverlay"), QSize(5000, 5000));
    ASSERT_EQ(FloatingWindow::loadSize(QStringLiteral("LiveOverlay")), QSize(5000, 5000));
    LiveOverlay ov;
    ov.setUserSize(*FloatingWindow::loadSize(QStringLiteral("LiveOverlay")));
    ov.setListening();
    ov.showOnScreen();
    pump(80);
    const QRect geo = ov.screen()->availableGeometry();
    const QRectF card = globalCard(ov);
    EXPECT_TRUE(QRectF(geo).contains(card));
    EXPECT_GT(card.width(), geo.width() * 0.8);
    EXPECT_EQ(ov.userSize(), QSize(5000, 5000)) << "换回大屏幕时还是原来想要的大小";
    FloatingWindow::clearSize(QStringLiteral("LiveOverlay"));
    EXPECT_FALSE(FloatingWindow::loadSize(QStringLiteral("LiveOverlay")));
    ov.setUserSize(QSize(100, 100));
    EXPECT_FALSE(ov.isEnlarged());
}

TEST(OverlayResize, TheResizeZoneIsInsideTheInputMask) {
    OverlayFixture f;
    f.ov.setUserSize(QSize(420, 320));
    pump(80);
    f.hover();
    const QRect c = f.ov.cardRect().toRect();
    for (const QPoint& p : { c.topLeft() + QPoint(2, 2), c.bottomRight() - QPoint(2, 2), QPoint(c.left() + 2, c.center().y()) })
        EXPECT_TRUE(f.ov.mask().contains(p)) << p.x() << "," << p.y();
}

TEST(OverlayResize, DraggingTheEnlargedCardByItsGripMovesItAndKeepsTheSize) {
    OverlayFixture f;
    f.ov.setPlacement(QPointF(0.5, 0.5));
    f.ov.setUserSize(QSize(420, 320));
    pump(80);
    f.hover();
    SignalCount placed(&f.ov, &LiveOverlay::placementChanged);
    const QRectF before = globalCard(f.ov);
    dragCard(f.ov, f.ov.dragButtonRect().center(), QPointF(-40, -30));
    pump(60);
    EXPECT_EQ(placed.count(), 1);
    EXPECT_NEAR(globalCard(f.ov).left(), before.left() - 40, 2);
    EXPECT_NEAR(globalCard(f.ov).top(), before.top() - 30, 2);
    EXPECT_EQ(globalCard(f.ov).size(), before.size());
}

TEST(OverlayHistory, ListsTheSameRowsAsThePageModelAndFollowsAtTheBottom) {
    HistoryFixture f;
    ASSERT_NE(f.list(), nullptr);
    EXPECT_TRUE(f.list()->isVisible());
    EXPECT_EQ(f.list()->model(), &f.model);
    EXPECT_TRUE(f.ov.cardRect().toAlignedRect().contains(f.list()->geometry()));
    ASSERT_GT(f.bar()->maximum(), 0);
    EXPECT_TRUE(f.atBottom());
    f.model.addPending(1000, QStringLiteral("a new sentence that is still waiting"));
    pump(30);
    EXPECT_TRUE(f.atBottom());
    f.model.completePending(1000, QStringLiteral("a new sentence that is still waiting"),
                            QStringLiteral("很长的译文很长的译文很长的译文很长的译文很长的译文很长的译文很长的译文很长的译文很长的译文很长的译文很长的译文很长的译文"));
    pump(30);
    EXPECT_TRUE(f.atBottom()) << "译文让行变高后仍贴底";
    EXPECT_EQ(f.list()->model()->rowCount(), 41);
    const QModelIndex last = f.model.index(40);
    EXPECT_LE(f.list()->visualRect(last).bottom(), f.list()->viewport()->height());
}

TEST(OverlayHistory, ScrolledUpItStaysExactlyThere) {
    HistoryFixture f(0);
    for (int i = 0; i < 40; ++i) f.model.addPending(quint64(i), QStringLiteral("sentence %1 waiting for its translation").arg(i));
    pump(30);
    f.bar()->setValue(f.bar()->maximum() / 2);
    pump(30);
    const auto before = f.top();
    const QString longText(120, QChar(0x8bd1));
    // 眼前这一行上面的句子补上了长译文：滚动值得跟着变，看到的内容不动
    for (int i = 0; i < 8; ++i) f.model.completePending(quint64(i), {}, longText);
    pump(30);
    EXPECT_EQ(f.top(), before) << "上面的行变高";
    for (int i = 30; i < 40; ++i) f.model.completePending(quint64(i), {}, longText);
    f.model.add(QStringLiteral("another one"));
    pump(30);
    EXPECT_EQ(f.top(), before) << "下面来新句子";
    // 改宽度：顶上还是那一行
    f.ov.setUserSize(QSize(560, 320));
    pump(60);
    EXPECT_EQ(f.top().first, before.first);
    EXPECT_EQ(f.top().second, before.second);
    f.ov.setUserSize(QSize(420, 420));
    pump(60);
    EXPECT_EQ(f.top().first, before.first);
}

TEST(OverlayHistory, RowsArrivingWhileHiddenDoNotMoveTheReadingPosition) {
    HistoryFixture f;
    f.bar()->setValue(f.bar()->maximum() / 2);
    pump(30);
    const auto before = f.top();
    f.ov.hide();
    for (int i = 0; i < 5; ++i) f.model.add(QStringLiteral("while hidden %1").arg(i));
    f.ov.showOnScreen();
    pump(60);
    EXPECT_EQ(f.top(), before);
    f.bar()->setValue(f.bar()->maximum());
    f.ov.hide();
    for (int i = 0; i < 5; ++i) f.model.add(QStringLiteral("hidden again %1").arg(i));
    f.ov.showOnScreen();
    pump(60);
    EXPECT_TRUE(f.atBottom());
}

TEST(OverlayHistory, WheelScrollsAndClickingARowDoesNotJump) {
    HistoryFixture f;
    const int bottom = f.bar()->value();
    QWheelEvent wheel(QPointF(50, 50), f.list()->viewport()->mapToGlobal(QPointF(50, 50)), QPoint(), QPoint(0, 240),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(f.list()->viewport(), &wheel);
    pump(30);
    EXPECT_LT(f.bar()->value(), bottom);
    const int here = f.bar()->value();
    click(f.list()->viewport(), QPointF(40, 1));   // 半露出来的那一行
    pump(30);
    EXPECT_EQ(f.bar()->value(), here);
    f.model.add(QStringLiteral("new"));
    pump(30);
    EXPECT_EQ(f.bar()->value(), here);
}

TEST(OverlayHistory, ShrinkingBackDetachesTheListAndAModelSwapFollowsTheBottom) {
    HistoryFixture f;
    f.ov.setUserSize(QSize());
    EXPECT_FALSE(f.list()->isVisible());
    EXPECT_EQ(f.list()->model(), nullptr);
    f.ov.setUserSize(QSize(420, 320));
    pump(60);
    f.bar()->setValue(0);
    TranscriptLineModel other;
    for (int i = 0; i < 30; ++i) other.add(QStringLiteral("other %1").arg(i));
    f.ov.setHistoryModel(&other);
    pump(30);
    EXPECT_EQ(f.list()->model(), &other);
    EXPECT_TRUE(f.atBottom());
    other.clear();
    other.add(QStringLiteral("after clear"));
    pump(30);
    EXPECT_EQ(f.list()->model()->rowCount(), 1);
}

TEST(OverlayHistory, ListRowsAreAsTallAsTheirCaptionSizedText) {
    HistoryFixture f(3);
    const int small = f.list()->visualRect(f.model.index(0)).height();
    f.ov.setCaptionFontSize(24);
    pump(60);
    EXPECT_GT(f.list()->visualRect(f.model.index(0)).height(), small * 3 / 2);
    EXPECT_NEAR(f.list()->font().pointSizeF(), 24, 0.1);
}

// 紧凑样式自己断行：量出的高度要和 Qt 的自动换行对得上，画出来的字不能出行
TEST(OverlayHistory, CompactRowsMatchQtWrappingAndStayInsideTheirRect) {
    QListView view;
    TranscriptLineModel model;
    const QStringList samples = {
        "short", "We found that the overlay could not be resized, so long conversations were lost as soon as the next sentence arrived.",
        QString::fromUtf8("我们发现悬浮窗不能调整大小，所以下一句一到，前面很长的对话就看不到了。"),
        "https://example.com/a/very/long/address/without/any/space/in/it/that/must/be/cut/somewhere/because/it/never/fits",
        QString::fromUtf8("mixed 中英混排 text with CJK 字符 and English words together, twice over 中英混排") };
    for (const QString& s : samples) model.add(s);
    auto* delegate = new TranscriptLineDelegate(&view);
    delegate->setStacked(true);
    QPalette palette;
    palette.setColor(QPalette::Text, Qt::black);
    palette.setColor(QPalette::PlaceholderText, Qt::transparent);   // 分隔线不画，只看字
    delegate->setCompact(palette);
    view.setModel(&model);
    const QFontMetrics fm = view.fontMetrics();
    for (const int width : { 180, 320, 517, 900 }) {
        view.setFixedSize(width + view.frameWidth() * 2, 400);
        view.viewport()->resize(width, 400);
        for (int row = 0; row < samples.size(); ++row) {
            SCOPED_TRACE(QString("width %1 row %2").arg(width).arg(row).toStdString());
            QStyleOptionViewItem opt;
            opt.rect = QRect(QPoint(0, 0), delegate->sizeHint(opt, model.index(row)));
            const QRect text = delegate->sideRect(opt.rect, false, model.index(row));
            const int flags = Qt::TextWordWrap | (samples[row].startsWith("http") ? int(Qt::TextWrapAnywhere) : 0);
            const int qt = fm.boundingRect(QRect(0, 0, text.width(), INT_MAX), flags, samples[row]).height();
            EXPECT_GE(text.height(), qt - 2) << "行太矮会盖到下一句";
            EXPECT_LE(text.height(), qt + fm.height() + 6);
            QImage image(opt.rect.width() + 60, opt.rect.height() + 60, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            delegate->paint(&painter, opt, model.index(row));
            painter.end();
            int outside = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (!opt.rect.contains(x, y) && image.pixelColor(x, y).lightness() < 200) ++outside;
            EXPECT_EQ(outside, 0);
        }
    }
}

TEST(OverlayHistory, EnlargedOverlayIgnoresEveryHideRequestExceptTheHideButton) {
    OverlayFixture f;
    f.ov.setUserSize(QSize(420, 320));
    pump(60);
    f.ov.hideOverlay();                 // Idle / Error 走的都是这里
    EXPECT_TRUE(f.ov.isVisible());
    f.ov.setHideHeld(true);
    f.ov.hideOverlay();
    f.ov.setHideHeld(false);
    pump(50);
    EXPECT_TRUE(f.ov.isVisible());
    f.ov.hideTimerStart();
    pump(4300);                         // 闲置倒计时 4 秒
    EXPECT_TRUE(f.ov.isVisible());
    // 回到小卡片后按平常的倒计时收起
    f.ov.setUserSize(QSize());
    EXPECT_TRUE(f.ov.isVisible());
    pumpUntil([&] { return !f.ov.isVisible(); }, 5000);
    EXPECT_FALSE(f.ov.isVisible());
    f.ov.setUserSize(QSize(420, 320));
    f.ov.showOnScreen();
    pump(60);
    f.hover();
    click(&f.ov, f.ov.hideButtonRect().center());
    EXPECT_FALSE(f.ov.isVisible());
}

TEST(OverlayButtons, PauseButtonPausesAndSitsAfterHideAndGrip) {
    for (const bool enlarged : { false, true }) {
        OverlayFixture f;
        if (enlarged) f.ov.setUserSize(QSize(420, 320));
        pump(60);
        f.hover();
        SignalCount spy(&f.ov, &LiveOverlay::pauseClicked);
        const QRectF hide = f.ov.hideButtonRect(), drag = f.ov.dragButtonRect(), pause = f.ov.pauseButtonRect();
        EXPECT_GE(pause.top(), hide.bottom()) << enlarged;
        if (enlarged) EXPECT_GE(pause.top(), drag.bottom());
        EXPECT_TRUE(f.ov.mask().contains(pause.toAlignedRect()));
        click(&f.ov, pause.center());
        EXPECT_EQ(spy.count(), 1) << enlarged;
        click(&f.ov, f.ov.cardRect().center());
        EXPECT_EQ(spy.count(), 1) << "点卡片不再暂停";
        f.ov.setPauseEnabled(false);
        click(&f.ov, f.ov.pauseButtonRect().center());
        EXPECT_EQ(spy.count(), 1) << "没在录音时点了没反应";
    }
}

TEST(OverlayButtons, NothingInTheOverlayCanTakeFocus) {
    HistoryFixture f;
    EXPECT_TRUE(f.ov.windowFlags() & Qt::WindowDoesNotAcceptFocus);
    EXPECT_TRUE(f.ov.testAttribute(Qt::WA_ShowWithoutActivating));
    EXPECT_EQ(f.ov.focusPolicy(), Qt::NoFocus);
    for (QWidget* w : f.ov.findChildren<QWidget*>()) EXPECT_EQ(w->focusPolicy(), Qt::NoFocus) << w->metaObject()->className() << " " << w->objectName().toStdString();
}

TEST(OverlayResize, SnippetBarTakesTheOtherSideWhenThePreferredOneHasNoRoom) {
    const QRect screen(0, 0, 1000, 800);
    const QRect tallAtBottom(100, 100, 400, 675);   // 下面只剩 25
    EXPECT_FALSE(CaptionPlacement::anchorBelow(screen, tallAtBottom, 44, 8, true));
    const QRect tallAtTop(100, 25, 400, 675);
    EXPECT_TRUE(CaptionPlacement::anchorBelow(screen, tallAtTop, 44, 8, false));
    const QRect pill(400, 700, 120, 60);
    EXPECT_FALSE(CaptionPlacement::anchorBelow(screen, pill, 44, 8, false));
    EXPECT_TRUE(CaptionPlacement::anchorBelow(screen, QRect(400, 300, 120, 60), 44, 8, true));
}

TEST(OverlayResize, TallestCardAlwaysLeavesRoomForTheSnippetBarOnOneSide) {
    for (const double y : { 0.0, 0.25, 0.5, 0.75, 1.0 }) {
        OverlayFixture f;
        f.ov.setPlacement(QPointF(0.5, y));
        f.ov.setUserSize(QSize(600, 5000));
        pump(60);
        const QRect geo = f.ov.screen()->availableGeometry();
        const QRect card = globalCard(f.ov).toAlignedRect();
        const int need = UiFont::px(28) + 16 + 8;
        EXPECT_TRUE(card.top() - geo.top() >= need || geo.bottom() - card.bottom() >= need) << y;
    }
}

// ---------- 悬浮窗：暂停与录音结束 ----------
namespace {
// 卡片底部那排电平点里有彩色（在听 / 转录 / 加载）还是只有灰色（暂停 / 静止）
int colouredPixels(LiveOverlay& ov) {
    const QImage image = ov.grab().toImage();
    const QRectF c = ov.cardRect();
    int n = 0;
    for (int y = int(c.bottom()) - 26; y < int(c.bottom()) - 12; ++y)
        for (int x = int(c.left()) + 18; x < int(c.right()) - 18; ++x)
            if (image.pixelColor(x, y).hsvSaturation() > 90) ++n;
    return n;
}
// 暂停按钮上画的更像哪个图标
QString pauseButtonIcon(LiveOverlay& ov) {
    const QImage image = ov.grab().toImage();
    const QRectF r = ov.pauseButtonRect();
    const QPoint at = (r.center() - QPointF(7, 7)).toPoint();
    const int background = image.pixelColor(r.center().toPoint() - QPoint(9, 9)).lightness();
    const auto distance = [&](const QString& name) {
        const QImage icon = ToolIcon::render(name, Qt::white, 14);
        double sum = 0, peak = 1;
        for (int y = 0; y < 14; ++y)
            for (int x = 0; x < 14; ++x) peak = std::max<double>(peak, std::abs(image.pixelColor(at + QPoint(x, y)).lightness() - background));
        for (int y = 0; y < 14; ++y)
            for (int x = 0; x < 14; ++x)
                sum += std::abs(std::abs(image.pixelColor(at + QPoint(x, y)).lightness() - background) / peak - icon.pixelColor(x, y).alphaF());
        return sum;
    };
    return distance(":/overlay_play") < distance(":/overlay_pause") ? "play" : "pause";
}
QString pauseTooltip(LiveOverlay& ov) {
    QToolTip::hideText();
    const QPoint p = ov.pauseButtonRect().center().toPoint();
    QHelpEvent e(QEvent::ToolTip, p, ov.mapToGlobal(p));
    QApplication::sendEvent(&ov, &e);
    return QToolTip::text();
}
} // namespace

TEST(OverlayPause, StaysPausedWhateverTheWorkflowDoes) {
    for (const bool enlarged : { false, true }) {
        SCOPED_TRACE(enlarged);
        OverlayFixture f;
        if (enlarged) f.ov.setUserSize(QSize(420, 320));
        f.ov.setPaused();
        f.ov.setTranscribe();   // 暂停前那句开始识别
        EXPECT_EQ(f.ov.state(), LiveOverlay::Paused);
        f.ov.setListening();    // 识别完回到录音状态
        EXPECT_EQ(f.ov.state(), LiveOverlay::Paused);
        f.ov.onVoiceStarted();
        EXPECT_EQ(f.ov.state(), LiveOverlay::Paused);
        f.hover();
        EXPECT_EQ(pauseButtonIcon(f.ov), "play");
        EXPECT_EQ(pauseTooltip(f.ov), "Resume");
        f.ov.setPaused(false);
        EXPECT_EQ(f.ov.state(), LiveOverlay::Listening);
        pump(30);
        EXPECT_EQ(pauseButtonIcon(f.ov), "pause");
        EXPECT_EQ(pauseTooltip(f.ov), "Pause");
        f.ov.setPaused();
        f.ov.setLoading();      // 新一轮录音
        EXPECT_EQ(f.ov.state(), LiveOverlay::Loading);
    }
}

TEST(OverlayPause, DoesNotHideItselfWhilePausedAndHidesOnceTheRecordingEnded) {
    OverlayFixture f;
    f.ov.setUserSize(QSize(420, 320));
    f.ov.setPaused();
    f.ov.setUserSize(QSize());
    f.ov.setListening();
    f.ov.hideTimerStart();
    pump(4300);
    EXPECT_TRUE(f.ov.isVisible());
    // 放大、暂停、停止，再缩回小卡片
    f.ov.setUserSize(QSize(420, 320));
    f.ov.endRecording();
    f.ov.setResting();      // 停止时指令条还开着
    f.ov.hideOverlay();
    f.ov.setUserSize(QSize());
    EXPECT_TRUE(pumpUntil([&] { return !f.ov.isVisible(); }, 5000));
}

TEST(OverlayPause, EnlargedLooksAtRestAfterTheRecordingEnded) {
    for (const auto state : { &LiveOverlay::setListening, &LiveOverlay::setTranscribe, &LiveOverlay::setLoading }) {
        OverlayFixture f;
        f.ov.setUserSize(QSize(420, 320));
        (f.ov.*state)();
        pump(700);
        EXPECT_GT(colouredPixels(f.ov), 0);
        f.ov.endRecording();
        EXPECT_EQ(f.ov.state(), LiveOverlay::Resting);
        pump(700);
        EXPECT_EQ(colouredPixels(f.ov), 0);
        f.ov.onVoiceStarted();   // 停止后才从断句线程排队过来的
        EXPECT_EQ(f.ov.state(), LiveOverlay::Resting);
        f.ov.setListening();
        EXPECT_EQ(f.ov.state(), LiveOverlay::Listening);
    }
    OverlayFixture small;
    small.ov.setTranscribe();
    small.ov.endRecording();
    EXPECT_EQ(small.ov.state(), LiveOverlay::Transcribe) << "小卡片收起前样子不变";
}

// ---------- 悬浮窗：历史列表 ----------
TEST(OverlayHistory, ReachingTheEndByResizingTurnsFollowingOnAgain) {
    for (const int height : { 250, 500, 2000 }) {
        SCOPED_TRACE(height);
        HistoryFixture f(8, QSize(420, 220));
        f.bar()->setValue(f.bar()->maximum() - 20);
        pump(30);
        f.ov.setUserSize(QSize(420, height));
        pump(60);
        ASSERT_TRUE(f.atBottom());
        for (int i = 0; i < 40; ++i) f.model.add(QStringLiteral("new one"));
        pump(30);
        EXPECT_TRUE(f.atBottom());
    }
}

TEST(OverlayHistory, ChangingTheCaptionSizeKeepsTheReadingPosition) {
    for (const double fraction : { 0.3, 0.5, 0.7 }) {
        SCOPED_TRACE(fraction);
        HistoryFixture f;
        f.ov.setCaptionFontSize(24);
        pump(60);
        f.bar()->setValue(int(f.bar()->maximum() * fraction));
        pump(30);
        const QString before = f.top().first;
        for (const int pt : { 12, 20, 9 }) {
            f.ov.setCaptionFontSize(pt);
            pump(60);
            EXPECT_EQ(f.top().first, before) << pt;
            EXPECT_FALSE(f.atBottom()) << pt;
        }
    }
}

TEST(OverlayHistory, RowsShrinkingAboveTheReaderDoNotMoveTheReadingPosition) {
    HistoryFixture f(0);
    const QString longText(400, QChar(0x8bd1));
    for (int i = 0; i < 30; ++i) f.model.add(QStringLiteral("sentence %1").arg(i), QTime(10, 0), i < 20 ? longText : QString());
    pump(30);
    f.bar()->setValue(f.bar()->maximum() - 60);
    pump(30);
    const auto before = f.top();
    for (int i = 0; i < 20; ++i) f.model.setTranslation(i, {});
    pump(30);
    EXPECT_EQ(f.top().first, before.first);
}

TEST(OverlayHistory, AReloadedTranscriptFollowsTheEnd) {
    HistoryFixture f;
    f.bar()->setValue(f.bar()->maximum() / 2);
    pump(30);
    f.model.restore(f.model.serialize());
    pump(30);
    EXPECT_TRUE(f.atBottom());
}

TEST(OverlayHistory, ThemeChangeReachesTheList) {
    HistoryFixture f(20);
    f.ov.setTheme(LiveOverlay::Theme::Light);
    pump(60);
    const QImage image = f.ov.grab(f.list()->geometry().adjusted(0, 0, -12, 0)).toImage();
    int dark = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (image.pixelColor(x, y).lightness() < 80) ++dark;
    EXPECT_GT(dark, 100) << "浅色卡片上要是深色字";
}

TEST(OverlayHistory, ScrollBarHasNoContextMenu) {
    HistoryFixture f;
    EXPECT_EQ(f.bar()->contextMenuPolicy(), Qt::NoContextMenu);
}

TEST(OverlayHistory, StripShowsOnlyTextWithoutARow) {
    HistoryFixture f(3);
    const auto stripInk = [&f]() {
        const QRectF c = f.ov.cardRect();
        const int top = f.list()->geometry().bottom() + 7;   // 分隔线以下
        const QImage image = f.ov.grab(QRect(int(c.left()) + 18, top, int(c.width()) - 36, int(c.bottom()) - 26 - top)).toImage();
        int n = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (image.pixelColor(x, y).lightness() > 90) ++n;
        return n;
    };
    f.caption.setSpeaking(true);
    f.caption.setPartial(f.caption.epoch(), "words still being said");
    pump(200);
    EXPECT_GT(f.cardBottomGap(), 40) << "字幕开着时列表下面留两行";
    EXPECT_GT(stripInk(), 0);
    f.caption.onUtteranceReady(1);
    f.caption.onTranscribed(1, "words still being said");
    f.caption.markRow(1);
    pump(200);
    ASSERT_FALSE(f.caption.plainText().isEmpty()) << "小卡片字幕还留着这一句";
    EXPECT_EQ(stripInk(), 0);
}

TEST(OverlayHistory, SentenceCacheIsBoundedAndDroppedWithTheTranscript) {
    HistoryFixture f(5);
    auto* delegate = static_cast<TranscriptLineDelegate*>(f.list()->itemDelegate());
    EXPECT_GT(delegate->cachedTexts(), 0);
    for (int i = 0; i <= TranscriptLineDelegate::kMaxCachedTexts; ++i) delegate->wrap(QString::number(i), 200);
    EXPECT_LE(delegate->cachedTexts(), TranscriptLineDelegate::kMaxCachedTexts);
    f.model.clear();
    EXPECT_EQ(delegate->cachedTexts(), 0);
}

TEST(TranscriptLineDelegateTest, RememberedRowHeightFollowsWidthFontAndText) {
    TranscriptLineModel model;
    model.add(QString("a sentence long enough to wrap when the window gets narrow ").repeated(4));
    const auto height = [&](QListView& view, const TranscriptLineDelegate& d) { return d.sizeHint({}, model.index(0, 0)).height(); };
    const auto fresh = [&](QListView& view) { TranscriptLineDelegate d(&view); return height(view, d); };
    QListView view;
    view.setModel(&model);
    view.resize(700, 400);
    view.show();
    pump(20);
    TranscriptLineDelegate kept(&view);
    const int wide = height(view, kept);
    EXPECT_EQ(height(view, kept), wide);
    view.resize(260, 400);
    pump(20);
    EXPECT_GT(height(view, kept), wide);
    EXPECT_EQ(height(view, kept), fresh(view));
    QFont font = view.font();
    font.setPixelSize(30);
    view.setFont(font);
    const int narrow = height(view, kept);
    EXPECT_EQ(narrow, fresh(view));
    model.setText(0, "short");
    EXPECT_LT(height(view, kept), narrow);
}

TEST(TranscriptLineDelegateTest, TagSpaceFollowsTheFont) {
    TranscriptLineModel model;
    model.add("tagged", QTime::currentTime(), {}, {}, "en");
    QListView view;
    view.setModel(&model);
    view.resize(700, 400);
    TranscriptLineDelegate kept(&view);
    const auto left = [&](const TranscriptLineDelegate& d) { return d.sideRect(QRect(0, 0, 700, 60), false, model.index(0, 0)).left(); };
    const int small = left(kept);
    EXPECT_EQ(left(kept), small);
    QFont font = view.font();
    font.setPixelSize(40);
    view.setFont(font);
    EXPECT_GT(left(kept), small);
    TranscriptLineDelegate fresh(&view);
    EXPECT_EQ(left(kept), left(fresh));
}

TEST(OverlayHistory, LineSeparatorsAndTabsDoNotReachTheRows) {
    TranscriptLineModel model;
    for (const ushort c : { 0x2028, 0x2029, 0x0085, 0x000B, 0x000C, 0x0009 }) {
        model.add(QStringLiteral("one") + QChar(c) + "two");
        EXPECT_EQ(model.textAt(model.rowCount() - 1), "one two") << c;
    }
    model.restore(QString::fromUtf8("[10:00:00] one\xe2\x80\xa8two"));
    EXPECT_EQ(model.textAt(0), "one two");
}

TEST(OverlayHistory, CompactRowsNeverCutAGraphemeOrGrowWiderThanTheRow) {
    QListView view;
    view.ensurePolished();
    TranscriptLineDelegate delegate(&view);
    delegate.setCompact(QPalette());
    const QFontMetricsF fm(view.font());
    const QStringList clusters = { QString::fromUtf8("e\xcc\x81"), QString::fromUtf8("\xf0\x9f\x98\x80"),
                                   QString::fromUtf8("\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7"),
                                   QString::fromUtf8("\xf0\x9f\x87\xa8\xf0\x9f\x87\xb3") };
    for (const QString& cluster : clusters) {
        const QString word = cluster.repeated(30);
        for (const int width : { 1, 40, 57, 101 })   // 1：比一个表情还窄
            for (const auto& line : delegate.wrap(word, width)) {
                EXPECT_EQ(line.start % cluster.size(), 0) << width;
                EXPECT_EQ(line.length % cluster.size(), 0) << width;
            }
    }
    for (const char* sample : { "他说——这样——不行——真的——不行——我们——换一个——办法——吧——好——的——",
                                "mixed 中英混排 text——with CJK——字符 and English——words 中文——English——中文 together" }) {
        const QString text = QString::fromUtf8(sample);
        for (int width = 60; width < 520; ++width) {
            int covered = 0;
            for (const auto& line : delegate.wrap(text, width)) {
                EXPECT_EQ(line.start, covered);
                covered += line.length;
                EXPECT_LE(fm.horizontalAdvance(text.mid(line.start, line.length).trimmed()), width) << width;
            }
            EXPECT_EQ(covered, text.size());
        }
    }
}

// ---------- 悬浮窗：改尺寸 ----------
TEST(OverlayResize, DraggingOneEdgeOnASmallerScreenKeepsTheOtherStoredDimension) {
    for (const bool vertical : { true, false }) {
        OverlayFixture f;
        f.ov.setPlacement(QPointF(0.5, 0.5));
        const QSize stored = vertical ? QSize(5000, 300) : QSize(400, 5000);
        f.ov.setUserSize(stored);
        pump(60);
        f.hover();
        const QRectF c = f.ov.cardRect();
        if (vertical) dragCard(f.ov, QPointF(c.center().x(), c.bottom() - 2), QPointF(0, 40));
        else dragCard(f.ov, QPointF(c.right() - 2, c.center().y()), QPointF(40, 0));
        EXPECT_EQ(f.ov.userSize(), vertical ? QSize(5000, 340) : QSize(440, 5000));
    }
}

TEST(OverlayResize, DraggingAnEdgeOfThePillStartsFromWhatIsPainted) {
    OverlayFixture f;
    f.hover();
    const QRectF full = globalCard(f.ov);   // 120x60，胶囊画成 0.7 倍
    const QRectF c = f.ov.cardRect();
    const QPointF grab(c.center().x() + c.width() * 0.35 - 2, c.center().y());
    dragCard(f.ov, grab, QPointF(5, 0), false);
    const QRectF now = globalCard(f.ov);
    EXPECT_NEAR(now.width(), 84 + 5, 1);
    EXPECT_NEAR(now.height(), 42, 1);
    EXPECT_NEAR(now.left(), full.center().x() - 42, 1);
    EXPECT_NEAR(now.center().y(), full.center().y(), 1);
    mouse(&f.ov, QEvent::MouseButtonRelease, grab, Qt::LeftButton, {}, f.ov.mapToGlobal(grab));
    EXPECT_FALSE(f.ov.isEnlarged());
}

TEST(OverlayResize, SidewaysDragOfATopPlacedPillKeepsItsTop) {
    OverlayFixture f;
    f.ov.setPlacement(QPointF(0.5, 0.0));
    pump(60);
    f.hover();
    const double top = globalCard(f.ov).center().y() - 21;
    const QRectF c = f.ov.cardRect();
    dragCard(f.ov, QPointF(c.center().x() + c.width() * 0.35 - 2, c.center().y()), QPointF(300, 0), false);
    EXPECT_NEAR(globalCard(f.ov).height(), 300, 1);
    EXPECT_NEAR(globalCard(f.ov).top(), top, 1);
}

TEST(OverlayResize, MovingAFewPixelsOnAnEdgeIsStillAClick) {
    OverlayFixture f;
    f.ov.setUserSize(QSize(420, 320));
    pump(60);
    f.hover();
    SignalCount sized(&f.ov, &LiveOverlay::userSizeChanged);
    dragCard(f.ov, QPointF(f.ov.cardRect().left() + 2, f.ov.cardRect().center().y()), QPointF(-3, 0));
    EXPECT_EQ(sized.count(), 0);
    EXPECT_EQ(f.ov.userSize(), QSize(420, 320));
}

TEST(OverlayResize, EnlargedCardIsClampedAgainWhenTheScreenChanges) {
    OverlayFixture f;
    f.ov.setUserSize(QSize(600, 500));
    pump(60);
    QScreen* screen = f.ov.screen();
    const QRect geometry = screen->geometry(), available = screen->availableGeometry();
    QWindowSystemInterface::handleScreenGeometryChange(screen, QRect(0, 0, 520, 420), QRect(0, 0, 520, 420));
    const bool shrunk = pumpUntil([&] { return f.ov.cardRect().width() < 521 && f.ov.cardRect().height() < 421; }, 2000);
    QWindowSystemInterface::handleScreenGeometryChange(screen, geometry, available);
    pump(100);
    EXPECT_TRUE(shrunk);
    EXPECT_EQ(f.ov.userSize(), QSize(600, 500));
}

// ---------- 三个页面在横条面板与设置窗口之间来回借用 ----------
TEST(SharedPages, BorrowedBackAndForthKeepsInstancesAndOrder) {
    TempConfig cfg;
    ExpandPanel panel;
    LiveTranscriptWidget* live = new LiveTranscriptWidget;
    QWidget* dict = new QWidget;
    QWidget* file = new QWidget;
    QPointer<QWidget> pl(live), pd(dict), pf(file);
    panel.setPages(live, dict, file);
    live->appendUtterance("kept across moves");

    QTabWidget settings;   // 代替设置窗口的标签页
    for (int round = 0; round < 3; ++round) {
        panel.releaseSharedPages();
        settings.addTab(live, "live");
        settings.addTab(dict, "dict");
        settings.addTab(file, "file");
        ASSERT_EQ(settings.count(), 3);
        ASSERT_TRUE(pl && pd && pf);                  // 借走期间页面没被销毁

        settings.removeTab(settings.indexOf(live));
        settings.removeTab(settings.indexOf(dict));
        settings.removeTab(settings.indexOf(file));
        panel.takeBackSharedPages(live, dict, file);
        ASSERT_TRUE(pl && pd && pf);
        auto* tabs = panel.findChild<QTabWidget*>();
        ASSERT_NE(tabs, nullptr);
        ASSERT_EQ(tabs->count(), 3);
        EXPECT_EQ(tabs->widget(0), live);             // 顺序：实时转录、词典、文件转录
        EXPECT_EQ(tabs->widget(1), dict);
        EXPECT_EQ(tabs->widget(2), file);
    }
    auto* list = live->findChild<QListView*>("live_transcript_list");
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->model()->rowCount(), 1);          // 稿子状态留在实例里
}


// 滚动区曾经包住整个 QTabWidget：往下滚时标签栏跟着滚走，借来的实时转录页还得靠钉高度补救。
// 现在滚动区只能放在各页里面，标签栏本身永远不在滚动区内。
TEST(SettingsWindowLayout, TabBarStaysOutsideScrollAreas) {
    QFile file(QStringLiteral(IME_AUDIO_TEST_DATA_DIR "/../../src/app/MainWin.ui"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly)) << file.fileName().toStdString();

    // 记录每个 <widget> 的 class / name，遇到 tabWidget 时检查祖先链
    QXmlStreamReader xml(&file);
    QStringList classStack;
    QStringList scrolledPages;
    bool foundTabs = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == QLatin1String("widget")) {
            const QString cls = xml.attributes().value(QLatin1String("class")).toString();
            const QString name = xml.attributes().value(QLatin1String("name")).toString();
            if (name == QLatin1String("tabWidget")) {
                foundTabs = true;
                EXPECT_FALSE(classStack.contains(QStringLiteral("QScrollArea"))) << "tabWidget is inside a QScrollArea";
            }
            if (cls == QLatin1String("QScrollArea") && name.endsWith(QLatin1String("_scroll")))
                scrolledPages << name;
            classStack << cls;
        } else if (xml.isEndElement() && xml.name() == QLatin1String("widget")) {
            classStack.removeLast();
        }
    }
    ASSERT_FALSE(xml.hasError()) << xml.errorString().toStdString();
    EXPECT_TRUE(foundTabs);
    // 内容较长的设置页各自滚动
    for (const char* page : { "basic_settings_scroll", "local_recognition_scroll", "ai_anhancement_scroll", "voice_settings_scroll",
                              "appearance_scroll" })
        EXPECT_TRUE(scrolledPages.contains(QLatin1String(page))) << page;
}

TEST(LiveTranscriptLayout, LanguagePillIsCentered) {
    if (!nativeDesktopTests()) GTEST_SKIP() << "像素布局依赖真实平台字体度量，仅 IMEAUDIO_TEST_NATIVE=1 时运行";
    LiveFixture f;
    auto* pill = f.live.findChild<QFrame*>("lang_pill");
    ASSERT_NE(pill, nullptr);
    const QRect pillRect(pill->mapTo(&f.live, QPoint(0, 0)), pill->size());
    for (QPushButton* b : f.live.findChildren<QPushButton*>()) {
        if (!b->isVisible() || pill->isAncestorOf(b)) continue;
        EXPECT_FALSE(QRect(b->mapTo(&f.live, QPoint(0, 0)), b->size()).intersects(pillRect)) << b->text().toStdString();
    }

    f.live.resize(1200, 520);
    pump(80);
    EXPECT_NEAR(pill->mapTo(&f.live, pill->rect().center()).x(), f.live.width() / 2, 1);
}
