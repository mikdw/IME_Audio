#include "LongRecording.h"

#include <algorithm>

#include "services/UtteranceJoiner.h"

namespace LongRecording {
namespace {

constexpr double kSearchSec = 10.0;       // 在每段末尾多长的范围里找停顿
constexpr double kLongPauseSec = 1.0;

// 只看 [from, to) 里的停顿：伸出范围的长停顿（中途停下来想很久）按范围内的部分算，两端不算人声
std::vector<SampleRange> clip(const std::vector<SampleRange>& speech, int64_t from, int64_t to)
{
    std::vector<SampleRange> out{ { from, from } };
    for (const SampleRange& s : speech) {
        const SampleRange c{ std::max(s.begin, from), std::min(s.end, to) };
        if (c.size() > 0) out.push_back(c);
    }
    out.push_back({ to, to });
    return out;
}

int64_t quietest(const std::vector<float>& samples, int sampleRate, int64_t from, int64_t to)
{
    return static_cast<int64_t>(PauseCut::quietestPoint(samples.data(), static_cast<size_t>(to),
                                                        static_cast<size_t>(from), sampleRate));
}

int64_t chooseCut(const std::vector<float>& samples, int sampleRate, const std::vector<SampleRange>& speech,
                  int64_t from, int64_t to)
{
    if (speech.empty()) return quietest(samples, sampleRate, from, to);
    const auto pause = PauseCut::longestPause(clip(speech, from, to), static_cast<size_t>(from), static_cast<size_t>(to));
    if (!pause) return quietest(samples, sampleRate, from, to);
    // VAD 眼里很长的「停顿」可能是被噪声盖住的话，正中不一定没人说话，再按音量挑
    if (pause->size() > static_cast<int64_t>(kLongPauseSec * sampleRate))
        return quietest(samples, sampleRate, pause->begin, pause->end);
    return pause->middle();
}

// pos 之后第一处人声从哪里开始；pos 本身就在人声里时返回 pos，后面再没有人声时返回 total
int64_t nextSpeech(const std::vector<SampleRange>& speech, int64_t pos, int64_t total)
{
    int64_t next = total;
    for (const SampleRange& s : speech)
        if (s.end > pos) next = std::min(next, std::max(s.begin, pos));
    return next;
}

// cut 前后的人声之间隔了多久；切在人声中间时为 0
int pauseAroundMs(const std::vector<SampleRange>& speech, int64_t cut, int64_t total, int sampleRate)
{
    if (speech.empty()) return 0;
    int64_t before = 0;
    int64_t after = total;
    for (const SampleRange& s : speech) {
        if (s.end <= cut) before = std::max(before, s.end);
        else if (s.begin >= cut) after = std::min(after, s.begin);
        else return 0;
    }
    return static_cast<int>((after - before) * 1000 / sampleRate);
}

}

std::vector<Piece> split(const std::vector<float>& samples, int sampleRate,
                         const std::vector<SampleRange>& speech, const DecodeLimit& limit)
{
    const auto total = static_cast<int64_t>(samples.size());
    const auto maxSamples = static_cast<int64_t>(limit.maxSec * sampleRate);
    const auto pieceSamples = static_cast<int64_t>(limit.pieceSec * sampleRate);
    if (maxSamples <= 0 || pieceSamples <= 0 || total <= maxSamples) return { Piece{ { 0, total } } };

    // 与断句器一致：找停顿的范围不超过上限的一半，免得切出一串碎段
    const int64_t search = std::min(static_cast<int64_t>(kSearchSec * sampleRate), pieceSamples / 2);
    // 最后一段至少留这么长：只剩零点几秒时，识别器容易听错，或对着一点尾音编出字来
    const int64_t minTail = search / 5;

    std::vector<Piece> pieces;
    int64_t pos = 0;
    int pauseMs = -1;
    const auto add = [&](int64_t end) {
        const SampleRange range{ pos, end };
        const bool heard = speech.empty()
            || std::any_of(speech.begin(), speech.end(), [&](const SampleRange& s) { return s.overlaps(range); });
        pieces.push_back({ range, pauseMs, heard });
        pos = end;
    };
    while (total - pos > pieceSamples) {
        int64_t from = pos + pieceSamples - search;
        int64_t to = std::min(pos + pieceSamples, total - minTail);
        // 停了很久才接着说：这段静音单独成一段，下一段紧挨着人声开始，不让静音占掉长度、逼得后面多切一刀
        const int64_t next = speech.empty() ? pos : nextSpeech(speech, pos, total);
        if (next - pos > search) {
            to = std::min(to, next);
            from = to - static_cast<int64_t>(kLongPauseSec * sampleRate);
        }
        const int64_t cut = std::clamp(chooseCut(samples, sampleRate, speech, from, to), pos + 1, to);
        add(cut);
        pauseMs = pauseAroundMs(speech, cut, total, sampleRate);
    }
    add(total);
    return pieces;
}

Outcome recognize(const std::vector<Piece>& pieces, const Steps& steps, QString* text)
{
    UtteranceJoiner joiner;
    QString joined;
    for (const Piece& piece : pieces) {
        if (steps.cancelled && steps.cancelled()) return Outcome::Cancelled;
        // 录完忘了停、开头想了很久：没人说话的那一段不送识别，Whisper 会对着静音编出字来
        if (!piece.hasSpeech && !steps.hearsFaintSpeech(piece.range)) continue;
        QString part;
        if (!steps.recognize(piece.range, &part)) return Outcome::Failed;
        // 停得再久也还是同一次听写，不按「换了位置输入」处理
        joined += joiner.join(part, std::min(piece.pauseMs, UtteranceJoiner::kFreshStartGapMs));
    }
    *text = joined + joiner.finish();
    return Outcome::Done;
}

}
