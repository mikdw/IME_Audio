#pragma once
#include <QByteArray>
#include <QList>
#include <QObject>
#include <atomic>
#include <memory>
#include <vector>

#include "cxx-api.h"
#include "config/AppConfig.h"
#include "SegmentPadding.h"
#include "SpeechSpanTracker.h"

// @brief 连续模式的断句器：把源源不断的麦克风音频切成一句一句，交给识别。
// 断句：静音达到「断句静音时长」时由 VAD 判句末；一直说不停则累计到 20 秒上限时，在最近 10 秒最长停顿处强切，
// 切点之后的音频作「切段残留」拼到下一句开头，不丢字；用户停止时 finishSession() 一并交出。
// 有实时字幕的流式识别时，它听到而 VAD 漏掉的音频也保留（判定规则见 SpeechSpanTracker）；没有时行为只由 VAD 决定。
class SpeechSegmenter : public QObject {
    Q_OBJECT
public:
    explicit SpeechSegmenter(const AppConfig& config, int sampleRate, QObject* parent = nullptr);

    // 结束本次录音会话（须在本对象所在线程调用）：返回还没输出的语音段，并把状态清空，
    // ends 与返回值一一对应：每句音频结束处的绝对采样位置
    QList<QByteArray> finishSession(QList<qint64>* ends = nullptr);

    bool isReady() const { return m_ready.load(); }

    // 这段录音里有没有人声（须在本对象所在线程调用）。比断句用的检测灵敏得多：只用来分辨「说了话」和「只有噪声」
    bool hearsSpeech(const QByteArray& pcm);

public slots:
    // position：这一块第一个采样在整个录音过程中的绝对位置（单调递增，跨会话不归零）
    void processChunk(const QByteArray chunk, qint64 position);
    void reloadDetector();
    // 流式识别的进度：新出的词，以及文字已确定到的位置
    void onStreamProgress(const QList<StreamWord>& words, qint64 front);

signals:
    void speechStarted();
    void speechEnded();
    // 紧接着的 sentenceReady 那一句音频结束处的绝对采样位置
    void sentenceEnd(qint64 position);
    void sentenceReady(const QByteArray& pcmData, int sampleRate);
    void errorOccurred(const QString& title, const QString& cause = {});

private:
    void feedDetector(const QByteArray& chunk);
    void reportSpeakingChange(qint64 now);
    void updateSpeaking();
    void rebase(qint64 position);
    void pollTracker();
    std::vector<float> takeSpan(const SpeechSpanTracker::Span& span);
    void emitSpan(const SpeechSpanTracker::Span& span);
    // head：samples 开头在 m_history 里的下标
    void extendHead(std::vector<float>& samples, int64_t extendFrom, int64_t head) const;
    SpeechSpanTracker::Settings trackerSettings() const;
    void emitFinishedSentences();
    void emitLeftoverAfterCut();
    void cutIfTooLong();

    int64_t segmentLimitSamples() const;
    void cutAtPause(const std::vector<float>& segment);
    // 在 samples 末尾的一段范围内找切点：优先用短门槛 VAD 找停顿，找不到再找最安静处
    size_t findPauseCut(const std::vector<float>& samples, size_t searchFrom);
    size_t findQuietCut(const std::vector<float>& samples, size_t searchFrom) const;

    std::vector<float> takeWithLeftover(const std::vector<float>& segment);
    QByteArray toPcm16(const std::vector<float>& samples) const;
    void emitSentence(const std::vector<float>& samples, qint64 end);
    void clearPadding();
    std::vector<float> padFinished(const sherpa_onnx::cxx::SpeechSegment& segment, bool carried);
    void resetState();

    static constexpr int kCutSearchMs = 10000;
    static constexpr int kPauseSilenceMs = 150;   // 找切点时，多长的静音算一次停顿
    // hearsSpeech 用两组参数，任一组认得出就算有人声：这一组管被噪声盖住的话，m_pauseVad 管很短的单字（「不」「嗯」）。
    // 实测按住 1.8 秒：噪声不大于人声时基本都认得出，大 7 dB 时约九成，再大就越来越靠不住；
    // 只有噪声时，忽高忽低的噪声误报约 4%，平稳的噪声没有误报；背景音乐分不出来，会当成人声
    static constexpr float kFaintThreshold = 0.15f;
    static constexpr float kFaintSpeechSeconds = 0.2f;
    static constexpr int kPrePadMs = 300;
    static constexpr int kPostPadMs = 200;
    static constexpr int kPreRollLookbackMs = 1300;

    const AppConfig& m_config;
    int m_sampleRate;

    std::unique_ptr<sherpa_onnx::cxx::VoiceActivityDetector> m_vad;
    std::unique_ptr<sherpa_onnx::cxx::VoiceActivityDetector> m_pauseVad;
    std::unique_ptr<sherpa_onnx::cxx::VoiceActivityDetector> m_faintVad;
    std::atomic<bool> m_ready{ false };                                   // m_vad 已创建，供录音线程查询

    bool m_isSpeaking = false;        // VAD 的判断
    bool m_reportedSpeaking = false;  // 对外：VAD 或文字主导
    int64_t m_speechSamples = 0;
    int64_t m_samplesSinceCut = 0;
    std::vector<float> m_leftover;    // 切段残留：上次切点之后的音频，拼到下一句开头
    PcmHistory m_history;
    PreRoll m_preRoll;
    int64_t m_paddedEnd = 0;
    SpeechSpanTracker m_tracker;
    qint64 m_base = 0;                // m_history / VAD 下标 0 对应的绝对位置
    int64_t m_leftoverEnd = 0;        // 切段残留末尾的绝对位置
};
