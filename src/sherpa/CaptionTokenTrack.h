#pragma once
#include <QList>
#include <QString>
#include <QStringList>
#include <string>
#include <utility>
#include <vector>

#include "audio/SpeechSpanTracker.h"

// @brief 流式识别器连续运行，不随切句重启：本类记下每个 token 的绝对位置，按切点把它们分给各句（epoch）。纯逻辑。
// 切点之前的 token 归旧句——切句之后才解出来的也一样；之后的归新句。
// Paraformer 没有时间戳，出字比说话晚：位置按解码位置减去典型延迟估计。它还常把一句的末字扣到下一句开口才吐出来，
// 位置上分不开，靠上一句的正式结果认领。
class CaptionTokenTrack {
public:
    // 会话开始 / 清屏：之前的内容全部作废
    void reset(quint64 epoch);
    // 识别流重建：已有的 token 保留，新流的 token 从头计数
    void newStream() { m_streamFirst = m_tokens.size(); }

    // tokens / timestamps 是当前识别流的完整结果。没有时间戳的模型（Paraformer）timestamps 为空，
    // 新 token 均匀分布在上次与本次解码位置之间，再前移 kTokenDelay。返回本次新出的词
    QList<StreamWord> update(const std::vector<std::string>& tokens, const std::vector<float>& timestamps,
                             qint64 streamBase, qint64 previousDecode, qint64 decode, int sampleRate = 16000);

    // position 之后的 token 归 epoch。audioBegin：切出的那一句音频开头，远早于它的字不算那一句的；-1 不限
    void cut(quint64 epoch, qint64 position, qint64 audioBegin = -1);
    // epoch 这一句的正式识别原文：它的末字若出现在下一句开头、本句流式文字里却没有，就是迟到的末字
    void setFinalText(quint64 epoch, const QString& text);

    // 文字有变化的句子（含变空的），按 epoch 从旧到新
    QList<std::pair<quint64, QString>> takeChanges();

    QString textOf(quint64 epoch) const;

private:
    static constexpr int kKeptEpochs = 6;   // 再早的句子早已出结果
    static constexpr qint64 kTokenDelay = 8000;      // 0.5 秒：实测 Paraformer 从说完一个字到解出它的中位延迟
    static constexpr qint64 kLeadTolerance = 16000;  // 位置是估计值，早于音频开头 1 秒以上才算上一段的

    struct Token {
        QString text;
        qint64 pos = 0;
        bool streamStart = false;   // 某个识别流的第一个 token：模型不给它前导空格
    };
    struct Epoch {
        quint64 epoch = 0;
        qint64 from = 0;
        QString reported;
        qint64 audioBegin = -1;     // 切出后才知道
        QChar finalTail;            // 正式结果的末字
        bool headChecked = false;   // 开头是不是上一句迟到的末字，只判一次
    };

    qsizetype indexAt(qint64 pos) const;
    void claimLateTokens();

    QList<Token> m_tokens;
    qsizetype m_streamFirst = 0;   // 当前识别流的第 0 个 token 在 m_tokens 里的下标
    QList<Epoch> m_epochs{ Epoch{} };
    bool m_wordPieces = false;     // Paraformer 式切分："@@" 表示与下一个 token 相连
};
