#include "InProcessFileAudio.h"
#include "utils/Background.h"


#include "audio/AudioFileDecoder.h"
#include "audio/FileAudioWork.h"

InProcessFileAudio::InProcessFileAudio(QObject* parent) : FileAudio(parent)
{
    connect(&m_watcher, &QFutureWatcher<Result>::finished, this, [this]() {
        const Result result = m_watcher.result();
        emit finished(result.segments, result.error);
    });
}

InProcessFileAudio::~InProcessFileAudio()
{
    if (m_cancel) *m_cancel = true;
    m_watcher.waitForFinished();   // 后台任务会往本对象发进度
}

bool InProcessFileAudio::canDecode() const
{
    return AudioFileDecoder::isAvailable();
}

void InProcessFileAudio::start(const Job& job)
{
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const auto cancel = m_cancel;
    m_watcher.setFuture(Background::run("file audio", QThreadPool::globalInstance(), [this, job, cancel]() {
        Result result;
        FileAudioWork::Events events;
        // 从后台线程发信号，接收方在界面线程，会自动排队
        events.progress = [this](Stage stage, int done, int total) { emit progressed(stage, done, total); };
        events.vocalsWritten = [this, &job]() { emit vocalsReady(job.vocalsPath); };
        events.segment = [&result](const Segment& segment) { result.segments.append(segment); };
        result.error = FileAudioWork::run(job, *cancel, events);
        return result;
    }, []() {
        Result result;
        result.error = QStringLiteral("处理文件时程序内部出错");
        return result;
    }));
}

void InProcessFileAudio::cancel()
{
    if (m_cancel) *m_cancel = true;
}
