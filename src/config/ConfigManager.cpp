#include <algorithm>
#include "ConfigManager.h"
#include <QSettings>
#include <QFile>
#include "utils/Logger.h"
#include <QStandardPaths>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QApplication>

ConfigManager& ConfigManager::instance()
{
    static ConfigManager _instance;
    return _instance;
}

ConfigManager::ConfigManager(QObject *parent) : QObject(parent) {}

void ConfigManager::setConfigFilePath(const QString& path)
{
    m_configPath = path;
}

QString ConfigManager::configFilePath() {
    return m_configPath;
}

bool ConfigManager::writeFileAtomically(const QString& path, const QByteArray& data, bool ownerOnly)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    if (ownerOnly) file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (file.write(data) != data.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

void ConfigManager::updateConfig(const AppConfig& newConfig) {
    QWriteLocker locker(&m_lock);
    m_config = newConfig;
}

void ConfigManager::applyDefaults() {
    QWriteLocker locker(&m_lock);
    m_config = AppConfig();
    
    m_config.backend = AsrBackendKind::Sherpa;
    m_config.audio.deviceId = AudioConfig::kInvalidDeviceId;
    m_config.audio.deviceName = AudioConfig::kDefaultDeviceName;
    m_config.audio.sampleRate = 16000;
    m_config.audio.channels = 1;
    m_config.audio.bitsPerSample = 16;
    m_config.audio.voiceThreshold = 500;
    m_config.audio.silenceTimeoutMs = 800;
    m_config.audio.minRecordMs = 300;
    m_config.audio.maxSegmentMs = 20000;

    m_config.sherpa.threads = 4;
    m_config.sherpa.useGpu = false;

    m_config.polish.enableAiEnhancement = false;
    m_config.polish.engine = AiEngine::Gemini;
    m_config.polish.aiStyle = "智慧预设";
    m_config.polish.targetLang = "不翻译";
    m_config.polish.translateEnabled = false;
    m_config.polish.allowSelfSigned = true;

    m_config.hotkey = kDefaultHotkey;
    m_config.continuousMode = true;

}

bool ConfigManager::load() {
    QSettings s(m_configPath, QSettings::IniFormat);
    m_synced = true;

    // 缺键或存成空串都回到默认：空快捷键等于听写无法触发，且之后任何一次保存都会把空值固化下来
    m_config.hotkey = s.value("hotkey", kDefaultHotkey).toString();
    if (m_config.hotkey.isEmpty()) m_config.hotkey = kDefaultHotkey;
    m_config.backend = static_cast<AsrBackendKind>(s.value("backend").toInt());
    m_config.mouseHold.enabled = s.value("mouseHoldEnabled", false).toBool();
    m_config.mouseHold.holdMs = std::clamp(s.value("mouseHoldMs", kMouseHoldDefaultMs).toInt(), kMouseHoldMinMs, kMouseHoldMaxMs);
    m_config.groqKey = s.value("groqKey").toString();
    m_config.uiFontFamily = s.value("uiFontFamily").toString();
    bool fontSizeOk = false;
    const int fontSize = s.value("uiFontSize", kUiFontBaseSize).toInt(&fontSizeOk);
    // 读不懂的值按默认处理：toInt 失败返回 0，直接夹取会变成最小字号
    m_config.uiFontSize = fontSizeOk ? std::clamp(fontSize, kUiFontMinSize, kUiFontMaxSize) : kUiFontBaseSize;
    m_config.replaceRules = s.value("replaceRules").toString();
    m_config.continuousMode = s.value("continuousMode", true).toBool();
    m_config.autoStopEnabled = s.value("autoStopEnabled", true).toBool();
    m_config.liveCaptionEnabled = s.value("liveCaptionEnabled", true).toBool();
    m_config.liveCaptionFontSize = s.value("liveCaptionFontSize", 12).toInt();
    if (s.contains("liveCaptionX")) {
        m_config.liveCaptionX = std::clamp(s.value("liveCaptionX", 0.5).toDouble(), 0.0, 1.0);
        m_config.liveCaptionY = std::clamp(s.value("liveCaptionY", 1.0).toDouble(), 0.0, 1.0);
    } else {
        m_config.liveCaptionX = std::clamp(s.value("liveCaptionAlign", 1).toInt(), 0, 2) / 2.0;
        m_config.liveCaptionY = s.value("liveCaptionAtTop", false).toBool() ? 0.0 : 1.0;
    }
    m_config.injectToForeground = s.value("injectToForeground", true).toBool();
    m_config.barAlwaysOnTop = s.value("barAlwaysOnTop", true).toBool();
    m_config.barMode = s.value("barMode", false).toBool();
    m_config.geminiKey = s.value("geminiKey").toString();
    m_config.gladiaKey = s.value("gladiaKey").toString();
    m_config.groqKey = s.value("groqKey").toString();
    m_config.skipUpdateReminder = s.value("skipUpdateReminder", false).toBool();
    const QString autoLanguage = s.value("liveTranscript/autoLanguage").toString();
    m_config.sherpa.autoLanguage = AutoLanguage::isPair(autoLanguage) ? autoLanguage : QString();

    s.beginGroup("audio");
    m_config.audio.deviceId = s.value("deviceId", -1).toInt();
    m_config.audio.deviceName = s.value("deviceName").toString();
    m_config.audio.sampleRate = s.value("sampleRate", 16000).toInt();
    m_config.audio.channels = s.value("channels", 1).toInt();
    m_config.audio.bitsPerSample = s.value("bitsPerSample", 16).toInt();
    m_config.audio.voiceThreshold = s.value("voiceThreshold", 500).toInt();
    m_config.audio.silenceTimeoutMs = s.value("silenceTimeoutMs", 800).toInt();
    m_config.audio.minRecordMs = s.value("minRecordMs", 300).toInt();
    m_config.audio.maxSegmentMs = s.value("maxSegmentMs", 20000).toInt();
    s.endGroup();

    s.beginGroup("sherpa");
    m_config.sherpa.useGpu = s.value("useGpu", false).toBool();
    m_config.sherpa.threads = s.value("threads", 4).toInt();
    m_config.sherpa.localModelRepoId = s.value("localModelRepoId", "").toString();
	m_config.sherpa.languageModel = s.value("languageModel", "").toString();
    s.endGroup();

    s.beginGroup("gemini");
    PolishConfig& polish = m_config.polish;
    polish.engine = static_cast<AiEngine>(s.value("aiEngineIndex", 0).toInt());
    polish.enableAiEnhancement = s.value("enableAiEnhancement").toBool();
    polish.projectId = s.value("projectId").toString();
    polish.engines.clear();
    for (int i = 0; i <= static_cast<int>(AiEngine::OpenWebUi); ++i) {
        const auto value = [&s, i](const char* name) {
            return s.value(QStringLiteral("%1_%2").arg(QLatin1String(name)).arg(i)).toString();
        };
        const EngineSettings saved{ value("apiUrl"), value("apiKey"), value("model"), value("translateModel") };
        if (!saved.url.isEmpty() || !saved.key.isEmpty() || !saved.model.isEmpty() || !saved.translateModel.isEmpty())
            polish.engines[static_cast<AiEngine>(i)] = saved;
    }

    const bool hadOwnModel = !polish.current().model.isEmpty();
    EngineSettings& current = polish.editCurrent();
    current.url = s.value("apiUrl").toString();
    current.key = s.value("apiKey").toString();
    current.model = s.value("model").toString();
    if (!hadOwnModel && polish.engine != AiEngine::Gemini
        && current.model.startsWith(QStringLiteral("gemini-"), Qt::CaseInsensitive)) {
        current.model.clear();
    }
    m_config.polish.prompt = s.value("prompt").toString();
    m_config.polish.vocab = s.value("vocab").toString();
    m_config.polish.targetLang = s.value("targetLang").toString();
    m_config.polish.aiStyle = s.value("aiStyle").toString();

    const QString target = m_config.polish.targetLang;
    m_config.polish.translateEnabled = s.contains("translateEnabled")
        ? s.value("translateEnabled").toBool()
        : (!target.isEmpty() && target != "不翻译");
    current.translateModel = s.value("translateModel", "").toString();
    m_config.polish.allowSelfSigned = s.value("allowSelfSigned", true).toBool();
    s.endGroup();

    s.beginGroup("terms");
    m_config.terms.path = s.value("path").toString();
    s.endGroup();

    emit configLoaded();
    return true;
}

bool ConfigManager::save() {
    // 还没载入过就保存，写出去的是未载入的默认值，会把用户已有的快捷键、密钥等整份覆盖。
    if (!m_synced && QFile::exists(m_configPath)) {
        LOG_WARN("Refused to save configuration before it was loaded (would overwrite the existing file with defaults)");
        return false;
    }
    m_synced = true;
    QSettings s(m_configPath, QSettings::IniFormat);

    s.setValue("hotkey", m_config.hotkey);
    s.setValue("backend", static_cast<int>(m_config.backend));
    s.setValue("mouseHoldEnabled", m_config.mouseHold.enabled);
    s.setValue("mouseHoldMs", m_config.mouseHold.holdMs);
    s.setValue("replaceRules", m_config.replaceRules);
    s.setValue("uiFontFamily", m_config.uiFontFamily);
    s.setValue("uiFontSize", m_config.uiFontSize);
    s.setValue("continuousMode", m_config.continuousMode.load());
    s.setValue("autoStopEnabled", m_config.autoStopEnabled.load());
    s.setValue("liveCaptionEnabled", m_config.liveCaptionEnabled.load());
    s.setValue("liveCaptionFontSize", m_config.liveCaptionFontSize);
    s.setValue("liveCaptionX", m_config.liveCaptionX);
    s.setValue("liveCaptionY", m_config.liveCaptionY);
    s.remove("liveCaptionAtTop");   // 已迁移成比例坐标，旧键不再保留
    s.remove("liveCaptionAlign");
    s.setValue("injectToForeground", m_config.injectToForeground);
    s.setValue("barAlwaysOnTop", m_config.barAlwaysOnTop);
    s.setValue("barMode", m_config.barMode);
    s.setValue("geminiKey", m_config.geminiKey);
    s.setValue("gladiaKey", m_config.gladiaKey);
    s.setValue("groqKey", m_config.groqKey);
    s.setValue("skipUpdateReminder", m_config.skipUpdateReminder);
    s.setValue("liveTranscript/autoLanguage", m_config.sherpa.autoLanguage);

    s.beginGroup("audio");
    s.setValue("deviceId", m_config.audio.deviceId);
    s.setValue("deviceName", m_config.audio.deviceName);
    s.setValue("sampleRate", m_config.audio.sampleRate);
    s.setValue("channels", m_config.audio.channels);
    s.setValue("bitsPerSample", m_config.audio.bitsPerSample);
    s.setValue("voiceThreshold", m_config.audio.voiceThreshold);
    s.setValue("silenceTimeoutMs", m_config.audio.silenceTimeoutMs);
    s.setValue("minRecordMs", m_config.audio.minRecordMs);
    s.setValue("maxSegmentMs", m_config.audio.maxSegmentMs);
    s.endGroup();

    s.beginGroup("sherpa");
    s.setValue("useGpu", m_config.sherpa.useGpu);
    s.setValue("threads", m_config.sherpa.threads);
    s.setValue("languageModel", m_config.sherpa.languageModel);
    s.setValue("localModelRepoId", m_config.sherpa.localModelRepoId);
    s.endGroup();

    s.beginGroup("gemini");
    s.setValue("enableAiEnhancement", m_config.polish.enableAiEnhancement);
    s.setValue("aiEngineIndex", static_cast<int>(m_config.polish.engine));
    const EngineSettings current = m_config.polish.editCurrent();
    s.setValue("apiKey", current.key);
    s.setValue("apiUrl", current.url);
    s.setValue("projectId", m_config.polish.projectId);
    s.setValue("model", current.model);
    for (auto it = m_config.polish.engines.cbegin(); it != m_config.polish.engines.cend(); ++it) {
        const int i = static_cast<int>(it.key());
        s.setValue(QStringLiteral("apiUrl_%1").arg(i), it->url);
        s.setValue(QStringLiteral("apiKey_%1").arg(i), it->key);
        s.setValue(QStringLiteral("model_%1").arg(i), it->model);
        s.setValue(QStringLiteral("translateModel_%1").arg(i), it->translateModel);
    }
    s.setValue("prompt", m_config.polish.prompt);
    s.setValue("vocab", m_config.polish.vocab);
    s.setValue("aiStyle", m_config.polish.aiStyle);
    s.setValue("targetLang", m_config.polish.targetLang);
    s.setValue("translateEnabled", m_config.polish.translateEnabled);
    s.setValue("translateModel", current.translateModel);
    s.setValue("allowSelfSigned", m_config.polish.allowSelfSigned);
    s.endGroup();

    s.beginGroup("terms");
    s.setValue("path", m_config.terms.path);
    s.endGroup();

    s.sync();
    emit configSaved();
    return s.status() == QSettings::NoError;
}