#pragma once
#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>
#include <atomic>
#include <memory>

#include "CaptionTokenTrack.h"
#include "SherpaConfig.h"

class QThread;

// @brief 实时字幕用的流式识别引擎：连续识别全部音频，切句不重启，字按时间戳分到各句。
// 同时把「出了哪些词、识别到哪」报给断句器，让 VAD 漏掉的话也能保留。
class StreamingEngine : public QObject
{
    Q_OBJECT
public:
    StreamingEngine();
    ~StreamingEngine() override;

    bool isReady() const { return m_ready.load(); }
    QString loadedRepoId() const;

public slots:
    void loadModel(const QString &repoId, int numThreads);
    void unloadModel();
    // position：这一块第一个采样的绝对位置
    void acceptAudio(const QByteArray &pcm, qint64 position);
    // 会话开始 / 清屏：之前的文字全部作废，换新的识别流
    void restart(quint64 epoch);
    // 一句在 position 处结束（它的音频从 audioBegin 开始）：此后的字归 epoch
    void cut(quint64 epoch, qint64 position, qint64 audioBegin);
    // epoch 这一句的正式识别原文
    void setFinalText(quint64 epoch, const QString &text);

signals:
    void partialText(quint64 epoch, const QString &text);
    // 本次解码新出的词，以及文字已确定到的绝对位置
    void progressed(const QList<StreamWord> &words, qint64 front);
    void modelReady(const QString &repoId, bool ok);

private:
    bool startStream(qint64 position);
    void fail(const char *what, const QString &detail);
    void publishChanges();

    static constexpr int kSampleRate = 16000;
    static constexpr qint64 kRestartAfter = 3 * 60 * kSampleRate;   // 识别流的结果只增不减，定期换新流限制内存和耗时
    static constexpr qint64 kQuietBeforeRestart = 3 * kSampleRate / 2;
    static constexpr qint64 kUndecided = kSampleRate / 5;           // 解码位置前这一小段的字还可能没出来

    QThread *m_thread = nullptr;
    std::unique_ptr<sherpa_onnx::cxx::OnlineRecognizer> m_recognizer;
    std::unique_ptr<sherpa_onnx::cxx::OnlineStream> m_stream;
    std::atomic<bool> m_ready{false};
    QString m_repoId;
    mutable QMutex m_repoMutex;

    CaptionTokenTrack m_track;
    qint64 m_streamBase = -1;    // 当前流第 0 个采样的绝对位置；-1 表示下一块音频开新流
    qint64 m_nextPosition = 0;
    qint64 m_decoded = 0;
    qint64 m_lastWordAt = 0;     // 最近一次出新词时的解码位置
};
