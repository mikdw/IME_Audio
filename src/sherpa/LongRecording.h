#pragma once
#include <QString>
#include <functional>
#include <vector>

#include "audio/PauseCut.h"

// 本地模型一次识别能处理多长的音频（见 ModelRegistry::DecodeLimitOf）
struct DecodeLimit {
    double maxSec = 0;     // 超过这个长度就要切开；0 = 没有上限
    double pieceSec = 0;   // 切开后每段最长多少
};

// @brief 录音比模型一次能识别的还长时，按停顿切成几段依次识别，再拼回一次结果。
// 纯逻辑：找人声和识别由调用方传入，便于单测。
namespace LongRecording {

struct Piece {
    SampleRange range;
    int pauseMs = -1;         // 与上一段之间停顿了多久；第一段为 -1
    bool hasSpeech = true;    // speech 里有没有人声落在这一段
};

// 各段首尾相接、合起来正好是整段录音；没超过上限时只有一段。
// speech 是整段录音里的人声段。为空时（没有 VAD，或噪声太大它一点人声都没听到）按音量找最安静处，
// 各段都当作有人声，交给识别器判断
std::vector<Piece> split(const std::vector<float>& samples, int sampleRate,
                         const std::vector<SampleRange>& speech, const DecodeLimit& limit);

struct Steps {
    // 识别一段；返回 false 时整次识别算失败，由调用方报错，不能悄悄少一截
    std::function<bool(const SampleRange& range, QString* text)> recognize;
    // 对 VAD 说没有人声的段再确认一次
    std::function<bool(const SampleRange& range)> hearsFaintSpeech;
    // 每段开始前查一次，返回 true 就中止
    std::function<bool()> cancelled;
};

enum class Outcome { Done, Failed, Cancelled };
Outcome recognize(const std::vector<Piece>& pieces, const Steps& steps, QString* text);

}
