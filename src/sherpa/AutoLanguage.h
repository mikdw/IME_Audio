#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>

// @brief 自动识别语言模式的语种判定：中文 + 一门外语（可夹英语），每句话由通用模型和外语专用模型各识别一遍，
// 再决定这句是什么语言、用哪一份文字。纯逻辑，不依赖 sherpa，便于单测。
namespace AutoLanguage {

// 支持的组合：en = 中文+英语，tl = 中文+菲律宾语(+英语)，hi = 中文+印地语(+英语)
inline bool isPair(const QString& pair)
{
    return pair == QLatin1String("en") || pair == QLatin1String("tl") || pair == QLatin1String("hi");
}

// 组合需要的全部模型，第一个是通用的 SenseVoice，第二个（en 组合没有）是外语专用模型；界面据此检查、下载。
// 组合无效时为空
QStringList modelsFor(const QString& pair);
// 模型的下载大小（MB），下载前告诉用户；不是自动模式用的模型返回 0
int downloadSizeMb(const QString& repoId);

struct Input {
    QString pair;
    QString senseVoiceText;
    QString senseVoiceTag;      // SenseVoice 给出的语种标签，如 <|zh|>、<|yue|>、<|en|>
    QString specialText;        // 专用模型的文字；en 组合不用
    double meanLogProb = 0;     // 专用模型各 token log 概率的平均值；模型不给时为 0
    int tokenCount = 0;         // 参与平均的 token 数
    double seconds = 0;         // 音频时长
};

struct Decision {
    QString language;           // zh / en / tl / hi；两份识别都没有内容时为空
    QString text;               // 该用的那份文字
    double score = 0;    // 判定的得分，离 0 越近越没把握；中英组合只看标签和文字，恒为 0
};

Decision decide(const Input& input);

// 只有一段文字可看时（实时字幕兜底）：以汉字为主算 zh，否则 en
QString scriptLanguage(const QString& text);

// 从识别结果的 json 里累加 ys_log_probs；没有这一项时什么都不加
void addLogProbs(const QByteArray& json, double* sum, int* count);

}
