#pragma once
#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

// @brief 边录边做的那部分识别：断句（VAD）和实时字幕（流式识别），一条录音通道一份。
// 调用都在界面线程，信号也都回到界面线程。位置一律是录音中的绝对采样位置（跨会话不归零）。
class LiveSpeech : public QObject {
    Q_OBJECT
public:
    struct Sentence {
        QByteArray pcm;
        qint64 end = 0;   // 这一句音频结束处
    };

    using QObject::QObject;

    // 断句设置变了，按新设置重建检测器
    virtual void reloadDetector(int silenceMs) = 0;
    // 开始录音前调用：检测器可用（或马上可用）才返回 true，最多等几秒
    virtual bool ensureDetector(int silenceMs) = 0;
    // segment：这一块要不要断句；字幕模型装着就总是送去识别
    virtual void acceptAudio(const QByteArray& pcm, qint64 position, bool segment) = 0;
    // 断句录音停止：交出还没成句的语音。返回前会先把已经断好的句子经 sentenceReady 送完，保证顺序
    virtual QList<Sentence> finishSession() = 0;
    // 不断句的录音停止，或 ensureDetector 之后没录成
    virtual void endSession() {}
    // 这段录音里有没有人声；判断不了时返回 true，宁可多识别一段
    virtual bool hearsSpeech(const QByteArray& pcm) = 0;

    virtual void loadCaptions(const QString& repoId, int numThreads) = 0;
    // wait：返回时模型文件已经可以删（删除模型前）
    virtual void unloadCaptions(bool wait) = 0;
    // 字幕模型删了或重新下载好了：之前反复出错的记录作废
    virtual void forgetCaptionFailure() {}
    virtual QString captionRepoId() const = 0;
    // 之前的文字全部作废，从 epoch 重新开始
    virtual void restartCaptions(quint64 epoch) = 0;
    // 一句在 position 处结束（它的音频从 audioBegin 开始）：此后的字归 epoch
    virtual void cutCaptions(quint64 epoch, qint64 position, qint64 audioBegin) = 0;
    virtual void setFinalText(quint64 epoch, const QString& text) = 0;

    // “这句说完了没有”的文字判断模型。之后随用随加载，不用管进程重启
    virtual void loadScorer(const QString& modelDir) = 0;
    // 说完的概率 0..1；没加载好、出错或来不及回答时返回 -1。等待期间不会发出任何信号
    virtual float completeProbability(const QString& text) = 0;

signals:
    void speechStarted();
    void speechEnded();
    void sentenceReady(const QByteArray& pcm, qint64 end);
    void errorOccurred(const QString& title, const QString& cause);
    void partialText(quint64 epoch, const QString& text);
    void captionsReady(const QString& repoId, bool ok);
};
