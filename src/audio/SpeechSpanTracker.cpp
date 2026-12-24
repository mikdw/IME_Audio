#include "SpeechSpanTracker.h"

#include <algorithm>
#include <limits>

namespace {
constexpr int64_t kNever = std::numeric_limits<int64_t>::min() / 2;
}

SpeechSpanTracker::SpeechSpanTracker(const Settings& settings) : m_settings(settings)
{
    reset(0);
}

void SpeechSpanTracker::reset(int64_t position)
{
    m_floor = m_now = m_front = m_emitted = m_start = position;
    m_vadEnd = m_vadOnset = m_lastWord = kNever;
    m_vadSpeaking = m_led = m_carried = m_loose = m_sticky = false;
    m_uncovered.clear();
    m_queue.clear();
}

bool SpeechSpanTracker::stalled() const
{
    return m_now - m_front > samples(kStallMs);
}

void SpeechSpanTracker::onAudio(int64_t now, bool vadSpeaking)
{
    m_now = now;
    if (vadSpeaking && !m_vadSpeaking) {
        // VAD 要攒够最短时长才报开口，实际开口更早
        m_vadOnset = now - samples(m_settings.minSpeechMs + 400);
        if (m_sticky && !m_led && !stalled()) {
            startLed(m_vadOnset - samples(kPreMs));
            m_loose = false;
        }
    }
    m_vadSpeaking = vadSpeaking;
}

SpeechSpanTracker::SegmentVerdict SpeechSpanTracker::onVadSegment(int64_t begin, int64_t end)
{
    m_vadEnd = end;
    SegmentVerdict verdict;
    if (m_led) {
        verdict.absorbed = true;
        m_start = std::min(m_start, std::max(m_emitted, begin - samples(kPreMs)));
        return verdict;
    }
    if (!m_carried && !m_uncovered.empty()) {
        const int64_t word = m_uncovered.front();
        if (word < begin && begin - word <= samples(kWordWindowMs)) {
            verdict.extendFrom = std::max(m_emitted, std::min(begin - samples(kPreMs), word - samples(kLookBackMs)));
        }
    }
    return verdict;
}

void SpeechSpanTracker::onWord(const StreamWord& word)
{
    m_queue.push_back(word);
}

void SpeechSpanTracker::onFront(int64_t front)
{
    m_front = std::max(m_front, front);
}

void SpeechSpanTracker::applyWords()
{
    while (!m_queue.empty() && m_queue.front().pos <= m_now) {
        apply(m_queue.front());
        m_queue.pop_front();
    }
}

void SpeechSpanTracker::apply(const StreamWord& word)
{
    const int64_t t = word.pos;
    if (t < m_floor) return;   // 上一个会话迟到的词
    m_lastWord = std::max(m_lastWord, t);

    const int64_t tolerance = samples(kCoverMs);
    const bool covered = (m_vadSpeaking && t >= m_vadOnset - tolerance)
                         || (m_vadEnd != kNever && t <= m_vadEnd + tolerance)
                         || t < m_emitted;
    if (covered || !word.wordStart) return;

    m_uncovered.push_back(t);
    m_loose = true;
    if (m_led) return;
    while (m_uncovered.front() < t - samples(kWordWindowMs)) m_uncovered.pop_front();
    if (m_uncovered.size() >= 2) startLed(m_uncovered.front() - samples(kLookBackMs));
}

void SpeechSpanTracker::startLed(int64_t from)
{
    m_led = true;
    // 切段残留还没交出时只能从切点接起；离上一句很近时也直接接上，不留缝
    m_start = (m_carried || from - m_emitted < samples(kNearMs)) ? m_emitted : from;
    m_carried = false;
}

void SpeechSpanTracker::onEmitted(int64_t end, bool carried)
{
    m_emitted = std::max(m_emitted, end);
    m_carried = carried;
    dropUncoveredBefore(m_emitted);
}

void SpeechSpanTracker::dropUncoveredBefore(int64_t position)
{
    while (!m_uncovered.empty() && m_uncovered.front() < position) m_uncovered.pop_front();
}

std::optional<SpeechSpanTracker::Span> SpeechSpanTracker::span(int64_t begin, int64_t end)
{
    begin = std::max(begin, m_emitted);
    end = std::min(end, m_now);
    if (end - begin < samples(kMinSpanMs)) return std::nullopt;
    onEmitted(end, false);
    return Span{ begin, end };
}

std::optional<SpeechSpanTracker::Span> SpeechSpanTracker::takeFinishedSpan()
{
    if (!m_led || m_vadSpeaking) return std::nullopt;
    const int64_t front = stalled() ? m_now : std::min(m_front, m_now);
    const int64_t activity = std::max({ m_lastWord, m_vadEnd, m_floor });
    if (front - activity < samples(m_settings.silenceMs)) return std::nullopt;

    m_led = false;
    m_sticky = m_loose;
    m_loose = false;
    return span(m_start, activity + samples(kTailMs));
}

std::optional<SpeechSpanTracker::Span> SpeechSpanTracker::overLimit() const
{
    const int64_t begin = std::max(m_start, m_emitted);
    if (!m_led || m_now - begin < samples(m_settings.limitMs)) return std::nullopt;
    return Span{ begin, m_now };
}

int64_t SpeechSpanTracker::cutSearchSamples() const
{
    // 与 VAD 强切一样，搜索范围不超过上限的一半
    return std::min(samples(kCutSearchMs), samples(m_settings.limitMs) / 2);
}

SpeechSpanTracker::Span SpeechSpanTracker::cutAt(int64_t position)
{
    const Span out{ std::max(m_start, m_emitted), std::min(position, m_now) };
    onEmitted(out.end, false);
    m_start = out.end;
    return out;
}

std::optional<SpeechSpanTracker::Span> SpeechSpanTracker::finish()
{
    applyWords();
    std::optional<Span> out;
    if (m_led) {
        out = span(m_start, m_now);
    } else if (!m_uncovered.empty() && m_now - m_uncovered.back() <= samples(kWordWindowMs)) {
        out = span(m_uncovered.front() - samples(kLookBackMs), m_now);
    }
    m_led = m_loose = m_sticky = false;
    m_uncovered.clear();
    return out;
}
