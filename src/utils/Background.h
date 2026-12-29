#pragma once

#include <QFuture>
#include <QPromise>
#include <QString>
#include <QThread>
#include <QThreadPool>

#include <exception>
#include <functional>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>

// @brief 后台线程和任务的唯一入口。异常跑出线程函数，C++ 会直接结束整个程序；从这里起的任务出错只算这一次失败。
// 不要在别处直接用 QtConcurrent::run、QThread::create、std::thread 等，background_entry_test 会检查。
namespace Background {

// 任务抛了异常时在出错的线程里调用。没设就只写日志
using FailureHandler = std::function<void(const QString& name)>;
void setFailureHandler(FailureHandler handler);

// 每个从这里起的线程开始干活前调用一次或多次（AppLifecycle 用它给线程备好处理栈溢出的栈）
void setThreadSetup(void (*setup)());
void setUpThread();

// 写日志并通知 handler；只能在 catch 里调用
void reportCurrentException(const char* name);

// 出错返回 false
template <typename F>
bool guarded(const char* name, F&& work)
{
    setUpThread();
    try {
        std::forward<F>(work)();
        return true;
    } catch (...) {
        reportCurrentException(name);
        return false;
    }
}

// 记下线程，退出时由 stopThreads 统一停；返回传进来的线程
QThread* registered(const char* name, QThread* thread);
// 让所有登记过的线程停下，最多等 ms 毫秒；都停了返回 true
bool stopThreads(int ms);

// 有返回值的一次性任务。出错时结果是 onFailure()，调用方照常收到完成通知
template <typename F, typename Fallback>
auto run(const char* name, QThreadPool* pool, F work, Fallback onFailure)
{
    // 不用 QtConcurrent::run：它把异常存进 future，等界面线程取结果时再抛，程序照样退出
    using Result = std::invoke_result_t<F>;
    auto promise = std::make_shared<QPromise<Result>>();
    QFuture<Result> future = promise->future();
    promise->start();
    pool->start([name, promise, work = std::move(work), onFailure = std::move(onFailure)]() mutable {
        if (!guarded(name, [&]() { promise->addResult(work()); }))
            guarded(name, [&]() { promise->addResult(onFailure()); });
        promise->finish();
    });
    return future;
}

template <typename F>
auto run(const char* name, F work)
{
    return run(name, QThreadPool::globalInstance(), std::move(work), [] { return std::invoke_result_t<F>{}; });
}

// 没有返回值。有人在等它的结果时要给 onFailure，出错时告诉对方
template <typename F>
void post(const char* name, QThreadPool& pool, F work, std::function<void()> onFailure = {})
{
    pool.start([name, work = std::move(work), onFailure = std::move(onFailure)]() mutable {
        if (!guarded(name, work) && onFailure) guarded(name, onFailure);
    });
}

// 跑一个函数就结束的线程；没有启动，归调用方
template <typename F>
QThread* createThread(const char* name, F work)
{
    return registered(name, QThread::create([name, work = std::move(work)]() mutable {
        guarded(name, work);
    }));
}

// 给 moveToThread 的对象用的线程。注意：槽里的异常要在槽自己里面用 guarded 接住。
// 官方的 macOS 版 Qt 没有带栈展开信息，异常一碰到 Qt 的函数程序就结束，在 QApplication::notify 或 run() 外面接都来不及
QThread* createEventThread(const char* name, QObject* parent = nullptr);

// 给系统回调用的线程（鼠标钩子、按键监听），它们自己跑平台的事件循环
template <typename F>
std::thread createNativeThread(const char* name, F work)
{
    return std::thread([name, work = std::move(work)]() mutable {
        guarded(name, work);
    });
}

} // namespace Background
