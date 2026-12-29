#include "FileTranscriptionPipeline.h"

#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QAudioFormat>
#include <QFile>
#include <QPointer>
#include <QDir>
#include <QUrl>
#include <QUuid>
#include <utility>

#include "services/TranscriptionService.h"
#include "audio/VadModelPath.h"
#include "installers/CudaPlatform.h"
#include "services/media/SeparationModelManager.h"
#include "services/media/YtDlpManager.h"
#include "services/interfaces/local_recognizer.h"
#include "utils/AppPaths.h"
#include "utils/Logger.h"
#include "translation/LanguageRouting.h"

namespace {
constexpr int kSampleRate = FileAudio::kSampleRate;
}

FileTranscriptionPipeline::FileTranscriptionPipeline(QNetworkAccessManager* networkManager,
                                                     TranscriptionService* transcription,
                                                     LocalRecognizer* sherpa,
                                                     FileAudio* audio,
                                                     QObject* parent)
    : QObject(parent)
    , m_transcription(transcription)
    , m_sherpa(sherpa)
    , m_audio(audio)
    , m_downloader(new YtDlpManager(networkManager, this))
    , m_separationModel(new SeparationModelManager(networkManager, this))
{
    m_audio->setParent(this);
    // 上次异常退出残留的人声文件已没有任务引用
    QDir(AppPaths::separatedDir()).removeRecursively();

    connect(m_downloader, &YtDlpManager::toolStatus, this, &FileTranscriptionPipeline::downloadToolStatus);
    connect(m_downloader, &YtDlpManager::taskTitle, this, &FileTranscriptionPipeline::downloadTitle);
    connect(m_downloader, &YtDlpManager::taskFinished, this,
            [this](quint64 id, bool ok, const QString& path, const QString& title, const QString& error) {
                emit downloadFinished(id, ok, path, title, error);
            });
    connect(m_downloader, &YtDlpManager::taskProgress, this, &FileTranscriptionPipeline::downloadProgress);

    connect(m_separationModel, &SeparationModelManager::progress, this, [this](int percent) {
        if (m_active && !m_cancelled) setState(State::DownloadingModel, percent, 100);
    });
    connect(m_separationModel, &SeparationModelManager::ready, this, [this]() {
        if (m_active && !m_cancelled) prepareAudio();
    });
    connect(m_separationModel, &SeparationModelManager::failed, this, [this](const QString& error) {
        if (m_active && !m_cancelled) finish(Outcome::Failed, error);
    });

    connect(m_audio, &FileAudio::progressed, this, &FileTranscriptionPipeline::onAudioProgress);
    connect(m_audio, &FileAudio::vocalsReady, this, [this]() { m_vocalsReady = true; });
    connect(m_audio, &FileAudio::finished, this, &FileTranscriptionPipeline::onAudioReady);
    connect(m_transcription, &TranscriptionService::fileSegmentFinished,
            this, &FileTranscriptionPipeline::onSegmentFinished);
}

FileTranscriptionPipeline::~FileTranscriptionPipeline()
{
    delete m_audio;   // 先停下来，它可能正往下面的目录里写文件
    QDir(AppPaths::separatedDir()).removeRecursively();
}

quint64 FileTranscriptionPipeline::enqueueDownload(const QString& url)
{
    return m_downloader->enqueue(url);
}

bool FileTranscriptionPipeline::isDownloadSupported()
{
    return YtDlpManager::isPlatformSupported();
}

void FileTranscriptionPipeline::cancelDownload(quint64 id)
{
    m_downloader->cancel(id);
}

void FileTranscriptionPipeline::cancelDownloads()
{
    m_downloader->cancelAll();
}

void FileTranscriptionPipeline::releaseDownload(quint64 id)
{
    m_downloader->release(id);
}

bool FileTranscriptionPipeline::start(const Job& job)
{
    if (m_active || job.row < 0 || job.path.isEmpty()) return false;

    m_job = job;
    // 文件转录不受自动识别语言模式影响，用手动选的语言和模型
    m_job.config.sherpa.autoLanguage.clear();
    m_active = true;
    m_cancelled = false;
    m_waitingSegment = false;
    m_pcm.clear();
    m_segments.clear();
    m_nextSegment = 0;
    m_cueCount = 0;
    m_skippedCount = 0;
    m_vocalsPath.clear();
    m_vocalsReady = false;

    if (job.separateVocals) {
        if (!canSeparate()) {
            m_active = false;
            return false;
        }
        setState(State::Separating, 0, 0);
        m_separationModel->ensure();
        return true;
    }
    setState(State::Decoding);
    if (m_audio->canDecode()) prepareAudio();
    else startQtDecode();
    return true;
}

