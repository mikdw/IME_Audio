#pragma once
#include <QObject>
#include <QProcess>
#include <QString>
#include <QQueue>
#include <QSet>
#include <QUrl>
#include <QFileInfo>
#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <memory>
#include <functional>
#include <optional>
#include <variant>

#include "config/AppConfig.h"
#include "utils/DownloadManager.h"
#include "utils/ProcessManager.h"
#include "services/interfaces/workflow_interfaces.h"
#include "SherpaPunctuator.h"
#include "SherpaConfig.h"


class SherpaManager : public ISherpaRecognizer
{
    Q_OBJECT
public:
    explicit SherpaManager(QObject* parent = nullptr);
    ~SherpaManager();

    void loadModel(const AppConfig& config, bool isReload = false);
    bool reloadModel(const AppConfig& config) override;
    void unloadModel();

    void pauseIdleTimer() override;
    void resumeIdleTimer() override;

    bool isModelLoaded() const override;
    bool loadPending() const override;
    QString loadedRepoId() const;
    QStringList loadedRepoIds() const;     // 自动识别语言模式下还有外语专用模型
    bool isBusy() const;       
    int  pendingCount() const;   

public slots:
    void loadModelAsync(const AppConfig& config, bool isReload) override;
    void transcribeAsync(const QByteArray& pcmData, int sampleRate, std::optional<QString> hotwords = std::nullopt) override;
    bool supportsUtteranceHotwords() const override { return m_streamHotwords; }
    void shutdown(); 
    void workerLoop(); 

signals:
    void queueSizeChanged(int pendingCount);
    void loadFailed(const QString& title, const QString& cause);
    void loadProviderResolved(const GpuLoadResult& result);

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

    bool transcribeSync(const QByteArray& pcmData, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError, QString* outLanguage);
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

class SherpaInstaller : public QObject
{
    Q_OBJECT
public:
    explicit SherpaInstaller(QNetworkAccessManager* nam, QObject* parent = nullptr);
    void uninstallAll();
    void installModel(const QString& repoId);
    void cancelInstall(const QString& repoId);
    bool uninstallModel(const QString& repoId);
    void ensurePunctModel(const QString& repoId, bool autoModel);
    void ensureStreamingModel(const QString& language);

    void ensureVadModel();

    bool isInstalling(const QString& repoId) const;
    bool isWritingModels() const;   // 有下载或解压正在往模型目录里写；VAD、标点模型不在那里，不算
    static bool isInstalled(const QString& repoId);

signals:
    void installationFinished(bool ok, const QString& msg);
    
    void installGroupStarted(const QString& repoId, const QString& displayName, int totalFiles);
    void installGroupFinished(const QString& repoId, bool success, const QString& msg);
    // 用户主动取消（先于下载层报告"组失败"发出，界面据此不把它当成失败）
    void installCancelled(const QString& repoId);

    void installFileProgress(const QString& repoId, const QString& filename, qint64 recv, qint64 total, int overallPercent);
    void installFileFinished(const QString& repoId, const QString& filename);
    void installFileError(const QString& repoId, const QString& filename, const QString& error);

    void extractStarted(const QString& repoId, int totalLines);
    void extractProgress(const QString& repoId, int current, int total);
    void extractFinished(const QString& repoId, bool success);
    void extractFailed(const QString& repoId, const QString& cause);

    void loadModel(const QString& repoId, bool success, const QString& msg);

    // 伴随模型就绪：不走 loadModel，否则会误触发主模型预热和"模型加载成功"提示
    void streamingModelReady(const QString& repoId);

    void vadModelReady(bool success, const QString& msg);

private slots:
    void onGroupFileProgress(const QString& groupId, const QString& taskId, const QString& filename,
                            qint64 received, qint64 total, int overallPercent);
    void onGroupFileFinished(const QString& groupId, const QString& taskId, const QString& filename);
    void onGroupFileError(const QString& groupId, const QString& taskId, const QString& filename, const QString& error);
    void onGroupFinished(const QString& groupId, bool success);
    void onSherpaExtractFinished(const QString& groupId, bool ok, const QString& error = QString());

private:
    DownloadManager* m_downloadManager = nullptr;
    QHash<QString, ModelInstallManifest> m_activeManifests;
    QSet<QString> m_companionGroups;
    TaskQueueManager* m_extractQueue = nullptr;
};


struct DependencyResource {
    QString archiveName; 
    QUrl url;
    bool isCuda;
};

class SherpaDependencyManager : public QObject
{
    Q_OBJECT
public:
    explicit SherpaDependencyManager(QNetworkAccessManager* nam, QObject* parent = nullptr);
    void checkAndRepairDependencies(const QString& targetDir, bool useCuda, Downloader* downloader);

signals:
    void progress(const QString& msg, int percent);
    void finished(bool success, const QString& message);

private slots:
    void onDownloadFinished(const QString& path);
    void onDownloadError(const QString& err);

private:
    void startNext();

    QString m_targetDir;
    Downloader* m_downloader = nullptr;
    QList<DependencyResource> m_queue;
    int m_currentIndex = 0;
    bool m_isCuda = false;
};
