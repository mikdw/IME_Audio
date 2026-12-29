#pragma once
#include <atomic>
#include <memory>

#include <QFutureWatcher>

#include "services/interfaces/file_audio.h"

// @brief 在本进程的后台线程里解码、分离、切段，Windows / Linux 用。
class InProcessFileAudio : public FileAudio {
    Q_OBJECT
public:
    explicit InProcessFileAudio(QObject* parent = nullptr);
    ~InProcessFileAudio() override;

    bool canDecode() const override;
    void start(const Job& job) override;
    void cancel() override;

private:
    struct Result {
        QList<Segment> segments;
        QString error;
    };

    QFutureWatcher<Result> m_watcher;
    std::shared_ptr<std::atomic_bool> m_cancel;
};
