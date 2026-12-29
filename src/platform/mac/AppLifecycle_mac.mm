#include "utils/AppLifecycle.h"

#import <AppKit/AppKit.h>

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
#include <sys/mman.h>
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
std::string s_program;
char s_pid[24];
char s_activity[2] = { '0', 0 };
char* s_argv[8];
posix_spawnattr_t s_attr;
std::atomic_bool s_armed{ false };
constexpr size_t kStackBytes = 64 * 1024;

// 栈溢出时原来的栈已经用完，要换一块才能处理；每个线程各要一块，没用到就不占物理内存
void useSpareStack()
{
    struct Spare {
        void* memory = mmap(nullptr, kStackBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        Spare()
        {
            if (memory == MAP_FAILED) return;
            stack_t stack{};
            stack.ss_sp = memory;
            stack.ss_size = kStackBytes;
            sigaltstack(&stack, nullptr);
        }
        ~Spare()
        {
            if (memory == MAP_FAILED) return;
            stack_t off{};
            off.ss_flags = SS_DISABLE;
            off.ss_size = kStackBytes;
            sigaltstack(&off, nullptr);
            munmap(memory, kStackBytes);
        }
    };
    static thread_local Spare spare;
    (void)spare;
}

void onCrash(int sig)
{
    // 自己撤下：SIGILL、SIGTRAP 不受 SA_RESETHAND 影响，不撤的话返回后又进来，软件卡死在这里
    ::signal(sig, SIG_DFL);
    if (s_armed.exchange(false)) {
        pid_t child = 0;
        // 直接用系统调用起进程，不用 fork：fork 会去拿分配器的锁，可能卡死
        posix_spawn(&child, s_argv[0], nullptr, &s_attr, s_argv, environ);
    }
    // 返回后会在原处再错一次，abort 自己会再发一次，都会生成正常的崩溃报告。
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
    // 崩溃报告按程序文件名命名；用户给 .app 改过名的话从包名推不出来，崩溃后再问系统又常常问不到
    s_program = QFile::encodeName(QCoreApplication::applicationFilePath().section(QLatin1Char('/'), -1)).toStdString();
    snprintf(s_pid, sizeof(s_pid), "%d", getpid());
    static char mode[] = "--reopen";
    s_argv[0] = s_helper.data();
    s_argv[1] = mode;
    s_argv[2] = s_pid;
    s_argv[3] = s_bundle.data();
    s_argv[4] = s_dataDir.data();
    s_argv[5] = s_activity;
    s_argv[6] = s_program.data();
    s_argv[7] = nullptr;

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

    useSpareStack();
    Background::setThreadSetup(&useSpareStack);

    struct sigaction action{};
    action.sa_handler = &onCrash;
    action.sa_flags = SA_ONSTACK;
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
        // 不写日志：主线程可能正卡在写日志上，拿着日志的锁
        killChildren();
        ::_exit(0);
    }).detach();
}

void killChildren()
{
    // 连同子进程的子进程：yt-dlp、ollama 真正干活的是再下一层，只结束外层的话它们会留在后台。
    // 先找全再结束，外层一死下一层就不归它了
    std::vector<pid_t> tree{ getpid() };
    std::vector<pid_t> children(256);
    for (size_t next = 0; next < tree.size() && tree.size() < 4096; ++next) {
        const int count = proc_listchildpids(tree[next], children.data(), int(children.size() * sizeof(pid_t)));
        for (int i = 0; i < count && i < int(children.size()); ++i) {
            if (children[size_t(i)] > 1) tree.push_back(children[size_t(i)]);
        }
    }
    for (size_t i = 1; i < tree.size(); ++i) ::kill(tree[i], SIGKILL);
}

void keepClipboard(const char* pasteboardName)
{
    @autoreleasepool {
        NSPasteboard* board = pasteboardName ? [NSPasteboard pasteboardWithName:@(pasteboardName)] : NSPasteboard.generalPasteboard;
        NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
        for (NSPasteboardItem* item in board.pasteboardItems) {
            NSPasteboardItem* copy = [[NSPasteboardItem alloc] init];
            for (NSPasteboardType type in item.types) {
                if (NSData* data = [item dataForType:type]) [copy setData:data forType:type];
            }
            if (copy.types.count > 0) [items addObject:copy];
        }
        if (items.count == 0) return;
        [board clearContents];
        [board writeObjects:items];
    }
}

void finish(int code)
{
    killChildren();
    ::_exit(code);
}

} // namespace AppLifecycle
