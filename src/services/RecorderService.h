#pragma once
#include <QAudioFormat>
#include <QByteArray>
#include <QIODevice>
#include <QObject>
#include <QPointer>
#include <atomic>

#include "config/AppConfig.h"
#include "interfaces/workflow_interfaces.h"

class QAudioSource;
class QThread;
class SpectrumWorker;
class SpeechSegmenter;

// @brief 麦克风录音服务：切句交给识别（utteranceReady），并给悬浮球提供音量和频谱。
// 麦克风 → 16k/单声道/Int16 → SpectrumWorker（频谱线程）；连续模式由 SpeechSegmenter（VAD 线程）按停顿断句，单句模式攒进 m_singleUtterance、停止时整段送出。
class AudioRecorderService : public IRecorder {
    Q_OBJECT
public:
    explicit AudioRecorderService(const AppConfig& config, QObject* parent = nullptr);
    ~AudioRecorderService() override;

    bool startListening() override;

    // 系统默认麦克风被通话场景换成虚拟声卡时，仍录指定的真实麦克风；空串取消
    void setDeviceOverride(const QString& name) { m_deviceOverride = name; }
    void stopListening() override;
    void pause() override;
    void resume() override;
    bool isListening() const override;
    bool isPaused() const override;

    void updateConfig() override;

    bool isVoiceActive() const;

    // 实时字幕的音频抽头，默认关闭；开启后每块 16k/单声道/Int16 数据通过 audioChunk 发出
    void setAudioTapEnabled(bool enabled) { m_audioTap = enabled; }
    // 最近一次交出的那一句音频结束处的绝对采样位置：实时字幕按它把词分到各句
    qint64 lastSentenceEnd() const { return m_lastSentenceEnd; }
    // 那一句音频开头的绝对采样位置
    qint64 lastSentenceBegin() const { return m_lastSentenceBegin; }
    // 本次录音是按住鼠标说话：自动监听开着、松开时还一句都没交出过，就整段送识别。下次开录时失效
    void keepWholeRecording() { m_keepWhole = true; }
    // 断句器（在 VAD 线程），流式识别的进度直接送给它
    SpeechSegmenter* segmenter() const { return m_segmenter; }

    static QStringList availableMicrophones();

signals:
    // position：这一块第一个采样的绝对位置
    void audioChunk(const QByteArray& pcm, qint64 position);
    void deviceLost();

private slots:
    void onAudioDataReady();
    void onSpeechStarted();
    void onSpeechEnded();
    void onSentenceReady(const QByteArray& pcmData, int sampleRate);
    void onSentenceEnd(qint64 position) { m_pendingEnd = position; }

private:
    QString m_deviceOverride;
    bool ensureMicrophonePermission();
    bool ensureSegmenterReady();
    bool openMicrophone();

    void emitSingleUtterance();
    void emitUnfinishedSentences();
    void emitSentence(const QByteArray& pcm, int sampleRate, qint64 end);

    void readAndDispatch();

    const AppConfig& m_config;

    QAudioSource* m_audioSource = nullptr;
    QPointer<QIODevice> m_audioDevice;
    QAudioFormat m_deviceFormat;         
    bool m_needsConversion = false;
    bool m_isPaused = false;
    std::atomic<bool> m_voiceActive{ false };
    std::atomic<bool> m_audioTap{ false };

    QByteArray m_singleUtterance;
    qint64 m_position = 0;          // 已分发的采样总数，跨会话不归零，迟到的上一会话事件对不上号
    qint64 m_lastSentenceEnd = 0;
    qint64 m_pendingEnd = 0;        // 断句器刚报的句末，紧接着的那一句用
    qint64 m_lastSentenceBegin = 0;
    bool m_keepWhole = false;       // 整段留着备用；交出过一句就不用了
    SpectrumWorker* m_spectrumWorker = nullptr;
    QThread* m_spectrumThread = nullptr;
    SpeechSegmenter* m_segmenter = nullptr;
    QThread* m_segmenterThread = nullptr;

};
