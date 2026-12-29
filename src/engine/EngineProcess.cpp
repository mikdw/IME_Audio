#include "EngineProcess.h"

#include <QProcess>
#include <QProcessEnvironment>

#include "utils/AppPaths.h"
#include "utils/Logger.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

EngineProcess::EngineProcess(QString program, QStringList arguments, QObject* parent)
    : QObject(parent), m_program(std::move(program)), m_arguments(std::move(arguments))
{
}

EngineProcess::~EngineProcess()
{
    // 刚换下来、还没收尾的旧进程也在里面
    for (QProcess* process : findChildren<QProcess*>()) {
        process->disconnect(this);
        process->kill();
        process->waitForFinished(1000);
    }
}

qint64 EngineProcess::pid() const
{
    return m_process ? m_process->processId() : 0;
}

void EngineProcess::start()
{
    auto* process = new QProcess(this);
    m_process = process;
    m_reader = {};
    process->setProgram(m_program);
    process->setArguments(m_arguments);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(AppPaths::kDataDirEnv, AppPaths::dataDir());
#ifdef Q_OS_MACOS
    // 加载模型时读文件、整理权重用过的内存，系统分配器释放后默认留着备用：SenseVoice 要多占约 220 MB，
    // 而且一直不还。省内存模式马上还给系统，识别速度没有差别。只能在进程启动前经环境变量打开
    env.insert(QStringLiteral("MallocSpaceEfficient"), QStringLiteral("1"));
#endif
    process->setProcessEnvironment(env);
    // sherpa 的报错只走 stderr，和以前一样落进 voice_ime.stderr.log
    process->setProcessChannelMode(QProcess::ForwardedErrorChannel);

    connect(process, &QProcess::readyReadStandardOutput, this, &EngineProcess::drain);
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_process != process) return;
        m_process = nullptr;
        process->deleteLater();
        emit unusable(process->errorString());
    });
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        if (m_process != process) return;
        drain();   // 崩溃前发出的最后几条还有用，例如正在加载哪个模型
        if (m_process != process) return;
        m_process = nullptr;
        process->deleteLater();
        emit gone(status == QProcess::CrashExit ? QString("signal %1").arg(code) : QString("exit code %1").arg(code));
    });
    process->start();
}

void EngineProcess::drain()
{
    QProcess* process = m_process;
    if (!process) return;
    m_reader.append(process->readAllStandardOutput());
    // 处理消息时可能结束这个进程、换上新的，那之后剩下的都不算数
    while (m_process == process) {
        const std::optional<Message> message = m_reader.next();
        if (!message) break;
        if (message->version != EngineProtocol::kVersion) {
            kill();
            emit unusable(QString("protocol version %1, expected %2").arg(message->version).arg(EngineProtocol::kVersion));
            return;
        }
        if (message->type == Type::Log) Logger::instance().log(message->level, message->text);
        else emit received(*message);
    }
    if (m_process == process && m_reader.broken()) {
        kill();
        emit gone(QStringLiteral("unreadable output"));
    }
}

void EngineProcess::wait(int ms)
{
    const QPointer<QProcess> process = m_process;
    if (!process) return;
    // 在处理消息的途中再等时，QProcess 不会重复发 readyRead，所以自己取一次
    if (process->waitForReadyRead(ms)) drain();
}

void EngineProcess::send(const Message& message)
{
    if (!m_process) return;
    m_process->write(EngineProtocol::encodeHead(message));
    if (!message.audio.isEmpty()) m_process->write(message.audio);
}

void EngineProcess::kill()
{
    QProcess* process = m_process;
    m_process = nullptr;
    m_reader = {};
    if (!process) return;
    process->disconnect(this);
    // 等它真的结束再删对象：运行中直接删，QProcess 会阻塞等待
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    process->kill();
    if (process->state() == QProcess::NotRunning) process->deleteLater();
}
