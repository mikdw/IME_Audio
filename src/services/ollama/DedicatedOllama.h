#pragma once
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;

// @brief 给翻译 / 润色单独起的 `ollama serve`。
// 用户自己的 Ollama 起的 llama-server 默认带 8 GB 提示词缓存，边听边译时内存随句数上涨；
// 单独起一个就能关掉缓存、换用不带看图部件的纯文字版，而不必改用户的 Ollama 设置。
// 服务用不了时退回用户自己的 Ollama；只是纯文字版做不成时，在这个服务上用原模型。跑在界面线程，除 stop() 外全部异步。
class DedicatedOllama : public QObject {
    Q_OBJECT
public:
    struct Endpoint {
        QString baseUrl;
        QString servedModel;
        quint64 generation = 0;   // 0：用户自己的 Ollama
    };
    struct Options {
        QString cliPath;          // 空：不启用
        QString stateFile;
        int startTimeoutMs = 10000;
        int probeTimeoutMs = 5000;
        // 某个模型有请求在等、却这么久一句都没答出来，就当它挂住了。看这个模型有没有进展，不按单句计时：
        // 句子积压时排在后面的等得久，但服务是好的。上层总时限 150 秒，要留出改走用户 Ollama 的余地
        int silenceTimeoutMs = 90000;
        int fallbackWaitMs = 30000;   // 改走用户 Ollama 后，最多等它这么久再重新起服务
        int killAfterMs = 3000;   // SIGTERM 之后多久改用 SIGKILL
        QString defaultUrl = QStringLiteral("http://localhost:11434");   // 测试换成随机端口，避免碰真的 Ollama
    };
    using ResolveCallback = std::function<void(const Endpoint&)>;

    explicit DedicatedOllama(Options options, QObject* parent = nullptr);
    ~DedicatedOllama() override;

    // 软件开着时才装好 Ollama 的，装好后补上路径就能启用
    void setCliPath(const QString& path) { m_options.cliPath = path; }
    // 一定会回调一次（析构时未完成的除外：程序正在退出）；用不了专用服务时回 {用户地址, model, 0}
    void resolve(const QString& customUrl, const QString& model, ResolveCallback done);
    // 发给专用服务的请求真正发出 / 结束。同一地址最多 6 条连接，句子积压时后面的还在本程序里排队，
    // 不能从交出去那一刻就开始计时。httpStatus：服务端回的状态码，没收到回复为 0
    void requestSent(const Endpoint& endpoint);
    void reportResult(const Endpoint& endpoint, bool ok, int httpStatus = 0);
    // 发给用户 Ollama 的请求开始 / 答完（不论成败）
    void userRequestStarted(const QString& customUrl, const QString& model);
    void userRequestFinished(const QString& customUrl, const QString& model);
    // 模型重新下载过：下次重新解析，之前放弃的模型也再试
    void forgetModels();
    // 原模型已删时，经这个地址的 Ollama 删掉对应的纯文字版
    void purgeOrphanVariants(const QString& customUrl);
    // 结束服务（连同 llama-server），最多阻塞几秒
    void stop();
    qint64 processId() const;   // 没在跑返回 0
    static bool isTextOnlyVariant(const QString& model) {
        return model.startsWith(QLatin1String("imeaudio/text-only:"), Qt::CaseInsensitive);
    }

private:
    using Key = QPair<QString, QString>;   // (归一化后的用户地址, 模型)
    // 改走过用户 Ollama 的模型
    struct Fallback {
        QElapsedTimer since;
        bool answered = false;   // 那边答过一句，说明模型已加载好
    };
    // 一个模型已经发给专用服务、还没答完的请求
    struct Pending {
        int count = 0;
        QDeadlineTimer deadline;   // 到这时还没有一句答完，就当它挂住了
    };
    struct Request {
        QString customUrl;
        QString model;
        ResolveCallback done;
    };
    // 已发过结束信号、还没确认退干净的进程组
    struct Retired {
        qint64 pid = 0;
        qint64 startTime = -1;
        QPointer<QProcess> process;   // 上次运行留下的没有 QProcess
    };
    using ReplyHandler = std::function<void(QNetworkReply*)>;

    void pump();
    void probeUser();
    void useService(const QString& modelsDir);
    void startService(const QString& modelsDir);
    void pollVersion(quint64 generation);
    void inspectModel();
    void findVariant(const QJsonObject& original, const QString& sha);
    void createVariant(const QJsonObject& original, const QString& sha);
    static bool sameModel(const QJsonObject& original, const QJsonObject& variant, const QString& sha);
    void deleteModel(const QString& baseUrl, const QString& name);
    void finishOnService(const QString& servedModel);
    void finishOnUser();
    void fallBackToUser();
    void finishJob(const Endpoint& endpoint);

    void armSilenceTimer();
    void checkSilence();
    void failGeneration(const QString& reason);
    void restartLater(const QString& reason);
    void countFailure(const Key& key);
    void noteFallback(const Key& key);
    bool waitingForUser() const;
    Key keyFor(const QString& customUrl, const QString& model) const;
    bool gaveUp(const Key& key) const;
    void retire();
    void reapRetired(qint64 pid);
    static bool stillOurs(const Retired& entry);
    static bool stillAlive(const Retired& entry);
    void cleanUpLeftover();
    void unloadFellBack();
    QString serviceUrl() const;
    // 当前解析任务的请求：任务被取消或换掉后，迟到的回复直接丢弃
    void jobPost(const QString& baseUrl, const char* path, const QJsonObject& body, int timeoutMs, ReplyHandler handler);
    QNetworkReply* post(const QString& baseUrl, const char* path, const QJsonObject& body, int timeoutMs);

    // 单独一个：Qt 对同一地址最多 6 条连接，和翻译请求共用时，句子一积压查询就排队到超时，被误当成没有回应
    QNetworkAccessManager* m_manager;
    Options m_options;

    QList<Request> m_queue;
    bool m_jobActive = false;
    bool m_jobOnService = false;   // 当前任务已经依赖专用服务
    bool m_jobUserHasModel = false;   // 刚从用户的 Ollama 查到过这个模型
    quint64 m_jobSeq = 0;
    quint64 m_jobEpoch = 0;
    Request m_job;
    Key m_jobKey;

    QHash<Key, Endpoint> m_cache;
    QSet<QString> m_foreignUrls;           // 模型目录不在本机的地址（端口转发、Docker）
    QHash<QString, QSet<Key>> m_served;    // "代:发送名" → 用它的请求方，用于失败后记账
    QHash<Key, Fallback> m_fellBack;       // 专用服务恢复后要让用户的 Ollama 卸载它们
    QHash<Key, int> m_userInFlight;        // 用户的 Ollama 还没答完的请求数
    quint64 m_epoch = 0;

    QProcess* m_process = nullptr;
    qint64 m_pid = 0;
    qint64 m_startTime = -1;
    int m_port = 0;
    bool m_ready = false;
    QHash<QString, Pending> m_pending;     // 发送名 → 这一代已发出、还没答完的请求。按模型分开，免得一个挂住被另一个的回答掩盖
    QString m_modelsDir;
    quint64 m_generation = 0;
    QHash<Key, int> m_failures;            // 连续失败次数；空键记服务本身，其余按模型记
    bool m_purging = false;
    QList<Retired> m_retiring;
    QTimer m_startTimer;
    QTimer m_silenceTimer;
    QElapsedTimer m_startClock;
};
