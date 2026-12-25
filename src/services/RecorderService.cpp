#include "RecorderService.h"
#include <QMediaDevices>
#include <QAudioDevice>
#include <QAudioSource>
#include <QCoreApplication>
#include <QThread>
#include <QtMath>
#include <cmath>

#include "audio/AudioFormatConverter.h"
#include "audio/spectrum/SpectrumWorker.h"
#include "audio/SpeechSegmenter.h"
#include "utils/Logger.h"
#include "utils/PlatformPermissions.h"

namespace {

bool isCustomDevice(const QString& name)
{
    return !name.isEmpty() && name != AudioConfig::kDefaultDeviceName;
}

QAudioDevice findDevice(const QList<QAudioDevice>& devices, const QAudioDevice& fallback, const QString& name)
{
    if (!isCustomDevice(name)) return fallback;
    for (const auto& d : devices) {
        if (d.description() == name) return d;
    }
    return fallback;
}

}


AudioRecorderService::AudioRecorderService(const AppConfig& config, QObject* parent)
    : IRecorder(parent), m_config(config)
{
    m_spectrumThread = new QThread(this);
    m_spectrumWorker = new SpectrumWorker(m_config.audio.sampleRate);
    m_spectrumWorker->moveToThread(m_spectrumThread);
    connect(m_spectrumThread, &QThread::finished, m_spectrumWorker, &QObject::deleteLater);
    connect(m_spectrumWorker, &SpectrumWorker::spectrumReady, this, &AudioRecorderService::spectrumUpdated);
    connect(m_spectrumWorker, &SpectrumWorker::levelUpdated, this, &AudioRecorderService::levelUpdated);
    m_spectrumThread->start();

    m_segmenterThread = new QThread(this);
    m_segmenter = new SpeechSegmenter(config, m_config.audio.sampleRate);
    m_segmenter->moveToThread(m_segmenterThread);
    connect(m_segmenterThread, &QThread::finished, m_segmenter, &QObject::deleteLater);
    connect(m_segmenter, &SpeechSegmenter::speechStarted, this, &AudioRecorderService::onSpeechStarted);
    connect(m_segmenter, &SpeechSegmenter::speechEnded, this, &AudioRecorderService::onSpeechEnded);
    connect(m_segmenter, &SpeechSegmenter::sentenceEnd, this, &AudioRecorderService::onSentenceEnd);
    connect(m_segmenter, &SpeechSegmenter::sentenceReady, this, &AudioRecorderService::onSentenceReady);
    connect(m_segmenter, &SpeechSegmenter::errorOccurred, this, &AudioRecorderService::errorOccurred);
    m_segmenterThread->start();
}

AudioRecorderService::~AudioRecorderService()
{
    m_spectrumThread->quit();
    m_spectrumThread->wait();
    m_segmenterThread->quit();
    m_segmenterThread->wait();
}

void AudioRecorderService::updateConfig()
{
    m_segmenter->setSilenceMs(m_config.effectiveSilenceTimeoutMs());
    QMetaObject::invokeMethod(m_segmenter, "reloadDetector", Qt::QueuedConnection);
}

bool AudioRecorderService::startListening()
{
    if (m_audioSource) return true;
    if (!ensureMicrophonePermission()) return false;
    if (!ensureSegmenterReady()) return false;
    if (!openMicrophone()) return false;

    connect(m_audioDevice, &QIODevice::readyRead, this, &AudioRecorderService::onAudioDataReady);
    m_isPaused = false;
    m_singleUtterance.clear();
    m_hold.reset();
    m_voiceActive = false;

    emit voiceStarted();
    return true;
}

void AudioRecorderService::stopListening()
{
    if (!m_audioSource) return;
    m_voiceActive = false;

    readAndDispatch();

    if (m_config.effectiveContinuousMode()) {
        emitUnfinishedSentences();
    } else {
        emitSingleUtterance();
    }

    m_audioSource->disconnect(this);
    m_audioSource->stop();
    m_audioSource->deleteLater();
    m_audioSource = nullptr;
    m_audioDevice = nullptr;
    m_singleUtterance.clear();
    m_isPaused = false;
    QMetaObject::invokeMethod(m_spectrumWorker, "resetLevel", Qt::QueuedConnection);
}

void AudioRecorderService::pause()
{
    if (!m_audioSource || m_isPaused) return;
    m_audioSource->suspend();
    m_isPaused = true;
    QMetaObject::invokeMethod(m_spectrumWorker, "resetLevel", Qt::QueuedConnection);
}

void AudioRecorderService::resume()
{
    if (!m_audioSource || !m_isPaused) return;
    m_audioSource->resume();
    m_isPaused = false;
}

bool AudioRecorderService::isListening() const { return m_audioSource != nullptr; }
bool AudioRecorderService::isPaused() const { return m_isPaused; }
bool AudioRecorderService::isVoiceActive() const { return m_voiceActive.load(); }

