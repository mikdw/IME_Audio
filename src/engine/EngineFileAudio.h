#pragma once
#include "EngineProtocol.h"
#include "services/interfaces/file_audio.h"

class EngineProcess;
class QTimer;

// @brief 把一个文件的解码、分离、切段交给单独的引擎进程（ime_engine --file）做，做完进程就退出，内存全部还给系统。
// 进程没了或卡住就从头再来一次，已经分离好的人声不用重做；同一个文件两次都不行，只有它失败。
class EngineFileAudio : public FileAudio {
    Q_OBJECT
public:
    EngineFileAudio(QString enginePath, bool canDecode, QObject* parent = nullptr);
    ~EngineFileAudio() override;

    static constexpr int kMaxLosses = 2;
    static constexpr int kStartLimitSec = 60;     // 引擎一收到任务就会报一次进度
    // 打开文件可能要等网盘下载或硬盘转起来；其余时候引擎每前进一点就报一次
    static constexpr int kOpenLimitSec = 600;
    static constexpr int kStallLimitSec = 180;

    bool canDecode() const override { return m_canDecode; }
    void start(const Job& job) override;
    void cancel() override;

    qint64 enginePid() const;

protected:
    // 测试里换成假的
    virtual void startEngine();
    virtual void send(const EngineProtocol::Message& message);
    virtual void killEngine();

    void onMessage(const EngineProtocol::Message& message);
    void onEngineGone(const QString& reason);
    void onEngineUnusable(const QString& reason);
    void tick();

private:
    void launch();
    void finish(const QString& error);
    QString lossError() const;

    const bool m_canDecode;
    EngineProcess* m_engine = nullptr;
    QTimer* m_watchdog = nullptr;

    Job m_job;
    bool m_running = false;
    QList<Segment> m_segments;
    Stage m_stage = Stage::Decoding;
    bool m_started = false;     // 引擎开始干活了
    bool m_opening = false;     // 正在打开文件
    int m_stallSec = 0;
    int m_losses = 0;
};
