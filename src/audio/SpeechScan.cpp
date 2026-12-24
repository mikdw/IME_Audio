#include "SpeechScan.h"

#include <QFile>
#include <algorithm>

#include "config/AppConfig.h"
#include "utils/AppPaths.h"
#include "utils/Logger.h"

namespace {
// 比断句器一次扫的最长音频（单句上限 30 秒）长，断句时不会碰到
constexpr size_t kUnbrokenLimitSeconds = 60;
constexpr size_t kUnbrokenLimit = kUnbrokenLimitSeconds * 16000;
}

std::vector<SampleRange> scanSpeech(const sherpa_onnx::cxx::VoiceActivityDetector& vad, const float* samples, size_t count,
                                    const std::function<bool()>& cancelled)
{
    // Reset 会把内部环形缓冲的下标归零，段的 start 就是相对 samples 开头的下标
    constexpr size_t kFeed = 512;
    vad.Reset();
    size_t unbroken = 0;
    for (size_t i = 0; i < count; i += kFeed) {
        if (cancelled && cancelled()) break;
        vad.AcceptWaveform(samples + i, static_cast<int32_t>(std::min(kFeed, count - i)));
        // 人声没停时 sherpa 每收一块就把整段复制一遍，一直不停顿的话耗时按长度的平方涨。
        // 到长度先交出来，后半段从断开处接着算，下面再合回一段
        unbroken = vad.IsDetected() ? unbroken + kFeed : 0;
        if (unbroken >= kUnbrokenLimit) {
            vad.Flush();
            unbroken = 0;
        }
    }
    vad.Flush();

    std::vector<SampleRange> speech;
    while (!vad.IsEmpty()) {
        const auto segment = vad.Front();
        const SampleRange range{ segment.start, segment.start + static_cast<int64_t>(segment.samples.size()) };
        if (!speech.empty() && range.begin <= speech.back().end) speech.back().end = range.end;
        else speech.push_back(range);
        vad.Pop();
    }
    return speech;
}

QString SpeechScan::modelPath(const AppConfig& config)
{
    return QFile::exists(config.sherpa.vadPath) ? config.sherpa.vadPath : AppPaths::vadModelFile();
}

std::optional<std::vector<SampleRange>> SpeechScan::scan(float threshold, float minSpeechSeconds,
                                                         const float* samples, size_t count, int sampleRate) const
{
    if (!QFile::exists(m_modelPath)) {
        LOG_WARN(QString("Speech scan skipped, VAD model not found: %1").arg(m_modelPath));
        return std::nullopt;
    }

    sherpa_onnx::cxx::VadModelConfig config;
    config.silero_vad.model = m_modelPath.toStdString();
    config.silero_vad.threshold = threshold;
    config.silero_vad.min_silence_duration = kPauseSilenceSeconds;
    config.silero_vad.min_speech_duration = minSpeechSeconds;
    // sherpa 到上限会自行抬高门槛硬切，这里只要如实的人声段：上限设得比 scanSpeech 交出一次的长度还长，永远碰不到
    config.silero_vad.max_speech_duration = 2.0f * kUnbrokenLimitSeconds;
    config.sample_rate = sampleRate;
    try {
        const auto vad = sherpa_onnx::cxx::VoiceActivityDetector::Create(config, config.silero_vad.max_speech_duration);
        if (vad.Get()) return scanSpeech(vad, samples, count, m_cancelled);
        LOG_WARN("Speech scan skipped, VAD could not be created");
    }
    catch (const std::exception& e) {
        LOG_WARN(QString("Speech scan failed: %1").arg(QString::fromLocal8Bit(e.what())));
    }
    return std::nullopt;
}

std::vector<SampleRange> SpeechScan::speech(const std::vector<float>& samples, int sampleRate) const
{
    return scan(m_threshold, kPauseSpeechSeconds, samples.data(), samples.size(), sampleRate).value_or(std::vector<SampleRange>{});
}

bool SpeechScan::hearsFaintSpeech(const std::vector<float>& samples, const SampleRange& range, int sampleRate) const
{
    const auto found = scan(kFaintThreshold, kFaintSpeechSeconds, samples.data() + range.begin,
                            static_cast<size_t>(range.size()), sampleRate);
    return !found || !found->empty();
}
