#pragma once
#include <QString>
#include <functional>
#include <optional>
#include <vector>

#include "PauseCut.h"
#include "cxx-api.h"

struct AppConfig;

// 把一整段音频过一遍 VAD，返回其中的人声段（下标相对 samples 开头）。会先复位 vad；
// cancelled 返回 true 时提前结束，只返回已经扫到的部分
std::vector<SampleRange> scanSpeech(const sherpa_onnx::cxx::VoiceActivityDetector& vad, const float* samples, size_t count,
                                    const std::function<bool()>& cancelled = {});

// @brief 在一整段录好的音频里找人声：切开长录音时用来定停顿、分辨哪一段没人说话。
// 每次临时建 VAD，用完即弃；跟着麦克风实时断句的是 SpeechSegmenter。
class SpeechScan {
public:
    // 找停顿用的门槛：多长的静音算一次停顿、多短的声音就算人声
    static constexpr float kPauseSilenceSeconds = 0.15f;
    static constexpr float kPauseSpeechSeconds = 0.1f;
    // 分辨「说了话」和「只有噪声」用的门槛：比断句灵敏得多，管被噪声盖住的话。
    // 实测按住 1.8 秒：噪声不大于人声时基本都认得出，大 7 dB 时约九成，再大就越来越靠不住；
    // 只有噪声时，忽高忽低的噪声误报约 4%，平稳的噪声没有误报；背景音乐分不出来，会当成人声
    static constexpr float kFaintThreshold = 0.15f;
    static constexpr float kFaintSpeechSeconds = 0.2f;

    // threshold：用户设置的语音门槛（0~1）
    SpeechScan(QString modelPath, float threshold, std::function<bool()> cancelled)
        : m_modelPath(std::move(modelPath)), m_threshold(threshold), m_cancelled(std::move(cancelled)) {}

    // vadPath 是构造配置时解析的，VAD 模型可能是之后才下载好的，这里重新解析一次
    static QString modelPath(const AppConfig& config);

    // VAD 模型缺失或出错时返回空，调用方按「不知道哪里有人声」处理
    std::vector<SampleRange> speech(const std::vector<float>& samples, int sampleRate) const;
    // 用更灵敏的门槛再听一遍 range：有没有人声。VAD 不可用时返回 true，宁可多识别一段也不丢内容
    bool hearsFaintSpeech(const std::vector<float>& samples, const SampleRange& range, int sampleRate) const;

private:
    std::optional<std::vector<SampleRange>> scan(float threshold, float minSpeechSeconds,
                                                 const float* samples, size_t count, int sampleRate) const;
    QString m_modelPath;
    float m_threshold;
    std::function<bool()> m_cancelled;
};
