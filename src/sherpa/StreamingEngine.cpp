#include "StreamingEngine.h"
#include <QMetaObject>
#include <QThread>
#include <vector>
#include "config/AppConfig.h"
#include "utils/Background.h"
#include "utils/Logger.h"

StreamingEngine::StreamingEngine()
{
    m_thread = Background::createEventThread("streaming");
    moveToThread(m_thread);
    m_thread->start();
}

StreamingEngine::~StreamingEngine()
{
    // 识别器必须在自己的线程里释放
    if (m_thread->isRunning()) {
        QMetaObject::invokeMethod(this, &StreamingEngine::unloadModel, Qt::BlockingQueuedConnection);
        m_thread->quit();
        m_thread->wait();
    }
    delete m_thread;
}

QString StreamingEngine::loadedRepoId() const
{
    QMutexLocker lock(&m_repoMutex);
    return m_repoId;
}

void StreamingEngine::loadModel(const QString &repoId, int numThreads)
{
    if (m_ready.load() && loadedRepoId() == repoId) return;
    unloadModel();

    // 只用 CPU，GPU 留给正式转录
    SherpaConfig settings;   // 流式模型用不到语言和热词
    settings.threads = numThreads;
    settings.useGpu = false;
    auto result = ModelRegistry::GetConfig(repoId, settings, /*allowHotwords=*/false);
    auto *online = std::get_if<std::unique_ptr<sherpa_onnx::cxx::OnlineRecognizer>>(&result.recognizer);
    if (!result.isLoaded || !online || !*online) {
        LOG_WARN(QString("Live caption model failed to load: %1").arg(repoId));
        emit modelReady(repoId, false);
        return;
    }

    try {
        m_recognizer = std::move(*online);
        m_stream = std::make_unique<sherpa_onnx::cxx::OnlineStream>(m_recognizer->CreateStream());
    } catch (const std::exception &e) {
        LOG_WARN(QString("Live caption stream creation failed: %1").arg(QString::fromLocal8Bit(e.what())));
        m_stream.reset();
        m_recognizer.reset();
        emit modelReady(repoId, false);
        return;
    }

    {
        QMutexLocker lock(&m_repoMutex);
        m_repoId = repoId;
    }
    m_streamBase = -1;
    m_ready = true;
    LOG_INFO(QString("Live caption model ready: %1").arg(repoId));
    emit modelReady(repoId, true);
}

void StreamingEngine::unloadModel()
{
    const bool wasReady = m_ready.exchange(false);
    m_stream.reset();
    m_recognizer.reset();
    m_streamBase = -1;
    {
        QMutexLocker lock(&m_repoMutex);
        m_repoId.clear();
    }
    if (wasReady) LOG_DEBUG("Live caption model unloaded");
}

void StreamingEngine::acceptAudio(const QByteArray &pcm, qint64 position)
{
    if (!m_ready.load() || !m_recognizer || !m_stream || pcm.isEmpty()) return;

    const auto *raw = reinterpret_cast<const int16_t *>(pcm.constData());
    const int count = static_cast<int>(pcm.size() / 2);
    // 音频接不上（新会话、中途没送进来）时时间戳会错位，换新流
    if ((m_streamBase < 0 || position != m_nextPosition) && !startStream(position)) return;
    m_nextPosition = position + count;

    std::vector<float> samples(count);
    for (int i = 0; i < count; ++i) samples[i] = raw[i] / 32768.0f;

    try {
        m_stream->AcceptWaveform(kSampleRate, samples.data(), count);
        bool decoded = false;
        while (m_recognizer->IsReady(m_stream.get())) {
            m_recognizer->Decode(m_stream.get());
            decoded = true;
        }
        if (!decoded) return;

        const auto result = m_recognizer->GetResult(m_stream.get());
        const QList<StreamWord> words = m_track.update(result.tokens, result.timestamps,
                                                       m_streamBase, m_decoded, m_nextPosition, kSampleRate);
        m_decoded = m_nextPosition;
        if (!words.isEmpty()) m_lastWordAt = m_decoded;
        publishChanges();
        emit progressed(words, m_decoded - kUndecided);
    } catch (const std::exception &e) {
        fail("decode", QString::fromLocal8Bit(e.what()));
        return;
    }

    // 只在安静时换流：新流在噪声里要几秒才重新出字
    if (m_decoded - m_streamBase >= kRestartAfter && m_decoded - m_lastWordAt >= kQuietBeforeRestart) m_streamBase = -1;
}

bool StreamingEngine::startStream(qint64 position)
{
    try {
        // 换新流而不是 Reset()，不带之前的解码状态
        m_stream = std::make_unique<sherpa_onnx::cxx::OnlineStream>(m_recognizer->CreateStream());
    } catch (const std::exception &e) {
        fail("stream creation", QString::fromLocal8Bit(e.what()));
        return false;
    }
    m_track.newStream();
    m_streamBase = m_nextPosition = m_decoded = m_lastWordAt = position;
    return true;
}

void StreamingEngine::fail(const char *what, const QString &detail)
{
    LOG_WARN(QString("Live caption %1 failed, disabled: %2").arg(QLatin1String(what), detail));
    m_ready = false;
    emit modelReady(loadedRepoId(), false);
}

void StreamingEngine::restart(quint64 epoch)
{
    m_track.reset(epoch);
    m_streamBase = -1;
}

void StreamingEngine::cut(quint64 epoch, qint64 position, qint64 audioBegin)
{
    m_track.cut(epoch, position, audioBegin);
    publishChanges();   // 切点之后已经解出来的字挪给新句
}

void StreamingEngine::setFinalText(quint64 epoch, const QString &text)
{
    m_track.setFinalText(epoch, text);
    publishChanges();
}

void StreamingEngine::publishChanges()
{
    for (const auto &[epoch, text] : m_track.takeChanges()) emit partialText(epoch, text);
}
