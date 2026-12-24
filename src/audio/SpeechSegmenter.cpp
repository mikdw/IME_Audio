#include "SpeechSegmenter.h"

#include <QFile>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <limits>

#include "utils/AppPaths.h"
#include "utils/Diagnostics.h"
#include "utils/Logger.h"

SpeechSegmenter::SpeechSegmenter(const AppConfig& config, int sampleRate, QObject* parent)
    : QObject(parent), m_config(config), m_sampleRate(sampleRate),
      m_history(static_cast<int64_t>(config.audio.maxSegmentMs + SpeechSpanTracker::kHistoryMarginMs) * sampleRate / 1000),
      m_tracker(trackerSettings())
{}

SpeechSpanTracker::Settings SpeechSegmenter::trackerSettings() const
{
    return { m_sampleRate, m_config.audio.silenceTimeoutMs, m_config.audio.maxSegmentMs, m_config.audio.minRecordMs };
}

void SpeechSegmenter::reloadDetector()
{
    // vadPath 是构造配置时解析的；VAD 模型可能是之后才下载好的，这里重新解析一次
    QString vadPath = m_config.sherpa.vadPath;
    if (!QFile::exists(vadPath)) {
        vadPath = AppPaths::vadModelFile();
    }
    if (!QFile::exists(vadPath)) {
        LOG_ERROR(QString("VAD model not found: %1").arg(vadPath));
        emit errorOccurred(tr("录音启动失败"), tr("VAD 模型缺失，正在自动下载，请稍候重试"));
        return;
    }

    sherpa_onnx::cxx::VadModelConfig vadConfig;
    vadConfig.silero_vad.model = vadPath.toStdString();
    vadConfig.silero_vad.threshold = static_cast<float>(m_config.audio.voiceThreshold) / 1000;
    vadConfig.silero_vad.min_silence_duration = static_cast<float>(m_config.audio.silenceTimeoutMs) / 1000;
    vadConfig.silero_vad.min_speech_duration = static_cast<float>(m_config.audio.minRecordMs) / 1000;
    const int segmentLimitMs = m_config.audio.maxSegmentMs;
    vadConfig.silero_vad.max_speech_duration = static_cast<float>(segmentLimitMs) / 1000 + 5.0f;
    vadConfig.sample_rate = m_config.audio.sampleRate;

    Diagnostics::logFileState("VAD | model", vadPath);
    sherpa_onnx::cxx::VadModelConfig pauseConfig = vadConfig;
    pauseConfig.silero_vad.min_silence_duration = static_cast<float>(kPauseSilenceMs) / 1000;
    pauseConfig.silero_vad.min_speech_duration = 0.1f;
    sherpa_onnx::cxx::VadModelConfig faintConfig = pauseConfig;
    faintConfig.silero_vad.threshold = kFaintThreshold;
    faintConfig.silero_vad.min_speech_duration = kFaintSpeechSeconds;

    std::unique_ptr<sherpa_onnx::cxx::VoiceActivityDetector> newVad;
    try {
        newVad = std::make_unique<sherpa_onnx::cxx::VoiceActivityDetector>(
            sherpa_onnx::cxx::VoiceActivityDetector::Create(vadConfig, static_cast<float>(segmentLimitMs) / 1000.0f + 5.0f));
        m_pauseVad = std::make_unique<sherpa_onnx::cxx::VoiceActivityDetector>(
            sherpa_onnx::cxx::VoiceActivityDetector::Create(pauseConfig, pauseConfig.silero_vad.max_speech_duration));
        m_faintVad = std::make_unique<sherpa_onnx::cxx::VoiceActivityDetector>(
            sherpa_onnx::cxx::VoiceActivityDetector::Create(faintConfig, faintConfig.silero_vad.max_speech_duration));
    }
    catch (const std::exception& e) {
        LOG_ERROR(QString("VAD | create failed: %1").arg(e.what()));
        emit errorOccurred(tr("录音启动失败"), tr("VAD 模型加载失败，详见日志"));
        return;
    }

    m_vad = std::move(newVad);
    m_ready.store(true);
    m_speechSamples = 0;
    m_leftover.clear();
    clearPadding();
    m_history = PcmHistory(static_cast<int64_t>(segmentLimitMs + SpeechSpanTracker::kHistoryMarginMs) * m_sampleRate / 1000);
    m_tracker = SpeechSpanTracker(trackerSettings());
    updateSpeaking();
    LOG_DEBUG(QString("VAD Model update successful (threshold=%1, silence=%2ms, sampleRate=%3)")
                  .arg(vadConfig.silero_vad.threshold).arg(m_config.audio.silenceTimeoutMs).arg(m_config.audio.sampleRate));
}

