// @brief 引擎进程：替主程序跑 sherpa。它崩溃、被结束都不影响主程序，由主程序重新启动。
// 标准输入收任务，标准输出回结果，格式见 src/engine/EngineProtocol.h。
// 不带参数时做正式识别，一次只会收到一个任务；带 --live 时边录边断句、识别实时字幕；
// 带 --file 时替文件转录解码、分离人声、切段；带 --reopen 时不碰引擎，只在主程序崩溃后把它重新打开。
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QDateTime>
#include <QMutex>
#include <QProcess>
#include <QThread>

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <functional>
#include <unistd.h>

#include "audio/FileAudioWork.h"
#include "config/AppConfig.h"
#include "engine/EngineProtocol.h"
#include "services/InProcessLiveSpeech.h"
#include "sherpa/SherpaManager.h"
#include "utils/AppPaths.h"
#include "utils/Background.h"
#include "utils/CrashHistory.h"
#include "utils/Logger.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

namespace {

// 主程序没了，或者在等着结束这个进程：直接走，不逐个销毁对象，识别到一半也不用等
[[noreturn]] void leave() { ::_exit(0); }

bool readExactly(int fd, char* data, size_t size)
{
    while (size > 0) {
        const ssize_t n = ::read(fd, data, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        size -= size_t(n);
    }
    return true;
}

class Output {
public:
    explicit Output(int fd) : m_fd(fd) {}

    // 任何线程都可以调用。写完才返回：紧接着就崩的话，主程序也已经收到了
    void send(const Message& message)
    {
        const QByteArray head = EngineProtocol::encodeHead(message);
        QMutexLocker lock(&m_mutex);
        write(head);
        write(message.audio);
    }

private:
    void write(const QByteArray& bytes)
    {
        const char* data = bytes.constData();
        qsizetype left = bytes.size();
        while (left > 0) {
            const ssize_t n = ::write(m_fd, data, size_t(left));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) leave();
            data += n;
            left -= n;
        }
    }

    int m_fd;
    QMutex m_mutex;
};

Message make(Type type)
{
    Message m;
    m.type = type;
    return m;
}

// 读标准输入单独一个线程：主程序一退出这边马上就知道，哪怕正识别到一半
[[noreturn]] void serve(QCoreApplication& app, Output& out, const std::function<void(const Message&)>& handle)
{
    out.send(make(Type::Ready));
    QThread* reader = Background::createThread("reader", [&app, handle]() {
        char header[EngineProtocol::kHeaderBytes];
        while (readExactly(STDIN_FILENO, header, sizeof header)) {
            quint32 bodySize = 0, audioSize = 0;
            if (!EngineProtocol::parseLengths(header, &bodySize, &audioSize)) break;
            QByteArray body(qsizetype(bodySize), Qt::Uninitialized);
            Message m;
            if (!readExactly(STDIN_FILENO, body.data(), bodySize) || !EngineProtocol::decodeBody(body, &m)) break;
            m.audio = QByteArray(qsizetype(audioSize), Qt::Uninitialized);
            if (audioSize > 0 && !readExactly(STDIN_FILENO, m.audio.data(), audioSize)) break;
            QMetaObject::invokeMethod(&app, [handle, m = std::move(m)]() { handle(m); }, Qt::QueuedConnection);
        }
        leave();
    });
    reader->start();
    app.exec();
    leave();
}

// 边录边识别：断句和实时字幕
[[noreturn]] void runLive(QCoreApplication& app, Output& out)
{
    AppConfig config;
    InProcessLiveSpeech live(config);
    live.setQueueWhileLoading(true);

    // 接收者都是 live：结果和“处理到哪里”按产生的先后回到主线程，主程序据此判断哪些录音不用再留
    QObject::connect(&live, &InProcessLiveSpeech::detectorReloaded, &live, [&out](bool ok) {
        Message m = make(Type::DetectorDone);
        m.ok = ok;
        out.send(m);
    });
    const auto speaking = [&out](bool on) {
        Message m = make(Type::Speaking);
        m.ok = on;
        out.send(m);
    };
    QObject::connect(&live, &LiveSpeech::speechStarted, &live, [speaking]() { speaking(true); });
    QObject::connect(&live, &LiveSpeech::speechEnded, &live, [speaking]() { speaking(false); });
    const auto sentence = [&out](quint64 id, const QByteArray& pcm, qint64 end) {
        Message m = make(Type::Sentence);
        m.id = id;
        m.position = end;
        m.audio = pcm;
        out.send(m);
    };
    QObject::connect(&live, &LiveSpeech::sentenceReady, &live,
                     [sentence](const QByteArray& pcm, qint64 end) { sentence(0, pcm, end); });
    const auto progress = [&out](Type type, qint64 end) {
        Message m = make(type);
        m.position = end;
        out.send(m);
    };
    QObject::connect(&live, &InProcessLiveSpeech::segmented, &live, [progress](qint64 end) { progress(Type::Segmented, end); });
    QObject::connect(&live, &InProcessLiveSpeech::captioned, &live, [progress](qint64 end) { progress(Type::Captioned, end); });
    QObject::connect(&live, &LiveSpeech::partialText, &live, [&out](quint64 epoch, const QString& text) {
        Message m = make(Type::Partial);
        m.epoch = epoch;
        m.text = text;
        out.send(m);
    });
    QObject::connect(&live, &LiveSpeech::captionsReady, &live, [&out](const QString& repoId, bool ok) {
        Message m = make(Type::CaptionDone);
        m.repoId = repoId;
        m.ok = ok;
        out.send(m);
    });

    QObject::connect(&live, &InProcessLiveSpeech::scorerLoaded, &live, [&out](bool ok) {
        Message m = make(Type::ScorerDone);
        m.ok = ok;
        out.send(m);
    });

    serve(app, out, [&](const Message& m) {
        switch (m.type) {
        case Type::ScorerLoad: live.loadScorer(m.modelPath); break;
        case Type::Score: {
            Message scored = make(Type::Scored);
            scored.id = m.id;
            scored.score = live.completeProbability(m.text);
            out.send(scored);
            break;
        }
        case Type::Detector:
            live.updateSettings([&config, m]() {
                config.sherpa.vadPath = m.vadPath;
                config.audio.voiceThreshold = m.voiceThreshold;
                config.audio.minRecordMs = m.minRecordMs;
                config.audio.maxSegmentMs = m.maxSegmentMs;
            }, m.silenceMs);
            break;
        case Type::Audio:
            live.acceptAudio(m.audio, m.position, m.segment);
            break;
        case Type::Finish: {
            const QList<LiveSpeech::Sentence> rest = live.finishSession();
            for (const LiveSpeech::Sentence& s : rest) sentence(m.id, s.pcm, s.end);
            Message done = make(Type::FinishDone);
            done.id = m.id;
            out.send(done);
            break;
        }
        case Type::HearsSpeech: {
            Message heard = make(Type::Heard);
            heard.id = m.id;
            heard.ok = live.hearsSpeech(m.audio);
            out.send(heard);
            break;
        }
        case Type::CaptionLoad: live.loadCaptions(m.repoId, m.threads); break;
        case Type::CaptionUnload: live.unloadCaptions(false); break;
        case Type::CaptionRestart: live.restartCaptions(m.epoch); break;
        case Type::CaptionCut: live.cutCaptions(m.epoch, m.position, m.begin); break;
        case Type::CaptionFinal: live.setFinalText(m.epoch, m.text); break;
        default: break;
        }
    });
}

[[noreturn]] void runFile(QCoreApplication& app, Output& out)
{
    serve(app, out, [&out](const Message& m) {
        if (m.type != Type::FileJob) return;
        FileAudio::Job job;
        job.path = m.path;
        job.pcm = m.audio;
        job.separate = m.separate;
        job.modelPath = m.modelPath;
        job.vocalsPath = m.vocalsPath;
        job.threads = m.threads;
        job.useCuda = m.useGpu;
        job.vadPath = m.vadPath;
        job.voiceThreshold = m.voiceThreshold;

        FileAudioWork::Events events;
        events.progress = [&out](FileAudio::Stage stage, int done, int total) {
            Message p = make(Type::FileProgress);
            p.stage = int(stage);
            p.done = done;
            p.total = total;
            out.send(p);
        };
        events.vocalsWritten = [&out]() { out.send(make(Type::FileVocals)); };
        events.segment = [&out](const FileAudio::Segment& segment) {
            Message s = make(Type::FileSegment);
            s.begin = segment.begin;
            s.position = segment.end;
            s.audio = segment.pcm;
            out.send(s);
        };
        const std::atomic_bool cancel{ false };   // 取消时主程序直接结束这个进程
        Message done = make(Type::FileDone);
        done.error = FileAudioWork::run(job, cancel, events);
        out.send(done);
    });
}

[[noreturn]] void runRecognizer(QCoreApplication& app, Output& out)
{
    SherpaManager manager;
    manager.pauseIdleTimer();   // 空闲多久该释放由主程序决定，到时候直接结束这个进程

    quint64 current = 0;        // 正在做的任务；只在主线程读写
    int serialBefore = 0;

    // 加载途中的消息从工作线程直接发：崩溃前要先送到
    QObject::connect(&manager, &SherpaManager::loadStageStarted, &manager, [&out](const QString& repoId) {
        Message m = make(Type::Stage);
        m.repoId = repoId;
        out.send(m);
    }, Qt::DirectConnection);
    QObject::connect(&manager, &SherpaManager::punctLoadChecked, &manager, [&out](bool ok) {
        Message m = make(Type::PunctChecked);
        m.ok = ok;
        out.send(m);
    }, Qt::DirectConnection);
    QObject::connect(&manager, &SherpaManager::recognizerLoadFailed, &manager,
                     [&out](const AppConfig&, const QString& repoId, bool cudaFailed) {
        Message m = make(Type::LoadProblem);
        m.repoId = repoId;
        m.cudaFailed = cudaFailed;
        out.send(m);
    }, Qt::DirectConnection);
    QObject::connect(&manager, &SherpaManager::loadProviderResolved, &manager, [&out](const GpuLoadResult& result) {
        Message m = make(Type::Provider);
        m.provider = result;
        out.send(m);
    }, Qt::DirectConnection);
    QObject::connect(&manager, &SherpaManager::progressed, &manager, [&out]() { out.send(make(Type::Progress)); },
                     Qt::DirectConnection);

    // 结果回到主线程再发：要用到任务编号
    QObject::connect(&manager, &SherpaManager::modelLoadFinished, &app, [&](bool ok) {
        Message m = make(Type::LoadDone);
        m.id = current;
        m.ok = ok;
        m.changed = manager.loadSerial() != serialBefore;
        m.repoIds = manager.loadedRepoIds();
        m.streamHotwords = manager.supportsUtteranceHotwords();
        out.send(m);
    }, Qt::QueuedConnection);
    QObject::connect(&manager, &SherpaManager::utteranceTranscribed, &app,
                     [&](bool ok, const QString& text, const QString& error, const QString& language) {
        Message m = make(Type::Result);
        m.id = current;
        m.ok = ok;
        m.text = text;
        m.error = error;
        m.language = language;
        out.send(m);
    }, Qt::QueuedConnection);

    const auto handle = [&](const Message& m) {
        switch (m.type) {
        case Type::Load:
            current = m.id;
            serialBefore = manager.loadSerial();
            manager.setPunctuationEnabled(m.usePunctuation);
            manager.loadModelAsync(EngineProtocol::configOf(m), m.isReload);
            break;
        case Type::Transcribe:
            current = m.id;
            manager.setVoiceThreshold(m.voiceThreshold);
            manager.transcribeAsync(m.audio, m.sampleRate, m.utteranceHotwords);
            break;
        case Type::Ping:
            out.send(make(Type::Pong));
            break;
        default:
            break;
        }
    };

    serve(app, out, handle);
}

// 主程序崩溃的那一刻起的这个进程，见 src/platform/mac/AppLifecycle_mac.mm。
// 参数：--reopen <主程序进程号> <.app 路径> <数据目录> <当时在录什么>
int reopen(int& argc, char* argv[])
{
    const CrashHistory::Crash crash{ QDateTime::currentDateTime(), std::atoi(argv[5]) };
    const pid_t crashed = pid_t(std::atoi(argv[2]));
    if (crashed <= 1) return 1;
    QCoreApplication app(argc, argv);
    const QString dataDir = QFile::decodeName(argv[4]);
    Logger::instance().setLogPath(QDir(dataDir).absoluteFilePath(QStringLiteral("voice_ime.log")));

    // 系统写完崩溃报告它才真正结束，单实例锁那时才放开。没有结束就不算崩溃，不留记录
    for (int i = 0; i < 600 && ::kill(crashed, 0) == 0; ++i) QThread::msleep(100);
    if (::kill(crashed, 0) == 0) {
        LOG_WARN("The crashed process is still there, giving up reopening");
        return 1;
    }
    CrashHistory history(dataDir);
    const bool allowed = history.add(crash);
    // 在这里存，不留给重开后的主程序：它可能一启动就又崩。标准错误里有异常的原文
    history.saveLog(crash, QDir(dataDir).absoluteFilePath(QStringLiteral("voice_ime.log")));
    history.saveLog(crash, QDir(dataDir).absoluteFilePath(QStringLiteral("voice_ime.stderr.log")));
    const auto saveReport = [&]() {
        return history.saveReport(crash, QDir::homePath() + QStringLiteral("/Library/Logs/DiagnosticReports"),
                                  QFileInfo(QFile::decodeName(argv[3])).completeBaseName());
    };
    bool reported = saveReport();
    LOG_ERROR(QString("ImeAudio (pid %1) crashed, %2").arg(crashed)
                  .arg(allowed ? "reopening it" : "not reopening: it crashed too often"));
    const auto waitForReport = [&]() {
        for (int i = 0; i < 30 && !reported; ++i) {
            QThread::sleep(2);
            reported = saveReport();
        }
        if (!reported) LOG_WARN("No system crash report found for this crash");
    };
    if (!allowed) {
        waitForReport();
        return 0;
    }

    // 用 open 而不是直接运行：权限（麦克风、辅助功能）要算在软件自己头上。-g 不抢焦点，用户可能正在别处打字
    QStringList args{ QStringLiteral("-g"), QStringLiteral("-n") };
    const QString dataDirOverride = qEnvironmentVariable(AppPaths::kDataDirEnv);
    if (!dataDirOverride.isEmpty())
        args << QStringLiteral("--env") << QStringLiteral("%1=%2").arg(QLatin1String(AppPaths::kDataDirEnv), dataDirOverride);
    args << QFile::decodeName(argv[3]);
    const int code = QProcess::execute(QStringLiteral("/usr/bin/open"), args);
    if (code != 0) LOG_ERROR(QString("Cannot reopen ImeAudio, open returned %1").arg(code));
    waitForReport();
    return code;
}

}

int main(int argc, char* argv[])
{
    if (argc == 6 && qstrcmp(argv[1], "--reopen") == 0) return reopen(argc, argv);

    std::signal(SIGPIPE, SIG_IGN);
    // 标准输出只能走协议：第三方库往里打印一行就会让主程序读不懂，所以换成标准错误
    const int outFd = ::dup(STDOUT_FILENO);
    ::dup2(STDERR_FILENO, STDOUT_FILENO);

    QCoreApplication app(argc, argv);
    Output out(outFd);
    Logger::instance().setSink([&out](const QString& level, const QString& text) {
        Message m = make(Type::Log);
        m.level = level;
        m.text = text;
        out.send(m);
    });

    // 引擎里出了意外就直接结束：主程序马上知道并重启它，比留着一个不干活的线程好
    Background::setFailureHandler([](const QString&) { ::_exit(3); });

    if (app.arguments().contains(QStringLiteral("--live"))) runLive(app, out);
    if (app.arguments().contains(QStringLiteral("--file"))) runFile(app, out);
    runRecognizer(app, out);
}
