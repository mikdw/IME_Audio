// 按参数用不同方式崩溃或退出：crash_probe <方式> <重开程序> <数据目录>
#include <QCoreApplication>
#include <QProcess>
#include <QThread>

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <unistd.h>

#include "utils/AppLifecycle.h"
#include "utils/Background.h"

namespace {
volatile int s_sink = 0;
int overflow(int n)
{
    volatile char big[4096];
    big[0] = char(n);
    s_sink = overflow(n + 1) + big[0];
    return s_sink;
}
}

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    const QByteArray how = argv[1];
    AppLifecycle::installReopen(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]));
    AppLifecycle::setActivity(3);
    if (how == "segv") *static_cast<volatile int*>(nullptr) = 1;
    if (how == "abort") std::abort();
    if (how == "throw") throw std::runtime_error("boom");
    if (how == "overflow") overflow(0);
    if (how == "trap") __builtin_trap();
    if (how == "raise-trap") ::raise(SIGTRAP);
    if (how == "raise-fpe") ::raise(SIGFPE);
    if (how == "raise-sys") ::raise(SIGSYS);
#if defined(__arm64__)
    if (how == "illegal") __asm__ volatile("udf #0");
#else
    if (how == "illegal") __asm__ volatile("ud2");
#endif
    if (how == "breakpoint") __builtin_debugtrap();
    if (how == "thread-overflow") {
        QThread* thread = Background::createThread("probe", [] { overflow(0); });
        thread->start();
        thread->wait();
    }
    if (how == "event-overflow") {
        QObject object;
        QThread* thread = Background::createEventThread("probe");
        object.moveToThread(thread);
        QObject::connect(thread, &QThread::started, &object, [] { overflow(0); });
        thread->start();
        thread->wait();
    }
    if (how == "pool-overflow") Background::run("probe", [] { return overflow(0); }).waitForFinished();
    if (how == "thread") {
        std::thread([] { *static_cast<volatile int*>(nullptr) = 1; }).join();
    }
    if (how == "kill") ::kill(::getpid(), SIGKILL);
    if (how == "disarmed") {
        AppLifecycle::disarmReopen();
        std::abort();
    }
    if (how == "guarded") {
        QThread* thread = Background::createThread("probe", [] { throw std::runtime_error("boom"); });
        thread->start();
        thread->wait();
        AppLifecycle::finish(7);
    }
    if (how == "finish") {
        QProcess child;
        child.start("/bin/sh", { "-c", "sleep 60 & echo $!; wait" });
        child.waitForReadyRead();
        printf("%lld %s\n", child.processId(), child.readAll().trimmed().constData());
        fflush(stdout);
        AppLifecycle::finish(5);
    }
    if (how == "clipboard") {
        AppLifecycle::keepClipboard(argv[3]);
        AppLifecycle::finish(0);
    }
    if (how == "stuck") {
        QProcess child;
        child.start("/bin/sleep", { "61" });
        child.waitForStarted();
        printf("%lld\n", child.processId());
        fflush(stdout);
        AppLifecycle::limitExitTime(300);
        QThread::sleep(30);
    }
    return 0;
}
