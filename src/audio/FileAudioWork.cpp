#include "FileAudioWork.h"

#include <QElapsedTimer>
#include <QFile>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

#include "audio/AudioFileDecoder.h"
#include "audio/separation/MdxSeparator.h"
#include "cxx-api.h"
#include "utils/Logger.h"

namespace FileAudioWork {

namespace {
using Stage = FileAudio::Stage;
constexpr int kSampleRate = FileAudio::kSampleRate;
constexpr float kMaxSegmentSec = 30.0f;

QString cancelled() { return QStringLiteral("已取消"); }

// 循环里每一步都调用，最多一秒往外报一次
class Ticker {
public:
    Ticker(const Events& events, Stage stage) : m_events(events), m_stage(stage)
    {
        m_events.progress(stage, 0, 0);
        m_timer.start();
    }
    void operator()()
    {
        ++m_steps;
        if (m_steps > 1 && m_timer.elapsed() < 1000) return;
        m_timer.restart();
        m_events.progress(m_stage, m_steps, 0);
    }

private:
    const Events& m_events;
    Stage m_stage;
    QElapsedTimer m_timer;
    int m_steps = 0;
};

// 解码 → 分离 → 写 WAV。之后把人声降采样成转录用的 16 kHz 单声道，与普通文件走同一条路径
QString separate(const FileAudio::Job& job, const std::atomic_bool& cancel, const Events& events)
{
    constexpr double kMaxSeparateSec = 90 * 60;   // 双声道浮点 + 人声两份，限制内存占用
    Ticker tick(events, Stage::Decoding);
    AudioFileDecoder::StereoResult decoded =
        AudioFileDecoder::decodeStereo(job.path, MdxSeparator::kSampleRate, &cancel, [&tick] { tick(); });
    if (!decoded.error.isEmpty()) return decoded.error;
    if (double(decoded.left.size()) / MdxSeparator::kSampleRate > kMaxSeparateSec) {
        LOG_WARN("Vocal separation skipped: audio longer than 90 minutes");
        return QStringLiteral("音频超过 90 分钟，无法分离人声");
    }

    events.progress(Stage::Separating, 0, 0);
    MdxSeparator::Stereo mix{ std::move(decoded.left), std::move(decoded.right) };
    MdxSeparator::Result separated = MdxSeparator::separateVocals(
        job.modelPath, mix, job.threads, job.useCuda, &cancel,
        [&events](int done, int total) { events.progress(Stage::Separating, done, total); });
    mix = {};
    if (!separated.error.isEmpty()) return separated.error;

    if (!MdxSeparator::writeStereoWav(job.vocalsPath, separated.vocals, MdxSeparator::kSampleRate)) {
        QFile::remove(job.vocalsPath);
        LOG_WARN(QString("Cannot write separated vocals: %1").arg(job.vocalsPath));
        return QStringLiteral("无法写入分离出的人声文件");
    }
    events.vocalsWritten();
    return {};
}

std::optional<sherpa_onnx::cxx::VoiceActivityDetector> createVad(const sherpa_onnx::cxx::VadModelConfig& config)
{
    try {
        auto vad = sherpa_onnx::cxx::VoiceActivityDetector::Create(config, 60.0f);
        if (vad.Get()) return vad;
    } catch (const std::exception& e) {
        LOG_WARN(QString::fromLocal8Bit(e.what()));
    }
    return std::nullopt;
}

QString segment(const QByteArray& pcm, const FileAudio::Job& job, const std::atomic_bool& cancel, const Events& events)
{
    Ticker tick(events, Stage::Segmenting);
    if (!QFile::exists(job.vadPath)) {
        LOG_WARN(QString("VAD model not found: %1").arg(job.vadPath));
        return QStringLiteral("VAD 模型缺失，请先下载模型");
    }
    try {
        sherpa_onnx::cxx::VadModelConfig vadConfig;
        vadConfig.silero_vad.model = job.vadPath.toStdString();
        vadConfig.silero_vad.threshold = static_cast<float>(job.voiceThreshold) / 1000;
        vadConfig.silero_vad.min_silence_duration = 0.5f;
        vadConfig.silero_vad.min_speech_duration = 0.25f;
        vadConfig.silero_vad.max_speech_duration = kMaxSegmentSec;
        vadConfig.sample_rate = kSampleRate;

        auto created = createVad(vadConfig);
        if (!created) {
            LOG_WARN(QString("VAD model cannot be loaded: %1").arg(job.vadPath));
            return QStringLiteral("VAD 模型加载失败，文件可能已损坏，请重新安装软件");
        }
        auto& vad = *created;
        std::vector<std::pair<int, int>> spans;
        auto drain = [&]() {
            while (!vad.IsEmpty()) {
                const auto speech = vad.Front();
                spans.emplace_back(speech.start, speech.start + static_cast<int>(speech.samples.size()));
                vad.Pop();
            }
        };

        const auto* samples = reinterpret_cast<const qint16*>(pcm.constData());
        const int sampleCount = pcm.size() / static_cast<int>(sizeof(qint16));
        constexpr int kVadBatchSamples = 512 * 8;
        std::vector<float> buffer(kVadBatchSamples);
        for (int position = 0; position < sampleCount; position += kVadBatchSamples) {
            if (cancel) return cancelled();
            const int count = qMin(kVadBatchSamples, sampleCount - position);
            for (int i = 0; i < count; ++i)
                buffer[i] = static_cast<float>(samples[position + i]) / 32768.0f;
            vad.AcceptWaveform(buffer.data(), count);
            drain();
            tick();
        }
        vad.Flush();
        drain();

        constexpr int kMergeGapSamples = kSampleRate;
        constexpr int kMergeMaxSamples = kSampleRate * 10;
        std::vector<std::pair<int, int>> merged;
        for (const auto& span : spans) {
            if (!merged.empty()
                && span.first - merged.back().second < kMergeGapSamples
                && span.second - merged.back().first <= kMergeMaxSamples) {
                merged.back().second = span.second;
            } else {
                merged.push_back(span);
            }
        }

        constexpr int kEdgePaddingSamples = kSampleRate * 3 / 10;
        for (size_t i = 0; i < merged.size(); ++i) {
            const int lowerBound = i > 0 ? merged[i - 1].second : 0;
            const int upperBound = i + 1 < merged.size() ? merged[i + 1].first : sampleCount;
            const int begin = qMax(lowerBound, merged[i].first - kEdgePaddingSamples);
            const int end = qMin(upperBound, merged[i].second + kEdgePaddingSamples);
            events.segment({ pcm.mid(qsizetype(begin) * 2, qsizetype(end - begin) * 2), merged[i].first, merged[i].second });
        }
    } catch (const std::exception& e) {
        LOG_WARN(QString("VAD segmentation failed: %1").arg(QString::fromLocal8Bit(e.what())));
        return QString::fromLocal8Bit(e.what());
    }
    return {};
}
}

QString run(const FileAudio::Job& job, const std::atomic_bool& cancel, const Events& events)
{
    QByteArray pcm = job.pcm;
    if (pcm.isEmpty()) {
        if (job.separate) {
            const QString error = separate(job, cancel, events);
            if (!error.isEmpty()) return error;
        }
        Ticker tick(events, Stage::Decoding);
        AudioFileDecoder::Result decoded = AudioFileDecoder::decode(job.separate ? job.vocalsPath : job.path, kSampleRate,
                                                                    &cancel, [&tick] { tick(); });
        if (!decoded.error.isEmpty()) return decoded.error;
        pcm = std::move(decoded.pcm);
    }
    return cancel ? cancelled() : segment(pcm, job, cancel, events);
}

}
