#include <gtest/gtest.h>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QNetworkAccessManager>
#include <QWindow>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTranslator>

#include "config/ConfigManager.h"
#include "services/SnippetPaster.h"
#include "services/WorkflowManager.h"
#include "snippets/SnippetStore.h"
#include "ui/controls/PermissionGuideDialog.h"
#include "ui/controls/PermissionNotice.h"
#include "ui/controls/SettingsBinder.h"
#include "ui/controls/ToggleLink.h"
#include "../support/pump_until.h"

namespace {

using Status = PlatformPermissions::Status;

class MicRecorder : public IRecorder {
public:
    bool startListening() override {
        if (denied) emit microphoneDenied();
        else listening = true;
        return !denied;
    }
    void stopListening() override { listening = false; }
    bool isListening() const override { return listening; }
    bool isPaused() const override { return false; }
    void pause() override {}
    void resume() override {}
    void updateConfig() override {}
    void speak() { emit utteranceReady(QByteArray("x"), 16000); }

    bool denied = false;
    bool listening = false;
};

class EchoTranscription : public ITranscription {
public:
    void transcribe(const QByteArray&, int, int, int) override {
        emit transcriptionFinished(true, QStringLiteral("text"), QStringLiteral("text"), {});
    }
};

class LoadedModel : public ISherpaModel {
public:
    bool reloadModel(const AppConfig&) override { return false; }
    void loadModelAsync(const AppConfig&, bool) override {}
    bool isModelLoaded() const override { return true; }
    void pauseIdleTimer() override {}
    void resumeIdleTimer() override {}
};

class PermissionWorkflowTest : public ::testing::Test {
protected:
    void SetUp() override {
        config.continuousMode = true;
        wf.initialize(&rec, &asr, &model);
        wf.setInjector([this](const QString&) { ++attempts; return false; });
        wf.setAccessibilityProbe([this] { return accessibility; });
        QObject::connect(&wf, &WorkflowManager::accessibilityDenied, [this] { ++accessibilityAsked; });
        QObject::connect(&wf, &WorkflowManager::microphoneDenied, [this] { ++microphoneAsked; });
        QObject::connect(&wf, &WorkflowManager::injectFailed, [this] { ++injectFailures; });
        QObject::connect(&wf, &WorkflowManager::errorOccurred, [this] { ++errors; });
    }

    AppConfig config;
    MicRecorder rec;
    EchoTranscription asr;
    LoadedModel model;
    WorkflowManager wf{ config };
    Status accessibility = Status::Denied;
    int attempts = 0;
    int accessibilityAsked = 0;
    int microphoneAsked = 0;
    int injectFailures = 0;
    int errors = 0;
};

// 不碰本机授权状态，也不弹系统框
struct FakeSystem {
    Status accessibility = Status::Denied;
    Status microphone = Status::Denied;
    int prompts = 0;
    int accessibilityPanes = 0;
    int microphonePanes = 0;
    int relaunches = 0;

    PermissionNotice::System hooks() {
        PermissionNotice::System s;
        s.accessibilityStatus = [this] { return accessibility; };
        s.microphoneStatus = [this] { return microphone; };
        s.promptAccessibility = [this] { ++prompts; };
        s.openAccessibilitySettings = [this] { ++accessibilityPanes; };
        s.openMicrophoneSettings = [this] { ++microphonePanes; };
        s.relaunch = [this] { ++relaunches; };
        return s;
    }
};

template <typename T>
T* child(const QWidget& w, const char* name) {
    T* found = w.findChild<T*>(QLatin1String(name));
    EXPECT_NE(found, nullptr) << name;
    return found;
}

bool shown(const PermissionNotice& n, const char* name) {
    return child<QWidget>(n, name)->isVisibleTo(&n);
}

QString allText(const QWidget& w) {
    QString text;
    for (const QLabel* label : w.findChildren<QLabel*>())
        if (label->isVisibleTo(&w)) text += label->text() + QLatin1Char('\n');
    return text;
}

} // namespace

TEST_F(PermissionWorkflowTest, AccessibilityIsAskedOncePerRecording) {
    wf.start();
    rec.speak();
    rec.speak();
    rec.speak();
    EXPECT_EQ(attempts, 3);   // 每句仍然尝试注入：失败时注入层把文字留在剪贴板
    EXPECT_EQ(accessibilityAsked, 1);
    EXPECT_EQ(injectFailures, 0);
    EXPECT_EQ(errors, 0);

    wf.stop();
    wf.start();
    rec.speak();
    rec.speak();
    EXPECT_EQ(accessibilityAsked, 2);
}

