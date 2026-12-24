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
class CaptionTokenTrack {
public:
    // 会话开始 / 清屏：之前的内容全部作废
    void reset(quint64 epoch);
    // 识别流重建：已有的 token 保留，新流的 token 从头计数
    void newStream() { m_streamFirst = m_tokens.size(); }

    // tokens / timestamps 是当前识别流的完整结果。没有时间戳的模型（Paraformer）timestamps 为空，
    // 新 token 均匀分布在上次与本次解码位置之间。返回本次新出的词
    QList<StreamWord> update(const std::vector<std::string>& tokens, const std::vector<float>& timestamps,
                             qint64 streamBase, qint64 previousDecode, qint64 decode, int sampleRate = 16000);

    // position 之后的 token 归 epoch
    void cut(quint64 epoch, qint64 position);

    // 文字有变化的句子（含变空的），按 epoch 从旧到新
    QList<std::pair<quint64, QString>> takeChanges();

    QString textOf(quint64 epoch) const;

private:
    static constexpr int kKeptEpochs = 6;   // 再早的句子早已出结果

    struct Token {
        QString text;
        qint64 pos = 0;
        bool streamStart = false;   // 某个识别流的第一个 token：模型不给它前导空格
    };
    struct Epoch {
        quint64 epoch = 0;
        qint64 from = 0;
        QString reported;
    };

    quint64 epochAt(qint64 pos) const;

    QList<Token> m_tokens;
    qsizetype m_streamFirst = 0;   // 当前识别流的第 0 个 token 在 m_tokens 里的下标
    QList<Epoch> m_epochs{ Epoch{} };
    bool m_wordPieces = false;     // Paraformer 式切分："@@" 表示与下一个 token 相连
};