bool FileTranscriptionPipeline::canSeparate() const
{
    return m_audio->canDecode();
}

// 解码、分离人声、切段一次做完，见 FileAudio
void FileTranscriptionPipeline::prepareAudio(const QByteArray& pcm)
{
    FileAudio::Job job;
    job.path = m_job.path;
    job.pcm = pcm;
    job.vadPath = vadModelPath(m_job.config);
    job.voiceThreshold = m_job.config.audio.voiceThreshold;
    if (m_job.separateVocals) {
        setState(State::Separating, 0, 0);
        QDir().mkpath(AppPaths::separatedDir());
        m_vocalsPath = QDir(AppPaths::separatedDir())
                           .absoluteFilePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".wav"));
        job.separate = true;
        job.vocalsPath = m_vocalsPath;
        job.modelPath = SeparationModelManager::modelPath();
        job.threads = m_job.config.sherpa.threads;
        // useGpu 已由 GpuRuntime 校正过：CUDA 环境没装好时不会为真
        job.useCuda = m_job.config.sherpa.useGpu && cudaPlatformSpec().detectable;
    }
    m_preparing = true;
    m_audio->start(job);
}

void FileTranscriptionPipeline::startQtDecode()
{
    if (m_decoder) {
        m_decoder->disconnect(this);
        m_decoder->stop();
        m_decoder->deleteLater();
    }
    m_decoder = new QAudioDecoder(this);
    connect(m_decoder, &QAudioDecoder::bufferReady,
            this, &FileTranscriptionPipeline::readQtDecodeBuffer);
    connect(m_decoder, &QAudioDecoder::finished,
            this, &FileTranscriptionPipeline::finishQtDecode);
    connect(m_decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), this,
            [this](QAudioDecoder::Error) {
                if (!m_active || m_cancelled) return;
                LOG_WARN(QString("Audio decode failed: error=%1").arg(int(m_decoder->error())));
                finish(Outcome::Failed, m_decoder->errorString());
            });

    QAudioFormat format;
    format.setSampleRate(kSampleRate);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    m_decoder->setAudioFormat(format);
    m_decoder->setSource(QUrl::fromLocalFile(m_job.path));
    m_decoder->start();
}

void FileTranscriptionPipeline::readQtDecodeBuffer()
{
    while (m_decoder && m_decoder->bufferAvailable()) {
        const QAudioBuffer buffer = m_decoder->read();
        if (!buffer.isValid()) break;
        m_pcm.append(buffer.constData<char>(), buffer.byteCount());
    }
}

void FileTranscriptionPipeline::finishQtDecode()
{
    if (!m_active) return;
    readQtDecodeBuffer();
    if (m_cancelled) {
        finish(Outcome::Cancelled);
    } else if (m_pcm.isEmpty()) {
        LOG_WARN(QString("Decoder finished with no data: error=%1 '%2' duration=%3ms source=%4")
                     .arg(int(m_decoder->error())).arg(m_decoder->errorString())
                     .arg(m_decoder->duration()).arg(m_decoder->source().toString()));
        finish(Outcome::Failed, tr("No audio data decoded"));
    } else {
        prepareAudio(std::exchange(m_pcm, {}));
    }
}

void FileTranscriptionPipeline::onAudioProgress(FileAudio::Stage stage, int done, int total)
{
    if (!m_active || m_cancelled) return;
    if (stage == FileAudio::Stage::Separating) setState(State::Separating, done, total);
    else if (stage == FileAudio::Stage::Segmenting && done == 0) setState(State::Segmenting);
}

void FileTranscriptionPipeline::onAudioReady(const QList<FileAudio::Segment>& segments, const QString& error)
{
    if (!m_preparing) return;
    m_preparing = false;
    if (!m_vocalsPath.isEmpty()) {
        // 分离成功就交给界面，哪怕后面的步骤失败；没写完的在这里清掉
        if (m_vocalsReady && !m_cancelled) emit vocalsReady(m_job.row, m_vocalsPath);
        else QFile::remove(m_vocalsPath);
    }
    if (m_cancelled) {
        finish(Outcome::Cancelled);
        return;
    }
    if (!error.isEmpty()) {
        finish(Outcome::Failed, error);
        return;
    }
    m_segments = segments;
    if (m_segments.isEmpty()) {
        finish(Outcome::NoSpeech);
        return;
    }

    if (m_job.config.backend == AsrBackendKind::Sherpa) {
        if (!m_sherpa) {
            LOG_WARN("File transcription failed: Sherpa not configured");
            finish(Outcome::Failed, QStringLiteral("Sherpa 转录服务未配置"));
            return;
        }
        m_sherpa->pauseIdleTimer();
        // 只看有没有加载不够：此刻装着的可能是自动识别语言模式的模型
        if (!m_job.keepModel || !m_sherpa->isModelLoaded()) m_sherpa->reloadModel(m_job.config);
    }
    setState(State::Transcribing, 0, m_segments.size());
    transcribeNext();
}