TEST_F(PermissionWorkflowTest, FailureWithPermissionPresentKeepsOldReport) {
    accessibility = Status::Granted;
    wf.start();
    rec.speak();
    rec.speak();
    EXPECT_EQ(injectFailures, 2);   // 节流在 MainWin，与改动前一样
    EXPECT_EQ(accessibilityAsked, 0);
}

TEST_F(PermissionWorkflowTest, NotRequiredNeverAsks) {
    accessibility = Status::NotRequired;
    wf.start();
    rec.speak();
    EXPECT_EQ(accessibilityAsked, 0);
    EXPECT_EQ(injectFailures, 1);
}

TEST_F(PermissionWorkflowTest, DeniedMicrophoneIsReportedOncePerStartWithoutErrorBar) {
    rec.denied = true;
    wf.start();
    EXPECT_EQ(wf.state(), WorkflowState::Idle);
    EXPECT_EQ(microphoneAsked, 1);
    wf.start();
    EXPECT_EQ(microphoneAsked, 2);
    EXPECT_EQ(errors, 0);
}

TEST(PermissionNotice, ListsOnlyAccessibility) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Accessibility);
    EXPECT_TRUE(n.isVisible());
    EXPECT_TRUE(shown(n, "accessibility_section"));
    EXPECT_FALSE(shown(n, "microphone_section"));
    EXPECT_TRUE(shown(n, "view_only_btn"));
    EXPECT_TRUE(shown(n, "accessibility_hint"));
    EXPECT_TRUE(shown(n, "close_btn"));
    EXPECT_FALSE(shown(n, "restart_btn"));
    EXPECT_TRUE(allText(n).contains("Transcription continues"));
    EXPECT_FALSE(allText(n).contains("no sound can be recorded"));
}

TEST(PermissionNotice, ListsOnlyMicrophone) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Microphone);
    EXPECT_FALSE(shown(n, "accessibility_section"));
    EXPECT_TRUE(shown(n, "microphone_section"));
    EXPECT_FALSE(shown(n, "view_only_btn"));
    EXPECT_TRUE(allText(n).contains("no sound can be recorded"));
    child<QPushButton>(n, "microphone_settings_btn")->click();
    EXPECT_EQ(sys.microphonePanes, 1);
    EXPECT_EQ(sys.accessibilityPanes, 0);
    EXPECT_EQ(sys.prompts, 0);
}

TEST(PermissionNotice, SecondReportJoinsTheOpenWindow) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Microphone);
    const int height = n.height();
    n.move(5, 7);
    n.report(PermissionNotice::Accessibility);
    EXPECT_EQ(n.pos(), QPoint(5, 7));   // 同一个窗口，不重新弹
    EXPECT_TRUE(shown(n, "accessibility_section"));
    EXPECT_TRUE(shown(n, "microphone_section"));
    EXPECT_TRUE(shown(n, "view_only_btn"));
    EXPECT_GT(n.height(), height);

    child<QPushButton>(n, "close_btn")->click();
    EXPECT_FALSE(n.isVisible());
    n.report(PermissionNotice::Accessibility);
    EXPECT_FALSE(shown(n, "microphone_section"));
}

// 每句前面加一个标记，看得出哪些文字跟着换了语言
class MarkTranslator : public QTranslator {
public:
    bool isEmpty() const override { return false; }
    QString translate(const char*, const char* source, const char*, int) const override {
        return QStringLiteral("@") + QString::fromUtf8(source);
    }
};

TEST(PermissionNotice, TextFollowsTheLanguageWhileOpenAndWhenReopened) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Accessibility);
    child<QPushButton>(n, "accessibility_settings_btn")->click();
    ASSERT_EQ(sys.prompts, 1);
    const QSize english = n.size();

    MarkTranslator mark;
    qApp->installTranslator(&mark);
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents();
    EXPECT_EQ(n.windowTitle(), "@Permission Required");
    EXPECT_TRUE(n.isVisible());
    EXPECT_TRUE(shown(n, "accessibility_section"));
    EXPECT_FALSE(shown(n, "microphone_section"));   // 仍然只列缺的那一项
    EXPECT_FALSE(shown(n, "restart_btn"));
    for (QPushButton* b : n.findChildren<QPushButton*>()) EXPECT_TRUE(b->text().startsWith("@")) << b->text().toStdString();
    for (QLabel* l : n.findChildren<QLabel*>()) {
        if (l->isVisible()) EXPECT_TRUE(l->text().contains("@")) << l->text().toStdString();
    }
    for (const char* name : { "accessibility_hint", "view_only_btn", "close_btn" }) EXPECT_TRUE(shown(n, name)) << name;
    EXPECT_GE(n.height(), n.layout()->totalHeightForWidth(n.width()));   // 重建后控件都算进了窗口高度
    child<QPushButton>(n, "accessibility_settings_btn")->click();
    EXPECT_EQ(sys.prompts, 1);                      // 系统提示框仍然每个进程只弹一次

    child<QPushButton>(n, "close_btn")->click();
    EXPECT_FALSE(n.isVisible());
    qApp->removeTranslator(&mark);                  // 关着的时候换语言，再弹出来也要是新的
    QCoreApplication::sendPostedEvents();
    n.report(PermissionNotice::Accessibility);
    EXPECT_EQ(n.windowTitle(), "Permission Required");
    EXPECT_FALSE(allText(n).contains("@"));
    EXPECT_EQ(n.size(), english);                   // 控件都占了位置，窗口没有缩成一条
}

