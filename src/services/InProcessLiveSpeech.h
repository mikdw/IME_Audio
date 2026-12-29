#pragma once
#include <functional>
#include <memory>

#include <QThreadPool>

#include "services/interfaces/live_speech.h"

class EouClassifier;
class QThread;
class SpeechSegmenter;
class StreamingEngine;
struct AppConfig;

// @brief 在本进程里断句和识别字幕，各占一个线程。Windows / Linux 的主程序用它，macOS 的引擎进程也用它。
class InProcessLiveSpeech : public LiveSpeech {
    Q_OBJECT
public:
    explicit InProcessLiveSpeech(const AppConfig& config, QObject* parent = nullptr);
    ~InProcessLiveSpeech() override;

    void reloadDetector(int silenceMs) override;
    bool ensureDetector(int silenceMs) override;
    void acceptAudio(const QByteArray& pcm, qint64 position, bool segment) override;
    QList<Sentence> finishSession() override;
    bool hearsSpeech(const QByteArray& pcm) override;
    void loadCaptions(const QString& repoId, int numThreads) override;
    void unloadCaptions(bool wait) override;
    QString captionRepoId() const override;
    void restartCaptions(quint64 epoch) override;
    void cutCaptions(quint64 epoch, qint64 position, qint64 audioBegin) override;
    void setFinalText(quint64 epoch, const QString& text) override;
    void loadScorer(const QString& modelDir) override;
    float completeProbability(const QString& text) override;

    // 引擎进程用：先在断句线程里改好设置再重建检测器，两边不会同时读写同一份设置
    void updateSettings(std::function<void()> change, int silenceMs);

    // 字幕模型还没装好时收到的录音要不要留着，装好后补上。平时不留；引擎重启后要补字幕，才打开
    void setQueueWhileLoading(bool on) { m_queueWhileLoading = on; }

signals:
    // 以下供引擎进程向主程序报进度
    void detectorReloaded(bool ok);
    // 到 end 为止的音频处理完了，它产生的句子或文字已经发出
    void segmented(qint64 end);
    void captioned(qint64 end);
    void scorerLoaded(bool ok);

private:
    SpeechSegmenter* m_segmenter = nullptr;
    QThread* m_segmenterThread = nullptr;
    StreamingEngine* m_streaming = nullptr;
    QThreadPool m_scorerPool;
    std::shared_ptr<EouClassifier> m_scorer;
    bool m_scorerLoading = false;
    bool m_captionsReady = false;
    bool m_queueWhileLoading = false;
    qint64 m_pendingEnd = 0;   // 断句器刚报的句末，紧接着的那一句用
};
