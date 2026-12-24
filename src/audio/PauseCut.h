#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// 一段音频里的采样范围 [begin, end)
struct SampleRange {
    int64_t begin = 0;
    int64_t end = 0;
    int64_t size() const { return end - begin; }
    int64_t middle() const { return (begin + end) / 2; }
    bool overlaps(const SampleRange& other) const { return begin < other.end && other.begin < end; }
};

// @brief 语音太长必须切开时，在哪里切。纯逻辑：人声段由调用方用 VAD 算好传进来。
// 断句器（连续说话超过单句上限）和长录音切分共用这一套打分。
namespace PauseCut {

// 在一段末尾多长的范围里找切点：最多 10 秒，且不超过上限的一半。
// 上限很短（如 3 秒）时若整段都可搜，切点可能落在段首，剩下的一进来就又满上限，会连续切出一串碎段
int64_t searchSamples(int64_t limit, int sampleRate);

// 相邻两段人声之间最长的停顿，越靠后略加偏好；只看正中落在 [from, size) 里的，没有则为空
std::optional<SampleRange> longestPause(const std::vector<SampleRange>& speech, size_t from, size_t size);

// 找不到停顿时用：[from, size) 里最安静处；范围不足 200 ms 时返回 size
size_t quietestPoint(const float* samples, size_t size, size_t from, int sampleRate);

}