TEST(PermissionNotice, NothingToShowWhenNotRequiredOrGranted) {
    FakeSystem sys;
    sys.accessibility = Status::NotRequired;
    sys.microphone = Status::Granted;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Accessibility);
    n.report(PermissionNotice::Microphone);
    EXPECT_FALSE(n.isVisible());
}

TEST(PermissionNotice, FirstClickAlsoAsksTheSystemOnce) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Accessibility);
    auto* button = child<QPushButton>(n, "accessibility_settings_btn");
    button->click();
    button->click();
    n.hide();
    n.report(PermissionNotice::Accessibility);
    button->click();
    EXPECT_EQ(sys.prompts, 1);
    EXPECT_EQ(sys.accessibilityPanes, 3);
}

TEST(PermissionNotice, PollingOffersRestartOnceEverythingIsGranted) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Accessibility);
    n.report(PermissionNotice::Microphone);
    sys.accessibility = Status::Granted;
    ASSERT_TRUE(pumpUntil([&] { return !shown(n, "view_only_btn"); }, 3000));
    EXPECT_FALSE(shown(n, "restart_btn"));   // 麦克风还缺着
    sys.microphone = Status::Granted;
    ASSERT_TRUE(pumpUntil([&] { return shown(n, "restart_btn"); }, 3000));
    EXPECT_TRUE(shown(n, "summary_label"));
    EXPECT_TRUE(n.isVisible());   // 授权齐了也不自己消失
    child<QPushButton>(n, "restart_btn")->click();
    EXPECT_EQ(sys.relaunches, 1);
}

TEST(PermissionNotice, SnippetOffersNoViewOnlyAndSaysWhatHappenedToTheSnippet) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Accessibility, PermissionNotice::Source::Snippet);
    EXPECT_TRUE(n.isVisible());
    EXPECT_TRUE(shown(n, "accessibility_section"));
    EXPECT_FALSE(shown(n, "view_only_btn"));
    EXPECT_TRUE(allText(n).contains("snippet cannot be pasted"));
    EXPECT_FALSE(allText(n).contains("Transcription"));

    // 开着的时候听写也碰上了：同一个窗口换成听写的说明和按钮
    n.report(PermissionNotice::Accessibility);
    EXPECT_TRUE(shown(n, "view_only_btn"));
    EXPECT_TRUE(allText(n).contains("Transcription continues"));
    n.report(PermissionNotice::Accessibility, PermissionNotice::Source::Snippet);
    EXPECT_TRUE(shown(n, "view_only_btn"));

    child<QPushButton>(n, "close_btn")->click();
    n.report(PermissionNotice::Accessibility, PermissionNotice::Source::Snippet);
    EXPECT_FALSE(shown(n, "view_only_btn"));
}

TEST(PermissionNotice, SystemHidingTheAppKeepsItOpenAndASecondReportBringsItForward) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Microphone);

    struct Raised : QObject {
        int count = 0;
        bool eventFilter(QObject*, QEvent* e) override { count += e->type() == QEvent::ZOrderChange; return false; }
    } raised;
    n.installEventFilter(&raised);
    n.report(PermissionNotice::Microphone);
    EXPECT_EQ(raised.count, 1);

    // 系统把窗口收起：隐藏事件是 spontaneous 的
    n.windowHandle()->showMinimized();
    QCoreApplication::processEvents();
    EXPECT_TRUE(n.missing().testFlag(PermissionNotice::Microphone));
    n.windowHandle()->showNormal();
    QCoreApplication::processEvents();
    n.hide();
    EXPECT_FALSE(n.missing());
}