void SpeechSegmenter::processChunk(const QByteArray chunk, qint64 position)
{
    if (!m_vad) return;
    const int count = chunk.size() / 2;
    rebase(position);

    feedDetector(chunk);
    reportSpeakingChange(position + count);
    emitFinishedSentences();

    m_samplesSinceCut += count;
    emitLeftoverAfterCut();

    m_speechSamples = m_isSpeaking ? m_speechSamples + count : 0;
    cutIfTooLong();
    pollTracker();
}

// VAD 复位后下标从 0 开始；记住它对应的绝对位置。位置接不上（中途有音频没送进来）时同样重新起算
void SpeechSegmenter::rebase(qint64 position)
{
    if (m_history.total() > 0 && position == m_base + m_history.total()) return;
    if (m_history.total() > 0) resetState();
    m_base = position;
    m_tracker.reset(position);
}

void SpeechSegmenter::onStreamProgress(const QList<StreamWord>& words, qint64 front)
{
    if (!m_vad || m_history.total() == 0) return;
    for (const StreamWord& word : words) m_tracker.onWord(word);
    m_tracker.onFront(front);
    pollTracker();
}

void SpeechSegmenter::pollTracker()
{
    m_tracker.applyWords();
    if (m_tracker.textLed() && !m_leftover.empty()) m_leftover.clear();   // 已含在文字主导段里
    updateSpeaking();   // 词可能让本句刚转入文字主导：先报开口，再看是否已经说完

    const auto done = m_tracker.takeFinishedSpan();
    updateSpeaking();   // 与 VAD 断句同序：先报说完，再交出句子
    if (done) {
        emitSpan(*done);
        return;
    }
    if (const auto range = m_tracker.overLimit()) {
        const std::vector<float> all = takeSpan(*range);
        const size_t searchLen = static_cast<size_t>(m_tracker.cutSearchSamples());
        const size_t cut = findQuietCut(all, all.size() > searchLen ? all.size() - searchLen : 0);
        LOG_DEBUG(QString("VAD | text-led segment over limit, cut at %1 s").arg(double(cut) / m_sampleRate, 0, 'f', 1));
        emitSpan(m_tracker.cutAt(range->begin + static_cast<int64_t>(cut)));
    }
}

std::vector<float> SpeechSegmenter::takeSpan(const SpeechSpanTracker::Span& span)
{
    return m_history.slice(span.begin - m_base, span.end - m_base);
}

void SpeechSegmenter::emitSpan(const SpeechSpanTracker::Span& span)
{
    m_paddedEnd = std::max<int64_t>(m_paddedEnd, span.end - m_base);
    emitSentence(takeSpan(span), span.end);
}

void SpeechSegmenter::updateSpeaking()
{
    const bool speaking = m_isSpeaking || m_tracker.textLed();
    if (speaking == m_reportedSpeaking) return;
    m_reportedSpeaking = speaking;
    if (speaking) emit speechStarted();
    else emit speechEnded();
}

void SpeechSegmenter::feedDetector(const QByteArray& chunk)
{
    const int16_t* samples = reinterpret_cast<const int16_t*>(chunk.constData());
    const int count = chunk.size() / 2;

    std::vector<float> floatSamples(count);
    for (int i = 0; i < count; ++i) {
        floatSamples[i] = samples[i] / 32768.0f;
    }
    m_history.append(floatSamples.data(), count);
    m_vad->AcceptWaveform(floatSamples.data(), count);
}

void SpeechSegmenter::reportSpeakingChange(qint64 now)
{
    const bool speaking = m_vad->IsDetected();
    if (speaking && !m_isSpeaking) {
        m_preRoll = PreRoll::capture(m_history, static_cast<int64_t>(kPreRollLookbackMs) * m_sampleRate / 1000);
    }
    m_isSpeaking = speaking;
    m_tracker.onAudio(now, speaking);
    updateSpeaking();
}


