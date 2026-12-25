#pragma once
#include <QMap>
#include <QString>
#include <QKeySequence>
#include <algorithm>
#include "utils/AppPaths.h"
#include "translation/LanguageRouting.h"
#include "sherpa/AutoLanguage.h"

// macOS 上 Qt 把 Ctrl 映射为 ⌘，Ctrl+Alt+Y 会与应用级快捷键冲突；⌃⌥Y 不占用系统绑定
#ifdef Q_OS_MACOS
inline const QString kDefaultHotkey = QStringLiteral("Alt+Meta+Y");
#else
inline const QString kDefaultHotkey = QStringLiteral("Ctrl+Alt+Y");
#endif

enum class AsrBackendKind {
    Sherpa = 0,
    Gemini = 1,
    Groq = 2,
    Gladia = 3,
};

struct AudioConfig {
    static constexpr int kInvalidDeviceId = -1;
    inline static const QString kDefaultDeviceName = QStringLiteral("系统默认录音设备");

    int deviceId = kInvalidDeviceId;
    QString deviceName = kDefaultDeviceName;
    int sampleRate = 16000;
    int channels = 1;
    int bitsPerSample = 16;
    int voiceThreshold = 500;
    int silenceTimeoutMs = 800;
    int minRecordMs = 300;
    int maxSegmentMs = 20000;   // 自动监听时单句最长时长，超过就强制切句
};

struct SherpaConfig {
    QString vadPath = AppPaths::vadModelFile();
    bool useGpu = false;
    int threads = 4;
    QString languageModel;
    QString localModelRepoId;
    QString hotwords;
    float hotscores = 1.5;
    // 自动识别语言模式的组合（见 AutoLanguage）：空串 = 关闭。不改写上面手动选的语言和模型
    QString autoLanguage;
};

enum class AiEngine {
    Gemini = 0,
    OpenAi = 1,
    Ollama = 2,
    Local = 3,
    OpenWebUi = 4,
};

struct EngineSettings {
    QString url;
    QString key;
    QString model;
    QString translateModel;
};
// 本机 Open WebUI 后端的默认地址：首次切到该引擎且没填过地址时自动带入
inline const QString kOpenWebUiDefaultUrl = QStringLiteral("https://127.0.0.1:8081");

struct PolishConfig {
    AiEngine engine = AiEngine::Gemini;
    QMap<AiEngine, EngineSettings> engines;
    bool enableAiEnhancement = false;
    QString projectId;
    QString prompt;
    QString vocab;
    QString aiStyle;
    QString targetLang;
    bool translateEnabled = false;
    bool allowSelfSigned = true;


    EngineSettings current() const { return engines.value(engine); }
    EngineSettings& editCurrent() { return engines[engine]; }

    QString activeTargetLang() const {
        return translateEnabled ? targetLang : QStringLiteral("不翻译");
    }
    bool usesLocalTranslation() const { return engine == AiEngine::Local; }
    bool translationOnlyEngine() const { return usesLocalTranslation() || engine == AiEngine::OpenWebUi; }
    bool sendsGlossaryToTranslator() const { return engine != AiEngine::OpenWebUi; }
    bool canChooseTranslateModel() const { return engine == AiEngine::OpenAi || engine == AiEngine::Ollama; }
    // 实际用于翻译的模型：Gemini 等没有单独的翻译模型，始终和润色同一个
    QString effectiveTranslateModel() const {
        const EngineSettings s = current();
        return canChooseTranslateModel() && !s.translateModel.trimmed().isEmpty() ? s.translateModel.trimmed() : s.model;
    }
    // 云端引擎缺必填项时请求注定失败：Gemini 要 Key，OpenAI 兼容要地址；Ollama 有默认地址
    bool cloudEngineConfigured() const {
        if (engine == AiEngine::Gemini) return !current().key.trimmed().isEmpty();
        if (engine == AiEngine::OpenAi || engine == AiEngine::OpenWebUi) return !current().url.trimmed().isEmpty();
        return true;
    }
    QString cloudTargetLang() const {
        return usesLocalTranslation() ? QStringLiteral("不翻译") : promptNameForStored(activeTargetLang());
    }
};

struct TermsConfig {
    QString path;
};