bool AudioRecorderService::ensureMicrophonePermission()
{
    using Status = PlatformPermissions::Status;

    const Status status = PlatformPermissions::microphoneStatus();
    LOG_DEBUG(QString("Recorder | microphone permission status=%1").arg(static_cast<int>(status)));
    if (status == Status::Granted || status == Status::NotRequired) {
        return true;
    }

    if (status == Status::NotDetermined) {
        LOG_WARN("Microphone permission not determined yet, requesting it");
        // 系统授权框是异步的，本次启动只能先失败：用户点「允许」之后再触发一次热键即可。
        PlatformPermissions::requestMicrophoneAccess([](bool granted) {
            LOG_INFO(QString("Microphone permission request finished: %1")
                         .arg(granted ? "granted" : "denied"));
        });
        emit errorOccurred(tr("录音启动失败"),
                           tr("请在系统弹出的授权框中允许使用麦克风，然后重新开始录音"));
        return false;
    }

    // 已被拒绝：系统不会再弹框。交给界面弹常驻提示窗，由用户决定是否去系统设置
    LOG_ERROR("Microphone permission denied");
    emit microphoneDenied();
    return false;
}

bool AudioRecorderService::ensureSegmenterReady()
{
    if (!m_config.effectiveContinuousMode() || m_segmenter->isReady()) return true;

    m_segmenter->setSilenceMs(m_config.effectiveSilenceTimeoutMs());
    QMetaObject::invokeMethod(m_segmenter, "reloadDetector", Qt::BlockingQueuedConnection);
    if (m_segmenter->isReady()) return true;
    LOG_ERROR("Recorder | VAD not ready, continuous mode cannot start");
    return false;
}

bool AudioRecorderService::openMicrophone()
{
    QAudioFormat format;
    format.setSampleRate(m_config.audio.sampleRate);
    format.setChannelCount(m_config.audio.channels);
    format.setSampleFormat(m_config.audio.bitsPerSample == 8 ? QAudioFormat::UInt8 : QAudioFormat::Int16);

    const QAudioDevice device = findDevice(QMediaDevices::audioInputs(),
        QMediaDevices::defaultAudioInput(),
        m_deviceOverride.isEmpty() ? m_config.audio.deviceName : m_deviceOverride);

    LOG_DEBUG(QString("Recorder | input device: %1 (id=%2, null=%3), configured name='%4'")
                  .arg(device.description(), QString::fromUtf8(device.id())).arg(device.isNull()).arg(m_config.audio.deviceName));
    if (device.isNull()) {
        LOG_ERROR("Recorder | no audio input device available");
    }

    if (!device.isFormatSupported(format)) {
        LOG_DEBUG(QString("Default format not supported (rate=%1 ch=%2 fmt=%3), trying to use the nearest.")
                      .arg(format.sampleRate()).arg(format.channelCount()).arg(static_cast<int>(format.sampleFormat())));
        format = device.preferredFormat();
    }

    m_audioSource = new QAudioSource(device, format, this);
    // 缓冲区是设备侧的，必须按设备实际格式算
    m_audioSource->setBufferSize(static_cast<qsizetype>(format.bytesForDuration(800 * 1000)));
    connect(m_audioSource, &QAudioSource::stateChanged, this, [this](QAudio::State state) {
        LOG_DEBUG(QString("Recorder | QAudioSource state=%1 error=%2")
                      .arg(static_cast<int>(state)).arg(m_audioSource ? static_cast<int>(m_audioSource->error()) : -1));
        if (state != QAudio::StoppedState || !m_audioSource || !m_audioDevice) return;
        const QAudio::Error error = m_audioSource->error();
        if (error == QAudio::NoError || error == QAudio::UnderrunError) return;

        LOG_ERROR(QString("Recorder | input device lost, error=%1").arg(static_cast<int>(error)));
        emit errorOccurred(tr("录音中断"), tr("麦克风已断开或不可用，请检查设备后重新开始"));
        QMetaObject::invokeMethod(this, &AudioRecorderService::deviceLost, Qt::QueuedConnection);
    });

    m_audioDevice = m_audioSource->start();
    if (!m_audioDevice) {
        LOG_ERROR(QString("Recorder | QAudioSource::start failed (state=%1, error=%2); "
                          "if microphone permission is granted, check whether another app holds the device exclusively")
                      .arg(static_cast<int>(m_audioSource->state())).arg(static_cast<int>(m_audioSource->error())));
        m_audioSource->disconnect(this);
        m_audioSource->deleteLater();
        m_audioSource = nullptr;
        emit errorOccurred(tr("录音启动失败"), tr("无法打开麦克风，请检查设备是否已连接或被其他程序独占"));
        return false;
    }

    m_deviceFormat = m_audioSource->format();
    m_needsConversion = !AudioFormatConverter::isInternalFormat(m_deviceFormat, m_config.audio.sampleRate);
    if (m_needsConversion) {
        LOG_WARN(QString("Recorder | device format %1Hz/%2ch/fmt=%3 differs from expected %4Hz/1ch/Int16, format conversion enabled")
                     .arg(m_deviceFormat.sampleRate()).arg(m_deviceFormat.channelCount())
                     .arg(static_cast<int>(m_deviceFormat.sampleFormat())).arg(m_config.audio.sampleRate));
    }
    LOG_DEBUG(QString("Sample Rate: %1").arg(m_deviceFormat.sampleRate()));
    LOG_DEBUG(QString("Channels: %1").arg(m_deviceFormat.channelCount()));
    LOG_DEBUG(QString("Sample Format: %1").arg(static_cast<int>(m_deviceFormat.sampleFormat())));
    return true;
}