TEST(SnippetPaste, MissingAccessibilityAsksForTheNoticeInsteadOfAnErrorBar) {
    QTemporaryDir dir;
    SnippetStore store(dir.filePath(QStringLiteral("data/snippets.json")));
    SnippetItem data;
    data.title = QStringLiteral("t");
    data.text = QStringLiteral("snippet text");
    SnippetItem* item = store.addItem(QString(), data);
    ASSERT_TRUE(item);
    const QString id = item->id;
    QNetworkAccessManager network;
    SnippetPaster paster(&store, &network);
    Status accessibility = Status::Denied;
    paster.setTextPaster([](const QString&) { return false; });
    paster.setAccessibilityProbe([&] { return accessibility; });
    int asked = 0, errors = 0;
    QObject::connect(&paster, &SnippetPaster::accessibilityDenied, [&] { ++asked; });
    QObject::connect(&paster, &SnippetPaster::errorOccurred, [&] { ++errors; });

    QGuiApplication::clipboard()->clear();
    paster.paste(id);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(errors, 0);
    EXPECT_EQ(QGuiApplication::clipboard()->text(), "snippet text");

    accessibility = Status::Granted;
    paster.paste(id);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(errors, 1);
}

// 离屏平台会无视这些属性直接激活窗口，焦点行为测不出来，只能检查交给系统的设置
TEST(PermissionNotice, IsConfiguredNotToTakeFocus) {
    FakeSystem sys;
    PermissionNotice n(nullptr, sys.hooks());
    n.report(PermissionNotice::Accessibility);
    n.report(PermissionNotice::Accessibility);   // 再次抬起也一样
    EXPECT_TRUE(n.isWindow());
    EXPECT_FALSE(n.isModal());
    EXPECT_TRUE(n.testAttribute(Qt::WA_ShowWithoutActivating));
    EXPECT_FALSE(n.testAttribute(Qt::WA_QuitOnClose));
    EXPECT_TRUE(n.windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
    EXPECT_TRUE(n.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
#ifdef Q_OS_MACOS
    EXPECT_TRUE(n.testAttribute(Qt::WA_MacAlwaysShowToolWindow));
#endif
}

TEST(PermissionNotice, StaysAwayWhileStartupGuideIsOpen) {
    FakeSystem sys;
    QWidget host;
    auto* guide = new PermissionGuideDialog(&host);
    guide->show();
    PermissionNotice n(nullptr, sys.hooks());
    n.setGuideHost(&host);
    n.report(PermissionNotice::Accessibility);
    EXPECT_FALSE(n.isVisible());
    guide->hide();
    n.report(PermissionNotice::Accessibility);
    EXPECT_TRUE(n.isVisible());
}

// 与 MainWin 同样的接线：设置页复选框经 SettingsBinder 落盘，其它开关经 ToggleLink 跟随
TEST(PermissionNotice, ViewOnlySwitchesTypingOffAndItIsSaved) {
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("view_only.ini"));
    {
        ConfigManager manager;
        manager.applyDefaults();
        ASSERT_TRUE(manager.config().injectToForeground);

        QCheckBox settingsBox, pageBox;
        QPushButton barButton;
        SettingsBinder binder(manager.config());
        binder.bind(&settingsBox,
            [](const AppConfig& c) { return c.injectToForeground; },
            [](AppConfig& c, const bool& v) { c.injectToForeground = v; }, {});
        QObject::connect(&binder, &SettingsBinder::changed, [&] { manager.save(); });
        ToggleLink::connect(&barButton, &settingsBox);
        ToggleLink::connect(&pageBox, &settingsBox);
        binder.loadAll();
        ASSERT_TRUE(barButton.isChecked());

        FakeSystem sys;
        PermissionNotice n(nullptr, sys.hooks());
        n.setInjectSwitch(&settingsBox);
        n.report(PermissionNotice::Accessibility);
        child<QPushButton>(n, "view_only_btn")->click();

        EXPECT_FALSE(n.isVisible());
        EXPECT_FALSE(settingsBox.isChecked());
        EXPECT_FALSE(pageBox.isChecked());
        EXPECT_FALSE(barButton.isChecked());
    }
    ConfigManager reloaded;
    reloaded.load();
    EXPECT_FALSE(reloaded.config().injectToForeground);
    ConfigManager::setConfigFilePath(oldPath);
}

TEST_F(PermissionWorkflowTest, NoAttemptAndNoMessageAfterViewOnly) {
    wf.start();
    rec.speak();
    wf.setInjectEnabled(false);
    rec.speak();
    wf.stop();
    wf.start();
    rec.speak();
    EXPECT_EQ(attempts, 1);
    EXPECT_EQ(accessibilityAsked, 1);
    EXPECT_EQ(injectFailures, 0);
}
