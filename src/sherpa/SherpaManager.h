#pragma once
#include <QObject>
#include <QString>
#include <QQueue>
#include <QThread>
#include <QTimer>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>
#include <memory>
#include <optional>

#include "config/AppConfig.h"
#include "services/interfaces/local_recognizer.h"
#include "SherpaPunctuator.h"
#include "SherpaConfig.h"

// @brief 本地识别引擎：模型加载与识别在一个工作线程里排队执行。
// macOS 上它跑在引擎进程（tools/ime_engine）里，主程序经 EngineRecognizer 使用；其它平台直接在主程序里
class SherpaManager : public LocalRecognizer
{
    Q_OBJECT
public:
    explicit SherpaManager(QObject* parent = nullptr);
    ~SherpaManager();

    void loadModel(const AppConfig& config, bool isReload = false);
    bool reloadModel(const AppConfig& config) override;
    void unloadModel() override;

    void pauseIdleTimer() override;
    void resumeIdleTimer() override;

    bool isModelLoaded() const override;
    bool loadPending() const override;
    QString loadedRepoId() const;
    QStringList loadedRepoIds() const override;
    bool isBusy() const override;
    int  pendingCount() const override;
    // 每次真正换上新模型加一：引擎进程据此告诉主程序，现在用的是不是这次要的那套设置
    int loadSerial() const { return m_loadSerial; }
    // 关掉时不加载神经标点：它的文件会让引擎进程崩溃时用
    void setPunctuationEnabled(bool on) { m_punctuationEnabled = on; }
    void setVoiceThreshold(int threshold) { m_voiceThreshold = threshold; }

public slots:
    void loadModelAsync(const AppConfig& config, bool isReload) override;
    void transcribeAsync(const QByteArray& pcmData, int sampleRate, std::optional<QString> hotwords = std::nullopt) override;
    bool supportsUtteranceHotwords() const override { return m_streamHotwords; }
    void shutdown(); 
    void workerLoop(); 

signals:
    void queueSizeChanged(int pendingCount);
    // 以下都在工作线程里发出，直接连接才赶得上在崩溃之前送出去
    void loadStageStarted(const QString& repoId);     // 马上要把这个模型交给 sherpa
    void punctLoadChecked(bool ok);
    void recognizerLoadFailed(const AppConfig& config, const QString& repoId, bool cudaFailed);
    void progressed();                                // 长录音又识别完一段

private:
    void armIdleTimer();
    // 语种判定要用的识别信息；长录音分段识别时逐段累加
    struct Detail {
        QMap<QString, int> tagChars;   // 语种标签 → 带该标签的文字量
        double logProbSum = 0;
        int tokens = 0;
        QString tag() const;           // 文字最多的那个标签
    };
    // 一个离线识别器和用它解码时的参数
    struct Decoder {
        const sherpa_onnx::cxx::OfflineRecognizer* recognizer = nullptr;
        DecodeLimit limit;
        QString repoId;
        double tailSeconds = 0;        // 音频末尾补的静音
        Detail* detail = nullptr;
    };

    // 这两个都在持有 m_recognizerMutex 时调用
    void loadAutoModels(const AppConfig& config, bool isReload);
    void releaseRecognizers();

    bool transcribeSync(QByteArray pcmData, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError, QString* outLanguage);
    bool transcribeAuto(const std::vector<float>& samples, int sampleRate, QString* outText, QString* outError, QString* outLanguage);
    // 超过模型单次上限时分段识别
    bool decode(const Decoder& decoder, const std::vector<float>& samples, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError);
    // maxTokens：最多输出多少个 token，0 = 用模型默认值
    bool transcribeOffline(const Decoder& decoder, const std::vector<float>& samples, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError, int maxTokens = 0);
    bool transcribeOnline(const std::vector<float>& samples, int sampleRate, QString* outText, QString* outError);
    bool transcribeLong(const Decoder& decoder, const std::vector<float>& samples, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError);

    enum class TaskType { Transcribe, Load, Unload };

    struct PendingTask {
        TaskType type;
        QByteArray pcmData;  
        int sampleRate = 0;   

        AppConfig config;   
        bool isReload = false;
        std::optional<QString> hotwords;
    };

    RecognizerKind m_kind = RecognizerKind::None;
    DecodeLimit m_decodeLimit;
    std::atomic<bool> m_streamHotwords{ false };
    std::unique_ptr<sherpa_onnx::cxx::OfflineRecognizer> m_offlineRecognizer;
    std::unique_ptr<sherpa_onnx::cxx::OnlineRecognizer>  m_onlineRecognizer;
    // 自动识别语言模式：非空即已按该组合加载，此时 m_offlineRecognizer 是 SenseVoice
    QString m_autoLanguage;
    std::unique_ptr<sherpa_onnx::cxx::OfflineRecognizer> m_specialRecognizer;   // en 组合没有
    DecodeLimit m_specialLimit;
    QString m_specialRepoId;

    SherpaPunctuator* m_punctuator = nullptr;
    std::atomic<int> m_loadSerial{ 0 };
    std::atomic<bool> m_punctuationEnabled{ true };
    std::atomic<bool> m_isLoaded{ false };
    std::atomic<bool> m_busyFlag{ false };
    std::atomic<bool> m_stopWorker{ false };
    std::atomic<bool> m_unloading{ false };   // 正在等当前识别结束以便卸载：长录音不必识别完

    QString m_currentRepoId;
    GpuProvider m_loadedProvider = GpuProvider::Unknown;
    bool m_loadedRequestedCuda = false;
    AppConfig m_configCopy;
    // 只改语音门槛不会重新加载模型，m_configCopy 里的可能是旧值
    std::atomic<int> m_voiceThreshold{ 500 };

    static constexpr int kIdleUnloadMs = 30 * 60 * 1000;
    QTimer* m_idleTimer = nullptr;
    std::atomic<bool> m_idlePaused{ false };

    mutable QMutex m_recognizerMutex; 

    QQueue<PendingTask> m_queue;
    int m_loadsInFlight = 0;     
    AppConfig m_lastLoadRequest; 
    mutable QMutex m_queueMutex;
    QWaitCondition m_queueNotEmpty;

    QThread* m_workerThread;

};
