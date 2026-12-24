#include "PauseCut.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace PauseCut {

int64_t searchSamples(int64_t limit, int sampleRate)
{
    constexpr int64_t kSearchSec = 10;
    return std::min(kSearchSec * sampleRate, limit / 2);
}

std::optional<SampleRange> longestPause(const std::vector<SampleRange>& speech, size_t from, size_t size)
{
    std::optional<SampleRange> best;
    double bestScore = 0.0;
    for (size_t i = 1; i < speech.size(); ++i) {
        const SampleRange pause{ speech[i - 1].end, speech[i].begin };
        if (pause.size() <= 0) continue;
        const int64_t mid = pause.middle();
        if (mid < static_cast<int64_t>(from) || mid >= static_cast<int64_t>(size)) continue;
        // 越靠后切，本段越完整：每秒折算 20 ms 的停顿
        const double score = double(pause.size()) + 0.02 * double(mid - static_cast<int64_t>(from));
        if (score > bestScore) {
            bestScore = score;
            best = pause;
        }
    }
    return best;
}

size_t quietestPoint(const float* samples, size_t size, size_t from, int sampleRate)
{
    // 20 ms 一帧算能量，再用 200 ms 滑窗取平均，字与字之间的短暂间隙不会被当成停顿
    const size_t frame = static_cast<size_t>(sampleRate / 50);
    constexpr size_t kWinFrames = 10;
    if (frame == 0) return size;
    const size_t frames = size / frame;
    const size_t first = from / frame;
    if (frames < first + kWinFrames) return size;

    std::vector<float> db(frames);
    for (size_t f = first; f < frames; ++f) {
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
        const float seconds = float((f - first) * frame) / sampleRate;
        const float score = winSum / kWinFrames - 0.5f * seconds;
        if (score <= bestScore) {
            bestScore = score;
            bestFrame = f;
        }
    }
    return (bestFrame + kWinFrames / 2) * frame;
}

}
