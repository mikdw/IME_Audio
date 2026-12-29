#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <optional>

#include "sherpa/GpuVariant.h"

struct AppConfig;

// @brief 主程序与引擎进程（tools/ime_engine）之间的消息。两边总是同一次编译出来的，不考虑新旧版本混用，
// 但用版本号认出“软件更新到一半、旧主程序启动了新引擎”的情形。
//
// 一帧 = 两个 32 位小端长度（消息长度、音频长度）+ 消息 + 音频。音频单独放在后面，不必为它多复制一遍。
namespace EngineProtocol {

constexpr int kVersion = 3;
constexpr int kHeaderBytes = 8;
constexpr quint32 kMaxBody = 16u * 1024 * 1024;
constexpr quint32 kMaxAudio = 0x7fffffffu;

enum class Type : quint8 {
    // 主程序 → 引擎
    Load = 1,
    Transcribe,
    Ping,
    Detector,          // 断句设置，收到就（重新）建检测器
    Audio,
    Finish,
    HearsSpeech,
    CaptionLoad,
    CaptionUnload,
    CaptionRestart,
    CaptionCut,
    CaptionFinal,
    ScorerLoad,
    Score,
    FileJob,
    // 引擎 → 主程序
    Ready = 64,
    Pong,
    Log,
    Stage,             // 马上要加载 repoId：崩了就知道是哪个模型
    PunctChecked,
    LoadProblem,
    Provider,
    LoadDone,
    Progress,
    Result,
    DetectorDone,
    Speaking,
    Sentence,          // id 非 0：回应同号的 Finish，录音停止时手里剩下的
    FinishDone,
    Heard,
    Segmented,         // 到 position 为止的音频断句处理完了
    Captioned,
    CaptionDone,
    Partial,
    ScorerDone,
    Scored,
    FileProgress,
    FileVocals,
    FileSegment,       // 说话的部分从 begin 到 position
    FileDone,
};

struct Message {
    Type type = Type::Ping;
    quint64 id = 0;                    // Load / Transcribe 与它们的结果对号

    // Load：识别要用到的设置；Transcribe 只用 voiceThreshold
    int backend = 0;
    QString vadPath, languageModel, localModelRepoId, hotwords, autoLanguage;
    bool useGpu = false;
    int threads = 0;
    float hotscores = 0;
    int voiceThreshold = 0;
    bool isReload = false;
    bool usePunctuation = true;

    // Transcribe
    int sampleRate = 0;
    std::optional<QString> utteranceHotwords;
    QByteArray audio;

    // 边录边识别（引擎以 --live 启动时）
    qint64 position = 0;               // Audio 第一个采样；Sentence、CaptionCut、Segmented、Captioned 的结束处
    qint64 begin = 0;                  // CaptionCut：那一句音频的开头
    quint64 epoch = 0;
    bool segment = false;              // Audio：要不要断句
    int silenceMs = 0, minRecordMs = 0, maxSegmentMs = 0;

    float score = -1;                  // Scored：这句说完了的概率

    // 文件转录（引擎以 --file 启动时）。ScorerLoad 的模型目录也用 modelPath
    QString path, modelPath, vocalsPath;
    bool separate = false;
    int stage = 0, done = 0, total = 0;

    // 结果。ok：Result 是否识别成功；LoadDone 是否有模型可用；PunctChecked 标点模型能不能用
    bool ok = false;
    bool changed = false;              // LoadDone：这次真的换上了新模型（没装好时沿用原来的）
    bool streamHotwords = false;
    QStringList repoIds;
    QString repoId;                    // Stage、LoadProblem
    bool cudaFailed = false;
    GpuLoadResult provider;
    QString text;                      // Result 的文字；Log 的内容
    QString error;
    QString language;
    QString level;
    int version = kVersion;            // 发的一方的版本，收到时才有意义
};

void setConfig(Message& message, const AppConfig& config);
AppConfig configOf(const Message& message);

// 不含音频的部分：帧头里已写好音频长度，发完它紧接着发 message.audio
QByteArray encodeHead(const Message& message);

// 从流里逐帧取出消息。数据不对时 broken 为 true，之后不能再用
class Reader {
public:
    void append(const QByteArray& data) { m_buffer += data; }
    std::optional<Message> next();
    bool broken() const { return m_broken; }

private:
    QByteArray m_buffer;
    bool m_broken = false;
};

// 帧头：返回 false 表示长度不合理
bool parseLengths(const char* header, quint32* body, quint32* audio);
bool decodeBody(const QByteArray& body, Message* message);

}
