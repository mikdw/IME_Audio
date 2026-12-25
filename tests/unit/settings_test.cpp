#include <gtest/gtest.h>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>

#include "config/ConfigManager.h"
#include "ui/controls/SettingsBinder.h"

namespace {
// QApplication 由 support/widget_app_environment.cpp 里的全局环境提供
void ensureApp()
{
    ASSERT_NE(qobject_cast<QApplication*>(qApp), nullptr);
}
} // namespace

// 设置改了就立即保存：ConfigManager 漏读或漏写任何一个用户可改的字段，重启后设置就丢了。
// 每个字段设成非默认值，保存再读回逐个比较；新增设置时在这里补一行。
TEST(ConfigRoundTrip, EveryUserSettingSurvivesSaveAndLoad) {
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("test.ini"));

    ConfigManager writer;
    AppConfig& w = writer.config();
    w.backend = AsrBackendKind::Groq;
    w.groqKey = "groq"; w.gladiaKey = "gladia"; w.geminiKey = "gemini";
    w.continuousMode = true;
    w.liveCaptionEnabled = false; w.liveCaptionFontSize = 21; w.liveCaptionX = 0.25; w.liveCaptionY = 0.4;
    w.hotkey = "Ctrl+Shift+K";
    w.audio.deviceId = 3; w.audio.deviceName = "mic";
    w.audio.voiceThreshold = 901; w.audio.silenceTimeoutMs = 1234; w.audio.minRecordMs = 456; w.audio.maxSegmentMs = 7890;
    w.sherpa.autoLanguage = "tl";
    w.sherpa.useGpu = true; w.sherpa.threads = 7; w.sherpa.languageModel = "Spanish"; w.sherpa.localModelRepoId = "a/b";
    w.polish.engine = AiEngine::Ollama; w.polish.enableAiEnhancement = true; w.polish.editCurrent().key = "k"; w.polish.editCurrent().url = "u";
    w.polish.editCurrent().model = "m"; w.polish.prompt = "p"; w.polish.aiStyle = "s"; w.polish.targetLang = "t";
    w.polish.translateEnabled = true;
    w.injectToForeground = false;   // 默认是开，设成关才能证明读写了这一项
    w.barAlwaysOnTop = false;
    w.barMode = true;               // 默认是设置窗口，设成横条才能证明读写了这一项
    w.uiFontFamily = "Some Font";   // 本机没装也要原样保存：换回装了它的机器仍然生效
    w.uiFontSize = kUiFontBaseSize + 2;
    ASSERT_TRUE(writer.save());

    ConfigManager reader;
    reader.load();
    const AppConfig& r = reader.config();
    EXPECT_EQ(r.backend, AsrBackendKind::Groq);
    EXPECT_EQ(r.groqKey, "groq"); EXPECT_EQ(r.gladiaKey, "gladia"); EXPECT_EQ(r.geminiKey, "gemini");
    EXPECT_TRUE(r.continuousMode.load());
    EXPECT_FALSE(r.liveCaptionEnabled.load()); EXPECT_EQ(r.liveCaptionFontSize, 21); EXPECT_DOUBLE_EQ(r.liveCaptionX, 0.25); EXPECT_DOUBLE_EQ(r.liveCaptionY, 0.4);
    EXPECT_EQ(r.hotkey, "Ctrl+Shift+K");
    EXPECT_EQ(r.audio.deviceId, 3); EXPECT_EQ(r.audio.deviceName, "mic");
    EXPECT_EQ(r.audio.voiceThreshold, 901); EXPECT_EQ(r.audio.silenceTimeoutMs, 1234);
    EXPECT_EQ(r.audio.minRecordMs, 456); EXPECT_EQ(r.audio.maxSegmentMs, 7890);
    EXPECT_EQ(r.sherpa.autoLanguage, "tl");
    EXPECT_TRUE(r.sherpa.useGpu); EXPECT_EQ(r.sherpa.threads, 7);
    EXPECT_EQ(r.sherpa.languageModel, "Spanish"); EXPECT_EQ(r.sherpa.localModelRepoId, "a/b");
    EXPECT_EQ(r.polish.engine, AiEngine::Ollama); EXPECT_TRUE(r.polish.enableAiEnhancement);
    EXPECT_EQ(r.polish.current().key, "k"); EXPECT_EQ(r.polish.current().url, "u"); EXPECT_EQ(r.polish.current().model, "m");
    EXPECT_EQ(r.polish.prompt, "p"); EXPECT_EQ(r.polish.aiStyle, "s"); EXPECT_EQ(r.polish.targetLang, "t");
    EXPECT_TRUE(r.polish.translateEnabled);
    EXPECT_FALSE(r.injectToForeground);
    EXPECT_FALSE(r.barAlwaysOnTop);
    EXPECT_TRUE(r.barMode);
    EXPECT_EQ(r.uiFontFamily, "Some Font");
    EXPECT_EQ(r.uiFontSize, kUiFontBaseSize + 2);

    // 赋值运算符同样要拷贝全部字段
    AppConfig copy;
    copy = r;
    EXPECT_EQ(copy.geminiKey, "gemini"); EXPECT_EQ(copy.liveCaptionFontSize, 21);
    EXPECT_FALSE(copy.injectToForeground);
    EXPECT_FALSE(copy.barAlwaysOnTop);
    EXPECT_TRUE(copy.barMode);
    EXPECT_EQ(copy.uiFontFamily, "Some Font");
    EXPECT_EQ(copy.uiFontSize, kUiFontBaseSize + 2);

    ConfigManager::setConfigFilePath(oldPath);
}

