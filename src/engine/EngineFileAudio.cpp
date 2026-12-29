#include "EngineFileAudio.h"

#include <QTimer>
#include <utility>

#include "EngineProcess.h"
#include "utils/Logger.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

EngineFileAudio::EngineFileAudio(QString enginePath, bool canDecode, QObject* parent)
    : FileAudio(parent), m_canDecode(canDecode)
{
    m_engine = new EngineProcess(std::move(enginePath), { QStringLiteral("--file") }, this);
    connect(m_engine, &EngineProcess::received, this, &EngineFileAudio::onMessage);
    connect(m_engine, &EngineProcess::gone, this, &EngineFileAudio::onEngineGone);
    connect(m_engine, &EngineProcess::unusable, this, &EngineFileAudio::onEngineUnusable);

    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(1000);
    connect(m_watchdog, &QTimer::timeout, this, [this]() { tick(); });
}

EngineFileAudio::~EngineFileAudio() = default;

qint64 EngineFileAudio::enginePid() const { return m_engine->pid(); }
void EngineFileAudio::startEngine() { m_engine->start(); }
void EngineFileAudio::send(const Message& message) { m_engine->send(message); }
void EngineFileAudio::killEngine() { m_engine->kill(); }

void EngineFileAudio::start(const Job& job)
{
    m_job = job;
    m_losses = 0;
    launch();
}

void EngineFileAudio::launch()
{
    m_running = true;
    m_segments.clear();
    m_stage = Stage::Decoding;
    m_started = false;
    m_opening = false;
    m_stallSec = 0;
    m_watchdog->start();
    startEngine();
    if (!m_running) return;   // 没启动起来，已经收过尾了

    Message m;
    m.type = Type::FileJob;
    m.path = m_job.path;
    m.audio = m_job.pcm;
    m.separate = m_job.separate;
    m.modelPath = m_job.modelPath;
    m.vocalsPath = m_job.vocalsPath;
    m.threads = m_job.threads;
    m.useGpu = m_job.useCuda;
    m.vadPath = m_job.vadPath;
    m.voiceThreshold = m_job.voiceThreshold;
    send(m);
}

void EngineFileAudio::cancel()
{
    if (!m_running) return;
    // 马上停，回应排队发：调用方可能正处理到一半
    m_running = false;
    m_watchdog->stop();
    killEngine();
    m_segments.clear();
    m_job = {};
    QMetaObject::invokeMethod(this, [this]() { emit finished({}, QStringLiteral("已取消")); }, Qt::QueuedConnection);
}

void EngineFileAudio::finish(const QString& error)
{
    m_running = false;
    m_watchdog->stop();
    killEngine();
    m_job = {};
    const QList<Segment> segments = std::exchange(m_segments, {});
    emit finished(error.isEmpty() ? segments : QList<Segment>(), error);
}

void EngineFileAudio::onMessage(const Message& m)
{
    if (!m_running) return;
    m_stallSec = 0;
    m_started = true;
    switch (m.type) {
    case Type::FileProgress:
        m_stage = static_cast<Stage>(m.stage);
        m_opening = m_stage == Stage::Decoding && m.done == 0;
        emit progressed(m_stage, m.done, m.total);
        return;
    case Type::FileVocals: {
        // 之后再出事，从人声文件接着做，不用重新分离
        m_job.separate = false;
        m_job.path = m_job.vocalsPath;
        emit vocalsReady(m_job.vocalsPath);
        return;
    }
    case Type::FileSegment:
        m_segments.append({ m.audio, m.begin, m.position });
        return;
    case Type::FileDone:
        finish(m.error);
        return;
    default:
        return;
    }
}

void EngineFileAudio::onEngineGone(const QString& reason)
{
    if (!m_running) return;
    LOG_ERROR(QString("File engine stopped (%1) in stage %2: %3").arg(reason).arg(int(m_stage)).arg(m_job.path));
    if (++m_losses < kMaxLosses) launch();
    else if (!m_started) onEngineUnusable(reason);   // 还没开始干活就没了：怪不到文件头上
    else finish(lossError());
}

QString EngineFileAudio::lossError() const
{
    switch (m_stage) {
    case Stage::Decoding: return QStringLiteral("解码两次出错，文件可能已损坏");
    case Stage::Separating: return QStringLiteral("分离人声两次出错，人声分离模型可能已损坏，可以取消勾选后再试");
    case Stage::Segmenting: break;
    }
    return QStringLiteral("切分语音两次出错，VAD 模型可能已损坏，请重新安装软件");
}

void EngineFileAudio::onEngineUnusable(const QString& reason)
{
    if (!m_running) return;
    LOG_ERROR(QString("File engine cannot be used: %1 (%2)").arg(reason, m_engine->program()));
    finish(QStringLiteral("引擎程序打不开，请重启软件；仍然不行请重新安装"));
}

// 按秒表的跳数算，电脑睡眠的时间不计入
void EngineFileAudio::tick()
{
    if (!m_running || ++m_stallSec < (!m_started ? kStartLimitSec : m_opening ? kOpenLimitSec : kStallLimitSec)) return;
    if (m_opening) {
        // 再试也是等，直接说明白
        LOG_ERROR(QString("File engine could not open the file in time: %1").arg(m_job.path));
        finish(QStringLiteral("读取文件超时，请确认它已经下载到本机、所在的磁盘能正常读取"));
        return;
    }
    killEngine();
    onEngineGone(QStringLiteral("no progress"));
}