void SpeechSegmenter::emitFinishedSentences()
{
    while (!m_vad->IsEmpty()) {
        const auto segment = m_vad->Front();
        const int64_t start = m_base + segment.start;
        const auto verdict = m_tracker.onVadSegment(start, start + static_cast<int64_t>(segment.samples.size()));
        if (verdict.absorbed) {
            m_preRoll = PreRoll();
        } else {
            std::vector<float> samples = padFinished(segment, !m_leftover.empty());
            extendHead(samples, verdict.extendFrom, m_paddedEnd - static_cast<int64_t>(samples.size()));
            const qint64 end = m_base + m_paddedEnd;
            m_tracker.onEmitted(end, false);
            emitSentence(samples, end);
        }
        m_vad->Pop();
    }
}

void SpeechSegmenter::extendHead(std::vector<float>& samples, int64_t extendFrom, int64_t head) const
{
    if (extendFrom < 0) return;
    const std::vector<float> prefix = m_history.slice(extendFrom - m_base, head);
    samples.insert(samples.begin(), prefix.begin(), prefix.end());
}

// 切点之后语音没有延续（刚好停在切点附近），切段残留单独成句，避免丢字。
// 等 0.1 秒是为了让 VAD 至少处理过一个窗口，否则 IsDetected 还没来得及恢复
void SpeechSegmenter::emitLeftoverAfterCut()
{
    if (!m_leftover.empty() && !m_isSpeaking && !m_tracker.textLed() && m_samplesSinceCut >= m_sampleRate / 10) {
        m_tracker.onEmitted(m_leftoverEnd, false);
        emitSentence(m_leftover, m_leftoverEnd);
        m_leftover.clear();
    }
}

void SpeechSegmenter::cutIfTooLong()
{
    if (!m_isSpeaking || m_tracker.textLed()) return;   // 文字主导时由 m_tracker 控制长度
    if (static_cast<int64_t>(m_leftover.size()) + m_speechSamples < segmentLimitSamples()) return;

    m_vad->Flush();
    while (!m_vad->IsEmpty()) {
        const auto segment = m_vad->Front();
        const int64_t start = m_base + segment.start;
        const auto verdict = m_tracker.onVadSegment(start, start + static_cast<int64_t>(segment.samples.size()));
        std::vector<float> samples = segment.samples;
        if (m_leftover.empty()) extendHead(samples, verdict.extendFrom, segment.start);
        m_leftoverEnd = start + static_cast<int64_t>(segment.samples.size());
        cutAtPause(samples);
        m_vad->Pop();
    }
}

int64_t SpeechSegmenter::segmentLimitSamples() const
{
    return static_cast<int64_t>(m_config.audio.maxSegmentMs) * m_sampleRate / 1000;
}

void SpeechSegmenter::cutAtPause(const std::vector<float>& segment)
{
    std::vector<float> all = takeWithLeftover(segment);

    // 搜索范围不超过上限的一半：最长录音设得很短（如 3 秒）时，若整段都可搜，
    // 切点可能落在段首，留下的残留一进来就又满上限，会连续切出一串碎段
    const size_t searchLen = static_cast<size_t>(
        qMin(static_cast<int64_t>(kCutSearchMs) * m_sampleRate / 1000, segmentLimitSamples() / 2));
    const size_t searchFrom = all.size() > searchLen ? all.size() - searchLen : 0;
    const size_t cut = findPauseCut(all, searchFrom);

    m_leftover.assign(all.begin() + cut, all.end());
    all.resize(cut);
    m_speechSamples = 0;
    m_samplesSinceCut = 0;
    LOG_DEBUG(QString("VAD | no pause within limit, cut at %1 s, carry %2 s")
                  .arg(double(cut) / m_sampleRate, 0, 'f', 1)
                  .arg(double(m_leftover.size()) / m_sampleRate, 0, 'f', 1));
    const qint64 end = m_leftoverEnd - static_cast<qint64>(m_leftover.size());
    m_tracker.onEmitted(end, !m_leftover.empty());
    emitSentence(all, end);
}

