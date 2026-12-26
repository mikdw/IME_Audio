// 顶替 sherpa-onnx 语音合成的 C 接口。模型文件的内容决定它怎么表现，与用坏文件实测真库的结果对应：
//   "half"         创建时抛异常（模型或 .fst 被截断）
//   "bad at run"   创建成功，合成时抛异常
//   "rejected"     返回空、不抛异常（配置没通过校验）
//   其它           合成出一段声音
#include "fake_sherpa_tts.h"
#include "c-api.h"
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

struct SherpaOnnxOfflineTts {
    std::string model;
};

namespace {
// 不直接在 extern "C" 函数里写 throw：MSVC 会警告它不该抛异常
[[noreturn]] void raise(const char* what) { throw std::runtime_error(what); }

FakeTtsFiles lastFiles;   // 合成线程写，测试收到它的信号之后才读
}

FakeTtsFiles lastFakeTtsFiles() { return lastFiles; }

const SherpaOnnxOfflineTts* SherpaOnnxCreateOfflineTts(const SherpaOnnxOfflineTtsConfig* config)
{
    const auto& vits = config->model.vits;
    lastFiles = { vits.model, vits.tokens, vits.data_dir, vits.lexicon, config->rule_fsts };
    std::ifstream file(config->model.vits.model, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(file)), {});
    if (content == "half") raise("Protobuf parsing failed.");
    if (content == "rejected") return nullptr;
    return new SherpaOnnxOfflineTts{ content };
}

void SherpaOnnxDestroyOfflineTts(const SherpaOnnxOfflineTts* tts) { delete tts; }
int32_t SherpaOnnxOfflineTtsSampleRate(const SherpaOnnxOfflineTts*) { return 16000; }
int32_t SherpaOnnxOfflineTtsNumSpeakers(const SherpaOnnxOfflineTts*) { return 1; }

const SherpaOnnxGeneratedAudio* SherpaOnnxOfflineTtsGenerateWithConfig(
    const SherpaOnnxOfflineTts* tts, const char*, const SherpaOnnxGenerationConfig*,
    SherpaOnnxGeneratedAudioProgressCallbackWithArg callback, void* arg)
{
    if (tts->model == "bad at run") raise("unordered_map::at: key not found");
    const float samples[] = { 0.1f, 0.2f };
    callback(samples, 2, 1.0f, arg);
    return new SherpaOnnxGeneratedAudio{};
}

void SherpaOnnxDestroyOfflineTtsGeneratedAudio(const SherpaOnnxGeneratedAudio* audio) { delete audio; }