void AudioRecorderService::onAudioDataReady()
{
    readAndDispatch();
}

void AudioRecorderService::readAndDispatch()
{
    if (!m_audioDevice) return;
    QByteArray chunk = m_audioDevice->readAll();
    if (chunk.isEmpty()) return;
    if (m_needsConversion) {
        chunk = AudioFormatConverter::toInternalPcm(chunk, m_deviceFormat, m_config.audio.sampleRate);
        if (chunk.isEmpty()) return;
    }

    QMetaObject::invokeMethod(m_spectrumWorker, "processChunk", Qt::QueuedConnection,
        Q_ARG(QByteArray, chunk));

    const qint64 position = m_position;
    m_position += chunk.size() / 2;

    if (m_audioTap.load()) {
        emit audioChunk(chunk, position);
    }

    if (m_config.effectiveContinuousMode()) {
        QMetaObject::invokeMethod(m_segmenter, "processChunk", Qt::QueuedConnection,
            Q_ARG(QByteArray, chunk), Q_ARG(qint64, position));
        m_hold.append(chunk);
    } else {
        m_singleUtterance.append(chunk);
    }
}

void AudioRecorderService::onSpeechStarted()
{
    m_voiceActive = true;
    emit voiceStarted();
}

void AudioRecorderService::onSpeechEnded()
{
    m_voiceActive = false;
    emit voiceStopped();
}

void AudioRecorderService::onSentenceReady(const QByteArray& pcmData, int sampleRate)
{
    if (m_config.effectiveContinuousMode() && !pcmData.isEmpty()) {
        emitSentence(pcmData, sampleRate, m_pendingEnd);
    }
}

void AudioRecorderService::keepWholeRecording()
{
    m_hold.begin(qsizetype(m_config.audio.maxSegmentMs) * m_config.audio.sampleRate / 1000 * 2);
}

void AudioRecorderService::emitSentence(const QByteArray& pcm, int sampleRate, qint64 end)
{
    m_hold.reset();
    m_lastSentenceEnd = end;
    m_lastSentenceBegin = end - pcm.size() / 2;
    emit utteranceReady(pcm, sampleRate);
}

void AudioRecorderService::emitSingleUtterance()
{
    if (m_singleUtterance.isEmpty()) return;
    m_lastSentenceEnd = m_position;
    m_lastSentenceBegin = m_position - m_singleUtterance.size() / 2;
    emit utteranceReady(m_singleUtterance, m_config.audio.sampleRate);
    emit voiceStopped();
    m_singleUtterance.clear();
}

void AudioRecorderService::emitUnfinishedSentences()
{
    QList<QByteArray> unfinished;
    QList<qint64> ends;
    QMetaObject::invokeMethod(m_segmenter, [this, &unfinished, &ends]() { unfinished = m_segmenter->finishSession(&ends); },
                              Qt::BlockingQueuedConnection);

    // 断句器之前已经发出、还排在主线程队列里的句子先送出，否则句子顺序会颠倒
    QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);

    const auto hearsSpeech = [this](const QByteArray& pcm) {
        bool heard = false;
        QMetaObject::invokeMethod(m_segmenter, [this, &pcm, &heard]() { heard = m_segmenter->hearsSpeech(pcm); },
                                  Qt::BlockingQueuedConnection);
        return heard;
    };
    const HoldRecording::Release release = m_hold.release(!unfinished.isEmpty(), hearsSpeech);
    if (release != HoldRecording::Release::Pieces) {
        const QByteArray whole = m_hold.audio();
        m_hold.reset();
        if (release == HoldRecording::Release::Nothing) return;
        emitSentence(whole, m_config.audio.sampleRate, m_position);
        emit voiceStopped();
        return;
    }

    for (int i = 0; i < unfinished.size(); ++i) {
        const QByteArray& pcm = unfinished[i];
        if (!pcm.isEmpty()) emitSentence(pcm, m_config.audio.sampleRate, ends.value(i));
    }
}

QStringList AudioRecorderService::availableMicrophones()
{
    QStringList names;
    names << AudioConfig::kDefaultDeviceName;
    for (const auto& dev : QMediaDevices::audioInputs())
        names << dev.description();
    return names;
}