size_t SpeechSegmenter::findPauseCut(const std::vector<float>& samples, size_t searchFrom)
{
    // 主 VAD 的静音门槛是用户设置的断句时长，看不到比它短的停顿；
    // 用一个短门槛的 VAD 重扫整段找停顿
    if (!m_pauseVad) return findQuietCut(samples, searchFrom);

    // Reset 会把内部环形缓冲的下标归零，段的 start 就是相对 samples 开头的下标
    constexpr int kFeed = 512;
    m_pauseVad->Reset();
    for (size_t i = 0; i < samples.size(); i += kFeed) {
        const int n = static_cast<int>(qMin<size_t>(kFeed, samples.size() - i));
        m_pauseVad->AcceptWaveform(samples.data() + i, n);
    }
    m_pauseVad->Flush();

    // 相邻两段之间的空隙就是停顿；取搜索范围内最长的，越靠后略加偏好（每秒折算 20 ms）
    int64_t prevEnd = -1;
    size_t bestCut = 0;
    double bestScore = 0.0;
    while (!m_pauseVad->IsEmpty()) {
        const auto seg = m_pauseVad->Front();
        const int64_t start = seg.start;
        if (prevEnd >= 0 && start > prevEnd) {
            const size_t mid = static_cast<size_t>((prevEnd + start) / 2);
            if (mid >= searchFrom && mid < samples.size()) {
                const double score = double(start - prevEnd) + 0.02 * double(mid - searchFrom);
                if (score > bestScore) {
                    bestScore = score;
                    bestCut = mid;
                }
            }
        }
        prevEnd = start + static_cast<int64_t>(seg.samples.size());
        m_pauseVad->Pop();
    }

    if (bestCut == 0) {
        LOG_DEBUG("VAD | no pause found by VAD, falling back to energy");
        return findQuietCut(samples, searchFrom);
    }
    LOG_DEBUG(QString("VAD | pause at %1 s").arg(double(bestCut) / m_sampleRate, 0, 'f', 2));
    return bestCut;
}

size_t SpeechSegmenter::findQuietCut(const std::vector<float>& samples, size_t searchFrom) const
{
    // 20 ms 一帧算能量，再用 200 ms 滑窗取平均，字与字之间的短暂间隙不会被当成停顿
    const size_t frame = static_cast<size_t>(m_sampleRate / 50);
    constexpr size_t kWinFrames = 10;
    const size_t frames = samples.size() / frame;
    const size_t first = searchFrom / frame;
    if (frame == 0 || frames < first + kWinFrames) {
        return samples.size();
    }

    std::vector<float> db(frames);
    for (size_t f = 0; f < frames; ++f) {
        double sumSq = 0.0;
        for (size_t i = f * frame; i < (f + 1) * frame; ++i) {
            sumSq += double(samples[i]) * samples[i];
        }
        db[f] = 10.0f * static_cast<float>(std::log10(std::max(sumSq / frame, 1e-12)));
    }

    float winSum = 0.0f;
    for (size_t f = first; f < first + kWinFrames; ++f) {
        winSum += db[f];
    }
    size_t bestFrame = first;
    float bestScore = std::numeric_limits<float>::max();
    for (size_t f = first; f + kWinFrames <= frames; ++f) {
        if (f > first) {
            winSum += db[f + kWinFrames - 1] - db[f - 1];
        }
        // 越靠后切，本段越完整，每秒给 0.5 dB 的偏好；
        // 真正的停顿通常比语音低 20 dB 以上，这点偏好不会盖过它
        const float seconds = float((f - first) * frame) / m_sampleRate;
        const float score = winSum / kWinFrames - 0.5f * seconds;
        if (score <= bestScore) {
            bestScore = score;
            bestFrame = f;
        }
    }
    return (bestFrame + kWinFrames / 2) * frame;
}

