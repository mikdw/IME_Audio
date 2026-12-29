#include "Background.h"

#include <QDeadlineTimer>
#include <QMutex>
#include <QSet>

#include <atomic>

#include "Logger.h"

namespace {
QMutex s_mutex;
Background::FailureHandler s_handler;
QSet<QThread*> s_threads;
std::atomic<void (*)()> s_threadSetup{ nullptr };
}

namespace Background {

void setFailureHandler(FailureHandler handler)
{
    QMutexLocker lock(&s_mutex);
    s_handler = std::move(handler);
}

void setThreadSetup(void (*setup)())
{
    s_threadSetup = setup;
}

void setUpThread()
{
    if (auto* setup = s_threadSetup.load()) setup();
}

void reportCurrentException(const char* name)
{
    // 可能正是内存不够：报错本身再出错也不能跑出去
    try {
        QString what = QStringLiteral("unknown exception");
        try {
            throw;
        } catch (const std::exception& e) {
            what = QString::fromLocal8Bit(e.what());
        } catch (...) {
        }
        LOG_ERROR(QString("Background task failed: %1: %2").arg(QLatin1String(name), what));
    } catch (...) {
    }
    // 单独一段：日志没写成也要通知到，引擎靠它结束自己
    try {
        FailureHandler handler;
        {
            QMutexLocker lock(&s_mutex);
            handler = s_handler;
        }
        if (handler) handler(QString::fromLatin1(name));
    } catch (...) {
    }
}

QThread* registered(const char* name, QThread* thread)
{
    thread->setObjectName(QLatin1String(name));
    {
        QMutexLocker lock(&s_mutex);
        s_threads.insert(thread);
    }
    QObject::connect(thread, &QObject::destroyed, [thread]() {
        QMutexLocker lock(&s_mutex);
        s_threads.remove(thread);
    });
    return thread;
}

bool stopThreads(int ms)
{
    // 只在界面线程调用，线程对象也都在界面线程里删，所以取出来之后不会失效
    QSet<QThread*> threads;
    {
        QMutexLocker lock(&s_mutex);
        threads = s_threads;
    }
    for (QThread* thread : std::as_const(threads)) {
        thread->requestInterruption();
        thread->quit();
    }
    const QDeadlineTimer deadline(ms);
    bool all = true;
    for (QThread* thread : std::as_const(threads)) {
        if (thread->wait(deadline)) continue;
        LOG_WARN(QString("Thread did not stop in time: %1").arg(thread->objectName()));
        all = false;
    }
    return all;
}

QThread* createEventThread(const char* name, QObject* parent)
{
    auto* thread = new QThread(parent);
    QObject::connect(thread, &QThread::started, thread, &setUpThread, Qt::DirectConnection);
    return registered(name, thread);
}

} // namespace Background
