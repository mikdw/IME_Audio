#include <gtest/gtest.h>

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFutureWatcher>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <atomic>
#include <csignal>
#include <stdexcept>

#include "pump_until.h"
#include "utils/Background.h"
#include "utils/Logger.h"
#include "utils/ProcessManager.h"

namespace {

class BackgroundTest : public ::testing::Test {
protected:
    void SetUp() override { Background::setFailureHandler([this](const QString&) { ++failures; }); }
    void TearDown() override { Background::setFailureHandler({}); }
    std::atomic_int failures{ 0 };
};

TEST_F(BackgroundTest, ResultsComeBack)
{
    QFuture<int> future = Background::run("test", [] { return 42; });
    EXPECT_EQ(future.result(), 42);
    EXPECT_EQ(failures, 0);
}

TEST_F(BackgroundTest, ThrowingTaskGivesTheFallbackAndStillFinishes)
{
    QFutureWatcher<QString> watcher;
    int finished = 0;
    QObject::connect(&watcher, &QFutureWatcher<QString>::finished, [&] { ++finished; });
    watcher.setFuture(Background::run("test", QThreadPool::globalInstance(),
        []() -> QString { throw std::runtime_error("boom"); }, [] { return QStringLiteral("fallback"); }));
    ASSERT_TRUE(pumpUntil([&] { return finished > 0; }, 5000));
    EXPECT_EQ(watcher.result(), "fallback");
    EXPECT_EQ(failures, 1);
}

TEST_F(BackgroundTest, NonStandardExceptionsAreCaughtToo)
{
    EXPECT_EQ(Background::run("test", []() -> int { throw 1; }).result(), 0);
    QThreadPool pool;
    Background::post("test", pool, [] { throw "text"; });
    pool.waitForDone();
    std::thread native = Background::createNativeThread("test", [] { throw 2; });
    native.join();
    std::unique_ptr<QThread> thread(Background::createThread("test", [] { throw 3; }));
    thread->start();
    EXPECT_TRUE(thread->wait(5000));
    EXPECT_EQ(failures, 4);
}

// 日志写不成（比如内存不够）时也要通知到：引擎靠这个结束自己
TEST_F(BackgroundTest, FailureIsReportedEvenIfLoggingThrows)
{
    Logger::instance().setSink([](const QString&, const QString&) { throw std::bad_alloc(); });
    EXPECT_FALSE(Background::guarded("test", [] { throw std::bad_alloc(); }));
    Logger::instance().setSink({});
    EXPECT_EQ(failures, 1);
}

TEST_F(BackgroundTest, WhoeverWaitsForAPostedTaskIsTold)
{
    QThreadPool pool;
    std::atomic_int told{ 0 };
    Background::post("test", pool, [] {}, [&] { ++told; });
    Background::post("test", pool, [] { throw 1; }, [&] { ++told; });
    pool.waitForDone();
    EXPECT_EQ(told, 1);
}

class ThrowingTask : public BaseTask {
public:
    void run() override { throw std::runtime_error("boom"); }
};
class GoodTask : public BaseTask {
public:
    void run() override { emit taskFinished(TaskResult::Success, {}); }
};

TEST_F(BackgroundTest, QueueGoesOnAfterATaskThrows)
{
    TaskQueueManager queue;
    int done = 0;
    bool success = true;
    QObject::connect(&queue, &TaskQueueManager::allTasksFinished, [&](bool ok, const QString&) { ++done; success = ok; });
    QList<TaskResult> results;
    bool extractOk = true;
    auto* bad = new ThrowingTask;
    auto* good = new GoodTask;
    QObject::connect(bad, &BaseTask::extractFinished, &queue, [&](bool ok) { extractOk = ok; });
    for (BaseTask* task : { static_cast<BaseTask*>(bad), static_cast<BaseTask*>(good) })
        QObject::connect(task, &BaseTask::taskFinished, &queue, [&](TaskResult r, const QString&) { results << r; });
    queue.addTask(bad);
    queue.addTask(good);
    ASSERT_TRUE(pumpUntil([&] { return done > 0; }, 5000));
    EXPECT_EQ(results, (QList<TaskResult>{ TaskResult::Failed, TaskResult::Success }));
    EXPECT_FALSE(extractOk);
    EXPECT_FALSE(success);
}

TEST_F(BackgroundTest, StopThreadsInterruptsAndGivesUpOnTime)
{
    std::unique_ptr<QThread> polite(Background::createThread("polite", [] {
        while (!QThread::currentThread()->isInterruptionRequested()) QThread::msleep(5);
    }));
    std::unique_ptr<QThread> loop(Background::createEventThread("loop"));
    polite->start();
    loop->start();
    EXPECT_TRUE(Background::stopThreads(3000));
    EXPECT_TRUE(polite->isFinished());
    EXPECT_TRUE(loop->isFinished());

    std::atomic_bool release{ false };
    std::unique_ptr<QThread> stuck(Background::createThread("stuck", [&] { while (!release) QThread::msleep(5); }));
    stuck->start();
    QElapsedTimer timer;
    timer.start();
    EXPECT_FALSE(Background::stopThreads(200));
    EXPECT_LT(timer.elapsed(), 1500);
    release = true;
    stuck->wait();
}

// 新功能绕过统一入口起后台任务时，在这里拦下来
TEST(BackgroundEntryTest, NobodyStartsThreadsDirectly)
{
    const auto bypasses = [](const QString& raw) {
        static const QRegularExpression direct(QStringLiteral(
            R"(\bQtConcurrent\b|\bstd::(jthread|async)\b|\bstd::thread\b(?!\s+(\w*[tT]hread)?\s*;|::)|QThread::create|\bnew\s*(\([^)]*\)\s*)?QThread\b)"
            R"(|<\s*QThread\s*>\s*\(|\bQThread\s+\w+\s*[;({]|:\s*public\s+(QThread|QRunnable)\b|\btryStart\s*\(|QtFuture::Launch|NSThread|NSOperationQueue)"
            R"(|pthread_create|dispatch_\w*(async|after)|[pP]ool(\(\)|\w*)?(\.|->)start\s*\(|globalInstance\(\)->start)"));
        QString line = raw;
        line.remove(QRegularExpression(QStringLiteral(R"("(\\.|[^"\\])*")")));   // 字符串里的 // 不是注释
        if (const auto comment = line.indexOf("//"); comment >= 0) line.truncate(comment);
        return line.contains(direct);
    };
    for (const char* bad : { "std::thread t([]{});", "std::thread{work}.detach();", "std::vector<std::thread> all;", "class W : public QThread {",
                             "QThread m_thread;", "auto t = std::make_unique<QThread>();", "new (std::nothrow) QThread", "QThread::create(f)",
                             "pool.tryStart(f);", "m_pool.start(f);", "dispatch_after(t, q, b);", "QtConcurrent::run(f);",
                             "open(\"https://x\"); std::async(f);" })
        EXPECT_TRUE(bypasses(bad)) << bad;
    for (const char* good : { "std::thread m_thread;", "std::thread thread;", "QThread* t = nullptr;", "std::this_thread::yield();",
                              "QThread::msleep(5);", "#include <QThread>", "m_timer->start();", "// std::thread t(f);" })
        EXPECT_FALSE(bypasses(good)) << good;
    static const QStringList allowed{ "src/utils/Background.h", "src/utils/Background.cpp" };
    QStringList found;
    const QDir root(IME_AUDIO_SOURCE_DIR);
    QStringList paths;
    for (const char* top : { "src", "tools/ime_engine" }) {
        QDirIterator it(root.filePath(top), { "*.cpp", "*.h", "*.mm" }, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) paths << root.relativeFilePath(it.next());
    }
    int scanned = 0;
    for (const QString& path : std::as_const(paths)) {
        if (allowed.contains(path)) continue;
        QFile file(root.filePath(path));
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        ++scanned;
        int number = 0;
        for (const QByteArray& raw : file.readAll().split('\n')) {
            ++number;
            const QString line = QString::fromUtf8(raw);
            if (bypasses(line)) found << QString("%1:%2 %3").arg(path).arg(number).arg(line.trimmed());
        }
    }
    EXPECT_GT(scanned, 200);
    EXPECT_TRUE(found.isEmpty()) << "use Background:: instead:\n" << qPrintable(found.join('\n'));
}

#ifdef IME_AUDIO_CRASH_PROBE
class CrashProbeTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        // 代替 ime_engine：只记下收到的参数
        QFile script(helper());
        ASSERT_TRUE(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\necho \"$@\" >> \"$4/args\"\n");
        script.close();
        script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    QString helper() const { return dir.filePath("helper"); }
    // 返回重开程序收到的参数，没被启动就是空
    QStringList crash(const QString& how)
    {
        probe.setProcessChannelMode(QProcess::SeparateChannels);
        probe.start(IME_AUDIO_CRASH_PROBE, { how, helper(), dir.path() });
        EXPECT_TRUE(probe.waitForStarted());
        pid = probe.processId();
        EXPECT_TRUE(probe.waitForFinished(20000));
        QFile args(dir.filePath("args"));
        pumpUntil([&] { return args.exists() && args.size() > 0; }, how == "kill" || how == "disarmed" ? 500 : 3000);
        if (!args.open(QIODevice::ReadOnly)) return {};
        return QString::fromUtf8(args.readAll()).split('\n', Qt::SkipEmptyParts);
    }
    QTemporaryDir dir;
    QProcess probe;
    qint64 pid = 0;
};

TEST_F(CrashProbeTest, EveryKindOfCrashStartsTheReopenerOnce)
{
    for (const char* how : { "segv", "abort", "throw", "overflow", "thread", "trap", "breakpoint", "illegal",
                             "thread-overflow", "event-overflow", "pool-overflow" }) {
        QFile::remove(dir.filePath("args"));
        const QStringList calls = crash(how);
        ASSERT_EQ(calls.size(), 1) << how;
        EXPECT_TRUE(calls[0].startsWith(QString("--reopen %1 ").arg(pid))) << how << ": " << qPrintable(calls[0]);
        EXPECT_TRUE(calls[0].contains("CrashProbe.app ")) << qPrintable(calls[0]);
        EXPECT_TRUE(calls[0].endsWith(" 3 " + QFileInfo(IME_AUDIO_CRASH_PROBE).fileName())) << qPrintable(calls[0]);
        // 照样以崩溃结束，系统才会写崩溃报告
        EXPECT_EQ(probe.exitStatus(), QProcess::CrashExit) << how;
    }
}

TEST_F(CrashProbeTest, ForcedQuitAndCrashWhileQuittingDoNotReopen)
{
    EXPECT_TRUE(crash("kill").isEmpty());
    EXPECT_TRUE(crash("disarmed").isEmpty());
}

TEST_F(CrashProbeTest, ExceptionInABackgroundThreadDoesNotEndTheProgram)
{
    EXPECT_TRUE(crash("guarded").isEmpty());
    EXPECT_EQ(probe.exitStatus(), QProcess::NormalExit);
    EXPECT_EQ(probe.exitCode(), 7);
}

TEST_F(CrashProbeTest, FinishingTakesTheChildrenAlong)
{
    crash("finish");
    EXPECT_EQ(probe.exitCode(), 5);
    const QList<QByteArray> children = probe.readAllStandardOutput().trimmed().split(' ');
    ASSERT_EQ(children.size(), 2);   // 子进程和它自己起的那个
    for (const QByteArray& child : children) {
        ASSERT_GT(child.toLongLong(), 1);
        EXPECT_TRUE(pumpUntil([&] { return ::kill(pid_t(child.toLongLong()), 0) != 0; }, 3000));
    }
}

TEST_F(CrashProbeTest, StuckExitIsCutShort)
{
    QElapsedTimer timer;
    timer.start();
    crash("stuck");
    EXPECT_LT(timer.elapsed(), 10000);
    EXPECT_EQ(probe.exitStatus(), QProcess::NormalExit);
    const qint64 child = probe.readAllStandardOutput().trimmed().toLongLong();
    ASSERT_GT(child, 1);
    EXPECT_TRUE(pumpUntil([&] { return ::kill(pid_t(child), 0) != 0; }, 3000));
}
#endif

}