// 旧版本配置里没有字号：用平台默认值；手改出界的值夹回范围，否则界面小到点不了
TEST(ConfigRoundTrip, UiFontSizeIsDefaultedAndClamped) {
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    const QString ini = dir.filePath("font.ini");
    ConfigManager::setConfigFilePath(ini);

    const auto loadWith = [&ini](const QVariant& size) {
        {
            QSettings s(ini, QSettings::IniFormat);
            if (size.isValid()) s.setValue("uiFontSize", size);
            else s.remove("uiFontSize");
        }
        ConfigManager reader;
        reader.load();
        return reader.config().uiFontSize;
    };
    EXPECT_EQ(loadWith({}), kUiFontBaseSize);
    EXPECT_EQ(loadWith(1), kUiFontMinSize);
    EXPECT_EQ(loadWith(200), kUiFontMaxSize);
    // 读不懂的值用默认，不能变成最小字号
    for (const char* bad : { "abc", "13.5", "14pt", "" }) EXPECT_EQ(loadWith(QString(bad)), kUiFontBaseSize) << bad;

    ConfigManager::setConfigFilePath(oldPath);
}

// 同时输入到前台默认开启；没有配置文件的新用户、旧版本配置文件里没这一项，都应是开
TEST(ConfigRoundTrip, InjectToForegroundDefaultsToOn) {
    EXPECT_TRUE(AppConfig{}.injectToForeground);
    EXPECT_FALSE(AppConfig{}.barMode);   // 首次安装默认显示设置窗口

    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("old_version.ini"));
    {
        ConfigManager writer;
        ASSERT_TRUE(writer.save());
    }
    // 模拟旧版本写出的文件：删掉这一项
    {
        QSettings s(dir.filePath("old_version.ini"), QSettings::IniFormat);
        s.remove("injectToForeground");
    }
    ConfigManager reader;
    reader.load();
    EXPECT_TRUE(reader.config().injectToForeground);

    ConfigManager::setConfigFilePath(oldPath);
}

// 横条置顶默认开启；新用户、旧版本配置文件里没这一项，都应是开
TEST(ConfigRoundTrip, BarAlwaysOnTopDefaultsToOn) {
    EXPECT_TRUE(AppConfig{}.barAlwaysOnTop);

    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("old_version.ini"));
    {
        ConfigManager writer;
        ASSERT_TRUE(writer.save());
    }
    {
        QSettings s(dir.filePath("old_version.ini"), QSettings::IniFormat);
        s.remove("barAlwaysOnTop");
    }
    ConfigManager reader;
    reader.load();
    EXPECT_TRUE(reader.config().barAlwaysOnTop);

    ConfigManager::setConfigFilePath(oldPath);
}

// 关闭润色不能改写已选的引擎，否则重新开启后引擎会丢
TEST(ConfigRoundTrip, PolishSwitchAndEngineAreIndependent) {
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("test.ini"));

    for (const bool enabled : { false, true }) {
        ConfigManager writer;
        writer.load();   // 与真实使用一致：先载入再改；未载入的实例不允许覆盖已存在的配置
        writer.config().polish.enableAiEnhancement = enabled;
        writer.config().polish.engine = AiEngine::Ollama;
        ASSERT_TRUE(writer.save());

        ConfigManager reader;
        reader.load();
        EXPECT_EQ(reader.config().polish.enableAiEnhancement, enabled);
        EXPECT_EQ(reader.config().polish.engine, AiEngine::Ollama);
    }

    ConfigManager::setConfigFilePath(oldPath);
}

// 老配置没有 translateEnabled：选过目标语言的升级后保持翻译开启，没选过的保持关闭
TEST(ConfigRoundTrip, TranslateEnabledIsInferredFromOldTargetLang) {
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("test.ini"));

    const struct { const char* target; bool expected; } cases[] = {
        { "英文", true }, { "简体中文", true }, { "不翻译", false }, { "", false },
    };
    for (const auto& c : cases) {
        {
            QSettings ini(dir.filePath("test.ini"), QSettings::IniFormat);
            ini.clear();
            ini.beginGroup("gemini");
            ini.setValue("targetLang", c.target);
            ini.endGroup();
        }
        ConfigManager reader;
        reader.load();
        EXPECT_EQ(reader.config().polish.translateEnabled, c.expected) << c.target;
    }

    // 已经有键时以键为准，不再按目标语言推断
    {
        QSettings ini(dir.filePath("test.ini"), QSettings::IniFormat);
        ini.clear();
        ini.beginGroup("gemini");
        ini.setValue("targetLang", "英文");
        ini.setValue("translateEnabled", false);
        ini.endGroup();
    }
    ConfigManager reader;
    reader.load();
    EXPECT_FALSE(reader.config().polish.translateEnabled);

    ConfigManager::setConfigFilePath(oldPath);
}