QList<QByteArray> SpeechSegmenter::finishSession(QList<qint64>* ends)
{
    QList<QByteArray> out;
    if (!m_vad) return out;

    const auto append = [this, &out, ends](const std::vector<float>& samples, qint64 end) {
        out.append(toPcm16(samples));
        if (ends) ends->append(end);
    };

    // Flush 把正在检测的语音（含还没等够的断句静音）作为一段交出来
    m_vad->Flush();
    while (!m_vad->IsEmpty()) {
        const auto segment = m_vad->Front();
        const int64_t start = m_base + segment.start;
        const auto verdict = m_tracker.onVadSegment(start, start + static_cast<int64_t>(segment.samples.size()));
        if (!verdict.absorbed) {
            std::vector<float> samples = padFinished(segment, !m_leftover.empty());
            extendHead(samples, verdict.extendFrom, m_paddedEnd - static_cast<int64_t>(samples.size()));
            const qint64 end = m_base + m_paddedEnd;
            m_tracker.onEmitted(end, false);
            append(samples, end);
        }
        m_vad->Pop();
    }
    if (!m_leftover.empty() && !m_tracker.textLed()) {
        m_tracker.onEmitted(m_leftoverEnd, false);
        append(m_leftover, m_leftoverEnd);
    }
    if (const auto rest = m_tracker.finish()) {
        append(takeSpan(*rest), rest->end);
    }

    qint64 totalBytes = 0;
    for (const QByteArray& pcm : out) totalBytes += pcm.size();
    LOG_DEBUG(QString("VAD | finish session: %1 segment(s), %2 s")
                  .arg(out.size()).arg(double(totalBytes / 2) / m_sampleRate, 0, 'f', 1));

    resetState();
    return out;
}

bool SpeechSegmenter::hearsSpeech(const QByteArray& pcm)
{
    if (!m_faintVad || !m_pauseVad) return true;
    const auto* samples = reinterpret_cast<const int16_t*>(pcm.constData());
    const qsizetype count = pcm.size() / 2;
    std::vector<float> window(512);
    m_faintVad->Reset();
    m_pauseVad->Reset();
    for (qsizetype i = 0; i + qsizetype(window.size()) <= count; i += qsizetype(window.size())) {
        for (size_t k = 0; k < window.size(); ++k) window[k] = samples[i + qsizetype(k)] / 32768.0f;
        for (auto* vad : { m_faintVad.get(), m_pauseVad.get() }) {
            vad->AcceptWaveform(window.data(), static_cast<int32_t>(window.size()));
            if (vad->IsDetected()) return true;
        }
    }
    return false;
}

void SpeechSegmenter::resetState()
{
    m_vad->Reset();
    m_leftover.clear();
    clearPadding();
    m_speechSamples = 0;
    m_samplesSinceCut = 0;
    m_isSpeaking = false;
    m_tracker.reset(m_base);
    updateSpeaking();
}

std::vector<float> SpeechSegmenter::takeWithLeftover(const std::vector<float>& segment)
{
    std::vector<float> all = std::move(m_leftover);
    m_leftover.clear();
    all.insert(all.end(), segment.begin(), segment.end());
    return all;
}

QByteArray SpeechSegmenter::toPcm16(const std::vector<float>& samples) const
{
    std::vector<int16_t> pcm16(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) {
        float v = qBound(-1.0f, samples[i], 1.0f);
        pcm16[i] = static_cast<int16_t>(v * 32767.0f);
    }
    return QByteArray(reinterpret_cast<const char*>(pcm16.data()),
        static_cast<int>(pcm16.size() * sizeof(int16_t)));
}

std::vector<float> SpeechSegmenter::padFinished(const sherpa_onnx::cxx::SpeechSegment& segment, bool carried)
{
    const PadWindow window{ static_cast<int64_t>(kPrePadMs) * m_sampleRate / 1000,
                            static_cast<int64_t>(kPostPadMs) * m_sampleRate / 1000, m_paddedEnd };
    PaddedSegment padded = padSegment(m_preRoll, m_history, segment.start, segment.samples, window, carried);
    m_paddedEnd = padded.end;
    m_preRoll = PreRoll();
    if (carried) return takeWithLeftover(segment.samples);
    return std::move(padded.samples);
}

void SpeechSegmenter::clearPadding()
{
    m_history.clear();
    m_preRoll = PreRoll();
    m_paddedEnd = 0;
}

void SpeechSegmenter::emitSentence(const std::vector<float>& samples, qint64 end)
{
    if (samples.empty()) return;
    LOG_DEBUG(QString("VAD | segment %1 s").arg(double(samples.size()) / m_sampleRate, 0, 'f', 1));
    emit sentenceEnd(end);
    emit sentenceReady(toPcm16(samples), m_sampleRate);
}
