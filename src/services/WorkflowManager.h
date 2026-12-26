#ifndef WORKFLOWMANAGER_H
#define WORKFLOWMANAGER_H

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>
#include <QQueue>
#include <QSet>
#include <QTimer>
#include <functional>
#include <optional>
#include "config/AppConfig.h"
#include "utils/PlatformPermissions.h"
#include "interfaces/workflow_interfaces.h"
#include "UtteranceJoiner.h"

enum class WorkflowState {
    Idle,
    Loading,
    Recording,
    Transcribing,
    Processing,
    Stopping,
    Error
};

enum class WorkflowEvent {
    StartRequested,
    ModelLoaded,
    ModelLoadFailed,
    UtteranceCaptured,
    UtteranceTranscribed,
    AllTranscribed,
    StopRequested,
    ErrorOccurred,
    ErrorHandled
};

class WorkflowManager : public QObject {
    Q_OBJECT
public:
    explicit WorkflowManager(const AppConfig &config, QObject *parent = nullptr);

    void initialize(IRecorder *recorder,
                    ITranscription *transcription,
                    ISherpaModel* sherpManager);

    void start();                            
    void stop();
    // 停止且丢弃还没送出的录音（按住说话时按得太短，视为误触）
    void cancel();
    void applyRecorderConfig();               
    void preloadModel(const AppConfig& cfg);  
    // 文件转录期间置真：它逐段提交识别，中途换模型会让同一份文件的后半段用上另一个模型。
    // 这期间的预加载只记下来，放开时按那一刻的设置加载一次
    void setPreloadHeld(bool held);
    void togglePause();                      
    WorkflowState state() const;
    int pendingCount() const { return m_pending; }

    void setInjectFilter(std::function<bool(const QString&)> filter) { m_injectFilter = std::move(filter); }
    void setInjectEnabled(bool enabled) { m_injectEnabled = enabled; }
    bool injectEnabled() const { return m_injectEnabled; }

    // 默认是真实的注入与权限查询；测试换掉，免得往前台窗口打字、结果随本机授权而变
    void setInjector(std::function<bool(const QString&)> injector) { m_injector = std::move(injector); }
    void setAccessibilityProbe(std::function<PlatformPermissions::Status()> probe) { m_accessibilityProbe = std::move(probe); }

    // 断句判断：返回文字说完的概率（0..1，< 0 表示不可用）；未设置（模型缺失）就不扣段
    void setCompletionScorer(std::function<float(const QString&)> scorer) { m_completionScorer = std::move(scorer); }
    static constexpr float kHoldBelow = 0.3f;
    static constexpr int kMergeMaxGapMs = 3000;
    static constexpr int kMergeMaxMs = 30000;

signals:
    void stateChanged(WorkflowState newState);
    void transcriptionResultReady(const QString &finalText);
    // language：自动识别语言模式下这一句的语言代码，普通模式为空
    void utterancePending(quint64 seq, const QString &sourceText, const QString &language);
    void utteranceTranslated(quint64 seq, const QString &sourceText, const QString &finalText, const QString &language);
    // id 供实时字幕把正式结果对回原来那一句；对不上号的结果 id 为 0
    // merged：这一句是扣下的上一段拼上本段重识别的
    void utteranceAccepted(quint64 id, bool merged);
    void utteranceFinished(const QString &finalText, quint64 id);
    // 这一句已经作为一行交给界面（或确定不会有行）：实时转录页的“正在说的话”随之撤掉它。
    // 紧跟在让界面加行的信号之后同步发出，两处之间不会重绘
    void utteranceSettled(quint64 id);
    // 这一句识别出的原文（翻译、后处理之前），实时字幕用它认领迟到的末字。同一句可能发两次
    void utteranceRecognized(quint64 id, const QString &rawText);
    void errorOccurred(const QString &title, const QString &cause = {});
    void injectFailed(const QString &text);
    // 缺系统权限单独报，不走 errorOccurred：界面要给常驻的提示窗。每次录音最多各一次
    void accessibilityDenied();
    void microphoneDenied();

private slots:
    void onUtteranceReady(const QByteArray& pcmData, int sampleRate);
    void onUtteranceTranscribed(bool success, const QString& rawText, const QString& finalText, const QString& errorMsg);
    void onInjectText(const QString& text);
    void onModelLoadFinished(bool ok);
    void onRecorderError(const QString& title, const QString& cause);

private:
    void startRecording();
    void stopRecording();

    void transitionTo(WorkflowState newState, WorkflowEvent evt);
    bool canTransition(WorkflowState from, WorkflowEvent evt, WorkflowState &out) const;
    void proceedToRecording();
    void abortRecording(WorkflowEvent evt);

    std::function<bool(const QString&)> m_injectFilter;
    bool m_injectEnabled = true;
    QQueue<QString> m_injectQueue;
    bool m_injecting = false;
    void processInjectQueue();
    std::function<bool(const QString&)> m_injector;
    std::function<PlatformPermissions::Status()> m_accessibilityProbe = &PlatformPermissions::accessibilityStatus;
    bool m_accessibilityReported = false;

    IRecorder *m_recorder = nullptr;
    ISherpaModel* m_sherpaManager = nullptr;
    ITranscription *m_transcription = nullptr;

    const AppConfig& m_config;
    bool m_preloadHeld = false;
    bool m_preloadWaiting = false;
    WorkflowState m_currentState = WorkflowState::Idle;
    int m_pending = 0;
    // 转录结果按提交顺序回来，出队即得到对应句子的 id
    QQueue<quint64> m_utteranceIds;
    quint64 m_nextUtteranceId = 0;

    // 输出前按句间停顿接句；停顿与 m_utteranceIds 同序出入队
    void injectJoined(const QString& text, int gapMs);
    void finishJoin();
    UtteranceJoiner m_joiner;
    QQueue<int> m_utteranceGaps;
    QElapsedTimer m_clock;
    qint64 m_lastVoiceStopMs = -1;
    int m_gapBeforeSpeechMs = -1;
    bool m_speechStarted = false;   // 上一句交出后又检测到说话；否则是强制切段的后半句

    // 没说完的段扣下：下一段及时到来就拼音频重识别，否则原样放行。只扣一次，合并结果不再扣
    struct Audio {
        QByteArray pcm;
        int sampleRate = 0;
        bool merged = false;
        QString heldText;   // 合并识别失败时退回扣下的原文
        quint64 heldId = 0;
    };
    struct Held {
        QString text;
        Audio audio;
        int gapMs = 0;
        quint64 id = 0;
    };
    bool tryHold(const QString& rawText, const QString& finalText, const Audio& audio, int gapMs, quint64 id);
    void releaseHeld();
    void deliver(const QString& finalText, int gapMs);
    void settle(quint64 id);
    void settleSequence(quint64 seq);
    QHash<quint64, quint64> m_sequenceIds;   // 识别序号 → 句子 id
    QSet<quint64> m_settledEarly;            // 先于识别结果就结算了的句子；结果回来即移除
    std::function<float(const QString&)> m_completionScorer;
    QQueue<Audio> m_utteranceAudio;
    std::optional<Held> m_held;
    QTimer m_holdTimer;

    bool m_stopRequested = false;
    bool m_discarding = false;

};

#endif
