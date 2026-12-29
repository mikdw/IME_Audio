#include "utils/AppLifecycle.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <atomic>
#include <chrono>
#include <csignal>
#include <libproc.h>
#include <spawn.h>
#include <string>
#include <unistd.h>
#include <vector>

#include "utils/Background.h"
#include "utils/Logger.h"

extern char** environ;

namespace {

// 信号处理函数里不能分配内存（崩溃时可能正拿着分配器的锁），所以参数都提前备好
std::string s_helper;
std::string s_bundle;
std::string s_dataDir;
char s_pid[24];
char s_activity[2] = { '0', 0 };
char* s_argv[7];
posix_spawnattr_t s_attr;
char** s_environ = nullptr;
std::atomic_bool s_armed{ false };
// 栈溢出时原来的栈已经用完，换一块再处理；只有界面线程有，别的线程栈溢出就不重开
alignas(16) char s_stack[64 * 1024];

void onCrash(int)
{
    if (s_armed.exchange(false)) {
        pid_t child = 0;
        // 直接用系统调用起进程，不用 fork：fork 会去拿分配器的锁，可能卡死
        posix_spawn(&child, s_argv[0], nullptr, &s_attr, s_argv, s_environ);
    }
    // 处理函数已经自动撤下：返回后会在原处再错一次，abort 自己会再发一次，都会生成正常的崩溃报告。
    // 别的程序用 kill 发来的不会重来，软件照常运行；重开程序等不到它结束，会自己放弃
}

}

namespace AppLifecycle {

bool exitsDirectly() { return true; }

void installReopen(const QString& helper, const QString& dataDir)
{
    const QString bundle = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../..");
    if (!bundle.endsWith(QLatin1String(".app")) || !QFileInfo(helper).isExecutable()) {
        LOG_WARN(QString("Reopening after a crash is off: bundle=%1 helper=%2").arg(bundle, helper));
        return;
    }
    s_helper = QFile::encodeName(helper).toStdString();
    s_bundle = QFile::encodeName(bundle).toStdString();
    s_dataDir = QFile::encodeName(dataDir).toStdString();
    snprintf(s_pid, sizeof(s_pid), "%d", getpid());
    static char mode[] = "--reopen";
    s_argv[0] = s_helper.data();
    s_argv[1] = mode;
    s_argv[2] = s_pid;
    s_argv[3] = s_bundle.data();
    s_argv[4] = s_dataDir.data();
    s_argv[5] = s_activity;
    s_argv[6] = nullptr;
    s_environ = environ;

    sigset_t none;
    sigset_t all;
    sigemptyset(&none);
    sigfillset(&all);
    posix_spawnattr_init(&s_attr);
    // 不继承信号状态和打开的文件（单实例锁、管道），并脱离本进程的会话
    posix_spawnattr_setsigmask(&s_attr, &none);
    posix_spawnattr_setsigdefault(&s_attr, &all);
    posix_spawnattr_setflags(&s_attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF
                                          | POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSID);

    stack_t stack{};
    stack.ss_sp = s_stack;
    stack.ss_size = sizeof(s_stack);
    sigaltstack(&stack, nullptr);

    struct sigaction action{};
    action.sa_handler = &onCrash;
    action.sa_flags = SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&action.sa_mask);
    s_armed = true;
    for (int sig : { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP, SIGSYS }) sigaction(sig, &action, nullptr);
}

void setActivity(int activity)
{
    s_activity[0] = char('0' + (activity & 3));
}

void disarmReopen()
{
    s_armed = false;
}

void limitExitTime(int ms)
{
    Background::createNativeThread("exit limit", [ms]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        LOG_WARN("Exit took too long, ending the process now");
        killChildren();
        ::_exit(0);
    }).detach();
}

void killChildren()
{
    std::vector<pid_t> pids(256);
    const int count = proc_listchildpids(getpid(), pids.data(), int(pids.size() * sizeof(pid_t)));
    for (int i = 0; i < count && i < int(pids.size()); ++i) {
        if (pids[size_t(i)] > 1) ::kill(pids[size_t(i)], SIGKILL);
    }
}

void finish(int code)
{
    killChildren();
    ::_exit(code);
}

} // namespace AppLifecycle