void FileTranscriptionPipeline::transcribeNext()
{
    if (m_cancelled) {
        finish(Outcome::Cancelled);
        return;
    }
    if (m_nextSegment >= m_segments.size()) {
        if (m_cueCount == 0) finish(Outcome::NoSpeech);
        else if (m_cueCount == m_skippedCount) finish(Outcome::Failed, LocalRecognizer::skippedError());
        else finish(Outcome::Done);
        return;
    }

    m_waitingSegment = true;
    m_transcription->transcribe(m_segments.at(m_nextSegment).pcm, kSampleRate, 1, 16);
}

void FileTranscriptionPipeline::onSegmentFinished(bool ok, const QString&,
                                                   const QString& finalText, const QString& error)
{
    if (!m_active || !m_waitingSegment) return;
    m_waitingSegment = false;
    if (m_cancelled) {
        finish(Outcome::Cancelled);
        return;
    }
    if (!ok && error == LocalRecognizer::skippedError()) {
        // 只有这一段识别不了：在文字里标出来，后面的照常
        LOG_WARN(QString("File segment %1 skipped: %2").arg(m_nextSegment).arg(m_job.path));
        ++m_skippedCount;
        addCue(tr("[Not recognized]"), false);
    } else if (!ok) {
        finish(Outcome::Failed, error);
        return;
    } else if (const QString text = finalText.trimmed(); !text.isEmpty()) {
        addCue(text, true);
    }

    ++m_nextSegment;
    setState(State::Transcribing, m_nextSegment, m_segments.size());
    transcribeNext();
}

void FileTranscriptionPipeline::addCue(const QString& text, bool translate)
{
    const FileAudio::Segment& segment = m_segments.at(m_nextSegment);
    const auto ms = [](qint64 samples) { return qRound64(double(samples) * 1000 / kSampleRate); };
    emit segmentReady(m_job.row, { ms(segment.begin), ms(segment.end), text }, text);
    if (translate) requestTranslation(m_cueCount, text);
    ++m_cueCount;
}

void FileTranscriptionPipeline::requestTranslation(int cue, const QString& text)
{
    if (!m_transcription->fileTranslationActive()) return;

    const quint64 runToken = m_job.runToken;
    const QString language = languageCodeForStored(m_transcription->fileTranslationTarget());
    QPointer<FileTranscriptionPipeline> self(this);
    m_transcription->translateForFile(text, [self, runToken, cue, language](
                                                bool ok, const QString& translated, const QString& error) {
        if (!self) return;
        if (ok) {
            emit self->translationReady(runToken, cue, language, translated.trimmed());
        } else {
            emit self->translationFailed(runToken, error);
        }
    });
}

void FileTranscriptionPipeline::cancel()
{
    if (!m_active || m_cancelled) return;
    m_cancelled = true;

    if (m_separationModel->isDownloading()) {
        m_separationModel->cancel();
        finish(Outcome::Cancelled);
    } else if (m_decoder && m_decoder->isDecoding()) {
        m_decoder->stop();
        finish(Outcome::Cancelled);
    } else if (m_preparing) {
        m_audio->cancel();   // 停下来后在 onAudioReady 里收尾
    } else if (!m_waitingSegment) {
        finish(Outcome::Cancelled);
    }
}

void FileTranscriptionPipeline::finish(Outcome outcome, const QString& error)
{
    if (!m_active) return;
    State finalState = State::Cancelled;
    switch (outcome) {
    case Outcome::Done: finalState = State::Completed; break;
    case Outcome::Failed: finalState = State::Failed; break;
    case Outcome::NoSpeech: finalState = State::NoSpeech; break;
    case Outcome::Cancelled: break;
    }
    setState(finalState, m_nextSegment, m_segments.size());
    m_active = false;
    if (m_decoder && m_decoder->isDecoding()) m_decoder->stop();
    m_waitingSegment = false;
    m_pcm.clear();
    m_segments.clear();
    emit fileFinished(m_job.row, outcome, error);
}

void FileTranscriptionPipeline::setState(State state, int done, int total)
{
    emit stateChanged(m_job.row, state, done, total);
}
