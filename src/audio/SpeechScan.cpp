#include "SpeechScan.h"

#include <QFile>
#include <algorithm>

#include "config/AppConfig.h"
#include "utils/AppPaths.h"
#include "utils/Logger.h"

std::vector<SampleRange> scanSpeech(const sherpa_onnx::cxx::VoiceActivityDetector& vad, const float* samples, size_t count)
{
    // Reset 会把内部环形缓冲的下标归零，段的 start 就是相对 samples 开头的下标
    constexpr size_t kFeed = 512;
    vad.Reset();
    for (size_t i = 0; i < count; i += kFeed) {
        vad.AcceptWaveform(samples + i, static_cast<int32_t>(std::min(kFeed, count - i)));
    }
    vad.Flush();

    std::vector<SampleRange> speech;
    while (!vad.IsEmpty()) {
        const auto segment = vad.Front();
        speech.push_back({ segment.start, segment.start + static_cast<int64_t>(segment.samples.size()) });
        vad.Pop();
    }
    return speech;
}

std::unique_ptr<sherpa_onnx::cxx::VoiceActivityDetector> SpeechScan::create(float threshold, float minSpeechSeconds,
                                                                            size_t count, int sampleRate) const
{
    QString vadPath = m_config.sherpa.vadPath;
    if (!QFile::exists(vadPath)) vadPath = AppPaths::vadModelFile();
    if (!QFile::exists(vadPath)) {
        LOG_WARN(QString("Speech scan skipped, VAD model not found: %1").arg(vadPath));
        return nullptr;
    }

    sherpa_onnx::cxx::VadModelConfig config;
    config.silero_vad.model = vadPath.toStdString();
    config.silero_vad.threshold = threshold;
    config.silero_vad.min_silence_duration = kPauseSilenceSeconds;
    config.silero_vad.min_speech_duration = minSpeechSeconds;
    // 上限比整段录音还长：说话一直不停时 sherpa 到上限会自行抬高门槛硬切，这里只要如实的人声段
    const float seconds = float(count) / sampleRate + 5.0f;
    config.silero_vad.max_speech_duration = seconds;
    config.sample_rate = sampleRate;
    try {
        auto vad = std::make_unique<sherpa_onnx::cxx::VoiceActivityDetector>(
            sherpa_onnx::cxx::VoiceActivityDetector::Create(config, seconds));
        if (vad->Get()) return vad;
        LOG_WARN("Speech scan skipped, VAD could not be created");
    }
    catch (const std::exception& e) {
        LOG_WARN(QString("Speech scan skipped, VAD create failed: %1").arg(QString::fromLocal8Bit(e.what())));
    }
    return nullptr;
}

std::vector<SampleRange> SpeechScan::speech(const std::vector<float>& samples, int sampleRate) const
{
    const auto vad = create(static_cast<float>(m_config.audio.voiceThreshold) / 1000, kPauseSpeechSeconds,
                            samples.size(), sampleRate);
    return vad ? scanSpeech(*vad, samples.data(), samples.size()) : std::vector<SampleRange>{};
}

bool SpeechScan::hearsFaintSpeech(const std::vector<float>& samples, const SampleRange& range, int sampleRate) const
{
    const auto vad = create(kFaintThreshold, kFaintSpeechSeconds, static_cast<size_t>(range.size()), sampleRate);
    return !vad || !scanSpeech(*vad, samples.data() + range.begin, static_cast<size_t>(range.size())).empty();
}