// 鼠标长按听写：按住左键超过 holdMs 开始录音，松开停止。默认关闭；按键固定为左键，不提供其它键位
inline constexpr int kMouseHoldMinMs = 300;
inline constexpr int kMouseHoldMaxMs = 5000;
inline constexpr int kMouseHoldDefaultMs = 500;

// 界面字号（磅）。macOS 是 72 逻辑 DPI，1pt 只有 1 像素；Windows / Linux 是 96 DPI，9pt 即 12 像素。
// 版面尺寸按 12 像素文字设计，所以 mac 默认 12pt，其它平台维持原来的 9pt
#ifdef Q_OS_MACOS
inline constexpr int kUiFontBaseSize = 12;
inline constexpr int kUiFontMinSize = 9;
inline constexpr int kUiFontMaxSize = 18;
#else
inline constexpr int kUiFontBaseSize = 9;
inline constexpr int kUiFontMinSize = 7;
inline constexpr int kUiFontMaxSize = 14;
#endif

struct MouseHoldConfig {
    bool enabled = false;
    int holdMs = kMouseHoldDefaultMs;
};

struct AppConfig {
    AsrBackendKind backend = AsrBackendKind::Sherpa;
    AudioConfig audio;
    
    SherpaConfig sherpa;
    QString gladiaKey;
    QString groqKey;
    QString geminiKey;

    PolishConfig polish;

    TermsConfig terms;
    QString replaceRules;

    std::atomic<bool> continuousMode { true };
    std::atomic<bool> autoStopEnabled { true };
    std::atomic<bool> liveCaptionEnabled { true };
    int liveCaptionFontSize = 12;  
    // 字幕位置和那些肉身的失块混在一块开始了一场疯狂的边之秀这里的一场也影响到了.
    double liveCaptionX = 0.5;
    double liveCaptionY = 1.0;
    // 听写结果是否同时输入到前台窗口
    bool injectToForeground = true;
    bool barAlwaysOnTop = true;
    bool barMode = false;

    QString hotkey;
    MouseHoldConfig mouseHold;

    QString style;
    QString Language;
    QString uiFontFamily;            // 空串表示默认字体
    int uiFontSize = kUiFontBaseSize;
    bool skipUpdateReminder = false;  

    // 自动识别语言模式只用本地模型，换成云端识别后端时不生效
    bool autoLanguageActive() const {
        return backend == AsrBackendKind::Sherpa && AutoLanguage::isPair(sherpa.autoLanguage);
    }
    // 按这两个值做决定的地方都走下面的取值函数；设置界面读写的仍是原字段。
    // 自动模式下两边轮流说话，停顿长了两种语言会并进一句，所以断句静音封顶 500 毫秒，且总是边听边断句
    static constexpr int kAutoLanguageSilenceMs = 500;
    int effectiveSilenceTimeoutMs() const {
        return autoLanguageActive() ? std::min(audio.silenceTimeoutMs, kAutoLanguageSilenceMs) : audio.silenceTimeoutMs;
    }
    bool effectiveContinuousMode() const { return autoLanguageActive() || continuousMode.load(); }

    AppConfig() = default;
    AppConfig(const AppConfig& other) { *this = other; }

    AppConfig& operator=(const AppConfig& other) {
        if (this == &other) return *this;
        backend = other.backend;
        audio = other.audio;
        sherpa = other.sherpa;
        polish = other.polish;
        terms = other.terms;
        gladiaKey = other.gladiaKey;
        groqKey = other.groqKey;
        geminiKey = other.geminiKey;
        replaceRules = other.replaceRules;
        continuousMode.store(other.continuousMode.load());
        autoStopEnabled.store(other.autoStopEnabled.load());
        liveCaptionEnabled.store(other.liveCaptionEnabled.load());
        liveCaptionFontSize = other.liveCaptionFontSize;
        liveCaptionX = other.liveCaptionX;
        liveCaptionY = other.liveCaptionY;
        injectToForeground = other.injectToForeground;
        barAlwaysOnTop = other.barAlwaysOnTop;
        barMode = other.barMode;
        hotkey = other.hotkey;
        mouseHold = other.mouseHold;
        style = other.style;
        Language = other.Language;
        uiFontFamily = other.uiFontFamily;
        uiFontSize = other.uiFontSize;
        skipUpdateReminder = other.skipUpdateReminder;
        return *this;
    }

};