// 翻译关闭时目标语言按"不翻译"处理但不丢；本地引擎时云端请求里不带翻译
TEST(PolishConfigTest, ActiveTargetLangFollowsSwitchAndEngine) {
    PolishConfig c;
    c.targetLang = "英文";

    c.translateEnabled = false;
    EXPECT_EQ(c.activeTargetLang(), QString("不翻译"));
    EXPECT_EQ(c.targetLang, QString("英文"));

    c.translateEnabled = true; c.engine = AiEngine::Gemini;
    EXPECT_EQ(c.activeTargetLang(), QString("英文"));
    EXPECT_EQ(c.cloudTargetLang(), QString("英文"));

    c.engine = AiEngine::Local;
    EXPECT_TRUE(c.usesLocalTranslation());
    EXPECT_EQ(c.activeTargetLang(), QString("英文"));
    EXPECT_EQ(c.cloudTargetLang(), QString("不翻译"));
}

class SettingsBinderTest : public ::testing::Test {
protected:
    void SetUp() override { ensureApp(); }
    AppConfig cfg;
    SettingsBinder binder{ cfg };
    QList<unsigned> changes;
    void track() { QObject::connect(&binder, &SettingsBinder::changed, [this](unsigned e) { changes << e; }); }
};

TEST_F(SettingsBinderTest, LoadFillsWidgetsWithoutWritingBack) {
    QSpinBox spin;
    spin.setRange(0, 10000);
    cfg.audio.voiceThreshold = 777;
    binder.bind(&spin, [](const AppConfig& c) { return c.audio.voiceThreshold; },
                [](AppConfig& c, int v) { c.audio.voiceThreshold = v; }, {});
    track();
    binder.loadAll();
    EXPECT_EQ(spin.value(), 777);
    EXPECT_TRUE(changes.isEmpty());
}

TEST_F(SettingsBinderTest, InstantWidgetWritesAndReportsEffects) {
    QCheckBox box;
    binder.bind(&box, [](const AppConfig& c) { return c.liveCaptionEnabled.load(); },
                [](AppConfig& c, bool v) { c.liveCaptionEnabled = v; },
                { SettingsBinder::Apply::Instant, SettingsBinder::LiveCaption });
    binder.loadAll();
    track();
    box.setChecked(!box.isChecked());
    EXPECT_EQ(cfg.liveCaptionEnabled.load(), box.isChecked());
    ASSERT_EQ(changes.size(), 1);
    EXPECT_EQ(changes[0], unsigned(SettingsBinder::LiveCaption));
}

TEST_F(SettingsBinderTest, OnCommitTextWaitsForEditingFinishedAndTrims) {
    QLineEdit edit;
    binder.bind(&edit, [](const AppConfig& c) { return c.groqKey; },
                [](AppConfig& c, const QString& v) { c.groqKey = v; },
                { SettingsBinder::Apply::OnCommit });
    track();
    edit.setText("  abc ");
    EXPECT_TRUE(cfg.groqKey.isEmpty());   // 输到一半不生效
    emit edit.editingFinished();
    EXPECT_EQ(cfg.groqKey, "abc");
    emit edit.editingFinished();          // 没改动再离开焦点，不重复通知
    EXPECT_EQ(changes.size(), 1);
}

TEST_F(SettingsBinderTest, ComboIndexOutOfRangeKeepsCurrent) {
    QComboBox combo;
    combo.addItems({ "a", "b" });
    cfg.polish.engine = static_cast<AiEngine>(5);
    binder.bindIndex(&combo, [](const AppConfig& c) { return static_cast<int>(c.polish.engine); },
                     [](AppConfig& c, int v) { c.polish.engine = static_cast<AiEngine>(v); }, {});
    binder.loadAll();
    EXPECT_EQ(combo.currentIndex(), 0);
}

TEST_F(SettingsBinderTest, OnlyMarkedWidgetsLockWhileDictating) {
    QCheckBox locked, free;
    binder.bind(&locked, [](const AppConfig& c) { return c.continuousMode.load(); },
                [](AppConfig& c, bool v) { c.continuousMode = v; },
                { SettingsBinder::Apply::Instant, SettingsBinder::NoEffect, true });
    binder.bind(&free, [](const AppConfig& c) { return c.barAlwaysOnTop; },
                [](AppConfig& c, bool v) { c.barAlwaysOnTop = v; }, {});
    binder.setDictating(true);
    EXPECT_FALSE(locked.isEnabled());
    EXPECT_TRUE(free.isEnabled());
    binder.setDictating(false);
    EXPECT_TRUE(locked.isEnabled());
}
