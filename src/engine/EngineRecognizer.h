#pragma once
#include <QHash>
#include <QList>
#include <QQueue>
#include <functional>
#include <optional>

#include "EngineProtocol.h"
#include "config/AppConfig.h"
#include "services/interfaces/local_recognizer.h"
#include "sherpa/ModelLoadCheck.h"

class EngineProcess;
class QTimer;

// @brief 主程序这边的本地识别：引擎在单独的进程里跑，崩了、卡死了都不影响主程序。
// 任务一次只交给引擎一个，没得到结果的音频留在这里，引擎重启后重做；重启、止损的规则见 onEngineGone。
// 所有函数都在界面线程调用。
class EngineRecognizer : public LocalRecognizer {
    Q_OBJECT
public:
    // 要查模型表的判断由外面传入：模型表依赖 sherpa，单测不链接它
    struct Models {
        std::function<bool(const AppConfig&)> exists;
        std::function<bool(const AppConfig&, const AppConfig&)> same;
        std::function<ModelLoadCheck::Notice(const AppConfig&, const QString& repoId, bool cudaFailed)> loadNotice;
        QString punctRepoId;
        std::function<bool(bool ok)> punctLoadFinished;   // 返回要不要提示
        std::function<bool()> punctBroken;
    };

    EngineRecognizer(QString enginePath, Models models, QObject* parent = nullptr);
    ~EngineRecognizer() override;

    bool reloadModel(const AppConfig& config) override;
    void loadModelAsync(const AppConfig& config, bool isReload) override;
    bool isModelLoaded() const override { return m_loaded.has_value(); }
    bool loadPending() const override;
    void pauseIdleTimer() override;
    void resumeIdleTimer() override;
    void transcribeAsync(const QByteArray& pcmData, int sampleRate, std::optional<QString> hotwords = std::nullopt) override;
    bool supportsUtteranceHotwords() const override { return m_streamHotwords; }

    void unloadModel() override;
    QStringList loadedRepoIds() const override { return m_loaded ? m_loadedRepos : QStringList(); }
    bool isBusy() const override { return m_sent != 0; }
    int pendingCount() const override { return int(m_tasks.size()) - (m_sent && !m_restoring ? 1 : 0); }

    // 引擎进程号，没在运行时为 0
    qint64 enginePid() const;

    static constexpr int kMaxTaskFailures = 2;      // 同一句、同一个模型弄崩几次就不再试
    static constexpr int kMaxCrashes = 3;           // 这么短的时间里崩这么多次就停下来
    static constexpr int kMaxSkipsInARow = 2;       // 接连跳过这么多句，就不是录音的问题了
    static constexpr int kCrashWindowMs = 60 * 1000;
    static constexpr int kIdleUnloadMs = 30 * 60 * 1000;
    static constexpr int kPingEverySec = 5;
    static constexpr int kSilentLimitSec = 30;      // 这么久没有任何应答就算卡死
    static constexpr int kLoadLimitSec = 180;       // 一个模型最多加载多久。实测最长 2 秒，但好几 GB 的模型从慢盘读要久得多
    static int transcribeLimitSec(qsizetype bytes, int sampleRate);

protected:
    // 与真实进程打交道的部分，单测换成假的
    virtual void startEngine();
    virtual void send(const EngineProtocol::Message& message);
    virtual void killEngine();
    virtual qint64 nowMs() const;

    void onMessage(const EngineProtocol::Message& message);
    void onEngineGone(const QString& reason);
    void onEngineUnusable(const QString& reason);   // 启动不了：重试也没用
    void tick();                                    // 每秒一次：查有没有卡死

private:
    struct Task {
        bool load = false;
        AppConfig config;
        bool isReload = false;
        QByteArray pcm;
        int sampleRate = 0;
        std::optional<QString> hotwords;
        int failures = 0;
    };

    void pump();
    void dispatch(EngineProtocol::Message message, int limitSec);
    void sendLoad(const AppConfig& config, bool isReload);
    void onLoadDone(const EngineProtocol::Message& message);
    void onLoadCrashed(bool restoring);
    void finishLoad();
    void failTranscription(const QString& error);
    void haltUnusable();
    void halt(const QString& title, const QString& cause, const QString& taskError);
    void stopEngine();
    void armIdleTimer();

    Models m_models;
    EngineProcess* m_engine = nullptr;

    QQueue<Task> m_tasks;             // 队首可能已经交给引擎
    quint64 m_nextId = 0;
    quint64 m_sent = 0;               // 已交给引擎、还没有结果的编号；0 = 引擎空闲
    bool m_restoring = false;         // 交出去的是重启后补的加载，不是队首
    bool m_running = false;
    bool m_needRestore = false;       // 引擎是新启动的，m_loaded 那套模型还没装回去

    std::optional<AppConfig> m_loaded;
    QStringList m_loadedRepos;
    bool m_streamHotwords = false;
    int m_voiceThreshold = 500;

    QString m_stage;                  // 正在加载的模型
    QHash<QString, int> m_loadCrashes;
    bool m_punctCrashed = false;
    QList<qint64> m_crashTimes;
    int m_lossesInARow = 0;           // 干活时没了、中间没有一次成功。卡死半分钟才发现，光看 1 分钟内的次数停不下来
    int m_skipsInARow = 0;
    int m_earlyDeaths = 0;            // 还没开始读模型就没了
    std::optional<AppConfig> m_haltedConfig;   // 崩得太频繁停下来时用着的设置，过一阵再试
    qint64 m_haltedAt = 0;

    QTimer* m_idleTimer = nullptr;
    bool m_idlePaused = false;
    QTimer* m_watchdog = nullptr;
    int m_silentSec = 0;
    int m_taskSec = 0;
    int m_taskLimitSec = 0;
};
