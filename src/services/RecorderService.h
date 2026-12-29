#pragma once
#include <QAudioFormat>
#include <QByteArray>
#include <QIODevice>
#include <QObject>
#include <QPointer>
#include <atomic>

#include "audio/HoldRecording.h"
#include "config/AppConfig.h"
#include "interfaces/workflow_interfaces.h"

class QAudioSource;
class QThread;
class SpectrumWorker;
class LiveSpeech;

// @brief 麦克风录音服务：切句交给识别（utteranceReady），并给悬浮球提供音量和频谱。
// 麦克风 → 16k/单声道/Int16 → SpectrumWorker（频谱线程）；连续模式由 LiveSpeech 按停顿断句，单句模式攒进 m_singleUtterance、停止时整段送出。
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

    // 最近一次交出的那一句音频结束处的绝对采样位置：实时字幕按它把词分到各句
    qint64 lastSentenceEnd() const { return m_lastSentenceEnd; }
    // 那一句音频开头的绝对采样位置
    qint64 lastSentenceBegin() const { return m_lastSentenceBegin; }
    // 本次录音是按住鼠标说话：自动监听开着时整段留着备用，见 HoldRecording。下次开录时失效
    void keepWholeRecording();
    // 断句和实时字幕
    LiveSpeech* liveSpeech() const { return m_live; }

    static QStringList availableMicrophones();

signals:
    void deviceLost();

private slots:
    void onAudioDataReady();
    void onSpeechStarted();
    void onSpeechEnded();
    void onSentenceReady(const QByteArray& pcmData, qint64 end);

private:
    QString m_deviceOverride;
    bool ensureMicrophonePermission();
    bool ensureDetectorReady();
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

    QByteArray m_singleUtterance;
    qint64 m_position = 0;          // 已分发的采样总数，跨会话不归零，迟到的上一会话事件对不上号
    qint64 m_lastSentenceEnd = 0;
    qint64 m_lastSentenceBegin = 0;
    HoldRecording m_hold;
    SpectrumWorker* m_spectrumWorker = nullptr;
    QThread* m_spectrumThread = nullptr;
    LiveSpeech* m_live = nullptr;
};
