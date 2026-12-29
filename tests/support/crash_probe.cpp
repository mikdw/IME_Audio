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
        child.start("/bin/sleep", { "60" });
        child.waitForStarted();
        printf("%lld\n", child.processId());
        fflush(stdout);
        AppLifecycle::finish(5);
    }
    if (how == "stuck") {
        AppLifecycle::limitExitTime(300);
        QThread::sleep(30);
    }
    return 0;
}
