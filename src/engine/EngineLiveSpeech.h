#pragma once
#include <functional>
#include <optional>

#include "EngineProtocol.h"
#include "services/interfaces/live_speech.h"

class EngineProcess;
class QTimer;

// @brief 把断句和实时字幕交给单独的引擎进程（ime_engine --live）做，它崩溃、卡住都不影响主程序。
// 还没断成句的录音主程序自己留着一份：进程没了就重启，把这一段重新送一遍，不丢字也不重复。
// 反复出错时先停字幕，再不行就由主程序按固定长度切句，录音和识别照常。
// 只有开始录音、停止录音这几处会等引擎，都有时限。
class EngineLiveSpeech : public LiveSpeech {
    Q_OBJECT
public:
    // config 要比本对象活得久；vadPath 每次用到时现取，模型可能刚下载好
    EngineLiveSpeech(QString enginePath, const AppConfig& config, std::function<QString()> vadPath, QObject* parent = nullptr);
    ~EngineLiveSpeech() override;

    static constexpr int kStartWaitMs = 3000;
    static constexpr int kFinishWaitMs = 3000;
    static constexpr int kHearWaitMs = 2000;
    static constexpr int kScoreWaitMs = 300;           // 平时几毫秒；来不及就当作说完了
    static constexpr int kDetectorLimitSec = 20;       // 断句模型加载，或送去的录音没有进展
    static constexpr int kSegmentLimitSec = 10;
    static constexpr int kCaptionLoadLimitSec = 120;
    static constexpr int kCaptionLimitSec = 30;
    static constexpr int kMaxCrashes = 3;
    static constexpr int kCrashWindowMs = 60 * 1000;
    static constexpr int kCaptionCooldownMs = 10 * 60 * 1000;
    static constexpr int kIdleExitMs = 5 * 60 * 1000;
    static constexpr int kQuietKeepMs = 15000;         // 没人说话时也留这么长：断句会往前回看几秒
    static constexpr int kCaptionKeepMs = 30000;       // 不断句的录音只为字幕留着
    static constexpr int kReplayChunkMs = 100;         // 重送时切成平时录音那么大的块，一大块会让断句结果不同

    void reloadDetector(int silenceMs) override;
    bool ensureDetector(int silenceMs) override;
    void acceptAudio(const QByteArray& pcm, qint64 position, bool segment) override;
    QList<Sentence> finishSession() override;
    void endSession() override;
    bool hearsSpeech(const QByteArray& pcm) override;
    void loadCaptions(const QString& repoId, int numThreads) override;
    void unloadCaptions(bool wait) override;
    void forgetCaptionFailure() override;
    QString captionRepoId() const override { return m_captionRepo; }
    void restartCaptions(quint64 epoch) override;
    void cutCaptions(quint64 epoch, qint64 position, qint64 audioBegin) override;
    void setFinalText(quint64 epoch, const QString& text) override;
    void loadScorer(const QString& modelDir) override;
    float completeProbability(const QString& text) override;

    qint64 enginePid() const;

protected:
    // 测试里换成假的
    virtual void startEngine();
    virtual void send(const EngineProtocol::Message& message);
    virtual void killEngine();
    virtual void waitEngine(int ms);
    virtual qint64 nowMs() const;

    void onMessage(const EngineProtocol::Message& message);
    void onEngineGone(const QString& reason);
    void onEngineUnusable(const QString& reason);
    void tick();
    void exitIfIdle();

private:
    enum class Detector { None, Pending, Ready, Failed };

    void handle(const EngineProtocol::Message& message);
    void start();
    void stop();
    void sendDetector();
    void sendCaptionLoad();
    void sendAudio(const QByteArray& pcm, qint64 position);
    void sendSimple(EngineProtocol::Type type, quint64 epoch = 0);
    bool waitUntil(int ms, const std::function<bool()>& done);
    void dropCaptions();
    void loadScorerWhenReady();
    void dropScorer();
    void flushDeferred();
    void enterFallback(const QString& title, const QString& cause);
    void cutByLength();
    void leaveSession();

    qint64 samples(int ms) const;
    qint64 bufferEnd() const { return m_bufferBegin + m_buffer.size() / 2; }
    void trimBuffer(qint64 position);
    QList<Sentence> takeRest();
    void reportSpeaking(bool speaking);

    const AppConfig& m_config;
    std::function<QString()> m_vadPath;
    EngineProcess* m_engine = nullptr;
    QTimer* m_watchdog = nullptr;
    QTimer* m_idleTimer = nullptr;

    bool m_running = false;
    bool m_inUse = false;          // 正在录音（或马上要录）
    bool m_starting = false;       // ensureDetector 正在等检测器
    bool m_admitted = false;       // 已经答应可以录（要断句的录音），之后出什么错都不能丢字
    bool m_fallback = false;       // 本次录音不再用引擎
    Detector m_detector = Detector::None;
    bool m_detectorProven = false; // 按现在的设置加载成功过
    int m_silenceMs = 0;

    // 还没断成句的录音，以及引擎处理到了哪里
    QByteArray m_buffer;
    qint64 m_bufferBegin = 0;
    bool m_segment = false;
    qint64 m_segmentedTo = 0;
    qint64 m_captionedTo = 0;
    qint64 m_spokeTo = 0;          // 最后一次听到人声的位置
    qint64 m_heardTo = 0;          // 听过的最远处，重启重送时不退回
    qint64 m_replayEnd = 0;        // 重送的部分到这里为止，期间“开始/停止说话”不往外报
    int m_segmentStallSec = 0;
    int m_captionStallSec = 0;

    bool m_speaking = false;
    bool m_reportedSpeaking = false;
    bool m_speechSeen = false;     // 留着的录音里有人说过话

    QString m_captionRepo;         // 要用的字幕模型，加载中也算
    int m_captionThreads = 1;
    bool m_captionReady = false;
    quint64 m_epoch = 0;
    QString m_badCaptionRepo;      // 多次弄崩引擎的字幕模型，过一阵才再试
    qint64 m_badCaptionAt = 0;

    enum class Scorer { None, Loading, Ready };
    QString m_scorerDir;           // 空：没有，或者它弄崩过引擎，不再用
    Scorer m_scorer = Scorer::None;
    bool m_scoring = false;        // 还在 completeProbability 里
    quint64 m_scoreAsked = 0;      // 这次打分引擎还没回答，可能已经不等了；引擎这时出事就算它的
    float m_score = -1.f;
    // 等打分时收到的消息先放着，回到事件循环再处理：调用方正处理着一句的结果，这时冒出下一句会乱序
    QList<EngineProtocol::Message> m_deferred;
    std::optional<QString> m_deferredGone;

    quint64 m_nextId = 0;
    quint64 m_waiting = 0;         // 正在等 Finish / HearsSpeech 的回应；引擎中途没了就清零
    bool m_heard = true;
    QList<Sentence> m_rest;
    QList<qint64> m_crashTimes;
};
