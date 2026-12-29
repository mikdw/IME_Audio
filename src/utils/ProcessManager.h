#pragma once
#include <QString>
#include <QObject>
#include <QQueue>
#include <QProcess>
#include <QThread>
#include <QElapsedTimer>
#include <QDir>
#include "Background.h"
#include "ExtractTool.h"


enum class TaskResult {
    Success,
    Failed,
    Cancelled
};

class BaseTask : public QObject {
    Q_OBJECT
public:
    virtual ~BaseTask() = default;
    virtual void run() = 0;

signals:
    void taskFinished(TaskResult result, const QString& message);
    void extractStarted(int totalLines);
    void extractProgress(int current, int total);
    void extractFinished(bool success);
};


class ProcessTask : public BaseTask {
    Q_OBJECT
public:
    ProcessTask(const QString& program, const QStringList& args, QObject* parent = nullptr)
        : BaseTask(), m_program(program), m_args(args) {
    }

    void run() override {
        m_process = new QProcess(this);
        connect(m_process, &QProcess::finished, this, &ProcessTask::onFinished);
        m_process->start(m_program, m_args);
    }

private slots:
    void onFinished(int exitCode, QProcess::ExitStatus exitStatus) {
        if (exitCode == 0 && exitStatus == QProcess::NormalExit)
            emit taskFinished(TaskResult::Success, "Process finished successfully");
        else
            emit taskFinished(TaskResult::Failed, QString("Process failed with code %1").arg(exitCode));
    }

private:
    QProcess* m_process = nullptr;
    QString m_program;
    QStringList m_args;
};


class ElevatedProcessTask : public BaseTask {
    Q_OBJECT
public:
    ElevatedProcessTask(const QString& program, const QStringList& args, QObject* parent = nullptr)
        : BaseTask(), m_program(program), m_args(args) {
    }

    ~ElevatedProcessTask() override {
        if (m_thread) {
            m_thread->quit();
            m_thread->wait();
        }
    }

    void run() override {
        m_thread = Background::createEventThread("elevated task");
        connect(m_thread, &QThread::started, this, &ElevatedProcessTask::runElevatedBlocking);
        connect(this, &ElevatedProcessTask::elevatedFinished, m_thread, &QThread::quit);
        connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
        this->moveToThread(m_thread);
        m_thread->start();
    }

signals:
    void elevatedFinished();
    void installProgress(const QString& msg);

private slots:
    // 平台相关实现见 src/platform/<plat>/Elevation_<plat>.*
    void runElevatedBlocking();

private:
    QString m_program;
    QStringList m_args;
    QThread* m_thread = nullptr;
};


class ExtractTask : public BaseTask {
    Q_OBJECT
public:
    ExtractTask(const QString& archive, const QString& target, QObject* parent = nullptr)
        : BaseTask(), m_archive(archive), m_target(target) {}

    // 换掉 target 里原有的文件，见 ExtractTool::extractReplacing
    void setReplacing(const QString& requiredFile) { m_requiredFile = requiredFile; }

    void run() override {
        bool started = false;
        QString error;
        const auto onProgress = [this, &started](const ExtractProgress& p) {
            if (!started) { started = true; emit extractStarted(p.total); }
            emit extractProgress(p.current, p.total);
        };
        const bool ok = m_requiredFile.isEmpty()
            ? ExtractTool::extractAll(m_archive, m_target, true, onProgress, &error)
            : ExtractTool::extractReplacing(m_archive, m_target, m_requiredFile, onProgress, &error);
        emit extractFinished(ok);
        if (ok) emit taskFinished(TaskResult::Success, "Extraction successful");
        else emit taskFinished(TaskResult::Failed, error);
    }

private:
    QString m_archive;
    QString m_target;
    QString m_requiredFile;
};


class ExtractExTask : public BaseTask {
    Q_OBJECT
public:
    ExtractExTask(const QString& archive, const ExtractOptions& opts, QObject* parent = nullptr)
        : BaseTask(), m_archive(archive), m_opts(opts) {
    }

    void run() override {
        bool started = false;
        QString error;
        m_opts.onProgress = [this, &started](const ExtractProgress& p) {
            if (!started) { started = true; emit extractStarted(p.total); }
            emit extractProgress(p.current, p.total);
        };
        bool ok = ExtractTool::extractAndDeploy(m_archive, m_opts, &error);
        emit extractFinished(ok);
        if (ok) emit taskFinished(TaskResult::Success, "Extraction successful");
        else emit taskFinished(TaskResult::Failed, error);
    }

private:
    QString m_archive;
    ExtractOptions m_opts;
};




class TaskQueueManager : public QObject {
    Q_OBJECT
public:
    explicit TaskQueueManager(QObject* parent = nullptr) : QObject(parent) {}

    // 线程还在跑时析构 QThread，Qt 会中止整个程序：先让正在跑的任务停下（解压会响应中断），等它收尾
    ~TaskQueueManager() override {
        const auto threads = findChildren<QThread*>(Qt::FindDirectChildrenOnly);
        for (QThread* thread : threads) {
            thread->requestInterruption();
            thread->quit();
        }
        for (QThread* thread : threads) {
            thread->wait();
            // 提权任务在自己的线程上等安装程序，可能比队列晚结束，那时还会对这个线程调 quit()，所以不能随队列一起删
            thread->setParent(nullptr);
        }
        qDeleteAll(m_queue);
    }

    void addTask(BaseTask* task) {
        m_queue.enqueue(task);
        if (!m_running) {
            startNext();
        }
    }

signals:
    void allTasksFinished(bool allSuccess, const QString& summary);

private:
    void startNext() {
        if (m_queue.isEmpty()) {
            emit allTasksFinished(m_allSuccessful, m_summary);
            m_running = false;
            return;
        }

        m_running = true;
        m_currentTask = m_queue.dequeue();

        // task 必须无 parent 才能 moveToThread，误设 parent 时先清掉，否则 move 失败、任务仍跑在主线程。
        m_currentTask->setParent(nullptr);

        QThread* thread = Background::createEventThread("task queue", this);
        m_currentTask->moveToThread(thread);

        connect(thread, &QThread::started, m_currentTask, [task = m_currentTask]() {
            // 出错也要发 taskFinished，否则队列永远停在这一项
            if (Background::guarded("queued task", [task]() { task->run(); })) return;
            emit task->extractFinished(false);
            emit task->taskFinished(TaskResult::Failed, QStringLiteral("程序内部出错"));
        });
        connect(m_currentTask, &BaseTask::taskFinished, this, &TaskQueueManager::onTaskDone);
        // 用直接连接在 worker 线程调用 thread->quit()：排队到主线程的话，主线程一旦阻塞就永远收不到，worker 的 exec() 死等、析构死锁。
        connect(m_currentTask, &BaseTask::taskFinished, thread, &QThread::quit, Qt::DirectConnection);
        connect(thread, &QThread::finished, m_currentTask, &QObject::deleteLater);
        connect(thread, &QThread::finished, thread, &QObject::deleteLater);

        thread->start();
    }

    void onTaskDone(TaskResult result, const QString& message) {
        if (result != TaskResult::Success) {
            m_allSuccessful = false;
            m_summary += message + "; ";
        }
        startNext();
    }
        
private:
    QQueue<BaseTask*> m_queue;
    BaseTask* m_currentTask = nullptr;
    bool m_running = false;
    bool m_allSuccessful = true;
    QString m_summary;
};