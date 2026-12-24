#pragma once
#include <cstdint>
#include <deque>
#include <optional>

// @brief 实时字幕流式识别出的一个词：在录音中的绝对采样位置，以及是否是一个词的开头（中日文每个字都算）
struct StreamWord {
    int64_t pos = 0;
    bool wordStart = false;
};

// @brief 断句判定：VAD 和流式识别任一方听到说话就保留音频。纯逻辑，位置单位一律是采样点。
//
// 干净录音里每个词都落在 VAD 段内，本类只旁观，断句完全由 VAD 决定。背景音乐 / 噪声下 VAD 会漏掉大半，
// 这时流式识别仍在出字：连续出现 VAD 没覆盖的词就转入「文字主导」，期间 VAD 段只合并不单独成句，
// 直到 VAD 和流式都安静够「断句静音时长」，整段交出。
class SpeechSpanTracker {
public:
    struct Settings {
        int sampleRate = 16000;
        int silenceMs = 800;      // 断句静音时长
        int limitMs = 20000;      // 单句最长
        int minSpeechMs = 300;    // VAD 判定开口所需时长，用来反推开口位置
    };
    struct Span {
        int64_t begin = 0;
        int64_t end = 0;
    };
    struct SegmentVerdict {
        bool absorbed = false;    // 文字主导中：这一段并入当前句，不单独交出
        int64_t extendFrom = -1;  // 非 -1：照常交出，但句首要向前延伸到这里（前面有一个 VAD 没听到的词）
    };

    static constexpr int kPreMs = 300;          // VAD 段首补的余量，与断句器一致
    static constexpr int kCoverMs = 600;        // 词落在 VAD 段前后这么远之内，算 VAD 听到了
    static constexpr int kWordWindowMs = 3000;  // 这么久之内出现两个没覆盖的词才转入文字主导
    static constexpr int kNearMs = 5000;        // 离上一句结尾不远就直接接上
    static constexpr int kLookBackMs = 1500;    // 否则从第一个没覆盖的词往前这么远开始
    static constexpr int kTailMs = 500;         // 最后一次活动之后保留的尾巴
    static constexpr int kStallMs = 4000;       // 流式解码落后超过这么多，视为不可用，不再等它
    static constexpr int kMinSpanMs = 100;
    static constexpr int kCutSearchMs = 10000;  // 超长时在最后这么长里找切点
    // 断句器留存的音频要比单句上限多出这么多：装得下流式出字的延迟和向前回看
    static constexpr int kHistoryMarginMs = 15000;

    explicit SpeechSpanTracker(const Settings& settings);

    // 新的录音会话：position 之前的音频与文字一概不再理会
    void reset(int64_t position);

    // 每处理完一块音频调用：now 是已收到音频的末尾
    void onAudio(int64_t now, bool vadSpeaking);
    SegmentVerdict onVadSegment(int64_t begin, int64_t end);

    // 流式识别的进度：新出的词，以及「文字已确定到哪」（front 之后有没有词还不知道）。
    // 词先排队，applyWords 时才处理：流式线程可能跑在断句线程前面，VAD 还没看到的位置不能判覆盖
    void onWord(const StreamWord& word);
    void onFront(int64_t front);
    void applyWords();

    // 断句器照常交出了一句（到 end 为止）。carried：切段残留还在手里，下一句必须从 end 接起
    void onEmitted(int64_t end, bool carried);

    bool textLed() const { return m_led; }
    // 文字主导且静音够久：返回要交出的整段
    std::optional<Span> takeFinishedSpan();
    // 文字主导且超过单句上限：返回可切的范围，调用方在其中找安静处后调用 cutAt
    std::optional<Span> overLimit() const;
    int64_t cutSearchSamples() const;
    Span cutAt(int64_t position);
    // 停止录音：交出进行中的文字主导段，或还没等到第二个词的那一小段
    std::optional<Span> finish();

private:
    int64_t samples(int ms) const { return static_cast<int64_t>(ms) * m_settings.sampleRate / 1000; }
    bool stalled() const;
    void apply(const StreamWord& word);
    void startLed(int64_t firstActivity);
    void dropUncoveredBefore(int64_t position);
    std::optional<Span> span(int64_t begin, int64_t end);

    Settings m_settings;
    int64_t m_floor = 0;       // 会话起点
    int64_t m_now = 0;
    int64_t m_front = 0;
    int64_t m_emitted = 0;     // 已交出音频的末尾
    int64_t m_vadEnd = 0;
    int64_t m_vadOnset = 0;
    int64_t m_lastWord = 0;
    int64_t m_start = 0;
    bool m_vadSpeaking = false;
    bool m_led = false;
    bool m_carried = false;
    bool m_loose = false;      // 当前这一段里有过 VAD 没覆盖的词
    bool m_sticky = false;     // 上一段有漏听：下一次 VAD 开口就直接文字主导
    std::deque<int64_t> m_uncovered;
    std::deque<StreamWord> m_queue;
};
