// @brief 引擎进程：替主程序跑 sherpa。它崩溃、被结束都不影响主程序，由主程序重新启动。
// 标准输入收任务，标准输出回结果，格式见 src/engine/EngineProtocol.h；一次只会收到一个任务。
#include <QCoreApplication>
#include <QMutex>
#include <QThread>

#include <cerrno>
#include <csignal>
#include <unistd.h>

#include "config/AppConfig.h"
#include "engine/EngineProtocol.h"
#include "sherpa/SherpaManager.h"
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
        const QByteArray frame = EngineProtocol::encodeHead(message);
        QMutexLocker lock(&m_mutex);
        const char* data = frame.constData();
        qsizetype left = frame.size();
        while (left > 0) {
            const ssize_t n = ::write(m_fd, data, size_t(left));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) leave();
            data += n;
            left -= n;
        }
    }

private:
    int m_fd;
    QMutex m_mutex;
};

Message make(Type type)
{
    Message m;
    m.type = type;
    return m;
}

}

int main(int argc, char* argv[])
{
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

    Message ready = make(Type::Ready);
    ready.version = EngineProtocol::kVersion;
    out.send(ready);

    // 读标准输入单独一个线程：主程序一退出这边马上就知道，哪怕正识别到一半
    QThread* reader = QThread::create([&app, handle]() {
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
