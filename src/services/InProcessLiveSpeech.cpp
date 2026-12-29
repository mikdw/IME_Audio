#include "InProcessLiveSpeech.h"
#include "utils/Background.h"

#include <QCoreApplication>
#include <QThread>

#include "audio/SpeechSegmenter.h"
#include "services/eou/EouClassifier.h"
#include "sherpa/StreamingEngine.h"

InProcessLiveSpeech::InProcessLiveSpeech(const AppConfig& config, QObject* parent) : LiveSpeech(parent)
{
    m_segmenterThread = Background::createEventThread("segmenter", this);
    m_segmenter = new SpeechSegmenter(config, config.audio.sampleRate);
    m_segmenter->moveToThread(m_segmenterThread);
    connect(m_segmenterThread, &QThread::finished, m_segmenter, &QObject::deleteLater);
    connect(m_segmenter, &SpeechSegmenter::speechStarted, this, &LiveSpeech::speechStarted);
    connect(m_segmenter, &SpeechSegmenter::speechEnded, this, &LiveSpeech::speechEnded);
    connect(m_segmenter, &SpeechSegmenter::sentenceEnd, this, [this](qint64 end) { m_pendingEnd = end; });
    connect(m_segmenter, &SpeechSegmenter::sentenceReady, this,
            [this](const QByteArray& pcm, int) { emit sentenceReady(pcm, m_pendingEnd); });
    connect(m_segmenter, &SpeechSegmenter::errorOccurred, this, &LiveSpeech::errorOccurred);

    m_streaming = new StreamingEngine();
    // 进度直接送到断句线程，不经界面线程
    connect(m_streaming, &StreamingEngine::progressed, m_segmenter, &SpeechSegmenter::onStreamProgress);
    connect(m_streaming, &StreamingEngine::partialText, this, &LiveSpeech::partialText);
    connect(m_streaming, &StreamingEngine::modelReady, this, [this](const QString& repoId, bool ok) {
        m_captionsReady = ok;
        emit captionsReady(repoId, ok);
    });
    m_segmenterThread->start();
}

InProcessLiveSpeech::~InProcessLiveSpeech()
{
    m_scorerPool.waitForDone();
    delete m_streaming;
    m_segmenterThread->quit();
    m_segmenterThread->wait();
}

void InProcessLiveSpeech::reloadDetector(int silenceMs)
{
    updateSettings({}, silenceMs);
}

void InProcessLiveSpeech::updateSettings(std::function<void()> change, int silenceMs)
{
    m_segmenter->setSilenceMs(silenceMs);
    QMetaObject::invokeMethod(m_segmenter, [this, change = std::move(change)]() {
        if (change) change();
        emit detectorReloaded(m_segmenter->reloadDetector());
    }, Qt::QueuedConnection);
}

bool InProcessLiveSpeech::ensureDetector(int silenceMs)
{
    if (m_segmenter->isReady()) return true;
    m_segmenter->setSilenceMs(silenceMs);
    QMetaObject::invokeMethod(m_segmenter, [this]() { m_segmenter->reloadDetector(); }, Qt::BlockingQueuedConnection);
    return m_segmenter->isReady();
}

void InProcessLiveSpeech::acceptAudio(const QByteArray& pcm, qint64 position, bool segment)
{
    const qint64 end = position + pcm.size() / 2;
    if (m_captionsReady || m_queueWhileLoading) {
        QMetaObject::invokeMethod(m_streaming, [this, pcm, position, end]() {
            m_streaming->acceptAudio(pcm, position);
            emit captioned(end);
        }, Qt::QueuedConnection);
    }
    if (!segment) return;
    QMetaObject::invokeMethod(m_segmenter, [this, pcm, position, end]() {
        m_segmenter->processChunk(pcm, position);
        emit segmented(end);
    }, Qt::QueuedConnection);
}

QList<LiveSpeech::Sentence> InProcessLiveSpeech::finishSession()
{
    QList<Sentence> out;
    QMetaObject::invokeMethod(m_segmenter, [this, &out]() {
        QList<qint64> ends;
        const QList<QByteArray> pieces = m_segmenter->finishSession(&ends);
        for (int i = 0; i < pieces.size(); ++i) out.append({ pieces[i], ends.value(i) });
    }, Qt::BlockingQueuedConnection);
    // 断句器之前已经发出、还排在本线程队列里的句子先送出，否则句子顺序会颠倒
    QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    return out;
}

bool InProcessLiveSpeech::hearsSpeech(const QByteArray& pcm)
{
    bool heard = false;
    QMetaObject::invokeMethod(m_segmenter, [this, &pcm, &heard]() { heard = m_segmenter->hearsSpeech(pcm); },
                              Qt::BlockingQueuedConnection);
    return heard;
}

void InProcessLiveSpeech::loadCaptions(const QString& repoId, int numThreads)
{
    QMetaObject::invokeMethod(m_streaming, [this, repoId, numThreads]() { m_streaming->loadModel(repoId, numThreads); },
                              Qt::QueuedConnection);
}

void InProcessLiveSpeech::unloadCaptions(bool wait)
{
    m_captionsReady = false;
    QMetaObject::invokeMethod(m_streaming, &StreamingEngine::unloadModel,
                              wait ? Qt::BlockingQueuedConnection : Qt::QueuedConnection);
}

QString InProcessLiveSpeech::captionRepoId() const
{
    return m_streaming->loadedRepoId();
}

void InProcessLiveSpeech::restartCaptions(quint64 epoch)
{
    QMetaObject::invokeMethod(m_streaming, [this, epoch]() { m_streaming->restart(epoch); }, Qt::QueuedConnection);
}

void InProcessLiveSpeech::cutCaptions(quint64 epoch, qint64 position, qint64 audioBegin)
{
    QMetaObject::invokeMethod(m_streaming, [this, epoch, position, audioBegin]() { m_streaming->cut(epoch, position, audioBegin); },
                              Qt::QueuedConnection);
}

void InProcessLiveSpeech::setFinalText(quint64 epoch, const QString& text)
{
    QMetaObject::invokeMethod(m_streaming, [this, epoch, text]() { m_streaming->setFinalText(epoch, text); },
                              Qt::QueuedConnection);
}

void InProcessLiveSpeech::loadScorer(const QString& modelDir)
{
    if (m_scorer || m_scorerLoading) return;
    m_scorerLoading = true;
    Background::post("load scorer", m_scorerPool, [this, modelDir]() {
        auto scorer = std::make_shared<EouClassifier>();
        if (!scorer->load(modelDir)) scorer.reset();
        QMetaObject::invokeMethod(this, [this, scorer]() {
            m_scorerLoading = false;
            m_scorer = scorer;
            emit scorerLoaded(scorer != nullptr);
        }, Qt::QueuedConnection);
    }, [this]() {
        QMetaObject::invokeMethod(this, [this]() {
            m_scorerLoading = false;
            emit scorerLoaded(false);
        }, Qt::QueuedConnection);
    });
}

float InProcessLiveSpeech::completeProbability(const QString& text)
{
    return m_scorer ? m_scorer->completeProbability(text) : -1.f;
}
